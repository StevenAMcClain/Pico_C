// File: parser.h

#ifndef PARSER_H
#define PARSER_H

#include "atom.h"
#include "balloc.h"
#include "magic.h"

typedef struct expression
{
    magic_t magic;      // identify expression_t

    atom_t* lhs;          // command atom OR normal lhs
    operator_t op;        // OP_COMMAND or normal operator
    atom_t* rhs;          // normal RHS OR NULL for command

    struct expr_list* args;    // NEW: only used when op == OP_COMMAND
    atom_t *ret;     // command return value (NULL until evaluator fills it)

} expression_t;

typedef struct expr_list
{
    struct expr_list* next;

    expression_t* expr;

} expr_list_t;


extern expr_list_t *Expr_List_Build(balloc_h heap, atom_t *first_atom);
extern void Expr_List_Dump(const expr_list_t* expr_list);

#endif // PARSER_H

// End of file: parser.h
