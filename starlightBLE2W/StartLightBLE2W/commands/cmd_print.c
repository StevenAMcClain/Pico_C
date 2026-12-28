// File: cmd_print.c

#include "common.h"
#include "cmd_print.h"

#include <string.h>

#include "nus_service.h"
#include "print.h"

//======================================================================================================================

PUBLIC const atom_t* do_print_command(context_t* context,
                                      const command_t* cmd,
                                      size_t argc,
                                      const atom_t* argv)
{
    UNUSED(cmd);

    if (context == NULL || context->heap == NULL || argc == 0 || argv == NULL)
    {
        return NULL;
    }

    if (!Balloc_Reserve(context->heap))
    {
        return NULL;
    }

    char* msg = Balloc_Top(context->heap);
    char* msgp = msg;
    size_t len = Balloc_Left(context->heap);

    if (msg == NULL || len == 0)
    {
        Balloc_Release(context->heap);
        return NULL;
    }

    Print_Atom(argv, &msgp, &len, true);
    const size_t result_len = strlen(msg) + 1; // Include the terminating NUL.

    Balloc_Release(context->heap);

    if (result_len <= 1)
    {
        return NULL;
    }

    // Reclaim the arena space so the returned string remains allocated.
    Balloc(context->heap, result_len);

    DBG(0, DEBUG_COMMAND, "%s\n", msg);
    Post_Output(msg, result_len);

    return Result_CString(context, msg);
}

// End of file: cmd_print.c
