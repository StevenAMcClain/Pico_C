// File: heap.h
//
// Offset-based best-fit heap (see heap.c).  Blocks are identified by a HEAP offset
// into the heap's buffer, not by pointer.  Offset 0 means "none / failure".
//
// - All offsets and lengths are multiples of 8; lengths are rounded up (minimum 8).
// - Heap_Delete() needs the same length that was used for Heap_Alloc().
// - Thread/core safety: every function takes a per-heap lock (see heap.c for the
//   HEAP_LOCK_* build options).  Contents of allocated blocks are NOT protected.
// - Heap_Terminate() must not race with any other call on the same heap.

#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef uint32_t HEAP;
 
typedef struct heap_manager heap_manager_t;

/* Errors found while locked are reported after the lock is released. */
typedef enum
{
    HEAP_OK = 0,
    HEAP_ERR_CORRUPT,
    HEAP_ERR_BAD_LEN,
    HEAP_ERR_DOUBLE_FREE,
    HEAP_ERR_FULL,

} heap_status;

bool Heap_Validate(heap_manager_t *h);

#ifdef DEBUG
#define HEAP_VALIDATE(h) \
    assert(Heap_Validate(h))
#else
#define HEAP_VALIDATE(h) \
    ((void)0)
#endif

/* allocator */

heap_manager_t *Heap_Init(HEAP total_size);
// Manage a caller-supplied, 8-byte aligned buffer (e.g. a PSRAM block).
heap_manager_t *Heap_Init_At(void *buffer, HEAP total_size);
void            Heap_Terminate(heap_manager_t *h);

HEAP            Heap_Alloc(
                    heap_manager_t *h,
                    HEAP len,
                    const void *src);

void            Heap_Delete(
                    heap_manager_t *h,
                    HEAP idx,
                    HEAP len);

/* utilities */

HEAP            Heap_Member(
                    heap_manager_t *h,
                    void *ptr);

void *          Heap_Pointer(
                    heap_manager_t *h,
                    HEAP idx);

HEAP            Heap_Used(
                    heap_manager_t *h);

HEAP            Heap_Available(
                    heap_manager_t *h);

HEAP            Heap_Total(
                    heap_manager_t *h);

void            Heap_Dump(
                    const heap_manager_t *h);


                    // End of file: heap.h



