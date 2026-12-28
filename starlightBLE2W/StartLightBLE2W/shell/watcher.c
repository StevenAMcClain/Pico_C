// File: watcher.c

#include "common.h"
#include "watcher.h"
#include "msglog.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shell.h"
#include "nus_service.h"


// One notification chunk (MAX_MTU_SIZE - 3). Keeping each Post_Event at or below this
// size means one dump line group costs one notifier queue entry instead of one per line.
#define WATCHER_DUMP_CHUNK 244

PRIVATE void watcher_dump(msglog_t* l, const char* header);

// header is non-NULL only for an automatic flush (see below).
PRIVATE msglog_t watcher_log = { .header = "full", .dump = watcher_dump };


// Packs lines back to back into one buffer and posts it when the next line won't fit.
// Lines are emitted exactly as stored, with no separator added, same as before.
typedef struct
{
    char   buf[WATCHER_DUMP_CHUNK];
    size_t len;

} dump_chunk_t;


PRIVATE void chunk_flush(dump_chunk_t* c)
{
    if (c->len) { Post_Event_Nowait(c->buf, (uint16_t)c->len); c->len = 0; }
}
// PRIVATE void chunk_flush(dump_chunk_t* c)
// {
//     if (c->len) { Post_Event(c->buf, (uint16_t)c->len); c->len = 0; }
// }


PRIVATE void chunk_add(dump_chunk_t* c, const char* s, size_t n)
{
    if (n > sizeof(c->buf)) { n = sizeof(c->buf); }        // Can't happen: lines are < MAX_WATCHER_BUFFER_SIZE.

    if (c->len + n > sizeof(c->buf)) { chunk_flush(c); }

    memcpy(c->buf + c->len, s, n);
    c->len += n;
}


PRIVATE void watcher_dump(msglog_t* l, const char* header)
{
    dump_chunk_t chunk = { .len = 0 };

    if (header) printf("!!!! Watcher buffer full: flushing !!!!\n");

    MSGLOG_FOREACH(l, line)
    {
        chunk_add(&chunk, line, strlen(line));
    }

    uint32_t dropped = 0;
    uint32_t truncated = 0;
    MsgLog_Take_Counters(l, &dropped, &truncated);

    if (dropped || truncated)
    {
        char note[64];
        int len = snprintf(note, sizeof(note),
                           "[watcher: %lu dropped, %lu truncated]",
                           (unsigned long)dropped, (unsigned long)truncated);
        if (len > 0)
        {
            size_t n = (size_t)len;
            if (n >= sizeof(note)) n = sizeof(note) - 1;
            chunk_add(&chunk, note, n);
        }
    }

    chunk_flush(&chunk);
}

PUBLIC void Watcher_Report_Stats(void)
{
    uint32_t dropped = 0;
    uint32_t truncated = 0;

    MsgLog_Take_Counters(&watcher_log,
                         &dropped,
                         &truncated);

    if (dropped || truncated)
    {
        printf("[watcher log] dropped=%lu truncated=%lu\n",
               (unsigned long)dropped,
               (unsigned long)truncated);
    }
}

PUBLIC bool Watcher_Copy_Line(size_t index,
                              char* buffer,
                              size_t buffer_size)
{
    return MsgLog_Copy_Line(&watcher_log,
                            index,
                            buffer,
                            buffer_size);
}


PUBLIC void Watcher_Clear(void)                              { MsgLog_Clear(&watcher_log); }
PUBLIC void Watcher_Set_Buffer(char* buff, size_t buff_size) { MsgLog_Set_Buffer(&watcher_log, buff, buff_size); }
PUBLIC bool Watcher_Posted(void)                             { return MsgLog_Posted(&watcher_log); }
PUBLIC void Watcher_Dump(void)                               { MsgLog_Dump(&watcher_log, NULL); }
PUBLIC void Watcher_Flush(void)                              { MsgLog_Flush(&watcher_log, NULL); }


// // O(n): walks the packed lines. Same contract as before.
// // Not locked: call from the same core that posts, or when posting is quiet.
// PUBLIC bool Watcher_Get_Watcher_Line(size_t n, char** watcher_line)
// {
//     if (!watcher_line) { return false; }

//     *watcher_line = NULL;

//     MSGLOG_FOREACH(&watcher_log, line)
//     {
//         if (n-- == 0) { *watcher_line = line; return true; }
//     }

//     return false;
// }


PUBLIC void Watcher_Post(const char* fmt, ...)
{
    if (!fmt) return;

    // On the stack: each caller (either core) gets its own buffer, and MsgLog_Add copies
    // the text before returning, so nested or concurrent posts can't corrupt it.
    char msg[MAX_WATCHER_BUFFER_SIZE];

    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    if (n < 0 || msg[0] == 0) { return; }       // Encoding error or empty message: ignore.

    DBG(0, DEBUG_WATCH, "WATCHER_POST: %s\n", msg);

    MsgLog_Add(&watcher_log, msg, (size_t)n >= sizeof(msg));
}


PUBLIC void Watcher_Init(void)
{
    static char watcher_buffer[WATCHER_BUFFER_SIZE];
    Watcher_Set_Buffer(watcher_buffer, sizeof(watcher_buffer));

    MsgLog_Init(&watcher_log);
}


// End of file: watcher.c
