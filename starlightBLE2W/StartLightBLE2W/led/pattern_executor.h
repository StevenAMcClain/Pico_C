// File: pattern_executor.h
#ifndef PATTERN_EXECUTOR_H
#define PATTERN_EXECUTOR_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pattern_resolver.h"

// Default resolver uses your ABL Var_Get() registry.
// All pattern parser/executor state is local to the call.
bool Pattern_Execute(const char *pattern, uint16_t *array, size_t array_size);

// Same, with caller-owned workspace. No malloc/free in this function.
bool Pattern_Execute_Workspace(const char *pattern, uint16_t *array,
                               size_t array_size, void *workspace,
                               size_t workspace_size);

// Custom variable resolver for independent/reentrant variable tables.
bool Pattern_Execute_Resolve(const char *pattern, uint16_t *array,
                             size_t array_size, pattern_resolver_t resolve,
                             void *user);

bool Pattern_Execute_Workspace_Resolve(const char *pattern, uint16_t *array,
                                       size_t array_size, void *workspace,
                                       size_t workspace_size,
                                       pattern_resolver_t resolve, void *user);
#endif
