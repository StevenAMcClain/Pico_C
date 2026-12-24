// File: notifier.h

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Wait budget for a producer on core 1 when a slot's queue is full (the client or link is slow).
#define NOTIFIER_WAIT_MS 250

// Core 1 only (falls back to Notifier_Post_buffer() on core 0). Like Notifier_Post_buffer(),
// but a message of any size is accepted: when the slot's queue is full it waits for core 0
// to drain it, up to timeout_ms. Returns false if the client disconnected or the wait timed
// out; in that case part of the message may already have been sent.
extern bool Notifier_Post_buffer_wait(int slot, uint16_t attr_handle, const char* buffer,
                                      uint16_t buffer_size, uint32_t timeout_ms);

// Per-connection notification queues. 'slot' is a connection slot from conn.h
// (0 .. MAX_CONNECTIONS-1); 'attr_handle' is the ATT characteristic value handle.

// Call once from BLECore_main() on core 0, before any connection can exist.
extern void Notifier_Initialize(void);

// Core 0 only. Discards everything queued for the slot. Call on connect and on disconnect.
extern void Notifier_Reset(int slot);

// Safe from either core. Copies the data and splits it into MTU-sized chunks.
// Returns false if nothing was queued or the message was truncated.
extern bool Notifier_Post_buffer(int slot, uint16_t attr_handle, const char* buffer, uint16_t buffer_size);

// Same, for a NUL-terminated string (the NUL is not sent).
extern void Notifier_Post_String(int slot, uint16_t attr_handle, const char* str);

// Posts to every connected slot. Does not check CCCDs: use Notifier_Post_buffer()
// per slot when only subscribed clients should receive it.
extern void Notifier_Broadcast(uint16_t attr_handle, const char* buffer, uint16_t buffer_size);

extern void Notifier_Activate(int slot);

// End of file: notifier.h
