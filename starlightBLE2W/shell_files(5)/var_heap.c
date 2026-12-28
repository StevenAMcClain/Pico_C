// File: var_heap.c

#include <string.h>

#include "var_heap.h"
#include "heap.h"
#include "balloc.h"
#include "error.h"

#define VAR_HEAP_SIZE   (64u * 1024u)
#define RETIRED_MAX     128u

PRIVATE heap_manager_t* var_heap = NULL;
PRIVATE atom_t retired[RETIRED_MAX];
PRIVATE size_t retired_count = 0;


PUBLIC bool VarHeap_Init(void)
{
    uint8_t* raw = Balloc(PSRAM_Balloc, VAR_HEAP_SIZE + 8u);
    if (!raw) { return false; }

    void* base = (void*)(((uintptr_t)raw + 7u) & ~(uintptr_t)7u);

    var_heap = Heap_Init_At(base, VAR_HEAP_SIZE);
    retired_count = 0;

    return var_heap != NULL;
}


PRIVATE void* heap_put(const void* src, size_t len)
{
    HEAP idx = Heap_Alloc(var_heap, (HEAP)len, src);
    return idx ? Heap_Pointer(var_heap, idx) : NULL;
}


// Ignores anything that is not on the variable heap (literals, bound pointers).
PRIVATE void heap_drop(const void* ptr, size_t len)
{
    HEAP idx = Heap_Member(var_heap, (void*)ptr);
    if (idx) { Heap_Delete(var_heap, idx, (HEAP)len); }
}


PRIVATE void free_value(const atom_t* value)
{
    if (value->type == ATOM_TYPE_STRING)
    {
        const char* str = value->data.ptr;

        if (str && !(value->flags & ATOM_FLAG_IS_POINTER)) { heap_drop(str, strlen(str) + 1); }
    }
    else if (value->type == ATOM_TYPE_LIST)
    {
        const atom_t* item = value->data.ptr;

        while (item)
        {
            const atom_t* next = RLINK_NEXT(item);      // Read before freeing.

            free_value(item);
            heap_drop(item, sizeof(*item));
            item = next;
        }
    }
}


PUBLIC bool VarHeap_Copy(atom_t* dst, const atom_t* src)
{
    if (!var_heap || !dst || !src) { return POST_ERROR("Variable heap unavailable!"); }

    Atom_Shallow_Copy(dst, src);
    dst->next = 0;

    if (src->type == ATOM_TYPE_STRING || src->type == ATOM_TYPE_RSTRING)
    {
        bool relative = (src->type == ATOM_TYPE_RSTRING);
        const char* str = relative ? (const char*)RLINK_PTR(src, src->data.rptr)
                                   : (const char*)src->data.ptr;

        // Pointer-backed strings (NODE_NAME, MAC) stay bound to their source.
        if (!relative && (!str || (src->flags & ATOM_FLAG_IS_POINTER))) { return true; }

        char* copy = heap_put(str, strlen(str) + 1);
        if (!copy) { return POST_ERROR("Variable heap full!"); }

        dst->type = ATOM_TYPE_STRING;
        if (relative) { dst->flags = ATOM_FLAG_NONE; }
        dst->data.ptr = copy;
    }
    else if (src->type == ATOM_TYPE_LIST)
    {
        atom_t* tail = NULL;

        dst->data.ptr = NULL;

        for (const atom_t* item = src->data.ptr; item; item = RLINK_NEXT(item))
        {
            atom_t zero;
            Atom_Zap(&zero);

            atom_t* node = heap_put(&zero, sizeof(zero));

            if (!node || !VarHeap_Copy(node, item))
            {
                if (node) { heap_drop(node, sizeof(*node)); }
                else      { POST_ERROR("Variable heap full!"); }

                free_value(dst);                        // Undo the partial list.
                return false;
            }

            if (tail) { tail->next = PTR_RLINK(tail, node); }
            else      { dst->data.ptr = node; }

            tail = node;
        }
    }

    return true;
}


PUBLIC void VarHeap_Retire(const atom_t* old)
{
    if (!var_heap || !old) { return; }

    if (old->type != ATOM_TYPE_STRING && old->type != ATOM_TYPE_LIST) { return; }

    if (!Heap_Member(var_heap, (void*)old->data.ptr)) { return; }

    if (retired_count >= RETIRED_MAX)
    {
        POST_ERROR("Variable retire list full; value leaked!");
        return;
    }

    retired[retired_count++] = *old;
}


PUBLIC void VarHeap_Reclaim(void)
{
    while (retired_count) { free_value(&retired[--retired_count]); }
}


PUBLIC size_t VarHeap_Used(void)
{
    return var_heap ? Heap_Used(var_heap) : 0;
}


// End of file: var_heap.c
