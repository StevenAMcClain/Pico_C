// File: PSRAM_Tests.h

#ifndef PSRAM_TESTS_H
#define PSRAM_TESTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PSRAM_SIZE_BYTES (8u * 1024u * 1024u)

typedef enum
{
    PSRAM_TEST_OK = 0,
    PSRAM_TEST_BAD_ARGUMENT,
    PSRAM_TEST_DATA_ERROR
} PSRAM_Test_Result;

typedef struct
{
    PSRAM_Test_Result result;
    unsigned test_number;
    uintptr_t address;
    uint32_t expected;
    uint32_t actual;
    size_t errors;
    size_t bytes_tested;
} PSRAM_Test_Report;

extern bool PSRAM_Test(PSRAM_Test_Report *report);

extern void do_PSRAM_Tests(void);

#endif // PSRAM_TESTS_H


// End of file: PSRAM_Tests.h
