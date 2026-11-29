// File: notifier.h

#pragma once

#include <stdbool.h>
#include <stdint.h>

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


// End of file: notifier.h
