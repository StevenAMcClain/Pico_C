// File: matcher.c

#include "common.h"
#include "matcher.h"

#include <stdbool.h>
#include <ctype.h>


PUBLIC void Matcher_Reset(matcher_t* matcher)
{
    matcher_item_t* m = matcher->items;
    int count = matcher->item_count;

    while(count--)
    {
        m->match_ptr = m->match_str;
        m->match_fail = false;

        ++m;
    }
}
 

PUBLIC void Matcher_Initialize(matcher_t* matcher, matcher_item_t* items, int count)
{
    matcher->items = items;
    matcher->item_count = count;

    Matcher_Reset(matcher);
}


PUBLIC match_code_t Matcher_Process(matcher_t* matcher, uint8_t ch)
{
    ch = tolower(ch);  // Convert character to lowercase for case-insensitive matching

    bool got_one = false;
    matcher_item_t* m = matcher->items;

    for (int i = 0; i < matcher->item_count; ++i, ++m)
    {
        if (!m->match_fail && (char)ch == *m->match_ptr++)
        {
            got_one = true;

            if (!*m->match_ptr) { return m->match_code; }
        }
        else 
        {
            if (matcher->allow_wrap) { m->match_ptr = m->match_str; }
            else                     { m->match_fail = true; }
        }
    }

    return got_one ? MATCH_CODE_NONE : MATCH_CODE_FAIL;
}


PUBLIC matcher_item_t* Matcher_Find_Item(matcher_t* matcher, match_code_t code)
{
    matcher_item_t* m = matcher->items;
    int count = matcher->item_count;

    while (count--)
    {
        if (m->match_code == code) { return m; }  // Return the matcher_item
        ++m;   // Next match record
    }

    return NULL;  // No match found
}


// EndFile: matcher.c
