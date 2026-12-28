// File: io_service_gpio.c

#include "common.h"
#include "io_service_gpio.h"

#include <stdatomic.h>
#include <stdio.h>

#include <hardware/gpio.h>
#include <pico/stdlib.h>            // to_ms_since_boot(), get_absolute_time().

#include "error.h"
#include "picopins.h"

PRIVATE uint8_t unit_id = 0;

PRIVATE ATT_VALUE* pin_handle[PICOPIN_MAX + 1] = {0};

PRIVATE atomic_uint_fast32_t last_gpio_state = 0;

PRIVATE uint32_t last_change_time[PICOPIN_MAX + 1];
PRIVATE uint8_t  debounce_ms[PICOPIN_MAX + 1];
PRIVATE uint8_t  hysteresis_ms[PICOPIN_MAX + 1];


// Record a pin level. Returns true only for a valid, accepted edge.
// The stored state changes only when the edge is accepted. Before, it was updated first,
// so an edge rejected by debounce was lost for good and the stored state went stale.
//
PRIVATE bool set_gpio_state(uint8_t pin, bool state)
{
    if (pin > PICOPIN_MAX) { return false; }

    uint32_t now  = to_ms_since_boot(get_absolute_time());
    uint32_t mask = (1u << pin);

    bool was_set = atomic_load(&last_gpio_state) & mask;

    if (state == was_set) { return false; }             // No change.

    // Debounce / hysteresis: ignore toggles too soon after the last accepted edge.
    uint8_t quiet = (debounce_ms[pin] > hysteresis_ms[pin]) ? debounce_ms[pin] : hysteresis_ms[pin];

    if ((now - last_change_time[pin]) < quiet) { return false; }

    if (state) { atomic_fetch_or(&last_gpio_state, mask); }
    else       { atomic_fetch_and(&last_gpio_state, ~mask); }

    last_change_time[pin] = now;

    return true;
}


PRIVATE uint16_t IOSERV_Read_GPIO(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    uint16_t rval = 0;

    if (att_value->iohandle)
    {
        if (value)
        {
            int pin = (int)att_value->iohandle;
            int val = gpio_get(pin);

            if (value_len >= 1) { value[0] = (uint8_t)val; }
            else { POST_ERROR("value buffer too small(%p, %d)!", value, value_len); }
        }
        rval = 1;   // One byte value.
    }
    else { POST_ERROR("no io handle!"); }

    return rval;
}


PRIVATE bool IOSERV_Write_GPIO(ATT_VALUE* att_value, uint32_t val)
{
    if (att_value->iohandle)
    {
        int pin = (int)att_value->iohandle;

        gpio_put(pin, val);
        set_gpio_state(pin, val);

        return true;
    }
    else { POST_ERROR("No io handle!"); }

    return false;
}


// GPIO interrupt. Notifies every client subscribed to this pin's characteristic.
// Att_Value_Notify() copies the data into per-slot queues and is safe from IRQ context.
//
PRIVATE void gpio_callback(uint port_pin, uint32_t events)
{
    UNUSED(events);

    if (port_pin > PICOPIN_MAX) { return; }

    if (set_gpio_state(port_pin, gpio_get(port_pin)))
    {
        ATT_VALUE* att_val = pin_handle[port_pin];

        if (att_val)
        {
            char bit = (char)((atomic_load(&last_gpio_state) >> port_pin) & 1);

            Att_Value_Notify(att_val, &bit, sizeof bit);    // Copied by the notifier.
        }
    }
}


PRIVATE bool IOSERV_Initialize_GPIO_Input(const char* name, uint8_t* port_pins, size_t pin_count, const char* user_desc)
{
    UNUSED(pin_count);

    uint8_t port_pin = *port_pins;

    if (!PicoPin_Reserve(&Pico_Pins, port_pin)) { POST_ERROR("port pin %d is already reserved!", port_pin); return false; }

    handle_t   handle = New_Characteristic(name, READ_ONLY, 0, 0, 0, IOTYPE_INPUT, unit_id++);
    ATT_VALUE* val    = Att_Values_Add(handle, name, IOTYPE_INPUT, (uintptr_t)port_pin, 0, 0, user_desc);

    if (!val) { POST_ERROR("no room for input %s!", name); return false; }

    pin_handle[port_pin] = val;                  // Before the IRQ can fire.

    gpio_init(port_pin);
    gpio_set_dir(port_pin, GPIO_IN);

    if (gpio_get(port_pin)) { atomic_fetch_or(&last_gpio_state, 1u << port_pin); }   // Start in sync with the pin.

    gpio_set_irq_enabled_with_callback(port_pin, GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE, true, &gpio_callback);

    return true;
}


PRIVATE bool IOSERV_Initialize_GPIO_Output(const char* name, uint8_t* port_pins, size_t pin_count, const char* user_desc)
{
    UNUSED(pin_count);

    uint8_t port_pin = *port_pins;

    if (!PicoPin_Reserve(&Pico_Pins, port_pin)) { POST_ERROR("Can't reserve port pin %d!", port_pin); return false; }

    handle_t   handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_OUTPUT, unit_id++);
    ATT_VALUE* val    = Att_Values_Add(handle, name, IOTYPE_OUTPUT, (uintptr_t)port_pin, 0, 0, user_desc);

    if (!val) { POST_ERROR("no room for output %s!", name); return false; }

    pin_handle[port_pin] = val;

    gpio_init(port_pin);
    gpio_set_dir(port_pin, GPIO_OUT);

    return true;
}


PUBLIC ioserv_function_t IOServ_GPIO_Output =
{
    "OUTPUT",
    IOSERV_Initialize_GPIO_Output,
    IOSERV_Read_GPIO,
    IOSERV_Write_GPIO
};


PUBLIC ioserv_function_t IOServ_GPIO_Input =
{
    "INPUT",
    IOSERV_Initialize_GPIO_Input,
    IOSERV_Read_GPIO,
    NULL
};


// End of file: io_service_gpio.c
