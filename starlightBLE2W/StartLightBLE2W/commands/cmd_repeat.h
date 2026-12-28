// File: cmd_repeat.h

#ifndef CMD_REPEAT_H
#define CMD_REPEAT_H

#include "command.h"

#define REPEAT_MAX_COUNT 10000u

#define SIG_REPEAT_STR \
    "REPEAT <count> : <statement>; ... -> BOOL\n"

#define HELP_REPEAT_STR \
    "REPEAT <count> : <statement>; ... -> BOOL - " \
    "Execute statements <count> times.\n"

extern bool repeat_arg_parser(
    parser_t* parser,
    atom_t* atom,
    const command_t* cmd
);

extern CMD_RAW_PROTO(do_repeat_command);

#endif // CMD_REPEAT_H

// End of file: cmd_repeat.h