// File: msglog.c

#include "common.h"
#include "msglog.h"

#include <string.h>


// -----------------------------------------------------------------------------
// Internal helpers
// -----------------------------------------------------------------------------

// Caller must hold l->lock.

PRIVATE void MsgLog_Clear_Locked(msglog_t* l)
{
    if (l->buff && l->size) { *l->buff = '\0'; }

    l->bptr = l->buff;
    l->free = l->size;
}


// Execute dump outside the critical section.
//
// busy remains true while the callback executes, so nested or concurrent
// MsgLog_Add() calls are rejected.
//
// Caller must have set busy while holding the lock.

PRIVATE void MsgLog_Dump_Busy(msglog_t* l, const char* header)
{
    critical_section_exit(&l->lock);

    if (l->dump)
    {
        l->dump(l, header);
    }

    critical_section_enter_blocking(&l->lock);
}


// -----------------------------------------------------------------------------
// Initialization
// -----------------------------------------------------------------------------

PRIVATE void msglog_ensure(msglog_t* l)
{
    // Lazy initialization is retained for compatibility, but is only safe before
    // the second core starts. Prefer MsgLog_Init() during single-core startup.
    if (!l->inited)
    {
        critical_section_init(&l->lock);
        __dmb();
        l->inited = true;
    }
}


PUBLIC void MsgLog_Init(msglog_t* l)
{
    if (!l) { return; }

    msglog_ensure(l);

    // Initialization is a startup-only operation. Do not call while another
    // core is using this log.
    critical_section_enter_blocking(&l->lock);

    if (!l->busy)
    {
        l->buff = NULL;
        l->size = 0;
        l->bptr = NULL;
        l->free = 0;
        l->busy = false;
        l->dropped = 0;
        l->truncated = 0;
    }

    critical_section_exit(&l->lock);
}


// -----------------------------------------------------------------------------
// Buffer management
// -----------------------------------------------------------------------------

PUBLIC void MsgLog_Clear(msglog_t* l)
{
    if (!l) { return; }
    if (l) { msglog_ensure(l); }

    critical_section_enter_blocking(&l->lock);

    // Do not modify the buffer while a dump callback is using it.
    if (!l->busy)
    {
        MsgLog_Clear_Locked(l);
    }

    critical_section_exit(&l->lock);
}


PUBLIC void MsgLog_Set_Buffer(msglog_t* l, char* buff, size_t size)
{
    if (!l) { return; }
    if (l) { msglog_ensure(l); }

    critical_section_enter_blocking(&l->lock);

    // Reconfiguration is not allowed during a dump.
    if (!l->busy)
    {
        l->buff = buff;
        l->size = size;

        MsgLog_Clear_Locked(l);
    }

    critical_section_exit(&l->lock);
}


// -----------------------------------------------------------------------------
// Status
// -----------------------------------------------------------------------------

PUBLIC bool MsgLog_Posted(const msglog_t* l)
{
    if (!l) { return false; }

    // The lock protects the shared buffer pointers.
    critical_section_t* lock = (critical_section_t*)&l->lock;

    critical_section_enter_blocking(lock);

    bool posted = l->buff && l->bptr != l->buff;

    critical_section_exit(lock);

    return posted;
}


PUBLIC bool MsgLog_Copy_Line(msglog_t* l,
                             size_t index,
                             char* buffer,
                             size_t buffer_size)
{
    if (!l || !buffer || buffer_size == 0)
    {
        return false;
    }

    buffer[0] = '\0';

    msglog_ensure(l);

    critical_section_enter_blocking(&l->lock);

    bool found = false;

    if (l->buff && !l->busy)
    {
        char* p = l->buff;

        while (p < l->bptr)
        {
            size_t len = strlen(p);

            if (index == 0)
            {
                if (len < buffer_size)
                {
                    memcpy(buffer, p, len + 1);
                    found = true;
                }

                break;
            }

            --index;
            p += len + 1;
        }
    }

    critical_section_exit(&l->lock);

    return found;
}


// -----------------------------------------------------------------------------
// Add message
// -----------------------------------------------------------------------------

PUBLIC void MsgLog_Add(msglog_t* l, const char* msg, bool cut)
{
    if (!l || !msg) { return; }
    if (l) { msglog_ensure(l); }

    size_t len = strlen(msg) + 1;       // Including null terminator.

    if (len <= 1) { return; }

    critical_section_enter_blocking(&l->lock);

    // Reject reentrant or concurrent additions.
    if (l->busy)
    {
        ++l->dropped;
        critical_section_exit(&l->lock);
        return;
    }

    l->busy = true;

    if (!l->buff || l->size < 2)
    {
        l->busy = false;
        critical_section_exit(&l->lock);
        return;
    }

    // Limit message to available buffer capacity.
    if (len > l->size)
    {
        len = l->size;
        cut = true;
    }

    // Buffer full: dump existing contents before adding the new message.
    if (len > l->free)
    {
        if (!l->dump)
        {
            ++l->dropped;
            l->busy = false;
            critical_section_exit(&l->lock);
            return;
        }

        MsgLog_Dump_Busy(l, l->header);

        // We have reacquired the lock.
        MsgLog_Clear_Locked(l);
    }

    // Copy into our buffer. Never modify the caller's message.
    memcpy(l->bptr, msg, len);

    // Apply truncation to our copy.
    if (cut)
    {
        if (len >= 4)
        {
            memcpy(l->bptr + len - 4, "...", 3);
        }

        l->bptr[len - 1] = '\0';
        ++l->truncated;
    }

    l->bptr += len;
    l->free -= len;

    l->busy = false;

    critical_section_exit(&l->lock);
}


// -----------------------------------------------------------------------------
// Explicit dump
// -----------------------------------------------------------------------------

PUBLIC void MsgLog_Dump(msglog_t* l, const char* header)
{
    if (!l) { return; }
    if (l) { msglog_ensure(l); }

    critical_section_enter_blocking(&l->lock);

    if (l->busy || !l->dump)
    {
        critical_section_exit(&l->lock);
        return;
    }

    l->busy = true;

    MsgLog_Dump_Busy(l, header);

    l->busy = false;

    critical_section_exit(&l->lock);
}


// -----------------------------------------------------------------------------
// Flush
// -----------------------------------------------------------------------------

// Dump the buffered lines (if there is a dump callback), then empty the buffer.
// Skipped entirely while another dump or add is in progress.
//
PUBLIC void MsgLog_Flush(msglog_t* l, const char* header)
{
    if (!l) { return; }

    msglog_ensure(l);

    critical_section_enter_blocking(&l->lock);

    if (l->busy)
    {
        critical_section_exit(&l->lock);
        return;
    }

    bool posted = l->buff && l->bptr != l->buff;

    if (posted && l->dump)
    {
        l->busy = true;

        MsgLog_Dump_Busy(l, header);        // Releases the lock while the callback runs.

        // Clear only after the callback has finished.
        MsgLog_Clear_Locked(l);

        l->busy = false;
    }
    else
    {
        // Nothing posted, or nobody to dump to: either way, leave the buffer empty.
        // (Before, posted lines with no dump callback were never cleared.)
        MsgLog_Clear_Locked(l);
    }

    critical_section_exit(&l->lock);
}


// -----------------------------------------------------------------------------
// Diagnostic counters
// -----------------------------------------------------------------------------

PUBLIC void MsgLog_Take_Counters(msglog_t* l, uint32_t* dropped, uint32_t* truncated)
{
    if (!l) return;

    msglog_ensure(l);
    critical_section_enter_blocking(&l->lock);

    if (dropped)
    {
        *dropped = l->dropped;
        l->dropped = 0;
    }

    if (truncated)
    {
        *truncated = l->truncated;
        l->truncated = 0;
    }

    critical_section_exit(&l->lock);
}


// End file: msglog.c
