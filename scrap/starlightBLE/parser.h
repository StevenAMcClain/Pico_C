// File: parser.h

#ifndef PARSER_H
#define PARSER_H

#include "matcher.h"


#define ASCII_CR '\r'
#define ASCII_LF '\n'

#define IS_SPACE(ch) ((ch) == ' ' || (ch) == '\t' || (ch) == ASCII_CR)


typedef enum
{
    INPUT_STATE_WAITING_FOR_COMMAND,
    INPUT_STATE_RECEIVING_WORD,
    INPUT_STATE_PROCESS_WORD,

    INPUT_STATE_RECEIVING_PARAMETER,
    INPUT_STATE_RECEIVING_NEXT_PARAMETER,

    INPUT_STATE_SKIP_TO_END_OF_LINE,

} input_state_t;


typedef struct word_reader
{
    char word[MAX_WORD_SIZE];  // Buffer for word.
    char* wordp;               // points to next
    size_t word_chars_left;    // number of spots left in word buffer.

} word_reader_t;


typedef struct Read_Buffer
{
    char* buff_ptr;
    char* byte_ptr;
    size_t bytes_left;

    void (*done_func)(struct Read_Buffer* buff);

} read_buff_t;


extern void Parser_Set_Read_Buffer(char* buff, size_t buffsize, void (*done)(read_buff_t*));

extern void Parser_Initialize(matcher_t* /*matcher*/);

extern void Parser_Process_Buffer(uint8_t* /*buffer*/, size_t /*buffer_size*/);

extern void Word_Reader_Reset(word_reader_t* word);
extern bool Word_Reader_Add(word_reader_t* word, char ch);

extern void decrement_parse_timer(void);

#endif // PARSER_H

// End of file: parser.h




// typedef enum
// {
//     PARM_CHAR_OK,          // character consumed, parameter still in progress
//     PARM_CHAR_TERMINATOR,  // space or LF reached, parameter is complete
//     PARM_CHAR_OVERFLOW,    // word buffer is full — character was rejected

// } parm_char_result_t;
// typedef enum
// {
//     PARM_TYPE_UNDEFINED, // nothing.
//     PARM_TYPE_BYTE,      // unsigned 8-bit integer.
//     PARM_TYPE_INT,       // signed 32-bit integer.
//     PARM_TYPE_UINT,      // unsigned 32-bit integer.
//     PARM_TYPE_FLOAT,     // Floating point.
//     PARM_TYPE_WORD       // ASCII word (may be name).

// } PARM_TYPE;


// typedef enum
// {
//     PARM_FLAG_NONE,                 // No extras.
//     PARM_FLAG_IS_CHARACTER,         // Character literal mode:  'c'
//     PARM_FLAG_IS_NEGATIVE,          // Negative sign: -123
//     PARM_FLAG_IS_BINARY,            // Binary mode: 0b1010
//     PARM_FLAG_IS_HEXIDECIMAL,       // Hex mode: 0xFF

// } PARM_FLAG;

// typedef struct Parmeter
// {
//     PARM_TYPE type;
//     PARM_FLAG flag;

//     union
//     {
//         uint8_t  b;                 // PARM_TYPE_BYTE
//         uint32_t i;                 // PARM_TYPE_INT
//         uint32_t ui;                // PARM_TYPE_UINT
//         double   f;                 // PARM_TYPE_FLOAT
//         char word[MAX_WORD_SIZE];   // PARM_TYPE_WORD
//     } data;
    
// } parameter_t;

// typedef int (*COMMAND_FUNCTION)(parameter_t* p1, parameter_t* p2);

