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



PRIVATE bool IOSERV_Write_Strip(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    UNUSED(buf);  UNUSED(len);
    bool result = false;

    if (att_value->iohandle != BAD_PIN_NUMBER)
    {
//        int pin = (uint)att_value->iohandle;

//        PicoPWM_Set_Bright(pin, val);
        result = true;
    }
    else { POST_ERROR("No io handle!"); }

    return result;
}


PRIVATE uint16_t IOSERV_Read_Strip(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    uint16_t rval = 0;

    if (att_value->iohandle != BAD_PIN_NUMBER)
    {
        if (value && value_len >= 2)
        {
            int pin = (uint)att_value->iohandle;
            int val = 666;

            DBG(0, DEBUG_BLESERVICE, "<STRIP> pin %d, value %d, value_len %d\n", pin, val, value_len);

            value[0] = val;
            value[1] = (val >> 8) & 0xFF;
        }
        rval = 2;   // Two byte value.
    }
    else { POST_ERROR("No io handle!"); }

    return rval;
}


PRIVATE bool IOSERV_Initialize_Strip(const char* name, uint8_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    
    if (!port_pins || pin_count < 2) { return POST_ERROR("Must provide a pin and number of LEDs!"); }

    int port_pin = *port_pins;
    int num_leds = port_pins[1];
    int is_rgbw = (pin_count >= 3) ? port_pins[2] : 0;

    if (PicoPin_Reserve(&Pico_Pins, port_pin))
    {
        handle_t handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_STRIP, unit_id++);

        WS2812_Setup_Pio(port_pin, num_leds, is_rgbw);

        return Att_Values_Add(handle, name, IOTYPE_STRIP, (uintptr_t)port_pin, STRIP_VALUE_LEN, 0, user_desc) != NULL;
    }
    else { POST_ERROR("Can't reserve port pin %d!", port_pin); }

    return false;
}


PUBLIC ioserv_function_t IOServ_Strip = 
{
    "STRIP",
    IOSERV_Initialize_Strip,
    IOSERV_Read_Strip,
    IOSERV_Write_Strip
};


// End of file: io_service_strip.c
