// File: io_service.h

#ifndef IO_SERVICE_H
#define IO_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#include <btstack.h>        // For handle_t.

#include "conn.h"           // For MAX_CONNECTIONS (slot numbers).
#include "gatt.h"

// Little-endian value builders. Cast first: a byte >= 0x80 shifted by 24 overflows a signed int.
#define BUILD_VAL(value)   ((uint32_t)(value)[0])
#define BUILD_2_VAL(value) ((uint32_t)(value)[0] | ((uint32_t)(value)[1] << 8))
#define BUILD_4_VAL(value) ((uint32_t)(value)[0] | ((uint32_t)(value)[1] << 8) | ((uint32_t)(value)[2] << 16) | ((uint32_t)(value)[3] << 24))


typedef enum
{
    IOTYPE_NONE,        // 0

    IOTYPE_INPUT,       // 1
    IOTYPE_OUTPUT,      // 2
    IOTYPE_PWM,         // 3
    IOTYPE_OUTBUS,      // 4
    IOTYPE_LED,         // 5
    IOTYPE_STRIP,       // 6
    IOTYPE_SERVO,       // 7
    
    IOTYPE_MAX          // 8

} IOTYPE;

    // IOTYPE_UART_TX,   // PIO
    // IOTYPE_UART_RX,   // PIO
    // IOTYPE_SPI_TX,    // PIO
    // IOTYPE_SPI_RX,    // PIO
    // IOTYPE_I2C,       // PIO
    // IOTYPE_CAN,       // PIO
    // IOTYPE_TICK,      // Periodic timer tick.
    // IOTYPE_VAR,       // Named and typed variable.
    // IOTYPE_ADC,       // Not available on Pico W.
    // IOTYPE_DAC,       // Not available on any Pico.


// Represents a single ATT (Attribute) entry in the dynamic I/O service table.
// Each ATT_VALUE corresponds to one GATT characteristic that maps to a device
// handler (GPIO, PWM, BUS, LED, STRIP). The structure stores the characteristic
// handle, the device type, the hardware binding, and optional value storage.
//
// Notification subscriptions are NOT stored here. Each connection slot has its
// own CCCD, kept per value inside ABLE_service.c. Use Att_Value_Notify_Mask()
// to read them and Att_Value_Notify() to send.
//
typedef struct att_value_t
{
    uint16_t handle;          // GATT attribute handle assigned by BTstack.
                              // Used to match incoming ATT read/write requests.

    IOTYPE   type;            // Device type (INPUT, OUTPUT, PWM, OUTBUS, LED, STRIP).
                              // Determines which ioserv_function_t dispatches
                              // read/write operations for this characteristic.

    uintptr_t iohandle;       // Device-specific hardware binding.
                              // INPUT/OUTPUT: pin number (uint32_t cast to uintptr_t)
                              // PWM:          pin number (uint32_t)
                              // OUTBUS:       pointer to array of pins (uint8_t*)
                              // LED:          packed 32-bit RGBW pin map
                              // STRIP:        pin number
                              // 0 is a valid pin (GP0). For OUTBUS it is a pointer, never NULL when in use.

    uint16_t iohandle_unit;   // Optional unit ID for the hardware binding. For example, a PWM channel number.
                              // 0 is not a valid unit ID. 0 means "not used".

    uint16_t value_len;       // Length of the value buffer (if used).
                              // Most I/O types do not store a value here; they
                              // read/write directly from hardware.

    uintptr_t value;          // Optional backing store for characteristic value.
                              // Typically 0 for dynamic I/O characteristics.
                              // Used only if the characteristic maintains state.

    atomic_uint_fast32_t cccd_notify;  // Bit n set = notifications enabled for connection slot n.
    
    char name[MAX_WORD_SIZE];
                              // Human-readable name for debugging/logging.
                              // Example: "PIN15", "LED0", "BUS1".
                              // Null-terminated string.

    char desc[MAX_DESCRIPTOR_SIZE];

} ATT_VALUE;


#define READ_ONLY true          // new_characteristic is read only.
#define CAN_WRITE false         // new_characteristic can write.

// -----------------------------------------------------------------------------
// Service interface. 'slot' is the connection slot from conn.h.
// -----------------------------------------------------------------------------

extern void IO_Service_Initialize(void);

extern bool IO_Service_Handle_Match(handle_t handle);

// Core 0 only. Clears the slot's notification subscriptions. Call on connect and
// on disconnect so a new client never inherits the old client's subscriptions.
extern void IO_Service_Reset(int slot);

// ATT read from the client in 'slot'. buffer may be NULL (BTstack asking for the length).
extern uint16_t IO_Service_Read(int slot, handle_t attribute_handle, uint16_t offset, uint8_t* buffer, uint16_t buffer_size);

// ATT write from the client in 'slot': a value write, or that slot's CCCD.
extern int IO_Service_Write(int slot, handle_t attribute_handle, uint16_t transaction_mode, uint16_t offset, uint8_t* buffer, uint16_t buffer_size);

extern handle_t New_Characteristic(const char* name, bool read_only, gatt_unit_t unit, gatt_format_t format, gatt_exponent_t exponent, IOTYPE type, uint8_t unit_id);

extern void Dump_Srvs_List(char** buffp, size_t* buffsizep);

extern ATT_VALUE* Att_Values_Add(handle_t handle, const char* name, IOTYPE type, uintptr_t iohandle, uint16_t iohandle_unit, uint16_t value_len, uintptr_t value, const char* desc);

extern ATT_VALUE* Att_Values_Find_Name(const char* name);

extern const char* Att_Value_Type_String(ATT_VALUE* att_val);

extern void Att_Value_Pin_List(char** buffp, size_t* buffsizep, uint8_t* pin_list);

// Value access without a connection (shell commands, device drivers). CCCDs are not handled here.
extern uint16_t Att_Apply_Read(handle_t handle, uint8_t* buffer, uint16_t buffer_size);

extern bool Att_Apply_Write(handle_t handle, const uint8_t* buffer, uint16_t buffer_size);

extern bool Att_Values_Can_Add(const char* name);

// Core 1 only. Passes pending writes on to the shell's watchers.
extern void Att_Poll_Changes(void);


typedef struct ioserv_function
{
    const char* name;

    bool     (*init) (const char* name, uint32_t* port_pins, size_t pin_count, const char* desc);

    uint16_t (*read) (ATT_VALUE* att_value, uint8_t* value, uint16_t value_len);
    bool     (*write)(ATT_VALUE* att_value, const uint8_t* buffer, uint16_t buffer_size);

} ioserv_function_t;

extern const ioserv_function_t* io_service_get_device(IOTYPE type);


// Bit n set = the client in slot n has notifications enabled on this value.
extern uint32_t Att_Value_Notify_Mask(const ATT_VALUE* v);

// Post to every client that enabled notifications on this value.
extern void Att_Value_Notify(const ATT_VALUE* v, const char* buffer, uint16_t size);

// Extract a value from a buffer (little-endian) and store it in *valp. Returns true if successful.
extern bool Att_Get_Val(uint32_t* valp, const uint8_t* buffer, uint16_t buffer_size);


#endif // IO_SERVICE_H


// End of file: io_service.h
