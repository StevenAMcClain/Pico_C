// File: conn.h

#pragma once
#include <stdint.h>
#include <btstack.h>

#define MAX_CONNECTIONS 4
#define CONN_NONE       (-1)

extern void             Conn_Init(void);
extern int              Conn_Alloc(hci_con_handle_t handle);   // Slot, or CONN_NONE if full. Core 0 only.
extern int              Conn_Find(hci_con_handle_t handle);    // Slot, or CONN_NONE.
extern void             Conn_Free(int slot);              // Core 0 only.
extern void             Conn_Retire(int slot);            // Link gone, keep slot reserved. Core 0 only.
extern hci_con_handle_t Conn_Handle(int slot);            // HCI_CON_HANDLE_INVALID if free or retired. Any core.
extern uint32_t         Conn_Gen(int slot);               // Bumped on every alloc; detects slot reuse.
extern int              Conn_Count(void);

// End file: conn.h
