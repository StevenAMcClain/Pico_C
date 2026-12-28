// File: cmd_hex.c

#include "common.h"
#include "cmd_hex.h"


//==========================================================================================================================
//
PUBLIC const atom_t* do_hex_command(context_t* context, const command_t* cmd, size_t argc, const atom_t* argv)
{
    UNUSED(cmd);

    if (!argc) { return NULL; }

    if (argc > 1) { return Result_Error(context, "HEX only takes 1 argument!"); }

    if (Atom_Is_Integer(argv))
    {
        atom_t* val = Atom_New(context);

        Atom_Shallow_Copy(val, argv);

        val->flags |= ATOM_FLAG_IS_HEXIDECIMAL;

        return val;
    }
    return Result_Error(context, "HEX only works on integers!");
} 


// End of file: cmd_hex.c
