// File: cmd_char.c

#include "common.h"
#include "cmd_char.h"

PUBLIC const atom_t* do_char_command(context_t* context,
                                     const command_t* cmd,
                                     size_t argc,
                                     const atom_t* argv)
{
    UNUSED(cmd);

    if (argc == 0) { return NULL; }
    if (argc != 1) { return Result_Error(context, "CHAR takes exactly 1 argument!"); }

    uint32_t value = 0;
    if (!Atom_To_U32(argv, &value) || value > UINT8_MAX)
    {
        return Result_Error(context, "CHAR requires an integer in the range 0..255!");
    }

    atom_t* result = Atom_New(context);
    if (!result) { return NULL; }

    Atom_Shallow_Copy(result, argv);
    result->flags |= ATOM_FLAG_IS_CHARACTER;

    return result;
}

// End file: cmd_char.c
