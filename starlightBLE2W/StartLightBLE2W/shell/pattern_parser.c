// File: pattern_parser.c
#include "common.h"
#include "pattern_parser.h"

#include <stdint.h>
#include <limits.h>
#include "atom.h"
#include "balloc.h"
#include "error.h"
#include "operator.h"

#define PATTERN_MAX_DEPTH 16

typedef struct {
    context_t *ctx;
    atom_t *cur;
    unsigned depth;
} pattern_parser_t;

static void advance(pattern_parser_t *p)
{
    p->cur = p->cur ? RLINK_NEXT(p->cur) : NULL;
}

static bool punct(const atom_t *a, char c)
{
    return a && a->type == ATOM_TYPE_PUNCT && a->data.word[0] == c;
}

static bool oper(const atom_t *a, operator_t op)
{
    return a && a->type == ATOM_TYPE_OPERATOR && a->data.op == op;
}

static bool terminator(const atom_t *a)
{
    return !a || (a->type == ATOM_TYPE_WORD && !a->data.word[0]) ||
           punct(a, ';') || punct(a, '\n');
}

static bool sint(const atom_t *a, int64_t *out)
{
    if (!a || !out) return false;
    switch (a->type) {
        case ATOM_TYPE_BYTE: *out = a->data.b; return true;
        case ATOM_TYPE_UINT: *out = a->data.ui; return true;
        case ATOM_TYPE_INT:  *out = a->data.i; return true;
        default: return false;
    }
}

static bool read_integer(pattern_parser_t *p, int64_t *out)
{
    int sign = 1;
    if (oper(p->cur, OP_SUB) || oper(p->cur, OP_ADD)) {
        if (oper(p->cur, OP_SUB)) sign = -1;
        advance(p);
    }
    int64_t val;
    if (!sint(p->cur, &val)) {
        POST_ERROR("Pattern requires an integer");
        return false;
    }
    *out = sign < 0 ? -val : val;
    advance(p);
    return true;
}

static bool integer_start(const atom_t *a)
{
    int64_t ignored;
    return sint(a, &ignored) || oper(a, OP_ADD) || oper(a, OP_SUB);
}

static pattern_node_t *new_node(pattern_parser_t *p, pattern_kind_t kind)
{
    pattern_node_t *node = Ballocz(p->ctx->heap, sizeof(*node));
    if (!node) {
        POST_ERROR("Out of memory (pattern node)");
        return NULL;
    }
    node->kind = kind;
    node->repetition = PATTERN_ONCE;
    return node;
}

// [index] or [start:stop:step]. Stop is inclusive; omitted bounds
// are represented by has_start/has_stop rather than a sentinel.
static bool parse_placement(pattern_parser_t *p, pattern_slice_t *s)
{
    s->present = true;
    advance(p); // '['
    bool first = integer_start(p->cur);
    int64_t v = 0;
    if (first && !read_integer(p, &v)) return false;
    if (!punct(p->cur, ':')) {
        if (!first || !punct(p->cur, ']')) {
            POST_ERROR("Pattern index: expected ']' or ':'");
            return false;
        }
        s->single = true;
        s->has_start = true;
        s->start = v;
        advance(p);
        return true;
    }
    if (first) {
        s->has_start = true;
        s->start = v;
    }
    advance(p); // first ':'
    if (integer_start(p->cur)) {
        if (!read_integer(p, &s->stop)) return false;
        s->has_stop = true;
    }
    if (punct(p->cur, ':')) {
        advance(p);
        if (integer_start(p->cur)) {
            if (!read_integer(p, &s->step)) return false;
            s->has_step = true;
        }
    }
    if (!punct(p->cur, ']')) {
        POST_ERROR("Pattern slice: expected ']'");
        return false;
    }
    if (s->has_step && s->step == 0) {
        POST_ERROR("Pattern slice step must not be zero");
        return false;
    }
    advance(p);
    return true;
}

static pattern_node_t *parse_sequence(pattern_parser_t *p, bool in_group);

static pattern_node_t *parse_element(pattern_parser_t *p)
{
    pattern_node_t *node = NULL;
    if (punct(p->cur, '(')) {
        node = new_node(p, PATTERN_GROUP);
        if (!node) return NULL;
        advance(p);
        if (++p->depth > PATTERN_MAX_DEPTH) {
            POST_ERROR("Pattern groups nested too deeply");
            --p->depth;
            return NULL;
        }
        node->child = parse_sequence(p, true);
        --p->depth;
        // An empty group is valid; errors are detected by the closing token.
        if (!punct(p->cur, ')')) {
            POST_ERROR("Pattern group: expected ')'");
            return NULL;
        }
        advance(p);
    } else if (punct(p->cur, '.')) {
        node = new_node(p, PATTERN_SKIP);
        if (!node) return NULL;
        advance(p);
    } else if (integer_start(p->cur)) {
        node = new_node(p, PATTERN_VALUE);
        if (!node) return NULL;
        // Signed integer constants can be tokenized as one atom, or as
        // a separate unary sign followed by the magnitude.
        // Store negative separately only if necessary (new syntax tree values
        // are allocated on the arena).
        if (oper(p->cur, OP_ADD) || oper(p->cur, OP_SUB)) {
            int64_t value;
            if (!read_integer(p, &value)) return NULL;
            if (value < INT32_MIN || value > INT32_MAX) {
                POST_ERROR("Pattern signed value out of range");
                return NULL;
            }
            atom_t *copy = Ballocz(p->ctx->heap, sizeof(*copy));
            if (!copy) {
                POST_ERROR("Out of memory (pattern value)");
                return NULL;
            }
            copy->type = ATOM_TYPE_INT;
            copy->data.i = (int32_t)value;
            node->value = copy;
        } else {
            node->value = p->cur;
            advance(p);
        }
    } else {
        POST_ERROR("Expected pattern value, '.', or '('");
        return NULL;
    }

    if (oper(p->cur, OP_MUL)) {
        advance(p);
        int64_t n;
        if (!read_integer(p, &n)) return NULL;
        if (n < 0 || (uint64_t)n > UINT32_MAX) {
            POST_ERROR("Pattern repeat count out of range");
            return NULL;
        }
        node->repetition = PATTERN_REPEAT;
        node->count = (uint32_t)n;
    } else if (oper(p->cur, OP_NOT)) {
        advance(p);
        node->repetition = PATTERN_FILL;
    }

    // Placement follows repetition/fill, e.g. (100 101)*2[3:8].
    if (punct(p->cur, '[')) {
        if (!parse_placement(p, &node->placement)) return NULL;
    }
    if (oper(p->cur, OP_MUL) || oper(p->cur, OP_NOT) || punct(p->cur, '[')) {
        POST_ERROR("Duplicate or misplaced pattern modifier");
        return NULL;
    }
    return node;
}

static pattern_node_t *parse_sequence(pattern_parser_t *p, bool in_group)
{
    pattern_node_t *head = NULL, *tail = NULL;
    while (!terminator(p->cur) && !punct(p->cur, ')')) {
        pattern_node_t *item = parse_element(p);
        if (!item) return NULL;
        if (tail) tail->next = item;
        else head = item;
        tail = item;
    }
    if (!in_group && punct(p->cur, ')')) {
        POST_ERROR("Unexpected ')' in pattern");
        return NULL;
    }
    return head;
}

pattern_node_t *Pattern_Parse(context_t *context, atom_t *first)
{
    if (!context || !context->heap) {
        POST_ERROR("Pattern parser requires a valid context and heap");
        return NULL;
    }
    // Promotion uses the existing number parsing, operator and punctuation
    // tables and does not allocate expanded repetitions.
    Atom_Promote_List(first);
    pattern_parser_t p = { .ctx = context, .cur = first, .depth = 0 };
    pattern_node_t *root = new_node(&p, PATTERN_GROUP);
    if (!root) return NULL;
    if (terminator(p.cur)) return root;
    root->child = parse_sequence(&p, false);
    if (!root->child) return NULL;
    if (!terminator(p.cur)) {
        POST_ERROR("Unexpected token after pattern");
        return NULL;
    }
    return root;
}
