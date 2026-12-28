// File: cmd_help.h

#ifndef CMD_HELP_H
#define CMD_HELP_H

#include "command.h"

#define SIG_HELP_STR  "HELP\n"
#define HELP_HELP_STR "HELP - Display help information.\n"

extern CMD_COOKED_PROTO(do_help_command);

#endif // CMD_HELP_H
