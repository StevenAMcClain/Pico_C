// File: BLECore.c
//
// BLE core (core 0). Initializes the CYW43 radio and BTstack, builds the GATT
// database, handles connection events and ATT read/write callbacks, and runs
// the BTstack loop. Launches the shell on core 1 once shared state is ready.

#include "common.h"                 // Project-wide types and macros (PUBLIC, PRIVATE, DBG, ...).
#include "BLECore.h"                // Public interface: BLECore_main(), connection_handle.

#include <stdio.h>
#include <string.h>

#include <btstack.h>                // BTstack umbrella header (HCI, L2CAP, ATT, GAP).
#include <btstack_event.h>          // HCI/ATT event decoding helpers.
#include <btstack_util.h>           // little_endian_read/store_*, bd_addr helpers.

#include <ble/att_db_util.h>        // Build the GATT database at runtime.

#include <pico/btstack_hci_transport_cyw43.h>   // HCI transport over the CYW43 chip.
#include <pico/btstack_run_loop_async_context.h> // BTstack run loop on the Pico async context.
#include <pico/cyw43_arch.h>        // CYW43 radio init (cyw43_arch_init, etc.).
#include <pico/multicore.h>         // multicore_launch_core1() for the shell.

#include "conn.h"
#include "config.h"                 // Persistent configuration.
#include "dev_info_service.h"       // Device Information GATT service.
#include "error.h"                  // Error_Post / POST_ERROR logging.
#include "ABLE_service.h"           // Application-specific GATT service.
#include "notifier.h"               // Queued, chunked ATT notifications.
#include "nus_service.h"            // Nordic UART Service (shell I/O over BLE).
#include "shell.h"                  // Command shell (runs on core 1).
#include "variables.h"              // Shared runtime variables.
#include "watcher.h"                // Watcher_Post event log.

_Static_assert(MAX_CONNECTIONS <= MAX_NR_HCI_CONNECTIONS, "raise MAX_NR_HCI_CONNECTIONS in btstack_config.h");

// NOTE: btstack is NOT thread-safe.  Anything running on core1 (the Shell) that touches btstack,
// the Notifier, or Var_Notify must hop to core0 first, e.g. with async_context_execute_sync() or
// btstack_run_loop_execute_on_main_thread().

// -----------------------------------------------------------------------------
// Buffers and handles
// -----------------------------------------------------------------------------

//PUBLIC volatile hci_con_handle_t connection_handle = HCI_CON_HANDLE_INVALID;

PRIVATE bool ble_running = false;      // True once the run loop is about to start.

PUBLIC const char* BLE_Address_String = "";   // Only valid once the stack reaches HCI_STATE_WORKING

PRIVATE char Node_Name[MAX_NODE_NAME_SIZE + 1];
PRIVATE char scan_resp_data[MAX_SCAN_RESP_DATA_SIZE];
PRIVATE uint8_t scan_resp_len = 0;

// -----------------------------------------------------------------------------
// Advertising data
// -----------------------------------------------------------------------------

PRIVATE const uint8_t adv_data[] = {
    0x02, 0x01, 0x06,                                   // Flags
    0x11, 0x06,                                         // Incomplete 128-bit UUID list
    0x48, 0x43, 0x45, 0x54, 0x54, 0x49, 0x42, 0x45,     // Only show ABLE service.
    0x4C, 0x42, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 
};


#define ADV_COMPLETE_LOCAL_NAME 0x09
#define ADV_MANUFACTURER_SPECIFIC_DATA 0xFF


// Must run in the btstack context (core0), after hci_init().
//
PUBLIC void BLE_Set_Node_Name(char* name)
{
    _Static_assert(MAX_SCAN_RESP_DATA_SIZE >= MAX_NODE_NAME_SIZE + 8, "scan_resp_data too small for node name");

    if (name && *name)
    {
        char* p = scan_resp_data;
        size_t len = strlen(name);

        if (len > MAX_NODE_NAME_SIZE) { len = MAX_NODE_NAME_SIZE; }

        memset(scan_resp_data, 0, sizeof(scan_resp_data));    // No stale bytes from a previous (longer) name.

        *p++ = (char)(len + 1);
        *p++ = ADV_COMPLETE_LOCAL_NAME;

        memcpy(p, name, len);
        memcpy(Node_Name, name, len);
        Node_Name[len] = '\0';

        p += len;

        *p++ = 5;
        *p++ = ADV_MANUFACTURER_SPECIFIC_DATA;
        *p++ = (char)0xFF;   *p++ = (char)0xFF;
        *p++ = 0x12;         *p++ = 0x34;

        scan_resp_len = (uint8_t)(p - scan_resp_data);

        if (ble_running)     // Rename while running.
        { 
            gap_scan_response_set_data(scan_resp_len, (uint8_t*)scan_resp_data); 
        }
    }
}


PRIVATE void led_connected(bool on)
{
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, (on ? 1 : 0)); // LED on
}


// BTstack stops connectable advertising once a link is up. Call after every
// connect and disconnect, and at startup.
PRIVATE void connections_changed(void)
{
    led_connected(Conn_Count() > 0);
    gap_advertisements_enable(Conn_Count() < MAX_CONNECTIONS ? 1 : 0);
}


PRIVATE void led_startup_blink(bool fast)
{
    int count = fast ? 4 : 2;
    int delay = fast ? 80 : 250;

    for (int i = 0; i < count; i++)
    {
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);  sleep_ms(delay);  // LED on
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);  sleep_ms(delay);  // LED off
    }
}


// -----------------------------------------------------------------------------
// Local Bluetooth address
// -----------------------------------------------------------------------------

// Only valid once the stack reaches HCI_STATE_WORKING (called from HCI_packet_handler).
//
PRIVATE void get_ble_addr(void)
{
    static char ble_addr_str[18];                 // "AA:BB:CC:DD:EE:FF" + NUL.

    bd_addr_t addr;
    gap_local_bd_addr(addr);

    // bd_addr_to_str() returns a shared static buffer, so copy it.
    strncpy(ble_addr_str, bd_addr_to_str(addr), sizeof(ble_addr_str) - 1);
    ble_addr_str[sizeof(ble_addr_str) - 1] = '\0';

    BLE_Address_String = ble_addr_str;

    DBG(0, DEBUG_BLUETOOTH, "%s\n", BLE_Address_String);
}


// -----------------------------------------------------------------------------
// ATT server events.  (Reads and writes arrive via read_callback / write_callback,
// not here.)
// -----------------------------------------------------------------------------

PRIVATE void att_server_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) 
{
    UNUSED(channel); 

    if (packet_type != HCI_EVENT_PACKET) 
    {
        DBG(0, DEBUG_BLUETOOTH, "Unknown packet type '%d'!\n", packet_type);
        return;
    }

    DBG(5, DEBUG_BLUETOOTH, " type=%u, size=%u\n", packet_type, size);

    uint8_t event = hci_event_packet_get_type(packet);

    switch (event) 
    {
        // case ATT_EVENT_CAN_SEND_NOW:
        //     Notifier_Process_Can_Send_Now_Event();
        //     break;

        case ATT_EVENT_CONNECTED:
        {
            hci_con_handle_t handle = att_event_connected_get_handle(packet);
            uint16_t mtu = att_server_get_mtu(handle);

            DBG(0, DEBUG_BLUETOOTH, "[ATT] Connected, handle=0x%04x, MTU = %u (payload %u bytes)\n", handle, mtu, (mtu > 3) ? mtu - 3 : 0);
            break;
        }

        case ATT_EVENT_MTU_EXCHANGE_COMPLETE:
        {
            hci_con_handle_t handle = att_event_mtu_exchange_complete_get_handle(packet);
            uint16_t mtu = att_event_mtu_exchange_complete_get_MTU(packet);

            DBG(0, DEBUG_BLUETOOTH, "[ATT] MTU_EXCHANGE_COMPLETE, handle=0x%04x, MTU = %u (payload %u bytes)\n", handle, mtu, (mtu > 3) ? mtu - 3 : 0);
            break;
        }

        case ATT_EVENT_DISCONNECTED:
        case HCI_EVENT_LE_META:
        case HCI_EVENT_CONNECTION_COMPLETE:
        case HCI_EVENT_DISCONNECTION_COMPLETE:
            break;

        default:
            DBG(5, DEBUG_BLUETOOTH, "[ATT] Event 0x%02X, size=%u\n", event, size);
            break;
    }
}


// -----------------------------------------------------------------------------
// Packet handler (HCI events)
// -----------------------------------------------------------------------------

PRIVATE void on_connected(hci_con_handle_t handle)
{
    int slot = Conn_Alloc(handle);

    if (slot == CONN_NONE)
    {
        DBG(0, DEBUG_BLUETOOTH, "[HCI] No free slot, dropping handle=0x%04x\n", handle);
        gap_disconnect(handle);
        return;
    }

    Notifier_Reset(slot);               // Start the slot clean.
    nus_service_reset(slot);            // CCCDs off.
    // IO_Service_Reset(slot);
    // Shell_Post_Open(slot, Conn_Gen(slot));      // Later, for multiple shells.

    connections_changed();

    DBG(0, DEBUG_BLUETOOTH, "[HCI] Connected, slot=%d handle=0x%04x (%d/%d)\n",
        slot, handle, Conn_Count(), MAX_CONNECTIONS);
}

// PRIVATE void on_connected(hci_con_handle_t handle)
// {
//     connection_handle = handle;

//     led_connected(true);

//     DBG(0, DEBUG_BLUETOOTH, "[HCI] Connected, handle=0x%04x\n", handle);
// }


PRIVATE void HCI_packet_handler(uint8_t packet_type,
                                uint16_t channel,
                                uint8_t *packet,
                                uint16_t size)
{
    DBG(5, DEBUG_BLUETOOTH, " type=%u, size=%u\n", packet_type, size);

    // -------------------------------
    // HCI EVENTS (packet_type == 0x04)
    // -------------------------------
    if (packet_type == HCI_EVENT_PACKET) 
    {
        uint8_t event = hci_event_packet_get_type(packet);

        switch (event) 
        {
            // ---------------------------
            // Stack state (0x60).  Address is only valid once WORKING.
            // ---------------------------
            case BTSTACK_EVENT_STATE:
            {
                if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) { get_ble_addr(); }
                break;
            }

            // ---------------------------
            // LE Connection Complete
            // ---------------------------
            case HCI_EVENT_LE_META: 
            {
                uint8_t sub = hci_event_le_meta_get_subevent_code(packet);

                switch (sub)
                {
                    case HCI_SUBEVENT_LE_CONNECTION_COMPLETE:
                    {
                        if (hci_subevent_le_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS)
                        {
                            on_connected(hci_subevent_le_connection_complete_get_connection_handle(packet));
                        }
                        else { DBG(0, DEBUG_BLUETOOTH, "[HCI] Connection failed, status=0x%02x\n", hci_subevent_le_connection_complete_get_status(packet)); }
                        break;
                    }
#ifdef HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V1
                    // Newer btstack may deliver the enhanced variant instead.
                    case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V1:
                    {
                        if (hci_subevent_le_enhanced_connection_complete_v1_get_status(packet) == ERROR_CODE_SUCCESS)
                        {
                            on_connected(hci_subevent_le_enhanced_connection_complete_v1_get_connection_handle(packet));
                        }
                        else { DBG(0, DEBUG_BLUETOOTH, "[HCI] Connection failed, status=0x%02x\n", hci_subevent_le_enhanced_connection_complete_v1_get_status(packet)); }
                        break;
                    }
#endif
                    case HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE:
                    case HCI_SUBEVENT_LE_REMOTE_CONNECTION_PARAMETER_REQUEST:
                    case HCI_SUBEVENT_LE_CHANNEL_SELECTION_ALGORITHM:
                    case HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE:
                    {
                        break;
                    }
                    default:
                    {
                        DBG(0, DEBUG_BLUETOOTH, "[HCI] unknown sub %d\n", sub);
                        break;
                    }
                }
                break;
            }

            // ---------------------------
            // Disconnection
            // ---------------------------

            case HCI_EVENT_DISCONNECTION_COMPLETE:
            {
                hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
                int slot = Conn_Find(handle);

                if (slot != CONN_NONE)
                {
                    DBG(0, DEBUG_BLUETOOTH, "[HCI] Disconnected slot=%d handle=0x%04x\n", slot, handle);

                    Conn_Free(slot);                // First, so producers on core 1 stop queuing.
                    Notifier_Reset(slot);
                    nus_service_reset(slot);
                    // IO_Service_Reset(slot);      // Drop watches for this slot.
                    // Shell_Post_Close(slot);

                    connections_changed();
                }
                break;
            }

            // case HCI_EVENT_DISCONNECTION_COMPLETE:
            // {
            //     hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);

            //     if (handle == connection_handle)
            //     {
            //         DBG(0, DEBUG_BLUETOOTH, "[HCI] Disconnected < < < * * *\n");
            //         connection_handle = HCI_CON_HANDLE_INVALID;
            //         Notifier_Reset();
            //         led_connected(false);
            //     }
            //     break;
            // }
            case HCI_EVENT_COMMAND_COMPLETE:
            {
                DBG(5, DEBUG_BLUETOOTH, "[HCI] Command Complete\n");
                break;
            }
            case HCI_EVENT_NUMBER_OF_COMPLETED_PACKETS:   // 0x13
            case 0x61:   // BTSTACK_EVENT_NR_CONNECTIONS_CHANGED
            case 0x6E:   // Ignored (btstack / CYW43 internal)
            case 0xE7:   // CYW43 vendor-specific event
            case 0xFF:   // CYW43 vendor-specific event
                break;

            default:
            {
                DBG(0, DEBUG_BLUETOOTH, "[HCI] unhandled Event 0x%02X, size=%u      * * * * * *\n", event, size);
                break;
            }
        }
    }
    else { DBG(0, DEBUG_BLUETOOTH, "packet_type=%u, channel=%u, size=%u\n", packet_type, channel, size); }
}


//--------------------------------------------------

PRIVATE uint16_t read_callback(hci_con_handle_t con_handle, handle_t attr_handle,
                               uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    uint16_t bytes_read = 0;
    int slot = Conn_Find(con_handle);

    if (nus_service_handle_match(attr_handle))
    {
        bytes_read = nus_service_read(slot, attr_handle, offset, buffer, buffer_size);
    }
    else if (IO_Service_Handle_Match(attr_handle))
    {
        bytes_read = IO_Service_Read(slot, attr_handle, offset, buffer, buffer_size);
    }
    else { DBG(0, DEBUG_BLUETOOTH, "handle (0x%04x) not handled!\n", attr_handle); }

    return bytes_read;
}


PRIVATE int write_callback(hci_con_handle_t con_handle, handle_t attr_handle, uint16_t transaction_mode,
                           uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    if (!attr_handle) { return 0; }

    int slot = Conn_Find(con_handle);

    if (slot == CONN_NONE)                  // Write racing a disconnect, or an unknown link.
    {
        DBG(0, DEBUG_BLUETOOTH, "write on unknown con=0x%04x\n", con_handle);
        return ATT_ERROR_UNLIKELY_ERROR;
    }

    int result = 0;

    if (nus_service_handle_match(attr_handle))
    {
        result = nus_service_write(slot, attr_handle, transaction_mode, offset, buffer, buffer_size);
    }
    else if (IO_Service_Handle_Match(attr_handle))
    {
        result = IO_Service_Write(slot, attr_handle, transaction_mode, offset, buffer, buffer_size);
    }
    else { DBG(0, DEBUG_BLUETOOTH, "handle (0x%04x) not handled!\n", attr_handle); }

    if (result) { DBG(0, DEBUG_BLUETOOTH, "service write returned code: %d\n", result); }

    return result;
}

// // NOTE: btstack calls this with buffer == NULL to query the value length (long reads).
// // The service read functions must handle that case.
// //
// PRIVATE uint16_t read_callback(hci_con_handle_t con_handle, handle_t attr_handle, uint16_t offset, uint8_t * buffer, uint16_t buffer_size)
// {
//     uint16_t bytes_read = 0;
    
//     DBG(4, DEBUG_BLUETOOTH, "con=0x%04x, att=0x%04x, offset=%u, size=%u\n", con_handle, attr_handle, offset, buffer_size);

//     if (nus_service_handle_match(attr_handle))
//     {
//         bytes_read = nus_service_read(attr_handle, offset, buffer, buffer_size);

//         if (!bytes_read) { DBG(4, DEBUG_BLUETOOTH, "nus_service_read returned false\n"); }
//     }
//     else if (IO_Service_Handle_Match(attr_handle))
//     {
//         bytes_read = IO_Service_Read(attr_handle, offset, buffer, buffer_size);

//         if (!bytes_read) { DBG(4, DEBUG_BLUETOOTH, "io_service_read returned false\n"); }
//     }
//     else { DBG(0, DEBUG_BLUETOOTH, "handle (0x%04x) not handled!\n", attr_handle); }

//     DBG(4, DEBUG_BLUETOOTH, "Done.\n");

//     return bytes_read;
// }


// PRIVATE int write_callback(hci_con_handle_t con_handle, handle_t attr_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
// {
// //Debug_Pin_Set(1);
//     int result = 0;

//     if (attr_handle)
//     {
//         DBG(4, DEBUG_BLUETOOTH, "con=0x%04x, att=0x%04x, trans=%u, offset=%u, size=%u\n", con_handle, attr_handle, transaction_mode, offset, buffer_size);

//         if (nus_service_handle_match(attr_handle))
//         {
//             result = nus_service_write(attr_handle, transaction_mode, offset, buffer, buffer_size);

//             if (result) { DBG(0, DEBUG_BLUETOOTH, "nus_service_write returned code: %d\n", result); }
//         }
//         else if (IO_Service_Handle_Match(attr_handle))
//         {
//             result = IO_Service_Write(attr_handle, transaction_mode, offset, buffer, buffer_size);

//             if (result) { DBG(0, DEBUG_BLUETOOTH, "io_service_write returned code: %d\n", result); }
//         }
//         else { DBG(0, DEBUG_BLUETOOTH, "handle (0x%04x) not handled!\n", attr_handle); }

//         DBG(4, DEBUG_BLUETOOTH, "write_callback: Done.\n");
//     }
// //Debug_Pin_Set(0);

//     return result;
// }




// extern void cyw43_hal_set_printf(void (*printf_func)(const char *fmt, ...));

// static void silent_printf(const char *fmt, ...) {
//     // do nothing
// }


/*
// PRIVATE const uint8_t* config_buff = "\
// ABLE 454 28487\n\
// ADV ABLEBIT111\n\
// PIN IN   12   IN1    GPIO input pin\n\
// PIN BUS 15 14 13  BUS1    GPIO output pin set.\n\
// PIN STRIP 10 5 0 newstrip A fancy digital led strip\n\
// ";

//PIN LED 13 12 11   LED1    Single LED RGB.\n\
//PIN BUS 13 12 11  BUS1    GPIO output pin set.\n\
//PIN OUT  12   OUT1   GPIO output pin\n\
//PIN PWM  13   PWM1   PWM output pin\n\
// PIN PWM  15   PWM1   PWM output pin\n\
// PIN IN   16   IN1    GPIO input pin\n\
// PIN OUT  17   OUT1   GPIO output pin\n\
// PIN BUS 18 19 20 21 3 4 5 6  BUS1    GPIO output pin set.\n\
// PIN LED 26            LED2    Single LED Red only.\n\
// PIN LED . 27          LED3    Single LED Green only.\n\
// PIN LED . . 28        LED4    Single LED Blue only.\n\
// PIN LED . . . 29      LED5    Single LED White only.\n\
// PIN STRIP 22 RGB 300  STRIP1  LED Strip with 300 RGB leds.\n\
// PIN UART 23 19200 8N1 UART1   Uart service.\n\
*/


PUBLIC void BLECore_main(void) 
{
    Debug_Mask = DEBUG_MASK_STARTUP;
    Debug_Level = DEBUG_LEVEL_STARTUP;
    
    DBG(0, DEBUG_BLUETOOTH, "Starting.\n");

    Notifier_Initialize();

//    cyw43_hal_set_printf(silent_printf);   // suppress CYW43 internal prints

    if (cyw43_arch_init()) 
    {
        DBG(0, DEBUG_BLUETOOTH, "cyw43_arch_init failed\n");
        return; // -1;
    }

    cyw43_arch_disable_sta_mode();      // Stop Wi-Fi Station mode completely.
    cyw43_arch_disable_ap_mode();       // Turn off Wi-Fi Access Point mode completely.
 
    btstack_memory_init();

    hci_init(hci_transport_cyw43_instance(), NULL);

    l2cap_init();

    sm_init();

    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);    // My device has no display and no input. I cannot show a passkey, I cannot enter a passkey, and I cannot confirm anything.
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);      // I want devices to bond after pairing.  (Bonds are RAM-only until a TLV/flash bank is configured.)

    led_startup_blink(false);

    static btstack_packet_callback_registration_t hci_cb;
    hci_cb.callback = &HCI_packet_handler;
    hci_add_event_handler(&hci_cb);

    BLE_Set_Node_Name("ABLEBIT111");

    // Build GATT table.
    //
    att_db_util_init();

    di_service_initialize();
    nus_service_initialize();
    IO_Service_Initialize();

    static char error_buffer[ERROR_BUFFER_SIZE];
    static char watcher_buffer[WATCHER_BUFFER_SIZE];

    Error_Set_Buffer(error_buffer, sizeof(error_buffer));
    Watcher_Set_Buffer(watcher_buffer, sizeof(watcher_buffer));

    if (!Load_Config()) { DBG(0, DEBUG_BLUETOOTH, "Can't load CONFIG!\n"); }     // ----------------------------------------- Needs to be updated to new environment.

    att_server_init(att_db_util_get_address(), read_callback, write_callback);
    att_server_register_packet_handler(att_server_packet_handler);

    static bd_addr_t null_addr = {0};     // Zero-initialized; unused for undirected advertising.

    // min, max, type (ADV_IND), direct addr type, direct addr, channel map (37/38/39), filter policy.
    gap_advertisements_set_params(0x30, 0x30, 0, 0, null_addr, 0x07, 0x00);
    gap_advertisements_set_data(sizeof(adv_data), (uint8_t*)adv_data);
    gap_scan_response_set_data(scan_resp_len, (uint8_t*)scan_resp_data);
    // gap_advertisements_enable(1);
    connections_changed();

    hci_power_control(HCI_POWER_ON);

    led_startup_blink(true);

    DBG(0, DEBUG_BLUETOOTH, "Advertising as '%s'...\n", Node_Name);

    Debug_Mask = DEBUG_MASK_RUNNING;
    Debug_Level = DEBUG_LEVEL_RUNNING;

    ble_running = true;

    // Everything the Shell touches is now initialized, so it is safe to start it.
    multicore_launch_core1(Shell_Core);

    btstack_run_loop_execute();     // Never returns.
}

//--------------------------------------------------

PUBLIC void list_all_uuids(void)
{
    const uint8_t *db = att_db_util_get_address();
    uint16_t total = att_db_util_get_size();

    DBG(0, DEBUG_BLUETOOTH, "Size: %u bytes, version %u\n", total, db[0]);

    uint16_t offset = 1;                        // Skip the 1-byte DB version.

    while ((uint32_t)offset + 6 <= total)
    {
        uint16_t entry_size = little_endian_read_16(db, offset + 0);

        if (entry_size == 0) { break; }         // End marker.

        if (entry_size < 6 || (uint32_t)offset + entry_size > total)
        {
            DBG(0, DEBUG_BLUETOOTH, "Bad entry size %u at offset %u\n", entry_size, offset);
            break;
        }

        uint16_t flags  = little_endian_read_16(db, offset + 2);
        uint16_t handle = little_endian_read_16(db, offset + 4);
        const uint8_t *uuid = db + offset + 6;

        if (flags & ATT_PROPERTY_UUID128)
        {
            if (entry_size < 6 + 16) { DBG(0, DEBUG_BLUETOOTH, "Short UUID128 entry at offset %u\n", offset); break; }

            uint8_t uuid_be[16];
            reverse_128(uuid, uuid_be);         // DB stores UUIDs little-endian.
            DBG(0, DEBUG_BLUETOOTH, "Handle 0x%04X flags 0x%04X UUID128 %s\n", handle, flags, uuid128_to_str(uuid_be));
        }
        else
        {
            if (entry_size < 6 + 2) { DBG(0, DEBUG_BLUETOOTH, "Short UUID16 entry at offset %u\n", offset); break; }

            DBG(0, DEBUG_BLUETOOTH, "Handle 0x%04X flags 0x%04X UUID16  0x%04X\n", handle, flags, little_endian_read_16(uuid, 0));
        }

        offset += entry_size;
    }
}


// End of file: BLECore.c



// #define MY_TASK_PERIOD_MS 10000
// PUBLIC volatile uint32_t Tick_Count = 0;     // Incremented every tick interval (MY_TASK_PERIOD_MS).
// extern variable_t* Tick_Var;     // Pointer to the TICK variable (for watching).
    // static btstack_timer_source_t my_task;
    // btstack_run_loop_set_timer_handler(&my_task, my_task_handler);
    // btstack_run_loop_set_timer(&my_task, MY_TASK_PERIOD_MS);
    // btstack_run_loop_add_timer(&my_task);
//-------------------------------------------
// static void my_task_handler(btstack_timer_source_t *ts) 
// {
//     if (connection_handle != HCI_CON_HANDLE_INVALID) 
//     {
//         Tick_Count++;

//         if (Tick_Var) { Var_Notify(Tick_Var); }  // Notify any watchers of the TICK variable.
//     }

//     // your periodic work
//     btstack_run_loop_set_timer(ts, MY_TASK_PERIOD_MS);
//     btstack_run_loop_add_timer(ts);
// }



