// File: cmd_when.c

#include "common.h"
#include "cmd_when.h"

#include <string.h>

#include "balloc.h"
#include "command.h"
#include "error.h"
#include "evaluator.h"
#include "parser.h"

// -----------------------------------------------------------------------------
// Internal representation
// -----------------------------------------------------------------------------

typedef enum
{
    WHEN_MODE_ONCE = 0,
    WHEN_MODE_REPEAT,
    WHEN_MODE_RESET,
    WHEN_MODE_CANCEL

} when_mode_t;


typedef struct
{
    bool active;
    bool fired;
    bool repeat;
    bool previous;

    when_id_t id;

    atom_t* predicate;
    atom_t* action;


} when_entry_t;


PRIVATE when_entry_t entries[MAX_WHEN_REGISTRATIONS];
PRIVATE when_id_t next_id = 1;
PRIVATE bool initialized = false;


// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

PRIVATE when_entry_t* find_entry(when_id_t id)
{
    if (!id) { return NULL; }

    for (size_t i = 0; i < ARRAY_SIZE(entries); ++i)
    {
        if (entries[i].active && entries[i].id == id)
        {
            return &entries[i];
        }
    }

    return NULL;
}


PRIVATE when_entry_t* allocate_entry(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(entries); ++i)
    {
        if (!entries[i].active)
        {
            memset(&entries[i], 0, sizeof(entries[i]));
            return &entries[i];
        }
    }

    return NULL;
}


PRIVATE bool append_arg(
    parser_t* parser,
    atom_t* command,
    atom_t** tail,
    atom_t* arg)
{
    UNUSED(parser);

    if (!arg) { return false; }

    arg->next = 0;

    if (*tail)
    {
        (*tail)->next = PTR_RLINK(*tail, arg);
    }
    else
    {
        command->data.call.args = arg;
    }

    *tail = arg;

    return true;
}


PRIVATE atom_t* new_mode_atom(context_t* context, when_mode_t mode)
{
    atom_t* atom = Atom_New(context);

    if (!atom) { return NULL; }

    atom->type = ATOM_TYPE_UINT;
    atom->data.ui = (uint32_t)mode;

    return atom;
}


PRIVATE bool get_mode(const atom_t* atom, when_mode_t* mode)
{
    if (!atom || !mode || atom->type != ATOM_TYPE_UINT)
    {
        return false;
    }

    if (atom->data.ui > WHEN_MODE_CANCEL)
    {
        return false;
    }

    *mode = (when_mode_t)atom->data.ui;
    return true;
}


// -----------------------------------------------------------------------------
// Initialization
// -----------------------------------------------------------------------------

PUBLIC void When_Initialize(void)
{
    memset(entries, 0, sizeof(entries));

    next_id = 1;
    initialized = true;
}


// -----------------------------------------------------------------------------
// Registration
// -----------------------------------------------------------------------------

PUBLIC bool When_Register(
    const atom_t* predicate,
    const atom_t* action,
    bool repeat,
    when_id_t* id)
{
    if (!initialized)
    {
        return false;
    }

    if (!predicate || !action || !PSRAM_Balloc)
    {
        return false;
    }

    when_entry_t* entry = allocate_entry();

    if (!entry)
    {
        return false;
    }

    atom_t* predicate_copy = Atom_Clone_Persistent(predicate);

    if (!predicate_copy)
    {
        return false;
    }

    atom_t* action_copy = Atom_Clone_Persistent(action);

    if (!action_copy)
    {
        // Persistent allocator does not support individual frees.
        // The unused predicate copy remains allocated.
        return false;
    }

    entry->id = next_id++;

    if (next_id == 0) { next_id = 1; }

    entry->predicate = predicate_copy;
    entry->action = action_copy;
    entry->repeat = repeat;
    entry->previous = false;
    entry->active = true;

    if (id) { *id = entry->id; }

    return true;
}


// -----------------------------------------------------------------------------
// Reset / cancel
// -----------------------------------------------------------------------------

PUBLIC bool When_Reset(when_id_t id)
{
    when_entry_t* entry = find_entry(id);

    if (!entry) { return false; }

    entry->previous = false;
    entry->fired = false;

    return true;
}


PUBLIC bool When_Cancel(when_id_t id)
{
    when_entry_t* entry = find_entry(id);

    if (!entry) { return false; }

    // Persistent AST storage is owned by PSRAM_Balloc.
    // Individual AST allocations cannot be freed here.
    memset(entry, 0, sizeof(*entry));

    return true;
}


PUBLIC size_t When_Count(void)
{
    size_t count = 0;

    for (size_t i = 0; i < ARRAY_SIZE(entries); ++i)
    {
        if (entries[i].active) { ++count; }
    }

    return count;
}


// -----------------------------------------------------------------------------
// Custom WHEN argument parser
//
// Syntax:
//
//   WHEN predicate action
//   WHEN REPEAT predicate action
//   WHEN RESET id
//   WHEN CANCEL id
//
// The first argument is an internal mode atom. The remaining arguments are
// ordinary parsed ABLE expressions.
// -----------------------------------------------------------------------------

PUBLIC bool when_arg_parser(
    parser_t* parser,
    atom_t* atom,
    const command_t* cmd)
{
    UNUSED(cmd);

    if (!parser || !atom)
    {
        return POST_ERROR("Invalid WHEN parser arguments");
    }

    atom_t* tail = NULL;

    atom->data.call.args = NULL;

    when_mode_t mode = WHEN_MODE_ONCE;

    // Optional mode keyword.
    //
    if (parser->cur && parser->cur->type == ATOM_TYPE_SYMBOL)
    {
        const char* symbol = parser->cur->data.symbol;

        if (symbol && strcmp(symbol, "REPEAT") == 0)
        {
            mode = WHEN_MODE_REPEAT;
            Parser_Next(parser);
        }
        else if (symbol && strcmp(symbol, "RESET") == 0)
        {
            mode = WHEN_MODE_RESET;
            Parser_Next(parser);
        }
        else if (symbol && strcmp(symbol, "CANCEL") == 0)
        {
            mode = WHEN_MODE_CANCEL;
            Parser_Next(parser);
        }
    }

    // Store the mode as the first internal argument.
    //
    atom_t* mode_atom = new_mode_atom(parser->context, mode);

    if (!mode_atom)
    {
        return POST_ERROR("WHEN: out of atoms");
    }

    if (!append_arg(parser, atom, &tail, mode_atom))
    {
        return POST_ERROR("WHEN: cannot append mode");
    }

    // RESET and CANCEL each take one ID expression.
    //
    if (mode == WHEN_MODE_RESET || mode == WHEN_MODE_CANCEL)
    {
        atom_t* id_expr = Parser_Parse_Expression(parser, 0);

        if (!id_expr)
        {
            return POST_ERROR("WHEN %s requires an ID",
                              mode == WHEN_MODE_RESET ? "RESET" : "CANCEL");
        }

        if (!append_arg(parser, atom, &tail, id_expr))
        {
            return POST_ERROR("WHEN: cannot append ID");
        }

        return true;
    }

    // Normal and REPEAT forms take a predicate and an action.
    //
    atom_t* predicate = Parser_Parse_Expression(parser, 0);

    if (!predicate)
    {
        return POST_ERROR("WHEN requires a predicate");
    }

    if (!append_arg(parser, atom, &tail, predicate))
    {
        return POST_ERROR("WHEN: cannot append predicate");
    }

    atom_t* action = Parser_Parse_Expression(parser, 0);

    if (!action)
    {
        return POST_ERROR("WHEN requires an action");
    }

    if (!append_arg(parser, atom, &tail, action))
    {
        return POST_ERROR("WHEN: cannot append action");
    }

    return true;
}


// -----------------------------------------------------------------------------
// Raw command handler
// -----------------------------------------------------------------------------

PUBLIC const atom_t* do_when_command(context_t* context, const command_t* cmd, size_t argc, const atom_t** argv)
{
    UNUSED(cmd);

    if (!argc || !argv || !argv[0])
    {
        return POST_ERROR("WHEN: invalid arguments");
    }

    when_mode_t mode;

    if (!get_mode(argv[0], &mode))
    {
        return POST_ERROR("WHEN: invalid mode");
    }

    // RESET
    //
    if (mode == WHEN_MODE_RESET)
    {
        uint32_t id;

        if (argc != 2 || !Atom_To_U32(argv[1], &id))
        {
            return POST_ERROR("WHEN RESET requires a numeric ID");
        }

        if (!When_Reset(id))
        {
            return POST_ERROR("WHEN: registration %lu not found",
                              (unsigned long)id);
        }

        return Result_Bool(context, true);
    }

    // CANCEL
    //
    if (mode == WHEN_MODE_CANCEL)
    {
        uint32_t id;

        if (argc != 2 || !Atom_To_U32(argv[1], &id))
        {
            return POST_ERROR("WHEN CANCEL requires a numeric ID");
        }

        if (!When_Cancel(id))
        {
            return POST_ERROR("WHEN: registration %lu not found",
                              (unsigned long)id);
        }

        return Result_Bool(context, true);
    }

    // Register a new condition.
    //
    if (argc != 3 || !argv[1] || !argv[2])
    {
        return POST_ERROR("WHEN requires predicate and action");
    }

    when_id_t id;

    if (!When_Register(
            argv[1],
            argv[2],
            mode == WHEN_MODE_REPEAT,
            &id))
    {
        return POST_ERROR("WHEN: unable to register condition");
    }

    return Result_UInt(context, id);
}


// -----------------------------------------------------------------------------
// Polling
//
// Call this periodically from the shell loop.
//
// A condition fires only on a false-to-true transition.
// REPEAT registrations can fire again after becoming false.
// -----------------------------------------------------------------------------

PUBLIC void When_Poll(context_t* context)
{
    if (!initialized || !context || !context->heap)
    {
        return;
    }

    for (size_t i = 0; i < ARRAY_SIZE(entries); ++i)
    {
        when_entry_t* entry = &entries[i];

        if (!entry->active ||
            !entry->predicate ||
            (!entry->repeat && entry->fired))
        {
            continue;
        }

        // Evaluate the predicate using the scratch heap.
        //
        Balloc_Clear(context->heap);

        const atom_t* result =
            Eval_Expression(context, entry->predicate);

        uint32_t value = 0;

        bool valid = result && Atom_To_Bool(result, &value);
        bool current = valid && (value != 0);

        if (!valid)
        {
            Balloc_Clear(context->heap);
            continue;
        }

        // Detect false-to-true transition.
        //
        bool rising_edge = current && !entry->previous;

        entry->previous = current;

        if (rising_edge)
        {
            // Execute the stored action.
            //
            const atom_t* action_result =
                Eval_Expression(context, entry->action);

            UNUSED(action_result);

            // One-shot: retain registration, but don't execute again
            // until explicitly reset.
            //
            if (!entry->repeat)
            {
                entry->fired = true;
            }
        }

        Balloc_Clear(context->heap);
    }
}

// PUBLIC void When_Poll(context_t* context)
// {
//     if (!initialized || !context || !context->heap)
//     {
//         return;
//     }

//     for (size_t i = 0; i < ARRAY_SIZE(entries); ++i)
//     {
//         when_entry_t* entry = &entries[i];

//         if (!entry->active || !entry->predicate)
//         {
//             continue;
//         }

//         // Each evaluation uses the supplied scratch heap.
//         //
//         Balloc_Clear(context->heap);

//         const atom_t* result =
//             Eval_Expression(context, entry->predicate);

//         uint32_t value = 0;

//         bool valid = result && Atom_To_Bool(result, &value);

//         bool current = valid && (value != 0);

//         if (!valid)
//         {
//             Balloc_Clear(context->heap);
//             continue;
//         }

//         bool rising_edge = current && !entry->previous;

//         entry->previous = current;

//         if (rising_edge)
//         {
//             const atom_t* action_result =
//                 Eval_Expression(context, entry->action);

//             UNUSED(action_result);

//             if (!entry->repeat)
//             {
//                 // One-shot registration.
//                 //
//                 entry->active = false;
//             }
//         }

//         Balloc_Clear(context->heap);
//     }
// }


// End of file: cmd_when.c
