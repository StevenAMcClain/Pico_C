// File: picopins.c

#include "common.h"

#include "picopins.h"

#include <pico/critical_section.h>


#define PICOPINS_RESERVED 0xFFFFFFFF

PRIVATE critical_section_t picopins_cs;

PRIVATE uint32_t picopins = PICOPINS_RESERVED;



// Around reserve/release:


PUBLIC void picopin_initialize(void)
{
    critical_section_init(&picopins_cs);
    picopins = 0;  // All pins available.
}


PRIVATE uint32_t picopin_mask(uint pin)
{
    return (pin >= PICOPIN_MIN && pin <= PICOPIN_MAX) ? 1 << pin : 0;
}


PUBLIC bool picopin_reserve(uint pin)
{
    bool result = false;
    uint32_t mask = picopin_mask(pin);

    if (mask && !(picopins & mask))
    {
        critical_section_enter_blocking(&picopins_cs);
        picopins |= mask;
        critical_section_exit(&picopins_cs);
        result = true;
    }
    return result;
}


PUBLIC void picopin_release(uint pin)
{
    uint32_t mask = picopin_mask(pin);

    if (mask) 
    {
        critical_section_enter_blocking(&picopins_cs);
        picopins &= ~mask; 
        critical_section_exit(&picopins_cs);
    }
}


PUBLIC bool picopin_is_reserved(uint pin)
{
    bool result = false;
    uint32_t mask = picopin_mask(pin);

    if (mask) { result = picopins & mask; }

    return result;
}

// EndFile: picopins.c
