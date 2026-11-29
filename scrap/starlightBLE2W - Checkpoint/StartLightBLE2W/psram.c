// File: psram.c

#include "common.h"
#include "balloc.h"

#include <hardware/structs/xip.h>
#include <hardware/structs/qmi.h>
#include <hardware/clocks.h>
#include <hardware/sync.h>


#ifdef PICO_USE_PSRAM
#define BALLOC_START ((uint8_t*)0x11000000)   // Start address of PSRAM
#define BALLOC_SIZE  (8 * 1024 * 1024)        // Size of balloc PSRAM (8 MB)
#elif defined(PICO_RP2040)
#define BALLOC_START ((uint8_t*)0x00000000)   // Start address of PSRAM  (Not correct for RP2040, but used for testing!!!!!!)
#define BALLOC_SIZE  (16 * 1024)               // Size of balloc PSRAM (16 KB)
#else
#define BALLOC_START ((uint8_t*)0x00000000)   // Start address of PSRAM  (Not correct for RP2350, but used for testing!!!!!!)
#define BALLOC_SIZE  (8 * 1024)               // Size of balloc PSRAM (8 KB)
#endif

PUBLIC bool PSRAM_Ready = false;
PUBLIC balloc_h PSRAM_Balloc = BALLOC_START;

#define GPIO_PSRAM_CS 47

PUBLIC balloc_h PSram_Init(void)
{
#ifdef PICO_USE_PSRAM
    gpio_set_function(47, GPIO_FUNC_XIP_CS1);    // 1. Configure the PSRAM Chip Select Pin (GPIO 47) for XIP CS1

    xip_ctrl_hw->ctrl |= XIP_CTRL_WRITABLE_M1_BITS;    // 2. Enable write access to the external XIP memory region (PSRAM)
#endif
    PSRAM_Ready = true;
    return Balloc_Init(BALLOC_START, BALLOC_SIZE);    // 3. Initialize the balloc heap inside PSRAM
}


PUBLIC bool Is_Psram_Ptr(const void* ptr)
{
#ifdef PICO_USE_PSRAM
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t base = (uintptr_t)BALLOC_START;
    uintptr_t end  = base + BALLOC_SIZE;

    return (p >= base) && (p < end);
#else
    return false;
#endif
}

// End of file: psram.c
