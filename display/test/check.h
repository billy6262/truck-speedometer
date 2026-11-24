/* Tiny test helper: include in one file per test program. */
#pragma once
#include <stdio.h>

static int g_checks, g_fails;
#define CHECK(c)                                        \
    do                                                  \
    {                                                   \
        g_checks++;                                     \
        if (!(c))                                       \
        {                                               \
            g_fails++;                                  \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
        }                                               \
    } while (0)

static int check_done(void)
{
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
