// File: var_list.c

#include "common.h"
#include "var_list.h"

#include "atom.h"

// #include <stdio.h>
#include <string.h>

// #include <pico/flash.h>

#include "BLECore.h"   // For: BLE_Set_Node_Name()
// #include "command.h"
#include "debug.h"
#include "error.h"
// #include "evaluator.h"
// #include "lexer.h"
// #include "spsc_queue.h"
#include "variables.h"
// #include "watcher.h"

// #define RESULT_BUFF_SIZE 250

extern volatile uint32_t now_ms;        // Current time in milliseconds.

PRIVATE char node_name[32] = "ABLEBIT111";   // Default node name, can be changed via command.

PRIVATE void set_node_name(const char* name)
{
    if (name && strlen(name) < sizeof(node_name))
    {
        strcpy(node_name, name);
        BLE_Set_Node_Name(node_name);
    }
}


PRIVATE const char* get_var_string(atom_t* value)
{
    const char* str = NULL;

    if (value && value->data.ptr)
    {
        if (value->type == ATOM_TYPE_STRING)
        {
            str = (const char*)value->data.ptr;
        }
        else if (value->type == ATOM_TYPE_WORD)
        {
            str = value->data.word;
        }
        else if (value->type == ATOM_TYPE_RSTRING)
        {
            str = RLINK_PTR(value, value->data.rptr);
        }
        else { POST_ERROR("Cannot convert atom to string for type %d", value->type); }
    }
    return str;
}


PRIVATE void set_node_name_var(variable_t* var, atom_t* value)
{
    UNUSED(var);  // var is not used in this function, but we keep it for potential future use.

    const char* name = get_var_string(value);
    if (name) { set_node_name(name); }
    else      { POST_ERROR("NODE_NAME value is NULL"); }
}

FLOAT_TYPE Local_Float = 3.1415927;

PUBLIC void add_vars(void)
{
    atom_t atom;

    atom.link = 0;
 
    atom.type = ATOM_TYPE_FLOAT;
    atom.flags = ATOM_FLAG_IS_READONLY;
    atom.data.f = 3.1415927;
    Var_Set("PI", &atom);
 
    atom.type = ATOM_TYPE_UINT;
    atom.flags = ATOM_FLAG_IS_READONLY | ATOM_FLAG_IS_POINTER;
    atom.data.ptr = &now_ms;
    Var_Set("NOW", &atom);

    atom.type = ATOM_TYPE_UINT;
    atom.flags = ATOM_FLAG_IS_POINTER;
    atom.data.ptr = &Debug_Mask;
    Var_Set("DEBUG", &atom);

    atom.type = ATOM_TYPE_STRING;
    atom.flags = ATOM_FLAG_IS_POINTER;
    atom.data.ptr = node_name;
    variable_t* var = Var_Set("NODE_NAME", &atom);
    if (var) { var->set_function = set_node_name_var; } 
}


// End of file: var_list.c