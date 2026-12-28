// File: io_service_pwm.c

#include "common.h"
#include "io_service_pwm.h"

#include <stdio.h>

#include "error.h"
#include "picopins.h"
#include "picopwm.h"

PRIVATE uint16_t pwm_unit_id = 1;
PRIVATE uint16_t servo_unit_id = 1;


// Shared by the PWM and servo services.
PRIVATE bool IOSERV_Write_PWM(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    uint32_t val;
    if (!Att_Get_Val(&val, buf, len)) { return false; }

    if (val == UINT32_MAX) { val = PWM_OFF; }      // Sign-extended -1.

    if (val > MAX_BRIGHT && val != PWM_OFF) { return POST_ERROR("Value must be -1 or 0..%d!", MAX_BRIGHT); }

    if (att_value->iohandle == BAD_PIN_NUMBER) { return POST_ERROR("no io handle!"); }

    PicoPWM_Set_Bright((uint8_t)att_value->iohandle, val);
    return true;
}


// Shared by the PWM and servo services.
PRIVATE uint16_t IOSERV_Read_PWM(ATT_VALUE* att_value, uint8_t* value, uint16_t value_len)
{
    if (att_value->iohandle == BAD_PIN_NUMBER) { POST_ERROR("no io handle!"); return 0; }

    if (!value) { return 2; }   // Two byte value.

    if (value_len < 2) { POST_ERROR("value buffer too small(%p, %d)!", (void*)value, value_len); return 0; }

    uint8_t pin = (uint8_t)att_value->iohandle;
    uint32_t val = PicoPWM_Get_Bright(pin);

    DBG(0, DEBUG_BLESERVICE, "<PWM> pin %d, value %u, value_len %d\n", pin, (unsigned)val, value_len);

    value[0] = val & 0xFF;
    value[1] = (val >> 8) & 0xFF;
    return 2;
}


PRIVATE bool IOSERV_Add_Output(const char* name, const uint32_t* port_pins, size_t pin_count,
                               const char* user_desc, bool servo)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 1 || port_pins[0] > PICOPIN_MAX) { return POST_ERROR("Invalid PWM pin!"); }

    uint8_t pin = (uint8_t)port_pins[0];
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Can't reserve port pin %u!", pin); }

    bool ok = servo ? PicoPWM_Initialize_Servo(pin) : PicoPWM_Initialize(pin, USE_LINEAR);
    if (!ok)
    {
        PicoPin_Release(&Pico_Pins, pin);
        return POST_ERROR("PWM initialization failed on pin %u!", pin);
    }

    uint16_t* unit_id = servo ? &servo_unit_id : &pwm_unit_id;
    handle_t handle = New_Characteristic(name, CAN_WRITE, GATT_UNIT_PERCENTAGE, GATT_FMT_UINT16, GATT_EXP_DECI,
                                         servo ? IOTYPE_SERVO : IOTYPE_PWM, *unit_id);

    if (!Att_Values_Add(handle, name, servo ? IOTYPE_SERVO : IOTYPE_PWM, (uintptr_t)pin, *unit_id,
                        PWM_VALUE_LEN, 0, user_desc))
    {
        PicoPWM_Release(pin);
        PicoPin_Release(&Pico_Pins, pin);
        return false;
    }

    ++*unit_id;
    return true;
}


PUBLIC bool IOSERV_Initialize_PWM(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    return IOSERV_Add_Output(name, port_pins, pin_count, user_desc, false);
}


PUBLIC bool IOSERV_Initialize_Servo(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    return IOSERV_Add_Output(name, port_pins, pin_count, user_desc, true);
}


PUBLIC ioserv_function_t IOServ_PWM = 
{
    "PWM",
    IOSERV_Initialize_PWM,
    IOSERV_Read_PWM,
    IOSERV_Write_PWM
};


PUBLIC ioserv_function_t IOServ_Servo = 
{
    "SERVO",
    IOSERV_Initialize_Servo,
    IOSERV_Read_PWM,
    IOSERV_Write_PWM
};


// End of file: io_service_pwm.c
