#ifndef _TEST_HARNESS_H_
#define _TEST_HARNESS_H_

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern int g_total_tests;
extern int g_passed_tests;
extern int g_failed_tests;

#define TEST_CASE(name) static void name(void)

#define RUN_TEST(name) do { \
    printf("  [RUN] %s\n", #name); \
    g_total_tests++; \
    int failed_before = g_failed_tests; \
    name(); \
    if (g_failed_tests == failed_before) { \
        g_passed_tests++; \
        printf("  [PASS] %s\n", #name); \
    } else { \
        printf("  [FAIL] %s\n", #name); \
    } \
} while (0)

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        printf("    ASSERT_TRUE failed: %s (at %s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failed_tests++; \
        return; \
    } \
} while (0)

#define ASSERT_FALSE(cond) do { \
    if (cond) { \
        printf("    ASSERT_FALSE failed: %s (at %s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failed_tests++; \
        return; \
    } \
} while (0)

#define ASSERT_EQ(a, b) do { \
    if ((a) != (b)) { \
        printf("    ASSERT_EQ failed: %s == %s (0x%llx != 0x%llx at %s:%d)\n", \
               #a, #b, (unsigned long long)(a), (unsigned long long)(b), __FILE__, __LINE__); \
        g_failed_tests++; \
        return; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    if (strcmp((a), (b)) != 0) { \
        printf("    ASSERT_STR_EQ failed: \"%s\" != \"%s\" (at %s:%d)\n", \
               (a), (b), __FILE__, __LINE__); \
        g_failed_tests++; \
        return; \
    } \
} while (0)

#endif /* _TEST_HARNESS_H_ */
