// File: balloc.c

#include "common.h"
#include "balloc.h"

#include <stdio.h>
#include <string.h>

#define BALLOC_ALIGN        _Alignof(max_align_t)    // Required alignment
#define BALLOC_ROUND_UP(n)  (((n) + (BALLOC_ALIGN - 1)) & ~(BALLOC_ALIGN - 1))


typedef struct balloc
{
    bool reserved;          // When true all unused is reserved.

    uint8_t* base;          // Pointer to the base of the buffer
    uint8_t* next;          // Pointer to the next free memory location

    size_t size;            // Total size of empty buffer
    size_t room_left;       // Remaining bytes available

    size_t room_left_min;   // Minimum remaining bytes available ever seen.

    uint32_t epoch;         // Bumped by Clear to invalidate old marks.

} balloc_t;


#define BALLOC_HEADER_SIZE  BALLOC_ROUND_UP(sizeof(balloc_t))


// Bytes needed to bring p up to the next aligned address.
static inline size_t Padding(const void* p)
{
    return (size_t)(-(uintptr_t)p & (BALLOC_ALIGN - 1));
}


static inline void Track_Min(balloc_t* bp)
{
    if (bp->room_left < bp->room_left_min) { bp->room_left_min = bp->room_left; }
}


PUBLIC void Balloc_Clear(balloc_h bh)
{
    if (bh)
    {
        DBG(0, DEBUG_BALLOC, "used: %u\n", (unsigned)(bh->next - bh->base));

        bh->next      = bh->base;
        bh->room_left = bh->size;
        bh->reserved  = false;
        bh->epoch++;
    }
}


PUBLIC balloc_h Balloc_Init(void* base, size_t size)
{
    if (!base) { return NULL; }

    const size_t pad = Padding(base);

    if (size < pad || size - pad <= BALLOC_HEADER_SIZE) { return NULL; }

    balloc_t* bp = (balloc_t*)(((uint8_t*)base) + pad);

    bp->next = bp->base = ((uint8_t*)base) + pad + BALLOC_HEADER_SIZE;
    bp->room_left_min = bp->room_left = bp->size = size - pad - BALLOC_HEADER_SIZE;
    bp->reserved = false;
    bp->epoch = 0;

    return bp;
}


PUBLIC void* Balloc(balloc_h bh, size_t size)
{
    if (!bh || size == 0 || bh->reserved) { return NULL; }

    const size_t padding = Padding(bh->next);

    if (padding > bh->room_left || size > bh->room_left - padding) { return NULL; }

    uint8_t* ptr = bh->next + padding;

    bh->next       = ptr + size;
    bh->room_left -= padding + size;
    Track_Min(bh);

    return ptr;
}


PUBLIC void* Ballocz(balloc_h bh, size_t size)
{
    void* ptr = Balloc(bh, size);

    if (ptr) { memset(ptr, 0, size); }

    return ptr;
}


PUBLIC bool Itch_Mark(balloc_h bh, itch_t* mark)
{
    if (!mark) { return false; }

    *mark = (itch_t){ 0 };          // A failed mark is safe to scratch.

    if (!bh || bh->reserved) { return false; }

    mark->arena = bh;
    mark->next  = bh->next;
    mark->epoch = bh->epoch;

    return true;
}


PUBLIC bool Itch_Scratch(const itch_t* mark)
{
    if (!mark || !mark->arena) { return false; }

    balloc_t* bp = mark->arena;

    // Reject marks from before a Clear, or above the current position.
    if (mark->epoch != bp->epoch || mark->next > bp->next) { return false; }

    bp->next      = mark->next;
    bp->room_left = bp->size - (size_t)(bp->next - bp->base);
    bp->reserved  = false;

    return true;
}


PUBLIC bool Balloc_Reserve(balloc_h bh)
{
    if (!bh || bh->reserved) { return false; }

    const size_t padding = Padding(bh->next);

    if (padding > bh->room_left) { return false; }

    bh->next      += padding;
    bh->room_left -= padding;
    bh->reserved   = true;
    Track_Min(bh);

    return true;
}


PUBLIC void Balloc_Release(balloc_h bh)
{
    if (bh) { bh->reserved = false; }
}


PUBLIC void* Balloc_Base(balloc_h bh)
{
    return bh ? bh->base : NULL;
}


PUBLIC void* Balloc_Top(balloc_h bh)
{
    return bh ? bh->next : NULL;
}


PUBLIC void* Balloc_Next(balloc_h bh)
{
    return Balloc_Top(bh);
}


PUBLIC size_t Balloc_Left(balloc_h bh)
{
    if (!bh) { return 0; }

    const size_t padding = Padding(bh->next);

    return padding < bh->room_left ? bh->room_left - padding : 0;
}


PUBLIC size_t Balloc_LeftMin(balloc_h bh)
{
    return bh ? bh->room_left_min : 0;
}


PUBLIC size_t Balloc_Size(balloc_h bh)
{
    return bh ? bh->size : 0;
}


PUBLIC const size_t* Balloc_SizeP(balloc_h bh)
{
    return bh ? &bh->size : NULL;
}


PUBLIC void Balloc_Dump(char** buffp, size_t* buffsizep, const char* name, balloc_h bh)
{
    if (!buffp || !*buffp || !buffsizep || *buffsizep == 0) { return; }

    const balloc_t* bp = bh ? bh : PSRAM_Balloc;

    if (!bp) { return; }        // PSRAM not initialised.

    if (!name) { name = bh ? "arena" : "psram"; }

    const int n = snprintf(*buffp, *buffsizep,
                           "%-8s size %lu used %lu left %lu peak %lu%s\n",
                           name,
                           (unsigned long)bp->size,
                           (unsigned long)(bp->size - bp->room_left),
                           (unsigned long)bp->room_left,
                           (unsigned long)(bp->size - bp->room_left_min),
                           bp->reserved ? " reserved" : "");
    if (n < 0) { return; }

    // On truncation, stop on the terminating NUL.
    const size_t len = (size_t)n < *buffsizep ? (size_t)n : *buffsizep - 1;

    *buffp     += len;
    *buffsizep -= len;
}


// End of file: balloc.c