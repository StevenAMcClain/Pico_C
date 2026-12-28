// File: cmd_when.h


#ifndef CMD_WHEN_H
#define CMD_WHEN_H

#include "command.h"

#define MAX_WHEN_REGISTRATIONS 32

typedef uint32_t when_id_t;

/* Initialize the WHEN registration table after PSRAM_Balloc is ready. */
extern void When_Initialize(void);

#define SIG_WHEN_STR \
    "WHEN [REPEAT] <predicate> : <action>\n" \
    "WHEN RESET <id>\n" \
    "WHEN CANCEL <id>\n"

#define HELP_WHEN_STR \
    "WHEN [REPEAT] <predicate> : <action> - Register an action when the predicate changes from false to true.\n" \
    "REPEAT registrations can fire again after the predicate becomes false.\n" \
    "WHEN RESET <id> - Rearm a registration.\n" \
    "WHEN CANCEL <id> - Remove a registration.\n"

extern bool when_arg_parser(parser_t* parser, atom_t* atom, const command_t* cmd);
extern CMD_RAW_PROTO(do_when_command);

/* Poll registrations using a dedicated scratch evaluation context. */
extern void When_Poll(context_t* context);

/* Rearm a registration so its next true state can trigger it. */
extern bool When_Reset(when_id_t id);

/* Cancel a registration and release its persistent AST arena. */
extern bool When_Cancel(when_id_t id);

/* Return the number of active registrations. */
extern size_t When_Count(void);

#endif // CMD_WHEN_H

// End of file: cmd_when.h
