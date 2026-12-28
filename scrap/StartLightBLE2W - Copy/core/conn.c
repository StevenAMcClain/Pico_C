// File: conn.c

#include "common.h"
#include "conn.h"


PRIVATE volatile hci_con_handle_t conn_handle[MAX_CONNECTIONS];
PRIVATE volatile uint8_t          conn_gen[MAX_CONNECTIONS];
PRIVATE bool                      conn_inited = false;


PRIVATE void conn_init(void)
{
    for (int i = 0; i < MAX_CONNECTIONS; ++i) { conn_handle[i] = HCI_CON_HANDLE_INVALID; }
    conn_inited = true;
}


PUBLIC int Conn_Find(hci_con_handle_t h)
{
    if (!conn_inited) { conn_init(); }
    if (h == HCI_CON_HANDLE_INVALID) { return CONN_NONE; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i) { if (conn_handle[i] == h) { return i; } }
    return CONN_NONE;
}


PUBLIC int Conn_Alloc(hci_con_handle_t h)
{
    int slot = Conn_Find(h);                     // Duplicate event: reuse the slot.
    if (slot != CONN_NONE) { return slot; }

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (conn_handle[i] == HCI_CON_HANDLE_INVALID)
        {
            ++conn_gen[i];
            conn_handle[i] = h;                  // Publish last.
            return i;
        }
    }
    return CONN_NONE;
}


PUBLIC void Conn_Free(int slot)
{
    if (slot >= 0 && slot < MAX_CONNECTIONS) { conn_handle[slot] = HCI_CON_HANDLE_INVALID; }
}


PUBLIC hci_con_handle_t Conn_Handle(int slot)
{
    if (!conn_inited) { conn_init(); }
    return (slot >= 0 && slot < MAX_CONNECTIONS) ? conn_handle[slot] : HCI_CON_HANDLE_INVALID;
}


PUBLIC uint8_t Conn_Gen(int slot) { return (slot >= 0 && slot < MAX_CONNECTIONS) ? conn_gen[slot] : 0; }


PUBLIC int Conn_Count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_CONNECTIONS; ++i) { if (Conn_Handle(i) != HCI_CON_HANDLE_INVALID) { ++n; } }
    return n;
}


// End file: conn.c
