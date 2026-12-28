
// File: io_service_gpio.c

#include "common.h"
#include "io_service_gpio.h"

#include <stdint.h>

#include <hardware/gpio.h>
#include <pico/stdlib.h>

#include "error.h"
#include "picopins.h"


//--------------------------------------------------
// Configuration
//--------------------------------------------------

#define GPIO_DEBOUNCE_DEFAULT_MS  10


// Compatibility definition for Pico SDK versions
// that do not provide ALARM_ID_INVALID.
#ifndef ALARM_ID_INVALID
#define ALARM_ID_INVALID ((alarm_id_t)0)
#endif


//--------------------------------------------------
// Private state
//--------------------------------------------------

PRIVATE alarm_pool_t* debounce_pool = NULL;

PRIVATE uint16_t unit_id = 1;

PRIVATE ATT_VALUE* pin_handle[PICOPIN_MAX + 1] = {0};

PRIVATE bool input_configured[PICOPIN_MAX + 1] = {0};

// Accepted state, one entry per GPIO.
PRIVATE bool accepted_gpio_state[PICOPIN_MAX + 1] = {0};

// Independent debounce state for each GPIO.
PRIVATE uint16_t debounce_ms[PICOPIN_MAX + 1] = {0};

PRIVATE uint32_t last_edge_time[PICOPIN_MAX + 1] = {0};

PRIVATE alarm_id_t debounce_alarm_id[PICOPIN_MAX + 1] = {0};


//--------------------------------------------------
// GPIO state management
//--------------------------------------------------

PRIVATE bool GPIO_Get_Accepted_State(uint pin)
{
    return accepted_gpio_state[pin];
}


PRIVATE void GPIO_Set_Accepted_State(uint pin, bool state)
{
    accepted_gpio_state[pin] = state;
}


//--------------------------------------------------
// Debounce management
//--------------------------------------------------

PRIVATE void gpio_update(uint pin);

PRIVATE int64_t debounce_alarm(alarm_id_t id, void* user_data);


// Schedule a debounce check for one pin.
//
PRIVATE bool debounce_schedule(uint pin, uint32_t delay_ms)
{
    alarm_id_t id = alarm_pool_add_alarm_in_ms(
        debounce_pool,
        delay_ms,
        debounce_alarm,
        (void*)(uintptr_t)pin,
        true
    );

    if (id == ALARM_ID_INVALID)
        return false;

    debounce_alarm_id[pin] = id;

    return true;
}


// Restart debounce whenever a physical edge occurs.
//
PRIVATE void debounce_start(uint pin)
{
    last_edge_time[pin] =
        to_ms_since_boot(get_absolute_time());

    // Cancel the previous debounce alarm.
    alarm_id_t old_id = debounce_alarm_id[pin];

    if (old_id != ALARM_ID_INVALID)
    {
        alarm_pool_cancel_alarm(debounce_pool, old_id);

        debounce_alarm_id[pin] = ALARM_ID_INVALID;
    }

    // Start a fresh debounce interval.
    if (!debounce_schedule(pin, debounce_ms[pin]))
    {
        POST_ERROR("Unable to schedule GPIO debounce alarm for pin %u!", pin);
    }
}


// Alarm callback.
//
PRIVATE int64_t debounce_alarm(alarm_id_t id, void* user_data)
{
    uint pin = (uint)(uintptr_t)user_data;

    if (pin > PICOPIN_MAX)
        return 0;

    // Ignore an alarm that is no longer current.
    if (debounce_alarm_id[pin] != id)
        return 0;

    debounce_alarm_id[pin] = ALARM_ID_INVALID;

    gpio_update(pin);

    return 0;
}


// Accept a GPIO transition only after the input has remained
// stable for the entire debounce interval.
//
PRIVATE void gpio_update(uint pin)
{
    uint32_t now = to_ms_since_boot(get_absolute_time());

    uint32_t elapsed = now - last_edge_time[pin];

    // Input has not been stable long enough.
    if (elapsed < debounce_ms[pin])
    {
        uint32_t remaining = debounce_ms[pin] - elapsed;

        if (!debounce_schedule(pin, remaining))
        {
            POST_ERROR("Unable to reschedule GPIO debounce for pin %u!", pin);
        }

        return;
    }

    // Read actual GPIO level.
    bool level = gpio_get(pin);

    // No change from the last accepted state.
    if (level == GPIO_Get_Accepted_State(pin))
        return;

    // Accept the new state.
    GPIO_Set_Accepted_State(pin, level);

    // Notify ATT subscribers.
    ATT_VALUE* att_val = pin_handle[pin];

    if (att_val)
    {
        uint8_t value = level;

        Att_Value_Notify(att_val, &value, sizeof value);
    }
}


//--------------------------------------------------
// GPIO interrupt handling
//--------------------------------------------------

// Called for both rising and falling physical edges.
//
PRIVATE void gpio_callback(uint port_pin, uint32_t events)
{
    UNUSED(events);

    if (port_pin <= PICOPIN_MAX &&
        input_configured[port_pin])
    {
        debounce_start(port_pin);
    }
}


//--------------------------------------------------
// ATT read
//--------------------------------------------------

PRIVATE uint16_t IOSERV_Read_GPIO(
    ATT_VALUE* att_value,
    uint8_t* value,
    uint16_t value_len)
{
    if (att_value->iohandle == BAD_PIN_NUMBER)
    {
        POST_ERROR("No IO handle!");
        return 0;
    }

    if (value && value_len < 1)
        return 0;

    if (value)
    {
        int pin = (int)att_value->iohandle;

        value[0] = (uint8_t)gpio_get(pin);
    }

    return 1;
}


//--------------------------------------------------
// ATT write
//--------------------------------------------------

PRIVATE bool IOSERV_Write_GPIO(
    ATT_VALUE* att_value,
    const uint8_t* buf,
    uint16_t len)
{
    uint32_t val;

    if (!Att_Get_Val(&val, buf, len))
        return false;

    if (att_value->iohandle == BAD_PIN_NUMBER)
    {
        POST_ERROR("No IO handle!");
        return false;
    }

    int pin = (int)att_value->iohandle;

    gpio_put(pin, val != 0);

    return true;
}


//--------------------------------------------------
// GPIO input initialization
//--------------------------------------------------

PRIVATE bool IOSERV_Initialize_GPIO_Input(
    const char* name,
    uint32_t* port_pins,
    size_t pin_count,
    const char* user_desc)
{
    if (!Att_Values_Can_Add(name))
        return POST_ERROR("Can't add '%s'!", name ? name : "?");

    if (!port_pins ||
        pin_count < 1 ||
        port_pins[0] > PICOPIN_MAX)
    {
        return POST_ERROR("Invalid GPIO input pin!");
    }

    uint8_t pin = (uint8_t)port_pins[0];

    if (!PicoPin_Reserve(&Pico_Pins, pin))
        return POST_ERROR("Pin %u is already reserved!", pin);

    // GPIO services and debounce callbacks belong to core 1.
    hard_assert(get_core_num() == 1);

    // Create shared debounce alarm pool.
    if (!debounce_pool)
    {
        debounce_pool =
            alarm_pool_create_with_unused_hardware_alarm(
                PICOPIN_MAX + 1
            );
    }

    if (!debounce_pool)
    {
        PicoPin_Release(&Pico_Pins, pin);

        return POST_ERROR("Unable to create debounce alarm pool!");
    }

    handle_t handle = New_Characteristic(
        name,
        READ_ONLY,
        0, 0, 0,
        IOTYPE_INPUT,
        unit_id
    );

    ATT_VALUE* val = Att_Values_Add(
        handle,
        name,
        IOTYPE_INPUT,
        (uintptr_t)pin,
        unit_id,
        GPIO_VALUE_LEN,
        0,
        user_desc
    );

    if (!val)
    {
        PicoPin_Release(&Pico_Pins, pin);

        return POST_ERROR("Unable to register input '%s'!", name);
    }

    // Associate ATT characteristic with GPIO.
    pin_handle[pin] = val;

    // Configure GPIO.
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);

    // Initialize accepted state from actual pin level.
    bool initial = gpio_get(pin);

    GPIO_Set_Accepted_State(pin, initial);

    // Initialize debounce state.
    debounce_ms[pin] = GPIO_DEBOUNCE_DEFAULT_MS;

    last_edge_time[pin] =
        to_ms_since_boot(get_absolute_time());

    debounce_alarm_id[pin] = ALARM_ID_INVALID;

    // Enable both rising and falling edge interrupts.
    input_configured[pin] = true;

    gpio_set_irq_enabled_with_callback(
        pin,
        GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE,
        true,
        &gpio_callback
    );

    ++unit_id;

    return true;
}


//--------------------------------------------------
// GPIO output initialization
//--------------------------------------------------

PRIVATE bool IOSERV_Initialize_GPIO_Output(
    const char* name,
    uint32_t* port_pins,
    size_t pin_count,
    const char* user_desc)
{
    if (!Att_Values_Can_Add(name))
        return POST_ERROR("Can't add '%s'!", name ? name : "?");

    if (!port_pins ||
        pin_count < 1 ||
        port_pins[0] > PICOPIN_MAX)
    {
        return POST_ERROR("Invalid GPIO output pin!");
    }

    uint8_t pin = (uint8_t)port_pins[0];

    if (!PicoPin_Reserve(&Pico_Pins, pin))
        return POST_ERROR("Can't reserve port pin %u!", pin);

    handle_t handle = New_Characteristic(
        name,
        CAN_WRITE,
        0, 0, 0,
        IOTYPE_OUTPUT,
        unit_id
    );

    ATT_VALUE* val = Att_Values_Add(
        handle,
        name,
        IOTYPE_OUTPUT,
        (uintptr_t)pin,
        unit_id,
        GPIO_VALUE_LEN,
        0,
        user_desc
    );

    if (!val)
    {
        PicoPin_Release(&Pico_Pins, pin);

        return POST_ERROR("Unable to register output '%s'!", name);
    }

    gpio_init(pin);
    gpio_set_dir(pin, GPIO_OUT);

    ++unit_id;

    return true;
}


//--------------------------------------------------
// IO service registrations
//--------------------------------------------------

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
