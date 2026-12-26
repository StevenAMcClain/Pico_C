// File: parser.h

#ifndef PARSER_H
#define PARSER_H

#include "atom.h"
#include "context.h"

#define PREC_UNARY      90      // Binds tighter than * and /.
#define MAX_PARSE_DEPTH 16      // Recursion limit (protects the MCU stack).
#define MAX_PARSE_OPS   32      // Binary operators per statement (limits tree height).

typedef struct parser
{
    context_t* context;  // heap, etc.
    atom_t *cur;         // current atom
    int depth;           // current recursion depth (shared by nested lists)
    int ops;             // binary operators in this statement

} parser_t;


extern atom_t* Expr_List_Build(context_t* context, atom_t* first_atom);

// Public helpers for custom command argument parsers.
extern atom_t* Parser_Parse_Expression(parser_t* parser, int rbp);
extern void Parser_Next(parser_t* parser);

#endif // PARSER_H


// End of file: parser.h
