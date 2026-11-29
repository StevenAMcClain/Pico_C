// File: atom.c

#include "common.h"
#include "atom.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command.h"
#include "error.h"
#include "lexer.h"
#include "variables.h"

extern command_array_t Command_Array;

PRIVATE const char* operator_strings[] =
{
    [OP_UNKNOWN]      = "???",
    [OP_COMMAND]      = "command",

    // Postfix / primary
    [OP_CALL]         = "()",      // function call
    [OP_INDEX]        = "[]",      // indexing
    [OP_MEMBER]       = ".",       // member access

    // Unary
    [OP_NEG]          = "-",       // unary -
    [OP_POS]          = "+",       // unary +
    [OP_NOT]          = "!",       // logical not
    [OP_BITNOT]       = "~",       // bitwise not

    // Multiplicative
    [OP_MUL]          = "*",
    [OP_DIV]          = "/",
    [OP_MOD]          = "%",

    // Additive
    [OP_ADD]          = "+",
    [OP_SUB]          = "-",

    // Shift
    [OP_SHL]          = "<<",
    [OP_SHR]          = ">>",

    // Relational
    [OP_LT]           = "<",
    [OP_LE]           = "<=",
    [OP_GT]           = ">",
    [OP_GE]           = ">=",

    // Equality
    [OP_EQ]           = "==",
    [OP_NE]           = "!=",    

    // Bitwise
    [OP_AND]          = "&",
    [OP_XOR]          = "^",
    [OP_OR]           = "|",

    // Logical
    [OP_LAND]         = "&&",
    [OP_LOR]          = "||",

    // Assignment
    [OP_ASSIGN]       = "=",
    [OP_ADD_ASSIGN]   = "+=",
    [OP_SUB_ASSIGN]   = "-=",
    [OP_MUL_ASSIGN]   = "*=",
    [OP_DIV_ASSIGN]   = "/=",
    [OP_SHL_ASSIGN]   = "<<=",
    [OP_SHR_ASSIGN]   = ">>=",
    [OP_AND_ASSIGN]   = "&=",
    [OP_XOR_ASSIGN]   = "^=",
    [OP_OR_ASSIGN]    = "|=",
    [OP_MOD_ASSIGN]   = "%=",
};


PRIVATE operator_t operator(const char* opstring)
{
    for (operator_t op = OP_NOT; op < OP_MAX; ++op)
    {
        if (strcmp(opstring, operator_strings[op]) == 0) { return op; }
    }
    return OP_UNKNOWN;
}

// PRIVATE operator_t operator(const char* opstring)
// {
//     operator_t op = 0;
//     size_t count = ARRAY_SIZE(operator_strings);
//     const char** op_str = operator_strings;

//     while (count)
//     {
//         if (strcmp(opstring, *op_str) == 0)
//         {
//             return op;
//         }
//         --count; ++op; ++op_str;
//     }
//     return OP_UNKNOWN;
// }


PUBLIC const char* Operator_String(operator_t op)
{
    if (op >= OP_MAX) { op = OP_UNKNOWN; }
    return operator_strings[op];
}


// ============================================================================
//  BASIC UTILITIES
// ============================================================================

PUBLIC void Atom_Zap(atom_t* atom)
{
    memset(atom, 0, sizeof(atom_t));
    atom->magic = ATOM_MAGIC;
}


PUBLIC void Atom_Copy(atom_t* dest, const atom_t* src)
{
    memcpy(dest, src, sizeof(atom_t));
}


// ============================================================================
//  SAFE CHECKERS + CONVERTERS
// ============================================================================

PRIVATE bool check_binary(const uint8_t* ptr)
{
    if (*ptr == 0)
    {
        POST_ERROR("0b is not valid binary!");
        return false;
    }

    while (*ptr)
    {
        if (*ptr != '0' && *ptr != '1')
        {
            POST_ERROR("invalid binary character '%c'!", *ptr);
            return false;
        }
        ptr++;
    }
    return true;
}


PRIVATE bool convert_binary(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        if (val > (UINT32_MAX >> 1))
        {
            POST_ERROR("binary literal overflow!");
            return false;
        }

        val = (val << 1) | (*ptr - '0');
        ptr++;
    }

    *out = val;
    return true;
}


PRIVATE bool check_hex(const uint8_t* ptr)
{
    if (*ptr == 0)
    {
        POST_ERROR("0x is not valid hex!");
        return false;
    }

    while (*ptr)
    {
        uint8_t ch = tolower(*ptr);
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
        {
            POST_ERROR("invalid hex character '%c'!", *ptr);
            return false;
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

        if (val > (UINT32_MAX >> 4))
        {
            POST_ERROR("hex literal overflow!");
            return false;
        }

        val = (val << 4) | digit;
        ptr++;
    }

    *out = val;
    return true;
}


PRIVATE bool check_decimal(const uint8_t* ptr)
{
    if (*ptr == 0)
        return false;

    while (*ptr)
    {
        if (*ptr < '0' || *ptr > '9')
        {
            POST_ERROR("invalid decimal character '%c'!", *ptr);
            return false;
        }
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
            POST_ERROR("decimal literal overflow!");
            return false;
        }

        val = val * 10 + digit;
        ptr++;
    }

    *out = val;

    return true;
}


// ============================================================================
//  FLOAT CHECK + CONVERT (STRICT GRAMMAR)
//  Grammar: [Sign] Digit+ "." Digit+
// ============================================================================

// [sign] digits* [. digits*] [e [sign] digits+], at least one mantissa digit,
// and it must have a '.' or an exponent (otherwise it's an integer).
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
        has_dot = true;
        ++p;
        while (isdigit((unsigned char)*p)) { ++p; ++digits; }
    }

    if (digits == 0) { return false; }

    if (*p == 'e' || *p == 'E')
    {
        has_exp = true;
        ++p;
        if (*p == '+' || *p == '-') { ++p; }
        if (!isdigit((unsigned char)*p)) { return false; }
        while (isdigit((unsigned char)*p)) { ++p; }
    }

    return (has_dot || has_exp) && *p == '\0';
}


PRIVATE bool convert_float(const char* s, double* out)
{
    char* end;
    double v = strtod(s, &end);

    if (end == s || *end != '\0' || !isfinite(v))
    {
        POST_ERROR("float literal out of range!");
        return false;
    }
    *out = v;
    return true;
}


PRIVATE bool convert_octal(const uint8_t* ptr, uint32_t* out)
{
    uint32_t val = 0;

    while (*ptr)
    {
        if (*ptr < '0' || *ptr > '7')
        {
            POST_ERROR("invalid octal character '%c'!", *ptr);
            return false;
        }
        if (val > (UINT32_MAX >> 3))
        {
            POST_ERROR("octal literal overflow!");
            return false;
        }
        val = (val << 3) | (uint32_t)(*ptr - '0');
        ptr++;
    }
    *out = val;
    return true;
}


// PRIVATE bool check_float(const char* s)
// {
//     const char* ptr = s;

//     if (*ptr == '-' || *ptr == '+') { ptr++; }

//     // Must have digits before decimal
//     if (!isdigit((unsigned char)*ptr)) { return false; }

//     while (isdigit((unsigned char)*ptr)) { ptr++; }

//     if (*ptr != '.') { return false; }

//     ptr++;

//     // Must have digits after decimal
//     if (!isdigit((unsigned char)*ptr)) { return false; }

//     while (isdigit((unsigned char)*ptr)) { ptr++; }

//     return (*ptr == '\0');
// }


// PRIVATE bool convert_float(const char* s, double* out)
// {
//     double sign = 1.0;
//     const char* ptr = s;

//     if (*ptr == '-')
//     {
//         sign = -1.0;
//         ptr++;
//     }
//     else if (*ptr == '+')
//     {
//         ptr++;
//     }

//     double val = 0.0;

//     while (isdigit((unsigned char)*ptr))
//     {
//         val = val * 10.0 + (*ptr - '0');
//         ptr++;
//     }

//     ptr++; // skip '.'

//     double frac = 0.0;
//     double scale = 1.0;

//     while (isdigit((unsigned char)*ptr))
//     {
//         scale *= 0.1;
//         frac += (*ptr - '0') * scale;
//         ptr++;
//     }

//     *out = sign * (val + frac);

//     return true;
// }


// ============================================================================
//  PROMOTION LOGIC
// ============================================================================

PRIVATE void atom_set_val(atom_t* atom, uint32_t val)
{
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
PRIVATE bool parse_unsigned_magnitude(const char* s, uint32_t* out, uint8_t* flag_out)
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
    if (atom->type == ATOM_TYPE_RSTRING || atom->type == ATOM_TYPE_STRING) { return; }
  
    char* chp = atom->data.word;
    operator_t op = operator(chp);

    if (op)
    {
        atom->type = ATOM_TYPE_OPERATOR;
        atom->data.op = op;
    }
    else if (*chp && strchr("+-*/%<>=!&|^~?:", *chp))
    {
        POST_ERROR("unsupported operator '%s'", chp);       // stays a WORD; the line is blocked by the error check
    }
    else
    {
        if (Is_Punctuation_Char(*chp))
        {
            atom->type = ATOM_TYPE_PUNCTUATION;
            atom->flags = ATOM_FLAG_NONE;
        }
        else
        {
            command_t* cmd = Command_Find_Name(&Command_Array, atom->data.word);

            if (cmd)
            {
                atom->type = ATOM_TYPE_COMMAND;
                atom->flags = ATOM_FLAG_IS_POINTER;
                atom->data.ptr = cmd;

            }
            else
            {
                variable_t* var = Var_Get(atom->data.word);

                if (var)
                {
                    atom->type = ATOM_TYPE_VARIABLE;
                    atom->flags = ATOM_FLAG_IS_POINTER;
                    atom->data.ptr = var;
                }
                else
                {
                    atom->type = ATOM_TYPE_WORD;       // WORD (fallback)
                }
            }
        }
    }
}


PUBLIC void Atom_Promote(atom_t* atom)
{
    if (!atom) { return; }

    // Only WORD atoms contain unpromoted text.
    if (atom->type != ATOM_TYPE_WORD) { return; }

    char* word = atom->data.word;
    size_t len = strlen(word);

    if (len == 0) { return; }

    // ---------------------------------------------------------
    // FLOAT: [sign] digits '.' digits
    // Must be checked before processing the sign as an integer.
    // ---------------------------------------------------------
    if (check_float(word))
    {
        double value;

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
    if (!has_sign &&
        ch == '\'' &&
        len == 3 &&
        word[2] == '\'' &&
        word[1] != '\'')
    {
        atom->type = ATOM_TYPE_BYTE;
        atom->flags = ATOM_FLAG_IS_CHARACTER;
        atom->data.b = (uint8_t)word[1];
        return;
    }

    // ---------------------------------------------------------
    // SIGNED INTEGER
    // Supports decimal, hexadecimal and binary magnitudes.
    // ---------------------------------------------------------
    if (has_sign)
    {
        // Signed character literals are not supported.
        if (*rest == '\'')
        {
            process_word(atom);
            return;
        }

        uint32_t magnitude;
        uint8_t format_flag;

        if (!parse_unsigned_magnitude(rest, &magnitude, &format_flag))
        {
            process_word(atom);
            return;
        }

        // INT32_MIN has a magnitude of INT32_MAX + 1.
        // Positive signed values cannot exceed INT32_MAX.
        const uint32_t limit = negative
            ? (uint32_t)INT32_MAX + 1u
            : (uint32_t)INT32_MAX;

        if (magnitude > limit)
        {
            POST_ERROR("signed value too large!");
            return;
        }

        atom->type = ATOM_TYPE_INT;
        atom->flags = (atom_flag_t)format_flag;

        if (negative)
        {
            // Avoid negating INT32_MIN or converting its magnitude
            // to int32_t before the special case is handled.
            if (magnitude == (uint32_t)INT32_MAX + 1u)
            {
                atom->data.i = INT32_MIN;
            }
            else
            {
                atom->data.i = -(int32_t)magnitude;
            }
        }
        else
        {
            atom->data.i = (int32_t)magnitude;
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
        uint8_t format_flag;

        if (parse_unsigned_magnitude(word, &value, &format_flag))
        {
            atom->flags = (atom_flag_t)format_flag;
            atom_set_val(atom, value);
        }

        return;
    }

    // ---------------------------------------------------------
    // Not a numeric or character literal: operator, punctuation,
    // command, variable, or ordinary word.
    // ---------------------------------------------------------
    process_word(atom);
}

// 

// ============================================================================
//  STRING OUTPUT
// ============================================================================

PRIVATE char* to_binary_trim(uint32_t v, char* buf)
{
    int pos = 0;
    int started = 0;

    for (int i = 31; i >= 0; i--)
    {
        if (v & (1u << i)) { started = 1; }

        if (started) { buf[pos++] = (v & (1u << i)) ? '1' : '0'; }
    }

    if (!started) { buf[pos++] = '0'; }

    buf[pos] = '\0';

    return buf;
}


PUBLIC const char* Atom_TypeString(atom_t* atom)
{
    const char* result = "(?!?)";
    atom_flag_t fmt = atom->flags & ATOM_FLAG_FORMAT_MASK;

    switch (atom->type)
    {
        case ATOM_TYPE_BYTE:
        {
                 if (fmt == ATOM_FLAG_IS_BINARY)      { result = "(bin)";  }
            else if (fmt == ATOM_FLAG_IS_CHARACTER)   { result = "(char)"; }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) { result = "(hex)";  }
            else                                      { result = "(byte)"; }
            break;
        }
        case ATOM_TYPE_INT:
        {
            // A signed value keeps its HEX/BIN flag (see ATOM_Promote), so
            // this has to branch on flag the same way ATOM_toString does -
            // otherwise the two disagree on the prefix for a signed
            // hex/bin parameter.
                 if (fmt == ATOM_FLAG_IS_BINARY)      { result = "(bin)"; }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) { result = "(hex)"; }
            else                                      { result = "(int)"; }
            break;
        }
        case ATOM_TYPE_UINT:
        {
                 if (fmt == ATOM_FLAG_IS_BINARY)      { result = "(ubin)"; }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) { result = "(uhex)"; }
            else                                      { result = "(uint)"; }
            break;
        }
        case ATOM_TYPE_FLOAT:     { result = "(float)"; break; }
        case ATOM_TYPE_WORD:      { result = "(word)";  break; }
        case ATOM_TYPE_BOOL:      { result = "(bool)";  break; }
        case ATOM_TYPE_OPERATOR:  { result = "(op)";    break; }
        case ATOM_TYPE_UNDEFINED: { result = "(undef)"; break; }
        default:                  { result = "(?*?)";   break; }
    }
    return result;
}



PUBLIC void Atom_Dump(atom_t* atom, char** buffp, size_t* sizep)
{
    if (!atom || !buffp || !sizep || *sizep < 1) { return; }

    atom_flag_t fmt = atom->flags & ATOM_FLAG_FORMAT_MASK;
    size_t size = *sizep;
    char* buff = *buffp;

    *buff = 0;

    switch (atom->type)
    {
        case ATOM_TYPE_UNDEFINED:
        {
            snprintf(buff, size, "<undefined>");
            break;
        }
        case ATOM_TYPE_BOOL:
        {
            snprintf(buff, size, "<bool>%s", ATOM_VAL(atom, int32_t, i) ? "true" : "false");
            break;
        }
        case ATOM_TYPE_OPERATOR:
        {
            snprintf(buff, size, "<op>'%s'", Operator_String(atom->data.op));
            break;
        }
        case ATOM_TYPE_BYTE:
        {
            uint8_t val = ATOM_VAL(atom, uint8_t, b);

            if (fmt == ATOM_FLAG_IS_BINARY) 
            {
                char bin[33];
                snprintf(buff, size, "<bin>0b%s", to_binary_trim(val, bin));
            }
            else if (fmt == ATOM_FLAG_IS_CHARACTER) 
            {
                snprintf(buff, size, "<char>'%c'", val);
            }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) 
            {
                snprintf(buff, size, "<hex>0x%X", (unsigned)val);
            }
            else 
            {
                snprintf(buff, size, "<byte>%u", val);
            }
            break;
        }
        case ATOM_TYPE_INT:
        {
            int32_t val = ATOM_VAL(atom, int32_t, i);

            uint32_t mag = (val < 0) ? (uint32_t)(-(int64_t)val) : (uint32_t)val;
            const char* sign = (val < 0) ? "-" : "";

            if (fmt == ATOM_FLAG_IS_BINARY) 
            {
                char bin[33];
                snprintf(buff, size, "<bin>%s0b%s", sign, to_binary_trim(mag, bin));
            }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) 
            {
                snprintf(buff, size, "<hex>%s0x%X", sign, (unsigned)mag);
            }
            else { snprintf(buff, size, "<int>%" PRId32 "", val); }
            break;
        }
        case ATOM_TYPE_UINT:
        {
            uint32_t val = ATOM_VAL(atom, uint32_t, ui);

            if (fmt == ATOM_FLAG_IS_BINARY) 
            {
                char bin[33];
                snprintf(buff, size, "<ubin>0b%s", to_binary_trim(val, bin));
            }
            else if (fmt == ATOM_FLAG_IS_HEXIDECIMAL) 
            {
                snprintf(buff, size, "<uhex>0x%X", (unsigned)val);
            }
            else { snprintf(buff, size, "<uint>%u", (unsigned)val); }
            break;
        }
        case ATOM_TYPE_FLOAT:
        {
            FLOAT_TYPE val = ATOM_VAL(atom, FLOAT_TYPE, f);

            snprintf(buff, size, "<float>%f", val);
            break;
        }
        case ATOM_TYPE_WORD:
        {
            snprintf(buff, size, "<word>\"%s\"", atom->data.word);
            break;
        }
        case ATOM_TYPE_COMMAND:
        {
            volatile command_t* cmd = atom->data.ptr;
            if (cmd) { snprintf(buff, size, "<cmd>%s", cmd->name); }
            else     { snprintf(buff, size, "<cmd>UNDEF"); }
            break;
        }
        case ATOM_TYPE_VARIABLE:
        {
            volatile variable_t* var = atom->data.ptr;
            if (var) { snprintf(buff, size, "<var>%s", var->name); }
            else     { snprintf(buff, size, "<var>UNDEF"); }
            break;
        }
        case ATOM_TYPE_STRING:
        {
            volatile const char* str = atom->data.ptr;
            if (str) { snprintf(buff, size, "<cstr>\"%s\"", str); }
            break;
        }
        case ATOM_TYPE_RSTRING:
        {
            if (atom->data.rptr)
            {
                const char* str = RLINK_PTR(atom, atom->data.rptr);
                if (str) { snprintf(buff, size, "<rstr>\"%s\"", str); }
                else     { snprintf(buff, size, "<rstr>\"???\""); }
            }
            break;
        }
        case ATOM_TYPE_PUNCTUATION:
        {
            snprintf(buff, size, "<punct>'%s'", atom->data.word);
            break;
        }
        default: { snprintf(buff, size, "<undefined>%d", atom->type); break; }
    }
    size_t len = strlen(buff);

    *buffp = buff + len;
    *sizep = size - len;
}


PUBLIC void Atom_Promote_List(atom_t* atom)
{
    while (atom && !(atom->type == ATOM_TYPE_WORD && !atom->data.word[0]))
    {
        Atom_Promote(atom);

        if (atom->link) { atom = RLINK_PTR(atom, atom->link); }
        else            { break; }
    }
}


PUBLIC void Atom_Dump_List(atom_t* atom, char** buffp, size_t* sizep)
{
    if (buffp && sizep && *sizep >= 1)
    {
        while (atom && !(atom->type == ATOM_TYPE_WORD && !atom->data.word[0]))
        {
            Atom_Dump(atom, buffp, sizep);

            if (*sizep > 1)
            {
                **buffp = '\n';
                (*buffp)++;
                (*sizep)--;
            }

            if (atom->link) { atom = RLINK_PTR(atom, atom->link); }
            else            { break; }
        }
    }
}


// End of file: atom.c
