// File: cmd_palette.h

#ifndef CMD_PALETTE_H
#define CMD_PALETTE_H

#include "command.h"

extern const keyword_t palette_keywords[];

#define SIG_PALETTE_STR "LIST [ATTR | CMDS | VARS]"

#define HELP_PALETTE_STR \
    "LIST ATTR - Display list of Attr Servers.\n"\
    "LIST CMDS - Display list of commands.\n"\
    "LIST STAT - Display malloc heap stats.\n"\
    "LIST VARS - Display list of variables."

extern CMD_COOKED_PROTO(do_palette_command);

#endif // CMD_PALETTE_H

// End of file: cmd_palette.h
