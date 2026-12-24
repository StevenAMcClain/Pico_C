// File: cmd_char.h

#ifndef CMD_CHAR_H
#define CMD_CHAR_H

#include "command.h"

#define SIG_CHAR_STR \
    "CHAR <expr>\n"

#define HELP_CHAR_STR \
    "CHAR...\n"

extern CMD_COOKED_PROTO(do_char_command);

#endif // CMD_CHAR_H

// End of file: cmd_char.h
