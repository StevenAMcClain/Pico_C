// File: cmd_list.c

#include "common.h"
#include "cmd_list.h"

#include <stdio.h>
#include <string.h>

#include "ABLE_service.h"
#include "atom.h"
#include "command.h"
#include "error.h"
#include "malloc_stats.h"
#include "print.h"
#include "variables.h"


typedef enum
{
    LIST_OPTION_NONE = 0,
    LIST_OPTION_CMDS,
    LIST_OPTION_SRVS,
    LIST_OPTION_STATS,
    LIST_OPTION_VARS,

} LIST_OPTION_CODE;

//---------------------------------------------------------------------------------------------------------------------------------------
//
PRIVATE const atom_t* do_Dump_Srvs_List(context_t* context, char** msgp, size_t* len, const char* glob, void* arg)
{
    UNUSED(arg); UNUSED(glob);
    Dump_Srvs_List(msgp, len);
    return Result_CString(context, "do_Dump_Srvs_List");
}

PRIVATE const atom_t* do_Dump_Commands(context_t* context, char** msgp, size_t* len, const char* glob, void* arg)
{
    UNUSED(arg); UNUSED(glob);
    Dump_Commands(msgp, len, glob);
    return Result_CString(context, "do_Dump_Commands");
}

PRIVATE const atom_t* do_Dump_Stats(context_t* context, char** msgp, size_t* lenp, const char* glob, void* arg)
{
    UNUSED(arg); UNUSED(glob);
 
    // char* msgp = Balloc_Top(context->heap);
    // size_t len = Balloc_Left(context->heap);

    // char** buffp = &msgp;
    // size_t* buffsizep = &len;

    BUFF_WRITER_START(msgp, lenp);
    BUFF_WRITER_PRINTF("Heap Stats:\n");
    BUFF_WRITER_PRINTF("  Free: %zu bytes\n", heapstat_free());
    BUFF_WRITER_PRINTF("  Used: %zu bytes\n", heapstat_used());
    BUFF_WRITER_PRINTF("  Largest allocatable: %zu bytes\n", heapstat_largest());
    BUFF_WRITER_END(msgp, lenp);

    return Result_CString(context, "do_Dump_Stats");
}


PRIVATE const atom_t* do_Dump_Variables(context_t* context, char** msgp, size_t* len, const char* glob, void* arg)
{
    UNUSED(arg);
    Dump_Variables(msgp, len, glob);
    return Result_CString(context, "do_Dump_Variables");
}

////Lexer_Dump(lexer_h lh)
///list_all_uuids
///Heap_Dump


PRIVATE keyword_t keyword_list[] = 
{ 
    {"CMDS", LIST_OPTION_CMDS,  0, 1, 0, do_Dump_Commands, "List of commands."},
    {"ATTR", LIST_OPTION_SRVS,  0, 1, 0, do_Dump_Srvs_List, "List Attr Servers."},
    {"STAT", LIST_OPTION_STATS, 0, 1, 0, do_Dump_Stats, "List heap statistics."},
    {"VARS", LIST_OPTION_VARS,  0, 1, 0, do_Dump_Variables, "list of variables"},
};

PRIVATE const keyword_array_t list_keywords = { ARRAY_SIZE(keyword_list), keyword_list };


//---------------------------------------------------------------------------------------------------------------------------------------
//
PUBLIC const atom_t* do_list_command(context_t* context, const command_t* cmd, size_t argc, const atom_t* argv)
{
    UNUSED(cmd);

    if (argc > 2) { POST_ERROR("I only expect up to two args!"); return NULL; }

    if (argc)
    {
        keyword_t* keyword = Match_Argument_Key(&list_keywords, argv);

        if (keyword && keyword->data) 
        {
            const char* glob = "*";

            if (argc == 2)
            {
                Parse_Arg_String(argv + 1, &glob);
                if (glob) { DBG(0, DEBUG_COMMAND, "LIST GLOB IS '%s'\n", glob); }
            }
            return Apply_Output(context, keyword->data, glob, NULL); 
        }
    }
    return Result_CString(context, HELP_LIST_STR);
}


// End of file: cmd_list.c

// -----------------------------------------------------------------------------
// #include <hardware/sync.h>


// PUBLIC void Dump_Spins(const char* msg)
// {
//     int lock_num = spin_lock_claim_unused(false);

//     if (lock_num >= 0)
//     {
//         spin_lock_unclaim((uint)lock_num);
//     }

//     if (lock_num < 0)
//     {
//         printf("%s: No free spinlocks!\n", msg);
//     }
//     else
//     {
//         printf("%s: Available spinlock: %d\n", msg, lock_num);
//     }
// }


// PUBLIC void Dump_Spinlock_Claims(const char* msg)
// {
//     printf("\n%s\n", msg);

//     int claimed = 0;
//     int free_count = 0;

//     for (uint i = 0; i < NUM_SPIN_LOCKS; ++i)
//     {
//         if (spin_lock_is_claimed(i))
//         {
//             printf("Spinlock %2u: CLAIMED\n", i);
//             claimed++;
//         }
//         else
//         {
//             printf("Spinlock %2u: FREE\n", i);
//             free_count++;
//         }
//     }

//     printf("Claimed: %d, Free: %d\n", claimed, free_count);
// }

