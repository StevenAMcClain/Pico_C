// File: io_service_gpio.c

#include "common.h"
#include "io_service_gpio.h"

#include <stdatomic.h>
#include <stdio.h>

#include <hardware/gpio.h>
#include <pico/stdlib.h>            // to_ms_since_boot(), get_absolute_time().

#include "error.h"
#include "picopins.h"

PRIVATE alarm_pool_t* debounce_pool = NULL;

PRIVATE uint16_t unit_id = 1;

PRIVATE ATT_VALUE* pin_handle[PICOPIN_MAX + 1] = {0};
PRIVATE bool input_configured[PICOPIN_MAX + 1] = {0};

PRIVATE atomic_uint_fast32_t last_gpio_state = 0;

PRIVATE uint32_t last_change_time[PICOPIN_MAX + 1];

#define DEBOUNCE_MS 20

PRIVATE uint8_t debounce_ms[PICOPIN_MAX + 1];
PRIVATE bool    recheck_pending[PICOPIN_MAX + 1];



// Record a pin level. Returns true only for a valid, accepted edge.
// The stored state changes only when the edge is accepted. A rejected edge
// is rechecked later by gpio_update().
//
PRIVATE bool set_gpio_state(uint8_t pin, bool state)
{
    if (pin > PICOPIN_MAX) { return false; }

    uint32_t now  = to_ms_since_boot(get_absolute_time());
    uint32_t mask = (1u << pin);

    bool was_set = atomic_load(&last_gpio_state) & mask;

    if (state == was_set) { return false; }             // No change.

    // Debounce: ignore toggles too soon after the last accepted edge.
    if ((now - last_change_time[pin]) < debounce_ms[pin]) { return false; }

    if (state) { atomic_fetch_or(&last_gpio_state, mask); }
    else       { atomic_fetch_and(&last_gpio_state, ~mask); }

    last_change_time[pin] = now;

    return true;
}


PRIVATE uint16_t IOSERV_Read_GPIO(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    uint16_t rval = 0;

    if (att_value->iohandle != BAD_PIN_NUMBER)
    {
        if (value)
        {
            int pin = (int)att_value->iohandle;
            int val = gpio_get(pin);

            if (value_len < 1) { return 0; }
            value[0] = (uint8_t)val;
        }
        rval = 1;   // One byte value.
    }
    else { POST_ERROR("no io handle!"); }

    return rval;
}


PRIVATE bool IOSERV_Write_GPIO(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    uint32_t val;
    if (!Att_Get_Val(&val, buf, len)) { return false; }
    
    if (att_value->iohandle != BAD_PIN_NUMBER)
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
PRIVATE void gpio_update(uint pin);

PRIVATE int64_t debounce_alarm(alarm_id_t id, void* user_data)
{
    UNUSED(id);
    uint pin = (uint)(uintptr_t)user_data;

    recheck_pending[pin] = false;
    gpio_update(pin);
    return 0;                       // One shot.
}


PRIVATE void gpio_update(uint pin)
{
    bool level = gpio_get(pin);

    if (set_gpio_state(pin, level))
    {
        ATT_VALUE* att_val = pin_handle[pin];
        char bit = level;

        if (att_val) { Att_Value_Notify(att_val, &bit, sizeof bit); }
    }
    else if (level != ((atomic_load(&last_gpio_state) >> pin) & 1) && !recheck_pending[pin])
    {
        recheck_pending[pin] = true;    // Set first: the alarm may fire at once.

        if (alarm_pool_add_alarm_in_ms(debounce_pool, debounce_ms[pin], debounce_alarm, (void*)(uintptr_t)pin, true) < 0)
        {
            recheck_pending[pin] = false;
        }
    }
}

PRIVATE void gpio_callback(uint port_pin, uint32_t events)
{
    UNUSED(events);
    if (port_pin <= PICOPIN_MAX && input_configured[port_pin]) { gpio_update(port_pin); }
}


PRIVATE bool IOSERV_Initialize_GPIO_Input(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 1 || port_pins[0] > PICOPIN_MAX) { return POST_ERROR("Invalid GPIO input pin!"); }
    uint8_t pin = port_pins[0];
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Pin %u is already reserved!", pin); }
    hard_assert(get_core_num() == 1);
    if (!debounce_pool) debounce_pool = alarm_pool_create_with_unused_hardware_alarm(PICOPIN_MAX + 1);
    if (!debounce_pool) { PicoPin_Release(&Pico_Pins, pin); return POST_ERROR("Unable to create debounce alarm pool!"); }

    handle_t handle = New_Characteristic(name, READ_ONLY, 0, 0, 0, IOTYPE_INPUT, unit_id);
    ATT_VALUE* val = Att_Values_Add(handle, name, IOTYPE_INPUT, (uintptr_t)pin, unit_id, GPIO_VALUE_LEN, 0, user_desc);
    if (!val) { PicoPin_Release(&Pico_Pins, pin); return POST_ERROR("Unable to register input '%s'!", name); }

    pin_handle[pin] = val;
    gpio_init(pin); gpio_set_dir(pin, GPIO_IN);
    bool initial = gpio_get(pin);
    if (initial) atomic_fetch_or(&last_gpio_state, (uint_fast32_t)1u << pin);
    else atomic_fetch_and(&last_gpio_state, ~((uint_fast32_t)1u << pin));
    last_change_time[pin] = to_ms_since_boot(get_absolute_time());
    debounce_ms[pin] = DEBOUNCE_MS;
    input_configured[pin] = true;
    gpio_set_irq_enabled_with_callback(pin, GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE, true, &gpio_callback);
    ++unit_id;
    return true;
}


PRIVATE bool IOSERV_Initialize_GPIO_Output(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 1 || port_pins[0] > PICOPIN_MAX) { return POST_ERROR("Invalid GPIO output pin!"); }
    uint8_t pin = port_pins[0];
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Can't reserve port pin %u!", pin); }
    handle_t handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_OUTPUT, unit_id);
    ATT_VALUE* val = Att_Values_Add(handle, name, IOTYPE_OUTPUT, (uintptr_t)pin, unit_id, GPIO_VALUE_LEN, 0, user_desc);
    if (!val) { PicoPin_Release(&Pico_Pins, pin); return POST_ERROR("Unable to register output '%s'!", name); }
    gpio_init(pin); gpio_set_dir(pin, GPIO_OUT);
    ++unit_id;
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
