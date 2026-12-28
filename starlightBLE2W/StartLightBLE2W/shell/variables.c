// File: variables.c

#include "common.h"
#include "variables.h"

#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/critical_section.h"

#include "balloc.h"
#include "var_heap.h"
#include "conn.h"
#include "error.h"
#include "evaluator.h"
#include "globmatch.h"
#include "hashtab.h"
#include "nus_service.h"
#include "print.h"


#define WATCHER_BUFF_SIZE 256
#define REFRESH_HEAP_SIZE (4 * 1024)

extern volatile uint32_t now_ms;

// Scratch heap for evaluations that have no input line (core 1 only).
PRIVATE alignas(max_align_t) uint8_t refresh_mem[REFRESH_HEAP_SIZE];
PRIVATE context_t refresh_context;

// Counts top-level reads, so a volatile value is evaluated once per read tree.
PRIVATE uint32_t read_pass[2] = { 0, 0 };

PRIVATE variable_t* variables = NULL;
PRIVATE size_t variable_count = 0;

PRIVATE hash_table_t* hashtab = NULL;

// Each RP2350 core has its own nested dependency-tracking owner. This avoids
// sharing evaluation state between the two cores while allowing computed
// variables to evaluate other computed variables recursively.
PRIVATE variable_t* reactive_owner[2] = { NULL, NULL };
PRIVATE critical_section_t reactive_lock;
PRIVATE uint32_t reactive_revision = 0;

#define MAX_COMPUTED_DEPTH 6           // Nested computed-variable evaluations.
PRIVATE uint8_t computed_depth[2];     // One counter per core.

PRIVATE unsigned reactive_core(void)
{
    unsigned core = get_core_num();
    return core < 2u ? core : 0u;
}


// -----------------------------------------------------------------------------
// Allocation
// -----------------------------------------------------------------------------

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
    if (!variables || !name || !*name || variable_count >= MAX_VARIABLES) { return NULL; }

    char* copy = my_strdup(name);

    if (!copy) { return NULL; }

    variable_t* var = &variables[variable_count];

    memset(var, 0, sizeof(*var));

    var->name = copy;
    var->atom.type = type;
    var->index = (uint16_t)variable_count;

    ++variable_count;

    return var;
}


// -----------------------------------------------------------------------------
// Initialization
// -----------------------------------------------------------------------------

PUBLIC void Var_Initialize(void)
{
    critical_section_init(&reactive_lock);
    reactive_revision = 0;

    variable_count = 0;
    variables = NULL;
    hashtab = NULL;
    reactive_owner[0] = reactive_owner[1] = NULL;

    refresh_context.heap = Balloc_Init(refresh_mem, sizeof refresh_mem);

    if (!refresh_context.heap) { POST_ERROR("Refresh heap initialization failed"); }

    if (!PSRAM_Balloc)
    {
        POST_ERROR("PSRAM allocator is unavailable!");
        return;
    }

    if (!VarHeap_Init()) { POST_ERROR("Variable heap initialization failed!"); }

    variables = Ballocz(PSRAM_Balloc, MAX_VARIABLES * sizeof(*variables));

    if (!variables)
    {
        POST_ERROR("Failed to allocate variable list!");
        return;
    }

    hashtab = Hash__Initialize(MAX_VARIABLES);

    if (!hashtab)
    {
        variables = NULL;
        POST_ERROR("Failed to initialize hash table!");
        return;
    }
}


// -----------------------------------------------------------------------------
// Pointer store-through
// -----------------------------------------------------------------------------

PRIVATE bool atom_pointer_store_through(const atom_t* dst, const atom_t* src)
{
    if (!dst || !src)
    {
        return POST_ERROR("Invalid pointer assignment!");
    }

    void* val = dst->data.ptr;

    if (!val)
    {
        return POST_ERROR("NULL pointer destination!");
    }

    switch (dst->type)
    {
        case ATOM_TYPE_BOOL:
        {
            uint32_t u;

            if (!Atom_To_Bool(src, &u)) { return false; }

            *(volatile bool*)val = (u != 0);

            return true;
        }
        case ATOM_TYPE_BYTE:
        {
            uint32_t u;

            if (!Atom_To_U32(src, &u)) { return false; }

            if (u > UINT8_MAX) { return POST_ERROR("Value out of range for BYTE!"); }

            *(volatile uint8_t*)val = (uint8_t)u;

            return true;
        }
        case ATOM_TYPE_UINT:
        {
            uint32_t u;

            // Do not allow a negative signed integer to wrap around.
            if (src->type == ATOM_TYPE_INT && ATOM_VAL(src, int32_t, i) < 0)
            {
                return POST_ERROR("Negative value cannot be assigned to UINT!");
            }

            if (!Atom_To_U32(src, &u)) { return false; }

            *(volatile uint32_t*)val = u;

            return true;
        }
        case ATOM_TYPE_INT:
        {
            int64_t i;

            if (!Atom_To_I64(src, &i)) { return false; }

            if (i < INT32_MIN || i > INT32_MAX)
            {
                return POST_ERROR("Value out of range for INT!");
            }

            *(volatile int32_t*)val = (int32_t)i;

            return true;
        }
        case ATOM_TYPE_FLOAT:
        {
            FLOAT_TYPE d;

            if (!Atom_To_Number(src, &d)) { return false; }

            *(volatile FLOAT_TYPE*)val = d;

            return true;
        }
        default:
        {
            return POST_ERROR("Can't assign through pointer of this type!");
        }
    }
}


// -----------------------------------------------------------------------------
// Reactive dependency graph
// -----------------------------------------------------------------------------

PRIVATE bool dep_test(const uint32_t* bits, unsigned index)
{
    return (bits[index >> 5] & (UINT32_C(1) << (index & 31u))) != 0;
}

PRIVATE void dep_set(uint32_t* bits, unsigned index)
{
    bits[index >> 5] |= UINT32_C(1) << (index & 31u);
}

PRIVATE void dep_clear(uint32_t* bits, unsigned index)
{
    bits[index >> 5] &= ~(UINT32_C(1) << (index & 31u));
}

PRIVATE void dep_zero(uint32_t* bits)
{
    memset(bits, 0, sizeof(uint32_t) * VAR_DEP_WORDS);
}


// Mark every transitive computed dependent dirty. No expression is evaluated
// here: evaluation is deferred until the value is read.
PRIVATE void Var_Invalidate_Dependents(variable_t* source, bool source_changed)
{
    if (!source || !variables) return;

    critical_section_enter_blocking(&reactive_lock);
    if (source_changed) ++reactive_revision;

    uint8_t queue[MAX_VARIABLES];
    bool visited[MAX_VARIABLES] = { false };
    size_t head = 0, tail = 0;

    queue[tail++] = (uint8_t)source->index;
    visited[source->index] = true;

    while (head < tail)
    {
        variable_t* current = &variables[queue[head++]];

        for (unsigned i = 0; i < variable_count; ++i)
        {
            if (!dep_test(current->dependents, i) || visited[i]) continue;

            visited[i] = true;

            variable_t* dependent = &variables[i];
            if (dependent->is_computed) dependent->is_dirty = true;

            if (tail < MAX_VARIABLES) queue[tail++] = (uint8_t)i;
        }
    }

    critical_section_exit(&reactive_lock);
}


// Record that the currently evaluated computed variable read 'dependency'.
PRIVATE void Var_Record_Dependency(variable_t* dependency)
{
    variable_t* owner = reactive_owner[reactive_core()];

    if (!owner || !dependency) return;

    critical_section_enter_blocking(&reactive_lock);
    dep_set(owner->pending_dependencies, dependency->index);
    critical_section_exit(&reactive_lock);
}


// Replace a computed variable's dependency edges after a successful eval.
PRIVATE void Var_Commit_Dependencies(variable_t* var)
{
    for (unsigned i = 0; i < variable_count; ++i)
    {
        if (dep_test(var->dependencies, i))
        {
            dep_clear(variables[i].dependents, var->index);
        }
    }

    memcpy(var->dependencies, var->pending_dependencies,
           sizeof(var->dependencies));

    bool is_volatile = false;

    for (unsigned i = 0; i < variable_count; ++i)
    {
        if (dep_test(var->dependencies, i))
        {
            const variable_t* dep = &variables[i];

            dep_set(variables[i].dependents, var->index);

            // Sources that change without telling us, directly or indirectly.
            if (dep->get_function || dep->is_volatile ||
                (dep->atom.flags & ATOM_FLAG_IS_POINTER))
            {
                is_volatile = true;
            }
        }
    }

    var->is_volatile = is_volatile;

    dep_zero(var->pending_dependencies);
}


PUBLIC const atom_t* Var_Read(context_t* context, variable_t* var)
{
    if (!context || !var) return NULL;

    Var_Record_Dependency(var);

    if (var->is_computed)
    {
        critical_section_enter_blocking(&reactive_lock);

        if (var->is_evaluating)
        {
            critical_section_exit(&reactive_lock);
            return POST_ERROR("Circular or concurrent evaluation of computed variable '%s'!", var->name);
        }

        unsigned core = reactive_core();

        if (!reactive_owner[core]) { ++read_pass[core]; }      // A new top-level read.

        bool needs_eval = var->is_dirty ||
                          (var->is_volatile && var->pass != read_pass[core]);
        uint32_t start_revision = reactive_revision;

        if (needs_eval && computed_depth[core] >= MAX_COMPUTED_DEPTH)
        {
            critical_section_exit(&reactive_lock);
            return POST_ERROR("Computed variable chain too deep at '%s'!", var->name);
        }
        if (needs_eval) var->is_evaluating = true;

        critical_section_exit(&reactive_lock);

        if (needs_eval)
        {
            dep_zero(var->pending_dependencies);

            variable_t* previous_owner = reactive_owner[core];
            reactive_owner[core] = var;

            uint32_t error_serial = Error_Serial;
            ++computed_depth[core];
            const atom_t* result = Eval_Expression(context, var->expression);
            --computed_depth[core];

            reactive_owner[core] = previous_owner;

            bool ok = result && Error_Serial == error_serial;
            bool changed = false;
            atom_t updated;

            if (ok)
            {
                changed = !Atom_Equals(&var->atom, result);

                // Unchanged strings and lists keep their storage: copying them
                // on every re-evaluation would eat PSRAM.
                bool allocates = result->type == ATOM_TYPE_STRING  ||
                                 result->type == ATOM_TYPE_RSTRING ||
                                 result->type == ATOM_TYPE_LIST;

                if (changed || !allocates) { ok = VarHeap_Copy(&updated, result); }
                else                       { updated = var->atom; }
            }

            if (!ok)
            {
                critical_section_enter_blocking(&reactive_lock);
                var->is_evaluating = false;
                var->failed = true;
                dep_zero(var->pending_dependencies);
                critical_section_exit(&reactive_lock);
                return NULL;
            }

            updated.next = 0;
            updated.flags |= ATOM_FLAG_IS_READONLY;

            critical_section_enter_blocking(&reactive_lock);

            Var_Commit_Dependencies(var);
            if (var->atom.data.ptr != updated.data.ptr) { VarHeap_Retire(&var->atom); }
            var->atom = updated;
            var->failed = false;
            var->pass = read_pass[core];

            // If an ordinary source changed while this expression was being
            // evaluated, leave the cache dirty so the next read retries.
            var->is_dirty = (reactive_revision != start_revision);
            var->is_evaluating = false;

            critical_section_exit(&reactive_lock);

            if (changed)
            {
                Var_Invalidate_Dependents(var, false);
                Var_Notify(var);
            }
        }

        return &var->atom;
    }

    // External variables (including SRVS/ATT values).
    //
    // The getter updates var->atom with the current value. The ATT_VALUE
    // type is only the initial registration placeholder; it is not the
    // value exposed to expressions or watchers.
    if (var->get_function)
    {
        atom_t before = var->atom;

        if (!var->get_function(var))
        {
            return NULL;
        }

        // The first successful read converts the ATT_VALUE placeholder
        // into an ordinary atom, and must count as a value change.
        bool changed = (before.type == ATOM_TYPE_ATT_VALUE) ||
                       !Atom_Equals(&before, &var->atom);

        if (changed)
        {
            Var_Invalidate_Dependents(var, true);
            Var_Notify(var);
        }
    }

    return &var->atom;
}


// Refresh watched variables.
//
// Computed variables:
//   - Dirty variables are evaluated immediately.
//   - Volatile variables are evaluated at their polling interval.
//
// External variables:
//   - Getters are polled at their refresh interval.
//   - This includes SRVS/ATT variables.
//
// Var_Read() handles dependency tracking, change detection and notification.
PUBLIC void Var_Refresh_Watched(void)
{
    if (!refresh_context.heap) return;

    for (size_t i = 0; i < variable_count; ++i)
    {
        variable_t* var = &variables[i];

        if (!var->watch_mask) continue;

        bool due = (int32_t)(now_ms - var->next_ms) >= 0;

        if (var->is_computed)
        {
            bool poll = var->is_volatile && var->refresh_ms && due;

            if (var->failed && !due) continue;
            if (!var->is_dirty && !poll) continue;
        }
        else
        {
            // Only external variables with getters can be refreshed.
            if (!var->get_function) continue;

            // External variables are polled at their refresh interval.
            if (!due) continue;
        }

        var->next_ms = now_ms +
            (var->refresh_ms ? var->refresh_ms : VAR_REFRESH_DEFAULT_MS);

        Balloc_Clear(refresh_context.heap);

        if (!Var_Read(&refresh_context, var))
        {
            var->next_ms = now_ms + VAR_REFRESH_RETRY_MS;
        }
    }
}


PUBLIC void Var_Set_Refresh(variable_t* var, uint32_t interval_ms)
{
    if (!var) return;

    var->refresh_ms = interval_ms;
    var->next_ms = now_ms;
}


PUBLIC variable_t* Var_DefineComputed(const char* name, const atom_t* expression)
{
    if (!variables || !hashtab || !name || !*name || !expression ||
        expression->type == ATOM_TYPE_UNDEFINED)
    {
        return POST_ERROR("Invalid computed-variable definition!");
    }

    if (Hash__Lookup(hashtab, name, false) != 0)
    {
        return POST_ERROR("Variable '%s' is already registered!", name);
    }

    atom_t* saved_expression = Atom_Clone_Persistent(expression);
    if (!saved_expression) return NULL;

    NAME hash = Hash__Lookup(hashtab, name, true);
    if (hash == 0) return POST_ERROR("Failed to register computed variable '%s'!", name);

    variable_t* var = new_variable(name, ATOM_TYPE_UNDEFINED);
    if (!var)
    {
        Hash__Remove(hashtab, hash);
        return POST_ERROR("Failed to allocate computed variable '%s'!", name);
    }

    var->is_computed = true;
    var->is_dirty = true;
    var->refresh_ms = VAR_REFRESH_DEFAULT_MS;
    var->expression = saved_expression;
    var->atom.flags = ATOM_FLAG_IS_READONLY;

    Hash__Set_Value(hashtab, hash, var);
    return var;
}


// -----------------------------------------------------------------------------
// Variable value operations
// -----------------------------------------------------------------------------

PUBLIC bool Var_SetValue(variable_t* var, const atom_t* value)
{
    if (!var || !value) { return false; }

    if (var->atom.flags & ATOM_FLAG_IS_READONLY) { return false; }

    // External variables must be written through their registered setter.
    // This includes ATT_VALUE entries: their atom stores an ATT handle, not
    // the characteristic's current value.  Check the callback before the
    // ATOM_TYPE_ATT_VALUE fallback rejection below.
    if (var->set_function)
    {
        return var->set_function(var, value);
    }

    // An ATT registry entry without a setter is read-only.
    if (var->atom.type == ATOM_TYPE_ATT_VALUE)
    {
        return POST_ERROR("ATT value '%s' has no write handler!", var->name);
    }

    if (var->atom.flags & ATOM_FLAG_IS_POINTER)
    {
        return atom_pointer_store_through(&var->atom, value);
    }

    atom_t updated;

    if (!VarHeap_Copy(&updated, value)) return false;

    VarHeap_Retire(&var->atom);         // Freed later; readers may still hold it.
    var->atom = updated;

    return true;
}


// -----------------------------------------------------------------------------
// Watches
// -----------------------------------------------------------------------------

// Core 1 only.
// CONN_NONE (e.g. USB console) watches via broadcast.
//
PUBLIC void Var_Watch(variable_t* var, int slot, bool on)
{
    if (!var) { return; }

    uint32_t bit = (slot >= 0 && slot < MAX_CONNECTIONS) ? (1u << slot) : WATCH_ANY;

    if (on) { var->watch_mask |=  bit; } 
    else    { var->watch_mask &= ~bit; }
}


// Drop a disconnected client's watches.
//
PUBLIC void Var_Close_Session(int slot)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS) { return; }

    for (size_t i = 0; i < variable_count; ++i)
    {
        variables[i].watch_mask &= ~(1u << slot);
    }
}


// -----------------------------------------------------------------------------
// Notifications
// -----------------------------------------------------------------------------

PUBLIC void Var_Notify(variable_t* var)
{
    if (!var) { return; }

    // An ATT_VALUE is only an unresolved registration placeholder.
    // Once its getter has supplied an ordinary atom, it is watchable.
    if (var->atom.type == ATOM_TYPE_ATT_VALUE) { return; }

    uint32_t mask = var->watch_mask;

    if (!mask) { return; }

    char value_str[WATCHER_BUFF_SIZE] = {0};

    char* value_ptr = value_str;
    size_t value_size = sizeof(value_str);

    Print_Atom(&var->atom, &value_ptr, &value_size, false);

    char msg[WATCHER_BUFF_SIZE + MAX_WORD_SIZE + 4];

    int n = snprintf(msg, sizeof msg, "{%s=%s}", var->name, value_str);

    if (n <= 0) { return; }

    if ((size_t)n >= sizeof msg)
    {
        n = sizeof msg - 1;
    }

    if (mask & WATCH_ANY)
    {
        Post_Event(msg, (uint16_t)n);
        return;
    }

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (mask & (1u << i))
        {
            Post_Event_To(i, msg, (uint16_t)n);
        }
    }
}


// -----------------------------------------------------------------------------
// Update
// -----------------------------------------------------------------------------

PUBLIC bool Var_Update(variable_t* var, const atom_t* value)
{
    if (!var || !value)
    {
        return POST_ERROR("Invalid argument!");
    }

    if (var->atom.flags & ATOM_FLAG_IS_READONLY)
    {
        return POST_ERROR("Variable '%s' is read-only!", var->name);
    }

    if (!Var_SetValue(var, value))
    {
        return false;
    }

    // External variables must be read back after a successful write.
    // Var_Read performs change detection, dependency invalidation,
    // and notification.
    if (var->set_function && var->get_function)
    {
        return Var_Read(&refresh_context, var) != NULL;
    }

    Var_Invalidate_Dependents(var, true);
    Var_Notify(var);

    return true;
}


// -----------------------------------------------------------------------------
// External object registration
// -----------------------------------------------------------------------------

// Register an external object in the shared variable namespace.
//
// ATT characteristics use ATOM_TYPE_ATT_VALUE.
// Their ATT_VALUE pointer is stored in user_data.
//
// Duplicate names are rejected.
// External objects cannot be overwritten by Var_Set().

PUBLIC variable_t* Var_Register(const char* name, void* user_data, get_function_t get_function, set_function_t set_function)
{
    if (!variables || !hashtab || !name || !*name || !user_data)
    {
        return POST_ERROR("Invalid variable registration!");
    }

    // Do not replace an existing shell variable or ATT registration.
    if (Hash__Lookup(hashtab, name, false) != 0)
    {
        return POST_ERROR("Variable '%s' is already registered!", name);
    }

    NAME hash = Hash__Lookup(hashtab, name, true);

    if (hash == 0)
    {
        return POST_ERROR("Failed to register variable '%s'!", name);
    }

    variable_t* var = new_variable(name, ATOM_TYPE_ATT_VALUE);

    if (!var)
    {
        Hash__Remove(hashtab, hash);
        return POST_ERROR("Failed to allocate variable '%s'!", name);
    }

    var->flags        = VAR_FLAG_ATT_VALUE;
    var->user_data    = user_data;
    var->get_function = get_function;
    var->set_function = set_function;

    Hash__Set_Value(hashtab, hash, var);

    return var;
}


// -----------------------------------------------------------------------------
// Set / Get
// -----------------------------------------------------------------------------

PUBLIC variable_t* Var_Set(const char* name, atom_t* value)
{
    if (!hashtab || !variables ||
        !name || !*name || !value ||
        value->type == ATOM_TYPE_UNDEFINED ||
        value->type == ATOM_TYPE_ATT_VALUE)
    {
        return POST_ERROR("Invalid argument or uninitialized variables!");
    }

    // Existing name: update in place.
    // Never create a second variable with the same name.
    NAME hash = Hash__Lookup(hashtab, name, false);

    if (hash != 0)
    {
        variable_t* existing = Hash__Get_Value(hashtab, hash);

        if (!existing) { return POST_ERROR("Name '%s' has no variable!", name); }

        return Var_Update(existing, value) ? existing : NULL;
    }

    // New name: reserve hash slot, then allocate variable.
    hash = Hash__Lookup(hashtab, name, true);

    if (hash == 0) { return POST_ERROR("Failed to insert variable '%s'!", name); }

    variable_t* var = new_variable(name, value->type);

    if (!var)
    {
        Hash__Remove(hashtab, hash);

        return POST_ERROR("Failed to allocate variable '%s'!", name);
    }

    Hash__Set_Value(hashtab, hash, var);

    if (!Var_Update(var, value))
    {
        Hash__Remove(hashtab, hash);

        if (variable_count > 0)
        {
            --variable_count;
        }

        return POST_ERROR("Failed to initialize variable '%s'!", name);
    }

    return var;
}


PUBLIC variable_t* Var_Find(const char* name)
{
    if (!hashtab || !name || !*name) return NULL;

    NAME hash = Hash__Lookup(hashtab, name, false);
    if (hash == 0) return NULL;

    variable_t* var = Hash__Get_Value(hashtab, hash);
    if (!var)
    {
        POST_ERROR("Name '%s' found in hash table but no variable associated!", name);
        return NULL;
    }

    return var;
}


PUBLIC variable_t* Var_Get(const char* name)
{
    variable_t* var = Var_Find(name);

    if (!var) return NULL;

    if (var->is_computed)
    {
        if (!refresh_context.heap) return NULL;

        Balloc_Clear(refresh_context.heap);

        return Var_Read(&refresh_context, var) ? var : NULL;
    }

    if (var->get_function)
    {
        return Var_Read(&refresh_context, var) ? var : NULL;
    }

    return var;
}


PUBLIC variable_t* Var_Get_Index(size_t index)
{
    return (index < variable_count) ? &variables[index] : NULL;
}


// -----------------------------------------------------------------------------
// Variable listing
// -----------------------------------------------------------------------------

PRIVATE void strip_trailing_newlines(char* s)
{
    size_t len = strlen(s);

    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r'))
    {
        s[--len] = '\0';
    }
}


PUBLIC void Dump_Variables(char** buffp, size_t* buffsizep, const char* glob)
{
    BUFF_WRITER_START(buffp, buffsizep);
    BUFF_WRITER_PRINTF("Var_List:\n");

    const char* last_name = NULL;
    size_t last_index = 0;

    while (1)
    {
        const variable_t* best = NULL;
        size_t best_index = 0;

        for (size_t index = 0; ; ++index)
        {
            const variable_t* var = Var_Get_Index(index);

            if (!var) { break; }

            if (glob && globmatch(glob, var->name, 0) != 0)
            {
                continue;
            }

            if (last_name)            // Must sort strictly after the last one printed.
            {
                int c = strcmp(var->name, last_name);

                if (c < 0 || (c == 0 && index <= last_index))
                {
                    continue;
                }
            }

            // Keep the smallest candidate (earlier index wins ties).
            if (best && strcmp(var->name, best->name) >= 0)
            {
                continue;
            }

            best = var;
            best_index = index;
        }

        if (!best) { break; }

        BUFF_WRITER_PRINTF("%u '%s'\n", (unsigned)best_index, best->name);

        last_name = best->name;
        last_index = best_index;
    }

    BUFF_WRITER_END(buffp, buffsizep);

    strip_trailing_newlines(*buffp);
}


// End of file: variables.c
