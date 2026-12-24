// File: psram.c

#include "common.h"
#include "balloc.h"

#include <hardware/structs/qmi.h>
#include <hardware/structs/xip.h>
#include <hardware/sync.h>

#include <pico/stdlib.h>

#ifdef DO_PSRAM_TEST
#include "PSRAM_Tests.h"
#endif


#define GPIO_PSRAM_CS 47    // Chip Select pin for PSRAM (GPIO 47 on Raspberry Pi Pico)


#ifdef PICO_USE_PSRAM
#define BALLOC_START ((uint8_t*)0x11000000)   // Start address of PSRAM
#define BALLOC_SIZE  (8 * 1024 * 1024)        // Size of balloc PSRAM (8 MB)
#define BALLOC_START_UNCACHED ((uint8_t*)0x15000000)   // Start address of PSRAM (uncached)
#else
// No PSRAM in this build: put the balloc heap in a static SRAM array.
#ifdef PICO_RP2040
#define BALLOC_SIZE  (16 * 1024)              // 16 KB
#else
#define BALLOC_SIZE  (8 * 1024)               // 8 KB
#endif
PRIVATE uint8_t Sram_Heap[BALLOC_SIZE] __attribute__((aligned(8)));
#define BALLOC_START (Sram_Heap)
#define BALLOC_START_UNCACHED BALLOC_START    // SRAM needs no uncached alias.
#endif

#define BALLOC_TEST 0x55AA55AA

PUBLIC bool     PSRAM_Ready  = false;
PUBLIC balloc_h PSRAM_Balloc = NIL;


#ifdef PICO_USE_PSRAM
PRIVATE void PSRAM_Set_Clock_75MHz(void)
{
    uint32_t timing = qmi_hw->m[1].timing;

    // Preserve all timing settings except CLKDIV.
    timing &= ~0xFFu;
    timing |= 2u;

    qmi_hw->m[1].timing = timing;

    printf("QMI M1_TIMING = %08lX\n",
           (unsigned long)qmi_hw->m[1].timing);
}
#endif


PRIVATE inline bool psram_ready(void) 
{
    volatile uint32_t *p = (uint32_t*)BALLOC_START_UNCACHED;
    uint32_t old = *p;
    *p = BALLOC_TEST;
    uint32_t v = *p;
    *p = old;
    return v == BALLOC_TEST;
}


PUBLIC balloc_h PSram_Init(void)
{
#ifdef PICO_USE_PSRAM
    gpio_set_function(GPIO_PSRAM_CS, GPIO_FUNC_XIP_CS1);    // 1. Configure the PSRAM Chip Select Pin (GPIO 47) for XIP CS1
    xip_ctrl_hw->ctrl |= XIP_CTRL_WRITABLE_M1_BITS;         // 2. Enable write access to the external XIP memory region (PSRAM)
    PSRAM_Set_Clock_75MHz();
#endif
#ifdef DO_PSRAM_TEST
    do_PSRAM_Tests();
#endif

    PSRAM_Ready = psram_ready();

    if (PSRAM_Ready)
    {
        PSRAM_Balloc = Balloc_Init(BALLOC_START, BALLOC_SIZE);
    }

    // Use default QMI register values.   No need for setup.

    return PSRAM_Balloc;                                    // 3. Initialize the balloc heap inside PSRAM
}


PUBLIC bool Is_Psram_Ptr(const void* ptr)
{
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t base = (uintptr_t)BALLOC_START;
    uintptr_t end  = base + BALLOC_SIZE;

    return (p >= base) && (p < end);
}


// End of file: psram.c
