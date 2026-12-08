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

    if (header) { printf("!!!! Watcher buffer full: flushing !!!!\n"); }

    MSGLOG_FOREACH(l, line)
    {
        chunk_add(&chunk, line, strlen(line));
    }

    if (l->dropped || l->truncated)
    {
        char note[64];
        int len = snprintf(note, sizeof(note), "[watcher: %lu dropped, %lu truncated]",
                           (unsigned long)l->dropped, (unsigned long)l->truncated);

        if (len > 0) { chunk_add(&chunk, note, (size_t)len < sizeof(note) ? (size_t)len : sizeof(note) - 1); }

        l->dropped   = 0;
        l->truncated = 0;
    }

    chunk_flush(&chunk);
}


PUBLIC void Watcher_Clear(void)                              { MsgLog_Clear(&watcher_log); }
PUBLIC void Watcher_Set_Buffer(char* buff, size_t buff_size) { MsgLog_Set_Buffer(&watcher_log, buff, buff_size); }
PUBLIC bool Watcher_Posted(void)                             { return MsgLog_Posted(&watcher_log); }
PUBLIC void Watcher_Dump(void)                               { MsgLog_Dump(&watcher_log, NULL); }
PUBLIC void Watcher_Flush(void)                              { MsgLog_Flush(&watcher_log, NULL); }


// O(n): walks the packed lines. Same contract as before.
// Not locked: call from the same core that posts, or when posting is quiet.
PUBLIC bool Watcher_Get_Watcher_Line(size_t n, char** watcher_line)
{
    if (!watcher_line) { return false; }

    *watcher_line = NULL;

    MSGLOG_FOREACH(&watcher_log, line)
    {
        if (n-- == 0) { *watcher_line = line; return true; }
    }

    return false;
}


PUBLIC void Watcher_Post(const char* fmt, ...)
{
    // Cheap early-out so we don't format a message that will be rejected. MsgLog_Add
    // re-checks under the lock, so a stale read here is harmless.
    if (watcher_log.busy) { ++watcher_log.dropped; return; }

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


// End of file: watcher.c
