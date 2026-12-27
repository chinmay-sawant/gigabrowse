#include "../test.h"
#include "pool_jobs.h"
#include <sys/wait.h>
#include <unistd.h>

/**
 * Run jobs in a forked child, and in its parent before and after.
 * @return (int)
 */
int main(void) {
    CHECK(jobs(500));
    const pid_t child = fork();
    if (!child)
        _exit(jobs(500) ? 0 : 1);
    int status = -1;
    CHECK(waitpid(child, &status, 0) == child && status == 0);
    CHECK(jobs(100));
    TEST_DONE();
}
