// File: cmd_misc.c

#include "common.h"
#include "cmd_table.h"

#include "cmd_bin.h"
#include "cmd_char.h"
#include "cmd_help.h"
#include "cmd_hex.h"
#include "cmd_if.h"
#include "cmd_list.h"
#include "cmd_print.h"
#include "cmd_parms.h"
#include "cmd_palette.h"
#include "cmd_repeat.h"
#include "cmd_return.h"
#include "cmd_srvs.h"
#include "cmd_test.h"
#include "cmd_type.h"
#include "cmd_watch.h"
#include "cmd_when.h"


PUBLIC CMD_COOKED_PROTO(do_check_command);
#define SIG_CHECK_STR "CHECK"
#define HELP_CHECK_STR "CHECK"

PUBLIC CMD_COOKED_PROTO(do_config_command);
#define SIG_CONFIG_STR "CONFIG"
#define HELP_CONFIG_STR "CONFIG"

PUBLIC CMD_COOKED_PROTO(do_load_command);
#define SIG_LOAD_STR "LOAD"
#define HELP_LOAD_STR "LOAD"

// num_params == 0 passes params == NULL. Every command function must guard for this.

PRIVATE command_t cmd_list[] = 
{ 
    {"BIN",    ALT(CMD_CODE_BIN   ), 1,  1, NIL, NIL,              false, do_bin_command,     NIL,                      NIL, SIG_BIN_STR,    HELP_BIN_STR},
    {"CHAR",   ALT(CMD_CODE_CHAR  ), 1,  1, NIL, NIL,              false, do_char_command,    NIL,                      NIL, SIG_CHAR_STR,    HELP_CHAR_STR},
    {"CHECK",  ALT(CMD_CODE_CHECK ), 0,  0, NIL, NIL,              false, do_check_command,   NIL,                      NIL, SIG_CHECK_STR,  HELP_CHECK_STR},
    {"CONFIG", ALT(CMD_CODE_CONFIG), 1,  1, NIL, NIL,              false, do_config_command,  NIL,                      NIL, SIG_CONFIG_STR, HELP_CONFIG_STR},
   // {"DEFINED", ALT(CMD_CODE_DEFINED), 1, 1, defined_arg_parser, NIL, true, NIL, defined_raw_command, NIL, SIG_DEFINED_STR, HELP_DEFINED_STR}, 
    {"HELP",   ALT(CMD_CODE_HELP  ), 0,  1, NIL, NIL,              false, do_help_command,    NIL,                      NIL, SIG_HELP_STR,   HELP_HELP_STR},
    {"HEX",    ALT(CMD_CODE_HEX   ), 1,  1, NIL, NIL,              false, do_hex_command,     NIL,                      NIL, SIG_HEX_STR,    HELP_HEX_STR},
    {"IF",     ALT(CMD_CODE_IF    ), 2,  3, NIL, NIL,               true,                     NIL, do_if_command,       NIL, SIG_IF_STR,     HELP_IF_STR},
    {"LIST",   ALT(CMD_CODE_LIST  ), 0,  3, NIL, NIL,              false, do_list_command,    NIL,                      NIL, SIG_LIST_STR,   HELP_LIST_STR},
    {"LOAD",   ALT(CMD_CODE_LOAD  ), 1,  1, NIL, NIL,              false, do_load_command,    NIL,                      NIL, SIG_LOAD_STR,   HELP_LOAD_STR},
    {"PARMS",  ALT(CMD_CODE_PARMS ), 0, 10, NIL, NIL,               true,                     NIL, do_parms_command,    NIL, SIG_PARMS_STR,  HELP_PARMS_STR},
    {"PAL",    ALT(CMD_CODE_PAL   ), 0,  0, NIL, palette_keywords, false, do_palette_command, NIL,                      NIL, SIG_PALETTE_STR,  HELP_PALETTE_STR},
    {"PRINT",  ALT(CMD_CODE_PRINT ), 0, 10, NIL, NIL,              false, do_print_command,   NIL,                      NIL, SIG_PRINT_STR,  HELP_PRINT_STR},
    {
        .name        = "REPEAT",
        .min_arity   = 2,
        .max_arity   = 2,
        .arg_parser  = repeat_arg_parser,
        .arg_mode    = COMMAND_ARGS_RAW,
        .raw_func    = do_repeat_command,
        .signature   = SIG_REPEAT_STR,
        .help        = HELP_REPEAT_STR,
    },
    {"RETURN", ALT(CMD_CODE_RETURN), 0, 10, NIL, NIL,              false, do_return_command,  NIL,                      NIL, SIG_RETURN_STR, HELP_RETURN_STR},
    {"SRVS",   ALT(CMD_CODE_SRVS  ), 1, 10, NIL, NIL,               true,                     NIL, do_srvs_command,     NIL, SIG_SRVS_STR,   HELP_SRVS_STR},
    {"TEST",   ALT(CMD_CODE_TEST  ), 1,  2, NIL, NIL,               true,                     NIL, do_test_command,     NIL, SIG_TEST_STR,   HELP_TEST_STR},
    {"TYPE",   ALT(CMD_CODE_TYPE  ), 1,  1, NIL, NIL,              false, do_type_command,    NIL,                      NIL, SIG_TYPE_STR,   HELP_TEST_STR},
    {"WATCH",  ALT(CMD_CODE_WATCH ), 0,  2, NIL, NIL,               true,                     NIL, do_watch_command,    NIL, SIG_WATCH_STR,  HELP_WATCH_STR},
    {"WHEN",   ALT(CMD_CODE_WHEN  ), 1, COMMAND_ARITY_VARIADIC, when_arg_parser, NIL, true, NIL, do_when_command, NIL, SIG_WHEN_STR, HELP_WHEN_STR},


};


PUBLIC command_array_t Command_Table = { ARRAY_SIZE(cmd_list), cmd_list };


// End of file: command_table.c
