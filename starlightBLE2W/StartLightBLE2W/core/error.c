// File: error.c

#include "common.h"
#include "error.h"
#include "msglog.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shell.h"
#include "nus_service.h"


#define ERROR_FULL_HEADER ":::Emptying error buffers:::\n"

PUBLIC uint32_t Error_Serial = 0;

PRIVATE void error_dump(msglog_t* l, const char* header);

PRIVATE msglog_t error_log = { .header = ERROR_FULL_HEADER, .dump = error_dump };


typedef struct { char buf[244]; size_t len; } out_chunk_t;     // 244 = one notification chunk


PUBLIC void Error_Halt_Forever(const char* msg)
{
    while (true)
    {
        printf("FATAL: %s\n", msg);
        sleep_ms(2000);
    }
}




PRIVATE void out_flush(out_chunk_t* c)
{
    if (c->len) { Post_Output_Nowait(c->buf, (uint16_t)c->len); c->len = 0; }
}

//PRIVATE void out_flush(out_chunk_t* c) { if (c->len) { Post_Output(c->buf, (uint16_t)c->len); c->len = 0; } }

PRIVATE void out_add(out_chunk_t* c, const char* s)
{
    size_t n = strlen(s);
    if (n > sizeof(c->buf)) { n = sizeof(c->buf); }
    if (c->len + n > sizeof(c->buf)) { out_flush(c); }
    memcpy(c->buf + c->len, s, n);
    c->len += n;
}

PRIVATE void error_dump(msglog_t* l, const char* header)
{
    out_chunk_t out = { .len = 0 };
    int n = 0;

    MSGLOG_FOREACH(l, line)
    {
        if (n == 0 && header) { out_add(&out, header); printf("%s\n", header); }

        out_add(&out, line);
        out_add(&out, "\n");
        printf("*** Error[%d]: %s\n", n, line);
        ++n;
    }

    out_flush(&out);

    uint32_t dropped = 0;
    uint32_t truncated = 0;

    MsgLog_Take_Counters(l, &dropped, &truncated);

    if (dropped || truncated)
    {
        printf("*** Error log: %lu dropped, %lu truncated\n",
            (unsigned long)dropped,
            (unsigned long)truncated);
    }

    // if (l->dropped || l->truncated)
    // {
    //     printf("*** Error log: %lu dropped, %lu truncated\n",
    //            (unsigned long)l->dropped, (unsigned long)l->truncated);
    //     l->dropped = 0;
    //     l->truncated = 0;
    // }
}

PUBLIC void Error_Report_Stats(void)
{
    uint32_t dropped = 0;
    uint32_t truncated = 0;

    MsgLog_Take_Counters(&error_log,
                         &dropped,
                         &truncated);

    if (dropped || truncated)
    {
        printf("[error log] dropped=%lu truncated=%lu\n",
               (unsigned long)dropped,
               (unsigned long)truncated);
    }
}

PUBLIC void Error_Clear(void)                              { MsgLog_Clear(&error_log); }
PUBLIC void Error_Set_Buffer(char* buff, size_t buff_size) { MsgLog_Set_Buffer(&error_log, buff, buff_size); }
PUBLIC bool Error_Posted(void)                             { return MsgLog_Posted(&error_log); }
PUBLIC void Error_Dump(const char* message)                { MsgLog_Dump(&error_log, message); }
PUBLIC void Error_Flush(const char* message)               { MsgLog_Flush(&error_log, message); }


PUBLIC void* Error_Post(const char* fmt, ...)
{
    char msg[MAX_ERROR_SIZE];

    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    ++Error_Serial;                         // Count it even if it can't be stored.

    // On an encoding error the contents of msg are unspecified, so don't trust it.
    if (n < 0) { msg[0] = '\0'; }

    if (msg[0] == '\0') { return NULL; }    // Empty or unformattable message: ignore.

    printf("%s\n", msg);                    // Console always gets it, even if the log drops it.

    // vsnprintf returns the length it WANTED, so n >= sizeof(msg) means msg was cut short.
    MsgLog_Add(&error_log, msg, (size_t)n >= sizeof(msg));

    return NULL;
}


PUBLIC void Error_Init(void)
{
    static char error_buffer[ERROR_BUFFER_SIZE];
    Error_Set_Buffer(error_buffer, sizeof(error_buffer));

    MsgLog_Init(&error_log);
}


// End of file: error.c
