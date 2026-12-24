// File: BLECore.c
//
// BLE core (core 0). Initializes the CYW43 radio and BTstack, builds the GATT
// database, handles connection events and ATT read/write callbacks, and runs
// the BTstack loop. Launches the shell on core 1 once shared state is ready.

#include "common.h"                 // Project-wide types and macros (PUBLIC, PRIVATE, DBG, ...).
#include "BLECore.h"                // Public interface: BLECore_main(), connection_handle.

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <btstack.h>                // BTstack umbrella header (HCI, L2CAP, ATT, GAP).
#include <btstack_event.h>          // HCI/ATT event decoding helpers.
#include <btstack_util.h>           // little_endian_read/store_*, bd_addr helpers.

#include <ble/att_db_util.h>        // Build the GATT database at runtime.

//#include <pico/btstack_hci_transport_cyw43.h>   // HCI transport over the CYW43 chip.
#include <pico/btstack_run_loop_async_context.h> // BTstack run loop on the Pico async context.
#include <pico/critical_section.h>      // Guards the pending rename.
#include <pico/flash.h>                 // flash_safe_execute_core_init().
#include <pico/cyw43_arch.h>        // CYW43 radio init (cyw43_arch_init, etc.).
#include <pico/multicore.h>         // multicore_launch_core1() for the shell.

#include "app_spinlocks.h"
#include "ABLE_service.h"           // Application-specific GATT service.
#include "conn.h"
//#include "config.h"                 // Persistent configuration.
#include "dev_info_service.h"       // Device Information GATT service.
#include "error.h"                  // Error_Post / POST_ERROR logging.
#include "notifier.h"               // Queued, chunked ATT notifications.
#include "nus_service.h"            // Nordic UART Service (shell I/O over BLE).
#include "shell.h"                  // Command shell (runs on core 1).
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.
#include "variables.h"              // Shared runtime variables.
#include "watcher.h"                // Watcher_Post event log.


#include <hardware/sync/spin_lock.h>

_Static_assert(MAX_CONNECTIONS <= MAX_NR_HCI_CONNECTIONS, "raise MAX_NR_HCI_CONNECTIONS in btstack_config.h");


PRIVATE uint32_t connection_failures = 0;

// NOTE: btstack is NOT thread-safe.  Anything running on core1 (the Shell) that touches btstack,
// the Notifier, or Var_Notify must hop to core0 first, e.g. with async_context_execute_sync() or
// btstack_run_loop_execute_on_main_thread().

// -----------------------------------------------------------------------------
// Buffers and handles
// -----------------------------------------------------------------------------

PRIVATE bool ble_running = false;      // True once the run loop is about to start.

PUBLIC const char* BLE_Address_String = "";   // Only valid once the stack reaches HCI_STATE_WORKING

PRIVATE char Node_Name[MAX_NODE_NAME_SIZE + 1];
PRIVATE uint8_t scan_resp_data[MAX_SCAN_RESP_DATA_SIZE];
PRIVATE uint8_t scan_resp_len = 0;

PRIVATE bool pending_close[MAX_CONNECTIONS];
PRIVATE bool pending_open_failed[MAX_CONNECTIONS];


// -----------------------------------------------------------------------------
// #include <hardware/sync.h>


// PUBLIC void Dump_Spins(const char* msg)
// {
//     int lock_num = spin_lock_claim_unused(false);

//     if (lock_num >= 0)
//     {
//         spin_lock_unclaim((uint)lock_num);
//     }

//     if (lock_num < 0)
//     {
//         printf("%s: No free spinlocks!\n", msg);
//     }
//     else
//     {
//         printf("%s: Available spinlock: %d\n", msg, lock_num);
//     }
// }


// PUBLIC void Dump_Spinlock_Claims(const char* msg)
// {
//     printf("\n%s\n", msg);

//     int claimed = 0;
//     int free_count = 0;

//     for (uint i = 0; i < NUM_SPIN_LOCKS; ++i)
//     {
//         if (spin_lock_is_claimed(i))
//         {
//             printf("Spinlock %2u: CLAIMED\n", i);
//             claimed++;
//         }
//         else
//         {
//             printf("Spinlock %2u: FREE\n", i);
//             free_count++;
//         }
//     }

//     printf("Claimed: %d, Free: %d\n", claimed, free_count);
// }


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


// Core 1 must not execute the shell until core 0
// has installed its multicore lockout victim handler.
PRIVATE atomic_bool core0_lockout_ready = ATOMIC_VAR_INIT(false);

// Core 1 startup wrapper.
PRIVATE void core1_entry(void)
{
    // Wait until core 0's lockout handler is installed.
    while (!atomic_load_explicit(&core0_lockout_ready, memory_order_acquire))
    {
        tight_loop_contents();
    }

    // Let core 0 pause this core while it writes flash (bond storage).
    flash_safe_execute_core_init();

    // Safe to execute operations requiring core 0 lockout.
    Shell_Core();
}


// Rename requests made while running are handed to the BTstack thread.
PRIVATE critical_section_t rename_lock;
PRIVATE btstack_context_callback_registration_t rename_reg;
PRIVATE char pending_name[MAX_NODE_NAME_SIZE + 1];    // Protected by rename_lock.
PRIVATE bool rename_queued = false;                   // Protected by rename_lock.


// BTstack thread only (or before the run loop starts).
PRIVATE void apply_node_name(const char* name)
{
    _Static_assert(MAX_SCAN_RESP_DATA_SIZE >= MAX_NODE_NAME_SIZE + 8, "scan_resp_data too small for node name");

    uint8_t* p = scan_resp_data;
    size_t len = strlen(name);

    if (len > MAX_NODE_NAME_SIZE) { len = MAX_NODE_NAME_SIZE; }

    memset(scan_resp_data, 0, sizeof(scan_resp_data));    // No stale bytes from a previous (longer) name.

    *p++ = (uint8_t)(len + 1);
    *p++ = ADV_COMPLETE_LOCAL_NAME;

    memcpy(p, name, len);
    memcpy(Node_Name, name, len);
    Node_Name[len] = '\0';

    p += len;

    *p++ = 5;
    *p++ = ADV_MANUFACTURER_SPECIFIC_DATA;
    *p++ = 0xFF;   *p++ = 0xFF;
    *p++ = 0x12;   *p++ = 0x34;

    scan_resp_len = (uint8_t)(p - scan_resp_data);
}


PRIVATE void rename_handler(void* context)
{
    UNUSED(context);

    char name[sizeof(pending_name)];

    critical_section_enter_blocking(&rename_lock);
    memcpy(name, pending_name, sizeof(name));
    rename_queued = false;
    critical_section_exit(&rename_lock);

    apply_node_name(name);
    gap_scan_response_set_data(scan_resp_len, scan_resp_data);
}


// Callable from either core once the run loop is starting.
PUBLIC void BLE_Set_Node_Name(const char* name)
{
    if (!name || !*name) { return; }

    if (!ble_running)
    {
        apply_node_name(name);
        return;
    }

    bool schedule = false;

    critical_section_enter_blocking(&rename_lock);

    strncpy(pending_name, name, sizeof(pending_name) - 1);
    pending_name[sizeof(pending_name) - 1] = '\0';

    if (!rename_queued) { rename_queued = true; schedule = true; }

    critical_section_exit(&rename_lock);

    if (schedule) { btstack_run_loop_execute_on_main_thread(&rename_reg); }
}

#define CLOSE_RETRY_MS 10
PRIVATE btstack_timer_source_t close_retry_timer;


PRIVATE void led_connected(bool on)
{
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, (on ? 1 : 0)); // LED on
}


// BTstack stops connectable advertising once a link is up. Call after every
// connect and disconnect, and at startup.
PRIVATE void connections_changed(void)
{
    led_connected(Conn_Count() > 0);

    bool state = (Conn_Count() < MAX_CONNECTIONS);

    if (state)
    {
        static bd_addr_t null_addr = {0};

        gap_advertisements_set_params(0x30, 0x30, 0, 0, null_addr, 0x07, 0x00);

        gap_advertisements_set_data(sizeof(adv_data), (uint8_t*)adv_data); 
        gap_scan_response_set_data(scan_resp_len, scan_resp_data); 
    }

    DBG(0, DEBUG_BLUETOOTH,
        "connections_changed: advertising %s (%d/%d)\n",
        state ? "enabled" : "disabled",
        Conn_Count(),
        MAX_CONNECTIONS);

    gap_advertisements_enable(state);
}


PRIVATE void process_pending_closes(void)
{
    for (int slot = 0; slot < MAX_CONNECTIONS; ++slot)
    {
        if (!pending_close[slot])
        {
            continue;
        }

        if (!ble_session_event(SPSC_CLOSE, slot))
        {
            continue;
        }

        pending_close[slot] = false;

        Conn_Free(slot);
        connections_changed();

        DBG(0, DEBUG_BLUETOOTH,
            "Deferred CLOSE delivered: slot=%d\n",
            slot);
    }
}

PRIVATE void close_retry_handler(btstack_timer_source_t* timer)
{
    process_pending_closes();

    btstack_run_loop_set_timer(timer, CLOSE_RETRY_MS);
    btstack_run_loop_add_timer(timer);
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
        DBG(0, DEBUG_BLUETOOTH,
            "[HCI] No free slot, dropping handle=0x%04x\n",
            handle);

        gap_disconnect(handle);
        return;
    }

    pending_close[slot] = false;
    pending_open_failed[slot] = false;

    // Reset notifier and CCCD state for the new connection.
    // Notification admission remains disabled.
    Notifier_Reset(slot);
    nus_service_reset(slot);

    // OPEN must be queued before shell input is accepted.
    if (!ble_session_event(SPSC_OPEN, slot))
    {
        pending_open_failed[slot] = true;

        DBG(0, DEBUG_BLUETOOTH,
            "[HCI] OPEN failed, disconnecting "
            "slot=%d handle=0x%04x\n",
            slot, handle);

        // Keep the slot allocated until HCI reports disconnection.
        gap_disconnect(handle);

        connections_changed();
        return;
    }

    // OPEN successfully queued. Enable notification admission.
    Notifier_Activate(slot);

    connections_changed();

    DBG(0, DEBUG_BLUETOOTH,
        "[HCI] Connected, slot=%d handle=0x%04x (%d/%d)\n",
        slot, handle, Conn_Count(), MAX_CONNECTIONS);
}


PRIVATE void on_disconnect(uint8_t* packet)
{
    hci_con_handle_t handle =
        hci_event_disconnection_complete_get_connection_handle(packet);

    int slot = Conn_Find(handle);

    if (slot == CONN_NONE)
    {
        return;
    }

    // Stop notifications and clear subscription state.
    Notifier_Reset(slot);
    nus_service_reset(slot);

    // OPEN never reached core 1.
    // Therefore, do not enqueue a corresponding CLOSE.
    if (pending_open_failed[slot])
    {
        pending_open_failed[slot] = false;
        pending_close[slot] = false;

        Conn_Free(slot);
        connections_changed();

        DBG(0, DEBUG_BLUETOOTH,
            "[HCI] Failed OPEN cleaned up: slot=%d\n",
            slot);

        return;
    }

    // Normal session: CLOSE must be delivered to core 1.
    if (ble_session_event(SPSC_CLOSE, slot))
    {
        Conn_Free(slot);
        connections_changed();
    }
    else
    {
        // Keep the slot reserved until CLOSE can be queued.
        Conn_Retire(slot);
        pending_close[slot] = true;

        DBG(0, DEBUG_BLUETOOTH,
            "CLOSE deferred: slot=%d handle=0x%04x\n",
            slot, handle);
    }
}


PRIVATE void HCI_packet_handler(uint8_t packet_type,
                                uint16_t channel,
                                uint8_t *packet,
                                uint16_t size)
{
    DBG(10, DEBUG_BLUETOOTH, " type=%u, size=%u\n", packet_type, size);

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
                        uint8_t status = hci_subevent_le_connection_complete_get_status(packet);

                        if (status == ERROR_CODE_SUCCESS)
                        {
                            on_connected(hci_subevent_le_connection_complete_get_connection_handle(packet));
                        }
                        else
                        {
                            connection_failures++;
                            DBG(0, DEBUG_BLUETOOTH, "[HCI] Connection failed, status=0x%02x\n", status);
                            connections_changed();
                        }
                        break;
                    }
#ifdef HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V1
                    // Newer btstack may deliver the enhanced variant instead.
                    case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE_V1:
                    {
                        uint8_t status = hci_subevent_le_enhanced_connection_complete_v1_get_status(packet);

                        if (status == ERROR_CODE_SUCCESS)
                        {
                            on_connected(hci_subevent_le_enhanced_connection_complete_v1_get_connection_handle(packet));
                        }
                        else
                        {
                            DBG(0, DEBUG_BLUETOOTH, "[HCI] Connection failed, status=0x%02x\n", status);
                            connections_changed();
                        }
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
                on_disconnect(packet);
                break;
            }
            case HCI_EVENT_COMMAND_COMPLETE:
            {
                DBG(5, DEBUG_BLUETOOTH, "[HCI] Command Complete\n");
                break;
            }
            case HCI_EVENT_NUMBER_OF_COMPLETED_PACKETS:   // 0x13
            { 
                DBG(5, DEBUG_BLUETOOTH, "COMPLETED_PACKETS\n");
                break;
            }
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

PRIVATE uint16_t read_callback(hci_con_handle_t con_handle, handle_t attr_handle, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    uint16_t bytes_read = 0;

    int slot = Conn_Find(con_handle);

    if (slot == CONN_NONE)
    {
        DBG(0, DEBUG_BLUETOOTH, "read on unknown con=0x%04x\n", con_handle);
        return 0;
    }

    if (pending_open_failed[slot]) { return 0; }
    
    if (nus_service_handle_match(attr_handle))
    {
        bytes_read = nus_service_read(slot, attr_handle, offset, buffer, buffer_size);
    }
    else if (IO_Service_Handle_Match(attr_handle))
    {
        bytes_read = IO_Service_Read(slot, attr_handle, offset, buffer, buffer_size);
    }
    else
    {
        DBG(0, DEBUG_BLUETOOTH, "handle (0x%04x) not handled!\n", attr_handle);
    }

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

    if (pending_open_failed[slot]) { return ATT_ERROR_UNLIKELY_ERROR; }

    int result = 0;

    if (nus_service_handle_match(attr_handle))
    {
        result = nus_service_write(slot, attr_handle, transaction_mode, offset, buffer, buffer_size);
    }
    else if (IO_Service_Handle_Match(attr_handle))
    {
        result = IO_Service_Write(slot, attr_handle, transaction_mode, offset, buffer, buffer_size);
    }
    else 
    {
        DBG(0, DEBUG_BLUETOOTH, "write to unknown handle 0x%04x\n", attr_handle);
        return ATT_ERROR_ATTRIBUTE_NOT_FOUND;
    }

    if (result) { DBG(0, DEBUG_BLUETOOTH, "service write returned code: %d\n", result); }

    return result;
}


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

    memset(pending_close, 0, sizeof(pending_close));
    memset(pending_open_failed, 0, sizeof(pending_open_failed));

    Conn_Init();
    Notifier_Initialize();

//    cyw43_hal_set_printf(silent_printf);   // suppress CYW43 internal prints

    if (cyw43_arch_init()) 
    {
        DBG(0, DEBUG_BLUETOOTH, "cyw43_arch_init failed\n");
        return; // -1;
    }

    cyw43_arch_disable_sta_mode();      // Stop Wi-Fi Station mode completely.
    cyw43_arch_disable_ap_mode();       // Turn off Wi-Fi Access Point mode completely.
 
    // cyw43_arch_init() has already set up BTstack memory, the run loop, HCI
    // and flash-backed TLV storage.

    l2cap_init();

    sm_init();

    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);    // My device has no display and no input. I cannot show a passkey, I cannot enter a passkey, and I cannot confirm anything.
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);      // I want devices to bond after pairing.  (Bonds persist in flash via the SDK TLV bank.)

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

//    if (!Load_Config()) { DBG(0, DEBUG_BLUETOOTH, "Can't load CONFIG!\n"); }     // ----------------------------------------- Needs to be updated to new environment.

    att_server_init(att_db_util_get_address(), read_callback, write_callback);
    att_server_register_packet_handler(att_server_packet_handler);

    gap_set_max_number_peripheral_connections(MAX_CONNECTIONS);

    connections_changed();

    hci_power_control(HCI_POWER_ON);

    led_startup_blink(true);

    DBG(0, DEBUG_BLUETOOTH, "Advertising as '%s'...\n", Node_Name);

    Debug_Mask = DEBUG_MASK_RUNNING;
    Debug_Level = DEBUG_LEVEL_RUNNING;

    btstack_run_loop_set_timer_handler(&close_retry_timer, close_retry_handler);
    btstack_run_loop_set_timer(&close_retry_timer, CLOSE_RETRY_MS);
    btstack_run_loop_add_timer(&close_retry_timer);

    spin_lock_claim(APP_SPINLOCK_BLE_RENAME);
    critical_section_init_with_lock_num(&rename_lock, APP_SPINLOCK_BLE_RENAME);
    rename_reg.callback = rename_handler;

    ble_running = true;

    // Core 1 starts in a waiting state.
    atomic_store_explicit(&core0_lockout_ready, false, memory_order_relaxed);

    multicore_launch_core1(core1_entry);

    // Install core 0's multicore lockout victim handler.
    // This must happen AFTER multicore_launch_core1().
    multicore_lockout_victim_init();

    // Publish readiness to core 1.
    atomic_store_explicit(&core0_lockout_ready, true, memory_order_release);
    
    // Core 0 enters the BTstack event loop.
    btstack_run_loop_execute();

    // // Everything the Shell touches is now initialized, so it is safe to start it.
    // multicore_launch_core1(Shell_Core);

    // // Core 0 must be able to be paused by core 1 (e.g. for flash writes). Do this AFTER the
    // // launch: the victim IRQ handler discards FIFO words it doesn't recognize, and the launch
    // // handshake needs core 1's replies.
    // multicore_lockout_victim_init();

    // btstack_run_loop_execute();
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
