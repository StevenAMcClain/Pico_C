// File: heap.c
//
// Compact best-fit heap with an address-ordered, coalescing free list.
// Blocks are addressed by byte offset (HEAP) into one buffer; offset 0 means "none".
//
// Layout rules:
//   - Every block offset and every block length is a multiple of HEAP_ALIGN (8).
//   - A free block starts with an 8-byte header { uint32 size; uint32 next; }.
//     Used blocks have NO header; the caller passes the length back to Heap_Delete().
//   - Invariant: no free-list block ends at 'top' (a free tail is absorbed into 'top').
//   - Every free-list walk validates each node (range, alignment, size, ordering), so a
//     corrupted list is reported instead of causing out-of-range reads/writes or loops.
//
// Locking:
//   All heap state (top, freelist, free headers) is protected by one lock per heap.
//   Select the backend at build time:
//     (default)         Pico SDK critical_section_t - spin lock + IRQs off on this core.
//                       Safe from both cores AND from IRQ/async-context callbacks.
//                       Critical sections are short and bounded: no memcpy/memset of
//                       user data, no printf, and no POST_ERROR is done while locked.
//     HEAP_LOCK_MUTEX   Pico SDK mutex_t. IRQs stay enabled but NOT usable from an ISR.
//     HEAP_LOCK_NONE    No locking (single-threaded / host builds).
//   Notes:
//     - critical_section_init() claims one hardware spin lock per heap instance.
//     - Heap_Terminate() requires that no other thread is using the heap.
//     - Heap_Dump() is a diagnostic: it never holds the lock while printing, so the
//       output is not an atomic snapshot if other threads are allocating.
 
#include "common.h"
#include "heap.h"
 
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
 
#include "error.h"
 
#define HEAP_ALIGN      8u
#define MIN_HEAP_SIZE   8u          // == size of the free header
 
 
/* ---------------------------------------------
 * Lock abstraction
 * --------------------------------------------- */
 
#if defined(HEAP_LOCK_NONE)
 
typedef int heap_lock_t;
#define HEAP_LOCK_INIT(l)    ((void)(l))
#define HEAP_LOCK_ENTER(l)   ((void)(l))
#define HEAP_LOCK_EXIT(l)    ((void)(l))
#define HEAP_LOCK_DEINIT(l)  ((void)(l))
 
#elif defined(HEAP_LOCK_MUTEX)
 
#include "pico/mutex.h"
 
typedef mutex_t heap_lock_t;
#define HEAP_LOCK_INIT(l)    mutex_init(l)
#define HEAP_LOCK_ENTER(l)   mutex_enter_blocking(l)
#define HEAP_LOCK_EXIT(l)    mutex_exit(l)
#define HEAP_LOCK_DEINIT(l)  ((void)(l))
 
#else   /* default: critical section */
 
#include "pico/critical_section.h"
 
typedef critical_section_t heap_lock_t;
#define HEAP_LOCK_INIT(l)    critical_section_init(l)
#define HEAP_LOCK_ENTER(l)   critical_section_enter_blocking(l)
#define HEAP_LOCK_EXIT(l)    critical_section_exit(l)
#define HEAP_LOCK_DEINIT(l)  critical_section_deinit(l)
 
#endif
 
 
struct heap_manager
{
    heap_lock_t lock;
    uint8_t    *buf;
    HEAP        total;      // size of buf in bytes
    HEAP        top;        // first never-used offset (starts at HEAP_ALIGN; 0 is "null")
    HEAP        freelist;   // offset of first free block, 0 if none (sorted by address)
    bool        owns_buf;   // true if Heap_Terminate() must free buf
};
 
typedef struct heap_manager heap_manager;
 
 

PRIVATE void report(heap_status st)
{
    switch (st)
    {
        case HEAP_ERR_CORRUPT:     POST_ERROR("Heap freelist corrupt");                  break;
        case HEAP_ERR_BAD_LEN:     POST_ERROR("Heap_Delete: bad length");                break;
        case HEAP_ERR_DOUBLE_FREE: POST_ERROR("Heap_Delete: double free or overlap");    break;
        default: break;
    }
}
 
 
/* ---------------------------------------------
 * Free-block header { uint32 size; uint32 next; } access.
 * memcpy: no alignment or strict-aliasing assumptions.
 * --------------------------------------------- */
 
#define FH_SIZE_OFF  0u
#define FH_NEXT_OFF  4u
 
PRIVATE inline HEAP rd32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return v;
}
 
PRIVATE inline void wr32(uint8_t *p, HEAP v)
{
    uint32_t t = v;
    memcpy(p, &t, sizeof t);
}
 
PRIVATE inline HEAP free_size(const uint8_t *base, HEAP idx) { return rd32(base + idx + FH_SIZE_OFF); }
PRIVATE inline HEAP free_next(const uint8_t *base, HEAP idx) { return rd32(base + idx + FH_NEXT_OFF); }
 
PRIVATE inline void free_set_next(uint8_t *base, HEAP idx, HEAP next)
{
    wr32(base + idx + FH_NEXT_OFF, next);
}
 
PRIVATE inline void free_set(uint8_t *base, HEAP idx, HEAP size, HEAP next)
{
    wr32(base + idx + FH_SIZE_OFF, size);
    wr32(base + idx + FH_NEXT_OFF, next);
}
 
 
/* Validate a free-list node BEFORE trusting its header.  CALLER HOLDS THE LOCK.
 * The node must lie in the carved-out region, be aligned, and have a sane size.
 * (The header read itself is safe: cur < top <= total and top - cur >= 8 is checked first.) */
PRIVATE bool node_ok(const heap_manager *hm, HEAP cur)
{
    if (cur < HEAP_ALIGN || (cur & (HEAP_ALIGN - 1u)) || cur >= hm->top) { return false; }
    if (hm->top - cur < MIN_HEAP_SIZE)                                   { return false; }
 
    HEAP size = free_size(hm->buf, cur);
 
    return size >= MIN_HEAP_SIZE && !(size & (HEAP_ALIGN - 1u)) && size <= hm->top - cur;
}
 
 
/* ---------------------------------------------
 * Initialization
 * --------------------------------------------- */
 
PUBLIC heap_manager_t *Heap_Init_At(void *buffer, HEAP total_size)
{
    if (!buffer || ((uintptr_t)buffer & (HEAP_ALIGN - 1u))) { return NULL; }
    if (total_size < 2u * HEAP_ALIGN) { return NULL; }

    heap_manager *h = calloc(1, sizeof(*h));
    if (!h) { return NULL; }

    h->buf      = buffer;
    h->total    = total_size;
    h->top      = HEAP_ALIGN;           // offset 0 reserved as "null"
    h->freelist = 0;

    HEAP_LOCK_INIT(&h->lock);

    return h;
}

PUBLIC heap_manager_t *Heap_Init(HEAP total_size)
{
    void *buf = calloc(1, total_size);  // calloc result is suitably aligned
    heap_manager *h = Heap_Init_At(buf, total_size);

    if (!h) { free(buf); return NULL; }

    h->owns_buf = true;
    return h;
}

/* Caller must guarantee no other thread is inside (or will enter) this heap. */
PUBLIC void Heap_Terminate(heap_manager_t *h)
{
    if (!h) { return; }
 
    heap_manager *hm = h;
 
    HEAP_LOCK_DEINIT(&hm->lock);
    if (hm->owns_buf) { free(hm->buf); }
    free(hm);
}
 
 
/* ---------------------------------------------
 * Length normalization: round up to HEAP_ALIGN, minimum MIN_HEAP_SIZE.
 * Returns 0 on overflow.
 * --------------------------------------------- */
 
PRIVATE HEAP round_len(HEAP len)
{
    if (len > UINT32_MAX - (HEAP_ALIGN - 1u)) { return 0; }
 
    len = (len + (HEAP_ALIGN - 1u)) & ~(HEAP_ALIGN - 1u);
 
    if (len < MIN_HEAP_SIZE) { len = MIN_HEAP_SIZE; }
 
    return len;
}
 
 
/* ---------------------------------------------
 * Best-fit search.  CALLER HOLDS THE LOCK.  'len' must already be normalized.
 * Returns 0 if no free block fits (not an error) or if the list is corrupt (*st set).
 *
 * All sizes are multiples of HEAP_ALIGN, so a split remainder is either 0 or
 * >= MIN_HEAP_SIZE: it is always split when non-zero, and nothing is ever leaked.
 * --------------------------------------------- */
 
PRIVATE HEAP search_free(heap_manager *hm, HEAP len, heap_status *st)
{
    HEAP best      = 0;
    HEAP best_size = UINT32_MAX;
    HEAP best_prev = 0;
 
    HEAP prev = 0;
    HEAP cur  = hm->freelist;
 
    while (cur)
    {
        if (!node_ok(hm, cur)) { *st = HEAP_ERR_CORRUPT; return 0; }
 
        HEAP size = free_size(hm->buf, cur);
        HEAP next = free_next(hm->buf, cur);
 
        if (size >= len && size < best_size)
        {
            best      = cur;
            best_size = size;
            best_prev = prev;
 
            if (size == len) { break; }         // exact fit, can't do better
        }
 
        if (next && next <= cur) { *st = HEAP_ERR_CORRUPT; return 0; }      // must ascend: also stops loops
 
        prev = cur;
        cur  = next;
    }
 
    if (!best) { return 0; }
 
    HEAP leftover = best_size - len;
    HEAP next     = free_next(hm->buf, best);
 
    /* The loop may have stopped early (exact fit) before checking best's successor.
     * Never splice an unvalidated link into the list. */
    if (next && (next <= best || !node_ok(hm, next))) { *st = HEAP_ERR_CORRUPT; return 0; }
 
    if (leftover >= MIN_HEAP_SIZE)
    {
        HEAP newblk = best + len;
 
        free_set(hm->buf, newblk, leftover, next);
 
        if (best_prev) { free_set_next(hm->buf, best_prev, newblk); }
        else           { hm->freelist = newblk; }
    }
    else
    {
        if (best_prev) { free_set_next(hm->buf, best_prev, next); }
        else           { hm->freelist = next; }
    }
 
    return best;
}
 
 
PUBLIC void *Heap_Pointer(heap_manager_t *h, HEAP idx)
{
    if (!h || !idx || idx >= h->total) { return NULL; }
    return h->buf + idx;                // buf is immutable after initialization
}


/* ---------------------------------------------
 * Allocation
 *
 *   len > 0            : allocate len bytes (rounded up); copy len bytes from src if src != NULL
 *   len == 0, src      : allocate strlen(src)+1 bytes and copy the string
 *   len == 0, no src   : allocate the minimum block, zeroed
 * Returns the block offset, or 0 on failure.
 *
 * The block is reserved under the lock; the (possibly large) copy/zero-fill is done
 * after unlocking, which is safe because the block is no longer reachable by the heap.
 * --------------------------------------------- */
 
PUBLIC HEAP Heap_Alloc(heap_manager_t *h, HEAP len, const void *src)
{
    heap_manager *hm = h;
    if (!hm) { return 0; }
 
    HEAP copy_len = len;
    if (copy_len == 0 && src) { copy_len = (HEAP)strlen(src) + 1u; }
 
    HEAP blk = round_len(copy_len);
    if (!blk) { return 0; }
 
    heap_status st = HEAP_OK;
 
    HEAP_LOCK_ENTER(&hm->lock);
 
    HEAP idx = search_free(hm, blk, &st);
 
    if (!idx && st == HEAP_OK && blk <= hm->total - hm->top)    /* allocate from top (overflow-safe) */
    {
        idx = hm->top;
        hm->top += blk;
    }
 
    HEAP_LOCK_EXIT(&hm->lock);
 
    if (st != HEAP_OK) { report(st); }
 
    if (!idx) { return 0; }
 
    uint8_t *p = hm->buf + idx;                     /* buf is immutable after Heap_Init */
 
    if (src)
    {
        memcpy(p, src, copy_len);                   /* never read past the caller's data */
        memset(p + copy_len, 0, blk - copy_len);
    }
    else
    {
        memset(p, 0, blk);
    }
 
    return idx;
}
 
 
/* ---------------------------------------------
 * Delete / Free.  CALLER HOLDS THE LOCK (delete_unlocked).
 *
 * 'len' must match the length used at allocation.  len == 0 means "block holds
 * a NUL-terminated string" (only valid if it was allocated that way).
 * --------------------------------------------- */
 
PRIVATE heap_status delete_unlocked(heap_manager *hm, HEAP idx, HEAP len)
{
    if (idx < HEAP_ALIGN || (idx & (HEAP_ALIGN - 1u)) || idx >= hm->top) { return HEAP_OK; }
 
    if (len == 0) { len = (HEAP)strnlen((const char *)hm->buf + idx, hm->top - idx) + 1u; }
 
    len = round_len(len);
 
    if (!len || len > hm->top - idx) { return HEAP_ERR_BAD_LEN; }
 
    HEAP end = idx + len;
 
    if (end == hm->top)         /* Case 1: freeing the top block -> shrink heap */
    {
        /* Find the last free block (list is address-sorted).  If it now touches the new
         * top, absorb it.  Do NOT discard the rest of the freelist. */
        HEAP prev = 0;
        HEAP cur  = hm->freelist;
 
        while (cur)
        {
            if (!node_ok(hm, cur)) { return HEAP_ERR_CORRUPT; }
 
            HEAP next = free_next(hm->buf, cur);
 
            if (!next) { break; }
            if (next <= cur) { return HEAP_ERR_CORRUPT; }
 
            prev = cur;
            cur  = next;
        }
 
        if (cur && cur + free_size(hm->buf, cur) > idx) { return HEAP_ERR_DOUBLE_FREE; }   // overlaps freed block
 
        hm->top = idx;
 
        if (cur && cur + free_size(hm->buf, cur) == idx)
        {
            hm->top = cur;
 
            if (prev) { free_set_next(hm->buf, prev, 0); }
            else      { hm->freelist = 0; }
        }
        return HEAP_OK;
    }
 
    HEAP prev = 0;              /* Case 2: insert into freelist sorted by address */
    HEAP cur  = hm->freelist;
 
    while (cur && cur < idx)
    {
        if (!node_ok(hm, cur)) { return HEAP_ERR_CORRUPT; }
 
        HEAP next = free_next(hm->buf, cur);
        if (next && next <= cur) { return HEAP_ERR_CORRUPT; }
 
        prev = cur;
        cur  = next;
    }
 
    if (cur && !node_ok(hm, cur)) { return HEAP_ERR_CORRUPT; }
 
    if ((prev && prev + free_size(hm->buf, prev) > idx) || (cur && cur < end))
    {
        return HEAP_ERR_DOUBLE_FREE;
    }
 
    HEAP start = idx;
 
    if (prev && prev + free_size(hm->buf, prev) == idx)     /* Coalesce with previous */
    {
        start = prev;
        len  += free_size(hm->buf, prev);
    }
 
    if (cur && cur == end)                                  /* Coalesce with next */
    {
        len += free_size(hm->buf, cur);
        cur  = free_next(hm->buf, cur);
    }
 
    free_set(hm->buf, start, len, cur);
 
    if (start != idx) { /* merged into prev; prev is already linked */ }
    else if (prev)    { free_set_next(hm->buf, prev, idx); }
    else              { hm->freelist = idx; }
 
    return HEAP_OK;
}
 
 
PUBLIC void Heap_Delete(heap_manager_t *h, HEAP idx, HEAP len)
{
    heap_manager *hm = h;
    if (!hm) { return; }
 
    HEAP_LOCK_ENTER(&hm->lock);
    heap_status st = delete_unlocked(hm, idx, len);
    HEAP_LOCK_EXIT(&hm->lock);
 
    if (st != HEAP_OK) { report(st); }
}
 
 
/* ---------------------------------------------
 * Utility
 * --------------------------------------------- */
 
PUBLIC HEAP Heap_Member(heap_manager_t *h, void *ptr)
{
    heap_manager *hm = h;
 
    if (!hm || !ptr) { return 0; }
 
    uintptr_t base = (uintptr_t)hm->buf;
    uintptr_t p    = (uintptr_t)ptr;
 
    if (p < base || p - base >= hm->total) { return 0; }
 
    HEAP off = (HEAP)(p - base);
 
    HEAP_LOCK_ENTER(&hm->lock);
    HEAP top = hm->top;
    HEAP_LOCK_EXIT(&hm->lock);
 
    if (off < HEAP_ALIGN || off >= top) { return 0; }
 
    return off;
}
 
 
/* Bytes currently allocated = carved-out region minus free blocks.
 * Returns 0 (and reports) if the free list is corrupt. */
PUBLIC HEAP Heap_Used(heap_manager_t *h)
{
    heap_manager *hm = h;
    if (!hm) { return 0; }
 
    heap_status st = HEAP_OK;
    HEAP used = 0;
 
    HEAP_LOCK_ENTER(&hm->lock);
 
    HEAP free_bytes = 0;
    HEAP cur = hm->freelist;
 
    while (cur)
    {
        if (!node_ok(hm, cur)) { st = HEAP_ERR_CORRUPT; break; }
 
        HEAP sz = free_size(hm->buf, cur);
 
        if (free_bytes > hm->top - sz) { st = HEAP_ERR_CORRUPT; break; }    // sum can't exceed the heap
 
        free_bytes += sz;
 
        HEAP next = free_next(hm->buf, cur);
        if (next && next <= cur) { st = HEAP_ERR_CORRUPT; break; }
 
        cur = next;
    }
 
    if (st == HEAP_OK)
    {
        HEAP allocated = hm->top - HEAP_ALIGN;
 
        if (free_bytes > allocated) { st = HEAP_ERR_CORRUPT; }
        else                        { used = allocated - free_bytes; }
    }
 
    HEAP_LOCK_EXIT(&hm->lock);
 
    if (st != HEAP_OK) { report(st); }
 
    return used;
}
 
 
/* Diagnostic dump. Locks only around each small read; printing is done unlocked. */
PUBLIC void Heap_Dump(const heap_manager_t *h)
{
    heap_manager *hm = (heap_manager *)h;       /* lock is mutable state; heap data is only read */
    if (!hm) { return; }
 
    HEAP_LOCK_ENTER(&hm->lock);
    HEAP total = hm->total;
    HEAP top   = hm->top;
    HEAP fl    = hm->freelist;
    HEAP_LOCK_EXIT(&hm->lock);
 
    printf("\n=== HEAP ASCII MAP ===\n");
    printf("Total: %" PRIu32 " bytes\n", (uint32_t)total);
    printf("Top:   %" PRIu32 "\n", (uint32_t)top);
    printf("Free:  %" PRIu32 "\n\n", (uint32_t)fl);
 
    for (HEAP cur = 0; cur < top; cur += 16)            /* dump only the used region */
    {
        uint8_t line[16];
        HEAP    n = (top - cur > 16u) ? 16u : (top - cur);
 
        HEAP_LOCK_ENTER(&hm->lock);
        memcpy(line, hm->buf + cur, n);
        HEAP_LOCK_EXIT(&hm->lock);
 
        printf("%08" PRIX32 "  ", (uint32_t)cur);
 
        for (HEAP i = 0; i < 16; i++)
        {
            if (i < n) { printf("%02X ", line[i]); }
            else       { printf("   "); }
        }
 
        printf(" | ");
 
        for (HEAP i = 0; i < 16; i++)
        {
            if (i < n) { printf("%c", (line[i] >= 32 && line[i] <= 126) ? line[i] : '.'); }
            else       { printf(" "); }
        }
        printf("\n");
    }
 
    printf("\n=== FREE LIST ===\n");
 
    HEAP f = fl;
    HEAP guard = total / MIN_HEAP_SIZE + 1u;            /* list may change between reads */
 
    while (f && guard--)
    {
        HEAP size = 0, next = 0;
        bool ok;
 
        HEAP_LOCK_ENTER(&hm->lock);
        ok = node_ok(hm, f);                            /* validate before reading the header */
        if (ok) { size = free_size(hm->buf, f); next = free_next(hm->buf, f); }
        HEAP_LOCK_EXIT(&hm->lock);
 
        if (!ok) { printf("  (bad free node @ %" PRIu32 ")\n", (uint32_t)f); break; }
 
        printf("Free block @ %" PRIu32 ": size=%" PRIu32 " next=%" PRIu32 "\n",
               (uint32_t)f, (uint32_t)size, (uint32_t)next);
 
        if (next && next <= f) { printf("  (corrupt or changed during dump)\n"); break; }
        f = next;
    }
 
    printf("=======================\n\n");
}
 
// End of file: heap.c
 


