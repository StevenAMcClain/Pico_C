// File: evaluator.c
//

#include "common.h"
#include "evaluator.h"

#include <string.h>

#include "parser.h"
#include "atom.h"
#include "balloc.h"
#include "command.h"
#include "variables.h"
#include "error.h"


typedef struct
{
    balloc_h heap;

} eval_context_t;


// Allocate a new (zeroed, UNDEFINED) atom on the eval heap.
PRIVATE atom_t *eval_new_atom(eval_context_t *E)
{
    atom_t *a = Balloc(E->heap, sizeof(atom_t));
    if (!a)
    {
        POST_ERROR("Out of memory (eval atom)");
        return NULL;
    }
    Atom_Zap(a);
    return a;
}


// Copy an atom.  Atom_Copy alone is not enough:
//   - 'link' must not be carried over.
//   - an RSTRING offset is relative to the atom's own address, so it must be
//     re-based for the new location.
//   - when 'persistent' is set (the copy outlives this line's heap, e.g. a
//     variable) a string is moved to long-lived storage as a CSTRING.
//     NOTE: there is no free API, so reassigning a string variable leaks.
PRIVATE bool eval_copy_atom(atom_t *dst, const atom_t *src, bool persistent)
{
    Atom_Copy(dst, (atom_t *)src);
    dst->link = 0;

    if (src->type == ATOM_TYPE_RSTRING)
    {
        const char *s = RLINK_PTR(src, src->data.rptr);

        if (persistent)
        {
            size_t len = strlen(s) + 1;
            char *copy = Balloc(PSRAM_Balloc, len);

            if (!copy)
            {
                POST_ERROR("Out of memory (string copy)");
                return false;
            }

            memcpy(copy, s, len);
            dst->type = ATOM_TYPE_STRING;
            dst->flags = ATOM_FLAG_NONE;
            dst->data.ptr = copy;
        }
        else
        {
            dst->data.rptr = PTR_RLINK(dst, s);
        }
    }
    return true;
}


// Dereference variables to their value atom.  Commands are not evaluated here.
// Plain (non-pointer) snapshot of a value atom; reads a live variable once.
PRIVATE atom_t *eval_value(eval_context_t *E, const atom_t *a)
{
    if (!a) return NULL;
    if (!(a->flags & ATOM_FLAG_IS_POINTER) || a->type == ATOM_TYPE_COMMAND) return (atom_t *)a;

    atom_t *v = eval_new_atom(E);
    if (!v) return NULL;

    v->type = a->type;
    v->flags = a->flags & ATOM_FLAG_FORMAT_MASK;

    switch (a->type)
    {
        case ATOM_TYPE_BYTE:  v->data.b  = *(volatile uint8_t    *)a->data.ptr; break;
        case ATOM_TYPE_BOOL:
        case ATOM_TYPE_INT:   v->data.i  = *(volatile int32_t    *)a->data.ptr; break;
        case ATOM_TYPE_UINT:  v->data.ui = *(volatile uint32_t   *)a->data.ptr; break;
        case ATOM_TYPE_FLOAT: v->data.f  = *(volatile FLOAT_TYPE *)a->data.ptr; break;
        case ATOM_TYPE_WORD:  v->data.rptr = PTR_RLINK(v, a->data.ptr); break;
        case ATOM_TYPE_STRING: v->data.ptr = *(volatile void **)a->data.ptr; break;
        default:
            POST_ERROR("can't read pointer of this type");
            return NULL;
    }
    return v;
}


// Dereference variables (and same-line WORDs that became variables) to a value.
PRIVATE atom_t *eval_resolve_atom(eval_context_t *E, const atom_t *a)
{
    if (!a) return NULL;

    if (a->type == ATOM_TYPE_WORD)              // e.g. "x = 1; x + 1"
    {
        variable_t *v = Var_Get(a->data.word);
        if (v) return eval_value(E, &v->atom);
    }
    else if (a->type == ATOM_TYPE_VARIABLE)
    {
        variable_t *var = (variable_t *)a->data.ptr;

        if (!var) { POST_ERROR("Variable is NULL"); return NULL; }

        return eval_value(E, &var->atom);
    }
    return (atom_t *)a;
}


// Numeric helpers: coerce to double for mixed arithmetic.
// (A NULL atom is a failure that was already reported: stay quiet.)
PRIVATE bool eval_to_double(const atom_t *atom, double *out)
{
    if (!atom || !out) return false;

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:  *out = (double)ATOM_VAL(atom, int32_t,     i);  break;
        case ATOM_TYPE_INT:   *out = (double)ATOM_VAL(atom, int32_t,     i);  break;
        case ATOM_TYPE_UINT:  *out = (double)ATOM_VAL(atom, uint32_t,    ui); break;
        case ATOM_TYPE_BYTE:  *out = (double)ATOM_VAL(atom, uint8_t,     b);  break;
        case ATOM_TYPE_FLOAT: *out = (double)ATOM_VAL(atom, FLOAT_TYPE,  f);  break;
        default:
        {
            POST_ERROR("Non-numeric atom in arithmetic");
            return false;
        }
    }
    return true;
}

// Create a numeric result atom from double (prefers INT when exact).
PRIVATE atom_t *eval_from_double(eval_context_t *E, double v)
{
    atom_t *a = eval_new_atom(E);
    if (!a) return NULL;

    // Try to store as INT if it is an exact integer and fits.
    if (v >= (double)INT32_MIN && v <= (double)INT32_MAX)
    {
        double r = (double)(int32_t)v;
        if (r == v)
        {
            a->type = ATOM_TYPE_INT;
            a->data.i = (int32_t)v;
            return a;
        }
    }

    a->type = ATOM_TYPE_FLOAT;
    a->data.f = (FLOAT_TYPE)v;
    return a;
}


// Integer helpers.  BYTE is what small literals are, so it is always accepted.
PRIVATE bool eval_to_u32(const atom_t *atom, uint32_t *out)
{
    if (!atom || !out) return false;

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL: *out = (uint32_t)ATOM_VAL(atom, int32_t, i);  break;
        case ATOM_TYPE_BYTE: *out = (uint32_t)ATOM_VAL(atom, uint8_t,  b);  break;
        case ATOM_TYPE_UINT: *out = (uint32_t)ATOM_VAL(atom, uint32_t, ui); break;
        case ATOM_TYPE_INT:  *out = (uint32_t)ATOM_VAL(atom, int32_t,  i);  break;
        default:
        {
            POST_ERROR("integer operand required");
            return false;
        }
    }
    return true;
}


PRIVATE bool eval_to_i64(const atom_t *atom, int64_t *out)
{
    if (!atom || !out) return false;

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL: *out = (int64_t)ATOM_VAL(atom, int32_t, i);  break;
        case ATOM_TYPE_BYTE: *out = (int64_t)ATOM_VAL(atom, uint8_t,  b);  break;
        case ATOM_TYPE_UINT: *out = (int64_t)ATOM_VAL(atom, uint32_t, ui); break;
        case ATOM_TYPE_INT:  *out = (int64_t)ATOM_VAL(atom, int32_t,  i);  break;
        default:
        {
            POST_ERROR("integer operand required");
            return false;
        }
    }
    return true;
}


// INT if it fits, else UINT if it fits, else FLOAT.
PRIVATE atom_t *eval_from_i64(eval_context_t *E, int64_t v)
{
    if (v >= INT32_MIN && v <= INT32_MAX)
    {
        atom_t *a = eval_new_atom(E);
        if (a) { a->type = ATOM_TYPE_INT; a->data.i = (int32_t)v; }
        return a;
    }
    if (v >= 0 && v <= (int64_t)UINT32_MAX)
    {
        atom_t *a = eval_new_atom(E);
        if (a) { a->type = ATOM_TYPE_UINT; a->data.ui = (uint32_t)v; }
        return a;
    }
    return eval_from_double(E, (double)v);
}


PRIVATE bool eval_store_through(const atom_t *dst, const atom_t *src)
{
    volatile void *p = dst->data.ptr;

    switch (dst->type)
    {
        case ATOM_TYPE_BYTE:  { uint32_t u; if (!eval_to_u32(src, &u))    return false; *(volatile uint8_t  *)p = (uint8_t)u;  return true; }
        case ATOM_TYPE_UINT:  { uint32_t u; if (!eval_to_u32(src, &u))    return false; *(volatile uint32_t *)p = u;           return true; }
        case ATOM_TYPE_INT:   { int64_t  i; if (!eval_to_i64(src, &i))    return false; *(volatile int32_t  *)p = (int32_t)i;  return true; }
        case ATOM_TYPE_FLOAT: { double   d; if (!eval_to_double(src, &d)) return false; *(volatile FLOAT_TYPE *)p = d;         return true; }
        default: POST_ERROR("can't assign through pointer"); return false;
    }
}

// Boolean helper: treat non-zero as true.
PRIVATE bool eval_to_bool(const atom_t *a)
{
    if (!a) return false;

    switch (a->type)
    {
        case ATOM_TYPE_BOOL:  return ATOM_VAL(a, int32_t,    i)  != 0;
        case ATOM_TYPE_INT:   return ATOM_VAL(a, int32_t,    i)  != 0;
        case ATOM_TYPE_UINT:  return ATOM_VAL(a, uint32_t,   ui) != 0;
        case ATOM_TYPE_BYTE:  return ATOM_VAL(a, uint8_t,    b)  != 0;
        case ATOM_TYPE_FLOAT: return ATOM_VAL(a, FLOAT_TYPE, f)  != 0.0;
        default:              return false;
    }
}


PRIVATE atom_t *eval_bool(eval_context_t *E, bool b)
{
    atom_t *r = eval_new_atom(E);
    if (r) { r->type = ATOM_TYPE_BOOL; r->data.i = b ? 1 : 0; }
    return r;
}


// -----------------------------------------------------------------------------
// Forward declaration
// -----------------------------------------------------------------------------
PRIVATE atom_t *eval_expr(eval_context_t *E, const expression_t *expr);


// Evaluate a child that may be an atom_t* or an expression_t*.
// (Both structs start with magic_t.)
PRIVATE atom_t *eval_child(eval_context_t *E, const atom_t *child)
{
    if (!child) return NULL;

    if (*(const magic_t *)child == EXPR_MAGIC)
    {
        return eval_expr(E, (const expression_t *)child);
    }
    return eval_resolve_atom(E, child);
}


// -----------------------------------------------------------------------------
// Unary operators (operand already evaluated)
// -----------------------------------------------------------------------------
PRIVATE atom_t *eval_unary(eval_context_t *E, operator_t op, const atom_t *rhs)
{
    switch (op)
    {
        case OP_SUB:                // parser's unary minus
        case OP_NEG:
        case OP_POS:
        {
            double v;
            if (!eval_to_double(rhs, &v)) return NULL;

            if (op != OP_POS) v = -v;

            return eval_from_double(E, v);
        }

        case OP_NOT:
            return eval_bool(E, !eval_to_bool(rhs));

        case OP_BITNOT:
        {
            uint32_t u;
            if (!eval_to_u32(rhs, &u)) return NULL;

            atom_t *r = eval_new_atom(E);
            if (!r) return NULL;

            if (rhs->type == ATOM_TYPE_INT) { r->type = ATOM_TYPE_INT;  r->data.i  = ~u; }
            else                            { r->type = ATOM_TYPE_UINT; r->data.ui = ~u; }
            return r;
        }

        default:
            POST_ERROR("unsupported unary operator %d", op);
            return NULL;
    }
}


// -----------------------------------------------------------------------------
// Binary operators (both operands already evaluated)
// -----------------------------------------------------------------------------
PRIVATE atom_t *eval_binary(eval_context_t *E, operator_t op, const atom_t *lhs, const atom_t *rhs)
{
    switch (op)
    {
        // Arithmetic
        case OP_ADD:
        case OP_SUB:
        case OP_MUL:
        case OP_DIV:
        {
            double lv, rv;
            if (!eval_to_double(lhs, &lv)) return NULL;
            if (!eval_to_double(rhs, &rv)) return NULL;

            double r = 0.0;

            switch (op)
            {
                case OP_ADD: r = lv + rv; break;
                case OP_SUB: r = lv - rv; break;
                case OP_MUL: r = lv * rv; break;
                default:
                    if (rv == 0.0)
                    {
                        POST_ERROR("divide by zero");
                        return NULL;
                    }
                    r = lv / rv;
                    break;
            }

            return eval_from_double(E, r);
        }

        case OP_MOD:
        {
            int64_t lv, rv;
            if (!eval_to_i64(lhs, &lv)) return NULL;
            if (!eval_to_i64(rhs, &rv)) return NULL;

            if (rv == 0)
            {
                POST_ERROR("modulo by zero");
                return NULL;
            }
            return eval_from_i64(E, lv % rv);       // 64-bit: INT32_MIN % -1 is safe
        }

        case OP_SHL:
        case OP_SHR:
        {
            uint32_t v, s;
            if (!eval_to_u32(lhs, &v)) return NULL;
            if (!eval_to_u32(rhs, &s)) return NULL;

            if (s >= 32)
            {
                POST_ERROR("shift count out of range");
                return NULL;
            }

            atom_t *r = eval_new_atom(E);
            if (!r) return NULL;

            r->type = ATOM_TYPE_UINT;
            r->data.ui = (op == OP_SHL) ? (v << s) : (v >> s);
            return r;
        }

        // Relational
        case OP_LT:
        case OP_LE:
        case OP_GT:
        case OP_GE:
        case OP_EQ:
        case OP_NE:
        {
            double lv, rv;
            if (!eval_to_double(lhs, &lv)) return NULL;
            if (!eval_to_double(rhs, &rv)) return NULL;

            bool b = false;

            switch (op)
            {
                case OP_LT: b = (lv <  rv); break;
                case OP_LE: b = (lv <= rv); break;
                case OP_GT: b = (lv >  rv); break;
                case OP_GE: b = (lv >= rv); break;
                case OP_EQ: b = (lv == rv); break;
                default:    b = (lv != rv); break;
            }
            return eval_bool(E, b);
        }

        case OP_AND:
        case OP_XOR:
        case OP_OR:
        {
            uint32_t lv, rv;
            if (!eval_to_u32(lhs, &lv)) return NULL;
            if (!eval_to_u32(rhs, &rv)) return NULL;

            atom_t *r = eval_new_atom(E);
            if (!r) return NULL;

            r->type = ATOM_TYPE_UINT;

            switch (op)
            {
                case OP_AND: r->data.ui = lv & rv; break;
                case OP_XOR: r->data.ui = lv ^ rv; break;
                default:     r->data.ui = lv | rv; break;
            }
            return r;
        }

        default:
            POST_ERROR("unsupported operator %d", op);
            return NULL;
    }
}


PRIVATE bool is_assign_op(operator_t op)
{
    switch (op)
    {
        case OP_ASSIGN:
        case OP_ADD_ASSIGN: case OP_SUB_ASSIGN: case OP_MUL_ASSIGN:
        case OP_DIV_ASSIGN: case OP_MOD_ASSIGN:
        case OP_SHL_ASSIGN: case OP_SHR_ASSIGN:
        case OP_AND_ASSIGN: case OP_XOR_ASSIGN: case OP_OR_ASSIGN:
            return true;

        default: return false;
    }
}


PRIVATE operator_t compound_base_op(operator_t op)
{
    switch (op)
    {
        case OP_ADD_ASSIGN: return OP_ADD;
        case OP_SUB_ASSIGN: return OP_SUB;
        case OP_MUL_ASSIGN: return OP_MUL;
        case OP_DIV_ASSIGN: return OP_DIV;
        case OP_MOD_ASSIGN: return OP_MOD;
        case OP_SHL_ASSIGN: return OP_SHL;
        case OP_SHR_ASSIGN: return OP_SHR;
        case OP_AND_ASSIGN: return OP_AND;
        case OP_XOR_ASSIGN: return OP_XOR;
        case OP_OR_ASSIGN:  return OP_OR;
        default:            return OP_UNKNOWN;
    }
}


// Assignment: lhs is an existing VARIABLE, or an undefined WORD (creates it).
// The lhs is never evaluated as a value; the rhs is evaluated once.
PRIVATE atom_t *eval_assign(eval_context_t *E, const expression_t *expr)
{
    const atom_t *target = expr->lhs;

    if (!target || (target->type != ATOM_TYPE_VARIABLE && target->type != ATOM_TYPE_WORD))
    {
        POST_ERROR("assignment requires variable lhs");
        return NULL;
    }

    variable_t *var = NULL;

    if (target->type == ATOM_TYPE_VARIABLE)
    {
        var = (variable_t *)target->data.ptr;

        if (!var)
        {
            POST_ERROR("NULL variable in assignment");
            return NULL;
        }
    }

    if (var && (var->atom.flags & ATOM_FLAG_IS_READONLY))
    {
        POST_ERROR("variable is read-only");
        return NULL;
    }

    atom_t *src = eval_child(E, expr->rhs);
    if (!src) return NULL;

    if (expr->op != OP_ASSIGN)
    {
        if (!var)
        {
            POST_ERROR("compound assignment to undefined variable");
            return NULL;
        }

        atom_t *cur = eval_value(E, &var->atom);
        if (!cur) return NULL;

        src = eval_binary(E, compound_base_op(expr->op), cur, src);
        if (!src) return NULL;
    }

    if (var)
    {
        if (var->set_function) { var->set_function(var, src); }
        else if (var->atom.flags & ATOM_FLAG_IS_POINTER)     // live variable: write the target
        {
            if (!eval_store_through(&var->atom, src)) return NULL;
            return eval_value(E, &var->atom);
        }
    }

    atom_t value;
    if (!eval_copy_atom(&value, src, true)) return NULL;

    if (var)
    {
        Atom_Copy(&var->atom, &value);
        return &var->atom;
    }

    Var_Set(target->data.word, &value);             // creates the variable
    var = Var_Get(target->data.word);

    if (!var)
    {
        POST_ERROR("can't create variable '%s'", target->data.word);
        return NULL;
    }
    return &var->atom;
}


// Logical && and || with short-circuit evaluation.
PRIVATE atom_t *eval_logical(eval_context_t *E, const expression_t *expr)
{
    atom_t *lhs = eval_child(E, expr->lhs);
    if (!lhs) return NULL;

    bool lb = eval_to_bool(lhs);

    if (expr->op == OP_LAND && !lb) return eval_bool(E, false);
    if (expr->op == OP_LOR  &&  lb) return eval_bool(E, true);

    atom_t *rhs = eval_child(E, expr->rhs);
    if (!rhs) return NULL;

    return eval_bool(E, eval_to_bool(rhs));
}


// -----------------------------------------------------------------------------
// Command expression: lhs = command atom, args = expr_list_t*
// -----------------------------------------------------------------------------
PRIVATE atom_t *eval_command(eval_context_t *E, const expression_t *expr)
{
    const atom_t *cmd_atom = expr->lhs;

    if (!cmd_atom || cmd_atom->type != ATOM_TYPE_COMMAND)
    {
        POST_ERROR("command expression without command atom");
        return NULL;
    }

    command_t *cmd = (command_t *)cmd_atom->data.ptr;

    if (!cmd)
    {
        POST_ERROR("NULL command pointer");
        return NULL;
    }

    // Count arguments
    size_t count = 0;
    for (const expr_list_t *arg = expr->args; arg; arg = arg->next)
        ++count;

    // Allocate argument array
    atom_t *params = NULL;

    if (count)
    {
        params = Balloc(E->heap, sizeof(atom_t) * count);

        if (!params)
        {
            POST_ERROR("Out of memory (command params)");
            return NULL;
        }
    }

    // Evaluate arguments
    size_t idx = 0;
    for (const expr_list_t *arg = expr->args; arg; arg = arg->next, ++idx)
    {
        atom_t *val = eval_child(E, (const atom_t *)arg->expr);

        if (!val)
        {
            POST_ERROR("command arg failed");
            return NULL;
        }

        if (!eval_copy_atom(&params[idx], val, false))
            return NULL;
    }

    // NEW: commands return a value
    atom_t *ret = Command_Run(E->heap, cmd, count, params);

    if (!ret)
    {
        // Command returned nothing → UNDEFINED atom
        ret = eval_new_atom(E);
        if (!ret) return NULL;
    }

    // Store return value in expression node
    ((expression_t *)expr)->ret = ret;

    return ret;
}
// PRIVATE atom_t *eval_command(eval_context_t *E, const expression_t *expr)
// {
//     const atom_t *cmd_atom = expr->lhs;

//     if (!cmd_atom || cmd_atom->type != ATOM_TYPE_COMMAND)
//     {
//         POST_ERROR("command expression without command atom");
//         return NULL;
//     }

//     command_t *cmd = (command_t *)cmd_atom->data.ptr;

//     if (!cmd)
//     {
//         POST_ERROR("NULL command pointer");
//         return NULL;
//     }

//     size_t count = 0;
//     for (const expr_list_t *arg = expr->args; arg; arg = arg->next)
//         ++count;

//     atom_t *params = NULL;

//     if (count)
//     {
//         params = Balloc(E->heap, sizeof(atom_t) * count);

//         if (!params)
//         {
//             POST_ERROR("Out of memory (command params)");
//             return NULL;
//         }
//     }

//     size_t idx = 0;
//     for (const expr_list_t *arg = expr->args; arg; arg = arg->next, ++idx)
//     {
//         atom_t *val = eval_child(E, (const atom_t *)arg->expr);     // may be a bare atom

//         if (!val)
//         {
//             POST_ERROR("command arg failed");
//             return NULL;
//         }

//         if (!eval_copy_atom(&params[idx], val, false)) return NULL;
//     }

//     Command_Run(cmd, count, params);

//     return eval_new_atom(E);        // commands have no value: UNDEFINED atom
// }


// -----------------------------------------------------------------------------
// Core expression evaluator
// -----------------------------------------------------------------------------
PRIVATE atom_t *eval_expr(eval_context_t *E, const expression_t *expr)
{
    if (!expr)
    {
        POST_ERROR("null expression");
        return NULL;
    }

    operator_t op = expr->op;

    if (op == OP_COMMAND)
    {
        atom_t* result = eval_command(E, expr);
        return result;
    }

    if (is_assign_op(op))              return eval_assign(E, expr);
    if (op == OP_LAND || op == OP_LOR) return eval_logical(E, expr);

    if (!expr->lhs)                     // unary: rhs holds the operand
    {
        atom_t *rhs = eval_child(E, expr->rhs);

        if (!rhs)
        {
            if (!expr->rhs) POST_ERROR("unary operator missing operand");
            return NULL;                // otherwise the failed child already reported
        }
        return eval_unary(E, op, rhs);
    }

    if (!expr->rhs)
    {
        POST_ERROR("binary operator missing operand");
        return NULL;
    }

    atom_t *lhs = eval_child(E, expr->lhs);
    if (!lhs) return NULL;

    atom_t *rhs = eval_child(E, expr->rhs);
    if (!rhs) return NULL;

    return eval_binary(E, op, lhs, rhs);
}


// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

PUBLIC atom_t *Eval_Expression(balloc_h heap, const expression_t *expr)
{
    eval_context_t E = { .heap = heap };
    return eval_child(&E, (const atom_t *)expr);        // may be a bare atom
}


PUBLIC atom_t* Eval_Expr_List(balloc_h heap, const expr_list_t *list)
{
    eval_context_t E = { .heap = heap };
    atom_t* last = NULL;

    while (list)
    {
        last = eval_child(&E, (const atom_t *)list->expr);

        if (!last) return NULL;                         // stop at first failure

        list = list->next;
    }
    return last;    // value of the last expression
}

// End of file: evaluator.c
