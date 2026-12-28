// File: io_service_strip.c


#include "common.h"
#include "io_service_strip.h"

#include <stdio.h>

#include "error.h"
#include "palette.h"
#include "pattern_executor.h"   // For Pattern_Execute().
#include "picopins.h"
#include "ws2812.h"

PRIVATE uint16_t unit_id = 1;

#define STRIP_MAX_COMMAND 256

PRIVATE char pattern[STRIP_MAX_COMMAND] = {0};


typedef struct
{
    uint8_t pin;
    uint16_t led_count;
    bool is_rgbw;

    uint16_t* led_colors;

    ws2812_strip_t* strip;

} Strip_Unit;

#define MAX_STRIP_UNITS 10

Strip_Unit strip_units[MAX_STRIP_UNITS] = {0};

static color_t unit_palette[PAL_DEFAULT_COUNT];
static palette_bank_t bank;

#define FLOAT_TO_UBYTE(x) (((uint8_t)((x) * 255.0f + 0.5f)) & 0xFF)


PRIVATE void WS2812_Update_Strip(ws2812_strip_t* strip, uint16_t* led_colors, uint16_t led_count)
{
    if (!strip || !led_colors || led_count == 0) { return; }

    for (uint16_t i = 0; i < led_count; ++i)
    {
        color_t* color = &unit_palette[led_colors[i]];

        uint8_t red   = FLOAT_TO_UBYTE(color->r);
        uint8_t green = FLOAT_TO_UBYTE(color->g);
        uint8_t blue  = FLOAT_TO_UBYTE(color->b);
        uint8_t white = FLOAT_TO_UBYTE(color->w);

        strip->buff[i] = ((uint32_t)green << 24) | ((uint32_t)red << 16) | ((uint32_t)blue << 8) | white;
    }
}


PRIVATE bool IOSERV_Write_Strip(ATT_VALUE* att_value, const uint8_t* buf, uint16_t len)
{
    if (!buf || len == 0 || len >= STRIP_MAX_COMMAND)
        return false;

    memcpy(pattern, buf, len);
    pattern[len] = '\0';

    Strip_Unit* unit = strip_units + att_value->iohandle_unit - 1;

    if (Pattern_Execute(pattern, unit->led_colors, unit->led_count)) 
    {
        // Update the strip with the new colors
        WS2812_Update_Strip(unit->strip, unit->led_colors, unit->led_count);
        WS2812_Set_Dirty_Pin(unit->pin);
        return true;
    }
    else { POST_ERROR("Failed to execute pattern '%s'!", pattern); }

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

PRIVATE bool IOSERV_Initialize_Strip(const char* name, uint32_t* port_pins, size_t pin_count, const char* user_desc)
{
    if (!Att_Values_Can_Add(name)) { return POST_ERROR("Can't add '%s'!", name ? name : "?"); }
    if (!port_pins || pin_count < 2) { return POST_ERROR("Must provide a pin and LED count!"); }

    uint8_t pin = port_pins[0];
    uint16_t led_count = port_pins[1];
    bool is_rgbw = pin_count >= 3 ? (port_pins[2] != 0) : false;

    if (pin > PICOPIN_MAX || led_count == 0) { return POST_ERROR("Invalid strip pin or LED count!"); }
    if (pin_count >= 3 && port_pins[2] > 1) { return POST_ERROR("RGBW flag must be 0 or 1!"); }
    if (!PicoPin_Reserve(&Pico_Pins, pin)) { return POST_ERROR("Can't reserve strip pin %u!", pin); }
    if (!WS2812_Setup_Pio(pin, led_count, is_rgbw)) 
    {
        PicoPin_Release(&Pico_Pins, pin);
        return POST_ERROR("WS2812 setup failed on pin %u!", pin);
    }

    if (palette_bank_init(&bank, unit_palette, PAL_DEFAULT_COUNT)) { palette_load_default(bank.current); } else { return POST_ERROR("Failed to initialize palette bank!"); }

    handle_t handle = New_Characteristic(name, CAN_WRITE, 0, 0, 0, IOTYPE_STRIP, unit_id);

    if (!Att_Values_Add(handle, name, IOTYPE_STRIP, (uintptr_t)pin, unit_id, STRIP_VALUE_LEN, (uintptr_t)led_count, user_desc)) 
    {
        PicoPin_Release(&Pico_Pins, pin);
        return false;
    }

    Strip_Unit* unit = strip_units + unit_id - 1;

    unit->pin = pin;
    unit->led_count = led_count;
    unit->is_rgbw = is_rgbw;

    unit->led_colors = (uint16_t*)malloc(led_count * sizeof(uint16_t));
    if (!unit->led_colors) { return POST_ERROR("Failed to allocate LED color buffer!"); }
    memset(unit->led_colors, 0, led_count * sizeof(uint16_t));

    unit->strip = WS2812_Get_Led_Strip(pin);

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
