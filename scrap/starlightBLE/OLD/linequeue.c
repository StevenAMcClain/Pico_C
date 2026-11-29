
#include "common.h"
#include "linequeue.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "hardware/sync.h"

#include "btstdio.h"


#define MAX_LINES      32
#define LINE_LEN       128

PRIVATE char line_buf[MAX_LINES][LINE_LEN];


typedef struct {
    uint8_t items[MAX_LINES];
    volatile uint32_t head;
    volatile uint32_t tail;
} index_queue_t;

PRIVATE index_queue_t q = {0};

PRIVATE bool linqueue_push(uint8_t idx) 
{
    uint32_t next = (q.head + 1) % MAX_LINES;

    if (next == q.tail)
    {
        return false; // full
    }
    q.items[q.head] = idx;
    __dmb();        // memory barrier
    q.head = next;
    __sev();        // send event to wake other core

    return true;
}


PRIVATE bool linqueue_pop(uint8_t *out) 
{
    if (q.tail == q.head)
    {
        return false; // empty
    }
    *out = q.items[q.tail];
    __dmb();        // memory barrier
    q.tail = (q.tail + 1) % MAX_LINES;

    return true;
}


PRIVATE char* linqueue_str(uint8_t idx) 
{
    return line_buf[idx];
}


PUBLIC void process_bluetooth_characters(char* buff, size_t buff_size) 
{
    static uint8_t cur = 0;      // current line buffer index
    static uint8_t pos = 0;      // current write position

    for (size_t i = 0; i < buff_size; ++i)
    {
        char c = buff[i];

        if (c == '\n' || c == '\r')
        {
            if ((i + 1) < buff_size && buff[i+1] == '\n') // handle \r\n
                ++i;

            line_buf[cur][pos] = 0;

            // push index; if full, block
            while (!linqueue_push(cur))
                __wfe();

            // move to next buffer
            cur = (cur + 1) % MAX_LINES;
            pos = 0;
        }
        else if (pos < LINE_LEN - 1) 
        {
            line_buf[cur][pos++] = (char)c;
        }
        // else: silently truncate long lines
    }
}

PRIVATE const char* stristr(const char* haystack, const char* needle)
{
    if (!*needle) return haystack;

    for (; *haystack; haystack++)
    {
        if (tolower((unsigned char)*haystack) == tolower((unsigned char)*needle))
        {
            const char* h = haystack;
            const char* n = needle;

            while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n))
            {
                h++; n++;
            }
            if (!*n) return haystack;
        }
    }
    return NULL;
}

typedef const struct 
{
    const char *keyword;
    void (*handler)(void);
    const char *description;

} command_t;

void cmd_status(void) { printf("do Status\n"); }
void cmd_reset(void)  { printf("do Reset\n"); }
void cmd_help(void)   { printf("do Help\n"); }

PRIVATE command_t commands[] = 
{
    { "status", cmd_status, "Dump status information" },
    { "reset",  cmd_reset,  "Reset the system"  },
    { "help",   cmd_help,   "Show help information"   },
};

#define NUM_COMMANDS  ARRAY_SIZE(commands)

PRIVATE  command_t* find_command_record(const char *line)
{
    for (size_t i = 0; i < NUM_COMMANDS; i++) 
    {
        if (stristr(line, commands[i].keyword)) 
        {
            return &commands[i];
        }
    }
    return NULL;
}


PUBLIC void test_consume_bluetooth() 
{
    uint8_t idx;

    FOREVER
    {
        if (linqueue_pop(&idx)) 
        {
            char* str = linqueue_str(idx);
            size_t len = strlen(str);
            
            printf("Core0 got: %s(%d)\n", str, (int)len);
            BlueTooth_Printf("Core0 got: %s(%d)\n", str, (int)len);

            if (len > 0) 
            {
                command_t* cmd = find_command_record(str);

                if (cmd) 
                {
                    cmd->handler();
                }
                else
                {
                    printf("Unknown command: %s\n", str);
                }
            }
        }
        else { __wfe(); } // wait for event
    }
}

