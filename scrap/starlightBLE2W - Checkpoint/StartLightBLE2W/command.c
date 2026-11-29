// File: command.c

#include "common.h"
#include "command.h"

#include <strings.h>


PUBLIC command_t* Command_Find_Code(command_array_t* commands, command_code_t code)
{
    command_t* cmd = commands->command;
    int count = commands->count;

    while (count--)
    {
        if (cmd->code == code) { return cmd; }  // Return the command.
        ++cmd;   // Next record
    }

    return NULL;  // No match found
}


PUBLIC command_t* Command_Find_Name(command_array_t* commands, const char* name)
{
    command_t* cmd = commands->command;
    int count = commands->count;

    while (count--)
    {
        if (strcasecmp(name, cmd->name) == 0) { return cmd; }  // Return the matcher_item
        ++cmd;   // Next match record
    }

    return NULL;  // No match found
}


PUBLIC atom_t* Command_Run(balloc_h heap, command_t* cmd, size_t num_params, atom_t* params)
{
    if (cmd && cmd->function)
    {
        Command_Function command_func = cmd->function;
        return command_func(heap, cmd, num_params, params);  // Call the associated function for the matched command
    }
    return NULL;  // No function to call
}


// EndFile: command.c
