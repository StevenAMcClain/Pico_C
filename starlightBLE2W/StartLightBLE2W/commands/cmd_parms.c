// File: cmd_parms.c

#include "common.h"
#include "cmd_parms.h"

#include <string.h>

#include "print.h"

//======================================================================================================================

PUBLIC const atom_t* do_parms_command(context_t* context,
                                      const command_t* cmd,
                                      size_t argc,
                                      const atom_t** argv)
{
    UNUSED(cmd);

    if (context == NULL || context->heap == NULL)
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

    BUFF_WRITER_WRITE(&msgp, &len, "PARMS: %zu\n", argc);

    for (size_t i = 0; i < argc && len > 1; ++i)
    {
        BUFF_WRITER_WRITE(&msgp, &len, "arg[%zu]\n", i);

        if (argv == NULL || argv[i] == NULL)
        {
            BUFF_WRITER_WRITE(&msgp, &len, "<null>\n");
            continue;
        }

        Dump_Expr(argv[i], &msgp, &len);
    }

    const size_t result_len = strlen(msg) + 1; // Include the terminating NUL.
    Balloc_Release(context->heap);

    if (result_len <= 1)
    {
        return NULL;
    }

    // Reclaim the same arena space as a persistent result string.
    Balloc(context->heap, result_len);

    DBG(0, DEBUG_COMMAND, "%s\n", msg);
    return Result_CString(context, msg);
}

// End of file: cmd_parms.c
