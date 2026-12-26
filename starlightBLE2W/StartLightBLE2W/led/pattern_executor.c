// File: pattern_executor.c
#include "common.h"
#include "pattern_executor.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

#include "atom.h"
#include "context.h"
#include "error.h"
#include "balloc.h"
#include "pattern_lexer.h"
#include "variables.h"
#include <stdlib.h>
#include "pattern_parser.h"

#define PATTERN_DEFAULT_SCRATCH (32u * 1024u)

typedef struct {
    uint16_t *dst;
    size_t n;
} pattern_job_t;

typedef struct {
    bool mapped;
    size_t cursor;        // Absolute index when unmapped; ordinal when mapped.
    size_t length;        // Number of addresses in active stream.
    int64_t start;        // Absolute start of mapped stream.
    int64_t step;
} pattern_stream_t;

static size_t destination_index(const pattern_stream_t *s)
{
    if (!s->mapped) return s->cursor;
    // The range was clipped before creation, and cursor < length is required.
    return (size_t)(s->start + (int64_t)s->cursor * s->step);
}

static void consume(pattern_stream_t *s)
{
    if (s->cursor < s->length) ++s->cursor;
}

static bool emit_value(const pattern_node_t *node, pattern_stream_t *s,
                       pattern_job_t *job)
{
    if (s->cursor >= s->length) return true;
    if (node->kind == PATTERN_VALUE) {
        int64_t value;
        if (!Atom_To_I64(node->value, &value)) return false;
        if (value < 0 || value > UINT16_MAX)
            return POST_ERROR("Pattern value outside uint16_t range");
        job->dst[destination_index(s)] = (uint16_t)value;
    }
    consume(s);
    return true;
}

static int64_t normalize_bound(int64_t index, size_t n)
{
    if (index < 0) index += (int64_t)n;
    if (index < 0) return 0;
    if ((uint64_t)index >= n) return (int64_t)n - 1;
    return index;
}

static bool run_element(const pattern_node_t *node, pattern_stream_t *stream,
                        pattern_job_t *job);

static bool run_sequence(const pattern_node_t *first, pattern_stream_t *stream,
                         pattern_job_t *job)
{
    for (const pattern_node_t *p = first; p; p = p->next) {
        if (!run_element(p, stream, job)) return false;
    }
    return true;
}

static bool run_once(const pattern_node_t *node, pattern_stream_t *stream,
                     pattern_job_t *job)
{
    if (node->kind == PATTERN_GROUP)
        return run_sequence(node->child, stream, job);
    return emit_value(node, stream, job);
}

static bool run_normal(const pattern_node_t *node, pattern_stream_t *stream,
                       pattern_job_t *job)
{
    if (node->repetition == PATTERN_FILL) {
        while (stream->cursor < stream->length) {
            size_t old = stream->cursor;
            if (!run_once(node, stream, job)) return false;
            // An empty group, or an operation that constantly repositions to
            // the same cursor, must never lead to an infinite loop.
            if (stream->cursor <= old) break;
        }
        return true;
    }
    uint32_t count = node->repetition == PATTERN_REPEAT ? node->count : 1;
    for (uint32_t i = 0; i < count; ++i) {
        size_t old = stream->cursor;
        if (!run_once(node, stream, job)) return false;
        if (stream->cursor >= stream->length) break;
        // Same cursor: every further pass would repeat the same writes.
        if (stream->cursor == old) break;
    }
    return true;
}


static bool run_placed(const pattern_node_t *node, pattern_stream_t *parent,
                       pattern_job_t *job)
{
    // Nested placement inside an already mapped scope has no natural cursor
    // interpretation, so reject it rather than silently changing coordinate
    // systems. Normal group nesting is fully supported.
    if (parent->mapped) return POST_ERROR("Nested indexed placement is unsupported");

    const pattern_slice_t *sl = &node->placement;
    if (!job->n) return true;
    int64_t step = sl->has_step ? sl->step : 1;
    int64_t start, stop;
    if (sl->single) {
        int64_t idx = sl->start;
        if (idx < 0) idx += (int64_t)job->n;
        // Unlike ranges, a single out-of-range index is a no-op and does
        // not reposition the outer cursor.
        if (idx < 0 || (uint64_t)idx >= job->n) return true;
        start = stop = idx;
        step = 1;
    } else {
        start = sl->has_start ? normalize_bound(sl->start, job->n)
                              : (step > 0 ? 0 : (int64_t)job->n - 1);
        stop  = sl->has_stop ? normalize_bound(sl->stop, job->n)
                             : (step > 0 ? (int64_t)job->n - 1 : 0);
    }
    if ((step > 0 && start > stop) || (step < 0 && start < stop)) return true;

    uint64_t distance = step > 0 ? (uint64_t)(stop - start)
                                 : (uint64_t)(start - stop);
    uint64_t stride = step > 0 ? (uint64_t)step : (uint64_t)(-step);
    size_t length = (size_t)(distance / stride + 1u);
    pattern_stream_t local = {
        .mapped = true, .cursor = 0, .length = length,
        .start = start, .step = step
    };

    // Placement treats the selected indices as a bounded destination stream.
    // Zero repetitions always suppress the operation, including scalar writes.
    if (node->repetition == PATTERN_REPEAT && node->count == 0) return true;
    // A scalar is broadcast across the stream. An unmodified group cycles
    // until full; '*N' limits the number of group iterations; '!' fills.
    if (node->kind == PATTERN_GROUP) {
        if (node->repetition == PATTERN_REPEAT) {
            for (uint32_t k = 0; k < node->count && local.cursor < length; ++k) {
                size_t old = local.cursor;
                if (!run_once(node, &local, job)) return false;
                if (local.cursor <= old) break;
            }
        } else {
            while (local.cursor < length) {
                size_t old = local.cursor;
                if (!run_once(node, &local, job)) return false;
                if (local.cursor <= old) break;
            }
        }
    } else {
        // An unmodified scalar fills the selected stream. An explicit
        // repetition count limits the number of selected positions consumed.
        size_t limit = (node->repetition == PATTERN_REPEAT &&
                        (size_t)node->count < length) ?
                       (size_t)node->count : length;
        while (local.cursor < limit) {
            if (!run_once(node, &local, job)) return false;
        }
    }

    // Last addressed destination index + 1, including reverse traversal.
    if (local.cursor) {
        size_t last = (size_t)(start + (int64_t)(local.cursor - 1) * step);
        parent->cursor = last + 1;
    }
    return true;
}

static bool run_element(const pattern_node_t *node, pattern_stream_t *stream,
                        pattern_job_t *job)
{
    if (node->placement.present) return run_placed(node, stream, job);
    return run_normal(node, stream, job);
}

// Default ABL adapter. The caller must serialize updates to the global
// variable registry with lookups if that registry is not thread-safe.
static bool abl_resolve(const char *name, int64_t *out, void *user)
{
    (void)user;
    variable_t *var = Var_Get(name);
    return var && Atom_To_I64(&var->atom, out);
}

// All parser and execution state lives in the caller's workspace.
bool Pattern_Execute_Workspace_Resolve(const char *pattern, uint16_t *dst,
                                       size_t n, void *workspace, size_t bytes,
                                       pattern_resolver_t resolver, void *user)
{
    if (n == 0) return true;
    if (!pattern || !dst || !workspace || bytes == 0)
        return POST_ERROR("Pattern_Execute: invalid argument");
    // if (n > INT64_MAX)
    //     return POST_ERROR("Pattern_Execute: array too large");

    balloc_h heap = Balloc_Init(workspace, bytes);
    if (!heap)
        return POST_ERROR("Pattern_Execute: invalid workspace");
    context_t context = { .heap = heap };
    atom_t *first = NULL;
    // Variable references are resolved during lexing, before any writes.
    if (!Pattern_Lex(&context, pattern, &first, resolver, user)) return false;
    pattern_node_t *tree = Pattern_Parse(&context, first);
    if (!tree) return false;

    pattern_job_t job = { .dst = dst, .n = n };
    pattern_stream_t stream = { .mapped = false, .cursor = 0,
                                .length = n, .start = 0, .step = 1 };
    return run_sequence(tree->child, &stream, &job);
}

bool Pattern_Execute_Workspace(const char *pattern, uint16_t *dst, size_t n,
                               void *workspace, size_t bytes)
{
    return Pattern_Execute_Workspace_Resolve(pattern, dst, n, workspace, bytes,
                                             abl_resolve, NULL);
}

bool Pattern_Execute_Resolve(const char *pattern, uint16_t *dst, size_t n,
                             pattern_resolver_t resolver, void *user)
{
    if (n == 0) return true;
    if (!pattern || !dst)
        return POST_ERROR("Pattern_Execute: null argument");
    // malloc/free ownership belongs to the call; no persistent static buffers.
    void *scratch = malloc(PATTERN_DEFAULT_SCRATCH);
    if (!scratch)
        return POST_ERROR("Pattern_Execute: out of scratch memory");
    bool ok = Pattern_Execute_Workspace_Resolve(pattern, dst, n,
                    scratch, PATTERN_DEFAULT_SCRATCH, resolver, user);
    free(scratch);
    return ok;
}

bool Pattern_Execute(const char *pattern, uint16_t *dst, size_t n)
{
    return Pattern_Execute_Resolve(pattern, dst, n, abl_resolve, NULL);
}
