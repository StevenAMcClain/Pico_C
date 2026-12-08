// stack_monitor.h - stack zap / high-water / overflow detection
// Target: Raspberry Pi Pico 2 W (RP2350, Arm Cortex-M33), Pico C SDK 2.x
#ifndef STACK_MONITOR_H
#define STACK_MONITOR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define STACK_PATTERN      0xDEADBEEFu  // fill pattern ("zap" value)
#define STACK_GUARD_WORDS  8u           // canary words at the very bottom (32 bytes)

// Opt-in: also program the hardware stack limit register (MSPLIM).
// A violation raises a fault before memory is trashed, but exception entry
// at the limit can itself lock up the core -> pair with the watchdog.
// #define STACK_USE_MSPLIM 1

typedef struct {
    uint32_t *bottom;   // lowest address (stack grows down toward this)
    uint32_t *top;      // one past the highest address (initial SP)
} stack_region_t;

// Regions from the SDK linker script (core0 = scratch_y, core1 = scratch_x)
stack_region_t stack_region_core0(void);
stack_region_t stack_region_core1(void);

// 1. ZAP: fill unused stack with STACK_PATTERN.
//    Call as early as possible on the core that owns the stack.
//    If SP is inside the region, fills only below (SP - 64 bytes);
//    otherwise fills the whole region (only do that when that core isn't running).
void stack_zap(stack_region_t r);

// 2. HIGH-WATER: deepest usage ever reached since the zap.
size_t stack_size_bytes(stack_region_t r);
size_t stack_used_max(stack_region_t r);   // bytes
size_t stack_free_min(stack_region_t r);   // bytes never touched (above the guard)

// 3. OVERFLOW: true if the bottom canary was overwritten.
bool   stack_overflowed(stack_region_t r);

// Optional: program MSPLIM of the calling core (no-op unless STACK_USE_MSPLIM).
void   stack_set_hw_limit(stack_region_t r);

// Print a one-line report for a region.
void   stack_report(const char *name, stack_region_t r);

#endif
