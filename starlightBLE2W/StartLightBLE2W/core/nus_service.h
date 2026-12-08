// File: nus_service.h
//
// Nordic UART Service (NUS) interface layer.
// -------------------------------------------
// This module exposes a BLE "UART-like" data channel using the standard
// Nordic UART Service UUIDs. It provides a simple read/write abstraction
// so higher-level code can treat BLE traffic as a byte stream.
//
// The service consists of three characteristics:
//
//   - RX characteristic (Write / Write Without Response)
//       Client -> Server data path
//
//   - TX characteristic (Notify)
//       Server -> Client replies to commands
//
//   - Event stream characteristic (Notify)
//       Server -> Client asynchronous events (watcher output)
//
// Multiple clients can be connected at once. Each connection has a slot
// (see conn.h), and the notification-enable state (CCCD) of both notify
// characteristics is kept per slot. A new client always starts with
// notifications off.
//
// The functions below integrate NUS into the dynamic ATT dispatch system
// used by the rest of the I/O service framework. They allow BTstack to
// route ATT read/write requests to the NUS handlers and allow the NUS
// module to push notifications back to clients.
//
// NUS_MAX_LEN defines the maximum payload size accepted by the RX handler.
// (244 bytes (or MTU minus 3 bytes) is the maximum ATT payload after MTU expansion on most BLE stacks.)

#ifndef NUS_SERVICE_H
#define NUS_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include <btstack.h>    // For handle_t.

#include "conn.h"       // For MAX_CONNECTIONS, CONN_NONE.

#define NUS_MAX_LEN 244     // Maximum RX payload length accepted by NUS.


// Initialize the Nordic UART Service and register its characteristics
// with the ATT database. Must be called once during BLE startup.
extern void nus_service_initialize(void);


// Returns true if the given ATT handle belongs to the NUS service.
// Used by the dispatcher to route ATT operations to NUS handlers.
extern bool nus_service_handle_match(handle_t handle);


// Clear the slot's notification-enable flags. Core 0 only. Call on
// connect and on disconnect so a new client never inherits the old
// client's subscriptions.
extern void nus_service_reset(int slot);


// Handle an incoming ATT Write or Write Without Response from the client
// in 'slot'. Covers the RX characteristic (data is passed to the shell) and
// the CCCDs of the two notify characteristics. Returns ATT_ERROR_SUCCESS on
// success or an ATT error code.
extern int nus_service_write(int slot,
                             handle_t attribute_handle,
                             uint16_t transaction_mode,
                             uint16_t offset,
                             uint8_t *buffer,
                             uint16_t buffer_size);


// Handle an ATT Read request from the client in 'slot'. Only the CCCDs are
// readable: fills 'buffer' with the slot's 2-byte little-endian value and
// returns 2. 'buffer' may be NULL when BTstack is only asking for the length.
extern uint16_t nus_service_read(int slot,
                                 handle_t attribute_handle,
                                 uint16_t offset,
                                 uint8_t *buffer,
                                 uint16_t buffer_size);


// Send to one client's TX characteristic. Dropped if that client has not
// enabled TX notifications. size 0 means NUL-terminated string.
extern void Post_Output_To(int slot, const char *buffer, uint16_t size);


// Reply to the session running the current command (Shell_Current_Slot).
// With no current command, sends to every subscribed client.
extern void Post_Output(const char *buffer, uint16_t size);

// Send to the event characteristic of every client that has enabled it.
extern void Post_Event(const char *buffer, uint16_t size);


extern void Post_Event_To(int slot, const char* buffer, uint16_t size);


// True if the client in 'slot' has enabled notifications on the characteristic with this
// value handle. Any core.
extern bool nus_service_notify_enabled(int slot, uint16_t value_handle);


// Same as Post_Output() / Post_Event() but never wait for queue space: if a client's queue is
// full the message is dropped (and counted by the notifier). For diagnostics such as error and
// watcher dumps, which must not stall the code that posted them.
extern void Post_Output_Nowait(const char *buffer, uint16_t size);
extern void Post_Event_Nowait(const char *buffer, uint16_t size);

#endif // NUS_SERVICE_H

// End of file: nus_service.h
