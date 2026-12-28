// File: config.h

#ifndef CONFIG_H
#define CONFIG_H

// #define DO_PSRAM_TEST       // Test PSRAM - Nothing else runs.

// #define BOARD_PICO_W 1
// #define BOARD_PICO2_W 1
// #define BOARD_PICO_W_PLUS 1
//#define BOARD_REDBOARD_IOT_RP2350 1

#define USE_DEBUG /**/

#ifdef USE_DEBUG
#include "debug.h"

#define DEBUG_MASK_INITIAL DEBUG_ALL        // Initial value for Debug_Mask.
#define DEBUG_MASK_STARTUP 0                // Value for Debug_Mask during startup.
#define DEBUG_MASK_RUNNING DEBUG_ALL        // Value for Debug_Mask when (initially) running.

#define DEBUG_LEVEL_MAX (-1)
#define DEBUG_LEVEL_INITIAL DEBUG_LEVEL_MAX  // Initial value for Debug_Level.
#define DEBUG_LEVEL_STARTUP 2                // Value for Debug_Level during startup.
#define DEBUG_LEVEL_RUNNING 0                // Value for Debug_Level when (initially) running.

#endif // USE_DEBUG

#if defined(BOARD_PICO_W) || defined(BOARD_PICO2_W)
// Raspberry Pi Pico W (RP2040) or Pico 2 W (RP2350)
//
// Reserved:
// GP0, GP1       UART0
// GP23           Wireless power enable
// GP24           Wireless SPI data / IRQ
// GP25           Wireless SPI CS
// GP29           Wireless SPI clock / VSYS measurement
//
// Available:
// GP2-GP22
// GP26-GP28
//
#define PICOPINS_RESERVED 0x0000000023800003ULL
#endif


#if defined(BOARD_PICO_W_PLUS)
// Waveshare RP2350-Plus
//
// Reserved:
// GP0, GP1       UART0
// GP23           DC-DC MODE/SYNC
// GP24           USB interface
// GP25           Onboard LED
// GP26           VSYS voltage sensing
// GP29           VSYS measurement enable
//
// Available:
// GP2-GP22
// GP27-GP28
//
#define PICOPINS_RESERVED 0x0000000027800003ULL
#define PICO_USE_PSRAM 1
#endif

#if defined(BOARD_REDBOARD_IOT_RP2350)
// SparkFun IoT RedBoard RP2350
//
// Reserved:
//   GP0, GP1       UART0
//   GP4, GP5       I2C / Qwiic / fuel gauge
//   GP6, GP7       Power controls
//   GP24           Wireless power enable
//   GP25           5V source control
//   GP26           Battery power control
//   GP36-GP38      Wireless SPI
//   GP47           PSRAM chip select
//
// GP2, GP3       Available
// GP8-GP23       Available (HSTX unused)
// GP27           Unexposed
// GP28-GP35      Available
// GP39-GP46      Available
//
#define PICOPINS_RESERVED 0x00008070070000F3ULL
#define PICO_USE_PSRAM 1
#endif


#endif // CONFIG_H


// End of file: config.h
