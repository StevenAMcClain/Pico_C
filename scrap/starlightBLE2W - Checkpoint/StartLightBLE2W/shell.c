// File: shell.c

#include "common.h"
#include "shell.h"

#include <stdio.h>
#include <string.h>

#include <pico/flash.h>

#include "BLECore.h"   // For: BLE_Set_Node_Name()
#include "command.h"
#include "debug.h"
#include "error.h"
#include "evaluator.h"
#include "lexer.h"
#include "spsc_queue.h"
#include "variables.h"
#include "var_list.h"
#include "watcher.h"

#define RESULT_BUFF_SIZE 250

// -----------------------------------------------------------------------------
#define TICK_INTERVAL_MS 50                 // Interval for periodic tasks in milliseconds
PRIVATE repeating_timer_t tick_timer;       // Timer for periodic tasks
PUBLIC volatile uint32_t now_ms = 0;        // Current time in milliseconds.


// -----------------------------------------------------------------------------
PRIVATE bool tick_timer_cb(repeating_timer_t *rt)    // This runs every interval
{
    UNUSED(rt);  // Not used in this callback, but required by the function signature.

    now_ms += TICK_INTERVAL_MS;

    // Here you can add any periodic tasks that need to run every TICK_INTERVAL_MS milliseconds.

    // Parse_Timer_Tick();   // Decrement the parse timer if it's running

    return true;    // return true to keep repeating
}


#define LEXER_HEAP_SIZE 1000           // Maximum room for atom list and expression tree.

PRIVATE lexer_h lexer = NIL;


PRIVATE void lexer_process(balloc_h heap, atom_t* first)
//
// Hand the finished atom list on, then start a fresh line.
{
    atom_t* atom = Lexer_Trim_End(first);

    if (atom)
    {
        Atom_Promote_List(atom);          // First atom is at base of heap.

        D(LEXER_DEBUG_DUMP, Lexer_Dump(lexer));

        expr_list_t *expr_list = Expr_List_Build(heap, atom);

        D(LEXER_DEBUG_DUMP, Expr_List_Dump(expr_list));

        atom_t *result = Eval_Expr_List(heap, expr_list);

        if (result)
        {
            char buff[RESULT_BUFF_SIZE] = {0};
            char*buffp = buff;
            size_t count = sizeof(buff);

            Atom_Dump_List(result, &buffp, &count);

            printf("Result: \"%s\"", buff);

            size_t len = sizeof(buff) - count;
            Post_Output(buff, len);
        }
        else { POST_ERROR("Expr return no result"); }
    }
}


PRIVATE void shell_initialize()
{
    lexer = Lexer_Initialize(LEXER_HEAP_SIZE, lexer_process);

    flash_safe_execute_core_init();  // Initialize flash access for multicore operation

    add_repeating_timer_ms(TICK_INTERVAL_MS, tick_timer_cb, NULL, &tick_timer);                   // Start the periodic timer tick
}


PRIVATE void process_buffer(char* buff, size_t buff_size)
{
    Lexer_Process_Buffer(lexer, buff, buff_size);
}

// PRIVATE char node_name[32] = "ABLEBIT111";   // Default node name, can be changed via command.

// PRIVATE void set_node_name(const char* name)
// {
//     if (name && strlen(name) < sizeof(node_name))
//     {
//         strcpy(node_name, name);
//         BLE_Set_Node_Name(node_name);
//     }
// }


// PRIVATE const char* get_var_string(atom_t* value)
// {
//     const char* str = NULL;

//     if (value && value->data.ptr)
//     {
//         if (value->type == ATOM_TYPE_STRING)
//         {
//             str = (const char*)value->data.ptr;
//         }
//         else if (value->type == ATOM_TYPE_WORD)
//         {
//             str = value->data.word;
//         }
//         else if (value->type == ATOM_TYPE_RSTRING)
//         {
//             str = RLINK_PTR(value, value->data.rptr);
//         }
//         else { POST_ERROR("Cannot convert atom to string for type %d", value->type); }
//     }
//     return str;
// }


// PRIVATE void set_node_name_var(variable_t* var, atom_t* value)
// {
//     UNUSED(var);  // var is not used in this function, but we keep it for potential future use.

//     const char* name = get_var_string(value);
//     if (name) { set_node_name(name); }
//     else      { POST_ERROR("NODE_NAME value is NULL"); }
// }


// FLOAT_TYPE Local_Float = 3.1415927;

// PRIVATE void add_vars(void)
// {
//     atom_t atom;

//     atom.link = 0;
//     atom.flag = ATOM_FLAG_IS_POINTER;

//     atom.type = ATOM_TYPE_FLOAT;
//     atom.data.ptr = &Local_Float;
//     Var_Set("PI", &atom);

//     atom.type = ATOM_TYPE_UINT;
//     atom.data.ptr = &now_ms;
//     Var_Set("NOW", &atom);

//     atom.type = ATOM_TYPE_UINT;
//     atom.data.ptr = &Debug_Mask;
//     Var_Set("DEBUG", &atom);

//     atom.type = ATOM_TYPE_STRING;
//     atom.flag = ATOM_FLAG_IS_POINTER;
//     atom.data.ptr = node_name;
//     Var_Set("NODE_NAME", &atom);
//     variable_t* var = Var_Get("NODE_NAME");
//     if (var) { var->set_function = set_node_name_var; } 
// }


// -----------------------------------------------------------------------------
PUBLIC void Shell(void)
//
// Shell main loop entry point.  This runs on core1 and never returns.
{
    Var_Initialize();

    add_vars();

    shell_initialize();

    while (1)
    {
        consume(process_buffer);

        if ( Error_Posted() )
        {
            Error_Dump("*** Errors:\n");
            Error_Clear();
        }

        if ( Watcher_Posted() )
        {
            Watcher_Dump("*** Watcher:\n");
            Watcher_Clear();
        }

        tight_loop_contents();
    }
}

// End of file: shell.c