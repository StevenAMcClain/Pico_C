cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico2_w)
set(PICO_PLATFORM rp2350-arm-s)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(stack_monitor C CXX ASM)
pico_sdk_init()

add_executable(stack_monitor main.c stack_monitor.c)
target_link_libraries(stack_monitor pico_stdlib pico_multicore)
# target_compile_definitions(stack_monitor PRIVATE STACK_USE_MSPLIM=1)

pico_enable_stdio_usb(stack_monitor 1)
pico_enable_stdio_uart(stack_monitor 0)
pico_add_extra_outputs(stack_monitor)
