// File: io_service_led.c

#include "common.h"
#include "io_service_led.h"

#include <stdio.h>

#include "error.h"
#include "picopins.h"
#include "picopwm.h"

PRIVATE uint16_t unit_id = 1;

PRIVATE uint16_t scale_255_to_1000(uint8_t x)
{
    return (uint16_t)((x * 1000 + 127) / 255);
}


PRIVATE uint8_t scale_1000_to_255(uint16_t x)
{
    if (x > 1000) { x = 1000; }    // clamp input to valid range

    // inverse of (x * 1000) / 255
    // y = (x * 255) / 1000, with rounding
    return (uint8_t)((x * 255 + 500) / 1000);
}


PRIVATE bool IOSERV_Write_Led(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    uint32_t val;
    if (!Att_Get_Val(&val, buf, len)) { return false; }
    
    bool result = false;

    if (att_value)
    {
        uint32_t pins = (uint32_t)att_value->iohandle;

        uint8_t   red_pin =  pins        & 0xFF;
        uint8_t green_pin = (pins >> 8)  & 0xFF;
        uint8_t  blue_pin = (pins >> 16) & 0xFF;
        uint8_t white_pin = (pins >> 24) & 0xFF;

        uint8_t   red_val =  val        & 0xFF;
        uint8_t green_val = (val >> 8)  & 0xFF;
        uint8_t  blue_val = (val >> 16) & 0xFF;
        uint8_t white_val = (val >> 24) & 0xFF;

        if (  red_pin != BAD_PIN_NUMBER)   { PicoPWM_Set_Bright(  red_pin, scale_255_to_1000(  red_val)); result = true; }
        if (green_pin != BAD_PIN_NUMBER)   { PicoPWM_Set_Bright(green_pin, scale_255_to_1000(green_val)); result = true; }
        if ( blue_pin != BAD_PIN_NUMBER)   { PicoPWM_Set_Bright( blue_pin, scale_255_to_1000( blue_val)); result = true; }
        if (white_pin != BAD_PIN_NUMBER)   { PicoPWM_Set_Bright(white_pin, scale_255_to_1000(white_val)); result = true; }
    }
    else { POST_ERROR("No IO handle!"); }

    return result;
}


PRIVATE uint16_t IOSERV_Read_Led(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    uint16_t rval = 0;

    if (att_value->iohandle)
    {
        if (value && value_len >= 4)
        {
            uint32_t pins = (uint32_t)att_value->iohandle;

            uint8_t   red_pin =  pins        & 0xFF;
            uint8_t green_pin = (pins >> 8)  & 0xFF;
            uint8_t  blue_pin = (pins >> 16) & 0xFF;
            uint8_t white_pin = (pins >> 24) & 0xFF;

            uint8_t   red_val = (  red_pin != BAD_PIN_NUMBER) ? scale_1000_to_255(PicoPWM_Get_Bright(  red_pin)) : 0;
            uint8_t green_val = (green_pin != BAD_PIN_NUMBER) ? scale_1000_to_255(PicoPWM_Get_Bright(green_pin)) : 0;
            uint8_t  blue_val = ( blue_pin != BAD_PIN_NUMBER) ? scale_1000_to_255(PicoPWM_Get_Bright( blue_pin)) : 0;
            uint8_t white_val = (white_pin != BAD_PIN_NUMBER) ? scale_1000_to_255(PicoPWM_Get_Bright(white_pin)) : 0;

            DBG(0, DEBUG_BLESERVICE, "pins %d %d %d %d, vals %d %d %d %d\n", red_pin, green_pin, blue_pin, white_pin, red_val, green_val, blue_val, white_val);

            value[0] = red_val;
            value[1] = green_val;
            value[2] = blue_val;
            value[3] = white_val;
        }
        else { if (value) { POST_ERROR("Value buffer too small(%p, %d)!", value, value_len); } }

        rval = (value && value_len < 4) ? 0 : 4;   // Four bytes value.
    }
    else { POST_ERROR("No io handle!"); }

    return rval;
}


PRIVATE bool IOSERV_Initialize_Led(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count == 0 || pin_count > NUM_LED_PINS) { return POST_ERROR("LED requires 1..%d pins!", NUM_LED_PINS); }
    uint8_t pins[NUM_LED_PINS] = { BAD_PIN_NUMBER, BAD_PIN_NUMBER, BAD_PIN_NUMBER, BAD_PIN_NUMBER };
    uint32_t packed = 0;
    for (size_t i = 0; i < pin_count; ++i) {
        pins[i] = port_pins[i];
        if (pins[i] > PICOPIN_MAX) return POST_ERROR("Invalid LED pin %u!", pins[i]);
        for (size_t j = 0; j < i; ++j) if (pins[j] == pins[i]) return POST_ERROR("Duplicate LED pin %u!", pins[i]);
        if (PicoPin_isReserved(&Pico_Pins, pins[i])) return POST_ERROR("Pin %u is already reserved!", pins[i]);
        packed |= (uint32_t)pins[i] << (8 * i);
    }
    size_t reserved = 0;
    for (; reserved < pin_count; ++reserved) {
        if (!PicoPin_Reserve(&Pico_Pins, pins[reserved])) {
            while (reserved) PicoPin_Release(&Pico_Pins, pins[--reserved]);
            return POST_ERROR("Unable to reserve LED pin!");
        }
    }
    for (size_t i = 0; i < pin_count; ++i) {
        if (!PicoPWM_Initialize(pins[i], USE_GAMMA)) {
            for (size_t j = 0; j < pin_count; ++j) PicoPin_Release(&Pico_Pins, pins[j]);
            return POST_ERROR("PWM initialization failed on LED pin %u!", pins[i]);
        }
    }
    handle_t handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_LED, unit_id);
    if (!Att_Values_Add(handle, name, IOTYPE_LED, (uintptr_t)packed, unit_id, LED_VALUE_LEN, 0, user_desc)) {
        for (size_t i = 0; i < pin_count; ++i) PicoPin_Release(&Pico_Pins, pins[i]);
        return false;
    }
    ++unit_id;
    return true;
}


PUBLIC ioserv_function_t IOServ_Led = 
{
    "LED",
    IOSERV_Initialize_Led,
    IOSERV_Read_Led,
    IOSERV_Write_Led
};


// End of file: io_service_led.c
