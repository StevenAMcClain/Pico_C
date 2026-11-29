// File: atom.h

#ifndef ATOM_H
#define ATOM_H

#include "magic.h"

typedef double FLOAT_TYPE;
typedef uint32_t INT_TYPE;


typedef enum operator
{
    OP_UNKNOWN = 0,      // Always must be zero.

    OP_COMMAND,

    // Postfix / primary
    OP_CALL,        // ()
    OP_INDEX,       // []
    OP_MEMBER,      // .

    // Unary
    OP_NEG,         // unary -
    OP_POS,         // unary +
    OP_NOT,         // !
    OP_BITNOT,      // ~

    // Multiplicative
    OP_MUL,
    OP_DIV,
    OP_MOD,

    // Additive
    OP_ADD,
    OP_SUB,

    // Shift
    OP_SHL,
    OP_SHR,

    // Relational
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,

    // Equality
    OP_EQ,
    OP_NE,

    // Bitwise
    OP_AND,
    OP_XOR,
    OP_OR,

    // Logical
    OP_LAND,
    OP_LOR,

    // Assignment
    OP_ASSIGN,
    OP_ADD_ASSIGN,
    OP_SUB_ASSIGN,
    OP_MUL_ASSIGN,
    OP_DIV_ASSIGN,
    OP_SHL_ASSIGN,
    OP_SHR_ASSIGN,
    OP_AND_ASSIGN,
    OP_XOR_ASSIGN,
    OP_OR_ASSIGN,
    OP_MOD_ASSIGN,

    OP_MAX
} operator_t;


typedef enum
{
    ATOM_TYPE_UNDEFINED,    // nothing.
    ATOM_TYPE_BOOL,         // boolean value (stored in i)
    ATOM_TYPE_BYTE,         // unsigned 8-bit integer.
    ATOM_TYPE_INT,          // signed 32-bit integer.
    ATOM_TYPE_UINT,         // unsigned 32-bit integer.
    ATOM_TYPE_FLOAT,        // Floating point.
    ATOM_TYPE_WORD,         // ASCII word (may be name).
    ATOM_TYPE_OPERATOR,     // Operator
    ATOM_TYPE_PUNCTUATION,  // Punctuation
    ATOM_TYPE_RSTRING,      // Relative string (stored in i)
    ATOM_TYPE_STRING,       // String (stored in ptr)
    ATOM_TYPE_COMMAND,      // A pointer to a Command
    ATOM_TYPE_ATOM,         // A pointer to an atom
    ATOM_TYPE_VARIABLE,     // A pointer to a variable.

} atom_type_t;


typedef enum
{
    ATOM_FLAG_NONE           = 0,   // No extras.
    ATOM_FLAG_IS_CHARACTER   = 1,   // Character literal mode:  'c'
    ATOM_FLAG_IS_NEGATIVE    = 2,   // Negative sign: -123
    ATOM_FLAG_IS_BINARY      = 3,   // Binary mode: 0b1010
    ATOM_FLAG_IS_HEXIDECIMAL = 4,   // Hex mode: 0xFF

    ATOM_FLAG_IS_POINTER     = 16,
    ATOM_FLAG_IS_READONLY    = 32

} atom_flag_t;

#define ATOM_FLAG_FORMAT_MASK 0x000F


typedef struct atom
{
    magic_t magic;                  // Must be ATOM_MAGIC

    atom_type_t type;
    atom_flag_t flags;
    int32_t link;                   // Relative offset to next atom.

    union
    {
        uint8_t b;                  // ATOM_TYPE_BYTE
        int32_t i;                  // ATOM_TYPE_INT
        uint32_t ui;                // ATOM_TYPE_UINT
        FLOAT_TYPE f;               // ATOM_TYPE_FLOAT
        operator_t op;              // ATOM_TYPE_OPERATOR
        volatile void* ptr;         // ATOM_TYPE_(*)
        ptrdiff_t rptr;             // ATOM_TYPE_RSTRING
        char word[MAX_WORD_SIZE];   // ATOM_TYPE_WORD

    } data;
    
} atom_t;


#define ATOM_VAL(a, t, v) (((a)->flags & ATOM_FLAG_IS_POINTER) ? *((volatile t*)(a)->data.ptr) : (a)->data.v)

#define PTR_RLINK(base, dest) ((ptrdiff_t)((char*)(dest) - (char*)(base)))
#define RLINK_PTR(base, offs) ((void*)((char*)(base) + (ptrdiff_t)(offs)))

extern const char* Atom_TypeString(atom_t* atom);

extern void Atom_Zap(atom_t* atom);

extern void Atom_Copy(atom_t* dest, const atom_t* src);

extern void Atom_Promote(atom_t* atom);     // Try to convert word to 'better' type.

extern void Atom_Promote_List(atom_t* atom);

extern void Atom_Dump(atom_t* atom, char** buffp, size_t* sizep);

extern  void Atom_Dump_List(atom_t* atom, char** buffp, size_t* sizep);

extern const char* Operator_String(operator_t op);

#endif // ATOM_H

// End of file: atom.h
