// File: conn.c

#include "common.h"
#include "conn.h"

#include <hardware/sync.h>


PRIVATE volatile hci_con_handle_t conn_handle[MAX_CONNECTIONS];
PRIVATE volatile uint32_t         conn_gen[MAX_CONNECTIONS];


PUBLIC void Conn_Init(void)
{
    for (int i = 0; i < MAX_CONNECTIONS; ++i) 
    { 
        conn_handle[i] = HCI_CON_HANDLE_INVALID; 
        conn_gen[i] = 0;
    }
}


PUBLIC int Conn_Find(hci_con_handle_t handle)
{
    if (handle == HCI_CON_HANDLE_INVALID) { return CONN_NONE; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i) { if (conn_handle[i] == handle) { return i; } }
    return CONN_NONE;
}



PUBLIC int Conn_Alloc(hci_con_handle_t h)
{
    int slot = Conn_Find(h);
    if (slot != CONN_NONE) { return slot; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (conn_handle[i] == HCI_CON_HANDLE_INVALID)
        {
            ++conn_gen[i];
            __dmb();                    // Generation visible before the handle is.
            conn_handle[i] = h;         // Publish last.
            return i;
        }
    }
    return CONN_NONE;
}

PUBLIC void Conn_Free(int slot)
{
    if (slot >= 0 && slot < MAX_CONNECTIONS) 
    { 
        __dmb();
        conn_handle[slot] = HCI_CON_HANDLE_INVALID; 
    }
}


PUBLIC hci_con_handle_t Conn_Handle(int slot)
{
    return (slot >= 0 && slot < MAX_CONNECTIONS) ? conn_handle[slot] : HCI_CON_HANDLE_INVALID;
}


PUBLIC uint32_t Conn_Gen(int slot) { return (slot >= 0 && slot < MAX_CONNECTIONS) ? conn_gen[slot] : 0; }


PUBLIC int Conn_Count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_CONNECTIONS; ++i) 
    { 
        if (conn_handle[i] != HCI_CON_HANDLE_INVALID) { ++n; } 
    }
    return n;
}


// End file: conn.c
