// File: variables.h

#ifndef VARIABLES_H
#define VARIABLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "atom.h"
#include "conn.h"                       // MAX_CONNECTIONS.

#define MAX_VARIABLES 50

// Bit 31 of watch_mask: a watch set from a non-BLE session (slot CONN_NONE).
// Such a watch is sent to every client subscribed to the event stream.
#define WATCH_ANY (1u << 31)

_Static_assert(MAX_CONNECTIONS <= 31, "watch_mask uses bit 31 for WATCH_ANY");

struct variable;
typedef atom_t* (*get_function_t)(struct variable* var);
typedef bool (*set_function_t)(struct variable* var, const atom_t* value);   // Returns true if the value was accepted and stored, false if rejected.

typedef enum var_flags
{
    VAR_FLAG_NONE = 0,

    // Retired: watching is now per connection (see watch_mask). Nothing in variables.c
    // tests it. Delete it once the watch command uses Var_Watch(), so the compiler
    // finds any code still setting it.
    VAR_FLAG_WATCHED = 1 << 0,

} var_flags_t;


typedef struct variable
{
    var_flags_t flags;                 // Variable flags (e.g., read-only, pointer, etc.)

    const char* name;
    atom_t atom;

    set_function_t set_function;   // Optional function to call when the variable is set.  Replaces all var processing except read-only.
    get_function_t get_function;   // Optional function to call when the variable is retrieved.  Replaces all var processing.

    void* user_data;               // Optional user data associated with the variable.

    // Bit n = the client in connection slot n is watching this variable.
    // Written only on core 1 (shell commands, SPSC_CLOSE), so the read-modify-write needs no lock.
    // Read by Var_Notify(), which may run on either core.
    volatile uint32_t watch_mask;

} variable_t;


extern void Var_Initialize(void);

extern variable_t* Var_Set(const char* name, atom_t* value);

extern variable_t* Var_Get(const char* name);

extern variable_t* Var_Get_Index(size_t index);

extern bool Var_SetValue(variable_t* var, const atom_t* value);

// Sends the variable's new value to every client watching it.
extern void Var_Notify(variable_t* var);

extern bool Var_Update(variable_t* var, const atom_t* value);

extern void Dump_Variables(char** buffp, size_t* buffsizep, const char* glob);

// Core 1 only. Start or stop a slot watching a variable. Pass Shell_Current_Slot;
// CONN_NONE (a non-BLE console) watches via WATCH_ANY.
extern void Var_Watch(variable_t* var, int slot, bool on);

// Core 1 only. Drop all of a slot's watches. Call on SPSC_OPEN and SPSC_CLOSE.
extern void Var_Close_Session(int slot);

#endif // VARIABLES_H

// End of file: variables.h
