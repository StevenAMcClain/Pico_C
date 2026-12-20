// File: malloc_stats.c

#include "common.h"
#include "malloc_stats.h"

#include <malloc.h>
#include <unistd.h>


extern char __StackLimit;   // from the SDK linker script (memmap_default.ld)


PUBLIC size_t heapstat_free(void) 
{
    struct mallinfo mi = mallinfo();
    size_t untouched = &__StackLimit - (char *)sbrk(0);  // never yet requested from sbrk
    return untouched + mi.fordblks;                       // + free bytes inside the arena
}


PUBLIC size_t heapstat_used(void) 
{ 
    return mallinfo().uordblks; 
}


PUBLIC size_t heapstat_largest(void) 
{
    size_t lo = 0, hi = heapstat_free();

    while (lo < hi) 
    {
        size_t mid = lo + (hi - lo + 1) / 2;
        void *p = malloc(mid);
        if (p) { free(p); lo = mid; } else hi = mid - 1;
    }


    return lo;
}


// EndFile: malloc_stats.c