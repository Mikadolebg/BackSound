#ifndef BACKSOUND_CHECK_H
#define BACKSOUND_CHECK_H

#include <stdio.h>

/* Minimal test support: CHECK counts and reports failures; a test program
   returns check_failures() as its exit status. */
static int g_check_failures;
static int g_check_count;

#define CHECK(cond)                                                                 \
    do                                                                              \
    {                                                                               \
        g_check_count++;                                                            \
        if(!(cond))                                                                 \
        {                                                                           \
            g_check_failures++;                                                     \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                           \
    } while(0)

#define CHECK_EQ_INT(a, b)                                                                             \
    do                                                                                                 \
    {                                                                                                  \
        long long check_a = (long long)(a), check_b = (long long)(b);                                  \
        g_check_count++;                                                                               \
        if(check_a != check_b)                                                                         \
        {                                                                                              \
            g_check_failures++;                                                                        \
            fprintf(stderr, "%s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, check_a, check_b); \
        }                                                                                              \
    } while(0)

static inline int check_report(const char* name)
{
    printf("%s: %d checks, %d failed\n", name, g_check_count, g_check_failures);
    return g_check_failures != 0;
}

#endif
