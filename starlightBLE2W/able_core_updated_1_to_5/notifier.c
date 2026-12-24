// File: notifier.c

#include "common.h"
#include "notifier.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <btstack.h>
#include <hardware/sync.h>              // __dmb(), __sev(), get_core_num()
#include <pico/sync.h>
#include <pico/time.h>                  // best_effort_wfe_or_timeout(), make_timeout_time_ms()
#include <pico/util/queue.h>

#include "BLECore.h"
#include "conn.h"
//#include "error.h"
#include "nus_service.h"                // nus_service_notify_enabled()


// Last MTU seen by any slot. Diagnostic only; each send reads its own link's MTU.
PUBLIC uint32_t Last_MTU = 0;


// -----------------------------------------------------------------------------
// Per-connection notification state
// -----------------------------------------------------------------------------

#define NOTIFICATION_CHUNK_SIZE (MAX_MTU_SIZE - 3)
_Static_assert(MAX_MTU_SIZE > 3, "MAX_MTU_SIZE must exceed ATT notification overhead");

// Per slot. One entry is about 250 bytes, and queue_t allocates one extra element, so this
// is roughly 2.2 KB per slot. Notifier_Post_buffer() (non-blocking) rejects any message
// larger than MAX_NOTIFICATIONS_QUEUE * NOTIFICATION_CHUNK_SIZE bytes (about 1.9 KB).
// Notifier_Post_buffer_wait() (core 1) has no size limit: it streams through the queue.
#define MAX_NOTIFICATIONS_QUEUE 8

typedef struct
{
    uint16_t handle;                 // ATT attribute handle to notify on.
    uint16_t length;
    uint16_t offset;
    uint32_t gen;                   // Conn_Gen() when queued; mismatch means stale.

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
    hci_con_handle_t requested_handle; // Link for which the outstanding request was made.
    uint32_t requested_gen;           // Slot generation for that request.

    uint32_t dropped;                // Protected by notifier_lock.

} slot_t;


PRIVATE slot_t slots[MAX_CONNECTIONS];

PRIVATE critical_section_t notifier_lock;       // Protects pending and dropped. Never held across calls.
PRIVATE bool notifier_initialized = false;


PRIVATE void notifier_count_drop(slot_t* s)
{
    critical_section_enter_blocking(&notifier_lock);
    ++s->dropped;
    critical_section_exit(&notifier_lock);
}


PRIVATE uint32_t notifier_take_drops(slot_t* s)
{
    critical_section_enter_blocking(&notifier_lock);
    uint32_t count = s->dropped;
    s->dropped = 0;
    critical_section_exit(&notifier_lock);
    return count;
}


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
    s->requested_handle = h;
    s->requested_gen = Conn_Gen((int)(s - slots));

    if (att_server_request_to_send_notification(&s->send_reg, h) != ERROR_CODE_SUCCESS)
    {
        s->requested = false;
        s->requested_handle = HCI_CON_HANDLE_INVALID;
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


// BTstack thread only. Call on both connect and disconnect.
//
// Resets all per-slot notifier state:
//
//   - Discards the current partially-sent notification.
//   - Empties the queued notification backlog.
//   - Clears the dropped-message counter.
//   - Clears the ATT send-request state.
//
// Queued notifications are already generation-tagged and stale chunks are
// discarded automatically after a slot is reused. Resetting here is still
// important because it immediately releases memory, prevents queue buildup,
// and guarantees that each new connection starts with an empty notifier.
//
// Does NOT touch the connection table or CCCD state. Call
// nus_service_reset() separately when resetting a connection.
//
// Clears 'requested' so the next connection starts clean. Any stale callback
// state associated with the previous connection must not be carried forward
// after a slot reset.
//
PUBLIC void Notifier_Reset(int slot)
{
    static notification_buff_t drain;     // Avoid a big stack object; BTstack thread only.

    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized) { return; }

    s->current.length = 0;
    s->current.offset = 0;

    while (queue_try_remove(&s->queue, &drain)) { continue; }

    (void)notifier_take_drops(s);

    // Do not clear s->requested here. BTstack owns an outstanding ATT callback
    // registration and this API provides no cancellation operation. The callback
    // validates the saved handle/generation and retires the old request safely.

    __sev();                              // Wake a core 1 producer waiting on this slot.
}


// -----------------------------------------------------------------------------
// Producers (either core)
// -----------------------------------------------------------------------------

// Queue as many chunks as currently fit, advancing *buffer and *size. Returns true if
// anything was queued. Stops (without error) when the queue is full.
PRIVATE bool post_chunks(slot_t* s, uint32_t gen, uint16_t attr_handle, const char** buffer, uint16_t* size)
{
    bool queued = false;

    while (*size)
    {
        notification_buff_t note;          // Not zero-initialised: only 'length' bytes are used.

        note.handle = attr_handle;
        note.offset = 0;
        note.gen    = gen;
        note.length = (*size > NOTIFICATION_CHUNK_SIZE) ? NOTIFICATION_CHUNK_SIZE : *size;

        memcpy(note.buffer, *buffer, note.length);

        if (!queue_try_add(&s->queue, &note)) { break; }

        queued   = true;
        *buffer += note.length;
        *size   -= note.length;
    }

    return queued;
}


// Safe from either core. Never waits. Copies the data and splits it into
// NOTIFICATION_CHUNK_SIZE pieces. Rejects the whole message if it can't fit right now,
// which includes any message larger than MAX_NOTIFICATIONS_QUEUE chunks (about 1.9 KB):
// use Notifier_Post_buffer_wait() from core 1 for those.
//
// Returns false if nothing was queued or the message was truncated.
//
PUBLIC bool Notifier_Post_buffer(int slot, uint16_t attr_handle, const char* buffer, uint16_t buffer_size)
{
    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized || !attr_handle || !buffer || !buffer_size) { return false; }

    // Read the generation BEFORE checking the handle. If the slot is freed and reused after
    // this read, the chunks carry the old generation and the sender discards them. (Reading
    // it after the check let a reused slot hand the old client's data to the new client.)
    uint32_t gen = Conn_Gen(slot);
    __dmb();                                    // Order the gen read before the handle read.

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID) { return false; }

    // Reject the whole message up front if it clearly can't fit, so the receiver doesn't get
    // a truncated message. (Racy against other producers, so the per-chunk check is still needed.)
    uint32_t chunks = ((uint32_t)buffer_size + NOTIFICATION_CHUNK_SIZE - 1) / NOTIFICATION_CHUNK_SIZE;

    if ((queue_get_level(&s->queue) + chunks) > MAX_NOTIFICATIONS_QUEUE)
    {
        notifier_count_drop(s);
        return false;
    }

    bool queued = post_chunks(s, gen, attr_handle, &buffer, &buffer_size);

    if (buffer_size) { notifier_count_drop(s); }          // Lost a race with another producer.

    // Kick the pipeline whenever ANYTHING was queued, even on a partial post.
    if (queued) { notifier_schedule(s); }

    return buffer_size == 0;
}


// Core 1. Same as Notifier_Post_buffer(), but a message of any size is accepted: when the
// slot's queue is full it waits for core 0 to drain it, up to timeout_ms. Returns false if
// the client disconnected or the wait timed out; part of the message may already have
// been sent in that case.
//
// On core 0 this falls back to the non-blocking version, because core 0 is what drains
// the queues and waiting there would deadlock.
//
PUBLIC bool Notifier_Post_buffer_wait(int slot, uint16_t attr_handle, const char* buffer,
                                      uint16_t buffer_size, uint32_t timeout_ms)
{
    if (get_core_num() == 0) { return Notifier_Post_buffer(slot, attr_handle, buffer, buffer_size); }

    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized || !attr_handle || !buffer || !buffer_size) { return false; }

    uint32_t gen = Conn_Gen(slot);
    __dmb();

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID) { return false; }

    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);

    while (true)
    {
        post_chunks(s, gen, attr_handle, &buffer, &buffer_size);

        // Always kick: either everything is queued, or the queue is full and core 0 must drain it.
        notifier_schedule(s);

        if (!buffer_size) { return true; }

        // Gone, or the slot was reused by a new client: stop rather than feed the wrong one.
        if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID || Conn_Gen(slot) != gen) { return false; }

        if (best_effort_wfe_or_timeout(deadline))       // Timed out.
        {
            notifier_count_drop(s);
            return false;
        }
    }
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

    // This callback may belong to a previous occupant of the slot. Retire the
    // request first, then compare its identity before touching the current link.
    hci_con_handle_t requested_handle = s->requested_handle;
    uint32_t requested_gen = s->requested_gen;
    s->requested = false;
    s->requested_handle = HCI_CON_HANDLE_INVALID;

    // Atomically take the count; producers may continue posting on either core.
    uint32_t dropped = notifier_take_drops(s);
    if (dropped)
    {
        DBG(0, DEBUG_BLUETOOTH,
            "slot %d: %lu message(s) dropped (queue full or timed out).\n",
            slot, (unsigned long)dropped);
    }

    hci_con_handle_t handle = Conn_Handle(slot);
    uint32_t current_gen = Conn_Gen(slot);

    // A callback registered for an earlier connection must never be used as the
    // send opportunity for a newly allocated link. Re-request against the new
    // handle instead. The queued data remains generation-tagged.
    if (handle == HCI_CON_HANDLE_INVALID) { return; }
    if (requested_handle != handle || requested_gen != current_gen)
    {
        notifier_request_send(s);
        return;
    }

    notification_buff_t* note = &s->current;

    // A chunk left over from a previous occupant of this slot must never reach the new client.
    if (note->length && note->gen != Conn_Gen(slot)) { note->length = 0; note->offset = 0; }

    // Get the next live chunk if necessary, skipping stale ones.
    while (!note->length)
    {
        if (!queue_try_remove(&s->queue, note)) { return; }

        __sev();                                // Space freed: wake a core 1 producer waiting for room.

        if (note->gen != Conn_Gen(slot)) { note->length = 0; }
    }

    // The client turned notifications off while this was queued. Sending would fail, and
    // retrying wouldn't help, so discard the chunk and carry on with the rest of the queue.
    if (!nus_service_notify_enabled(slot, note->handle))
    {
        note->length = 0;
        note->offset = 0;

        if (!queue_is_empty(&s->queue)) { notifier_request_send(s); }
        return;
    }

    uint32_t mtu = att_server_get_mtu(handle);
    Last_MTU = mtu;

    if (mtu <= 3)
    {
        DBG(0, DEBUG_BLUETOOTH, "slot %d invalid MTU=%lu\n", slot, (unsigned long)mtu);
        note->length = 0;                // Drop it rather than stall the pipeline.
        note->offset = 0;

        if (!queue_is_empty(&s->queue)) { notifier_request_send(s); }
        return;
    }

    uint16_t payload   = (uint16_t)(mtu - 3);
    uint16_t remaining = note->length - note->offset;
    uint16_t send_size = (remaining > payload) ? payload : remaining;

    int err = att_server_notify(handle, note->handle, note->buffer + note->offset, send_size);

    DBG(0, DEBUG_NOTIFY, "NOTIFY SEND slot=%d handle=0x%04x len=%u data='%.*s' err=%d\n", slot, handle, send_size, (int)send_size, note->buffer + note->offset, err);

    if (err)
    {
        if ((err == BTSTACK_ACL_BUFFERS_FULL) || (err == ERROR_CODE_COMMAND_DISALLOWED))
        {
            notifier_request_send(s);    // Transient: keep 'current' and ask again.
            return;
        }

        // Anything else won't fix itself by retrying. Drop this chunk so the rest of the
        // queue isn't blocked.
        DBG(0, DEBUG_BLUETOOTH, "slot %d notify=%d\n", slot, err);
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
