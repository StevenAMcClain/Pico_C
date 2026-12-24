// File: PSRAM_Tests.c

#include "common.h"

#ifdef DO_PSRAM_TEST
#include "PSRAM_Tests.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

// RP2350 QMI CS1 addresses:
//
// Cached:   0x11000000
// Uncached: 0x15000000

#define PSRAM_BASE                 0x15000000u
#define PSRAM_WORDS                (PSRAM_SIZE_BYTES / sizeof(uint32_t))

#define TEST_PATTERN_0             0x00000000u
#define TEST_PATTERN_1             0xFFFFFFFFu
#define TEST_PATTERN_2             0xAAAAAAAAu
#define TEST_PATTERN_3             0x55555555u

#define MAX_ERRORS                 10u

#define PSRAM_STRESS_ROUNDS        10u
#define PSRAM_RANDOM_OPERATIONS    2000000u
#define PSRAM_STRESS_PATTERNS      4u

// -----------------------------------------------------------------------------
// Memory
// -----------------------------------------------------------------------------

static volatile uint32_t *const psram =
    (volatile uint32_t *)PSRAM_BASE;

// -----------------------------------------------------------------------------
// Error reporting
// -----------------------------------------------------------------------------

static void report_error(
    PSRAM_Test_Report *r,
    unsigned test,
    size_t index,
    uint32_t expected,
    uint32_t actual)
{
    if (r->errors < MAX_ERRORS)
    {
        printf("PSRAM ERROR: test=%u address=%08lx "
               "expected=%08lx actual=%08lx\n",
               test,
               (unsigned long)(PSRAM_BASE + index * 4u),
               (unsigned long)expected,
               (unsigned long)actual);
    }

    r->errors++;

    if (r->result == PSRAM_TEST_OK)
    {
        r->result = PSRAM_TEST_DATA_ERROR;
        r->test_number = test;
        r->address = PSRAM_BASE + index * 4u;
        r->expected = expected;
        r->actual = actual;
    }
}

// -----------------------------------------------------------------------------
// Random pattern generator
// -----------------------------------------------------------------------------

static uint32_t random_pattern(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;

    return x;
}

// -----------------------------------------------------------------------------
// Common pattern test
// -----------------------------------------------------------------------------

static bool check_pattern(
    PSRAM_Test_Report *r,
    unsigned test,
    uint32_t pattern)
{
    for (size_t i = 0; i < PSRAM_WORDS; i++)
        psram[i] = pattern;

    for (size_t i = 0; i < PSRAM_WORDS; i++)
    {
        uint32_t actual = psram[i];

        if (actual != pattern)
            report_error(r, test, i, pattern, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 1: Walking data bits
// -----------------------------------------------------------------------------

static bool test_data_bus(PSRAM_Test_Report *r)
{
    for (unsigned bit = 0; bit < 32; bit++)
    {
        uint32_t pattern = 1u << bit;

        if (!check_pattern(r, 1, pattern))
            return false;

        if (!check_pattern(r, 1, ~pattern))
            return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Test 2: Address / aliasing
// -----------------------------------------------------------------------------

static bool test_address(PSRAM_Test_Report *r)
{
    for (size_t i = 0; i < PSRAM_WORDS; i++)
        psram[i] = (uint32_t)i ^ 0xA5A55A5Au;

    for (size_t i = 0; i < PSRAM_WORDS; i++)
    {
        uint32_t expected = (uint32_t)i ^ 0xA5A55A5Au;
        uint32_t actual = psram[i];

        if (actual != expected)
            report_error(r, 2, i, expected, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 3: Fixed patterns
// -----------------------------------------------------------------------------

static bool test_patterns(PSRAM_Test_Report *r)
{
    static const uint32_t patterns[] =
    {
        TEST_PATTERN_0,
        TEST_PATTERN_1,
        TEST_PATTERN_2,
        TEST_PATTERN_3,
        0x12345678u,
        0x87654321u,
        0xDEADBEEFu,
        0xCAFEBABEu
    };

    for (unsigned p = 0;
         p < sizeof(patterns) / sizeof(patterns[0]);
         p++)
    {
        if (!check_pattern(r, 3, patterns[p]))
            return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Test 4: Random data
// -----------------------------------------------------------------------------

static bool test_random(PSRAM_Test_Report *r)
{
    for (size_t i = 0; i < PSRAM_WORDS; i++)
        psram[i] = random_pattern((uint32_t)i);

    for (size_t i = 0; i < PSRAM_WORDS; i++)
    {
        uint32_t expected = random_pattern((uint32_t)i);
        uint32_t actual = psram[i];

        if (actual != expected)
            report_error(r, 4, i, expected, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 5: Inverted random data
// -----------------------------------------------------------------------------

static bool test_random_inverse(PSRAM_Test_Report *r)
{
    for (size_t i = 0; i < PSRAM_WORDS; i++)
        psram[i] = ~random_pattern((uint32_t)i);

    for (size_t i = 0; i < PSRAM_WORDS; i++)
    {
        uint32_t expected = ~random_pattern((uint32_t)i);
        uint32_t actual = psram[i];

        if (actual != expected)
            report_error(r, 5, i, expected, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 6: Retention
// -----------------------------------------------------------------------------

static bool test_retention(PSRAM_Test_Report *r)
{
    for (size_t i = 0; i < PSRAM_WORDS; i++)
        psram[i] = random_pattern((uint32_t)i);

    sleep_ms(1000);

    for (size_t i = 0; i < PSRAM_WORDS; i++)
    {
        uint32_t expected = random_pattern((uint32_t)i);
        uint32_t actual = psram[i];

        if (actual != expected)
            report_error(r, 6, i, expected, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 7: Byte access
// -----------------------------------------------------------------------------

static bool test_byte_access(PSRAM_Test_Report *r)
{
    volatile uint8_t *mem =
        (volatile uint8_t *)PSRAM_BASE;

    for (size_t i = 0; i < PSRAM_SIZE_BYTES; i++)
        mem[i] = (uint8_t)(i ^ (i >> 8) ^ 0xA5u);

    for (size_t i = 0; i < PSRAM_SIZE_BYTES; i++)
    {
        uint8_t expected =
            (uint8_t)(i ^ (i >> 8) ^ 0xA5u);

        uint8_t actual = mem[i];

        if (actual != expected)
            report_error(r, 7, i / 4u,
                         expected, actual);
    }

    return r->errors == 0;
}

// -----------------------------------------------------------------------------
// Test 8: Sequential stress
// -----------------------------------------------------------------------------

static bool test_sequential_stress(PSRAM_Test_Report *r)
{
    static const uint32_t patterns[] =
    {
        0xAAAAAAAAu,
        0x55555555u,
        0x00000000u,
        0xFFFFFFFFu
    };

    for (unsigned round = 0;
         round < PSRAM_STRESS_ROUNDS;
         round++)
    {
        uint32_t pattern =
            patterns[round % PSRAM_STRESS_PATTERNS];

        printf("Sequential stress: round %u/%u\n",
               round + 1, PSRAM_STRESS_ROUNDS);

        for (size_t i = 0; i < PSRAM_WORDS; i++)
            psram[i] = pattern;

        for (size_t i = PSRAM_WORDS; i-- > 0;)
        {
            uint32_t actual = psram[i];

            if (actual != pattern)
                report_error(r, 8, i, pattern, actual);
        }

        if (r->errors)
            return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Test 9: Random access stress
// -----------------------------------------------------------------------------

static uint32_t stress_rng = 0x12345678u;

static uint32_t stress_random(void)
{
    uint32_t x = stress_rng;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    stress_rng = x;

    return x;
}

static bool test_random_access_stress(PSRAM_Test_Report *r)
{
    printf("Random access stress: %u operations\n",
           PSRAM_RANDOM_OPERATIONS);

    stress_rng = 0x12345678u;

    for (unsigned i = 0;
         i < PSRAM_RANDOM_OPERATIONS;
         i++)
    {
        size_t index =
            stress_random() & (PSRAM_WORDS - 1u);

        uint32_t expected = stress_random();

        psram[index] = expected;

        uint32_t actual = psram[index];

        if (actual != expected)
        {
            report_error(r, 9, index, expected, actual);
            return false;
        }
    }

    return true;
}

// -----------------------------------------------------------------------------
// Test 10: Adjacent-word crosstalk
// -----------------------------------------------------------------------------

static bool test_crosstalk_stress(PSRAM_Test_Report *r)
{
    const uint32_t patterns[] =
    {
        0xAAAAAAAAu,
        0x55555555u
    };

    for (unsigned round = 0;
         round < PSRAM_STRESS_ROUNDS;
         round++)
    {
        uint32_t a = patterns[round & 1u];
        uint32_t b = ~a;

        printf("Crosstalk stress: round %u/%u\n",
               round + 1, PSRAM_STRESS_ROUNDS);

        for (size_t i = 0; i < PSRAM_WORDS; i++)
            psram[i] = (i & 1u) ? b : a;

        for (size_t i = 0; i < PSRAM_WORDS; i++)
        {
            uint32_t expected = (i & 1u) ? b : a;
            uint32_t actual = psram[i];

            if (actual != expected)
                report_error(r, 10, i, expected, actual);
        }

        for (size_t i = 0; i < PSRAM_WORDS; i++)
            psram[i] = (i & 1u) ? a : b;

        for (size_t i = PSRAM_WORDS; i-- > 0;)
        {
            uint32_t expected = (i & 1u) ? a : b;
            uint32_t actual = psram[i];

            if (actual != expected)
                report_error(r, 10, i, expected, actual);
        }

        if (r->errors)
            return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Test runner
// -----------------------------------------------------------------------------

#define RUN_TEST(number, name, function) \
    do { \
        printf("\nTest %u: %s\n", number, name); \
        if (!(function)) goto finished; \
        printf("PASS\n"); \
    } while (0)

bool PSRAM_Test(PSRAM_Test_Report *report)
{
    PSRAM_Test_Report local = {0};

    PSRAM_Test_Report *r = report ? report : &local;

    memset(r, 0, sizeof(*r));

    r->result = PSRAM_TEST_OK;

    printf("\n================================\n");
    printf("        PSRAM MEMORY TEST\n");
    printf("================================\n");

    printf("Base: %08lx\n",
           (unsigned long)PSRAM_BASE);

    printf("Size: %u bytes\n",
           PSRAM_SIZE_BYTES);

    RUN_TEST(1, "Walking bit",
             test_data_bus(r));

    RUN_TEST(2, "Address / aliasing",
             test_address(r));

    RUN_TEST(3, "Fixed patterns",
             test_patterns(r));

    RUN_TEST(4, "Random data",
             test_random(r));

    RUN_TEST(5, "Inverted random data",
             test_random_inverse(r));

    RUN_TEST(6, "Retention",
             test_retention(r));

    RUN_TEST(7, "Byte access",
             test_byte_access(r));

    RUN_TEST(8, "Sequential stress",
             test_sequential_stress(r));

    RUN_TEST(9, "Random access stress",
             test_random_access_stress(r));

    RUN_TEST(10, "Adjacent-word crosstalk",
             test_crosstalk_stress(r));

finished:

    printf("\n================================\n");

    if (r->result == PSRAM_TEST_OK)
    {
        printf("PSRAM TEST PASSED\n");
        r->bytes_tested = PSRAM_SIZE_BYTES;
    }
    else
    {
        printf("PSRAM TEST FAILED\n");
        printf("Test: %u\n", r->test_number);
        printf("Errors: %u\n", (unsigned)r->errors);
        printf("First failure: %08lx\n",
               (unsigned long)r->address);
        printf("Expected: %08lx\n",
               (unsigned long)r->expected);
        printf("Actual: %08lx\n",
               (unsigned long)r->actual);
    }

    printf("================================\n");

    return r->result == PSRAM_TEST_OK;
}


PUBLIC void do_PSRAM_Tests(void)
{
    sleep_ms(2000);

    printf("\nStarting PSRAM diagnostics...\n");

    PSRAM_Test_Report report;

    bool success = PSRAM_Test(&report);

    if (success)
    {
        printf("\nALL PSRAM TESTS PASSED\n");
    }
    else
    {
        printf("\nPSRAM TEST FAILURE\n");
        printf("Test: %u\n", report.test_number);
        printf("Address: 0x%08lx\n",
               (unsigned long)report.address);
    }

    while (true)
        tight_loop_contents();
}
#endif // DO_PSRAM_TEST


// Endfile: PSRAM_Tests.c
