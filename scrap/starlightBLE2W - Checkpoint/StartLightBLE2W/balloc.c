// File: balloc.c

#include "common.h"
#include "balloc.h"

#include <string.h>

//#include <hardware/structs/xip.h>

#include "psram.h"


typedef struct balloc
{
    bool reserved;      // When true all unused is reserved.

    uint8_t* base;      // Pointer to the base of the buffer
    uint8_t* next;      // Pointer to the next free memory location
    
    size_t size;        // Total size of empty buffer
    size_t room_left;   // Remaining bytes available

} balloc_t;


PUBLIC void Balloc_Clear(balloc_h bh)
{
    if (bh)
    {
        balloc_t* bp = bh;
        bp->next = bp->base;
        bp->room_left = bp->size;
        bp->reserved = false;
    }
}


PUBLIC balloc_h Balloc_Init(uint8_t* base, size_t size)
{
    balloc_t* bp = NULL;

    if (PSRAM_Ready && Is_Psram_Ptr(base) && size > sizeof(balloc_t))
    {
        bp = (balloc_t*)base;
        bp->next = bp->base = base + sizeof(balloc_t);
        bp->room_left = bp->size = size - sizeof(balloc_t);
        bp->reserved = false;
    }
    return (void*)bp;
}


PUBLIC void* Balloc(balloc_h bh, size_t size)
{
    if (!bh || size == 0)
        return NULL;

    balloc_t* bp = (balloc_t*)bh;

    if (bp->reserved)
        return NULL;

    // Required alignment (you can change this)
    const size_t ALIGN = 8;   // 8‑byte alignment is safe for RP2350

    uintptr_t raw = (uintptr_t)bp->next;
    uintptr_t aligned = (raw + (ALIGN - 1)) & ~(ALIGN - 1);

    size_t padding = aligned - raw;

    // Check total required space
    if (padding + size > bp->room_left)
        return NULL;

    // Apply alignment
    bp->next = (uint8_t*)aligned;
    bp->room_left -= padding;

    // Allocate
    void* ptr = bp->next;
    bp->next += size;
    bp->room_left -= size;

    return ptr;
}
// 

PUBLIC void* Ballocz(balloc_h bp, size_t size)
{
    uint8_t* ptr = Balloc(bp, size);

    if (ptr) { memset(ptr, 0, size); }

    return ptr;
}


PUBLIC void* Balloc_Base(balloc_h bh)
{
    return bh ? ((balloc_t*)bh)->base : NULL;
}


PUBLIC bool Balloc_Reserve(balloc_h bh)
{
    bool result = false;

    if (bh)
    {
        balloc_t* bp = bh;

        if (!bp->reserved)
        {
            bp->reserved = true;
            result = true;
        }
    }
    return result;
}


PUBLIC void Balloc_Release(balloc_h bh)
{
    if (bh)
    {
        balloc_t* bp = bh;
        bp->reserved = false;
    }
}


PUBLIC void* Balloc_Top(balloc_h bh)
{
    void* result = NULL;

    if (bh)
    {
        balloc_t* bp = bh;
        if (bp->reserved) { result = bp->next; }
    }
    return result;
}


PUBLIC size_t Balloc_Left(balloc_h bh)
{
    size_t result = 0;

    if (bh)
    {
        balloc_t* bp = bh;
        if (bp->reserved) { result = bp->room_left; }
    }
    return result;
}

// End of file: balloc.c

