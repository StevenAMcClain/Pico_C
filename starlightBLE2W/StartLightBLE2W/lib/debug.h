// File: debug.h

#ifndef DEBUG_H
#define DEBUG_H

#include <stdio.h>

extern volatile uint32_t Debug_Mask;
extern volatile uint32_t Debug_Level;

#define DEBUG_PRINTF     BIT(0)
#define DEBUG_BUSY       BIT(1)
#define DEBUG_BLOB       BIT(2)
#define DEBUG_BALLOC     BIT(3)
#define DEBUG_PARSER     BIT(4)
#define DEBUG_CONFIG     BIT(5)
#define DEBUG_SCENES     BIT(6)
#define DEBUG_BLUETOOTH  BIT(7)
#define DEBUG_BLESERVICE BIT(8)
#define DEBUG_LEXER_DUMP BIT(9)
#define DEBUG_COMMAND    BIT(10)
#define DEBUG_RESULTS    BIT(11)
#define DEBUG_WATCH      BIT(12)
#define DEBUG_VARIABLE   BIT(13)
#define DEBUG_NOTIFY     BIT(14)

#define DEBUG_ALL ((uint32_t)(-1))

#ifdef USE_DEBUG
#define D(m, x) do {if (((m) & Debug_Mask) == (m)) {x;}} while (0)
#define DBG(p, m, fmt, ...) do {if ((((m) & Debug_Mask) == (m)) && (Debug_Level) > (p)) {printf("%s:"fmt, __func__, ##__VA_ARGS__);}} while (0)
#else
#define D(m, x)
#define DBG(p, m, fmt, ...)
#endif

#endif // DEBUG_H

// EndFile: debug.h
