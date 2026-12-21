// File: pattern_parser.h
#ifndef PATTERN_PARSER_H
#define PATTERN_PARSER_H

#include <stdbool.h>
#include <stdint.h>
#include "atom.h"
#include "context.h"

// Compact AST. Nodes are allocated on context->heap and are valid until
// that arena is cleared. Unlike atom_t, AST links are ordinary pointers.
typedef enum {
    PATTERN_VALUE,
    PATTERN_SKIP,
    PATTERN_GROUP
} pattern_kind_t;

typedef enum {
    PATTERN_ONCE,
    PATTERN_REPEAT,
    PATTERN_FILL
} pattern_repeat_t;

typedef struct {
    bool present;
    bool single;
    bool has_start;
    bool has_stop;
    bool has_step;
    int64_t start;
    int64_t stop;
    int64_t step;
} pattern_slice_t;

typedef struct pattern_node {
    struct pattern_node *next;
    pattern_kind_t kind;
    pattern_repeat_t repetition;
    uint32_t count;               // Only used for PATTERN_REPEAT.
    pattern_slice_t placement;
    const atom_t *value;          // PATTERN_VALUE; lexer atom, not copied.
    struct pattern_node *child;   // PATTERN_GROUP.
} pattern_node_t;

// Parse a complete promoted or unpromoted lexer atom chain.
// Returns a PATTERN_GROUP root, including for an empty pattern.
// Returns NULL and posts an error for invalid syntax.
// This deliberately does not call Expr_List_Build; normal arithmetic
// expressions continue to use the existing Pratt parser.
pattern_node_t *Pattern_Parse(context_t *context, atom_t *first);
#endif
