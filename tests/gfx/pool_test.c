#include "../test.h"
#include "pool_jobs.h"

/**
 * Thread: run jobs beside those of the others.
 * @param arg (void*) a bool, for the result
 * @return (void*)
 */
static void* beside(void* arg) {
    *(bool*)arg = jobs(3000);
    return NULL;
}

/**
 * Run jobs alone and on several threads at once.
 * @return (int)
 */
int main(void) {
    CHECK(par_width() >= 1);
    CHECK(jobs(3000));
    pthread_t t[4];
    bool ok[4] = {0};
    for (int i = 0; i < 4; i++)
        CHECK(!pthread_create(&t[i], NULL, beside, &ok[i]));
    for (int i = 0; i < 4; i++) {
        pthread_join(t[i], NULL);
        CHECK(ok[i]);
    }
    CHECK(jobs(100));
    TEST_DONE();
}
