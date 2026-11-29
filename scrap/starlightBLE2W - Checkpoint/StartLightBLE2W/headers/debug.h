// File: Debug.h

#ifndef DEBUG_H
#define DEBUG_H

//------------------------
// #define USE_DEBUG /**/

extern uint32_t Debug_Mask;

#define DEBUG_PRINTF    BIT(0)
#define DEBUG_BUSY      BIT(1)
#define DEBUG_BLOB      BIT(2)
#define DEBUG_PARSER    BIT(3)
#define DEBUG_CONFIG    BIT(4)
#define DEBUG_SCENES    BIT(5)
#define DEBUG_BLUETOOTH BIT(6)
#define DEBUG_BLESERVICE BIT(7)
#define LEXER_DEBUG_DUMP BIT(8)

#define DEBUG_ALL ((uint32_t)(-1))

#ifdef USE_DEBUG
#define D(m, x) {if ((m & Debug_Mask) == m) {x}}
#define DBG(m, fmt, ...) {if ((m & Debug_Mask) == m) {printf("%s:"fmt, __func__, ##__VA_ARGS__);}}
#else
#define D(m, x)
#define DBG(m, fmt, ...)
#endif

#endif // DEBUG_H

// EndFile: Debug.h
