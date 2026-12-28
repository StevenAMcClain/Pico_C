// File: cmd_help.c

#include "common.h"
#include "cmd_help.h"

#include "print.h"

//======================================================================================================================

PUBLIC const atom_t* do_help_command(context_t* context,
                                     const command_t* cmd,
                                     size_t argc,
                                     const atom_t* argv)
{
    UNUSED(cmd);
    UNUSED(argc);
    UNUSED(argv);

    static const char help_string[] =
        "ABLE help\n"
        "Commands:\n"
        "HELP - Display this help text.\n";

    return Result_CString(context, help_string);
}

// End of file: cmd_help.c
