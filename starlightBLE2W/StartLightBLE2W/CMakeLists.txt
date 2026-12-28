# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================

# VS Code Board Selector controls these variables
set(PICO_BOARD sparkfun_iotredboard_rp2350 CACHE STRING "Board type")
set(PICO_PLATFORM rp2350-arm-s)

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

# ============================================================
# ABLE board configuration
# Derived from the VS Code / Pico SDK board selection.
# ============================================================

if(PICO_BOARD STREQUAL "pico_w")
    set(ABLE_BOARD_DEFINE BOARD_PICO_W)
elseif(PICO_BOARD STREQUAL "pico2_w")
    set(ABLE_BOARD_DEFINE BOARD_PICO2_W)
elseif(PICO_BOARD STREQUAL "sparkfun_iotredboard_rp2350")
    set(ABLE_BOARD_DEFINE BOARD_REDBOARD_IOT_RP2350)
elseif(PICO_BOARD STREQUAL "pico2")
    # Waveshare RP2350-Plus uses the generic Pico 2 SDK definition.
    set(ABLE_BOARD_DEFINE BOARD_WAVESHARE_RP2350_PLUS)
else()
    message(FATAL_ERROR "Unsupported ABLE board: ${PICO_BOARD}")
endif()
message(STATUS "ABLE board: ${ABLE_BOARD_DEFINE}")

project(StartLightBLE2W C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# --------------------------------------------------------------------------- Start: DISABLE OPTIMIZATIONS for easier debugging.
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O0 -fno-inline -fno-builtin")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O0 -fno-inline -fno-builtin")
add_compile_options(-g3 -ggdb -fno-omit-frame-pointer)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION FALSE)
set(PICO_DEFAULT_BUILD_TYPE "Debug")
set(CMAKE_BUILD_TYPE Debug)
# --------------------------------------------------------------------------- End: DISABLE OPTIMIZATIONS for easier debugging.

add_compile_options(-Wall -Wextra)                      # Extra checking for all source files


file(GLOB_RECURSE PROJECT_SOURCES
    ${CMAKE_SOURCE_DIR}/core/*.c
    ${CMAKE_SOURCE_DIR}/commands/*.c
    ${CMAKE_SOURCE_DIR}/device/*.c
    ${CMAKE_SOURCE_DIR}/led/*.c
    ${CMAKE_SOURCE_DIR}/lib/*.c
    ${CMAKE_SOURCE_DIR}/services/*.c
    ${CMAKE_SOURCE_DIR}/shell/*.c
)

add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/version.stamp
    COMMAND python
            ${CMAKE_SOURCE_DIR}/tools/bump_sw_rev.py
            ${CMAKE_SOURCE_DIR}/core/version.h
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/version.stamp
    DEPENDS
            ${PROJECT_SOURCES}
            ${CMAKE_SOURCE_DIR}/tools/bump_sw_rev.py
    VERBATIM
)

add_custom_target(build_version
    DEPENDS ${CMAKE_BINARY_DIR}/version.stamp
)




# Add executable. Default name is the project name, version 0.1

add_executable(StartLightBLE2W 
    core/StartLightBLE2W.c 

    commands/cmd_table.c
    commands/cmd_bin.c
    commands/cmd_char.c
    commands/cmd_help.c
    commands/cmd_hex.c
    commands/cmd_if.c
    commands/cmd_list.c
    commands/cmd_parms.c
    commands/cmd_palette.c
    commands/cmd_print.c
    commands/cmd_repeat.c
    commands/cmd_return.c
    commands/cmd_srvs.c
    commands/cmd_test.c
    commands/cmd_type.c
    commands/cmd_watch.c
    commands/cmd_when.c
    commands/cmd_misc.c

    core/BLECore.c
    core/config.c
    core/conn.c
    core/error.c
    core/msglog.c
    core/notifier.c
    core/nus_service.c
    core/spsc_queue.c
    core/stack_monitor.c

    device/debug_pin.c
    device/picoflash.c
    device/picopins.c
    device/picopio.c
    device/picopwm.c
    device/psram.c
    device/PSRAM_Tests.c
    device/ws2812.c

    led/palette.c
    led/pattern_executor.c
    led/pattern_lexer.c
    led/pattern_parser.c

    lib/balloc.c
    lib/debug.c
    lib/globmatch.c
    lib/hashtab.c
    lib/heap.c
    lib/malloc_stats.c

    services/ABLE_service.c
    services/dev_info_service.c
    services/io_service_gpio.c
    services/io_service_pwm.c
    services/io_service_bus.c
    services/io_service_led.c
    services/io_service_strip.c

    shell/atom.c
    shell/context.c
    shell/command.c
    shell/evaluator.c
    shell/lexer.c
    shell/operator.c
    shell/parser.c
    shell/print.c
    shell/shell.c
    shell/variables.c
    shell/watcher.c
    shell/var_heap.c
    shell/var_list.c
    )


add_dependencies(${PROJECT_NAME} build_version)


pico_set_program_name(StartLightBLE2W "StartLightBLE2W")
pico_set_program_version(StartLightBLE2W "0.1")

target_compile_definitions(${PROJECT_NAME} PRIVATE
    ${ABLE_BOARD_DEFINE}=1

    PICO_STACK_SIZE=4096
    PICO_CORE1_STACK_SIZE=4096

     $<$<NOT:$<STREQUAL:${PICO_BOARD},pico_w>>:STACK_USE_MSPLIM=1>
)


# Generate PIO header
pico_generate_pio_header(StartLightBLE2W ${CMAKE_CURRENT_LIST_DIR}/device/ws2812.pio)

# target_link_options(StartLightBLE2W PRIVATE -T custom.ld)

target_link_options(StartLightBLE2W PRIVATE -Wl,--print-memory-usage)

# set_target_properties(StartLightBLE2W PROPERTIES PICO_TARGET_LINKER_SCRIPT 
#     ${CMAKE_SOURCE_DIR}/StartLightBLE2W.ld)
# pico_add_linker_script(StartLightBLE2W custom.ld)


target_compile_definitions(${PROJECT_NAME} PRIVATE STACK_USE_MSPLIM=1)    # RP2350 Only!

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(StartLightBLE2W 1)
pico_enable_stdio_usb(StartLightBLE2W 0)

pico_add_extra_outputs(${PROJECT_NAME})


# Add the standard include files to the build
target_include_directories(StartLightBLE2W PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
        ${CMAKE_CURRENT_LIST_DIR}/commands
        ${CMAKE_CURRENT_LIST_DIR}/core
        ${CMAKE_CURRENT_LIST_DIR}/device
        ${CMAKE_CURRENT_LIST_DIR}/led
        ${CMAKE_CURRENT_LIST_DIR}/lib
        ${CMAKE_CURRENT_LIST_DIR}/services
        ${CMAKE_CURRENT_LIST_DIR}/shell
)

# Add any user requested libraries
target_link_libraries(StartLightBLE2W 
        hardware_adc
        hardware_clocks
        hardware_dma
        hardware_gpio
        hardware_flash
        hardware_pio
        hardware_pwm 
        hardware_spi
        hardware_timer
        pico_stdlib
        pico_btstack_ble
        pico_btstack_cyw43
        pico_cyw43_arch_lwip_threadsafe_background
        pico_multicore
        pico_platform
        )

#        pico_malloc 
#        pico_cyw43_arch_none

