// File: pattern_lexer.h
#ifndef PATTERN_LEXER_H
#define PATTERN_LEXER_H
#include <stdbool.h>
#include "atom.h"
#include "context.h"
#include "pattern_resolver.h"

bool Pattern_Lex(context_t *context, const char *text, atom_t **out_first,
                 pattern_resolver_t resolver, void *user);
#endif
