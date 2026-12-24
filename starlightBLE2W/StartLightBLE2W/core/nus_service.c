// File: nus_service.c

#include "common.h"
#include "nus_service.h"

#include <stdio.h>
#include <string.h>

#include <ble/att_server.h>
#include <ble/att_db_util.h>
#include <hardware/sync.h>

#include "conn.h"
#include "notifier.h"
#include "shell.h"
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.


// -----------------------------------------------------------------------------
// Nordic UART Service UUIDs (128-bit)
// -----------------------------------------------------------------------------

#define NUS_UUID(id) { 0x6E, 0x40, 0x00, (id), 0xB5, 0xA3, 0xF3, 0x93, \
                       0xE0, 0xA9, 0xE5, 0x0E, 0x24, 0xDC, 0xCA, 0x9E }

PRIVATE const uint8_t nus_service_uuid[16]      = NUS_UUID(0x01);
PRIVATE const uint8_t nus_rx_uuid[16]           = NUS_UUID(0x02);
PRIVATE const uint8_t nus_tx_uuid[16]           = NUS_UUID(0x03);
PRIVATE const uint8_t nus_event_stream_uuid[16] = NUS_UUID(0x05);

#define CCCD_NOTIFY 0x0001

// Per-connection CCCD values. Written on core 0 (ATT write, connect, disconnect);
// read from either core when deciding where to post.
PRIVATE volatile uint16_t tx_cccd[MAX_CONNECTIONS];
PRIVATE volatile uint16_t event_cccd[MAX_CONNECTIONS];

PRIVATE uint16_t nus_rx_value_handle = 0;
PRIVATE uint16_t nus_tx_value_handle = 0;
PRIVATE uint16_t nus_event_stream_handle = 0;


// Call from core 0 on connect and on disconnect: a new client starts with notifications off.
PUBLIC void nus_service_reset(int slot)
{
    if (slot >= 0 && slot < MAX_CONNECTIONS) { tx_cccd[slot] = 0; event_cccd[slot] = 0; }
}


// -----------------------------------------------------------------------------
// Output
// -----------------------------------------------------------------------------

// size 0 means "NUL-terminated string": send the whole string (no NUL).
PRIVATE uint16_t nus_len(const char* b, uint16_t n)
{
    return (b && !n) ? (uint16_t)strlen(b) : n;
}


// Reply to one connection's TX stream. Dropped if that client hasn't enabled notifications.
PRIVATE void post_tx(int slot, const char* buffer, uint16_t size, bool wait)
{
    DBG(0, DEBUG_BLESERVICE, "TX slot=%d cccd=0x%04x len=%u\n", slot, (slot >= 0 && slot < MAX_CONNECTIONS) ? tx_cccd[slot] : 0xFFFF, size);

    if (slot < 0 || slot >= MAX_CONNECTIONS) { return; }
    if (!(tx_cccd[slot] & CCCD_NOTIFY)) { return; }

    if (wait) { Notifier_Post_buffer_wait(slot, nus_tx_value_handle, buffer, size, NOTIFIER_WAIT_MS); }
    else      { Notifier_Post_buffer(slot, nus_tx_value_handle, buffer, size); }
}


PUBLIC void Post_Output_To(int slot, const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size) { return; }

    post_tx(slot, buffer, size, true);
}


// Reply to whoever is running the current command. Only core 1 runs commands, so only core 1
// may use Shell_Current_Slot. A message from core 0 (a callback, not a command) has no
// session to answer: it goes to every client subscribed to TX.
PRIVATE void post_output(const char* buffer, uint16_t size, bool wait)
{
    size = nus_len(buffer, size);

    if (!buffer || !size) { return; }

    DBG(0, DEBUG_RESULTS, ">: '%.*s'\n", size, buffer);

    int slot = (get_core_num() == 1) ? Shell_Current_Slot : CONN_NONE;

    if (slot != CONN_NONE) { post_tx(slot, buffer, size, wait); return; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i) { post_tx(i, buffer, size, wait); }
}

PUBLIC void Post_Output(const char* buffer, uint16_t size)        { post_output(buffer, size, true); }
PUBLIC void Post_Output_Nowait(const char* buffer, uint16_t size) { post_output(buffer, size, false); }


// Event stream: every client that enabled the event characteristic.
PRIVATE void post_event(const char* buffer, uint16_t size, bool wait)
{
    size = nus_len(buffer, size);

    if (!buffer || !size) { return; }

    if (*buffer != '\n') { DBG(0, DEBUG_RESULTS, ">: '%.*s'\n", size, buffer); }

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (!(event_cccd[i] & CCCD_NOTIFY)) { continue; }

        if (wait) { Notifier_Post_buffer_wait(i, nus_event_stream_handle, buffer, size, NOTIFIER_WAIT_MS); }
        else      { Notifier_Post_buffer(i, nus_event_stream_handle, buffer, size); }
    }
}

PUBLIC void Post_Event(const char* buffer, uint16_t size)        { post_event(buffer, size, true); }
PUBLIC void Post_Event_Nowait(const char* buffer, uint16_t size) { post_event(buffer, size, false); }

// Send to one client's event characteristic. Dropped if that client hasn't enabled event
// notifications. Waits for queue space (up to NOTIFIER_WAIT_MS) when called from core 1, so
// a message of any size is delivered; on core 0 it never waits. size 0 means a
// NUL-terminated string.
PUBLIC void Post_Event_To(int slot, const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size || slot < 0 || slot >= MAX_CONNECTIONS) { return; }
    if (!(event_cccd[slot] & CCCD_NOTIFY)) { return; }          // Not subscribed: drop.

    Notifier_Post_buffer_wait(slot, nus_event_stream_handle, buffer, size, NOTIFIER_WAIT_MS);
}


// -----------------------------------------------------------------------------
// GATT table
// -----------------------------------------------------------------------------

PUBLIC void nus_service_initialize(void)
{
    att_db_util_add_service_uuid128(nus_service_uuid);

    nus_rx_value_handle = att_db_util_add_characteristic_uuid128(nus_rx_uuid,
        ATT_PROPERTY_WRITE | ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC,
        ATT_SECURITY_NONE, ATT_SECURITY_NONE, NULL, 0);

    nus_tx_value_handle = att_db_util_add_characteristic_uuid128(nus_tx_uuid,
        ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC,
        ATT_SECURITY_NONE, ATT_SECURITY_NONE, NULL, 0);

    nus_event_stream_handle = att_db_util_add_characteristic_uuid128(nus_event_stream_uuid,
        ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC,
        ATT_SECURITY_NONE, ATT_SECURITY_NONE, NULL, 0);
}


PUBLIC bool nus_service_handle_match(uint16_t handle)
{
    return handle == nus_rx_value_handle
        || handle == nus_tx_value_handle
        || handle == nus_tx_value_handle + 1             // CCCD.
        || handle == nus_event_stream_handle
        || handle == nus_event_stream_handle + 1;        // CCCD.
}


// -----------------------------------------------------------------------------
// ATT callbacks (core 0)
// -----------------------------------------------------------------------------

// CCCDs are 2 bytes. BTstack calls with buffer == NULL to ask for the full attribute
// length (always 2). Otherwise it asks for the bytes starting at 'offset' (long reads).
PUBLIC uint16_t nus_service_read(int slot, handle_t handle, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    uint16_t value = 0;

    if (slot >= 0 && slot < MAX_CONNECTIONS)
    {
        value = (handle == nus_event_stream_handle + 1) ? event_cccd[slot] : tx_cccd[slot];
    }

    if (!buffer) { return 2; }                       // Length query: whole attribute.

    if (offset >= 2) { return 0; }                   // Nothing left past the end.

    uint8_t cccd[2];
    little_endian_store_16(cccd, 0, value);

    uint16_t remaining = 2 - offset;
    uint16_t count     = (remaining < buffer_size) ? remaining : buffer_size;

    memcpy(buffer, cccd + offset, count);

    return count;
}


PUBLIC int nus_service_write(int slot, handle_t handle, uint16_t transaction_mode, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS) { return ATT_ERROR_UNLIKELY_ERROR; }

    if (handle == nus_rx_value_handle)
    {
        // Only plain writes (Write Request / Write Command). A long write arrives as
        // prepare/validate/execute passes with offsets; accepting those would deliver the
        // data twice or in pieces. Rejecting the prepare tells the client it isn't supported,
        // so it has to stay within MTU - 3 (NUS_MAX_LEN).
        if (transaction_mode != ATT_TRANSACTION_MODE_NONE) { return ATT_ERROR_REQUEST_NOT_SUPPORTED; }

        if (offset != 0) { return ATT_ERROR_INVALID_OFFSET; }

        DBG(0, DEBUG_BLESERVICE, "RX slot %d (%u bytes): %.*s\n", slot, buffer_size, buffer_size, buffer);

        if ((buffer_size > NUS_MAX_LEN) || (buffer_size && !buffer)) { return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH; }

        if (!ble_rx(slot, (const char*)buffer, buffer_size))
        {
            DBG(0, DEBUG_BLESERVICE, "RX queue overflow: slot=%d, len=%u\n",  slot, buffer_size);
            return ATT_ERROR_UNLIKELY_ERROR;
        }

        return ATT_ERROR_SUCCESS;
    }

    if (handle == nus_tx_value_handle + 1 || handle == nus_event_stream_handle + 1)
    {
        // The CCCD is 2 bytes and can't be written in pieces.
        if (transaction_mode != ATT_TRANSACTION_MODE_NONE) { return ATT_ERROR_REQUEST_NOT_SUPPORTED; }
        if (offset != 0)                                   { return ATT_ERROR_INVALID_OFFSET; }

        if (buffer_size != 2 || !buffer)  { return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH; }      // CCCD must be exactly two bytes.

        uint16_t v = little_endian_read_16(buffer, 0);        // CCCD is little-endian.

        // These characteristics are Notify only: indications (bit 1) and reserved bits are invalid.
        if (v & ~CCCD_NOTIFY) { return ATT_ERROR_VALUE_NOT_ALLOWED; }

        if (handle == nus_tx_value_handle + 1) { tx_cccd[slot] = v; } else { event_cccd[slot] = v; }

        DBG(0, DEBUG_BLESERVICE, "CCCD write slot %d handle 0x%04x v=0x%04x (tx handle 0x%04x)\n", slot, handle, v, nus_tx_value_handle);

        return ATT_ERROR_SUCCESS;
    }

    DBG(0, DEBUG_BLESERVICE, "Write to unknown handle: 0x%04x\n", handle);
    return ATT_ERROR_ATTRIBUTE_NOT_FOUND;
}


// True if the client in 'slot' has enabled notifications on the characteristic with this
// value handle. Any core.
PUBLIC bool nus_service_notify_enabled(int slot, uint16_t value_handle)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS) { return false; }

    if (value_handle == nus_tx_value_handle)           { return (tx_cccd[slot]    & CCCD_NOTIFY) != 0; }
    if (value_handle == nus_event_stream_handle)       { return (event_cccd[slot] & CCCD_NOTIFY) != 0; }

    return true;                                       // Not one of ours: don't block it.
}



// End of file: nus_service.c
