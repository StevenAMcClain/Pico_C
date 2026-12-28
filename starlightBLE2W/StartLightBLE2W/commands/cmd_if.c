// File: cmd_if.c

#include "common.h"
#include "cmd_if.h"

#include "evaluator.h"

PUBLIC const atom_t* do_if_command(
    context_t* context,
    const command_t* cmd,
    size_t argc,
    const atom_t** argv)
{
    UNUSED(cmd);

    if (!context || !argv || (argc != 2 && argc != 3) || !argv[0] || !argv[1])
    {
        return Result_Error(context, "IF requires a predicate and two or three expressions");
    }

    const atom_t* predicate = Eval_Expression(context, argv[0]);
    if (!predicate)
    {
        return NULL;
    }

    uint32_t is_true = 0;
    if (!Atom_To_Bool(predicate, &is_true))
    {
        return Result_Error(context, "IF predicate must evaluate to a boolean");
    }

    if (is_true)
    {
        return Eval_Expression(context, argv[1]);
    }

    if (argc == 3)
    {
        if (!argv[2])
        {
            return Result_Error(context, "IF false expression is missing");
        }
        return Eval_Expression(context, argv[2]);
    }

    return Result_Null(context);
}

// End of file: cmd_if.c
