// File: StartLightBLE2W.c
//
// Program entry point (core 0). Initializes stdio, PSRAM, PIO and the
// inter-core queue, then hands core 0 to the BLE stack. The shell runs
// on core 1 and is launched from BLECore_main().

#include "common.h"                 // Project-wide types and macros (PUBLIC, PRIVATE, DBG, ...).

#include <pico/multicore.h>         // multicore_lockout_victim_init().
#include <pico/stdlib.h>            // stdio_init_all(), sleep_ms(), time helpers.

#include "balloc.h"                 // Buffer allocator (PSRAM-backed).
#include "BLECore.h"                // BLECore_main(): BTstack setup and run loop.
#include "picopio.h"                // PicoPIO_Initialize(): PIO programs and state machines.
#include "shell.h"                  // Command shell (runs on core 1).
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.


// How long to wait for a USB terminal before carrying on anyway.
// Without a timeout the node never starts when powered standalone.
//
#ifndef USB_CONNECT_TIMEOUT_MS
#define USB_CONNECT_TIMEOUT_MS 3000
#endif

// #ifdef PICO_RP2350
// #include "pico/binary_info.h"

// bi_decl(bi_program_name("my_program"));
// bi_decl(bi_program_description("My RP2350 firmware"));
// #endif

  // Place this buffer in PSRAM (not in flash)
// __attribute__((section(".psram_data")))
//uint8_t __attribute__((section(".psram_data"))) big_buffer[1024 * 1024];   // 1 MB buffer in PSRAM
///uint32_t* big_buffer = (uint32_t*)0x11000000;   // 1 MB buffer in PSRAM


PRIVATE void halt_forever(const char* msg)
{
    while (true)
    {
        printf("FATAL: %s\n", msg);
        sleep_ms(2000);
    }
}


// Entry point, runs on core 0. Brings up stdio and hardware, then hands
// control to the BLE stack, which owns core 0 for the life of the program.
PUBLIC int main(void) 
{
    stdio_init_all();

    #if LIB_PICO_STDIO_USB
    {
        // Give a USB host time to enumerate so early printf output isn't lost.
        // Bounded by a timeout so a standalone board (no host) still boots.
        absolute_time_t deadline = make_timeout_time_ms(USB_CONNECT_TIMEOUT_MS);

        while (!stdio_usb_connected() && !time_reached(deadline)) { sleep_ms(100); }
        sleep_ms(100);                  // Settle time after connect before the first output.
    }
    #endif 

    // External PSRAM must be up before anything allocates from it.
    //
    if (!PSram_Init()) { halt_forever("PSram_Init failed"); }

    // Debug_Pin_Initialize(2);

    PicoPIO_Initialize();               // PIO state machines / programs.
    
    spsc_queue_init();                  // Core0 <-> core1 queue; must exist before core1 starts.

    // Lets core1 pause this core (e.g. during flash writes) via multicore_lockout_start_blocking().
    // The victim side must be registered on the core being paused, i.e. this one.
    //
    multicore_lockout_victim_init();

    // The Shell on core1 is launched from BLECore_main() once all of the shared
    // state (notifier, buffers, config, GATT table) has been initialized.
    //
    BLECore_main();                     // Runs the BTstack loop; only returns on failure.

    halt_forever("BLECore_main returned");
    return 0;                           // Unreachable; keeps the compiler happy.
}


// End of file: StartLightBLE2W.c
