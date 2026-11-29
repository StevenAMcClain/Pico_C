// File: conn.h

#pragma once
#include <stdint.h>
#include <btstack.h>

#define MAX_CONNECTIONS 4
#define CONN_NONE       (-1)

int              Conn_Alloc(hci_con_handle_t h);   // Slot, or CONN_NONE if full. Core 0 only.
int              Conn_Find(hci_con_handle_t h);    // Slot, or CONN_NONE.
void             Conn_Free(int slot);              // Core 0 only.
hci_con_handle_t Conn_Handle(int slot);            // HCI_CON_HANDLE_INVALID if free. Any core.
uint8_t          Conn_Gen(int slot);               // Bumped on every alloc; detects slot reuse.
int              Conn_Count(void);

// End file: conn.h
