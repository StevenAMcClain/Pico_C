// File: ws2812.c

#include "common.h"
#include "ws2812.h"

#include <stdlib.h>
#include <string.h>

#include <hardware/dma.h>
#include <hardware/sync.h>
#include <pico/critical_section.h>

#include "ws2812.pio.h"

#include "balloc.h"
#include "error.h"


#define WS2812_TICK_TIME 10  // milliseconds.


PRIVATE ws2812_strip_t Led_Strip[MAX_LED_STRIPS] = {0};
PRIVATE size_t Led_Strip_Count = 0;            // Number of fully set up strips.

PRIVATE volatile uint32_t Dirty_Strips = 0;
PRIVATE critical_section_t Dirty_Strips_Crit_Sec;
PRIVATE volatile bool Is_Running = false;      // True once the lock and tick are ready.

int DMA_Busy_Event = 0;


PUBLIC ws2812_strip_t* WS2812_Get_Led_Strip(uint8_t pin)
{
    for (size_t idx = 0; idx < Led_Strip_Count; ++idx)
    {
        if (Led_Strip[idx].pin == pin) { return &Led_Strip[idx]; }
    }
    return NULL;
}


PRIVATE bool WS2812_Tick(struct repeating_timer* rt)
{
    UNUSED(rt);

    uint32_t dirty;

    // Snapshot-and-clear the dirty mask under lock, then work from the local
    // copy - keeps the critical section short and avoids re-reading a mask
    // that a concurrent Set_Dirty call could still be modifying.
    critical_section_enter_blocking(&Dirty_Strips_Crit_Sec);
    dirty = Dirty_Strips;
    Dirty_Strips = 0;
    critical_section_exit(&Dirty_Strips_Crit_Sec);

    if (dirty)
    {
        for (int idx = 0; idx < MAX_LED_STRIPS; ++idx)
        {
            ws2812_strip_t* strip = &Led_Strip[idx];
            uint32_t mask = 1u << idx;

            // count is non-zero only once the strip is fully set up.
            if (!(dirty & mask) || !strip->count) { continue; }

            if (dma_channel_is_busy(strip->pio->DMA_Write))
            {
                ++DMA_Busy_Event;
                WS2812_Set_Dirty_Mask(mask);    // Retry this strip next tick.
            }
            else
            {
                PIO_DMA_Writer_Prime(strip->pio->DMA_Write, strip->buff, strip->count);
            }
        }

        PIO_DMA_Writer_Start();                 // Start whatever was primed.
    }
    return true;
}


PRIVATE void WS2812_Tick_Init(void)
{
    static struct repeating_timer timer_1;      // Timer to call WS2812_Tick.

    if (!Is_Running)
    {
        critical_section_init(&Dirty_Strips_Crit_Sec);
        __dmb();
        Is_Running = true;

        if (!add_repeating_timer_ms(WS2812_TICK_TIME, WS2812_Tick, NULL, &timer_1))
        {
            POST_ERROR("Can't start the WS2812 tick timer!");
        }
    }
}


PUBLIC void WS2812_Set_Dirty_Mask(uint32_t mask)
{
    if (!Is_Running) { return; }    // No strips yet, so nothing to send.

    critical_section_enter_blocking(&Dirty_Strips_Crit_Sec);
    Dirty_Strips |= mask;
    critical_section_exit(&Dirty_Strips_Crit_Sec);
}


PUBLIC void WS2812_Set_Dirty_Pin(uint8_t pin)
{
    for (size_t idx = 0; idx < Led_Strip_Count; ++idx)
    {
        if (Led_Strip[idx].pin == pin)
        {
            WS2812_Set_Dirty_Mask(1u << idx);
            return;
        }
    }
    POST_ERROR("Can't find pin %d\n", pin);
}


PUBLIC bool WS2812_Setup_Pio(uint pin, uint num_leds, bool is_rgbw)
{
    if (Led_Strip_Count >= MAX_LED_STRIPS)
    {
        POST_ERROR("Can't allocate a led_strip!");
        return false;
    }

    // The slot is not claimed until everything has succeeded.
    ws2812_strip_t* strip = &Led_Strip[Led_Strip_Count];

    uint32_t* buff = Ballocz(PSRAM_Balloc, num_leds * sizeof(uint32_t));

    if (!buff)
    {
        POST_ERROR("Can't allocate a buffer!");
        return false;
    }

    pio_handle_t* pio = PIO_Allocate(&ws2812_program);

    if (!pio)
    {
        POST_ERROR("Can't allocate a PIO!");    // buff is not freed here.
        return false;
    }

    strip->pin  = pin;
    strip->buff = buff;
    strip->pio  = pio;

    ws2812_program_init(pio->pio_device, pio->state_machine, pio->offset, pin, 800000, is_rgbw);
    PIO_DMA_Writer_Init(pio);
    WS2812_Tick_Init();

    // Publish last: the tick may already be running for other strips.
    __dmb();
    strip->count = num_leds;
    ++Led_Strip_Count;

    return true;
}


// EndFile: ws2812.c
