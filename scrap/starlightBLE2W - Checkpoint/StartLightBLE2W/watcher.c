// File: watcher.c

#include "common.h"
#include "watcher.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shell.h"

// Todo: No reentrancy/thread-safety guards on the shared globals (Watcher_Table, Watcher_BPtr, etc.)

PRIVATE size_t Watcher_Buff_Size = 0;

PRIVATE char* Watcher_Buff = NULL;

PRIVATE size_t Watcher_Buff_Free = 0;
PRIVATE char* Watcher_BPtr = NULL;

PRIVATE char* Watcher_Table[MAX_WATCHER_RECORDS] = {0};

PUBLIC size_t Watcher_Count = 0;


PUBLIC void Watcher_Clear(void)
{
    if (Watcher_Buff) { *Watcher_Buff = 0; }

    Watcher_BPtr = Watcher_Buff;
    Watcher_Buff_Free = Watcher_Buff_Size;

    Watcher_Count = 0;

    for (int i=0; i < MAX_WATCHER_RECORDS; ++i)
    {
        Watcher_Table[i] = NULL;
    }
}


PUBLIC void Watcher_Set_Buffer(char* buff, size_t buff_size)
{
    Watcher_Buff_Size = buff_size;
    Watcher_Buff = buff;
    Watcher_Clear();
}


PUBLIC bool Watcher_Posted(void)
{
    return Watcher_Count > 0;
}


PUBLIC bool Watcher_Get_Watcher_Line(size_t n, char**watcher_line)
{
    bool result = false;

    if (n < Watcher_Count)
    {
        *watcher_line = Watcher_Table[n];
        result = true;
    }

    return result;
}


PUBLIC uint32_t Watcher_Serial = 0;


PUBLIC void Watcher_Post(const char* fmt, ...)
{
    char msg[MAX_WATCHER_BUFFER_SIZE];

    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    ++Watcher_Serial;                         // Count it even if it can't be stored.

    size_t len = strlen(msg) + 1;           // Including the null.

    if (len == 1) { return; }               // Empty message: ignore.

    printf("%s\n", msg);

    if (!Watcher_Buff || Watcher_Buff_Size < 2) { return; }     // No buffer configured: console only.

    if (len > Watcher_Buff_Size)              // Message can never fit: truncate it.
    {
        len = Watcher_Buff_Size;
        msg[len - 1] = 0;
    }

    if (len > Watcher_Buff_Free || Watcher_Count >= MAX_WATCHER_RECORDS)
    {
        printf("!!!! Watcher buffer full: flushing !!!!\n");

        Watcher_Dump(":::Emptying watcher buffers:::\n");
        Watcher_Clear();                      // Now Watcher_Buff_Free == Watcher_Buff_Size >= len.
    }

    memcpy(Watcher_BPtr, msg, len);
    Watcher_Table[Watcher_Count++] = Watcher_BPtr;

    Watcher_BPtr += len;
    Watcher_Buff_Free -= len;
}


PUBLIC void Watcher_Dump(char* message)
{
    bool is_first = true;
    int n = 0;
    char* watcher_line;

    while (Watcher_Get_Watcher_Line(n, &watcher_line))
    {
        if (is_first)
        {
            is_first = false;
            Post_Output("*** ", 4);
            Post_Output(message, strlen(message));
            printf("%s\n", message);
        }

        Post_Output(watcher_line, strlen(watcher_line));
        printf("*** Watcher[%d]: %s\n", n, watcher_line);
        Post_Output("\n", 1);
        ++n;
    }
}


// End of file: watcher.c
