// File: app_spinlocks.h

#ifndef APP_SPINLOCKS_H
#define APP_SPINLOCKS_H

#include "pico.h"
#include "hardware/sync.h"
#include "hardware/sync/spin_lock.h"

// Application-owned spinlock assignments.
//
// These IDs are outside the default SDK striped and
// dynamically allocated spinlock ranges.
//
// RP2350 requires software spinlocks for IDs 0-4 because
// of hardware erratum E2.

#if PICO_RP2350 && !PICO_USE_SW_SPIN_LOCKS
#error "Application spinlock assignments require RP2350 software spinlocks"
#endif

#define APP_SPINLOCK_NOTIFIER_GLOBAL    0u
#define APP_SPINLOCK_NOTIFIER_PRODUCER  1u
#define APP_SPINLOCK_NOTIFIER_QUEUE     2u
#define APP_SPINLOCK_BLE_RENAME         3u

// Future application locks:
// 4-8 are candidates, subject to auditing SDK usage.
//
// Do not use SDK-reserved IDs:
// IRQ, TIMER, HARDWARE_CLAIM, RAND, ATOMIC,
// OS1, OS2, or the striped range.

#endif // APP_SPINLOCKS_H

// End of file: app_spinlocks.h
