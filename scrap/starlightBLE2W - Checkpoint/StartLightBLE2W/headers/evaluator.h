// File: evaluator.h

#ifndef EVALUATOR_H
#define EVALUATOR_H

#include "atom.h"
#include "balloc.h"
#include "parser.h"

extern atom_t *Eval_Expression(balloc_h heap, const expression_t *expr);
extern atom_t *Eval_Expr_List(balloc_h heap, const expr_list_t *list);

#endif // EVALUATOR_H

// End of file: evaluator.h
