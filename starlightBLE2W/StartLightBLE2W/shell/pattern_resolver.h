// File: pattern_resolver.h
#ifndef PATTERN_RESOLVER_H
#define PATTERN_RESOLVER_H
#include <stdbool.h>
#include <stdint.h>

// Called for identifier tokens before any destination modification.
// Return true and fill value for a valid integer variable.
typedef bool (*pattern_resolver_t)(const char *name, int64_t *value, void *user);
#endif
