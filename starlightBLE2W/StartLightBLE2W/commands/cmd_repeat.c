// File: cmd_repeat.c

#include "common.h"
#include "cmd_repeat.h"

#include <stdint.h>

#include "atom.h"
#include "balloc.h"
#include "error.h"
#include "evaluator.h"
#include "parser.h"



//==========================================================================================================================
// Helpers
//==========================================================================================================================

PRIVATE bool repeat_is_punct(const atom_t* atom, char ch)
{
    return atom &&
           atom->type == ATOM_TYPE_PUNCT &&
           atom->data.word[0] == ch;
}

//==========================================================================================================================
// Argument parser
//
// Syntax:
//
//     REPEAT <count> : <statement>; <statement>; ...
//
// The parser constructs two arguments:
//
//     argv[0] = count expression
//     argv[1] = ATOM_TYPE_LIST containing the statement ASTs
//
// The complete remainder of the line belongs to REPEAT.
//
//==========================================================================================================================

PUBLIC bool repeat_arg_parser(
    parser_t* parser,
    atom_t* atom,
    const command_t* cmd)
{
    UNUSED(cmd);

    if (!parser || !atom)
    {
        return POST_ERROR("REPEAT: invalid parser arguments");
    }

    atom->data.call.args = NULL;

    // Parse iteration count.

    if (!parser->cur)
    {
        return POST_ERROR("REPEAT: missing count");
    }

    atom_t* count = Parser_Parse_Expression(parser, 0);

    if (!count)
    {
        return false;
    }

    // Require ':' between count and body.

    if (!repeat_is_punct(parser->cur, ':'))
    {
        return POST_ERROR("REPEAT: expected ':' after count");
    }

    Parser_Next(parser);

    // Allocate the body list.

    atom_t* body = Atom_New(parser->context);

    if (!body)
    {
        return POST_ERROR("REPEAT: out of memory");
    }

    body->type = ATOM_TYPE_LIST;
    body->data.list.head = NULL;
    body->next = 0;

    // Link the two command arguments.

    count->next = PTR_RLINK(count, body);
    atom->data.call.args = count;

    atom_t* tail = NULL;
    size_t statement_count = 0;

    // Parse all remaining statements.

    while (parser->cur)
    {
        // Skip empty statements.

        if (repeat_is_punct(parser->cur, ';'))
        {
            Parser_Next(parser);
            continue;
        }

        // Each statement gets its own operator budget.

        parser->ops = 0;

        atom_t* statement =
            Parser_Parse_Expression(parser, 0);

        if (!statement)
        {
            return false;
        }

        statement->next = 0;

        // Append statement to body.

        if (tail)
        {
            tail->next = PTR_RLINK(tail, statement);
        }
        else
        {
            body->data.list.head = statement;
        }

        tail = statement;
        ++statement_count;

        // A statement must end at ';' or end of line.

        if (!parser->cur)
        {
            break;
        }

        if (!repeat_is_punct(parser->cur, ';'))
        {
            return POST_ERROR(
                "REPEAT: expected ';' between statements"
            );
        }

        Parser_Next(parser);
    }

    if (statement_count == 0)
    {
        return POST_ERROR("REPEAT: missing statement body");
    }

    return true;
}

//==========================================================================================================================
// REPEAT command
//
// argv[0] = count expression
// argv[1] = statement list
//
//==========================================================================================================================

PUBLIC const atom_t* do_repeat_command(
    context_t* context,
    const command_t* cmd,
    size_t argc,
    const atom_t** argv)
{
    UNUSED(cmd);

    if (!context || !argv || argc != 2)
    {
        return Result_Error(
            context,
            "REPEAT requires count and statement body"
        );
    }

    // Evaluate count exactly once.

    const atom_t* count_atom =
        Eval_Expression(context, argv[0]);

    if (!count_atom)
    {
        return NULL;
    }

    // Require an integer count.

    int64_t signed_count;

    if (!Atom_To_I64(count_atom, &signed_count))
    {
        return Result_Error(
            context,
            "REPEAT count must be an integer"
        );
    }

    if (signed_count < 0)
    {
        return Result_Error(
            context,
            "REPEAT count cannot be negative"
        );
    }

    if (signed_count > REPEAT_MAX_COUNT)
    {
        return Result_Error(
            context,
            "REPEAT count exceeds maximum"
        );
    }

    uint32_t count = (uint32_t)signed_count;

    // Validate body.

    const atom_t* body = argv[1];

    if (!body ||
        body->type != ATOM_TYPE_LIST ||
        !body->data.list.head)
    {
        return Result_Error(
            context,
            "REPEAT requires a statement body"
        );
    }

    const atom_t* statements = body->data.list.head;
    const balloc_h arena = context->heap;

    for (uint32_t i = 0; i < count; ++i)    // Execute the complete body for every iteration.
    {
        itch_t itch;
        const bool marked = Itch_Mark(arena, &itch);
        const atom_t* result = Eval_Expr_List(context, statements);

        if (!result) { return NULL; }

        if (marked && !Itch_Scratch(&itch))
        {
            return Result_Error(context, "REPEAT: arena cleared by body");
        }
    }

    return Result_Bool(context, true);
}

// End of file: cmd_repeat.c