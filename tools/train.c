#pragma clang diagnostic ignored "-Wunused-function"
#include "train_run.h"
#include "bench_serve.h"
#include "bench_demos.h"
#include <limits.h>
#include <signal.h>

/**
 * Make the pages of both programs.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void make_pages(BenchPages* pages) {
    bench_pages_make(pages);
    show_pages_make(pages);
}

/**
 * Start the browser with the small page and wait until that is painted.
 * @param program (const char*)
 * @param dir (const char*) for the counts
 * @param name (const char*) what their files begin with
 * @return (Running)
 */
static Running start(const char* program, const char* dir, const char* name) {
    char url[200], profile[1100], counts[1200];
    BenchVisit visit;
    const int n = bench_visit();
    snprintf(counts, sizeof counts, "%s/%s-%%p.profraw", dir, name);
    setenv("LLVM_PROFILE_FILE", counts, 1);
    snprintf(profile, sizeof profile, "%s/profile", g_work);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/small?&n=%d", bench_server.port, n);
    Running r = bench_start(program, profile, url);
    if (!bench_wait(n, MARK_PAINTED, 60000, &visit))
        panic("%s does not show its first page", program);
    return r;
}

/**
 * Load a page and wait for what it says at its end.
 * @param r (Running*)
 * @param path (const char*) with a query
 * @param mark (BenchMark)
 * @return (void)
 */
static void visit_page(Running* r, const char* path, BenchMark mark) {
    char url[200];
    BenchVisit visit;
    const int n = bench_visit();
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s&n=%d", bench_server.port, path, n);
    bench_order(r, "nav %s\n", url);
    if (!bench_wait(n, mark, 60000, &visit))
        panic("no answer from %s", path);
}

/**
 * Do some of everything: load, scroll, compute, animate.
 * @param r (Running*)
 * @return (void)
 */
static void work(Running* r) {
    char path[64];
    for (int round = 0; round < 6; round++)
        for (size_t i = 0; i < ARRAY_LEN(bench_loads); i++) {
            snprintf(path, sizeof path, "%s?", bench_loads[i][0]);
            visit_page(r, path, MARK_PAINTED);
            bench_order(r, "glide 600 500 -60 60\nidle 4000\n");
        }
    for (size_t i = 0; i < ARRAY_LEN(bench_kernels); i++) {
        snprintf(path, sizeof path, "/bench?k=%zu", i);
        visit_page(r, path, MARK_BENCH);
    }
    for (size_t i = 0; i < ARRAY_LEN(show_pages); i++) {
        snprintf(path, sizeof path, "/%s?", show_pages[i].name);
        visit_page(r, path, MARK_BENCH);
    }
}

/**
 * Run the program and leave its counts.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    char dir[PATH_MAX];
    if (argc != 3 || !realpath(argv[2], dir)) {
        fprintf(stderr, "usage: train PROGRAM DIR\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    bench_watch_stop();
    snprintf(g_work, sizeof g_work, "%s/work.XXXXXX", dir);
    if (!mkdtemp(g_work))
        panic("cannot make a directory in %s", dir);
    setenv("DRIVE_HIDDEN", "1", 1);
    setenv("BROWSER_PROCESSES", "0", 1);
    setenv("BROWSER_NETWORK_PROCESS", "0", 1);
    bench_serve_pages(make_pages);
    Running r = start(argv[1], dir, "launch");
    bench_stop(&r);
    r = start(argv[1], dir, "work");
    work(&r);
    bench_stop(&r);
    removefile(g_work, NULL, REMOVEFILE_RECURSIVE);
    return 0;
}
