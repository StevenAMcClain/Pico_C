// File: nus_service.c

#include "common.h"
#include "nus_service.h"

#include <stdio.h>
#include <string.h>
#include <ble/att_server.h>
#include <ble/att_db_util.h>

#include "conn.h"
#include "notifier.h"
#include "shell.h"
#include "spsc_queue.h"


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
PUBLIC void Post_Output_To(int slot, const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size || slot < 0 || slot >= MAX_CONNECTIONS) { return; }
    if (!(tx_cccd[slot] & CCCD_NOTIFY)) { return; }

    Notifier_Post_buffer(slot, nus_tx_value_handle, buffer, size);
}


// Reply to whoever is running the current command; with no current command
// (e.g. an error raised from a callback), send to every subscribed client.
PUBLIC void Post_Output(const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size) { return; }

    DBG(0, DEBUG_RESULTS, ">: '%.*s'\n", size, buffer);

    int slot = Shell_Current_Slot;

    if (slot != CONN_NONE) { Post_Output_To(slot, buffer, size); return; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i) { Post_Output_To(i, buffer, size); }
}


// Event stream: every client that enabled the event characteristic.
PUBLIC void Post_Event(const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size) { return; }

    if (*buffer != '\n') { DBG(0, DEBUG_RESULTS, ">: '%.*s'\n", size, buffer); }

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (event_cccd[i] & CCCD_NOTIFY) { Notifier_Post_buffer(i, nus_event_stream_handle, buffer, size); }
    }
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

// BTstack may call with buffer == NULL to ask for the length; always 2 for a CCCD.
PUBLIC uint16_t nus_service_read(int slot, handle_t handle, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    UNUSED(offset);

    uint16_t value = 0;

    if (slot >= 0 && slot < MAX_CONNECTIONS)
    {
        value = (handle == nus_event_stream_handle + 1) ? event_cccd[slot] : tx_cccd[slot];
    }

    if (buffer && buffer_size >= 2) { little_endian_store_16(buffer, 0, value); }

    return 2;
}


PUBLIC int nus_service_write(int slot, handle_t handle, uint16_t transaction_mode, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    UNUSED(transaction_mode);
    UNUSED(offset);

    if (slot < 0 || slot >= MAX_CONNECTIONS) { return ATT_ERROR_UNLIKELY_ERROR; }

    if (handle == nus_rx_value_handle)
    {
        DBG(0, DEBUG_BLESERVICE, "RX slot %d (%u bytes): %.*s\n", slot, buffer_size, buffer_size, buffer);
        ble_rx(slot, (char*)buffer, buffer_size);
        return ATT_ERROR_SUCCESS;
    }

    if (handle == nus_tx_value_handle + 1 || handle == nus_event_stream_handle + 1)
    {
        if (buffer_size < 1) { return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH; }

        // Little-endian; accept a 1-byte write (high byte 0) because some stacks send it.
        uint16_t v = buffer[0] | (buffer_size >= 2 ? (uint16_t)(buffer[1] << 8) : 0);

        if (handle == nus_tx_value_handle + 1) { tx_cccd[slot] = v; } else { event_cccd[slot] = v; }

        return ATT_ERROR_SUCCESS;
    }

    DBG(0, DEBUG_BLESERVICE, "Write to unknown handle: 0x%04x\n", handle);
    return ATT_ERROR_ATTRIBUTE_NOT_FOUND;
}


PUBLIC void Post_Event_To(int slot, const char* buffer, uint16_t size)
{
    size = nus_len(buffer, size);

    if (!buffer || !size || slot < 0 || slot >= MAX_CONNECTIONS) { return; }
    if (!(event_cccd[slot] & CCCD_NOTIFY)) { return; }          // Not subscribed: drop.

    Notifier_Post_buffer(slot, nus_event_stream_handle, buffer, size);
}



// End of file: nus_service.c
