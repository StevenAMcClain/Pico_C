// File: cmd_return.c

#include "common.h"
#include "cmd_return.h"

PUBLIC const atom_t* do_return_command(
    context_t* context,
    const command_t* cmd,
    size_t argc,
    const atom_t* argv)
{
    UNUSED(cmd);

    if (argc > 1)
    {
        return Result_Error(context, "RETURN accepts at most one expression");
    }

    // A missing expression is the command's empty return value.
    return argc ? argv : NULL;
}

// End of file: cmd_return.c
