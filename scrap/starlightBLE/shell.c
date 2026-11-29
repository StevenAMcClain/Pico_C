// File: shell.c

#include "common.h"
#include "shell.h"

#include <pico/flash.h>

#include "commands.h"
#include "error.h"
#include "parser.h"
#include "spsc_queue.h"


// -----------------------------------------------------------------------------
#define TICK_INTERVAL_MS 50                 // Interval for periodic tasks in milliseconds
PRIVATE repeating_timer_t tick_timer;       // Timer for periodic tasks
PUBLIC volatile uint32_t now_ms = 0;        // Current time in milliseconds.


// -----------------------------------------------------------------------------
PRIVATE bool tick_timer_cb(repeating_timer_t *rt)    // This runs every interval
{
    UNUSED(rt);  // Not used in this callback, but required by the function signature.

    now_ms += TICK_INTERVAL_MS;

    // Here you can add any periodic tasks that need to run every TICK_INTERVAL_MS milliseconds.

    decrement_parse_timer();   // Decrement the parse timer if it's running

    return true;    // return true to keep repeating
}


PRIVATE void shell_initialize()
{
    Parser_Initialize(&Command_Matchers);

    flash_safe_execute_core_init();  // Initialize flash access for multicore operation

    add_repeating_timer_ms(TICK_INTERVAL_MS, tick_timer_cb, NULL, &tick_timer);                   // Start the periodic timer tick
}


// -----------------------------------------------------------------------------
PUBLIC void Shell(void)
//
// Shell main loop entry point.  This runs on core1 and never returns.
{
    shell_initialize();

    while (1)
    {
        consume(Parser_Process_Buffer);

        if ( Error_Posted() )
        {
            Error_Dump("*** Errors:\n");
            Error_Clear();
        }
        tight_loop_contents();
    }
}

// End of file: shell.c