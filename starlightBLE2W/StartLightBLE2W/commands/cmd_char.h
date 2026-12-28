// File: cmd_char.h

#ifndef CMD_CHAR_H
#define CMD_CHAR_H

#include "command.h"

#define SIG_CHAR_STR  "CHAR <integer 0..255>\n"
#define HELP_CHAR_STR "CHAR <integer 0..255> - Return the integer formatted as a character.\n"

extern CMD_COOKED_PROTO(do_char_command);

#endif // CMD_CHAR_H

// End of file: cmd_char.h
