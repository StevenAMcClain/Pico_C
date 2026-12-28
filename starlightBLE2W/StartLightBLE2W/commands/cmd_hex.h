// File: cmd_hex.h

#ifndef CMD_HEX_H
#define CMD_HEX_H

#include "command.h"

#define SIG_HEX_STR  "HEX <integer>\n"
#define HELP_HEX_STR "HEX <integer> - Return the integer formatted in hexadecimal.\n"

extern CMD_COOKED_PROTO(do_hex_command);

#endif // CMD_HEX_H

// End of file: cmd_hex.h
