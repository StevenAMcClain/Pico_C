// File: cmd_type.h

#ifndef CMD_TYPE_H
#define CMD_TYPE_H

#include "command.h"

#define SIG_TYPE_STR  "TYPE <expr>\n"
#define HELP_TYPE_STR "TYPE <expr> - Return the type name of the evaluated argument.\n"

extern CMD_COOKED_PROTO(do_type_command);

#endif // CMD_TYPE_H

// End of file: cmd_type.h
