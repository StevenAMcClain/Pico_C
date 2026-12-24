
// Idea:   Have a BMASK. Each BLE device can set its own BMASK.  Usually only one bit but it can be anything.
//         Have broacast message.  Message is sent to everybody.  Devices when message (mask & local_mask) == local_mask then device responds to message.
//         Broadcast only (no response).  Broadcast mask can be 0xFFFFFFFF to send to all or something else to just send to specific devices.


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
#include "error.h"                  // Error_Post / POST_ERROR logging.
#include "picopins.h"
#include "picopio.h"                // PicoPIO_Initialize(): PIO programs and state machines.
#include "shell.h"                  // Command shell (runs on core 1).
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.
#include "stack_monitor.h"
#include "variables.h"
#include "watcher.h"


#if LIB_PICO_STDIO_USB
#include <pico/stdio_usb.h> 
#endif 

// How long to wait for a USB terminal before carrying on anyway.
// Without a timeout the node never starts when powered standalone.
//
#ifndef USB_CONNECT_TIMEOUT_MS
#define USB_CONNECT_TIMEOUT_MS 3000
#endif

#ifdef PICO_RP2350
#include "pico/binary_info.h"

bi_decl(bi_program_name("StarLightBLE"));
bi_decl(bi_program_description("Multi-client BLE automation controller"));
#endif

PUBLIC picopins_t Pico_Pins;        // Global pin state.


PRIVATE void halt_forever(const char* msg)
{
    while (true)
    {
        printf("FATAL: %s\n", msg);
        sleep_ms(2000);
    }
}

#include "PSRAM_Tests.h"

PRIVATE void do_PSRAM_Test(void)
{
    sleep_ms(2000);

    printf("\nStarting PSRAM diagnostics...\n");

    PSRAM_Test_Report report;

    bool success = PSRAM_Test(&report);

    if (success)
    {
        printf("\nALL PSRAM TESTS PASSED\n");
    }
    else
    {
        printf("\nPSRAM TEST FAILURE\n");
        printf("Test: %u\n", report.test_number);
        printf("Address: 0x%08lx\n",
               (unsigned long)report.address);
    }

    while (true)
        tight_loop_contents();
}

// #include "hardware/structs/qmi.h"

#include "hardware/structs/qmi.h"

void PSRAM_Set_Clock_75MHz(void)
{
    uint32_t timing = qmi_hw->m[1].timing;

    // Preserve all timing settings except CLKDIV.
    timing &= ~0xFFu;
    timing |= 2u;

    qmi_hw->m[1].timing = timing;

    printf("QMI M1_TIMING = %08lX\n",
           (unsigned long)qmi_hw->m[1].timing);
}


// Entry point, runs on core 0. Brings up stdio and hardware, then hands
// control to the BLE stack, which owns core 0 for the life of the program.
//
PUBLIC int main(void) 
{
    Core0_Setup_Stack_Monitor();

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

// #ifdef __ARM_FP
//     printf("Hardware FPU enabled\n");
// #endif

// printf("M1_TIMING = %08lx\n", (unsigned long)qmi_hw->m[1].timing);
// printf("M1_RFMT   = %08lx\n", (unsigned long)qmi_hw->m[1].rfmt);
// printf("M1_RCMD   = %08lx\n", (unsigned long)qmi_hw->m[1].rcmd);
// printf("M1_WFMT   = %08lx\n", (unsigned long)qmi_hw->m[1].wfmt);
// printf("M1_WCMD   = %08lx\n", (unsigned long)qmi_hw->m[1].wcmd);

    // External PSRAM must be up before anything allocates from it.
    //
    if (!PSram_Init()) { halt_forever("PSram_Init failed"); }

    PSRAM_Set_Clock_75MHz();

    do_PSRAM_Test();

/// --------------------------------- NEVER GETS HERE.

    Error_Init();
    Watcher_Init();

    static char error_buffer[ERROR_BUFFER_SIZE];
    static char watcher_buffer[WATCHER_BUFFER_SIZE];

    Error_Set_Buffer(error_buffer, sizeof(error_buffer));
    Watcher_Set_Buffer(watcher_buffer, sizeof(watcher_buffer));

    Var_Initialize();

    PicoPin_Initialize(&Pico_Pins);     // Start with fresh pin map.

    // Debug_Pin_Initialize(2);

    PicoPIO_Initialize();               // PIO state machines / programs.
    
    spsc_queue_init();                  // Core0 <-> core1 queue; must exist before core1 starts.

    // The lockout victim init for this core happens in BLECore_main(), after core 1 is launched.

    // The Shell on core1 is launched from BLECore_main() once all of the shared
    // state (notifier, buffers, config, GATT table) has been initialized.
    //
    BLECore_main();                     // Runs the BTstack loop; only returns on failure.

    halt_forever("BLECore_main returned");
    return 0;                           // Unreachable; keeps the compiler happy.
}


// End of file: StartLightBLE2W.c
