// File: msglog.h

// File: msglog.h
#pragma once

#include "pico/critical_section.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct msglog
{
    critical_section_t lock;

    bool inited;
    
    char*  buff;
    size_t size;
    size_t free;
    char*  bptr;                    // Next write position.

    const char* header;             // Passed to dump() on an automatic flush.
    uint32_t dropped, truncated;
    volatile bool busy;             // Set during Add and Dump; nested Adds are dropped.

    void (*dump)(struct msglog*, const char* header);

} msglog_t;

// Lines are packed back to back, each null-terminated.
#define MSGLOG_FOREACH(l, p) for (char* p = (l)->buff; p && p < (l)->bptr; p += strlen(p) + 1)

// Call once on core 0 before launching core 1; initializes the per-log lock/state.
extern void MsgLog_Init(msglog_t* l);
extern void MsgLog_Set_Buffer(msglog_t* l, char* buff, size_t size);
extern void MsgLog_Clear(msglog_t* l);
extern bool MsgLog_Posted(const msglog_t* l);
extern void MsgLog_Add(msglog_t* l, const char* msg, bool cut);
extern void MsgLog_Dump(msglog_t* l, const char* header);
extern void MsgLog_Flush(msglog_t* l, const char* header);

// Atomically retrieve and clear diagnostic counters.
extern void MsgLog_Take_Counters(msglog_t* l, uint32_t* dropped, uint32_t* truncated);

extern bool MsgLog_Copy_Line(msglog_t* l, size_t index, char* buffer, size_t buffer_size);

// End file: msglog.h
