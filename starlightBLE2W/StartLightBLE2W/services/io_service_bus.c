// File: io_service_bus.c

#include "common.h"
#include "io_service_bus.h"

#include <pico/stdlib.h>

#include <stdio.h>

#include "error.h"
#include "picopins.h"

PRIVATE uint16_t unit_id = 1;


PRIVATE bool IOSERV_Write_Bus(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    if (!att_value || !att_value->iohandle) { return POST_ERROR("No bus pin list!"); }

    uint32_t val;

    if (!Att_Get_Val(&val, buf, len)) { return false; }

    uint8_t* pins = (uint8_t*)att_value->iohandle;

    for (size_t i = 0; i < MAX_PICOPINS && pins[i] != BAD_PIN_NUMBER; ++i)
    {
        gpio_put(pins[i], (val >> i) & 1u);
    }
    return true;
}

PRIVATE uint16_t IOSERV_Read_Bus(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    if (!att_value || !att_value->iohandle) { return 0; }
    if (!value) { return BUS_VALUE_LEN; }
    if (value_len < BUS_VALUE_LEN) { return 0; }
    uint8_t* pins = (uint8_t*)att_value->iohandle;
    uint32_t val = 0;
    for (size_t i = 0; i < MAX_PICOPINS && pins[i] != BAD_PIN_NUMBER; ++i)
        if (gpio_get(pins[i])) { val |= (uint32_t)1u << i; }
    value[0] = (uint8_t)val; value[1] = (uint8_t)(val >> 8);
    value[2] = (uint8_t)(val >> 16); value[3] = (uint8_t)(val >> 24);
    return BUS_VALUE_LEN;
}

PRIVATE bool IOSERV_Initialize_OutBus(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    static int next_bus = 0;
    static uint8_t bus_pins[MAX_BUSSES][MAX_PICOPINS + 1];
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count == 0 || pin_count > MAX_PICOPINS) { return POST_ERROR("Invalid BUS pin list!"); }
    if (next_bus >= MAX_BUSSES) { return POST_ERROR("Maximum number of BUS services reached!"); }

    for (size_t i = 0; i < pin_count; ++i) {
        if (port_pins[i] > PICOPIN_MAX) { return POST_ERROR("Invalid pin %lu!", port_pins[i]); }
        for (size_t j = 0; j < i; ++j) if (port_pins[j] == port_pins[i]) { return POST_ERROR("Duplicate BUS pin %lu!", port_pins[i]); }
    }

    size_t reserved = 0;

    for (; reserved < pin_count; ++reserved) 
    {
        if (!PicoPin_Reserve(&Pico_Pins, port_pins[reserved])) 
        {
            while (reserved) { --reserved; PicoPin_Release(&Pico_Pins, port_pins[reserved]); }

            return POST_ERROR("Can't reserve pin %lu!", port_pins[reserved]);
        }
    }

    uint8_t* bus = bus_pins[next_bus];

    memcpy(bus, port_pins, pin_count);
    bus[pin_count] = BAD_PIN_NUMBER;

    for (size_t i = 0; i < pin_count; ++i) { gpio_init(port_pins[i]); gpio_set_dir(port_pins[i], GPIO_OUT); }

    handle_t handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_OUTBUS, unit_id);

    if (!Att_Values_Add(handle, name, IOTYPE_OUTBUS, (uintptr_t)bus, unit_id, BUS_VALUE_LEN, 0, user_desc)) 
    {
        for (size_t i = 0; i < pin_count; ++i) PicoPin_Release(&Pico_Pins, port_pins[i]);
        return false;
    }

    ++next_bus; ++unit_id;

    return true;
}

PUBLIC ioserv_function_t IOServ_Output_Bus = 
{
    "OUTBUS",
    IOSERV_Initialize_OutBus,
    IOSERV_Read_Bus,
    IOSERV_Write_Bus
};


// End of file: io_service_bus.c
