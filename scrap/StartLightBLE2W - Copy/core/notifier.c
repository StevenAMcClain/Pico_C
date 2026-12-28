// File: notifier.c

#include "common.h"
#include "notifier.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <btstack.h>
#include <pico/sync.h>
#include <pico/util/queue.h>

#include "BLECore.h"
#include "conn.h"
#include "error.h"


// Last MTU seen by any slot. Diagnostic only; each send reads its own link's MTU.
PUBLIC uint32_t Last_MTU = 0;


// -----------------------------------------------------------------------------
// Per-connection notification state
// -----------------------------------------------------------------------------

#define NOTIFICATION_CHUNK_SIZE (MAX_MTU_SIZE - 3)

// Per slot. One entry is about 250 bytes, so 8 entries is 2 KB per slot. This also
// caps the largest single message at 8 * NOTIFICATION_CHUNK_SIZE bytes.
#define MAX_NOTIFICATIONS_QUEUE 8

typedef struct
{
    uint16_t handle;                 // ATT attribute handle to notify on.
    uint16_t length;
    uint16_t offset;
    uint8_t  gen;                    // Conn_Gen() when queued; mismatch means stale.

    uint8_t  buffer[NOTIFICATION_CHUNK_SIZE];

} notification_buff_t;


typedef struct
{
    queue_t queue;                   // Producers: any core. Consumer: BTstack thread.

    notification_buff_t current;     // BTstack thread only.

    btstack_context_callback_registration_t task_reg;   // Run-loop hop (core 0).
    btstack_context_callback_registration_t send_reg;   // ATT "can send" request.

    bool pending;                    // task_reg registered, not yet run. Protected by lock.
    bool requested;                  // send_reg registered with ATT. BTstack thread only.

    volatile uint32_t dropped;       // Producers increment; BTstack thread reports.

} slot_t;


PRIVATE slot_t slots[MAX_CONNECTIONS];

PRIVATE critical_section_t notifier_lock;       // Protects 'pending' only. Never held across calls.
PRIVATE bool notifier_initialized = false;


PRIVATE slot_t* slot_ptr(int slot)
{
    return (slot >= 0 && slot < MAX_CONNECTIONS) ? &slots[slot] : NULL;
}


// -----------------------------------------------------------------------------
// BTstack thread: ask ATT for a send opportunity on this slot's link
// -----------------------------------------------------------------------------

PRIVATE void notifier_send_cb(void* context);


PRIVATE void notifier_request_send(slot_t* s)
{
    if (s->requested) { return; }

    hci_con_handle_t h = Conn_Handle((int)(s - slots));

    if (h == HCI_CON_HANDLE_INVALID) { return; }

    s->requested = true;

    if (att_server_request_to_send_notification(&s->send_reg, h) != ERROR_CODE_SUCCESS)
    {
        s->requested = false;
    }
}


// Runs INSIDE BTstack's main loop.
PRIVATE void notifier_task_handler(void* context)
{
    slot_t* s = context;

    // Clear pending BEFORE requesting, so a post arriving now re-registers.
    critical_section_enter_blocking(&notifier_lock);
    s->pending = false;
    critical_section_exit(&notifier_lock);

    notifier_request_send(s);
}


// Safe from any context. Registers the slot's task at most once until it has run.
PRIVATE void notifier_schedule(slot_t* s)
{
    bool schedule = false;

    critical_section_enter_blocking(&notifier_lock);

    if (!s->pending) { s->pending = true; schedule = true; }

    critical_section_exit(&notifier_lock);

    if (schedule) { btstack_run_loop_execute_on_main_thread(&s->task_reg); }
}


// -----------------------------------------------------------------------------
// Initialize / reset
// -----------------------------------------------------------------------------

PUBLIC void Notifier_Initialize(void)
{
    if (notifier_initialized)       // Re-init: don't leak the queues, just flush them.
    {
        for (int i = 0; i < MAX_CONNECTIONS; ++i) { Notifier_Reset(i); }
        return;
    }

    critical_section_init(&notifier_lock);

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        slot_t* s = &slots[i];

        queue_init(&s->queue, sizeof(notification_buff_t), MAX_NOTIFICATIONS_QUEUE);

        s->task_reg.callback = notifier_task_handler;
        s->task_reg.context  = s;

        s->send_reg.callback = notifier_send_cb;
        s->send_reg.context  = s;
    }

    notifier_initialized = true;
}


// BTstack thread only. Call on connect and on disconnect for the slot.
//
// Does NOT touch 'pending': if a task is already registered the handler clears it,
// and clearing it here could queue the same registration twice.
//
// Clears 'requested': after a disconnect BTstack should not call send_reg back. I'm not
// certain it discards the request in every version, so verify (see notes).
//
PUBLIC void Notifier_Reset(int slot)
{
    static notification_buff_t drain;     // Avoid a big stack object; BTstack thread only.

    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized) { return; }

    s->current.length = 0;
    s->current.offset = 0;

    while (queue_try_remove(&s->queue, &drain)) { continue; }

    s->dropped   = 0;
    s->requested = false;
}


// -----------------------------------------------------------------------------
// Queue a buffer for notification on one connection. Splits into
// NOTIFICATION_CHUNK_SIZE pieces. The data is copied. Safe from either core
// (queue_t is spinlock protected; no BTstack calls here).
//
// Returns false if nothing was queued or the message was truncated.
//
PUBLIC bool Notifier_Post_buffer(int slot, uint16_t attr_handle, const char* buffer, uint16_t buffer_size)
{
    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized || !attr_handle || !buffer || !buffer_size) { return false; }

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID) { return false; }

    // Captured once. If the slot is freed and reused while we queue, the chunks carry the
    // old generation and the sender discards them instead of delivering them to the new client.
    uint8_t gen = Conn_Gen(slot);

    // Reject the whole message up front if it clearly can't fit, so the receiver doesn't get
    // a truncated message. (Racy against other producers, so the per-chunk check is still needed.)
    uint32_t chunks = ((uint32_t)buffer_size + NOTIFICATION_CHUNK_SIZE - 1) / NOTIFICATION_CHUNK_SIZE;

    if ((queue_get_level(&s->queue) + chunks) > MAX_NOTIFICATIONS_QUEUE)
    {
        ++s->dropped;
        return false;
    }

    bool result = true;
    bool queued = false;

    while (buffer_size)
    {
        notification_buff_t note;          // Not zero-initialised: only 'length' bytes are used.

        note.handle = attr_handle;
        note.offset = 0;
        note.gen    = gen;
        note.length = (buffer_size > NOTIFICATION_CHUNK_SIZE) ? NOTIFICATION_CHUNK_SIZE : buffer_size;

        memcpy(note.buffer, buffer, note.length);

        if (!queue_try_add(&s->queue, &note))
        {
            ++s->dropped;
            result = false;
            break;
        }

        queued = true;

        buffer      += note.length;
        buffer_size -= note.length;
    }

    // Kick the pipeline whenever ANYTHING was queued, even on a partial post.
    if (queued) { notifier_schedule(s); }

    return result;
}


PUBLIC void Notifier_Post_String(int slot, uint16_t attr_handle, const char* str)
{
    if (str && *str)
    {
        size_t len = strlen(str);

        if (len > UINT16_MAX) { len = UINT16_MAX; }

        Notifier_Post_buffer(slot, attr_handle, str, (uint16_t)len);
    }
}


// Post the same buffer to every connected slot. Which slots *want* it (CCCD enabled)
// is the caller's decision; use Notifier_Post_buffer() per slot for that.
//
PUBLIC void Notifier_Broadcast(uint16_t attr_handle, const char* buffer, uint16_t buffer_size)
{
    for (int i = 0; i < MAX_CONNECTIONS; ++i) { Notifier_Post_buffer(i, attr_handle, buffer, buffer_size); }
}


// -----------------------------------------------------------------------------
// BTstack thread: ATT says we may send one notification on this slot's link.
// -----------------------------------------------------------------------------

PRIVATE void notifier_send_cb(void* context)
{
    slot_t* s    = context;
    int     slot = (int)(s - slots);

    s->requested = false;

    // Report drops here, where printf is safe.
    if (s->dropped)
    {
        uint32_t dropped = s->dropped;
        s->dropped = 0;
        POST_ERROR("slot %d: %lu notification(s) dropped (queue full).\n", slot, (unsigned long)dropped);
    }

    hci_con_handle_t handle = Conn_Handle(slot);

    // No active connection: don't load (and thereby strand) data for a dead link.
    if (handle == HCI_CON_HANDLE_INVALID) { return; }

    notification_buff_t* note = &s->current;

    // A chunk left over from a previous occupant of this slot must never reach the new client.
    if (note->length && note->gen != Conn_Gen(slot)) { note->length = 0; note->offset = 0; }

    // Get the next live chunk if necessary, skipping stale ones.
    while (!note->length)
    {
        if (!queue_try_remove(&s->queue, note)) { return; }

        if (note->gen != Conn_Gen(slot)) { note->length = 0; }
    }

    uint32_t mtu = att_server_get_mtu(handle);
    Last_MTU = mtu;

    if (mtu <= 3)
    {
        POST_ERROR("Notifier: slot %d invalid MTU=%lu", slot, (unsigned long)mtu);
        note->length = 0;                // Drop it rather than stall the pipeline.
        note->offset = 0;
        return;
    }

    uint16_t payload   = (uint16_t)(mtu - 3);
    uint16_t remaining = note->length - note->offset;
    uint16_t send_size = (remaining > payload) ? payload : remaining;

    int err = att_server_notify(handle, note->handle, note->buffer + note->offset, send_size);

    if (err)
    {
        if ((err == BTSTACK_ACL_BUFFERS_FULL) || (err == ERROR_CODE_COMMAND_DISALLOWED))
        {
            notifier_request_send(s);    // Transient: keep 'current' and ask again.
            return;
        }

        // Anything else (e.g. notifications not enabled on the CCCD) won't fix itself by
        // retrying. Drop this chunk so the rest of the queue isn't blocked.
        POST_ERROR("Notifier: slot %d notify=%d", slot, err);
        note->length = 0;
        note->offset = 0;
    }
    else
    {
        note->offset += send_size;

        if (note->offset >= note->length)    // Notification completely transmitted?
        {
            note->length = 0;
            note->offset = 0;
        }
    }

    if ((note->length != 0) || !queue_is_empty(&s->queue)) { notifier_request_send(s); }
}


// End of file: notifier.c
