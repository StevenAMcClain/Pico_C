// File: var_heap.h
//
// Storage for variable strings and lists. Core 1 only.

#pragma once

#include "common.h"
#include "atom.h"

extern bool VarHeap_Init(void);

// Deep copy src into dst, placing strings and list nodes on the variable heap.
extern bool VarHeap_Copy(atom_t* dst, const atom_t* src);

// Queue a replaced value. It stays readable until VarHeap_Reclaim().
extern void VarHeap_Retire(const atom_t* old);

// Free retired values. Call only when no evaluation is in progress.
extern void VarHeap_Reclaim(void);

extern size_t VarHeap_Used(void);

// End of file: var_heap.h
