// File: shell.h

#ifndef SHELL_H
#define SHELL_H

#include "common.h"
#include "conn.h"

extern volatile int Shell_Current_Slot;

extern void Post_Output(const char* buffer, uint16_t buffer_size);
extern void Post_Event(const char* buffer, uint16_t buffer_size);

extern void Shell_Core(void);       // Shell core manager.

extern void Spawn_Shell(void);      // Spawn a new shell.

#endif // SHELL_H

// End of file: shell.h
