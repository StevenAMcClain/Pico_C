// File: io_service_strip.c


#include "common.h"
#include "io_service_strip.h"

#include <stdio.h>

#include "error.h"
#include "picopins.h"
#include "ws2812.h"

PRIVATE uint8_t unit_id = 0;

//#include "pattern_executor.h"   // For Pattern_Execute().
//bool Pattern_Execute(const char *pattern, uint16_t *array, size_t array_size);



// Reserved extension point: future writes will parse and dispatch named patterns.
PRIVATE bool IOSERV_Write_Strip(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    UNUSED(att_value); UNUSED(buf); UNUSED(len);
    return false;
}

PRIVATE uint16_t IOSERV_Read_Strip(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    if (!att_value || att_value->iohandle == BAD_PIN_NUMBER) { return 0; }
    if (value && value_len < STRIP_VALUE_LEN) { return 0; }
    uint16_t count = (uint16_t)att_value->value;
    if (value) { value[0] = (uint8_t)count; value[1] = (uint8_t)(count >> 8); }
    return STRIP_VALUE_LEN;
}

PRIVATE bool IOSERV_Initialize_Strip(const char* name, uint8_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 2) { return POST_ERROR("Must provide a pin and LED count!"); }
    uint8_t pin = port_pins[0];
    uint16_t led_count = port_pins[1];
    bool is_rgbw = pin_count >= 3 ? (port_pins[2] != 0) : false;
    if (pin > PICOPIN_MAX || led_count == 0) { return POST_ERROR("Invalid strip pin or LED count!"); }
    if (pin_count >= 3 && port_pins[2] > 1) { return POST_ERROR("RGBW flag must be 0 or 1!"); }
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Can't reserve strip pin %u!", pin); }
    if (!WS2812_Setup_Pio(pin, led_count, is_rgbw)) {
        PicoPin_Release(&Pico_Pins, pin);
        return POST_ERROR("WS2812 setup failed on pin %u!", pin);
    }
    handle_t handle = New_Characteristic(name, READ_ONLY, 0, 0, 0, IOTYPE_STRIP, unit_id);
    if (!Att_Values_Add(handle, name, IOTYPE_STRIP, (uintptr_t)pin, STRIP_VALUE_LEN, (uintptr_t)led_count, user_desc)) {
        PicoPin_Release(&Pico_Pins, pin);
        return false;
    }
    ++unit_id;
    return true;
}


PUBLIC ioserv_function_t IOServ_Strip = 
{
    "STRIP",
    IOSERV_Initialize_Strip,
    IOSERV_Read_Strip,
    IOSERV_Write_Strip
};


// End of file: io_service_strip.c
