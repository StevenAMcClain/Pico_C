// File: hashtab.c
//
// String hash table with STABLE handles.
//
//   entries[]  dense array; the entry's position IS the NAME (slot 0 is reserved so
//              0 can mean "not found").  Growing entries[] never moves a NAME.
//   index[]    open-addressed (linear probe) table of uint16 entry numbers.
//              Only this table is rehashed on growth; NAMEs are untouched.
//              0 = empty, IDX_TOMB = deleted.
//
// Load is measured on index slots in use INCLUDING tombstones, and a rebuild
// (which drops tombstones) is triggered at 75%, so insert/remove churn can't
// degrade lookups.
//
// Locking:
//   All table state is protected by one lock per table.  Select at build time:
//     (default)         Pico SDK mutex_t: IRQs stay enabled, may block, and works
//                       across both cores.  Not usable from an ISR - which is fine,
//                       since Lookup(update)/Remove call malloc/free and so can't
//                       run in an ISR anyway.
//     HASH_LOCK_CS      Pico SDK critical_section_t (spin lock + IRQs off).  Only
//                       choose this for very small tables: a rebuild can touch up to
//                       65536 slots with interrupts disabled.
//     HASH_LOCK_NONE    No locking (single-threaded / host builds).
//   Notes:
//     - Remove() frees the key string after the lock is released.
//     - Hash__Terminate() requires that no other thread is using the table.
//     - Hash__Get_Value()/Hash__Set_Value() lock only the table; the pointed-to
//       value is the caller's to protect.

#include "common.h"
#include "hashtab.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MIN_NAMES       32u
#define MAX_NAME        ((size_t)SHRT_MAX)      // highest valid NAME / entry number
#define MIN_INDEX       64u                     // index sizes are powers of two
#define MAX_INDEX       65536u
#define IDX_EMPTY       0u
#define IDX_TOMB        0xFFFFu                 // can't collide: entry numbers <= SHRT_MAX


/* ---------------------------------------------
 * Lock abstraction
 * --------------------------------------------- */

#if defined(HASH_LOCK_NONE)

typedef int hash_lock_t;
#define HASH_LOCK_INIT(l)    ((void)(l))
#define HASH_LOCK_ENTER(l)   ((void)(l))
#define HASH_LOCK_EXIT(l)    ((void)(l))
#define HASH_LOCK_DEINIT(l)  ((void)(l))

#elif defined(HASH_LOCK_CS)

#include "pico/critical_section.h"

typedef critical_section_t hash_lock_t;
#define HASH_LOCK_INIT(l)    critical_section_init(l)
#define HASH_LOCK_ENTER(l)   critical_section_enter_blocking(l)
#define HASH_LOCK_EXIT(l)    critical_section_exit(l)
#define HASH_LOCK_DEINIT(l)  critical_section_deinit(l)

#else   /* default: mutex */

#include "pico/mutex.h"

typedef mutex_t hash_lock_t;
#define HASH_LOCK_INIT(l)    mutex_init(l)
#define HASH_LOCK_ENTER(l)   mutex_enter_blocking(l)
#define HASH_LOCK_EXIT(l)    mutex_exit(l)
#define HASH_LOCK_DEINIT(l)  ((void)(l))

#endif


typedef struct
{
    char*    key;           // owned string; NULL => entry is free
    void*    value;         // user payload
    uint32_t hash;          // cached, so rebuilds and compares are cheap
    uint16_t next_free;     // free-entry stack link (valid only while free)

} entry_t;

struct hash_table
{
    hash_lock_t lock;

    entry_t*  entries;
    size_t    entry_cap;    // allocated slots (including slot 0)
    size_t    high;         // highest entry number ever handed out
    uint16_t  free_head;    // top of free-entry stack, 0 if empty
    size_t    count;        // live keys

    uint16_t* index;
    size_t    index_cap;    // power of two
    size_t    index_used;   // live + tombstones
};


PRIVATE uint32_t hash_str(const char* s)
{
    uint32_t h = 2166136261u;                   // FNV-1a

    while (*s != '\0') { h = (h ^ (unsigned char)*s++) * 16777619u; }

    h ^= h >> 16;                               // murmur3 finalizer: good low bits for masking
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;

    return h;
}


PRIVATE size_t index_size_for(size_t keys)      // smallest power of two giving <= 50% load
{
    size_t want = keys * 2u;
    size_t cap  = MIN_INDEX;

    while (cap < want && cap < MAX_INDEX) { cap <<= 1; }

    return cap;
}


/* Rebuild the index at new_cap from the live entries (drops all tombstones).
 * Entry numbers, and therefore NAMEs, are not affected. */
PRIVATE bool index_rebuild(hash_table_t* ht, size_t new_cap)
{
    uint16_t* idx = calloc(new_cap, sizeof(*idx));
    if (!idx) { return false; }

    const size_t mask = new_cap - 1u;

    for (size_t id = 1u; id <= ht->high; ++id)
    {
        const entry_t* e = &ht->entries[id];

        if (e->key)
        {
            size_t i = e->hash & mask;
            while (idx[i] != IDX_EMPTY) { i = (i + 1u) & mask; }
            idx[i] = (uint16_t)id;
        }
    }

    free(ht->index);
    ht->index      = idx;
    ht->index_cap  = new_cap;
    ht->index_used = ht->count;
    return true;
}


/* Make sure one more index slot can be used.  Returns false only if there is no room. */
PRIVATE bool index_make_room(hash_table_t* ht)
{
    if ((ht->index_used + 1u) * 4u <= ht->index_cap * 3u) { return true; }

    if (index_rebuild(ht, index_size_for(ht->count + 1u))) { return true; }

    return ht->index_used + 1u < ht->index_cap;     // rebuild failed (OOM): usable while a free slot remains
}


/* Get an unused entry number (1..MAX_NAME), growing entries[] if needed. 0 = full / OOM. */
PRIVATE uint16_t entry_alloc(hash_table_t* ht)
{
    if (ht->free_head)
    {
        uint16_t id = ht->free_head;
        ht->free_head = ht->entries[id].next_free;
        return id;
    }

    if (ht->high >= MAX_NAME) { return 0; }

    if (ht->high + 1u >= ht->entry_cap)             // need slot number high+1
    {
        size_t new_cap = ht->entry_cap * 2u;
        if (new_cap > MAX_NAME + 1u) { new_cap = MAX_NAME + 1u; }

        entry_t* ne = realloc(ht->entries, new_cap * sizeof(*ne));
        if (!ne) { return 0; }

        memset(ne + ht->entry_cap, 0, (new_cap - ht->entry_cap) * sizeof(*ne));
        ht->entries   = ne;
        ht->entry_cap = new_cap;
    }

    return (uint16_t)(++ht->high);
}


PRIVATE void entry_release(hash_table_t* ht, uint16_t id)
{
    entry_t* e = &ht->entries[id];

    e->key       = NULL;
    e->value     = NULL;
    e->next_free = ht->free_head;
    ht->free_head = id;
}


/* Insert a key known to be absent. */
PRIVATE NAME insert_new(hash_table_t* ht, const char* key, uint32_t h)
{
    if (ht->count >= MAX_NAME) { return 0; }
    if (!index_make_room(ht))  { return 0; }

    size_t len = strlen(key) + 1u;
    char* owned = malloc(len);
    if (!owned) { return 0; }
    memcpy(owned, key, len);

    uint16_t id = entry_alloc(ht);
    if (!id) { free(owned); return 0; }

    entry_t* e = &ht->entries[id];
    e->key   = owned;
    e->value = NULL;
    e->hash  = h;

    const size_t mask = ht->index_cap - 1u;
    size_t i = h & mask;

    while (ht->index[i] != IDX_EMPTY && ht->index[i] != IDX_TOMB) { i = (i + 1u) & mask; }

    if (ht->index[i] == IDX_EMPTY) { ++ht->index_used; }    // reusing a tombstone doesn't add load

    ht->index[i] = id;
    ++ht->count;
    return (NAME)id;
}


PRIVATE bool valid_name(const hash_table_t* ht, NAME name)
{
    return ht && name > 0 && (size_t)name <= ht->high && ht->entries[name].key != NULL;
}


PUBLIC hash_table_t* Hash__Initialize(NAME num_names)
{
    size_t n = (num_names < (NAME)MIN_NAMES) ? MIN_NAMES : (size_t)num_names;
    if (n > MAX_NAME) { n = MAX_NAME; }

    hash_table_t* ht = calloc(1u, sizeof(*ht));
    if (!ht) { return NULL; }

    ht->entry_cap = n + 1u;
    ht->entries   = calloc(ht->entry_cap, sizeof(*ht->entries));
    ht->index_cap = index_size_for(n);
    ht->index     = calloc(ht->index_cap, sizeof(*ht->index));

    if (!ht->entries || !ht->index)
    {
        free(ht->entries);
        free(ht->index);
        free(ht);
        return NULL;
    }

    HASH_LOCK_INIT(&ht->lock);

    return ht;
}


PUBLIC void Hash__Terminate(hash_table_t* ht)
{
    if (!ht) { return; }

    HASH_LOCK_DEINIT(&ht->lock);        // caller guarantees no concurrent use

    if (ht->entries)
    {
        for (size_t id = 1u; id <= ht->high; ++id) { free(ht->entries[id].key); }
        free(ht->entries);
    }

    free(ht->index);
    free(ht);
}


PRIVATE NAME lookup_unlocked(hash_table_t* ht, const char* key, bool update)
{
    const uint32_t h    = hash_str(key);
    const size_t   mask = ht->index_cap - 1u;
    size_t i = h & mask;

    for (size_t probed = 0; probed < ht->index_cap; ++probed)
    {
        uint16_t v = ht->index[i];

        if (v == IDX_EMPTY) { break; }

        if (v != IDX_TOMB)
        {
            const entry_t* e = &ht->entries[v];

            if (e->hash == h && strcmp(e->key, key) == 0) { return (NAME)v; }
        }

        i = (i + 1u) & mask;
    }

    return update ? insert_new(ht, key, h) : 0;
}


PUBLIC NAME Hash__Lookup(hash_table_t* ht, const char* key, bool update)
{
    if (!ht || !key) { return 0; }

    HASH_LOCK_ENTER(&ht->lock);
    NAME name = lookup_unlocked(ht, key, update);
    HASH_LOCK_EXIT(&ht->lock);

    return name;
}


/* Returns the key string to free (after unlocking), or NULL if nothing was removed. */
PRIVATE char* remove_unlocked(hash_table_t* ht, NAME name)
{
    if (!valid_name(ht, name)) { return NULL; }

    entry_t*     e    = &ht->entries[name];
    const size_t mask = ht->index_cap - 1u;
    size_t i = e->hash & mask;

    size_t probed = 0;
    while (probed < ht->index_cap && ht->index[i] != (uint16_t)name)
    {
        if (ht->index[i] == IDX_EMPTY) { return NULL; }     // inconsistent table: leave it alone
        i = (i + 1u) & mask;
        ++probed;
    }
    if (probed >= ht->index_cap) { return NULL; }

    if (ht->index[(i + 1u) & mask] == IDX_EMPTY)            // end of a probe chain: no tombstone needed
    {
        ht->index[i] = IDX_EMPTY;
        --ht->index_used;
    }
    else
    {
        ht->index[i] = IDX_TOMB;
    }

    char* key = e->key;
    entry_release(ht, (uint16_t)name);
    --ht->count;
    return key;
}


PUBLIC void Hash__Remove(hash_table_t* ht, NAME name)
{
    if (!ht) { return; }

    HASH_LOCK_ENTER(&ht->lock);
    char* key = remove_unlocked(ht, name);
    HASH_LOCK_EXIT(&ht->lock);

    free(key);                                              // outside the lock
}


PUBLIC void* Hash__Set_Value(hash_table_t* ht, NAME name, void* ptr)
{
    if (!ht) { return NULL; }

    void* old = NULL;

    HASH_LOCK_ENTER(&ht->lock);
    if (valid_name(ht, name))
    {
        old = ht->entries[name].value;
        ht->entries[name].value = ptr;
    }
    HASH_LOCK_EXIT(&ht->lock);

    return old;
}


PUBLIC void* Hash__Get_Value(hash_table_t* ht, NAME name)
{
    if (!ht) { return NULL; }

    void* value = NULL;

    HASH_LOCK_ENTER(&ht->lock);
    if (valid_name(ht, name)) { value = ht->entries[name].value; }
    HASH_LOCK_EXIT(&ht->lock);

    return value;
}


// End of file: hashtab.c
