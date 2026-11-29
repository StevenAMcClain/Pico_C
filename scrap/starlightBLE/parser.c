// File: parser.c

#include "common.h"
#include "parser.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "commands.h"
#include "debug.h"
#include "error.h"


#define ASCII_CR '\r'
#define ASCII_LF '\n'

#define IS_SPACE(ch) ((ch) == ' ' || (ch) == '\t' || (ch) == ASCII_CR)

// -----------------------------------------------------------------------------
//#define SHELL_TASK_PERIOD_MS 50

#define TICK_INTERVAL_MS 50                 // Interval for periodic tasks in milliseconds
#define PARSE_TIMEOUT_TICKS (10 * 1000 / TICK_INTERVAL_MS)     // 10 seconds. // Number of ticks before parse timeout occurs.


typedef struct
{
    uint8_t* buffer;         // Current input buffer
    size_t buffer_size;      // Size of the input buffer
    uint8_t* buffer_ptr;     // Pointer to the current position in the buffer
    size_t buffer_remaining; // Remaining space in the buffer

    matcher_t* matcher;

    match_code_t match_code;   // Command (if one matched).

    size_t num_parms;
    parameter_t params[MAX_PARAMS];

    parm_parse_state_t pps;

} input_data_t;


PRIVATE volatile uint32_t Parse_Timeout_Counter;        // Ticks until parse timeout occurs.

PRIVATE read_buff_t Read_Buffer = {0};

PRIVATE input_state_t Parser_State = INPUT_STATE_WAITING_FOR_COMMAND;

PRIVATE input_data_t Input_Data_State = {0};
PRIVATE word_reader_t Command_Word_Reader = {0};


PRIVATE void reset_parse_timer(void)
{
    Parse_Timeout_Counter = PARSE_TIMEOUT_TICKS;   // Reset the parse timeout counter
}


PRIVATE void cancel_parse_timer(void)
{
    Parse_Timeout_Counter = 0;
}


PRIVATE void set_input_buffer(uint8_t* buffer, size_t size)
{
    Input_Data_State.buffer_ptr = Input_Data_State.buffer = buffer;
    Input_Data_State.buffer_remaining = Input_Data_State.buffer_size = size;
}


PUBLIC void Word_Reader_Reset(word_reader_t* word)
{
    word->word_chars_left = MAX_WORD_SIZE;
    word->wordp = word->word;
    *word->wordp = 0;
}


PUBLIC bool Word_Reader_Add(word_reader_t* word, char ch)
//
// Append a character to the word buffer.
// Returns true on success, false if the buffer is full.
//
// The WORD_READER struct maintains:
//   - wordp: current write position inside word[]
//   - word_chars_left: remaining capacity (including space for '\0')
//
// This function guarantees the word is always null‑terminated.
{
    bool result = false;

    if (word->wordp && word->word_chars_left > 1)         // Add to word buffer.
    {
        *word->wordp++ = ch;        // Add the character.
        *word->wordp = 0;           // Always null terminated.
        --word->word_chars_left;    // One spot less.
        result = true;              // Success!
    }

    return result;
}


PRIVATE void reset_input_state(void)
{
    Input_Data_State.match_code = MATCH_CODE_NONE;

    Input_Data_State.num_parms = 0;
    memset(&Input_Data_State.params, 0, sizeof(Input_Data_State.params));

    Matcher_Reset(Input_Data_State.matcher);   // Reset command matcher state
    Word_Reader_Reset(&Command_Word_Reader);

    Parser_State = INPUT_STATE_WAITING_FOR_COMMAND;
}


PRIVATE bool process_word(input_data_t* input_data, word_reader_t* word)
//
// Attempt to interpret the collected word as a command.
// Returns true if the word fully matches a known command.
// Returns false if the word does not match any command.
{
    bool result = false;
    char* wptr = word->word;    // Start scanning from the beginning of the word buffer.    

    Matcher_Reset(input_data->matcher);                                             // Reset command matcher state

    while (*wptr)                                                                   // Feed each character of the word into the matcher.
    {
        input_data->match_code = Matcher_Process(input_data->matcher, *wptr);       // Try to match the command incrementally.

        if (input_data->match_code == MATCH_CODE_FAIL)                              // If matcher reports FAIL, the word cannot be a valid command.
        {
            input_data->match_code = MATCH_CODE_NONE;
            break;
        }
        ++wptr;                                                                     // Advance to next character.
    }

    // If we consumed the entire word AND matcher produced a valid command code,
    // then the word is a recognized command.
    //
    result = (*wptr == '\0' && input_data->match_code > 0);

    // Debug output: show failure or success.
    //
    // if (!result) { DBG(DEBUG_PARSER, "word '%s'\n", word->word); }
    // else         { DBG(DEBUG_PARSER, "match code %d\n", input_data->match_code); }

    return result;
} 


PRIVATE void finish_parameter(parameter_t* parm, input_state_t next_state)
{
    if (parm->type == PARM_TYPE_WORD && Input_Data_State.pps.word_reader.word[0])
    {
        size_t size = sizeof(parm->data.word);

        strncpy(parm->data.word, Input_Data_State.pps.word_reader.word, size - 1);
        parm->data.word[size - 1] = '\0';

        Parm_Promote(parm);
    }
    Parm_Reset_Parse_State(&Input_Data_State.pps);
    Parser_State = next_state;
}

typedef enum
{
    PARM_INPUT_PENDING,      // still collecting characters
    PARM_INPUT_DONE_EMPTY,   // terminator hit, no parameter collected
    PARM_INPUT_DONE_FILLED,  // terminator hit, parameter collected
} parm_input_result_t;


PRIVATE parm_input_result_t process_parameter_input(uint8_t ch, parameter_t* parm,
                                                      input_state_t empty_next_state,
                                                      input_state_t filled_next_state)
//
// Returns PARM_INPUT_PENDING if still collecting (caller should stay put).
// Returns PARM_INPUT_DONE_EMPTY / PARM_INPUT_DONE_FILLED if a terminator was
// hit and the caller should `goto top` to re-dispatch ch in the new state.
{
    if (IS_SPACE(ch) && parm->type == PARM_TYPE_UNDEFINED
        && Input_Data_State.pps.word_reader.word[0] == '\0')
    {
        return PARM_INPUT_PENDING;   // ignore leading space, stay put
    }

    if (ch != ASCII_LF)
    {
        parm_char_result_t pcr = Parm_Process_Character(&Input_Data_State.pps, parm, ch);

        if (pcr == PARM_CHAR_OK)
        {
            return PARM_INPUT_PENDING;     // still collecting, stay put.
        }

        if (pcr == PARM_CHAR_OVERFLOW)
        {
            POST_ERROR("paramter too long!");

            Parm_Reset_Parse_State(&Input_Data_State.pps);
            Parm_Clear(parm);
            Input_Data_State.match_code = MATCH_CODE_NONE;
            Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
            return PARM_INPUT_DONE_EMPTY;
        }
        // else PARM_CHAR_TERMINATOR - fall through, same as LF.
    }

    bool no_param = (parm->type == PARM_TYPE_UNDEFINED
                    && Input_Data_State.pps.word_reader.word[0] == '\0');

    finish_parameter(parm, no_param ? empty_next_state : filled_next_state);

    return no_param ? PARM_INPUT_DONE_EMPTY : PARM_INPUT_DONE_FILLED;
}


PRIVATE void process_input_character(uint8_t ch)
{
    DBG(DEBUG_PARSER, "ch '%c'\n", ch);
top:
    switch (Parser_State)
    {
        case INPUT_STATE_WAITING_FOR_COMMAND:
        {
            if (ch != ASCII_LF && !IS_SPACE(ch))   // Ignore whitespace while waiting for command
            {
                 Parser_State = INPUT_STATE_RECEIVING_WORD;

                 goto top;  // fallthrough via goto: process first non-space char as command (or word) input
            }
            break; 
        }
        case INPUT_STATE_RECEIVING_WORD:
        {
            if (ch != ASCII_LF && !IS_SPACE(ch)) 
            {
                if (!Word_Reader_Add(&Command_Word_Reader, ch))
                {
                    Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
                }
            }
            else 
            {
                process_word(&Input_Data_State, &Command_Word_Reader);

                if (ch == ASCII_LF)
                {
                    Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
                    goto top;  // fallthrough via goto: process first non-space char as command (or word) input
                }
                else
                {
                    Parm_Reset_Parse_State(&Input_Data_State.pps);
                    Parser_State = INPUT_STATE_RECEIVING_PARAMETER;
                }
            }
            break;
        }
        case INPUT_STATE_RECEIVING_NEXT_PARAMETER:
        {
            if (Input_Data_State.num_parms >= MAX_PARAMS)
            {
                Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
                break;
            }

            Parser_State = INPUT_STATE_RECEIVING_PARAMETER;

            // Fall through to INPUT_STATE_RECEIVEING_PARAMTER;
            __attribute__((fallthrough));
        }
        case INPUT_STATE_RECEIVING_PARAMETER:
        {
            switch (process_parameter_input(ch, &Input_Data_State.params[Input_Data_State.num_parms],
                                                INPUT_STATE_SKIP_TO_END_OF_LINE,
                                                INPUT_STATE_RECEIVING_NEXT_PARAMETER))
            {
                case PARM_INPUT_DONE_FILLED:
                {
                    if (Input_Data_State.num_parms < MAX_PARAMS)
                    {
                        ++Input_Data_State.num_parms;
                    }
                    else
                    {
                        Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
                    }
                    goto top;
                }
                case PARM_INPUT_DONE_EMPTY:
                {
                    goto top;
                }
                case PARM_INPUT_PENDING:
                {
                    break;
                }
            }            // bool has_param = false;
                            
            // if (process_parameter_input(ch, &Input_Data_State.params[Input_Data_State.num_parms],
            //                             INPUT_STATE_SKIP_TO_END_OF_LINE,
            //                             INPUT_STATE_RECEIVING_NEXT_PARAMETER,
            //                             &has_param
            //                         ))
            // {
            //     if (has_param)
            //     {
            //         if (Input_Data_State.num_parms < MAX_PARAMS)
            //         {
            //             ++Input_Data_State.num_parms;
            //         }
            //         else
            //         {
            //             Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
            //         }
            //     }
            //     goto top;
            // }
            break;
        }
        case INPUT_STATE_SKIP_TO_END_OF_LINE:
        {
            if (ch == ASCII_LF)
            {
                cancel_parse_timer();      // Cancel parse timeout.

                if (Input_Data_State.match_code > 0)     // do we have a command to process?
                {
                    DBG(DEBUG_PARSER, "Got %d params\n", Input_Data_State.num_parms);

                    matcher_item_t* match = Matcher_Find_Item(Input_Data_State.matcher, Input_Data_State.match_code);

                    Command_Run(match, Input_Data_State.num_parms, Input_Data_State.params);
                }
                else // Not a command process word.
                {
                    char* word = Command_Word_Reader.word;
                    Command_Word(word, Input_Data_State.num_parms, Input_Data_State.params);
                }
                reset_input_state();       // Back to waiting for command.
            }
//            else { DBG(DEBUG_PARSER, "ignore [%d]\n", ch); }
            break;
        }
        default:
        {
            DBG(DEBUG_PARSER, "UNKNOWN INPUT STATE(%d)!\n", Parser_State);
            break;
        }
    }
}


PUBLIC void Parser_Set_Read_Buffer(char* buff, size_t buffsize, void (*done_func)(read_buff_t*))
{
    Read_Buffer.byte_ptr = Read_Buffer.buff_ptr = buff;
    Read_Buffer.bytes_left = buffsize - 1;     // Always leave room for null.
    Read_Buffer.done_func = done_func;
}

#define BUFFER_SAMPLE_SIZE 10

PUBLIC void Parser_Process_Buffer(uint8_t* buffer, size_t buffer_size)
{
    DBG(DEBUG_PARSER, "buffer: buffer '%.*s', size %d\n", BUFFER_SAMPLE_SIZE, buffer, buffer_size);

    set_input_buffer(buffer, buffer_size);          // start with the new buffer

    reset_parse_timer();   // Reset the parse timeout counter on each buffer received.

    while (Input_Data_State.buffer_remaining)       // Process each character in the buffer
    {
        uint8_t ch = *Input_Data_State.buffer_ptr++;      // Get the next character
        Input_Data_State.buffer_remaining--;        // Decrease the remaining space in the buffer

        if (Read_Buffer.bytes_left)                 // Reading a buffer?
        {
            *Read_Buffer.byte_ptr++ = ch;           // Store character.
            *Read_Buffer.byte_ptr = 0;              // Always have null termination.

            if (--Read_Buffer.bytes_left == 0)      // Last one?
            {
                if (Read_Buffer.done_func) { Read_Buffer.done_func(&Read_Buffer); }
            }
        }
        else { process_input_character(ch); }       // Process the character based on the current state
    }
}


PUBLIC void decrement_parse_timer(void)
{
    if (Parse_Timeout_Counter > 0) 
    {
        Parse_Timeout_Counter--; 

        if (Parse_Timeout_Counter == 0) 
        {
            DBG(DEBUG_PARSER, "*** *** Parse timeout occurred. *** ***\n");
            reset_input_state();
            Read_Buffer.bytes_left = 0;            // Cancel buffer reads.
        }
    }
}


PUBLIC void Parser_Initialize(matcher_t* matcher)
{
    Input_Data_State.matcher = matcher;
    reset_input_state();       // Back to waiting for command
}


// End of file: parser.c


// Returns true if a terminator was hit and the caller should `goto top`
// to re-dispatch ch in the new state.
// PRIVATE bool process_parameter_input(uint8_t ch, parameter_t* parm,
//                                       input_state_t empty_next_state,
//                                       input_state_t filled_next_state,
//                                       bool* out_has_param
//                                     )
// {
//     if (IS_SPACE(ch) && parm->type == PARM_TYPE_UNDEFINED
//         && Input_Data_State.pps.word_reader.word[0] == '\0')
//     {
//         *out_has_param = false;
//         return false;   // ignore leading space, stay put
//     }

//     if (ch != ASCII_LF )
//     {
//         parm_char_result_t pcr = Parm_Process_Character(&Input_Data_State.pps, parm, ch);

//         if (pcr == PARM_CHAR_OK)
//         {
//             *out_has_param = false;
//             return false;     // still collecting, stay put.
//         }

//         if (pcr == PARM_CHAR_OVERFLOW)
//         {
//             POST_ERROR("paramter too long!");

//             Parm_Reset_Parse_State(&Input_Data_State.pps);
//             Parm_Clear(parm);
//             Input_Data_State.match_code = MATCH_CODE_NONE;
//             Parser_State = INPUT_STATE_SKIP_TO_END_OF_LINE;
//             *out_has_param = false;
//             return true;
//         }
//         // else PARM_CHAR_TERMINATOR - fall through, same as LF.
//     }

//     bool no_param = (parm->type == PARM_TYPE_UNDEFINED
//                     && Input_Data_State.pps.word_reader.word[0] == '\0');

//     *out_has_param = !no_param;

//     finish_parameter(parm, no_param ? empty_next_state : filled_next_state);

//     return true;
// }


