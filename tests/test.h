#ifndef TEST_H
#define TEST_H
#include "os.h"
#include <stdio.h>

/**
 * Return the milliseconds this process has computed for: a busy machine must not fail a time limit.
 * @return (f64)
 */
static inline f64 cpu_ms(void) { return os_cpu_time(); }

static int t_pass_, t_fail_;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (c)                                                                                     \
            t_pass_++;                                                                             \
        else {                                                                                     \
            t_fail_++;                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                           \
        }                                                                                          \
    } while (0)
#define CHECK_STR(a, b)                                                                            \
    do {                                                                                           \
        Str a_ = (a), b_ = (b);                                                                    \
        if (str_eq(a_, b_))                                                                        \
            t_pass_++;                                                                             \
        else {                                                                                     \
            t_fail_++;                                                                             \
            fprintf(stderr, "FAIL %s:%d: got \"" STR_FMT "\" want \"" STR_FMT "\"\n", __FILE__,    \
                    __LINE__, STR_ARG(a_), STR_ARG(b_));                                           \
        }                                                                                          \
    } while (0)
#define TEST_DONE()                                                                                \
    do {                                                                                           \
        printf("%s: %d passed, %d failed\n", __FILE__, t_pass_, t_fail_);                          \
        return t_fail_ != 0;                                                                       \
    } while (0)
#endif
