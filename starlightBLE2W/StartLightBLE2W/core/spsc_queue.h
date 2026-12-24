// File: spsc_queue.h
//
// Lock-free single-producer / single-consumer queue between the cores.
//
//   Core 0 (BTstack thread):  ble_rx(), ble_session_event()   -- the only producer.
//   Core 1 (shell):           consume()                       -- the only consumer.
//
// Every message is tagged with the connection slot it belongs to, and with that
// slot's generation (Conn_Gen) at the time it was queued. Session OPEN and CLOSE
// travel through the same queue as the data, so the consumer sees a client's
// events strictly in order: no DATA after its CLOSE, and the next client's OPEN
// always follows the previous client's CLOSE.

#ifndef SPSC_QUEUE_H
#define SPSC_QUEUE_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "conn.h"       // MAX_CONNECTIONS, CONN_NONE.

typedef enum
{
    SPSC_OPEN,          // A client connected in this slot. No data.
    SPSC_DATA,          // Bytes written by the client.
    SPSC_CLOSE          // The client in this slot disconnected. No data.

} spsc_type_t;


// Called by consume() for each message. 'gen' is the slot's generation when the
// message was queued: the consumer ignores DATA whose gen differs from its OPEN's.
// 'data' is valid only during the call. It is NULL-free but not NUL-terminated.
typedef void (*packet_processor_t)(spsc_type_t type, int slot, uint32_t gen, const char* data, uint16_t len);


extern void spsc_queue_init(void);

// Core 0 only. Queue client data for the shell. Splits writes larger than a buffer.
// Waits briefly for space, then drops the data and counts it. Returns false if any part was dropped.
extern bool ble_rx(int slot, const char* data, size_t len);

// Core 0 only. Queue SPSC_OPEN (on connect) or SPSC_CLOSE (on disconnect). Waits
// longer than data does, since losing one of these would leave a stale session.
extern bool ble_session_event(spsc_type_t type, int slot);

// Number of data chunks dropped because core 1 didn't free a buffer in time.
extern uint32_t spsc_rx_dropped(void);

// Core 1 only. Handles at most one message per call. Returns true if one was
// handled, false if the queue was empty, so callers can drain with:
//     while (consume(processor)) { }
extern bool consume(packet_processor_t processor);

#endif // SPSC_QUEUE_H


// End of file: spsc_queue.h
