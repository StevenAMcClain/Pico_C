// File: io_service_pwm.c

#include "common.h"
#include "io_service_pwm.h"

#include <stdio.h>

#include "error.h"
#include "picopins.h"
#include "picopwm.h"

PRIVATE uint16_t unit_id = 1;


PRIVATE bool IOSERV_Write_PWM(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    uint32_t val;
    if (!Att_Get_Val(&val, buf, len)) { return false; }
    
    if (val > 1000) { return POST_ERROR("PWM value must be 0..1000!"); }

    bool result = false;

    if (att_value->iohandle != BAD_PIN_NUMBER)
    {
        int pin = (uint)att_value->iohandle;

        PicoPWM_Set_Bright(pin, val);
        result = true;
    }
    else { POST_ERROR("no io handle!"); }

    return result;
}


PRIVATE uint16_t IOSERV_Read_PWM(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    uint16_t rval = 0;

    if (att_value->iohandle != BAD_PIN_NUMBER)
    {
        if (value)
        {
            int pin = (uint)att_value->iohandle;
            int val = PicoPWM_Get_Bright(pin);

            DBG(0, DEBUG_BLESERVICE, "<PWM> pin %d, value %d, value_len %d\n", pin, val, value_len);

            if (value_len >= 2)
            {
                value[0] = val & 0xFF;
                value[1] = (val >> 8) & 0xFF;
                rval = 2;   // Two byte value.
            }
            else { POST_ERROR("value buffer too small(%p, %d)!", value, value_len); }
        }
        else { rval = 2; }   // Two byte value.
    }
    else { POST_ERROR("no io handle!"); }

    return rval;
}


PUBLIC bool IOSERV_Initialize_PWM(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 1 || port_pins[0] > PICOPIN_MAX) { return POST_ERROR("Invalid PWM pin!"); }
    uint8_t pin = port_pins[0];
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Can't reserve port pin %u!", pin); }
    if (!PicoPWM_Initialize(pin, USE_LINEAR)) { PicoPin_Release(&Pico_Pins, pin); return POST_ERROR("PWM initialization failed on pin %u!", pin); }
    handle_t handle = New_Characteristic(name, CAN_WRITE, GATT_UNIT_PERCENTAGE, GATT_FMT_UINT16, GATT_EXP_DECI, IOTYPE_PWM, unit_id);
    if (!Att_Values_Add(handle, name, IOTYPE_PWM, (uintptr_t)pin, unit_id, PWM_VALUE_LEN, 0, user_desc)) {
        PicoPin_Release(&Pico_Pins, pin);
        return false;
    }
    ++unit_id;
    return true;
}


PUBLIC ioserv_function_t IOServ_PWM = 
{
    "PWM",
    IOSERV_Initialize_PWM,
    IOSERV_Read_PWM,
    IOSERV_Write_PWM
};


// End of file: io_service_pwm.c
