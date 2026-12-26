#ifndef VARIABLES_H
#define VARIABLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "atom.h"
#include "conn.h"                       // MAX_CONNECTIONS.

#define MAX_VARIABLES 80
#define VAR_DEP_WORDS ((MAX_VARIABLES + 31u) / 32u)

#define VAR_REFRESH_DEFAULT_MS  500u        // Polling interval for watched volatile values.
#define VAR_REFRESH_RETRY_MS  10000u        // Back-off after a failed background evaluation.

// Bit 31 of watch_mask: a watch set from a non-BLE session (slot CONN_NONE).
// Such a watch is sent to every client subscribed to the event stream.
#define WATCH_ANY (1u << 31)

_Static_assert(MAX_CONNECTIONS <= 31,
               "watch_mask uses bit 31 for WATCH_ANY");


struct variable;

typedef atom_t* (*get_function_t)(struct variable* var);

typedef bool (*set_function_t)(
    struct variable* var,
    const atom_t* value);


typedef enum var_flags
{
    VAR_FLAG_NONE      = 0,
    VAR_FLAG_ATT_VALUE = 1u << 0,

} var_flags_t;


typedef struct variable
{
    var_flags_t flags;

    const char* name;
    atom_t atom;

    // Optional custom access functions.
    set_function_t set_function;
    get_function_t get_function;

    // Optional user data.
    // For ATOM_TYPE_ATT_VALUE, this points to an ATT_VALUE.
    void* user_data;

    // Bit n = client in connection slot n is watching this variable.
    // Written only on core 1.
    // Read by Var_Notify(), which may run on either core.
    volatile uint32_t watch_mask;

    // Reactive-variable metadata. Dependencies are indexed by the stable
    // variable slot assigned at registration.
    uint16_t index;
    bool is_computed;
    bool is_dirty;
    bool is_evaluating;
    bool is_volatile;                           // Reads a live source: never cached.
    bool failed;                                // Last evaluation failed.
    uint32_t pass;                              // Top-level read that last evaluated it.
    uint32_t refresh_ms;                        // Background polling interval, 0 = none.
    uint32_t next_ms;                           // Next background evaluation.
    atom_t* expression;                         // Persistent PSRAM AST.
    uint32_t dependencies[VAR_DEP_WORDS];        // Variables this value reads.
    uint32_t dependents[VAR_DEP_WORDS];          // Computed values that read this.
    uint32_t pending_dependencies[VAR_DEP_WORDS];// Edges collected this evaluation.

} variable_t;


// Initialization.
extern void Var_Initialize(void);


// Register an external ATT object in the shared name namespace.
// The object pointer is stored in variable_t.user_data.
// Duplicate names are rejected.
//
extern variable_t* Var_Register(
    const char* name,
    void* user_data,
    get_function_t get_function,
    set_function_t set_function
);

// Set or retrieve variables by name.
extern variable_t* Var_Set(
    const char* name,
    atom_t* value);

extern variable_t* Var_Get(
    const char* name);

// Lookup without invoking an external get_function. Use while parsing or
// resolving a name; Var_Read performs the actual read.
extern variable_t* Var_Find(
    const char* name);

// Read a variable, recording reactive dependencies and evaluating a dirty
// computed variable on demand.
extern const atom_t* Var_Read(
    context_t* context,
    variable_t* var);

// Core 1 only. Recompute watched computed variables that are dirty, or are
// volatile and due.
extern void Var_Refresh_Watched(void);

// Set how often a watched volatile computed variable is polled (0 = never).
extern void Var_Set_Refresh(variable_t* var, uint32_t interval_ms);


// Define a computed variable from an existing ABLE expression AST.
// The expression is cloned into persistent PSRAM. The variable is read-only
// to ordinary assignment and is evaluated lazily.
extern variable_t* Var_DefineComputed(
    const char* name,
    const atom_t* expression);

extern variable_t* Var_Get_Index(
    size_t index);


// Set a variable's value.
extern bool Var_SetValue(
    variable_t* var,
    const atom_t* value);


// Sends the variable's new value to every client watching it.
extern void Var_Notify(
    variable_t* var);


// Update a variable and notify watchers.
extern bool Var_Update(
    variable_t* var,
    const atom_t* value);


// List variables.
extern void Dump_Variables(
    char** buffp,
    size_t* buffsizep,
    const char* glob);


// Core 1 only. Start or stop a slot watching a variable.
// Pass Shell_Current_Slot; CONN_NONE watches via WATCH_ANY.
extern void Var_Watch(
    variable_t* var,
    int slot,
    bool on);


// Core 1 only. Drop all of a slot's watches.
// Call on SPSC_OPEN and SPSC_CLOSE.
extern void Var_Close_Session(
    int slot);


#endif // VARIABLES_H

// End of file: variables.h
