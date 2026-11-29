// File: parms.c

#include "common.h"
#include "parms.h"

#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include "error.h"
#include "parser.h"


    // (* Top-level input *)

    // Input          ::= CommandLine LF

    // CommandLine    ::= WS* Command Parameters?
    //                 | WS*                      (* empty line *)

    // Command        ::= Word                     (* must match a known command *)


    // (* Parameters *)

    // Parameters     ::= WS+ Parameter1 (WS+ Parameter2)?

    // Parameter1     ::= Parameter
    // Parameter2     ::= Parameter

    // Parameter      ::= Number | Word


    // (* Numbers *)

    // Number         ::= Sign? (Int | Hex | Bin | Float | Char)

    // Sign           ::= "-" | "+"

    // Int            ::= Digit+                   (* promoted to INT or UINT *)

    // Hex            ::= "0x" HexDigit+           (* promoted to UINT, flagged HEX *)

    // Bin            ::= "0b" BinDigit+           (* promoted to UINT/BYTE, flagged BIN *)

    // Float          ::= Sign? Digit+ "." Digit+  (* promoted to FLOAT *)

    // Char           ::= "'" AnyChar "'"          (* promoted to BYTE, flagged CHAR *)

    // NOTE: a leading Sign applies to Int, Hex, and Bin (promoted to INT when
    // present); it does NOT apply to Char literals, which are unsigned by
    // definition.


    // (* Words *)

    // Word           ::= WordChar+

    // WordChar       ::= any non-space, non-control ASCII except LF


    // (* Lexical classes *)

    // Digit          ::= "0" | "1" | "2" | "3" | "4" | "5" | "6" | "7" | "8" | "9"

    // BinDigit       ::= "0" | "1"

    // HexDigit       ::= Digit
    //                 | "a" | "b" | "c" | "d" | "e" | "f"
    //                 | "A" | "B" | "C" | "D" | "E" | "F"

    // WS             ::= (" " | "\t" | "\r")+

    // LF             ::= "\n"

    // AnyChar        ::= any ASCII character except "'" and LF


// ============================================================================
//  BASIC UTILITIES
// ============================================================================

PUBLIC void Parm_Clear(parameter_t* parm)
{
    memset(parm, 0, sizeof(parameter_t));
}

PUBLIC void Parm_Reset_Parse_State(parm_parse_state_t *pps)
{
    memset(pps, 0, sizeof(parm_parse_state_t));
    pps->word_reader.wordp = pps->word_reader.word;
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
        if (val > (UINT32_MAX / 10))
        {
            POST_ERROR("decimal literal overflow!");
            return false;
        }

        uint32_t digit = *ptr - '0';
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

PRIVATE bool check_float(const char* s)
{
    const char* ptr = s;

    if (*ptr == '-' || *ptr == '+')
        ptr++;

    // Must have digits before decimal
    if (!isdigit(*ptr))
        return false;

    while (isdigit(*ptr))
        ptr++;

    if (*ptr != '.')
        return false;

    ptr++;

    // Must have digits after decimal
    if (!isdigit(*ptr))
        return false;

    while (isdigit(*ptr))
        ptr++;

    return (*ptr == '\0');
}

PRIVATE bool convert_float(const char* s, double* out)
{
    double sign = 1.0;
    const char* ptr = s;

    if (*ptr == '-')
    {
        sign = -1.0;
        ptr++;
    }
    else if (*ptr == '+')
    {
        ptr++;
    }

    double val = 0.0;

    while (isdigit(*ptr))
    {
        val = val * 10.0 + (*ptr - '0');
        ptr++;
    }

    ptr++; // skip '.'

    double frac = 0.0;
    double scale = 1.0;

    while (isdigit(*ptr))
    {
        scale *= 0.1;
        frac += (*ptr - '0') * scale;
        ptr++;
    }

    *out = sign * (val + frac);
    return true;
}

// ============================================================================
//  PROMOTION LOGIC
// ============================================================================

PRIVATE void parm_set_val(parameter_t* parm, uint32_t val)
{
    if (val <= 0xFF)
    {
        parm->type = PARM_TYPE_BYTE;
        parm->data.ui = 0;
        parm->data.b = val;
    }
    else
    {
        parm->type = PARM_TYPE_UINT;
        parm->data.ui = val;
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
        *flag_out = PARM_FLAG_IS_BINARY;
        return check_binary((const uint8_t*)s + 2) &&
               convert_binary((const uint8_t*)s + 2, out);
    }

    if (s[0] == '0' && tolower((unsigned char)s[1]) == 'x')
    {
        *flag_out = PARM_FLAG_IS_HEXIDECIMAL;
        return check_hex((const uint8_t*)s + 2) &&
               convert_hex((const uint8_t*)s + 2, out);
    }

    *flag_out = 0;
    return check_decimal((const uint8_t*)s) &&
           convert_decimal((const uint8_t*)s, out);
}

PUBLIC void Parm_Promote(parameter_t* parm)
{
    char* word = parm->data.word;
    size_t len = strlen(word);

    if (len == 0)
        return;

    // FLOAT (grammar allows a leading sign here; check_float/convert_float
    // handle it internally, so this must run before the sign is stripped
    // below).
    if (check_float(word))
    {
        double f;
        convert_float(word, &f);
        parm->type = PARM_TYPE_FLOAT;
        parm->data.f = f;
        return;
    }

    char ch = word[0];
    bool has_sign = (ch == '-' || ch == '+');
    bool negative = (ch == '-');
    const char* rest = has_sign ? (word + 1) : word;

    if (has_sign && rest[0] == '\0')
    {
        // Bare "+"/"-" with nothing after it.
        parm->type = PARM_TYPE_WORD;
        return;
    }

    // CHARACTER LITERAL (unsigned only - a signed char literal is not
    // meaningful, so a leading sign here just falls through to WORD).
    if (!has_sign && ch == '\'' && len == 3 && word[2] == '\'' && word[1] != '\'')
    {
        parm->type = PARM_TYPE_BYTE;
        parm->flag = PARM_FLAG_IS_CHARACTER;
        parm->data.b = word[1];
        parm->data.ui = 0;
        return;
    }

    if (has_sign)
    {
        if (rest[0] == '\'')
        {
            // "-'x'" / "+'x'" - not a valid signed form. Fall through
            // to WORD instead of letting the decimal check below emit a
            // misleading "invalid decimal character" error.
            parm->type = PARM_TYPE_WORD;
            return;
        }

        uint32_t val;
        uint8_t flag;

        if (!parse_unsigned_magnitude(rest, &val, &flag))
        {
            parm->type = PARM_TYPE_WORD;
            return;
        }

        // INT32_MIN's magnitude (0x80000000) is one more than INT32_MAX,
        // so the negative case gets one extra unit of headroom.
        uint32_t limit = negative ? ((uint32_t)INT32_MAX + 1u) : (uint32_t)INT32_MAX;
        if (val > limit)
        {
            POST_ERROR("signed value too large!");
            return;
        }

        parm->type = PARM_TYPE_INT;
        parm->flag = flag;
        parm->data.i = negative ? -(int32_t)val : (int32_t)val;
        return;
    }

    // UNSIGNED "0" on its own
    if (ch == '0' && len == 1)
    {
        parm->type = PARM_TYPE_BYTE;
        parm->data.b = 0;
        return;
    }

    // UNSIGNED hex / binary / decimal (including decimal with a leading 0,
    // e.g. "0123")
    if (isdigit((unsigned char)ch))
    {
        uint32_t val;
        uint8_t flag;

        if (parse_unsigned_magnitude(word, &val, &flag))
        {
            parm->flag = flag;
            parm_set_val(parm, val);
        }
        return;
    }

    // WORD (fallback)
    parm->type = PARM_TYPE_WORD;
}

// ============================================================================
//  CHARACTER PROCESSOR
// ============================================================================

PUBLIC parm_char_result_t Parm_Process_Character(parm_parse_state_t* state,
                                                 parameter_t* parm,
                                                 uint8_t ch)
{
    if (parm->type == PARM_TYPE_UNDEFINED)
    {
        parm->type = PARM_TYPE_WORD;
        Word_Reader_Reset(&state->word_reader);
        
        return Word_Reader_Add(&state->word_reader, ch)
               ? PARM_CHAR_OK
               : PARM_CHAR_OVERFLOW;
    }

    if (parm->type == PARM_TYPE_WORD)
    {
        if (!IS_SPACE(ch))
        {
            return Word_Reader_Add(&state->word_reader, ch)
                   ? PARM_CHAR_OK
                   : PARM_CHAR_OVERFLOW;
        }

        return PARM_CHAR_TERMINATOR;
    }

    POST_ERROR("Invalid parm->type %d\n", parm->type);
    return PARM_CHAR_TERMINATOR;
}

// ============================================================================
//  STRING OUTPUT
// ============================================================================

char* to_binary_trim(uint32_t v, char* buf)
{
    int pos = 0;
    int started = 0;

    for (int i = 31; i >= 0; i--)
    {
        if (v & (1u << i))
            started = 1;

        if (started)
            buf[pos++] = (v & (1u << i)) ? '1' : '0';
    }

    if (!started)
        buf[pos++] = '0';

    buf[pos] = '\0';
    return buf;
}


PUBLIC const char* Parm_TypeString(parameter_t* parm)
{
    const char* result = "Undefined: ";

    switch (parm->type)
    {
        case PARM_TYPE_UNDEFINED:
        {
            result = "Parameter undefined: ";
            break;
        }
        case PARM_TYPE_BYTE:
        {
                 if (parm->flag == PARM_FLAG_IS_BINARY)      { result = "Parameter bin: ";  }
            else if (parm->flag == PARM_FLAG_IS_CHARACTER)   { result = "Parameter char: "; }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL) { result = "Parameter hex: ";  }
            else                                             { result = "Parameter byte: "; }
            break;
        }
        case PARM_TYPE_INT:
        {
            // A signed value keeps its HEX/BIN flag (see Parm_Promote), so
            // this has to branch on flag the same way Parm_toString does -
            // otherwise the two disagree on the prefix for a signed
            // hex/bin parameter.
                 if (parm->flag == PARM_FLAG_IS_BINARY)      { result = "Parameter bin: "; }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL) { result = "Parameter hex: "; }
            else                                             { result = "Parameter int: "; }
            break;
        }
        case PARM_TYPE_UINT:
        {
                 if (parm->flag == PARM_FLAG_IS_BINARY)      { result = "Parameter ubin: "; }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL) { result = "Parameter uhex: "; }
            else                                             { result = "Parameter uint: "; }
            break;
        }
        case PARM_TYPE_FLOAT:
        {
            result = "Parameter float: ";
            break;
        }
        case PARM_TYPE_WORD:
        {
            result = "Parameter word: ";
            break;
        }
        default:
        {
            result = "Parameter type undefined: ";
            break;
        }
    }
    return result;
}



PUBLIC void Parm_toString(parameter_t* parm, char* buff, size_t buff_size)
{
    if (buff_size == 0)
        return;

    *buff = 0;
    buff_size--;

    switch (parm->type)
    {
        case PARM_TYPE_UNDEFINED:
            snprintf(buff, buff_size, "Parameter undefined\n");
            break;

        case PARM_TYPE_BYTE:
        {
            uint8_t val = parm->data.b;

            if (parm->flag == PARM_FLAG_IS_BINARY)
            {
                char bin[33];
                snprintf(buff, buff_size, "Parameter bin: 0b%s\n",
                         to_binary_trim(val, bin));
            }
            else if (parm->flag == PARM_FLAG_IS_CHARACTER)
            {
                snprintf(buff, buff_size, "Parameter char: '%c'\n", val);
            }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL)
            {
                snprintf(buff, buff_size, "Parameter hex: 0x%X\n", val);
            }
            else
            {
                snprintf(buff, buff_size, "Parameter byte: %u\n", val);
            }
            break;
        }

        case PARM_TYPE_INT:
        {
            int32_t val = parm->data.i;
            // Use int64_t for the negation so INT32_MIN doesn't overflow.
            uint32_t mag = (val < 0) ? (uint32_t)(-(int64_t)val) : (uint32_t)val;
            const char* sign = (val < 0) ? "-" : "";

            if (parm->flag == PARM_FLAG_IS_BINARY)
            {
                char bin[33];
                snprintf(buff, buff_size, "Parameter bin: %s0b%s\n", sign, to_binary_trim(mag, bin));
            }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL)
            {
                snprintf(buff, buff_size, "Parameter hex: %s0x%lX\n", sign, mag);
            }
            else
            {
                snprintf(buff, buff_size, "Parameter int: %ld\n", val);
            }
            break;
        }

        case PARM_TYPE_UINT:
        {
            uint32_t val = parm->data.ui;

            if (parm->flag == PARM_FLAG_IS_BINARY)
            {
                char bin[33];
                snprintf(buff, buff_size, "Parameter ubin: 0b%s\n",
                         to_binary_trim(val, bin));
            }
            else if (parm->flag == PARM_FLAG_IS_HEXIDECIMAL)
            {
                snprintf(buff, buff_size, "Parameter uhex: 0x%lX\n", val);
            }
            else
            {
                snprintf(buff, buff_size, "Parameter uint: %lu\n", val);
            }
            break;
        }

        case PARM_TYPE_FLOAT:
            snprintf(buff, buff_size, "Parameter float: %f\n", parm->data.f);
            break;

        case PARM_TYPE_WORD:
            snprintf(buff, buff_size, "Parameter word: \"%s\"\n",
                     parm->data.word);
            break;

        default:
            snprintf(buff, buff_size,
                     "Parameter type undefined: %d\n", parm->type);
            break;
    }
}


PUBLIC void Parms_toString(parameter_t* parm, size_t num_params, char* buff, size_t buff_size)
{
    // Bound the loop by whichever is smaller: the caller's declared count
    // or the hard array cap. The previous version ignored num_params
    // entirely and always walked MAX_PARAMS entries, which reads past a
    // caller's array whenever it holds fewer than MAX_PARAMS parms with
    // no PARM_TYPE_UNDEFINED sentinel right after the real data.
    size_t count = (num_params < MAX_PARAMS) ? num_params : MAX_PARAMS;

    while (count && parm->type != PARM_TYPE_UNDEFINED)
    {
        if (buff_size == 0)
        {
            // Out of room: Parm_toString would just no-op here and leave
            // buff unterminated, so strlen() below would read past the
            // end of the caller's buffer. Stop instead.
            break;
        }

        Parm_toString(parm, buff, buff_size);

        size_t len = strlen(buff);
        buff += len;
        buff_size -= len;

        ++parm, --count;
    }
}



// End of file: parms.c
