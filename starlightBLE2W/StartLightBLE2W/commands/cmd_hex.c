// File: cmd_hex.c

#include "common.h"
#include "cmd_hex.h"

PUBLIC const atom_t* do_hex_command(context_t* context,
                                   const command_t* cmd,
                                   size_t argc,
                                   const atom_t* argv)
{
    UNUSED(cmd);

    if (argc == 0) { return NULL; }
    if (argc != 1) { return Result_Error(context, "HEX takes exactly 1 argument!"); }

    if (!Atom_Is_Integer(argv))
    {
        return Result_Error(context, "HEX only works on integers!");
    }

    atom_t* result = Atom_New(context);
    if (!result) { return NULL; }

    Atom_Shallow_Copy(result, argv);
    result->flags |= ATOM_FLAG_IS_HEXIDECIMAL;

    return result;
}

// End file: cmd_hex.c
