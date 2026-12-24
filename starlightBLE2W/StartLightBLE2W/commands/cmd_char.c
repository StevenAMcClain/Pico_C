// File: cmd_char.c

#include "common.h"
#include "cmd_char.h"

#include "atom.h"


//==========================================================================================================================
//
PUBLIC const atom_t* do_char_command(context_t* context, const command_t* cmd, size_t argc, const atom_t* argv)
{
    UNUSED(cmd);

    if (!argc) { return NULL; }

    if (argc > 1) { return Result_Error(context, "CHAR only takes 1 argument!"); }

    uint32_t val = 0;

    if (Atom_To_U32(argv, &val))
    {
        if (val <= 0xFF)
        {
            atom_t* val = Atom_New(context);

            Atom_Shallow_Copy(val, argv);

            val->flags |= ATOM_FLAG_IS_CHARACTER;

            return val;
        }
    }
    return Result_Error(context, "CHAR only works on integers!");
} 


// End of file: cmd_char.c
