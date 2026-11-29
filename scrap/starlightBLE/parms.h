// File: parms.h

#ifndef PARMS_H
#define PARMS_H

#include "parser.h"
// #include "matcher.h"

// typedef struct parser_read_buff
// {
//     char* buff_ptr;
//     char* byte_ptr;
//     size_t bytes_left;

//     void (*done)(struct parser_read_buff* buff);

// } PARSER_READ_BUFF;

// extern void Set_Parser_Read_Buffer(char* buff, size_t buffsize, void (*done)(PARSER_READ_BUFF*));



typedef enum
{
    PARM_TYPE_UNDEFINED, // nothing.
    PARM_TYPE_BYTE,      // unsigned 8-bit integer.
    PARM_TYPE_INT,       // signed 32-bit integer.
    PARM_TYPE_UINT,      // unsigned 32-bit integer.
    PARM_TYPE_FLOAT,     // Floating point.
    PARM_TYPE_WORD       // ASCII word (may be name).

} PARM_TYPE;


typedef enum
{
    PARM_FLAG_NONE,                 // No extras.
    PARM_FLAG_IS_CHARACTER,         // Character literal mode:  'c'
    PARM_FLAG_IS_NEGATIVE,          // Negative sign: -123
    PARM_FLAG_IS_BINARY,            // Binary mode: 0b1010
    PARM_FLAG_IS_HEXIDECIMAL,       // Hex mode: 0xFF

} PARM_FLAG;

typedef struct Parmeter
{
    PARM_TYPE type;
    PARM_FLAG flag;

    union
    {
        uint8_t  b;                 // PARM_TYPE_BYTE
        uint32_t i;                 // PARM_TYPE_INT
        uint32_t ui;                // PARM_TYPE_UINT
        double   f;                 // PARM_TYPE_FLOAT
        char word[MAX_WORD_SIZE];   // PARM_TYPE_WORD
    } data;
    
} parameter_t;


typedef enum
{
    PARM_CHAR_OK,          // character consumed, parameter still in progress
    PARM_CHAR_TERMINATOR,  // space or LF reached, parameter is complete
    PARM_CHAR_OVERFLOW,    // word buffer is full — character was rejected

} parm_char_result_t;

typedef struct parm_parse_state
{
    word_reader_t word_reader;      // Word reader for PARM_TYPE_WORD

} parm_parse_state_t;

#define MAX_PARAMS 10

typedef int (*COMMAND_FUNCTION)(parameter_t* p1, parameter_t* p2);

extern parm_char_result_t Parm_Process_Character(parm_parse_state_t* state, parameter_t* parm, uint8_t ch);

extern void Parm_Promote(parameter_t* parm);     // Try to convert word to other types.
extern void Parm_Clear(parameter_t* parm);
extern void Parm_Reset_Parse_State(parm_parse_state_t *pps);

extern void Parm_toString(parameter_t* parm, char* buff, size_t buff_size);
extern void Parms_toString(parameter_t* parm, size_t num_params, char* buff, size_t buff_size);

#endif // PARMS_H

// End of file: parms.h
