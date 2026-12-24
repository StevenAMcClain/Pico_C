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
#include "nus_service.h"                // nus_service_notify_enabled()


#define NOTIFIER_RETRY_MS 20
#define NOTIFIER_REQUEST_WATCHDOG_MS 1000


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
    critical_section_t producer_lock;

    queue_t queue;                   // Producers: any core. Consumer: BTstack thread.

    notification_buff_t current;     // BTstack thread only.

    btstack_context_callback_registration_t task_reg;   // Run-loop hop (core 0).
    btstack_context_callback_registration_t send_reg;   // ATT "can send" request.

    bool pending;                    // task_reg registered, not yet run. Protected by lock.
    bool requested;                  // send_reg registered with ATT. BTstack thread only.
    hci_con_handle_t requested_handle; // Link for which the outstanding request was made.
    uint32_t requested_gen;           // Slot generation for that request.

    uint32_t dropped;                // Protected by notifier_lock.

    btstack_timer_source_t retry_timer;
    bool retry_pending;             // BTstack thread only    

    // Protected by notifier_lock.
    uint32_t partial_messages;

    // BTstack thread only.
    btstack_timer_source_t request_watchdog;
    bool watchdog_pending;
    uint32_t watchdog_gen;
    hci_con_handle_t watchdog_handle;

    // Protected by producer_lock.
    // Zero means notification posting is disabled for this slot.
    uint32_t admission_gen;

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


PRIVATE void notifier_count_partial(slot_t* s)
{
    critical_section_enter_blocking(&notifier_lock);
    ++s->partial_messages;
    critical_section_exit(&notifier_lock);
}


PRIVATE uint32_t notifier_take_partials(slot_t* s)
{
    critical_section_enter_blocking(&notifier_lock);

    uint32_t count = s->partial_messages;
    s->partial_messages = 0;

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

PRIVATE void notifier_request_send(slot_t* s);

PRIVATE void notifier_retry_cb(btstack_timer_source_t* timer)
{
    slot_t* s = btstack_run_loop_get_timer_context(timer);

    if (!s) { return; }

    s->retry_pending = false;

    int slot = (int)(s - slots);

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID)
    {
        return;
    }

    if (s->requested)
    {
        return;
    }

    // Nothing left to transmit.
    if (!s->current.length && queue_is_empty(&s->queue))
    {
        return;
    }

    notifier_request_send(s);
}

PRIVATE void notifier_schedule_retry(slot_t* s)
{
    if (s->retry_pending)
    {
        return;
    }

    s->retry_pending = true;

    btstack_run_loop_set_timer(
        &s->retry_timer,
        NOTIFIER_RETRY_MS
    );

    btstack_run_loop_add_timer(&s->retry_timer);
}


PRIVATE void notifier_watchdog_cancel(slot_t* s)
{
    if (!s->watchdog_pending)
    {
        return;
    }

    btstack_run_loop_remove_timer(&s->request_watchdog);
    s->watchdog_pending = false;
}


PRIVATE void notifier_watchdog_cb(btstack_timer_source_t* timer)
{
    slot_t* s = btstack_run_loop_get_timer_context(timer);

    if (!s)
    {
        return;
    }

    s->watchdog_pending = false;

    // The request has already completed.
    if (!s->requested)
    {
        return;
    }

    // The watchdog belongs to an obsolete request.
    if (s->requested_handle != s->watchdog_handle ||
        s->requested_gen != s->watchdog_gen)
    {
        return;
    }

    int slot = (int)(s - slots);

    DBG(0, DEBUG_BLUETOOTH,
        "Notifier slot %d: callback still pending "
        "handle=0x%04x gen=%lu\n",
        slot,
        s->requested_handle,
        (unsigned long)s->requested_gen);

    // BTstack still owns send_reg.
    // Never clear requested or reuse the registration here.

    // Continue monitoring until BTstack invokes the callback.
    btstack_run_loop_set_timer(
        &s->request_watchdog,
        NOTIFIER_REQUEST_WATCHDOG_MS
    );

    s->watchdog_pending = true;
    btstack_run_loop_add_timer(&s->request_watchdog);
}


PRIVATE void notifier_watchdog_start(slot_t* s)
{
    notifier_watchdog_cancel(s);

    s->watchdog_handle = s->requested_handle;
    s->watchdog_gen = s->requested_gen;

    s->watchdog_pending = true;

    btstack_run_loop_set_timer(
        &s->request_watchdog,
        NOTIFIER_REQUEST_WATCHDOG_MS
    );

    btstack_run_loop_add_timer(&s->request_watchdog);
}


PRIVATE void notifier_send_cb(void* context);

PRIVATE void notifier_request_send(slot_t* s)
{
    if (s->requested)
    {
        return;
    }

    int slot = (int)(s - slots);

    hci_con_handle_t handle = Conn_Handle(slot);

    if (handle == HCI_CON_HANDLE_INVALID)
    {
        return;
    }

    if (!s->current.length && queue_is_empty(&s->queue))
    {
        return;
    }

    uint32_t gen = Conn_Gen(slot);

    s->requested = true;
    s->requested_handle = handle;
    s->requested_gen = gen;

    uint8_t status =
        att_server_request_to_send_notification(
            &s->send_reg,
            handle
        );

    if (status == ERROR_CODE_SUCCESS)
    {
        if (s->retry_pending)
        {
            btstack_run_loop_remove_timer(&s->retry_timer);
            s->retry_pending = false;
        }

        // BTstack may invoke the callback synchronously.
        // Start the watchdog only if this request is still pending.
        if (s->requested &&
            s->requested_handle == handle &&
            s->requested_gen == gen)
        {
            notifier_watchdog_start(s);
        }

        return;
    }

    s->requested = false;
    s->requested_handle = HCI_CON_HANDLE_INVALID;

    if (status == ERROR_CODE_UNKNOWN_CONNECTION_IDENTIFIER)
    {
        DBG(0, DEBUG_BLUETOOTH,
            "Notifier slot %d: unknown connection 0x%04x\n",
            slot, handle);
        return;
    }

    DBG(0, DEBUG_BLUETOOTH,
        "Notifier slot %d: request failed (%u), retry in %u ms\n",
        slot,
        status,
        NOTIFIER_RETRY_MS);

    notifier_schedule_retry(s);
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

#include "app_spinlocks.h"

PUBLIC void Notifier_Initialize(void)
{
    if (notifier_initialized)
    {
        for (int i = 0; i < MAX_CONNECTIONS; ++i)
        {
            Notifier_Reset(i);
        }
        return;
    }

    // Reserve each application spinlock exactly once.
    spin_lock_claim(APP_SPINLOCK_NOTIFIER_GLOBAL);
    spin_lock_claim(APP_SPINLOCK_NOTIFIER_PRODUCER);
    spin_lock_claim(APP_SPINLOCK_NOTIFIER_QUEUE);

    critical_section_init_with_lock_num(
        &notifier_lock,
        APP_SPINLOCK_NOTIFIER_GLOBAL
    );

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        slot_t* s = &slots[i];

        s->partial_messages = 0;
        s->admission_gen = 0;

        s->watchdog_pending = false;
        s->watchdog_gen = 0;
        s->watchdog_handle = HCI_CON_HANDLE_INVALID;

        btstack_run_loop_set_timer_handler(
            &s->request_watchdog,
            notifier_watchdog_cb
        );

        btstack_run_loop_set_timer_context(
            &s->request_watchdog,
            s
        );

        critical_section_init_with_lock_num(
            &s->producer_lock,
            APP_SPINLOCK_NOTIFIER_PRODUCER
        );

        queue_init_with_spinlock(
            &s->queue,
            sizeof(notification_buff_t),
            MAX_NOTIFICATIONS_QUEUE,
            APP_SPINLOCK_NOTIFIER_QUEUE
        );

        s->task_reg.callback = notifier_task_handler;
        s->task_reg.context = s;

        s->send_reg.callback = notifier_send_cb;
        s->send_reg.context = s;

        s->retry_pending = false;

        btstack_run_loop_set_timer_handler(
            &s->retry_timer,
            notifier_retry_cb
        );

        btstack_run_loop_set_timer_context(
            &s->retry_timer,
            s
        );
    }

    notifier_initialized = true;
}


// PUBLIC void Notifier_Initialize(void)
// {
//     if (notifier_initialized)       // Re-init: don't leak the queues, just flush them.
//     {
//         for (int i = 0; i < MAX_CONNECTIONS; ++i) { Notifier_Reset(i); }
//         return;
//     }
   
//     critical_section_init(&notifier_lock);

//     for (int i = 0; i < MAX_CONNECTIONS; ++i)
//     {
//         slot_t* s = &slots[i];

//         s->partial_messages = 0;
//         s->admission_gen = 0;

//         s->watchdog_pending = false;
//         s->watchdog_gen = 0;
//         s->watchdog_handle = HCI_CON_HANDLE_INVALID;

//         btstack_run_loop_set_timer_handler(&s->request_watchdog, notifier_watchdog_cb);
//         btstack_run_loop_set_timer_context(&s->request_watchdog, s);

//         critical_section_init(&s->producer_lock);

//         queue_init(&s->queue, sizeof(notification_buff_t), MAX_NOTIFICATIONS_QUEUE);

//         s->task_reg.callback = notifier_task_handler;
//         s->task_reg.context  = s;

//         s->send_reg.callback = notifier_send_cb;
//         s->send_reg.context  = s;

//         s->retry_pending = false;

//         btstack_run_loop_set_timer_handler(&s->retry_timer, notifier_retry_cb);
//         btstack_run_loop_set_timer_context(&s->retry_timer, s);
//     }

//     notifier_initialized = true;
// }


PUBLIC void Notifier_Activate(int slot)
{
    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized)
    {
        return;
    }

    critical_section_enter_blocking(&s->producer_lock);

    hci_con_handle_t handle = Conn_Handle(slot);

    s->admission_gen =
        (handle != HCI_CON_HANDLE_INVALID)
            ? Conn_Gen(slot)
            : 0;

    critical_section_exit(&s->producer_lock);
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
    notification_buff_t drain;

    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized)
    {
        return;
    }

    // Core 0 only.

    // Cancel any scheduled notification retry.
    if (s->retry_pending)
    {
        btstack_run_loop_remove_timer(&s->retry_timer);
        s->retry_pending = false;
    }

    // Serialize reset with all notification producers.
    critical_section_enter_blocking(&s->producer_lock);

    // Disable notification admission immediately.
    // Notifier_Activate() must explicitly re-enable it.
    s->admission_gen = 0;

    // Discard any partially transmitted notification.
    s->current.length = 0;
    s->current.offset = 0;

    // Drain queued notifications while producers are excluded.
    while (queue_try_remove(&s->queue, &drain))
    {
    }

    critical_section_exit(&s->producer_lock);

    // Reset diagnostic counters.
    (void)notifier_take_drops(s);
    (void)notifier_take_partials(s);

    // Reset is only called at a link boundary (new connection or disconnect).
    // BTstack discards pending "can send" registrations when a link drops, so
    // notifier_send_cb() may never run. Retire the request here, otherwise
    // 'requested' stays true and the slot never sends again.
    notifier_watchdog_cancel(s);
    s->requested        = false;
    s->requested_handle = HCI_CON_HANDLE_INVALID;

    // Wake producers waiting for queue capacity.
    // They will recheck admission_gen before inserting.
    __sev();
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


PUBLIC bool Notifier_Post_buffer(int slot,
                                 uint16_t attr_handle,
                                 const char* buffer,
                                 uint16_t buffer_size)
{
    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized ||
        !attr_handle || !buffer || !buffer_size)
    {
        return false;
    }

    // Capture the connection generation before checking the handle.
    uint32_t gen = Conn_Gen(slot);
    __dmb();

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID)
    {
        return false;
    }

    // Number of queue entries required for the complete message.
    uint32_t chunks =
        ((uint32_t)buffer_size + NOTIFICATION_CHUNK_SIZE - 1) /
        NOTIFICATION_CHUNK_SIZE;

    bool success = false;

    // Serialize producers and coordinate with Notifier_Reset().
    critical_section_enter_blocking(&s->producer_lock);

    // Admission must be enabled for this exact connection generation.
    bool valid =
        s->admission_gen == gen &&
        Conn_Gen(slot) == gen &&
        Conn_Handle(slot) != HCI_CON_HANDLE_INVALID;

    if (valid)
    {
        uint32_t available =
            MAX_NOTIFICATIONS_QUEUE - queue_get_level(&s->queue);

        // All-or-nothing admission.
        if (chunks <= available)
        {
            const char* ptr = buffer;
            uint16_t remaining = buffer_size;

            post_chunks(s, gen, attr_handle, &ptr, &remaining);

            success = (remaining == 0);
        }
    }

    critical_section_exit(&s->producer_lock);

    if (!success)
    {
        notifier_count_drop(s);
    }
    else
    {
        // Wake the BTstack notification consumer.
        notifier_schedule(s);
    }

    return success;
}


// Safe from either core. Never waits. Copies the data and splits it into
// NOTIFICATION_CHUNK_SIZE pieces. Rejects the whole message if it can't fit right now,
// which includes any message larger than MAX_NOTIFICATIONS_QUEUE chunks (about 1.9 KB):
// use Notifier_Post_buffer_wait() from core 1 for those.
//
// Returns false if nothing was queued or the message was truncated.
//
// PUBLIC bool Notifier_Post_buffer(int slot, uint16_t attr_handle, const char* buffer, uint16_t buffer_size)
// {
//     slot_t* s = slot_ptr(slot);

//     if (!s || !notifier_initialized || !attr_handle || !buffer || !buffer_size) { return false; }

//     // Read the generation BEFORE checking the handle. If the slot is freed and reused after
//     // this read, the chunks carry the old generation and the sender discards them. (Reading
//     // it after the check let a reused slot hand the old client's data to the new client.)
//     uint32_t gen = Conn_Gen(slot);
//     __dmb();                                    // Order the gen read before the handle read.

//     if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID) { return false; }

//     // Reject the whole message up front if it clearly can't fit, so the receiver doesn't get
//     // a truncated message. (Racy against other producers, so the per-chunk check is still needed.)
//     uint32_t chunks = ((uint32_t)buffer_size + NOTIFICATION_CHUNK_SIZE - 1) / NOTIFICATION_CHUNK_SIZE;

//     if ((queue_get_level(&s->queue) + chunks) > MAX_NOTIFICATIONS_QUEUE)
//     {
//         notifier_count_drop(s);
//         return false;
//     }

//     bool queued = post_chunks(s, gen, attr_handle, &buffer, &buffer_size);

//     if (buffer_size) { notifier_count_drop(s); }          // Lost a race with another producer.

//     // Kick the pipeline whenever ANYTHING was queued, even on a partial post.
//     if (queued) { notifier_schedule(s); }

//     return buffer_size == 0;
// }


// Core 1. Same as Notifier_Post_buffer(), but a message of any size is accepted: when the
// slot's queue is full it waits for core 0 to drain it, up to timeout_ms. Returns false if
// the client disconnected or the wait timed out; part of the message may already have
// been sent in that case.
//
// On core 0 this falls back to the non-blocking version, because core 0 is what drains
// the queues and waiting there would deadlock.
//
PUBLIC bool Notifier_Post_buffer_wait(
    int slot,
    uint16_t attr_handle,
    const char* buffer,
    uint16_t buffer_size,
    uint32_t timeout_ms)
{
    if (get_core_num() == 0)
    {
        return Notifier_Post_buffer(
            slot, attr_handle, buffer, buffer_size);
    }

    slot_t* s = slot_ptr(slot);

    if (!s || !notifier_initialized ||
        !attr_handle || !buffer || !buffer_size)
    {
        return false;
    }

    uint32_t gen = Conn_Gen(slot);
    __dmb();

    if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID)
    {
        return false;
    }

    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);

    bool queued_any = false;

    while (true)
    {
        // Reject disconnected or reused slots before insertion.
        if (Conn_Handle(slot) == HCI_CON_HANDLE_INVALID ||
            Conn_Gen(slot) != gen)
        {
            if (queued_any)
            {
                notifier_count_partial(s);
            }

            return false;
        }

        critical_section_enter_blocking(&s->producer_lock);

        // Repeat validation while holding the producer lock.
        // This protects against changes observed while waiting
        // to acquire the lock.
        bool valid = s->admission_gen == gen 
                  && Conn_Gen(slot) == gen 
                  && Conn_Handle(slot) != HCI_CON_HANDLE_INVALID;

        bool queued = false;

        if (valid)
        {
            queued = post_chunks(
                s, gen, attr_handle, &buffer, &buffer_size);
        }

        critical_section_exit(&s->producer_lock);

        queued_any |= queued;

        if (queued)
        {
            notifier_schedule(s);
        }

        if (!valid)
        {
            if (queued_any)
            {
                notifier_count_partial(s);
            }

            return false;
        }

        if (buffer_size == 0)
        {
            return true;
        }

        if (best_effort_wfe_or_timeout(deadline))
        {
            notifier_count_drop(s);

            if (queued_any)
            {
                notifier_count_partial(s);
            }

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

    notifier_watchdog_cancel(s);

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
        DBG(0, DEBUG_BLUETOOTH, "slot %d: %lu message(s) dropped (queue full or timed out).\n", slot, (unsigned long)dropped);
    }

    uint32_t partial = notifier_take_partials(s);

    if (partial)
    {
        DBG(0, DEBUG_BLUETOOTH, "slot %d: %lu partial message(s)\n", slot, (unsigned long)partial);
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
