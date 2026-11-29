// File: debug.c

#include "common.h"

// Runtime debug controls, read by the DBG() macro on both cores.
// Mask: which categories are enabled (DEBUG_RESULTS, DEBUG_BLESERVICE, ...).
// Level: verbosity threshold; messages above it are suppressed.
// Initial values come from the build; the shell can change them at runtime.
PUBLIC volatile uint32_t Debug_Mask  = DEBUG_MASK_INITIAL;
PUBLIC volatile uint32_t Debug_Level = DEBUG_LEVEL_INITIAL;


// End file: debug.c