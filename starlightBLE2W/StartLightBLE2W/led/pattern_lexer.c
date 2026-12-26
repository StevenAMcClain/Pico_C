// File: pattern_lexer.c
#include "common.h"
#include "pattern_lexer.h"
#include <ctype.h>
#include <stdint.h>
#include <limits.h>
#include <string.h>
#include "atom.h"
#include "balloc.h"
#include "error.h"
#include "operator.h"

static int digit_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool read_unsigned(const char **input, uint32_t *value)
{
    const char *p = *input;
    unsigned base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    } else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        base = 2;
        p += 2;
    } else if (p[0] == '0' && isdigit((unsigned char)p[1])) {
        base = 8;
    }
    if (digit_value(*p) < 0 || digit_value(*p) >= (int)base)
        return POST_ERROR("Pattern: invalid numeric literal");
    uint32_t n = 0;
    while (*p) {
        int d = digit_value(*p);
        if (d < 0 || d >= (int)base) break;
        if (n > (UINT32_MAX - (uint32_t)d) / base)
            return POST_ERROR("Pattern: integer literal overflow");
        n = n * base + (uint32_t)d;
        ++p;
    }
    // Reject ambiguous numeric tails such as 09, 0xFG, 12.5 or 10abc.
    if (isalnum((unsigned char)*p) || *p == '_' || *p == '.')
        return POST_ERROR("Pattern: invalid numeric tail");
    *input = p;
    *value = n;
    return true;
}

bool Pattern_Lex(context_t *context, const char *text, atom_t **out_first,
                 pattern_resolver_t resolver, void *user)
{
    if (!context || !context->heap || !text || !out_first)
        return POST_ERROR("Pattern_Lex: invalid arguments");
    *out_first = NULL;
    atom_t *tail = NULL;
    const char *p = text;
    while (*p) {
        if (isspace((unsigned char)*p)) {
            // Single pattern per call; never silently ignore a second line.
            if (*p == '\r' || *p == '\n')
                return POST_ERROR("Pattern: newline not allowed");
            ++p;
            continue;
        }
        atom_t *a = Ballocz(context->heap, sizeof(*a));
        if (!a) return POST_ERROR("Pattern: token arena exhausted");
        if (isdigit((unsigned char)*p)) {
            uint32_t value;
            if (!read_unsigned(&p, &value)) return false;
            if (value <= UINT8_MAX) {
                a->type = ATOM_TYPE_BYTE;
                a->data.b = (uint8_t)value;
            } else {
                a->type = ATOM_TYPE_UINT;
                a->data.ui = value;
            }
        } else if (isalpha((unsigned char)*p) || *p == '_') {
            char name[MAX_WORD_SIZE];
            size_t len = 0;
            do {
                if (len + 1 >= sizeof(name))
                    return POST_ERROR("Pattern: variable name too long");
                name[len++] = *p++;
            } while (isalnum((unsigned char)*p) || *p == '_');
            name[len] = '\0';
            if (!resolver)
                return POST_ERROR("Pattern: no variable resolver for '%s'", name);
            int64_t value;
            if (!resolver(name, &value, user))
                return POST_ERROR("Pattern: unknown or invalid variable '%s'", name);
            // atom_t supports signed 32-bit and unsigned 32-bit storage.
            // Index/count/step validation happens later in Pattern_Parse.
            if (value < INT32_MIN || value > (int64_t)UINT32_MAX)
                return POST_ERROR("Pattern: variable '%s' outside integer range", name);
            if (value < 0) {
                a->type = ATOM_TYPE_INT;
                a->data.i = (int32_t)value;
            } else if (value <= UINT8_MAX) {
                a->type = ATOM_TYPE_BYTE;
                a->data.b = (uint8_t)value;
            } else {
                a->type = ATOM_TYPE_UINT;
                a->data.ui = (uint32_t)value;
            }
        } else {
            char c = *p++;
            switch (c) {
                case '(' : case ')' : case '[' : case ']':
                case '.' : case ':' :
                    a->type = ATOM_TYPE_PUNCT;
                    a->data.word[0] = c;
                    a->data.word[1] = '\0';
                    break;
                case '*': case '!': case '+': case '-':
                    a->type = ATOM_TYPE_OPERATOR;
                    a->data.op = c == '*' ? OP_MUL :
                                 c == '!' ? OP_NOT :
                                 c == '+' ? OP_ADD : OP_SUB;
                    break;
                default:
                    return POST_ERROR("Pattern: unexpected character '%c'", c);
            }
        }
        if (tail) tail->next = PTR_RLINK(tail, a);
        else *out_first = a;
        tail = a;
    }
    return true;
}
