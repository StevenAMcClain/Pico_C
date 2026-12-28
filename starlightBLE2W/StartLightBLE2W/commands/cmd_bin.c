// File: cmd_bin.c

#include "common.h"
#include "cmd_bin.h"

PUBLIC const atom_t* do_bin_command(context_t* context,
                                    const command_t* cmd,
                                    size_t argc,
                                    const atom_t* argv)
{
    UNUSED(cmd);

    if (argc == 0) { return NULL; }
    if (argc != 1) { return Result_Error(context, "BIN takes exactly 1 argument!"); }

    if (!Atom_Is_Integer(argv))
    {
        return Result_Error(context, "BIN only works on integers!");
    }

    atom_t* result = Atom_New(context);
    if (!result) { return NULL; }

    Atom_Shallow_Copy(result, argv);
    result->flags |= ATOM_FLAG_IS_BINARY;

    return result;
}

// End file: cmd_bin.c
