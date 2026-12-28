// File: cmd_srvs.c

#include "common.h"
#include "cmd_srvs.h"

#include "error.h"
#include "ABLE_service.h"

#define MAX_PINS 8

typedef enum
{
    LIST_OPTION_NONE = 0,
    LIST_OPTION_CMDS,
    LIST_OPTION_SRVS,
    LIST_OPTION_VARS,

} LIST_OPTION_CODE;


//---------------------------------------------------------------------------------------------------------------------------------------
//
PRIVATE void setup_service(context_t* context, keyword_t* key)   //,    ** msgp, size_t* len, const char* glob, void* arg
{
    UNUSED(context);
    UNUSED(key);
//    return Result_CString(context, "do_Dump_Srvs_List");
}


PRIVATE keyword_t keyword_list[] = 
{ 
    {"IN",    IOTYPE_INPUT,  1,        1, 0, setup_service, "GPIO Input pin."},
    {"OUT",   IOTYPE_OUTPUT, 1,        1, 0, setup_service, "GPIO Output pin."},
    {"PWM",   IOTYPE_PWM,    1,        1, 0, setup_service, "PIN with PWM on it."},
    {"OBUS",  IOTYPE_OUTBUS, 1, MAX_PINS, 0, setup_service, "Output buss."},
    {"LED",   IOTYPE_LED,    4,        4, 0, setup_service, "LED with up to four PWMS."},
    {"STRIP", IOTYPE_STRIP,  2,        3, 0, setup_service, "Strip of LEDS"},
    {"SERVO", IOTYPE_SERVO,  1,        1, 0, setup_service, "PIN with Servo Motor."},
};

PRIVATE const keyword_array_t list_keywords = { ARRAY_SIZE(keyword_list), keyword_list };



PRIVATE bool device_init(IOTYPE type, const char* name, uint32_t* port_pins, size_t pin_count, const char* desc)
{
    const ioserv_function_t* device = io_service_get_device(type);

    if (device) { return device->init(name, port_pins, pin_count, desc); }

    return false;
}

PRIVATE bool pin_is_ok(uint8_t pin)
{
    UNUSED(pin);
// Add in the real pin allocations from PicoPins
    return true;
}

//==========================================================================================================================
//
PUBLIC const atom_t* do_srvs_command(context_t* context, const command_t* match, size_t argc, const atom_t** argv)
{
    UNUSED(context);
    UNUSED(match);

    if (!argc) { return POST_ERROR("Must have at least a service name!"); }

    const atom_t* atom = *argv;
    keyword_t* keyword = Match_Argument_Key(&list_keywords, atom);

    if (keyword && keyword->data) 
    {
        switch (keyword->code)
        {
            case IOTYPE_INPUT: case IOTYPE_OUTPUT: case IOTYPE_PWM: case IOTYPE_STRIP: case IOTYPE_LED: case IOTYPE_OUTBUS: case IOTYPE_SERVO: { break; }
            default:
            {
                if (atom && atom->type == ATOM_TYPE_WORD)
                {
                    const char* name = atom->data.word;
                    return POST_ERROR("Unknown service type '%s'!", name);
                }
                else { return POST_ERROR("Expecting service name!"); }
            }
        }

        uint8_t expect = keyword->min_arity;
        uint32_t pins[MAX_PINS];
        size_t pin_count = 0;

        if (expect)
        {
            if (expect > argc - 2)  { expect = argc - 2; }

            while (pin_count < expect)
            {
                FLOAT_TYPE val = 0;

                atom = argv[1 + pin_count];

                if (Atom_To_Number(atom, &val))
                {
                    uint32_t pin = val;

                    if (pin_is_ok(pin)) { pins[pin_count++] = pin; }
                    else { return POST_ERROR("Invalid pin number %lu!", pin); }
                }
                else { return POST_ERROR("Expecting a pin number!"); }
            }

            atom = argv[1 + pin_count];

            if (atom && atom->type == ATOM_TYPE_WORD)
            {
                const char* name = atom->data.word;

                if (device_init(keyword->code, name, pins, pin_count, ""))
                {
                    return Result_Printf(context, "Starting '%s' -> '%s'", keyword->name, name);
                }
                else {return POST_ERROR("Cannot start service\n"); }
            }
        }
    }

    return NULL;
}


// End of file: cmd_srvs.c
