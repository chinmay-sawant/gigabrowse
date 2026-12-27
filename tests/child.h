#ifndef TEST_CHILD_H
#define TEST_CHILD_H
#include "os.h"
#include "test.h"
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#define CHILD_HUNG 77

static _Atomic f64 child_end_, child_cpu_end_;

/**
 * End the process when its limit has come.
 * @param unused (void*)
 * @return (void*)
 */
__attribute__((unused)) static void* child_watch_(void* unused) {
    while (os_clock() < child_end_ && os_cpu_time() < child_cpu_end_)
        os_sleep(200);
    fprintf(stderr, "ERROR: hang\n");
    _exit(CHILD_HUNG);
}

/**
 * Limit this process from now on; a later call begins anew.
 * @param work (f64) ms of processor time, which a busy machine does not change
 * @param wait (f64) ms that pass, for what waits and does nothing
 * @return (void)
 */
__attribute__((unused)) static void child_limit(f64 work, f64 wait) {
    const bool first = child_end_ == 0;
    child_cpu_end_   = os_cpu_time() + work;
    child_end_       = os_clock() + wait;
    if (first && !os_thread(child_watch_, NULL, 0))
        panic("no thread");
}

/**
 * Wait until one of several children has ended.
 * @param c (OsChild* const*) NULL where there is none
 * @param n (int)
 * @param code (int*) see os_child_done
 * @return (int) which one, -1 when there is no child
 */
__attribute__((unused)) static int child_any(OsChild* const* c, int n, int* code) {
    for (bool some = true; some;) {
        some = false;
        for (int i = 0; i < n; i++) {
            if (c[i] && os_child_done(c[i], 10, code))
                return i;
            some |= c[i] != NULL;
        }
    }
    return -1;
}

/**
 * main() of a test that tries seeds, each in a child: FUZZ_MS says for how long, FUZZ_SEED with
 * which to begin, FUZZ_JOBS how many side by side; FUZZ_ONE runs that one here and has it talk.
 * @param argc (int)
 * @param argv (char**) after os_args
 * @param ms (f64) how long without FUZZ_MS
 * @param one (void (*)(u32 seed, bool loud))
 * @return (int)
 */
__attribute__((unused)) static int child_seeds(int argc, char** argv, f64 ms,
                                               void (*one)(u32 seed, bool loud)) {
    const char *time = getenv("FUZZ_MS"), *first = getenv("FUZZ_SEED"), *jobs = getenv("FUZZ_JOBS"),
               *only = getenv("FUZZ_ONE");
    if (argc > 1 || only) {
        if (!only)
            child_limit(20000, 240000);
        one((u32)strtoul(only ? only : argv[1], NULL, 10), only != NULL);
        return 0;
    }
    const f64 end = now_ms() + (time ? atof(time) : ms);
    u32 seed = first ? (u32)strtoul(first, NULL, 10) : 1, ran = 0;
    u32 seeds[8];
    OsChild child[8], *job[8] = {0};
    const int most = CLAMP(jobs ? atoi(jobs) : 2, 1, 8);
    for (int code, k;;) {
        for (k = 0; k < most && now_ms() < end; k++) {
            if (job[k])
                continue;
            char text[16];
            snprintf(text, sizeof text, "%u", seeds[k] = seed++);
            const char* args[] = {argv[0], text, NULL};
            CHECK(os_spawn(args, false, &child[k]));
            job[k] = &child[k];
            ran++;
        }
        if ((k = child_any(job, most, &code)) < 0)
            break;
        job[k] = NULL;
        if (code)
            fprintf(stderr, "seed %u: %s %d\n", seeds[k], code < 0 ? "signal" : "exit", code);
        CHECK(code == 0);
    }
    CHECK(ran > 0);
    if (time)
        printf("%u seeds\n", ran);
    TEST_DONE();
}
#endif
