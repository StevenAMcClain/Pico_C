// File: spsc_queue.c

#include "common.h"
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.

#include <hardware/sync.h>
#include <pico/time.h>

// #include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "conn.h"


#define BUF_COUNT 32   // Must be a power of 2. A ring holds BUF_COUNT - 1 items.
#define BUF_SIZE  256

#define DATA_WAIT_MS    50      // Input is dropped (and counted) if core 1 doesn't free a buffer in time.
#define CONTROL_WAIT_MS 10      // Lifecycle events have reserved buffers; never stall BTstack for 1 s.
#define CONTROL_RESERVE  2      // Keep two pool buffers unavailable to DATA traffic.

PRIVATE char     buf_pool[BUF_COUNT][BUF_SIZE];
PRIVATE uint16_t buf_len [BUF_COUNT];
PRIVATE uint8_t  buf_type[BUF_COUNT];
PRIVATE uint8_t  buf_slot[BUF_COUNT];
PRIVATE uint32_t buf_gen [BUF_COUNT];

typedef struct
{
    uint8_t items[BUF_COUNT];

    volatile uint32_t head;    // producer writes
    volatile uint32_t tail;    // consumer reads

} spsc_t;

PRIVATE spsc_t free_list;      // Buffer indices. Producer: core1 (release). Consumer: core0 (allocate).
PRIVATE spsc_t queue;          // Filled buffers.  Producer: core0.          Consumer: core1.

PRIVATE volatile uint32_t rx_data_dropped = 0;
PRIVATE volatile uint32_t rx_control_failed = 0;

PRIVATE void init_free_list(void)
{
    _Static_assert((BUF_COUNT & (BUF_COUNT - 1)) == 0, "BUF_COUNT must be power of 2");

    free_list.head = 0;
    free_list.tail = 0;

    for (uint8_t i = 0; i < (BUF_COUNT - 1); i++)
    {
        free_list.items[i] = i;
        free_list.head = (free_list.head + 1) & (BUF_COUNT - 1);
    }
}


PRIVATE inline bool free_pop(uint8_t* idx, bool control)
{
    uint32_t head = free_list.head;
    uint32_t tail = free_list.tail;

    uint32_t available = (head - tail) & (BUF_COUNT - 1);

    // Keep two buffers available for OPEN/CLOSE events.
    if (available == 0) { return false; }

    if (!control && available <= CONTROL_RESERVE)
    {
        return false;
    }

    __dmb();    // Order the head check before reading the item.
    *idx = free_list.items[tail];

    __dmb();
    free_list.tail = (tail + 1u) & (BUF_COUNT - 1u);

    return true;
}

// PRIVATE inline bool free_pop(uint8_t* idx)
// {
//     if (free_list.tail == free_list.head) { return false; }

//     *idx = free_list.items[free_list.tail];
//     __dmb();
//     free_list.tail = (free_list.tail + 1) & (BUF_COUNT - 1);

//     return true;
// }


PRIVATE inline bool free_push(uint8_t idx)
{
    uint32_t next = (free_list.head + 1) & (BUF_COUNT - 1);

    if (next == free_list.tail) { return false; }     // Full (should never happen).

    free_list.items[free_list.head] = idx;
    __dmb();
    free_list.head = next;

    return true;
}


// Core 1: return a buffer to the pool, then wake core 0 if it is waiting for one.
// The wake must come AFTER the push, or core 0 can wake, see nothing, and sleep again.
PRIVATE void release_buffer(uint8_t idx)
{
    while (!free_push(idx)) { tight_loop_contents(); }    // Should never block.

    __sev();
}


PRIVATE bool spsc_push(spsc_t* q, uint8_t idx)
{
    uint32_t next = (q->head + 1) & (BUF_COUNT - 1);

    if (next == q->tail) { return false; }

    q->items[q->head] = idx;
    __dmb();
    q->head = next;

    return true;
}


PRIVATE bool spsc_pop(spsc_t* q, uint8_t* idx)
{
    if (q->tail == q->head) { return false; }

    __dmb();    // Order the head check before reading the item.
    *idx = q->items[q->tail];
    __dmb();
    q->tail = (q->tail + 1) & (BUF_COUNT - 1);

    return true;
}


// Core 0 only. Copies one message into a pooled buffer and queues it for core 1.
PRIVATE bool post(spsc_type_t type, int slot, const char* data, size_t len, uint32_t wait_ms)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS || len > BUF_SIZE) return false;
    if (len && !data) return false;
    if (type != SPSC_OPEN && type != SPSC_DATA && type != SPSC_CLOSE) return false;
    if (type != SPSC_DATA && len != 0) return false;

    bool control = (type == SPSC_OPEN || type == SPSC_CLOSE);
    absolute_time_t deadline = make_timeout_time_ms(wait_ms);
    uint8_t idx;

    while (!free_pop(&idx, control))
    {
        if (best_effort_wfe_or_timeout(deadline))
        {
            if (type == SPSC_DATA) { ++rx_data_dropped;   }
            else                   { ++rx_control_failed; }
            return false;
        }
    }

    if (len) { memcpy(buf_pool[idx], data, len); }

    buf_len [idx] = (uint16_t)len;
    buf_type[idx] = (uint8_t)type;
    buf_slot[idx] = (uint8_t)slot;
    buf_gen [idx] = Conn_Gen(slot);         // Stamped here, on the producing side.

    bool pushed = spsc_push(&queue, idx);

    if (!pushed)
    {
        // This violates the queue's ownership invariant.
        // Do not continue as if the message was accepted.
        panic("SPSC queue invariant violated");
    }

    __sev();

    return true;
}


// -----------------------------------------------------------------------------
// Core 0 (BTstack thread)
// -----------------------------------------------------------------------------

// Client data. Splits writes larger than a buffer. Returns false if any part was dropped.
PUBLIC bool ble_rx(int slot, const char* data, size_t len)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS) return false;
    if ((len > BUF_SIZE) || (len && !data)) { return false; }
    if (len == 0) return true;

    return post(SPSC_DATA, slot, data, len, DATA_WAIT_MS);
    // bool ok = true;

    // for (size_t offset = 0; offset < len; )
    // {
    //     size_t chunk = len - offset;
    //     if (chunk > BUF_SIZE) { chunk = BUF_SIZE; }

    //     if (!post(SPSC_DATA, slot, data + offset, chunk, DATA_WAIT_MS)) { ok = false; }

    //     offset += chunk;
    // }

    // return ok;
}


// Session lifecycle: SPSC_OPEN on connect, SPSC_CLOSE on disconnect. They travel through
// the same queue as the data, so core 1 sees them in order. DATA cannot consume the final
// CONTROL_RESERVE free buffers, preserving capacity for lifecycle events. A very short
// bounded wait remains if both reserved buffers are already occupied.
PUBLIC bool ble_session_event(spsc_type_t type, int slot)
{
    return post(type, slot, NULL, 0, CONTROL_WAIT_MS);
}


PUBLIC uint32_t spsc_rx_dropped(void) { return rx_data_dropped; }


// -----------------------------------------------------------------------------
// Core 1 (shell)
// -----------------------------------------------------------------------------

// Handles at most one message per call.
PUBLIC bool consume(packet_processor_t processor)
{
    if (!processor) return false;

    uint8_t idx;
    if (!spsc_pop(&queue, &idx)) return false;

    processor((spsc_type_t)buf_type[idx], buf_slot[idx], buf_gen[idx],
              buf_pool[idx], buf_len[idx]);
    release_buffer(idx);
    return true;
}


PUBLIC void spsc_queue_init(void)
{
    queue.head = queue.tail = 0;

    init_free_list();
}


// End of file: spsc_queue.c
