// File: parser.c

#include "common.h"
#include "parser.h"

#include <stdio.h>

#include "atom.h"
#include "command.h"
#include "debug.h"
#include "error.h"
#include "lexer.h"

// ----------------------------
// Pratt Parser using atom_t directly
// ----------------------------

#define PREC_UNARY      90      // Binds tighter than * and /.
#define MAX_PARSE_DEPTH 16      // Recursion limit (protects the MCU stack).

typedef struct
{
    atom_t *cur;        // current atom
    balloc_h heap;      // same heap as lexer
    int depth;          // current recursion depth (shared by nested lists)

} parser_t;


PRIVATE expression_t *parse_expression(parser_t *P, int rbp);
PRIVATE void parse_list(parser_t *P, expr_list_t **head, expr_list_t **tail);

// ----------------------------
// Utility: advance atom
//
PRIVATE void next_atom(parser_t *P)
{
    if (P->cur && P->cur->link) { P->cur = RLINK_PTR(P->cur, P->cur->link); }
    else                        { P->cur = NULL; }
}


PRIVATE bool is_punct(const atom_t *a, char c)
{
    return a && a->type == ATOM_TYPE_PUNCTUATION && a->data.word[0] == c;
}


// Comma is NOT a list terminator.
// Only ')' and ';' terminate lists.
PRIVATE bool ends_list(const atom_t *a)
{
    if (!a) return true;

    if (a->type != ATOM_TYPE_PUNCTUATION)
        return false;

    char c = a->data.word[0];
    return (c == ')' || c == ';');
}


// ----------------------------
// Operator precedence
// (unknown operators return 0, which ends the expression at the top level)
//
PRIVATE int precedence(operator_t op)
{
    switch (op)
    {
        // Postfix / primary (if ever used as operators)
        case OP_CALL:      // ()
        case OP_INDEX:     // []
        case OP_MEMBER:    // .
            return 100;

        // Unary (handled in nud, but precedence needed for chaining)
        case OP_NEG:       // unary -
        case OP_POS:       // unary +
        case OP_NOT:       // !
        case OP_BITNOT:    // ~
            return 90;

        // Multiplicative
        case OP_MUL:
        case OP_DIV:
        case OP_MOD:
            return 80;

        // Additive
        case OP_ADD:
        case OP_SUB:
            return 70;

        // Shift
        case OP_SHL:
        case OP_SHR:
            return 60;

        // Relational
        case OP_LT:
        case OP_LE:
        case OP_GT:
        case OP_GE:
            return 50;

        // Equality
        case OP_EQ:
        case OP_NE:
            return 40;

        // Bitwise
        case OP_AND:
            return 35;
        case OP_XOR:
            return 34;
        case OP_OR:
            return 33;

        // Logical
        case OP_LAND:
            return 30;
        case OP_LOR:
            return 20;

        // Assignment (lowest)
        case OP_ASSIGN:
        case OP_ADD_ASSIGN:
        case OP_SUB_ASSIGN:
        case OP_MUL_ASSIGN:
        case OP_DIV_ASSIGN:
        case OP_SHL_ASSIGN:
        case OP_SHR_ASSIGN:
        case OP_AND_ASSIGN:
        case OP_XOR_ASSIGN:
        case OP_OR_ASSIGN:
        case OP_MOD_ASSIGN:
            return 10;

        default:
            return 0;
    }
}


// ----------------------------
// Allocate expression_t
//
PRIVATE expression_t *new_expr(parser_t *P)
{
    expression_t *expr = Ballocz(P->heap, sizeof(expression_t));

    if (expr)
    {
        expr->magic = EXPR_MAGIC;
    }
    else { POST_ERROR("Out of memory (expression)"); }

    return expr;
}


// NOTE: relies on 'magic' being the first member of expression_t and on
// atom_t being at least as large as that member.
PRIVATE bool is_expr(const void *expr)
{
    return expr && ((const expression_t *)expr)->magic == EXPR_MAGIC;
}


// ----------------------------
// NUD: prefix / primary
//
// On entry P->cur already points PAST 'a' (parse_expression advanced).
//
PRIVATE atom_t *nud_atom(parser_t *parser, atom_t *atom)
{
    if (!atom)
    {
        POST_ERROR("Unexpected end of expression");
        return NULL;
    }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
        case ATOM_TYPE_INT:
        case ATOM_TYPE_UINT:
        case ATOM_TYPE_FLOAT:
        case ATOM_TYPE_BYTE:
        case ATOM_TYPE_WORD:
        case ATOM_TYPE_RSTRING:
        case ATOM_TYPE_STRING:
        case ATOM_TYPE_VARIABLE:
        {
            return atom;
        }

        case ATOM_TYPE_OPERATOR:
        {
            switch (atom->data.op)
            {
                case OP_SUB:    // unary -
                case OP_NEG:
                {
                    expression_t *expr = new_expr(parser);
                    if (!expr) return NULL;

                    expr->lhs = NULL;
                    expr->op  = OP_NEG;
                    expr->rhs = (atom_t *)parse_expression(parser, PREC_UNARY);

                    if (!expr->rhs) return NULL;

                    return (atom_t *)expr;
                }

                case OP_ADD:    // unary +
                case OP_POS:
                {
                    expression_t *expr = new_expr(parser);
                    if (!expr) return NULL;

                    expr->lhs = NULL;
                    expr->op  = OP_POS;
                    expr->rhs = (atom_t *)parse_expression(parser, PREC_UNARY);

                    if (!expr->rhs) return NULL;

                    return (atom_t *)expr;
                }

                case OP_NOT:    // !
                {
                    expression_t *expr = new_expr(parser);
                    if (!expr) return NULL;

                    expr->lhs = NULL;
                    expr->op  = OP_NOT;
                    expr->rhs = (atom_t *)parse_expression(parser, PREC_UNARY);

                    if (!expr->rhs) return NULL;

                    return (atom_t *)expr;
                }

                case OP_BITNOT: // ~
                {
                    expression_t *expr = new_expr(parser);
                    if (!expr) return NULL;

                    expr->lhs = NULL;
                    expr->op  = OP_BITNOT;
                    expr->rhs = (atom_t *)parse_expression(parser, PREC_UNARY);

                    if (!expr->rhs) return NULL;

                    return (atom_t *)expr;
                }

                default:
                    break;
            }
            break;
        }
        case ATOM_TYPE_PUNCTUATION:
        {
            if (atom->data.word[0] == '(')
            {
                // P->cur already points at first inner atom
                expression_t *inner = parse_expression(parser, 0);

                if (!inner) return NULL;        // error already posted

                if (!is_punct(parser->cur, ')'))
                {
                    POST_ERROR("Missing ')'");
                    return NULL;
                }

                next_atom(parser);                   // consume ')'
                return (atom_t *)inner;
            }
            break;
        }
        case ATOM_TYPE_COMMAND:
        {
            expression_t *expr = new_expr(parser);
            if (!expr) return NULL;

            expr->lhs = atom;          // command atom
            expr->op  = OP_COMMAND;
            expr->rhs = NULL;          // unused for commands
            expr->ret = NULL;          // NEW: return value slot

            expr->args = NULL;
            expr_list_t *tail = NULL;

            // Optional argument
            if (parser->cur && !ends_list(parser->cur))
            {
                // If argument begins with comma, skip comma and parse list
                if (parser->cur->type == ATOM_TYPE_OPERATOR &&
                    parser->cur->data.word[0] == ',')
                {
                    next_atom(parser);
                    parse_list(parser, &expr->args, &tail);
                }
                else
                {
                    atom_t *first_arg = parser->cur;
                    next_atom(parser);

                    // If comma follows → list
                    if (parser->cur &&
                        parser->cur->type == ATOM_TYPE_OPERATOR &&
                        parser->cur->data.word[0] == ',')
                    {
                        expr_list_t *head = Ballocz(parser->heap, sizeof(expr_list_t));
                        if (!head) return NULL;

                        head->expr = (expression_t *)first_arg;
                        head->next = NIL;

                        expr->args = head;
                        tail = head;

                        next_atom(parser);
                        parse_list(parser, &expr->args, &tail);
                    }
                    else
                    {
                        // Single argument only
                        expr_list_t *node = Ballocz(parser->heap, sizeof(expr_list_t));
                        if (!node) return NULL;

                        node->expr = (expression_t *)first_arg;
                        node->next = NIL;

                        expr->args = node;
                    }
                }
            }

            // Command now behaves like an expression and may return a value.
            return (atom_t *)expr;
        }
        // case ATOM_TYPE_COMMAND:
        // {
        //     expression_t *expr = new_expr(parser);
        //     if (!expr) return NULL;

        //     expr->lhs = atom;          // command atom
        //     expr->op  = OP_COMMAND;
        //     expr->rhs = NULL;          // unused

        //     expr->args = NULL;
        //     expr_list_t *tail = NULL;

        //     // Optional argument
        //     if (parser->cur && !ends_list(parser->cur))
        //     {
        //         // If argument begins with comma, skip comma and parse list
        //         if (parser->cur->type == ATOM_TYPE_OPERATOR &&
        //             parser->cur->data.word[0] == ',')
        //         {
        //             next_atom(parser);
        //             parse_list(parser, &expr->args, &tail);
        //         }
        //         else
        //         {
        //             // Single atom or comma‑list
        //             atom_t *first_arg = parser->cur;

        //             next_atom(parser);

        //             // Check if comma follows → list
        //             if (parser->cur &&
        //                 parser->cur->type == ATOM_TYPE_OPERATOR &&
        //                 parser->cur->data.word[0] == ',')
        //             {
        //                 // Build list starting with first_arg
        //                 expr_list_t *head = Ballocz(parser->heap, sizeof(expr_list_t));
        //                 if (!head) return NULL;

        //                 head->expr = (expression_t *)first_arg;
        //                 head->next = NIL;

        //                 expr->args = head;
        //                 tail = head;

        //                 next_atom(parser); // skip comma
        //                 parse_list(parser, &expr->args, &tail);
        //             }
        //             else
        //             {
        //                 // Single argument only
        //                 expr_list_t *node = Ballocz(parser->heap, sizeof(expr_list_t));
        //                 if (!node) return NULL;

        //                 node->expr = (expression_t *)first_arg;
        //                 node->next = NIL;

        //                 expr->args = node;
        //             }
        //         }
        //     }

        //     return (atom_t *)expr;
        // }
        // case ATOM_TYPE_COMMAND:
        // {
        //     expression_t *expr = new_expr(parser);
        //     if (!expr) return NULL;

        //     expr_list_t *tail = NIL;

        //     expr->lhs = atom;                      // command atom
        //     expr->op  = OP_COMMAND;
        //     expr->rhs = NULL;                   // commands don't use rhs

        //     // Arguments share this parser: the cursor and depth carry over,
        //     // and parsing stops at the first non-'(' punctuation (',' ';' ')').
        //     parse_list(parser, &expr->args, &tail);

        //     return (atom_t *)expr;
        // }
        default:
        {
            POST_ERROR("Unknown atom type: %d", atom->type);
            return NULL;
        }
    }

    POST_ERROR("Unexpected token in nud");
    return NULL;
}


// ----------------------------
// LED: infix operator
//
PRIVATE expression_t *led(parser_t *P, atom_t *op_atom, atom_t *left)
{
    operator_t op = op_atom->data.op;
    int lbp = precedence(op);

    next_atom(P);

    expression_t *expr = new_expr(P);
    if (!expr) return NULL;

    expr->lhs = left;
    expr->op  = op;

    // RHS may be atom or expression
    expr->rhs = (atom_t *)parse_expression(P, lbp);

    if (!expr->rhs) return NULL;

    return expr;
}


// ----------------------------
// Main Pratt expression parser
//
PRIVATE expression_t *parse_expression(parser_t *P, int rbp)
{
    if (P->depth >= MAX_PARSE_DEPTH)
    {
        POST_ERROR("Expression nested too deeply");
        return NULL;
    }

    atom_t *tok = P->cur;
    next_atom(P);                               // always consumes at least one atom

    ++P->depth;

    atom_t *left = nud_atom(P, tok);

    while (left && P->cur && P->cur->type == ATOM_TYPE_OPERATOR)
    {
        operator_t op = P->cur->data.op;
        int lbp = precedence(op);

        if (lbp <= rbp)
            break;

        left = (atom_t *)led(P, P->cur, left);
    }

    --P->depth;

    return (expression_t *)left;
}



// New list parser: element (',' element)*
// Produces expr_list_t of ATOM nodes only.
PRIVATE void parse_list(parser_t *P, expr_list_t **head, expr_list_t **tail)
{
    while (P->cur && !ends_list(P->cur))
    {
        atom_t *a = P->cur;

        // Wrap atom in list node
        expr_list_t *node = Ballocz(P->heap, sizeof(expr_list_t));
        if (!node) { POST_ERROR("Out of memory (list)"); return; }

        node->expr = (expression_t *)a;   // store atom directly
        node->next = NIL;

        if (*tail) (*tail)->next = node;
        else       *head = node;

        *tail = node;

        next_atom(P);

        // If next is comma, skip it and continue
        if (P->cur && P->cur->type == ATOM_TYPE_OPERATOR &&
            P->cur->data.word[0] == ',')
        {
            next_atom(P);
            continue;
        }

        // Otherwise list ends
        break;
    }
}

// ----------------------------
// Comma-separated expression list.
// Stops at end of atoms or at punctuation other than '('.
// Terminates because parse_expression always consumes at least one atom.
//
// PRIVATE void parse_list(parser_t *P, expr_list_t **head, expr_list_t **tail)
// {
//     while (P->cur && !ends_list(P->cur))
//     {
//         expression_t *expr = parse_expression(P, 0);

//         if (expr)
//         {
//             expr_list_t *node = Ballocz(P->heap, sizeof(expr_list_t));

//             if (!node)
//             {
//                 POST_ERROR("Out of memory (expression list)");
//                 return;
//             }

//             node->expr = expr;
//             node->next = NIL;

//             if (*tail) { (*tail)->next = node; }
//             else       { *head = node; }
//             *tail = node;
//         }

//         if (is_punct(P->cur, ',')) next_atom(P);    // skip separator
//     }
// }


// ----------------------------
// Entry point
// ----------------------------

PUBLIC expr_list_t *Expr_List_Build(balloc_h heap, atom_t *first_atom)
{
    parser_t P = {
        .cur   = first_atom,
        .heap  = heap,
        .depth = 0
    };

    expr_list_t *result = NIL;
    expr_list_t *tail   = NIL;

    while (P.cur)
    {
        // Command or list or single atom
        expr_list_t *node = Ballocz(heap, sizeof(expr_list_t));
        if (!node) { POST_ERROR("Out of memory"); break; }

        // Commands handled in nud_atom()
        expression_t *expr = parse_expression(&P, 0);
        node->expr = expr;
        node->next = NIL;

        if (tail) tail->next = node;
        else      result = node;

        tail = node;

        // Skip semicolon if present
        if (P.cur && is_punct(P.cur, ';'))
            next_atom(&P);
    }

    return result;
}

// PUBLIC expr_list_t *Expr_List_Build(balloc_h heap, atom_t *first_atom)
// {
//     expr_list_t *expr_first = NIL;
//     expr_list_t *expr_last  = NIL;

//     parser_t P =
//     {
//         .cur   = first_atom,
//         .heap  = heap,
//         .depth = 0
//     };

//     while (P.cur)
//     {
//         parse_list(&P, &expr_first, &expr_last);

//         if (P.cur)          // stopped on punctuation
//         {
//             if (!is_punct(P.cur, ';'))
//             {
//                 POST_ERROR("Unexpected '%c'", P.cur->data.word[0]);
//             }
//             next_atom(&P);  // consume it so we always make progress
//         }
//     }
//     return expr_first;
// }


// ----------------------------
// Expression Dump Utilities
// ----------------------------

PRIVATE void expr_indent(int depth)
{
    while (depth-- > 0) printf("   ");
}


PRIVATE void dump_atom(const atom_t *atom, int depth)
{
    expr_indent(depth);

    if (!atom)
    {
        printf("(null atom)\n");
        return;
    }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
        {
            printf("BOOL(%s)\n", (atom->data.i) ? "true" : "false");
            break;
        }
        case ATOM_TYPE_INT:
        {
            printf("INT(%d)\n", (int)atom->data.i);
            break;
        }
        case ATOM_TYPE_UINT:
        {
            printf("UINT(%u)\n", (unsigned int)atom->data.ui);
            break;
        }
        case ATOM_TYPE_FLOAT:
        {
            printf("FLOAT(%f)\n", (double)atom->data.f);
            break;
        }
        case ATOM_TYPE_BYTE:
        {
            printf("BYTE(%u)\n", (unsigned int)atom->data.b);
            break;
        }
        case ATOM_TYPE_WORD:
        {
            printf("WORD(%s)\n", atom->data.word);
            break;
        }
        case ATOM_TYPE_PUNCTUATION:
        {
            printf("PUNCT(%s)\n", atom->data.word);
            break;
        }
        case ATOM_TYPE_COMMAND:
        {
            volatile command_t* cmd = atom->data.ptr;
            printf("COMMAND(%s)\n", (cmd) ? cmd->name : "???");
            break;
        }
        case ATOM_TYPE_OPERATOR:
        {
            printf("OP(%s)\n", Operator_String(atom->data.op));
            break;
        }
        case ATOM_TYPE_RSTRING:
        {
            printf("RSTRING(%s)\n", (char *)RLINK_PTR(atom, atom->data.rptr));
            break;
        }
        case ATOM_TYPE_STRING:
        {
            printf("STRING(%s)\n", (const char *)atom->data.ptr);
            break;
        }
        default:
        {
            printf("ATOM(type=%d)\n", atom->type);
            break;
        }
    }
}

PRIVATE void dump_expr(const expression_t *expr, int depth);

// Dump a node that may be an atom_t* or an expression_t* (or NULL).
PRIVATE void dump_child(const atom_t *child, const char *null_label, int depth)
{
    if (!child)
    {
        expr_indent(depth);
        printf("%s\n", null_label);     // e.g. unary minus has lhs == NULL
    }
    else if (is_expr(child)) { dump_expr((const expression_t *)child, depth); }
    else                     { dump_atom(child, depth); }
}

PRIVATE void dump_expr(const expression_t *expr, int depth)
{
    if (!expr)
    {
        expr_indent(depth);
        printf("(null expr)\n");
        return;
    }

    if (expr->op == OP_COMMAND)
    {
        dump_atom(expr->lhs, depth);    // prints COMMAND(name)

        for (const expr_list_t *arg = expr->args; arg; arg = arg->next)
        {
            dump_child((const atom_t *)arg->expr, "(null arg)", depth + 1);
        }
    }
    else
    {
        expr_indent(depth);
        printf("EXPR(op=%s)\n", Operator_String(expr->op));

        dump_child(expr->lhs, "(null lhs)", depth + 1);
        dump_child(expr->rhs, "(null rhs)", depth + 1);
    }
}

PRIVATE void expression_dump(const expression_t *expr)
{
    printf("=== Expression Dump ===\n");
    dump_child((const atom_t *)expr, "(null expr)", 0);     // may be a bare atom
    printf("=======================\n");
}


// ----------------------------------------

PUBLIC void Expr_List_Dump(const expr_list_t *expr_list)
{
    while (expr_list)
    {
        expression_dump(expr_list->expr);
        expr_list = expr_list->next;
    }
}

// End of file: parser.c
