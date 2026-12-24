// File: cmd_palette.c
//
// palette                      list all palettes
// palette <id>                 show one palette
// palette <id> <clause>...     clauses are applied left to right
//
//   new <count>                create or replace: <count> colors, one set, all black
//   free                       delete the palette
//   addset                     copy the current set and make the copy current
//   use <set>                  select the current set
//   fill <color>               fill the current set
//   pattern <color>...         repeat a color sequence over the current set
//   set <index> <color>        write one color (repeatable)
//   gradient <first> <last>    blend between the colors already at those two indices
//   get <index>                return one color
//
// Colors are 0x00RRGGBB.

#include "common.h"
#include "cmd_palette.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atom.h"
#include "command.h"
#include "error.h"
//#include "malloc_stats.h"
#include "print.h"
#include "variables.h"


#define PALETTE_MAX         16
#define PALETTE_SET_MAX     8
#define PALETTE_COLOR_MAX   256
#define PALETTE_PATTERN_MAX 32
#define COLOR_MASK          UINT32_C(0x00FFFFFF)


typedef enum
{
    PAL_NEW = 1,
    PAL_FREE,
    PAL_ADDSET,
    PAL_USE,
    PAL_FILL,
    PAL_PATTERN,
    PAL_SET,
    PAL_GRADIENT,
    PAL_GET,

} PALETTE_CODE;


typedef struct
{
    size_t    count;                        // colors per set, 0 = unused slot
    size_t    nsets;
    size_t    current;
    uint32_t* sets[PALETTE_SET_MAX];

} palette_t;


PRIVATE palette_t palettes[PALETTE_MAX];


// NULL-terminated: find_keyword() in parser.c relies on it.
//
PUBLIC const keyword_t palette_keywords[] =
{
    {"new",      PAL_NEW,      1, 1,                        0,         NULL, "Create a palette."},
    {"free",     PAL_FREE,     0, 0,                        0,         NULL, "Delete a palette."},
    {"addset",   PAL_ADDSET,   0, 0,                        0,         NULL, "Add a color set."},
    {"use",      PAL_USE,      1, 1,                        KW_REPEAT, NULL, "Select a color set."},
    {"fill",     PAL_FILL,     1, 1,                        KW_REPEAT, NULL, "Fill with one color."},
    {"pattern",  PAL_PATTERN,  1, COMMAND_ARITY_VARIADIC,   KW_REPEAT, NULL, "Repeat colors."},
    {"set",      PAL_SET,      2, 2,                        KW_REPEAT, NULL, "Write one color."},
    {"gradient", PAL_GRADIENT, 2, 2,                        KW_REPEAT, NULL, "Blend a range."},
    {"get",      PAL_GET,      1, 1,                        0,         NULL, "Read one color."},
    {NULL}
};


//---------------------------------------------------------------------------------------------------------------------------------------
// Atom helpers
//
PRIVATE bool atom_u32(const atom_t* a, uint32_t* out)
{
    if (Atom_To_U32(a, out)) { return true; }

    POST_ERROR("palette: expected a number");
    return false;
}


// Collect the values belonging to one keyword record.
//
PRIVATE bool clause_values(const atom_t* rec, uint32_t* vals, size_t max, size_t* n)
{
    *n = 0;

    for (const atom_t* a = rec->data.call.args; a; a = RLINK_NEXT(a))
    {
        if (*n >= max) { POST_ERROR("palette: too many values"); return false; }
        if (!atom_u32(a, &vals[*n])) { return false; }
        (*n)++;
    }

    return true;
}


//---------------------------------------------------------------------------------------------------------------------------------------
// Palette operations
//
PRIVATE void palette_free(palette_t* p)
{
    for (size_t s = 0; s < p->nsets; s++) { free(p->sets[s]); }
    memset(p, 0, sizeof *p);
}


PRIVATE bool palette_new(palette_t* p, size_t count)
{
    if (count < 1 || count > PALETTE_COLOR_MAX) { POST_ERROR("palette: count must be 1..%d", PALETTE_COLOR_MAX); return false; }

    uint32_t* colors = calloc(count, sizeof *colors);
    if (!colors) { POST_ERROR("palette: out of memory"); return false; }

    palette_free(p);            // only after the allocation succeeds

    p->count   = count;
    p->nsets   = 1;
    p->sets[0] = colors;

    return true;
}


PRIVATE bool palette_add_set(palette_t* p)
{
    if (p->nsets >= PALETTE_SET_MAX) { POST_ERROR("palette: no free color sets"); return false; }

    uint32_t* colors = malloc(p->count * sizeof *colors);
    if (!colors) { POST_ERROR("palette: out of memory"); return false; }

    memcpy(colors, p->sets[p->current], p->count * sizeof *colors);

    p->current          = p->nsets++;
    p->sets[p->current] = colors;

    return true;
}


PRIVATE bool check_index(const palette_t* p, uint32_t index)
{
    if (index < p->count) { return true; }

    POST_ERROR("palette: index %u out of range", (unsigned)index);
    return false;
}


PRIVATE void palette_gradient(uint32_t* c, uint32_t first, uint32_t last)
{
    uint32_t a = c[first];
    uint32_t b = c[last];
    uint32_t n = last - first;

    for (uint32_t i = 1; i < n; i++)
    {
        uint32_t out = 0;

        for (unsigned shift = 0; shift < 24; shift += 8)
        {
            uint32_t ca = (a >> shift) & 0xFF;
            uint32_t cb = (b >> shift) & 0xFF;

            out |= ((ca * (n - i) + cb * i + n / 2) / n) << shift;
        }

        c[first + i] = out;
    }
}

//---------------------------------------------------------------------------------------------------------------------------------------
// Listing. 'arg' points to one palette id, or is NULL for all.
//
PRIVATE const atom_t* do_Dump_Palettes(context_t* context, char** msgp, size_t* lenp, const char* glob, void* arg)
{
    UNUSED(glob);
    const uint32_t* only = arg;

    BUFF_WRITER_START(msgp, lenp);

    for (uint32_t id = 0; id < PALETTE_MAX; id++)
    {
        const palette_t* p = &palettes[id];

        if (!p->count || (only && *only != id)) { continue; }

        BUFF_WRITER_PRINTF("palette %u: %zu colors, set %zu of %zu\n",
                           (unsigned)id, p->count, p->current, p->nsets);

        if (only)
        {
            for (size_t i = 0; i < p->count; i++)
            {
                BUFF_WRITER_PRINTF("  [%3zu] 0x%06lX\n", i, (unsigned long)p->sets[p->current][i]);
            }
        }
    }

    BUFF_WRITER_END(msgp, lenp);

    return Result_CString(context, "do_Dump_Palettes");
}


//---------------------------------------------------------------------------------------------------------------------------------------
//
PUBLIC const atom_t* do_palette_command(context_t* context, const command_t* cmd, size_t argc, const atom_t* argv)
{
    UNUSED(cmd);

    if (!argc) { return Apply_Output(context, do_Dump_Palettes, "*", NULL); }

    uint32_t id;

    if (argv[0].type == ATOM_TYPE_KEYWORD) { POST_ERROR("palette: id required"); return NULL; }
    if (!atom_u32(&argv[0], &id))          { return NULL; }
    if (id >= PALETTE_MAX)                 { POST_ERROR("palette: id must be 0..%d", PALETTE_MAX - 1); return NULL; }

    palette_t* p = &palettes[id];

    if (argc == 1)
    {
        if (!p->count) { POST_ERROR("palette %u does not exist", (unsigned)id); return NULL; }
        return Apply_Output(context, do_Dump_Palettes, "*", &id);
    }

    atom_t* result = NULL;

    for (size_t i = 1; i < argc; i++)
    {
        const atom_t* rec = &argv[i];

        if (rec->type != ATOM_TYPE_KEYWORD) { POST_ERROR("palette: unexpected argument"); return NULL; }

        const keyword_t* kw = rec->data.call.keyword;
        uint32_t         v[PALETTE_PATTERN_MAX];
        size_t           n;

        if (!clause_values(rec, v, PALETTE_PATTERN_MAX, &n)) { return NULL; }

        if (kw->code == PAL_NEW)
        {
            if (!palette_new(p, v[0])) { return NULL; }
            continue;
        }

        if (!p->count) { POST_ERROR("palette %u does not exist", (unsigned)id); return NULL; }

        uint32_t* colors = p->sets[p->current];

        switch (kw->code)
        {
            case PAL_FREE:   { palette_free(p); break; }
            case PAL_ADDSET: { if (!palette_add_set(p)) { return NULL; } break; }

            case PAL_USE:
            {
                if (v[0] >= p->nsets) { POST_ERROR("palette: no set %u", (unsigned)v[0]); return NULL; }
                p->current = v[0];
                break;
            }
            case PAL_FILL:
            case PAL_PATTERN:
            {
                for (size_t j = 0; j < p->count; j++) { colors[j] = v[j % n] & COLOR_MASK; }
                break;
            }
            case PAL_SET:
            {
                if (!check_index(p, v[0])) { return NULL; }
                colors[v[0]] = v[1] & COLOR_MASK;
                break;
            }
            case PAL_GRADIENT:
            {
                if (!check_index(p, v[0]) || !check_index(p, v[1])) { return NULL; }
                if (v[0] >= v[1]) { POST_ERROR("palette: gradient needs first < last"); return NULL; }
                palette_gradient(colors, v[0], v[1]);
                break;
            }
            case PAL_GET:
            {
                if (!check_index(p, v[0])) { return NULL; }

                result = Atom_New(context);
                if (!result) { POST_ERROR("out of atoms"); return NULL; }

                result->type    = ATOM_TYPE_UINT;
                result->flags   = ATOM_FLAG_IS_HEXIDECIMAL;
                result->data.ui = colors[v[0]];
                break;
            }
            default: { POST_ERROR("palette: unknown clause"); return NULL; }
        }
    }

    return result ? result : Result_CString(context, "OK");
}


// End of file: cmd_palette.c
