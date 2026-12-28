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
    // Safe without a lock: the first call happens on core 0 before core 1 is launched.
    if (!l->inited)
    {
        critical_section_init(&l->lock);
        l->inited = true;
    }
}


PUBLIC void MsgLog_Init(msglog_t* l)
{
    if (!l) { return; }
    if (l) { msglog_ensure(l); }

    // Initialize the synchronization primitive before publishing the log
    // to either core.
    critical_section_init(&l->lock);

    l->buff = NULL;
    l->size = 0;
    l->bptr = NULL;
    l->free = 0;

    l->busy = false;
    l->dropped = 0;
    l->truncated = 0;

    l->dump = NULL;
    l->header = NULL;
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

PUBLIC void MsgLog_Flush(msglog_t* l, const char* header)
{
    if (!l) { return; }
    if (l) { msglog_ensure(l); }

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

        MsgLog_Dump_Busy(l, header);

        // Clear only after the callback has finished.
        MsgLog_Clear_Locked(l);

        l->busy = false;
    }
    else if (!posted)
    {
        MsgLog_Clear_Locked(l);
    }

    critical_section_exit(&l->lock);
}


// End file: msglog.c

#ifdef COMMENT
// File: msglog.c

#include "common.h"
#include "msglog.h"

#include <string.h>


PUBLIC void MsgLog_Clear(msglog_t* l)
{
    if (l->buff && l->size) { *l->buff = 0; }
    l->bptr = l->buff;
    l->free = l->size;
}


PUBLIC void MsgLog_Set_Buffer(msglog_t* l, char* buff, size_t size)
{
    l->buff = buff;
    l->size = size;
    MsgLog_Clear(l);
}


PUBLIC bool MsgLog_Posted(const msglog_t* l) 
{ 
    return l->buff && l->bptr != l->buff; 
}


PUBLIC void MsgLog_Add(msglog_t* l, char* msg, bool cut)
{
    if (l->busy) { ++l->dropped; return; }
    l->busy = true;

    size_t len = strlen(msg) + 1;                       // Including the null.

    if (len > 1 && l->buff && l->size >= 2)
    {
        if (len > l->size) { len = l->size; cut = true; }

        if (cut)
        {
            if (len >= 4) { memcpy(msg + len - 4, "...", 3); }
            msg[len - 1] = 0;
            ++l->truncated;
        }

        if (len > l->free)
        {
            l->dump(l, l->header);                      // busy is set: nested Adds are dropped.
            MsgLog_Clear(l);
        }

        memcpy(l->bptr, msg, len);
        l->bptr += len;
        l->free -= len;
    }

    l->busy = false;
}


PUBLIC void MsgLog_Dump(msglog_t* l, const char* header)
{
    l->busy = true;
    l->dump(l, header);
    l->busy = false;
}


PUBLIC void MsgLog_Flush(msglog_t* l, const char* header)
{
    if (MsgLog_Posted(l)) { MsgLog_Dump(l, header); }
    MsgLog_Clear(l);
}
#endif // COMMENT


#ifdef COMMENT
#include <string.h>
#include <stdlib.h>


void MsgLog_Clear(msglog_t* l)
{
    if (l->buff && l->size) *l->buff = 0;
    l->bptr = l->buff;
    l->free = l->size;
}

bool MsgLog_Posted(const msglog_t* l) { return l->bptr != l->buff; }

void MsgLog_VPost(msglog_t* l, const char* fmt, va_list args)
{
    if (l->busy) { ++l->dropped; return; }
    l->busy = true;

    int n = vsnprintf(l->scratch, l->scratch_size, fmt, args);
    size_t len = strlen(l->scratch) + 1;

    if (len > 1 && l->buff && l->size >= 2)
    {
        if (n < 0 || (size_t)n >= l->scratch_size || len > l->size)
        {
            if (len > l->size) len = l->size;
            if (len >= 4) memcpy(l->scratch + len - 4, "...", 3);
            l->scratch[len - 1] = 0;
            ++l->truncated;
        }

        if (len > l->free)
        {
            l->dump(l);            // busy is still set, so nested posts are dropped
            MsgLog_Clear(l);
        }

        memcpy(l->bptr, l->scratch, len);
        l->bptr += len;
        l->free -= len;
    }

    l->busy = false;
}

void MsgLog_Flush(msglog_t* l)
{
    if (MsgLog_Posted(l)) { l->busy = true; l->dump(l); l->busy = false; }
    MsgLog_Clear(l);
}
#endif   // COMMENT

// End file: msglog.c
