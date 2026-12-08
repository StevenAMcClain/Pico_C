// File: hashtab.h
//
// String -> NAME hash table.  A NAME is a small, STABLE handle (1..SHRT_MAX) for an
// interned key: it never changes while the key stays in the table, even when the
// table grows.  0 means "not found / failure".
//
// - Keys are copied (owned by the table).  Values are plain pointers owned by the
//   caller; the table never frees them (not on Remove, not on Terminate).
// - Removed NAMEs are recycled by later inserts, so don't keep a NAME after removing it.
// - Thread/core safe: each call takes a per-table lock (build options HASH_LOCK_CS /
//   HASH_LOCK_NONE, see hashtab.c; default is a Pico SDK mutex, so not callable from
//   an ISR).  Values are the caller's to protect.  Hash__Terminate() must not race
//   with any other call on the same table.

#ifndef HASHTAB_H
#define HASHTAB_H

#include <stdbool.h>
#include <stddef.h>

typedef signed short NAME;

typedef struct hash_table hash_table_t;     // opaque

// num_names is the expected number of keys (a hint; the table grows as needed,
// up to SHRT_MAX keys).  Returns NULL on allocation failure.
hash_table_t* Hash__Initialize(NAME num_names);
void          Hash__Terminate(hash_table_t* ht);

// Find key.  If missing and update is true, insert it (value NULL).
// Returns the NAME, or 0 if not found / table full / out of memory.
NAME          Hash__Lookup(hash_table_t* ht, const char* string, bool update);

// Remove a key and release its NAME.  The value pointer is NOT freed.
void          Hash__Remove(hash_table_t* ht, NAME name);

// Set returns the previous value; Get returns the current value.
// Both return NULL for an invalid NAME (so NULL is also a legal stored value).
void*         Hash__Set_Value(hash_table_t* ht, NAME name, void* ptr);
void*         Hash__Get_Value(hash_table_t* ht, NAME name);

#endif // HASHTAB_H

// End of file: hashtab.h
