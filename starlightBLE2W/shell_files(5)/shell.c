// File: shell.c

#include "common.h"
#include "shell.h"

#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#include <hardware/sync.h>
#include <pico/flash.h>
#include <pico/stdlib.h>

#include "var_heap.h"
#include "ABLE_service.h"   // For: Att_Poll_Changes()
#include "balloc.h"
#include "BLECore.h"        // For: BLE_Set_Node_Name()
#include "command.h"
#include "error.h"
#include "evaluator.h"
#include "lexer.h"
#include "print.h"
#include "spsc_queue.h"             // Lock-free single-producer/single-consumer queue between cores.
#include "stack_monitor.h"
#include "variables.h"
#include "var_list.h"
#include "watcher.h"
#include "cmd_when.h"

#define RESULT_BUFF_SIZE 250

#define LEXER_HEAP_SIZE (16 * 1024)           // Maximum room for atom list and expression tree.
PRIVATE lexer_h lexers[MAX_CONNECTIONS];      // One per slot: no shared parse state.

// -----------------------------------------------------------------------------
#define WHEN_HEAP_SIZE (4 * 1024)

PRIVATE alignas(max_align_t) uint8_t when_heap_mem[WHEN_HEAP_SIZE];
PRIVATE context_t when_context;

// -----------------------------------------------------------------------------
#define TICK_INTERVAL_MS 50                 // Interval for periodic tasks in milliseconds
PRIVATE repeating_timer_t tick_timer;       // Timer for periodic tasks
PUBLIC volatile uint32_t now_ms = 0;        // Current time in milliseconds.

// -----------------------------------------------------------------------------
PRIVATE bool tick_timer_cb(repeating_timer_t *rt)    // This runs every interval
{
    UNUSED(rt);  // Not used in this callback, but required by the function signature.

    now_ms = to_ms_since_boot(get_absolute_time());
    __sev();                                // Make sure core 1 wakes to poll.

    // Here you can add any periodic tasks that need to run every TICK_INTERVAL_MS milliseconds.

    // Parse_Timer_Tick();   // Decrement the parse timer if it's running

    return true;    // return true to keep repeating
}


//-----------------------------------------------------------------------------------------
//
PRIVATE void post_results(context_t* context, const atom_t* result)
{
    if (!Balloc_Reserve(context->heap)) { POST_ERROR("Can't reserve heap for result"); return; }

    char*  msg  = Balloc_Top(context->heap);
    char*  msgp = msg;
    size_t len  = Balloc_Left(context->heap);

    if (!msg || len < 2)
    {
        Balloc_Release(context->heap);
        POST_ERROR("No room for result");
        return;
    }

    *msg = 0;                                   // Print_Atom may write nothing at all

    Print_Atom(result, &msgp, &len, true);

    if (len > 1) { --len; *msgp++ = '\n'; *msgp = 0; }

    size_t used = (size_t)((uint8_t*)Balloc_Next(context->heap) - (uint8_t*)Balloc_Base(context->heap));

    DBG(0, DEBUG_RESULTS, ": \"%s\"\n[%u]\n", msg, (unsigned)used);

    if ((DEBUG_RESULTS & Debug_Mask) == DEBUG_RESULTS)
    {
        BUFF_WRITER_WRITE(&msgp, &len, "[%u]\n", (unsigned)used);
    }

    if (*msg) { Post_Output(msg, 0); }

    Balloc_Release(context->heap);              // Release after posting: msg lives in the reserved area
}


PRIVATE void lexer_process(context_t* context, atom_t* first)
//
// Hand the finished atom list on, then start a fresh line.
{
    atom_t* atom = Lexer_Trim_End(first);

    if (atom)
    {
        size_t old_error_serial = Error_Serial;   // Remember last error serial for this line.

        Atom_Promote_List(atom);          // First atom is at base of heap.

        D(DEBUG_LEXER_DUMP, Lexer_Dump(lexers[Shell_Current_Slot]));

        atom_t *list = Expr_List_Build(context, atom);

        if (Error_Serial != old_error_serial) { POST_ERROR("error(s) in line"); return; }

        if (!list)  { return; }

        const atom_t* result = Eval_Expr_List(context, list);

        if (result) { post_results(context, result); }

        else { POST_ERROR("Expr return no result!"); }
    }
}


PRIVATE bool shell_initialize()
{
    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        lexers[i] = Lexer_Initialize(LEXER_HEAP_SIZE, lexer_process);

        if (!lexers[i])
        {
            POST_ERROR("Lexer_Initialize failed (slot %d)", i);
            return false;
        }
    }

    when_context.heap = Balloc_Init(when_heap_mem, sizeof when_heap_mem);

    if (!when_context.heap)
    {
        POST_ERROR("WHEN heap initialization failed");
        return false;
    }

    When_Initialize();

    flash_safe_execute_core_init();  // Initialize flash access for multicore operation

    add_repeating_timer_ms(TICK_INTERVAL_MS, tick_timer_cb, NULL, &tick_timer);                   // Start the periodic timer tick

    return true;
}



#define SESSION_LINE_MAX 1024       // Longest accepted input line. Per slot.

typedef struct
{
    char     line[SESSION_LINE_MAX];
    uint16_t len;
    uint32_t gen;                   // Conn_Gen() at OPEN; stale DATA is ignored.
    bool     active;
    bool     discarding;            // Dropping the rest of an over-long line.

} session_t;

PRIVATE session_t sessions[MAX_CONNECTIONS];

PUBLIC volatile int Shell_Current_Slot = CONN_NONE;     // Slot running the current command, else CONN_NONE.


// Run one complete line with replies and errors routed to its session.
PRIVATE void run_line(int slot, session_t* s)
{
    Shell_Current_Slot = slot;

    Lexer_Process_Buffer(lexers[slot], s->line, s->len);       // One complete line, including its '\n'.

    if (Error_Posted()) { Error_Flush("Errors:\n"); }   // Goes to this session.

    Shell_Current_Slot = CONN_NONE;

    s->len = 0;
}


PRIVATE void line_too_long(int slot)
{
    Shell_Current_Slot = slot;

    Lexer_Discard(lexers[slot]);            // Drop any open comment or continuation too.

    POST_ERROR("line too long (max %d)", SESSION_LINE_MAX);
    Error_Flush("Errors:\n");

    Shell_Current_Slot = CONN_NONE;
}


// Called by consume() for every message from core 0, in order.
PRIVATE void shell_packet(spsc_type_t type, int slot, uint32_t gen, const char* d, uint16_t n)
{
    session_t* s = &sessions[slot];                     // post() already range-checked slot.

    switch (type)
    {
        case SPSC_OPEN:
            memset(s, 0, sizeof *s);
            s->active = true;
            s->gen    = gen;
            Lexer_Discard(lexers[slot]);
            Var_Close_Session(slot);                    // Clear any watches left by a previous client.
            break;

        case SPSC_CLOSE:
            memset(s, 0, sizeof *s);
            Lexer_Discard(lexers[slot]);                // Never execute a half-finished line.
            Var_Close_Session(slot);                    // Drop this client's watches.
            break;

        case SPSC_DATA:
            if (!s->active || s->gen != gen) { break; }         // Stale: previous occupant's data.

            for (uint16_t i = 0; i < n; ++i)
            {
                char c = d[i];

                if (s->discarding)                              // Skip to the end of the bad line.
                {
                    if (c == '\n') { s->discarding = false; }
                    continue;
                }

                if (s->len >= sizeof s->line)
                {
                    s->len = 0;
                    s->discarding = (c != '\n');
                    line_too_long(slot);
                    continue;
                }

                s->line[s->len++] = c;

                if (c == '\n') { run_line(slot, s); }
            }
            break;
    }
}
// PRIVATE void process_buffer(char* buff, size_t buff_size)
// {
//     Lexer_Process_Buffer(lexer, buff, buff_size);
// }


// -----------------------------------------------------------------------------
PUBLIC void Shell_Core(void)
//
// Shell main loop entry point.  This runs on core1 and never returns.
{
    Core1_Setup_Stack_Monitor();

    if (!shell_initialize())
        return;

    add_vars(lexers[0]);                    // B_SIZE: all lexer heaps are the same size.

    while (1)
    {
        while (consume(shell_packet))           // Drain everything queued.
        {
            VarHeap_Reclaim();              // Between packets: nothing is evaluating.
        }

        // Raised outside a command, so Shell_Current_Slot is CONN_NONE: output is broadcast.
        if (Error_Posted())   { Error_Flush("Errors:\n"); }

        Att_Poll_Changes();

        When_Poll(&when_context);

        Var_Refresh_Watched();              // Dirty now, volatile at their interval.
        VarHeap_Reclaim();

        if (Watcher_Posted()) { Watcher_Flush(); }

        __wfe();        // A push (__sev in post) or the tick timer wakes us.
    }
}


// End of file: shell.c



