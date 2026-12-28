// File: cmd_type.c

#include "common.h"
#include "cmd_type.h"


//==========================================================================================================================
//
PUBLIC const atom_t* do_type_command(context_t* context, const command_t* cmd, size_t argc, const atom_t* argv)
{
    UNUSED(cmd);

    if (argc > 1) { return Result_Error(context, "TYPE only takes 1 argument!"); }

    if (!argc) { return NULL; }

    return Result_CString(context, Atom_TypeString(argv));
}


// End of file: cmd_type.c
