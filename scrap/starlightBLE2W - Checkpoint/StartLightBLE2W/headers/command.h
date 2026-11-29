// File: command.h

#ifndef COMMAND_H
#define COMMAND_H

#include "atom.h"
#include "balloc.h"


typedef enum Command_Code
{
    MATCH_CODE_FAIL = -1,
    MATCH_CODE_NONE = 0,
    //
    // Positive match codes are reserved for valid commands.

} command_code_t;

struct Command;
typedef atom_t* (*Command_Function)(balloc_h heap,
                                    struct Command* cmd,
                                    size_t num_params,
                                    atom_t* params);

typedef struct Command
{
    const char* name;       // Full match string.
    command_code_t code;    // Match code when matched.

    Command_Function function;   // function pointer to call when matched (optional).
    void* data;                  // user data associated with this match item (optional).

} command_t;


typedef struct Matcher
{
    size_t     count;      // Number of commands in the array.
    command_t* command;    // Pointer to the first command.

} command_array_t;


extern command_t* Command_Find_Code(command_array_t* commands, command_code_t code);

extern command_t* Command_Find_Name(command_array_t* commands, const char* name);

extern atom_t* Command_Run(balloc_h heap, command_t* name, size_t num_params, atom_t* params);

#endif // COMMAND_H

// End of file: command.h
