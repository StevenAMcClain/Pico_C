// File: atom.c

#include "common.h"
#include "atom.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "command.h"
#include "cmd_table.h"
#include "error.h"
#include "lexer.h"
#include "operator.h"
#include "variables.h"


// ============================================================================
//  BASIC UTILITIES
// ============================================================================

PUBLIC void Atom_Zap(atom_t* atom)
{
    if (atom) { memset(atom, 0, sizeof(atom_t)); }
}


PUBLIC void Atom_Shallow_Copy(atom_t* dest, const atom_t* src)
{
    if (src && dest) { memcpy(dest, src, sizeof(atom_t)); }
}


// Allocate a new (zeroed, UNDEFINED) atom on the eval heap.
//
PUBLIC atom_t* Atom_New(context_t* context)
{
    atom_t* atom = Balloc(context->heap, sizeof(atom_t));

    if (!atom) { return POST_ERROR("Out of memory (eval atom)"); }

    Atom_Zap(atom);

    return atom;
}


PRIVATE bool atom_copy_list(context_t* context, atom_t* dst, const atom_t* src, bool persistent)
{
    atom_t* head = NULL;
    atom_t* tail = NULL;

    for (const atom_t* item = src->data.ptr; item; item = RLINK_NEXT(item))
    {
        atom_t* copy;

        if (persistent)
        {
            if (!PSRAM_Balloc) { return POST_ERROR("Atom_Copy: PSRAM allocator unavailable"); }

            copy = Balloc(PSRAM_Balloc, sizeof(atom_t));
        }
        else { copy = Atom_New(context); }

        if (!copy) { return POST_ERROR("Atom_Copy: Out of memory copying list"); }

        if (!Atom_Copy(context, copy, item, persistent)) { return false; }

        // Build the new relative linked list.
        //
        if (tail) { tail->next = PTR_RLINK(tail, copy); }
        else      { head = copy; }

        tail = copy;
    }

    dst->data.ptr = head;

    return true;
}


PUBLIC bool Atom_Copy(context_t* context, atom_t* dst, const atom_t* src, bool persistent)
{
    if (!dst || !src || (!persistent && !context))
    {
        POST_ERROR("Atom_Copy: Invalid argument");
        return false;
    }

    // Copy the basic atom contents.
    Atom_Shallow_Copy(dst, src);

    // A copied atom must not inherit its source list linkage.
    dst->next = 0;

    switch (src->type)
    {
        case ATOM_TYPE_RSTRING:
        {
            const char* str = RLINK_PTR(src, src->data.rptr);

            if (persistent)
            {
                if (!PSRAM_Balloc) { return POST_ERROR("Atom_Copy: PSRAM allocator unavailable"); }

                size_t len = strlen(str) + 1;
                char* copy = Balloc(PSRAM_Balloc, len);

                if (!copy) { return POST_ERROR("Atom_Copy: Out of memory copying string"); }

                memcpy(copy, str, len);

                dst->type = ATOM_TYPE_STRING;
                dst->flags = ATOM_FLAG_NONE;
                dst->data.ptr = copy;
            }
            else { dst->data.rptr = PTR_RLINK(dst, str); }     // Recalculate the relative offset for the new atom.

            break;
        }
        case ATOM_TYPE_STRING:
        {
            // Persistent copies own their characters. Pointer-backed atoms
            // (NODE_NAME, MAC) stay bound to their source.
            const char* str = (const char*)src->data.ptr;

            if (!persistent || !str || (src->flags & ATOM_FLAG_IS_POINTER)) { break; }

            if (!PSRAM_Balloc) { return POST_ERROR("Atom_Copy: PSRAM allocator unavailable"); }

            size_t len = strlen(str) + 1;
            char* copy = Balloc(PSRAM_Balloc, len);

            if (!copy) { return POST_ERROR("Atom_Copy: Out of memory copying string"); }

            memcpy(copy, str, len);
            dst->data.ptr = copy;
            break;
        }
        case ATOM_TYPE_LIST:
        {
            // The list must have independent atom nodes.
            dst->data.ptr = NULL;

            return atom_copy_list(context, dst, src, persistent);
        }
        default: { break; }       // Other atom types can retain their existing value/pointer.
    }
    return true;
}



// Copy a parsed expression tree into persistent PSRAM storage.
//
// Unlike Atom_Copy(), this routine recursively copies EXPRESSION and LIST
// nodes. It intentionally rejects command-call nodes: a computed variable
// must not retain parser-heap command argument pointers or silently execute
// side-effecting commands during reactive evaluation.
PRIVATE atom_t* atom_clone_persistent(const atom_t* src)
{
    if (!src) return NULL;

    if (src->type == ATOM_TYPE_COMMAND ||
        src->type == ATOM_TYPE_KEYWORD ||
        src->type == ATOM_TYPE_SYMBOL ||
        src->type == ATOM_TYPE_ATOM ||
        src->type == ATOM_TYPE_ATT_VALUE)
    {
        POST_ERROR("Unsupported atom type in computed expression: %d", src->type);
        return NULL;
    }

    atom_t* dst = Balloc(PSRAM_Balloc, sizeof(*dst));
    if (!dst)
    {
        POST_ERROR("Out of PSRAM copying computed expression");
        return NULL;
    }

    Atom_Zap(dst);
    dst->type = src->type;
    dst->flags = src->flags;

    if (src->type == ATOM_TYPE_EXPRESSION)
    {
        if (Is_Assignment_Op(src->data.expr.op))
        {
            POST_ERROR("Assignments are not allowed in computed expressions");
            return NULL;
        }

        dst->data.expr.op = src->data.expr.op;

        if (src->data.expr.lhs)
        {
            dst->data.expr.lhs = atom_clone_persistent(src->data.expr.lhs);
            if (!dst->data.expr.lhs) return NULL;
        }

        if (src->data.expr.rhs)
        {
            dst->data.expr.rhs = atom_clone_persistent(src->data.expr.rhs);
            if (!dst->data.expr.rhs) return NULL;
        }
        return dst;
    }

    if (src->type == ATOM_TYPE_LIST)
    {
        const atom_t* item = src->data.list.head;
        atom_t* tail = NULL;

        while (item)
        {
            atom_t* copy = atom_clone_persistent(item);
            if (!copy) return NULL;

            if (tail) tail->next = PTR_RLINK(tail, copy);
            else      dst->data.list.head = copy;

            tail = copy;
            item = RLINK_NEXT(item);
        }
        return dst;
    }

    // Persistent STRING atoms must own their character storage too.
    if (src->type == ATOM_TYPE_STRING)
    {
        const char* str = (const char*)src->data.ptr;
        if (!str) return dst;

        size_t len = strlen(str) + 1;
        char* copy = Balloc(PSRAM_Balloc, len);
        if (!copy)
        {
            POST_ERROR("Out of PSRAM copying computed string");
            return NULL;
        }

        memcpy(copy, str, len);
        dst->data.ptr = copy;
        return dst;
    }

    // Leaf atoms: Atom_Copy handles relative strings and inline words.
    if (!Atom_Copy(NULL, dst, src, true)) return NULL;
    dst->next = 0;
    return dst;
}


PUBLIC atom_t* Atom_Clone_Persistent(const atom_t* src)
{
    if (!PSRAM_Balloc)
    {
        POST_ERROR("PSRAM allocator unavailable");
        return NULL;
    }

    return atom_clone_persistent(src);
}

// ============================================================================
//   RECURSIVE CLONING
// ============================================================================

PRIVATE void* clone_alloc(
    atom_clone_context_t* ctx,
    size_t size
)
{
    if (!ctx || !ctx->alloc || !size)
        return NULL;

    return ctx->alloc(ctx->user, size);
}

PRIVATE atom_t* clone_node(
    atom_clone_context_t* ctx,
    const atom_t* src,
    size_t depth
);

PRIVATE bool clone_chain(
    atom_clone_context_t* ctx,
    const atom_t* src,
    atom_t** head,
    size_t depth
)
{
    atom_t* first = NULL;
    atom_t* tail = NULL;

    *head = NULL;

    for (const atom_t* item = src;
         item;
         item = RLINK_NEXT(item))
    {
        atom_t* copy = clone_node(
            ctx, item, depth
        );

        if (!copy)
            return false;

        copy->next = 0;

        if (tail)
            tail->next = PTR_RLINK(tail, copy);
        else
            first = copy;

        tail = copy;
    }

    *head = first;
    return true;
}

PRIVATE atom_t* clone_node(
    atom_clone_context_t* ctx,
    const atom_t* src,
    size_t depth
)
{
    if (!ctx || !src)
        return NULL;

    if (depth > ctx->max_depth)
    {
        POST_ERROR("Clone depth exceeded");
        return NULL;
    }

    if (ctx->nodes >= ctx->max_nodes)
    {
        POST_ERROR("Clone node limit exceeded");
        return NULL;
    }

    ++ctx->nodes;

    atom_t* dst = clone_alloc(
        ctx, sizeof(atom_t)
    );

    if (!dst)
    {
        POST_ERROR("Clone allocation failed");
        return NULL;
    }

    Atom_Zap(dst);

    dst->type = src->type;
    dst->flags = src->flags;
    dst->next = 0;

    switch (src->type)
    {
        case ATOM_TYPE_EXPRESSION:
        {
            operator_t op = src->data.expr.op;

            if (Is_Assignment_Op(op) &&
                !(ctx->flags &
                  ATOM_CLONE_ALLOW_ASSIGNMENTS))
            {
                POST_ERROR(
                    "Assignments not permitted"
                );
                return NULL;
            }

            dst->data.expr.op = op;

            if (src->data.expr.lhs)
            {
                dst->data.expr.lhs = clone_node(
                    ctx,
                    src->data.expr.lhs,
                    depth + 1
                );

                if (!dst->data.expr.lhs)
                    return NULL;
            }

            if (src->data.expr.rhs)
            {
                dst->data.expr.rhs = clone_node(
                    ctx,
                    src->data.expr.rhs,
                    depth + 1
                );

                if (!dst->data.expr.rhs)
                    return NULL;
            }

            return dst;
        }

        case ATOM_TYPE_COMMAND:
        {
            if (!(ctx->flags &
                  ATOM_CLONE_ALLOW_COMMANDS))
            {
                POST_ERROR(
                    "Commands not permitted"
                );
                return NULL;
            }

            if (!src->data.call.cmd)
            {
                POST_ERROR(
                    "Invalid command descriptor"
                );
                return NULL;
            }

            dst->data.call.cmd =
                src->data.call.cmd;

            dst->data.call.keyword =
                src->data.call.keyword;

            if (!clone_chain(
                    ctx,
                    src->data.call.args,
                    &dst->data.call.args,
                    depth + 1))
            {
                return NULL;
            }

            return dst;
        }

        case ATOM_TYPE_LIST:
        {
            if (!clone_chain(
                    ctx,
                    src->data.list.head,
                    &dst->data.list.head,
                    depth + 1))
            {
                return NULL;
            }

            return dst;
        }

        case ATOM_TYPE_VARIABLE:
        {
            if (!(ctx->flags &
                  ATOM_CLONE_ALLOW_VARIABLES))
            {
                POST_ERROR(
                    "Variables not permitted"
                );
                return NULL;
            }

            if (!src->data.ptr)
            {
                POST_ERROR(
                    "Invalid variable reference"
                );
                return NULL;
            }

            dst->data.ptr = src->data.ptr;
            return dst;
        }

        case ATOM_TYPE_STRING:
        case ATOM_TYPE_RSTRING:
        {
            const char* str =
                src->type == ATOM_TYPE_STRING
                ? (const char*)src->data.ptr
                : (const char*)RLINK_PTR(
                    src, src->data.rptr
                  );

            if (!str)
            {
                POST_ERROR("Invalid string");
                return NULL;
            }

            size_t len = strlen(str) + 1;

            char* copy = clone_alloc(ctx, len);

            if (!copy)
            {
                POST_ERROR(
                    "String allocation failed"
                );
                return NULL;
            }

            memcpy(copy, str, len);

            dst->type = ATOM_TYPE_STRING;
            dst->flags = ATOM_FLAG_NONE;
            dst->data.ptr = copy;

            return dst;
        }

        case ATOM_TYPE_WORD:
            memcpy(
                dst->data.word,
                src->data.word,
                sizeof(dst->data.word)
            );
            return dst;

        case ATOM_TYPE_BOOL:
        case ATOM_TYPE_BYTE:
        case ATOM_TYPE_INT:
        case ATOM_TYPE_UINT:
        case ATOM_TYPE_FLOAT:
        {
            if (src->flags & ATOM_FLAG_IS_POINTER)
            {
                POST_ERROR(
                    "Pointer-backed literal not permitted"
                );
                return NULL;
            }

            dst->data = src->data;
            return dst;
        }

        default:
            POST_ERROR(
                "Unsupported clone atom type %d",
                src->type
            );
            return NULL;
    }
}

PUBLIC atom_t* Atom_Clone_Tree(
    atom_clone_context_t* ctx,
    const atom_t* src
)
{
    if (!ctx || !src || !ctx->alloc ||
        !ctx->max_nodes || !ctx->max_depth)
    {
        POST_ERROR("Invalid clone context");
        return NULL;
    }

    ctx->nodes = 0;

    return clone_node(ctx, src, 0);
}

// ============================================================================
//  SAFE CHECKERS + CONVERTERS
// ============================================================================

PRIVATE bool check_binary(const uint8_t* ptr)
{
    if (*ptr == 0) { return POST_ERROR("0b is not valid binary!"); }

    while (*ptr)
    {
        if (*ptr != '0' && *ptr != '1') { return POST_ERROR("invalid binary character '%c'!", *ptr); }
        ptr++;
    }
    return true;
}


PRIVATE bool convert_binary(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        if (val > (UINT32_MAX >> 1)) { return POST_ERROR("binary literal overflow!"); }

        val = (val << 1) | (*ptr - '0');
        ptr++;
    }

    *out = val;
    return true;
}


PRIVATE bool check_hex(const uint8_t* ptr)
{
    if (*ptr == 0) { return POST_ERROR("0x is not valid hex!"); }

    while (*ptr)
    {
        uint8_t ch = tolower(*ptr);
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
        {
            return POST_ERROR("invalid hex character '%c'!", *ptr);
        }
        ptr++;
    }
    return true;
}


PRIVATE bool convert_hex(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        uint8_t ch = tolower(*ptr);
        uint32_t digit = (ch <= '9') ? (ch - '0') : (ch - 'a' + 10);

        if (val > (UINT32_MAX >> 4)) { return POST_ERROR("hex literal overflow!"); }

        val = (val << 4) | digit;
        ptr++;
    }

    *out = val;
    return true;
}


PRIVATE bool check_decimal(const uint8_t* ptr)
{
    if (*ptr == 0) { return POST_ERROR("empty string!"); }

    while (*ptr)
    {
        if (*ptr < '0' || *ptr > '9') { return POST_ERROR("invalid decimal character '%c'!", *ptr); }
        ptr++;
    }
    return true;
}


PRIVATE bool convert_decimal(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        uint32_t digit = *ptr - '0';

        if (   val >  UINT32_MAX / 10 
           || (val == UINT32_MAX / 10 && digit > UINT32_MAX % 10))
        {
            return POST_ERROR("decimal literal overflow!");
        }

        val = val * 10 + digit;
        ptr++;
    }

    *out = val;

    return true;
}


// ============================================================================
//  FLOAT CHECK + CONVERT
//
//  Accepted forms:
//
//      [sign] digits "." [digits] [exponent]
//      [sign] digits exponent
//
//  where:
//
//      sign     := '+' | '-'
//      exponent := ('e' | 'E') [sign] digits
//
//  At least one mantissa digit is required.
//  A float must contain either a decimal point or an exponent;
//  otherwise it is treated as an integer.
//
PRIVATE bool check_float(const char* s)
{
    const char* p = s;
    size_t digits = 0;
    bool has_dot = false, has_exp = false;

    if (*p == '-' || *p == '+') { ++p; }

    if (p[0] == '0' && (tolower((unsigned char)p[1]) == 'x' ||
                        tolower((unsigned char)p[1]) == 'b')) { return false; }   // hex / binary

    while (isdigit((unsigned char)*p)) { ++p; ++digits; }

    if (*p == '.')
    {
        ++p;
        has_dot = true;
        while (isdigit((unsigned char)*p)) { ++p; ++digits; }
    }

    if (digits == 0) { return false; }

    if (*p == 'e' || *p == 'E')
    {
        ++p;
        has_exp = true;
        if (*p == '+' || *p == '-') { ++p; }
        if (!isdigit((unsigned char)*p)) { return false; }
        while (isdigit((unsigned char)*p)) { ++p; }
    }

    return (has_dot || has_exp) && *p == '\0';
}


PRIVATE bool convert_float(const char* s, FLOAT_TYPE* out)
{
    char* end;

    errno = 0;
    double val = strtod(s, &end);

    if (end == s || *end != '\0' || errno == ERANGE || !isfinite(val))
    {
        return POST_ERROR("float literal out of range!");
    }

    FLOAT_TYPE converted = (FLOAT_TYPE)val;

    // A finite double can overflow when FLOAT_TYPE is narrower (typically float).
    if (!isfinite((double)converted))
    {
        return POST_ERROR("float literal out of range for FLOAT_TYPE!");
    }

    *out = converted;
    return true;
}


PRIVATE bool convert_octal(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        if (*ptr < '0' || *ptr > '7')
        {
            return POST_ERROR("invalid octal character '%c'!", *ptr);
        }

        uint32_t digit = *ptr - '0';

        if (val > (UINT32_MAX >> 3))
        {
            return POST_ERROR("octal literal overflow!");
        }

        val = (val << 3) | digit;
        ptr++;
    }
    *out = val;

    return true;
}


// ============================================================================
//  PROMOTION LOGIC
// ============================================================================

PRIVATE void atom_set_val(atom_t* atom, uint32_t val, atom_flag_t flags)
{
    atom->flags = flags;

    if (val <= 0xFF)
    {
        atom->type = ATOM_TYPE_BYTE;
        atom->data.ui = 0;
        atom->data.b = val;
    }
    else
    {
        atom->type = ATOM_TYPE_UINT;
        atom->data.ui = val;
    }
}


// Parses an unsigned Int/Hex/Bin magnitude (no sign, no float, no char
// literal). Used both for plain unsigned literals and for the magnitude
// that follows an explicit Sign. Returns false (with an error already
// posted via check_*) if the text isn't a valid literal of any of these
// forms.
PRIVATE bool parse_unsigned_magnitude(const char* s, uint32_t* out, atom_flag_t* flag_out)
{
    if (s[0] == '0' && tolower((unsigned char)s[1]) == 'b')
    {
        *flag_out = ATOM_FLAG_IS_BINARY;
        return check_binary((const uint8_t*)s + 2) &&
               convert_binary((const uint8_t*)s + 2, out);
    }

    if (s[0] == '0' && tolower((unsigned char)s[1]) == 'x')
    {
        *flag_out = ATOM_FLAG_IS_HEXIDECIMAL;
        return check_hex((const uint8_t*)s + 2) &&
               convert_hex((const uint8_t*)s + 2, out);
    }

    if (s[0] == '0' && s[1] != '\0')            // 0NNN: octal (0b / 0x were handled above)
    {
        *flag_out = 0;
        return convert_octal((const uint8_t*)s + 1, out);
    }
    
    *flag_out = 0;
    return check_decimal((const uint8_t*)s) &&
           convert_decimal((const uint8_t*)s, out);
}


PRIVATE void process_word(atom_t* atom)
{
    if (atom->type == ATOM_TYPE_RSTRING ||
        atom->type == ATOM_TYPE_STRING)
    {
        return;
    }

    char* chp = atom->data.word;

    // Standalone ':' is punctuation, not an operator.
    // Used by WHEN to separate predicate and action.
    //
    if (chp[0] == ':' && chp[1] == '\0')
    {
        atom->type = ATOM_TYPE_PUNCT;
        atom->flags = ATOM_FLAG_NONE;
        return;
    }

    operator_t op = Operator_Match(chp);

    if (op)
    {
        atom->type = ATOM_TYPE_OPERATOR;
        atom->flags = ATOM_FLAG_NONE;
        atom->data.op = op;
    }
    else if (*chp && strchr("+-*/%<>=!&|^~?:", *chp))
    {
        POST_ERROR("unsupported operator '%s'", chp);
    }
    else
    {
        if (Is_Punctuation_Char(*chp))
        {
            atom->type = ATOM_TYPE_PUNCT;
            atom->flags = ATOM_FLAG_NONE;
        }
        else
        {
            command_t* cmd =
                Command_Find_Name(
                    &Command_Table,
                    atom->data.word
                );

            if (cmd)
            {
                atom->type = ATOM_TYPE_COMMAND;
                atom->flags = ATOM_FLAG_IS_POINTER;
                atom->data.ptr = cmd;
            }
            else
            {
                variable_t* var =
                    Var_Find(atom->data.word);

                if (var)
                {
                    atom_t* vatom = &var->atom;

                    atom->type = ATOM_TYPE_VARIABLE;
                    atom->flags = vatom->flags;
                    atom->data.ptr = var;
                }
                else
                {
                    atom->type = ATOM_TYPE_WORD;
                    atom->flags = ATOM_FLAG_NONE;
                }
            }
        }
    }
}

// PRIVATE void process_word(atom_t* atom)
// {
//     if (atom->type == ATOM_TYPE_RSTRING || atom->type == ATOM_TYPE_STRING) { return; }
  
//     char* chp = atom->data.word;
//     operator_t op = Operator_Match(chp);

//     if (op)
//     {
//         atom->type = ATOM_TYPE_OPERATOR;
//         atom->flags = ATOM_FLAG_NONE;        
//         atom->data.op = op;
//     }
//     else if (*chp && strchr("+-*/%<>=!&|^~?:", *chp))
//     {
//         POST_ERROR("unsupported operator '%s'", chp);       // stays a WORD; the line is blocked by the error check
//     }
//     else
//     {
//         if (Is_Punctuation_Char(*chp))
//         {
//             atom->type = ATOM_TYPE_PUNCT;
//             atom->flags = ATOM_FLAG_NONE;
//         }
//         else
//         {
//             command_t* cmd = Command_Find_Name(&Command_Table, atom->data.word);

//             if (cmd)
//             {
//                 atom->type = ATOM_TYPE_COMMAND;
//                 atom->flags = ATOM_FLAG_IS_POINTER;
//                 atom->data.ptr = cmd;
//             }
//             else
//             {
//                 variable_t* var = Var_Find(atom->data.word);

//                 if (var)
//                 {
//                     atom_t* vatom = &var->atom;

//                     atom->type = ATOM_TYPE_VARIABLE;
//                     atom->flags = vatom->flags;
//                     atom->data.ptr = var;
//                 }
//                 else
//                 {
//                     atom->type = ATOM_TYPE_WORD;       // WORD (fallback)
//                     atom->flags = ATOM_FLAG_NONE;
//                 }
//             }
//         }
//     }
// }


PRIVATE void atom_promote(atom_t* atom)
{
    if (!atom) { return; }

    if (atom->type != ATOM_TYPE_WORD) { return; }    // Only WORD atoms contain unpromoted text.

    char* word = atom->data.word;
    size_t len = strlen(word);

    if (len == 0) { return; }

    if (check_float(word))
    {
        FLOAT_TYPE value;

        if (convert_float(word, &value))
        {
            atom->type = ATOM_TYPE_FLOAT;
            atom->flags = ATOM_FLAG_NONE;
            atom->data.f = value;
        }
        return;
    }

    char ch = word[0];
    bool has_sign = (ch == '-' || ch == '+');
    bool negative = (ch == '-');

    const char* rest = has_sign ? word + 1 : word;

    // ---------------------------------------------------------
    // A standalone '+' or '-' is an operator.
    // ---------------------------------------------------------
    if (has_sign && *rest == '\0')
    {
        atom->type = ATOM_TYPE_OPERATOR;
        atom->flags = ATOM_FLAG_NONE;
        atom->data.op = negative ? OP_SUB : OP_ADD;
        return;
    }

    // A sign followed by anything other than a digit is an operator word (+=, ->, ...).
    if (has_sign && !isdigit((unsigned char)*rest))
    {
        process_word(atom);
        return;
    }

    // ---------------------------------------------------------
    // CHARACTER LITERAL: 'A'
    // Store the byte AFTER setting the type and flag. Do not
    // clear data.ui afterward, because it overlaps data.b.
    // ---------------------------------------------------------
    if (  !has_sign
       && ch == '\''
       && len == 3
       && word[2] == '\'')
    {
        atom->type = ATOM_TYPE_BYTE;
        atom->flags = ATOM_FLAG_IS_CHARACTER;
        atom->data.ui = 0;
        atom->data.b = (uint8_t)word[1];
        return;
    }

    // ---------------------------------------------------------
    // SIGNED INTEGER
    // Supports decimal, hexadecimal and binary magnitudes.
    // Results match what the unary operator would produce:
    //   +N : INT up to INT32_MAX, otherwise UINT (same as unsigned N)
    //   -N : INT down to INT32_MIN, otherwise FLOAT
    // ---------------------------------------------------------
    if (has_sign)
    {
        uint32_t magnitude;
        atom_flag_t format_flag;

        if (!parse_unsigned_magnitude(rest, &magnitude, &format_flag))
        {
            process_word(atom);
            return;
        }

        if (!negative)
        {
            if (magnitude > (uint32_t)INT32_MAX)
            {
                atom->type = ATOM_TYPE_UINT;
                atom->flags = format_flag;
                atom->data.ui = magnitude;
            }
            else
            {
                atom->type = ATOM_TYPE_INT;
                atom->flags = format_flag;
                atom->data.i = (int32_t)magnitude;
            }
            return;
        }

        if (magnitude <= (uint32_t)INT32_MAX + 1u)
        {
            atom->type = ATOM_TYPE_INT;
            atom->flags = format_flag;

            // Avoid negating INT32_MIN: its magnitude doesn't fit in int32_t.
            if (magnitude == (uint32_t)INT32_MAX + 1u) { atom->data.i = INT32_MIN; }
            else                                       { atom->data.i = -(int32_t)magnitude; }
        }
        else                                            // below INT32_MIN: same as "- 3000000000"
        {
            atom->type = ATOM_TYPE_FLOAT;
            atom->flags = ATOM_FLAG_NONE;
            atom->data.f = -(FLOAT_TYPE)magnitude;
        }
        return;
    }

    // ---------------------------------------------------------
    // Unsigned zero is represented as BYTE.
    // ---------------------------------------------------------
    if (word[0] == '0' && word[1] == '\0')
    {
        atom->type = ATOM_TYPE_BYTE;
        atom->flags = ATOM_FLAG_NONE;
        atom->data.ui = 0;
        atom->data.b = 0;
        return;
    }

    // ---------------------------------------------------------
    // UNSIGNED INTEGER
    // Decimal, hexadecimal and binary.
    // ---------------------------------------------------------
    if (isdigit((unsigned char)ch))
    {
        uint32_t value;
        atom_flag_t format_flag;

        if (parse_unsigned_magnitude(word, &value, &format_flag))
        {
            atom_set_val(atom, value, format_flag);
        }

        return;
    }

    // ---------------------------------------------------------
    // Not a numeric or character literal: operator, punctuation,
    // command, variable, or ordinary word.
    // ---------------------------------------------------------
    process_word(atom);
}


PUBLIC void Atom_Promote_List(atom_t* atom)
{
    while (atom && !(atom->type == ATOM_TYPE_WORD && !atom->data.word[0]))
    {
        atom_promote(atom);
        atom = RLINK_NEXT(atom);
    }
}

//-----------------------------------------------------------------------------------
PUBLIC bool Atom_Is_Integer(const atom_t* atom)
{
    switch (atom->type)
    {
        case ATOM_TYPE_BOOL: case ATOM_TYPE_BYTE:
        case ATOM_TYPE_INT:  case ATOM_TYPE_UINT:   { return true; }
        default:                                    { return false; }
    }
}


PUBLIC bool Atom_Is_Number(const atom_t* atom)
{
    if (!atom) { return false; }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
        case ATOM_TYPE_BYTE:
        case ATOM_TYPE_INT:
        case ATOM_TYPE_UINT:
        case ATOM_TYPE_FLOAT:
            return true;

        default:
            return false;
    }
}


// Numeric helpers: coerce to FLOAT for mixed arithmetic.
// (A NULL atom is a failure that was already reported: stay quiet.)
//
PUBLIC bool Atom_To_Number(const atom_t* atom, FLOAT_TYPE* value)
{
    if (!atom || !value) return false;

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
        {
            *value = Atom_Bool_Value(atom) ? 1.0f : 0.0f;
            break;
        }
        case ATOM_TYPE_INT:   { *value = (FLOAT_TYPE)ATOM_VAL(atom, int32_t,    i); break; }
        case ATOM_TYPE_UINT:  { *value = (FLOAT_TYPE)ATOM_VAL(atom, uint32_t,  ui); break; }
        case ATOM_TYPE_BYTE:  { *value = (FLOAT_TYPE)ATOM_VAL(atom, uint8_t,    b); break; }
        case ATOM_TYPE_FLOAT: { *value = (FLOAT_TYPE)ATOM_VAL(atom, FLOAT_TYPE, f); break; }
        default: { return POST_ERROR("Non-numeric atom in arithmetic"); }
    }
    return true;
}


// Boolean helper: treat non-zero as true.
//
PUBLIC bool Atom_To_Bool(const atom_t* atom, uint32_t* out)
{
    if (!atom || !out) { return false; }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:  { *out = Atom_Bool_Value(atom) ? 1u : 0u;       return true; }
        case ATOM_TYPE_INT:   { *out = ATOM_VAL(atom, int32_t,    i)  != 0;   return true; }
        case ATOM_TYPE_UINT:  { *out = ATOM_VAL(atom, uint32_t,   ui) != 0;   return true; }
        case ATOM_TYPE_BYTE:  { *out = ATOM_VAL(atom, uint8_t,    b)  != 0;   return true; }
        case ATOM_TYPE_FLOAT: { *out = ATOM_VAL(atom, FLOAT_TYPE, f)  != 0.0; return true; }

        default: { return POST_ERROR("boolean operand required"); }
    }
}


// Integer helpers.  BYTE is what small literals are, so it is always accepted.
//
PUBLIC bool Atom_To_U32(const atom_t* atom, uint32_t* out)
{
    if (!atom || !out) { return false; }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL: { *out = Atom_Bool_Value(atom) ? 1u : 0u;        break; }
        case ATOM_TYPE_BYTE: { *out = (uint32_t)ATOM_VAL(atom,  uint8_t,  b); break; }
        case ATOM_TYPE_UINT: { *out = (uint32_t)ATOM_VAL(atom, uint32_t, ui); break; }
        case ATOM_TYPE_INT:  { *out = (uint32_t)ATOM_VAL(atom,  int32_t,  i); break; }

        default: { return POST_ERROR("integer operand required"); }
    }
    return true;
}


PUBLIC bool Atom_To_I64(const atom_t* atom, int64_t* out)
{
    if (!atom || !out) { return false; }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL: { *out = Atom_Bool_Value(atom) ? 1 : 0;         break; }
        case ATOM_TYPE_BYTE: { *out = (int64_t)ATOM_VAL(atom,  uint8_t,  b); break; }
        case ATOM_TYPE_UINT: { *out = (int64_t)ATOM_VAL(atom, uint32_t, ui); break; }
        case ATOM_TYPE_INT:  { *out = (int64_t)ATOM_VAL(atom,  int32_t,  i); break; }

        default: { return POST_ERROR("integer operand required"); }
    }
    return true;
}


// Convert atom to a string.
// Existing strings are returned directly without copying.
// Numeric values are formatted into the caller-supplied buffer.
// (A NULL atom is a failure that was already reported: stay quiet.)
//
PUBLIC bool Atom_To_String(const atom_t* atom,
                           char* buffer,
                           size_t size,
                           const char** value)
{
    if (!atom || !value) return false;

    *value = NULL;

    // Existing strings require no conversion or buffer.
    switch (atom->type)
    {
        case ATOM_TYPE_STRING:
            *value = (const char*)atom->data.ptr;
            return *value != NULL;

        case ATOM_TYPE_RSTRING:
            *value = (const char*)RLINK_PTR(atom, atom->data.rptr);
            return true;

        case ATOM_TYPE_WORD:
            *value = atom->data.word;
            return true;

        default:
            break;
    }

    // Numeric conversions require caller-supplied storage.
    if (!buffer || !size) return false;

    int n;

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
        {
            n = snprintf(buffer, size, "%s",
                        Atom_Bool_Value(atom) ? "true" : "false");
            break;
        }
        case ATOM_TYPE_INT:
            n = snprintf(buffer, size, "%" PRId32,
                         ATOM_VAL(atom, int32_t, i));
            break;

        case ATOM_TYPE_UINT:
            n = snprintf(buffer, size, "%" PRIu32,
                         ATOM_VAL(atom, uint32_t, ui));
            break;

        case ATOM_TYPE_BYTE:
            n = snprintf(buffer, size, "%u",
                         (unsigned)ATOM_VAL(atom, uint8_t, b));
            break;

        case ATOM_TYPE_FLOAT:
            n = snprintf(buffer, size, "%.9g",
                         (double)ATOM_VAL(atom, FLOAT_TYPE, f));
            break;

        default:
            return POST_ERROR("Cannot convert atom to string");
    }

    if (n < 0 || (size_t)n >= size)
        return POST_ERROR("Atom string buffer too small");

    *value = buffer;
    return true;
}


PRIVATE bool atom_is_string(const atom_t* atom)
{
    if (!atom) return false;

    switch (atom->type)
    {
        case ATOM_TYPE_STRING:
        case ATOM_TYPE_RSTRING:
        case ATOM_TYPE_WORD:
            return true;

        default:
            return false;
    }
}


PRIVATE bool atom_to_integer(const atom_t* atom, int64_t* value)
{
    if (!atom || !value)
    {
        return false;
    }

    switch (atom->type)
    {
        case ATOM_TYPE_BOOL:
            *value = Atom_Bool_Value(atom) ? 1 : 0;
            return true;

        case ATOM_TYPE_BYTE:
            *value = ATOM_VAL(atom, uint8_t, b);
            return true;

        case ATOM_TYPE_INT:
            *value = ATOM_VAL(atom, int32_t, i);
            return true;

        case ATOM_TYPE_UINT:
            *value = ATOM_VAL(atom, uint32_t, ui);
            return true;

        default:
            return false;
    }
}


// Compare a FLOAT atom with an integer atom exactly.
// No integer-to-float conversion is performed.
PRIVATE bool atom_float_equals_integer(const atom_t* f,
                                       const atom_t* i)
{
    FLOAT_TYPE fv = ATOM_VAL(f, FLOAT_TYPE, f);

    if (!isfinite(fv))
    {
        return false;
    }

    int64_t iv;

    if (!atom_to_integer(i, &iv))
    {
        return false;
    }

    double d = (double)fv;

    // Supported integer range: INT32_MIN through UINT32_MAX.
    if (d < (double)INT32_MIN ||
        d > (double)UINT32_MAX)
    {
        return false;
    }

    // Reject fractional values.
    if (trunc(d) != d)
    {
        return false;
    }

    return (int64_t)d == iv;
}


PRIVATE bool atom_list_equals(const atom_t* a, const atom_t* b)
{
    const atom_t* ai = a ? a->data.list.head : NULL;
    const atom_t* bi = b ? b->data.list.head : NULL;

    while (ai && bi)
    {
        if (!Atom_Equals(ai, bi)) return false;
        ai = RLINK_NEXT(ai);
        bi = RLINK_NEXT(bi);
    }

    return ai == NULL && bi == NULL;
}


PUBLIC bool Atom_Equals(const atom_t* a, const atom_t* b)
{
    if (!a || !b) { return false; }

    if (Atom_Is_Number(a) && Atom_Is_Number(b))
    {
        bool a_float = (a->type == ATOM_TYPE_FLOAT);
        bool b_float = (b->type == ATOM_TYPE_FLOAT);

        // Integer vs. integer: exact.
        if (!a_float && !b_float)
        {
            int64_t av;
            int64_t bv;

            if (!atom_to_integer(a, &av) ||
                !atom_to_integer(b, &bv))
            {
                return false;
            }

            return av == bv;
        }

        // FLOAT vs. integer: exact.
        if (a_float && !b_float)
        {
            return atom_float_equals_integer(a, b);
        }

        if (!a_float && b_float)
        {
            return atom_float_equals_integer(b, a);
        }

        // FLOAT vs. FLOAT: retain existing epsilon semantics.
        FLOAT_TYPE av = ATOM_VAL(a, FLOAT_TYPE, f);
        FLOAT_TYPE bv = ATOM_VAL(b, FLOAT_TYPE, f);

        if (isnan(av) || isnan(bv)) { return false; }
        if (isinf(av) || isinf(bv)) { return av == bv; }

        return FLOAT_COMPARE(av, bv);
    }

    if (atom_is_string(a) && atom_is_string(b))
    {
        const char* as;
        const char* bs;

        if (!Atom_To_String(a, NULL, 0, &as) ||
            !Atom_To_String(b, NULL, 0, &bs))
        {
            return false;
        }

        return strcmp(as, bs) == 0;
    }

    if (a->type != b->type) { return false; }

    char* as = 0;
    char* bs = 0;

    switch (a->type)
    {
        case ATOM_TYPE_UNDEFINED:
            return true;

        case ATOM_TYPE_BOOL:
        {
            return Atom_Bool_Value(a) == Atom_Bool_Value(b);
        }
        case ATOM_TYPE_BYTE: return a->data.b  == b->data.b;
        case ATOM_TYPE_INT:  return a->data.i  == b->data.i;
        case ATOM_TYPE_UINT: return a->data.ui == b->data.ui;
        case ATOM_TYPE_FLOAT:
        {
            if (isnan(a->data.f) || isnan(b->data.f)) { return false; }
            if (isinf(a->data.f) || isinf(b->data.f)) { return a->data.f == b->data.f; }
            return FLOAT_COMPARE(a->data.f, b->data.f);
        }
        case ATOM_TYPE_WORD:
            as = (char*)a->data.word;
            bs = (char*)b->data.word;

            if (!as || !bs) { return as == bs; }
            return strcmp(as, bs) == 0;

        case ATOM_TYPE_RSTRING:
            as = (char*)RLINK_PTR(a, a->data.rptr);
            bs = (char*)RLINK_PTR(b, b->data.rptr);

            if (!as || !bs) { return as == bs; }
            return strcmp(as, bs) == 0;

        case ATOM_TYPE_STRING:
            as = a->data.ptr;
            bs = b->data.ptr;

            if (!as || !bs) { return as == bs; }
            return strcmp(as, bs) == 0;            

        case ATOM_TYPE_OPERATOR:
            return a->data.op == b->data.op;

        case ATOM_TYPE_PUNCT:
            return a->data.word[0] == b->data.word[0];

        case ATOM_TYPE_ATOM:
        case ATOM_TYPE_VARIABLE:
        case ATOM_TYPE_COMMAND:
        case ATOM_TYPE_EXPRESSION:
            return a->data.ptr == b->data.ptr;

        case ATOM_TYPE_LIST:
            return atom_list_equals(a, b);

        default:
            return false;
    }
}


// End of file: atom.c
