// File: stack_monitor.c


#include "common.h"

#include "stack_monitor.h"

#include <stdio.h>

#include "pico/stdlib.h"

#if defined(PICO_RISCV) && PICO_RISCV
#error "stack_monitor.c uses Arm MSP/MSPLIM; build for Arm (PICO_PLATFORM=rp2350-arm-s)"
#endif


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


// Provided by the Pico SDK linker script (memmap_default.ld)
extern uint32_t __StackBottom, __StackTop;         // core 0 stack (scratch_y, 4 KB)
extern uint32_t __StackOneBottom, __StackOneTop;   // core 1 stack (scratch_x, 4 KB)

stack_region_t stack_region_core0(void) {
    return (stack_region_t){ &__StackBottom, &__StackTop };
}

stack_region_t stack_region_core1(void) {
    return (stack_region_t){ &__StackOneBottom, &__StackOneTop };
}

static inline uint32_t *get_msp(void) {
    uint32_t v;
    __asm volatile ("mrs %0, msp" : "=r" (v));
    return (uint32_t *)v;
}

// ---- 1. ZAP -----------------------------------------------------------------
void stack_zap(stack_region_t r) {
    uint32_t *sp  = get_msp();
    uint32_t *end = r.top;

    if (sp > r.bottom && sp <= r.top) {
        // Running on this stack: leave 64 bytes below SP untouched (our own frame/calls)
        end = (uint32_t *)(((uintptr_t)sp - 64u) & ~(uintptr_t)7u);
    }
    for (uint32_t *p = r.bottom; p < end; ++p) {
        *p = STACK_PATTERN;
    }
}

// ---- 2. HIGH-WATER ----------------------------------------------------------
size_t stack_size_bytes(stack_region_t r) {
    return (size_t)((uint8_t *)r.top - (uint8_t *)r.bottom);
}

// First word above the guard that no longer holds the pattern = deepest point reached
static uint32_t *first_dirty(stack_region_t r) {
    uint32_t *p = r.bottom + STACK_GUARD_WORDS;
    while (p < r.top && *p == STACK_PATTERN) {
        ++p;
    }
    return p;
}

size_t stack_used_max(stack_region_t r) {
    return (size_t)((uint8_t *)r.top - (uint8_t *)first_dirty(r));
}

size_t stack_free_min(stack_region_t r) {
    return (size_t)((uint8_t *)first_dirty(r) - (uint8_t *)(r.bottom + STACK_GUARD_WORDS));
}

// ---- 3. OVERFLOW ------------------------------------------------------------
bool stack_overflowed(stack_region_t r) {
    for (uint32_t i = 0; i < STACK_GUARD_WORDS; ++i) {
        if (r.bottom[i] != STACK_PATTERN) {
            return true;
        }
    }
    return false;
}

void stack_set_hw_limit(stack_region_t r) {
#if defined(STACK_USE_MSPLIM) && STACK_USE_MSPLIM
    // MSPLIM is banked per core; call this on the core that owns the stack.
    // Limit = bottom of region (8-byte aligned). Canary words sit just above it.
    uint32_t lim = (uint32_t)(uintptr_t)r.bottom;
    __asm volatile ("msr msplim, %0" :: "r" (lim) : "memory");
#else
    (void)r;
#endif
}


PRIVATE stack_region_t stack_region_0 = {0};
PRIVATE stack_region_t stack_region_1 = {0};


PUBLIC void Core0_Setup_Stack_Monitor(void) 
{
    stack_region_0 = stack_region_core0();
    stack_zap(stack_region_0);               // zap on the core that owns the stack
    stack_set_hw_limit(stack_region_0);      // no-op unless STACK_USE_MSPLIM
}


PUBLIC void Core1_Setup_Stack_Monitor(void) 
{
    stack_region_1 = stack_region_core1();
    stack_zap(stack_region_1);               // zap on the core that owns the stack
    stack_set_hw_limit(stack_region_1);      // no-op unless STACK_USE_MSPLIM
}

// ---- Report -----------------------------------------------------------------

PUBLIC void Stack_Monitor_Report(const char *name, int core)
{
    if (core != 0 && core != 1)
    {
        printf("[stack] invalid core number: %d\n", core);
        return;
    }

    stack_region_t region = (core == 0) ? stack_region_0 : stack_region_1;
    size_t total = stack_size_bytes(region);

    if (!region.bottom || !region.top || total == 0)
    {
        printf("[stack %s] invalid or uninitialized stack region\n",
               name ? name : "?");
        return;
    }

    size_t used = stack_used_max(region);
    size_t free_min = stack_free_min(region);
    unsigned percent = (unsigned)((used * 100u) / total);
    bool overflow = stack_overflowed(region);

    printf("[stack %s] size=%u used_max=%u free_min=%u (%u%%) overflow=%s\n",
           name ? name : "?", (unsigned)total, (unsigned)used,
           (unsigned)free_min, percent, overflow ? "YES" : "no");

    if (overflow)
        printf("!!! core%d stack overflow\n", core);
}


// End file: stack_monitor.c
