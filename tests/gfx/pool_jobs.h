#ifndef TEST_POOL_JOBS_H
#define TEST_POOL_JOBS_H
#include "../../src/gfx/internal.h"

enum { PARTS = 40 };

typedef struct Job {
    _Atomic int done[PARTS];
    bool nested;
} Job;

/**
 * Do a part: count it, after a job within the job if that is asked for.
 * @param ctx (void*) a Job
 * @param i (int)
 * @return (void)
 */
static void part(void* ctx, int i) {
    Job* j = ctx;
    if (j->nested) {
        Job in = {0};
        par_run(3, part, &in);
        j->done[i] += in.done[0] + in.done[1] + in.done[2] - 3;
    }
    j->done[i]++;
}

/**
 * Run jobs of all sizes and tell whether each part was done once and nothing beyond.
 * @param rounds (int)
 * @return (bool)
 */
static bool jobs(int rounds) {
    bool ok = true;
    for (int r = 0; r < rounds; r++) {
        Job j       = {.nested = r % 3 == 0};
        const int n = r % (PARTS + 1);
        par_run(n, part, &j);
        for (int i = 0; i < PARTS; i++)
            ok &= j.done[i] == (i < n);
    }
    return ok;
}
#endif
