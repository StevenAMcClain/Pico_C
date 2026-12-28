// File: cmd_when.h


#ifndef CMD_WHEN_H
#define CMD_WHEN_H

#include "common.h"
#include "atom.h"
#include "context.h"
#include "command.h"

#define MAX_WHEN_REGISTRATIONS 32

typedef uint32_t when_id_t;

/*
 * Initialize the WHEN registration table.
 *
 * Call after PSRAM_Balloc has been initialized.
 */
extern void When_Initialize(void);

#define SIG_WHEN_STR \
    "TEST <expected> <expr> -> BOOL\n"

#define HELP_WHEN_STR \
    "TEST <expected> <expr> -> BOOL - Evaulate <expr> and return true if result matches <expected>.\n"

// Custom parser and raw command handler.
extern bool when_arg_parser(parser_t* parser, atom_t* atom, const command_t* cmd);

extern CMD_RAW_PROTO(do_when_command);

// /*
//  * Register a predicate/action pair.
//  *
//  * predicate: unevaluated predicate expression AST.
//  * action:    unevaluated action expression AST.
//  * repeat:    false = one-shot; true = repeated rising-edge trigger.
//  * id:        receives the registration ID.
//  *
//  * The ASTs are cloned into persistent PSRAM storage.
//  */
// extern bool When_Register(
//     const atom_t* predicate,
//     const atom_t* action,
//     bool repeat,
//     when_id_t* id
// );

/*
 * Poll all registrations.
 *
 * Use a dedicated scratch evaluation context. Its heap may be cleared
 * between evaluations; registered ASTs are stored persistently.
 */
extern void When_Poll(context_t* context);

/*
 * Rearm a registration.
 *
 * The next poll treats the predicate as having previously been false.
 */
extern bool When_Reset(when_id_t id);

/*
 * Cancel and remove a registration.
 */
extern bool When_Cancel(when_id_t id);

/*
 * Return the number of active registrations.
 */
extern size_t When_Count(void);

#endif // CMD_WHEN_H

// End of file: cmd_when.h
