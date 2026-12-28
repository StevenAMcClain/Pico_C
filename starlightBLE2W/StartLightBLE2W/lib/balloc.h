// File: balloc.h
//
// Bump allocator over a caller-supplied buffer.
//
// Not thread, ISR or multicore safe: use each arena from one context,
// or lock around the calls.
//
// Reserve workflow:
//     if (Balloc_Reserve(bh)) {
//         uint8_t* p = Balloc_Top(bh);    // write up to Balloc_Left(bh) bytes
//         size_t used = ...;
//         Balloc_Release(bh);
//         if (used) { Balloc(bh, used); } // returns p
//     }

#ifndef BALLOC_H
#define BALLOC_H

#include "common.h"

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct balloc* balloc_h;

// Saved arena position. Filled by Itch_Mark, consumed by Itch_Scratch.
typedef struct
{
    balloc_h arena;
    uint8_t* next;
    uint32_t epoch;
} itch_t;

extern balloc_h PSRAM_Balloc;

extern balloc_h PSram_Init(void);

// Returns NULL if base is NULL or the buffer is too small.
extern balloc_h Balloc_Init(void* base, size_t size);

// Frees everything, including any active reservation: pointers become invalid.
extern void Balloc_Clear(balloc_h bh);

extern void* Balloc (balloc_h bh, size_t size);
extern void* Ballocz(balloc_h bh, size_t size);

extern bool Balloc_Reserve(balloc_h bh);
extern void Balloc_Release(balloc_h bh);

extern void*         Balloc_Base   (balloc_h bh);
extern void*         Balloc_Top    (balloc_h bh);
extern void*         Balloc_Next   (balloc_h bh);   // Same as Balloc_Top
extern size_t        Balloc_Left   (balloc_h bh);   // Largest aligned allocation that fits
extern size_t        Balloc_LeftMin(balloc_h bh);   // Low-water mark since Init
extern size_t        Balloc_Size   (balloc_h bh);
extern const size_t* Balloc_SizeP  (balloc_h bh);

// Sub-clear: Itch_Scratch frees everything allocated since Itch_Mark.
// Marks may nest, but scratch them in reverse order (LIFO).
// Itch_Mark fails while the arena is reserved. Itch_Scratch cancels any
// reservation made after the mark, and fails after a Balloc_Clear.
extern bool Itch_Mark   (balloc_h bh, itch_t* mark);
extern bool Itch_Scratch(const itch_t* mark);

// Appends a status line for bh, labelled name. A NULL bh dumps PSRAM_Balloc.
// Advances *buffp and reduces *buffsizep.
extern void Balloc_Dump(char** buffp, size_t* buffsizep, const char* name, balloc_h bh);

#endif // BALLOC_H

// End of file: balloc.h
