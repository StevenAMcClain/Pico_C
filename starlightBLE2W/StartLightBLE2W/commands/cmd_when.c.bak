// File: cmd_when.c

#include "common.h"
#include "cmd_when.h"

#include <string.h>

#include "balloc.h"
#include "command.h"
#include "error.h"
#include "evaluator.h"
#include "parser.h"

#define WHEN_PREDICATE_FLAGS \
    ATOM_CLONE_ALLOW_VARIABLES

#define WHEN_ACTION_FLAGS \
    (ATOM_CLONE_ALLOW_VARIABLES | \
     ATOM_CLONE_ALLOW_COMMANDS | \
     ATOM_CLONE_ALLOW_ASSIGNMENTS)


#define WHEN_ARENA_SIZE 4096u

typedef union
{
    max_align_t alignment;
    uint8_t bytes[WHEN_ARENA_SIZE];
} when_arena_storage_t;

typedef struct
{
    when_arena_storage_t storage;
    size_t used;
} when_arena_t;

PRIVATE when_arena_t* when_arenas = NULL;

PRIVATE bool when_arena_used[MAX_WHEN_REGISTRATIONS];

PRIVATE bool when_arenas_initialized = false;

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

    when_arena_t* arena;

} when_entry_t;


PRIVATE when_entry_t entries[MAX_WHEN_REGISTRATIONS];
PRIVATE when_id_t next_id = 1;
PRIVATE bool initialized = false;


// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

PRIVATE bool When_Arena_Initialize(void)
{
    // Already initialized.
    //
    if (when_arenas_initialized)
    {
        return true;
    }

    if (!PSRAM_Balloc)
    {
        return POST_ERROR(
            "WHEN: PSRAM allocator unavailable"
        );
    }

    // Allocate the entire arena pool once.
    //
    size_t size =
        sizeof(when_arena_t) *
        MAX_WHEN_REGISTRATIONS;

    when_arena_t* pool =
        Balloc(PSRAM_Balloc, size);

    if (!pool)
    {
        return POST_ERROR(
            "WHEN: unable to allocate arena pool"
        );
    }

    // Initialize every arena.
    //
    memset(pool, 0, size);

    // Mark every arena available.
    //
    memset(
        when_arena_used,
        0,
        sizeof(when_arena_used)
    );

    // Publish the pool only after initialization.
    //
    when_arenas = pool;
    when_arenas_initialized = true;

    return true;
}

PRIVATE when_arena_t* When_Arena_Acquire(void)
{
    if (!when_arenas_initialized || !when_arenas)
    {
        return NULL;
    }

    for (size_t i = 0;
         i < MAX_WHEN_REGISTRATIONS;
         ++i)
    {
        if (!when_arena_used[i])
        {
            when_arena_used[i] = true;

            when_arena_t* arena = &when_arenas[i];

            arena->used = 0;

            return arena;
        }
    }

    return NULL;
}

PRIVATE void When_Arena_Release(when_arena_t* arena)
{
    if (!when_arenas_initialized ||
        !when_arenas ||
        !arena)
    {
        return;
    }

    for (size_t i = 0;
         i < MAX_WHEN_REGISTRATIONS;
         ++i)
    {
        if (&when_arenas[i] == arena)
        {
            arena->used = 0;
            when_arena_used[i] = false;
            return;
        }
    }

    POST_ERROR("WHEN: invalid arena release");
}


PRIVATE void* when_arena_alloc(
    void* user,
    size_t size
)
{
    when_arena_t* arena = user;

    if (!arena || !size)
        return NULL;

    const size_t align = _Alignof(max_align_t);

    if (arena->used > SIZE_MAX - (align - 1))
        return NULL;

    size_t offset =
        (arena->used + align - 1) &
        ~(align - 1);

    if (offset > WHEN_ARENA_SIZE)
        return NULL;

    if (size > WHEN_ARENA_SIZE - offset)
        return NULL;

    void* result = arena->storage.bytes + offset;

    arena->used = offset + size;

    return result;
}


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
    if (!When_Arena_Initialize())
    {
        initialized = false;
        return;
    }

    memset(entries, 0, sizeof(entries));

    memset(
        when_arena_used,
        0,
        sizeof(when_arena_used)
    );

    for (size_t i = 0;
         i < MAX_WHEN_REGISTRATIONS;
         ++i)
    {
        when_arenas[i].used = 0;
    }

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
    if (id)
    {
        *id = 0;
    }

    if (!initialized)
    {
        return POST_ERROR("WHEN: not initialized");
    }

    if (!predicate || !action)
    {
        return POST_ERROR("WHEN: invalid predicate or action");
    }

    // Find an unused registration slot.
    //
    when_entry_t* entry = allocate_entry();

    if (!entry)
    {
        return POST_ERROR("WHEN: registration table full");
    }

    // Acquire a private arena for this registration.
    // The arena owns both ASTs and all cloned strings.
    //
    when_arena_t* arena = When_Arena_Acquire();

    if (!arena)
    {
        return POST_ERROR("WHEN: no persistent arena available");
    }

    // Configure the recursive clone engine.
    // Predicates may reference variables but cannot
    // execute commands or perform assignments.
    //
    atom_clone_context_t clone = {
        .alloc     = when_arena_alloc,
        .user      = arena,
        .flags     = ATOM_CLONE_ALLOW_VARIABLES,
        .nodes     = 0,
        .max_nodes = ATOM_CLONE_MAX_NODES,
        .max_depth = ATOM_CLONE_MAX_DEPTH
    };

    // Clone the predicate.
    //
    atom_t* predicate_copy =
        Atom_Clone_Tree(&clone, predicate);

    if (!predicate_copy)
    {
        When_Arena_Release(arena);
        return POST_ERROR("WHEN: unable to clone predicate");
    }

    // Actions may execute commands, reference variables,
    // and perform assignments.
    //
    clone.flags =
        ATOM_CLONE_ALLOW_VARIABLES |
        ATOM_CLONE_ALLOW_COMMANDS |
        ATOM_CLONE_ALLOW_ASSIGNMENTS;

    // Clone the action into the same arena.
    //
    atom_t* action_copy =
        Atom_Clone_Tree(&clone, action);

    if (!action_copy)
    {
        When_Arena_Release(arena);
        return POST_ERROR("WHEN: unable to clone action");
    }

    // Both ASTs are now persistent and independent
    // of the temporary parser heap.
    //
    // Assign the registration ID.
    //
    when_id_t new_id = next_id++;

    if (next_id == 0)
    {
        next_id = 1;
    }

    // Commit the registration.
    // active is set last so partially initialized
    // entries are never visible to the poller.
    //
    entry->id        = new_id;
    entry->predicate = predicate_copy;
    entry->action    = action_copy;
    entry->arena     = arena;

    entry->repeat    = repeat;
    entry->previous  = false;
    entry->fired     = false;

    entry->active    = true;

    if (id)
    {
        *id = new_id;
    }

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
        return POST_ERROR("WHEN: invalid parser arguments");
    }

    atom_t* tail = NULL;
    atom->data.call.args = NULL;

    when_mode_t mode = WHEN_MODE_ONCE;

    // -------------------------------------------// ---------------------------------------------------------
    // Optional mode keyword.
    // ---------------------------------------------------------

    if (parser->cur)
    {
        const char* word = NULL;

        if (parser->cur->type == ATOM_TYPE_WORD)
        {
            word = parser->cur->data.word;
        }
        else if (parser->cur->type == ATOM_TYPE_SYMBOL)
        {
            word = parser->cur->data.symbol;
        }

        if (word)
        {
            if (strcmp(word, "REPEAT") == 0)
            {
                mode = WHEN_MODE_REPEAT;
                Parser_Next(parser);
            }
            else if (strcmp(word, "RESET") == 0)
            {
                mode = WHEN_MODE_RESET;
                Parser_Next(parser);
            }
            else if (strcmp(word, "CANCEL") == 0)
            {
                mode = WHEN_MODE_CANCEL;
                Parser_Next(parser);
            }
        }
    }

    // ---------------------------------------------------------
    // Store mode as the first internal argument.
    // ---------------------------------------------------------

    atom_t* mode_atom =
        new_mode_atom(parser->context, mode);

    if (!mode_atom)
    {
        return POST_ERROR("WHEN: out of atoms");
    }

    if (!append_arg(parser, atom, &tail, mode_atom))
    {
        return POST_ERROR("WHEN: cannot append mode");
    }

    // ---------------------------------------------------------
    // RESET and CANCEL require one ID expression.
    // ---------------------------------------------------------

    if (mode == WHEN_MODE_RESET ||
        mode == WHEN_MODE_CANCEL)
    {
        atom_t* id_expr =
            Parser_Parse_Expression(parser, 0);

        if (!id_expr)
        {
            return POST_ERROR(
                "WHEN %s requires an ID",
                mode == WHEN_MODE_RESET
                    ? "RESET"
                    : "CANCEL"
            );
        }

        if (!append_arg(parser, atom, &tail, id_expr))
        {
            return POST_ERROR("WHEN: cannot append ID");
        }

        return true;
    }

    // ---------------------------------------------------------
    // Parse predicate.
    //
    // Syntax:
    //
    // WHEN <predicate> : <action>
    // ---------------------------------------------------------

    atom_t* predicate =
        Parser_Parse_Expression(parser, 0);

    if (!predicate)
    {
        return POST_ERROR("WHEN: predicate required");
    }

    // ---------------------------------------------------------
    // Require ':' separator.
    // ---------------------------------------------------------

    if (!parser->cur ||
        parser->cur->type != ATOM_TYPE_PUNCT ||
        parser->cur->data.word[0] != ':')
    {
        return POST_ERROR(
            "WHEN: expected ':' between predicate and action"
        );
    }

    // Consume ':'.
    //
    Parser_Next(parser);

    // ---------------------------------------------------------
    // Parse action.
    // ---------------------------------------------------------

    atom_t* action =
        Parser_Parse_Expression(parser, 0);

    if (!action)
    {
        return POST_ERROR("WHEN: action required");
    }

    // ---------------------------------------------------------
    // Append predicate and action.
    // ---------------------------------------------------------

    if (!append_arg(parser, atom, &tail, predicate))
    {
        return POST_ERROR("WHEN: cannot append predicate");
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

printf(
    "WHEN id=%lu valid=%d current=%d previous=%d\n",
    (unsigned long)entry->id,
    valid,
    current,
    entry->previous
);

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
