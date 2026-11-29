// File: variables.c

#include "common.h"
#include "variables.h"

#include <stdio.h>
#include <string.h>

#include "balloc.h"
#include "error.h"
#include "hashtab.h"
#include "watcher.h"


PRIVATE variable_t* variable_list = NULL;   // Pointer to the list of variables.
PRIVATE size_t variable_count = 0;          // Count of variables in the list.

PRIVATE hash_table_t* hashtab = NULL;     // Use a hash table to map names to ATT_VALUE pointers for quick lookup.


PRIVATE char* my_strdup(const char* s)
{
    if (!s) { return NULL; }

    size_t len = strlen(s) + 1;
    char* p = Balloc(PSRAM_Balloc, len);

    if (p) { memcpy(p, s, len); }

    return p;
}


PRIVATE variable_t* new_variable(const char* name, atom_type_t type)
{
    if (!variable_list || !name || !*name ||
        type == ATOM_TYPE_UNDEFINED ||
        variable_count >= MAX_VARIABLES) { return NULL; }

    char* copy = my_strdup(name);
    if (!copy) { return NULL; }

    variable_t* var = &variable_list[variable_count];
    memset(var, 0, sizeof(*var));

    var->name = copy;
    var->atom.type = type;

    ++variable_count;
    return var;
}


PUBLIC void Var_Initialize(void)
{
    variable_count = 0;
    variable_list = NULL;
    hashtab = NULL;

    if (!PSRAM_Balloc)
    {
        POST_ERROR("Var_Initialize: PSRAM allocator is unavailable");
        return;
    }

    variable_list = Ballocz(
        PSRAM_Balloc,
        MAX_VARIABLES * sizeof(*variable_list));

    if (!variable_list)
    {
        POST_ERROR("Var_Initialize: Failed to allocate variable list");
        return;
    }

    hashtab = Hash__Initialize(MAX_VARIABLES);

    if (!hashtab)
    {
        variable_list = NULL;
        POST_ERROR("Var_Initialize: Failed to initialize hash table");
        return;
    }
}


PUBLIC variable_t* Var_Set(const char* name, atom_t* value)
{
    if (!hashtab || !variable_list || !name || !*name || !value)
    {
        POST_ERROR("Var_Set: Invalid argument or uninitialized variables");
        return NULL;
    }

    /* Update an existing variable first. */
    NAME hash = Hash__Lookup(hashtab, name, false);

    if (hash != 0)
    {
        variable_t* var = Hash__Get_Value(hashtab, hash);

        if (var)
        {
            Atom_Copy(&var->atom, value);
            return var;
        }

        /* Existing name with no associated variable: repair it below. */
    }
    else
    {
        /* Insert the name. Zero means insertion failed. */
        hash = Hash__Lookup(hashtab, name, true);

        if (hash == 0)
        {
            POST_ERROR("Var_Set: Failed to insert variable '%s'", name);
            return NULL;
        }
    }

    variable_t* var = new_variable(name, value->type);

    if (!var)
    {
        /* Prevent a name with no corresponding variable from remaining. */
        Hash__Remove(hashtab, hash);
        POST_ERROR("Var_Set: Failed to allocate variable '%s'", name);
        return NULL;
    }

    Hash__Set_Value(hashtab, hash, var);

    if (var->set_function) { var->set_function(var, value);  }
    else                   { Atom_Copy(&var->atom, value);   }

    if (var->flags & VAR_FLAG_WATCHED)
    {
        char msg[128];
//        snprintf(msg, sizeof(msg), "%s = '%s' changed", name, value->data.ptr ? (const char*)value->data.ptr : "<null>");
        snprintf(msg, sizeof(msg), "%s changed", name);
        Watcher_Post(msg);
    }
    return var;
}


PUBLIC variable_t* Var_Get(const char* name)
{
    if (!hashtab || !name || !*name) { return NULL; }

    NAME hash = Hash__Lookup(hashtab, name, false);

    if (hash == 0) { return NULL; }

    variable_t* var = Hash__Get_Value(hashtab, hash);

    if (!var)
    {
        POST_ERROR("Var_Get: Name '%s' found in hash table but no variable associated", name);
        return NULL;
    }

    if (var->get_function) { var->get_function(var); }

    return var;
}

// PRIVATE variable_t* new_variable(const char* name, atom_type_t type)
// {
//     if (!variable_list) { return NULL; }  // Ensure the variable list is initialized.
//     if (!name || !*name) { return NULL; }
//     if (type == ATOM_TYPE_UNDEFINED) { return NULL; }
//     if (variable_count >= MAX_VARIABLES) { return NULL; }

//     variable_t* var = &variable_list[variable_count++];
//     var->name = my_strdup(name);
//     var->atom.type = type;

//     return var->name ? var : NULL;
// }


// PUBLIC void Var_Initialize(void)
// {
//     hashtab = Hash__Initialize(MAX_VARIABLES);  // Initialize the name hash table.

//     if (!hashtab) { POST_ERROR("Var_Initialize: Failed to initialize hash table"); }

//     variable_list = Balloc(PSRAM_Balloc, MAX_VARIABLES * sizeof(variable_t));
//     variable_count = 0;
// }


// PUBLIC void Var_Set(const char* name, atom_t* value)
// {
//     // Set the variable with the given name to the specified value.

//     NAME hash = Hash__Lookup(hashtab, name, true);

//     if (hash) 
//     {
//         variable_t* existing_var = Hash__Get_Value(hashtab, hash);

//         if (existing_var) 
//         {
//             Atom_Copy(&existing_var->atom, value);            // Update the existing variable
//         } 
//         else 
//         {
//             variable_t* new_var = new_variable(name, value->type);
            
//             if (new_var) 
//             {
//                 Atom_Copy(&new_var->atom, value);            // Update the existing variable
//                 Hash__Set_Value(hashtab, hash, new_var);
//             }
//         }
//     }
//     else { POST_ERROR("Var_Set: Failed to create or find variable '%s'", name); }
// }


// PUBLIC variable_t* Var_Get(const char* name)
// {
//     if (hashtab)
//     {
//         NAME hash = Hash__Lookup(hashtab, name, false);

//         if (hash)
//         {
//             variable_t* var = Hash__Get_Value(hashtab, hash);
//             return var;
//         }
//     }
//     return NULL;
// }


// End of file: variables.c
