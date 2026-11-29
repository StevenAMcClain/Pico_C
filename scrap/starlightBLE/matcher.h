// File: matcher.h

#ifndef MATCHER_H
#define MATCHER_H

typedef enum Match_Code
{
    MATCH_CODE_FAIL = -1,
    MATCH_CODE_NONE = 0,

} match_code_t;


typedef struct Matcher_Item
{
    bool match_fail;                // Give up on this one.
    const char* match_str;          // Full match string.
    const char* match_ptr;          // Current match position.
    match_code_t match_code;        // Match code when matched.

    void* command_function;
    void* user_data;  // Optional user data associated with this match item

} matcher_item_t;


typedef struct Matcher
{
    bool allow_wrap;
    
    int item_count;
    matcher_item_t* items;

} matcher_t;


extern void Matcher_Initialize(matcher_t* /*matcher*/, matcher_item_t* /*items*/, int /*count*/);

extern void Matcher_Reset(matcher_t* /*matcher*/);

extern matcher_item_t* Matcher_Find_Item(matcher_t* /*matcher*/, match_code_t /*code*/);

extern match_code_t Matcher_Process(matcher_t* /*matcher*/, uint8_t /*ch*/);

#endif // MATCHER_H


// Endfile: matcher.h
