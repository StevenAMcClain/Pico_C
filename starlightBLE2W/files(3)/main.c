// main.c - stack monitor demo for Pico 2 W
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "stack_monitor.h"

static void core1_entry(void) {
    stack_region_t r1 = stack_region_core1();
    stack_zap(r1);               // zap on the core that owns the stack
    stack_set_hw_limit(r1);      // no-op unless STACK_USE_MSPLIM
    while (true) {
        sleep_ms(1000);
    }
}

// Burns ~depth*64 bytes of stack (volatile buffer defeats optimisation)
static uint32_t recurse(uint32_t depth) {
    volatile uint32_t buf[16];
    for (int i = 0; i < 16; ++i) buf[i] = depth + i;
    if (depth == 0) return buf[0];
    return recurse(depth - 1) + buf[depth & 15];
}

int main(void) {
    stack_region_t r0 = stack_region_core0();

    stack_zap(r0);               // FIRST thing, before deep calls / init
    stack_set_hw_limit(r0);

    stdio_init_all();
    sleep_ms(2000);

    multicore_launch_core1(core1_entry);

    printf("\nbaseline:\n");
    stack_report("core0", r0);

    printf("recurse(20)...\n");
    recurse(20);                 // ~1.3 KB; raise cautiously (core0 stack = 4 KB)
    stack_report("core0", r0);

    while (true) {
        stack_report("core0", r0);
        stack_report("core1", stack_region_core1());
        if (stack_overflowed(r0)) {
            printf("!!! core0 stack overflow\n");
            // handle: log, reboot via watchdog, etc.
        }
        sleep_ms(2000);
    }
}
