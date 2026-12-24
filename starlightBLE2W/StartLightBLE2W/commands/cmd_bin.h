// File: cmd_bin.h

#ifndef CMD_BIN_H
#define CMD_BIN_H

#include "command.h"

#define SIG_BIN_STR \
    "BIN <expr>\n"

#define HELP_BIN_STR \
    "BIN...\n"

extern CMD_COOKED_PROTO(do_bin_command);

#endif // CMD_BIN_H

// End of file: cmd_bin.h
