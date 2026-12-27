#include "../../src/shell/heads.h"
#include "engine.h"
#include "../test.h"
#include "os.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char* self;

/**
 * Be one of the processes: do what the address says.
 * @param url (const char*)
 * @param file (const char*) the option that names a file
 * @param mb (int)
 * @return (int) the exit code
 */
static int act(const char* url, const char* file, int mb) {
    heads_limit(mb);
    if (!strcmp(url, "slow"))
        usleep(300000);
    printf("%s wrote %s\n", url, file);
    fflush(stdout);
    if (!strcmp(url, "crash"))
        kill(getpid(), SIGKILL);
    if (!strcmp(url, "hang"))
        for (;;)
            usleep(100000);
    for (size_t i = 0; !strcmp(url, "large") && i < 4096; i++) {
        volatile char* p = malloc(1 << 20);
        for (size_t k = 0; p && k < 1 << 20; k += 1024)
            p[k] = (char)(i + k);
        usleep(1000);
    }
    return !strcmp(url, "fail") ? 1 : 0;
}

/**
 * Be the one that starts them all.
 * @param jobs (int)
 * @param urls (char**)
 * @param n (int)
 * @return (int) the exit code
 */
static int start_all(int jobs, char** urls, int n) {
    const char* const options[] = {"--act", "--memory=200"};
    const char* const files[]   = {"--screenshot=/x.y/page.png"};
    Str all[16];
    for (int i = 0; i < n && i < 16; i++)
        all[i] = str_c(urls[i]);
    return heads_run(&(HeadsWish){.program  = self,
                                  .options  = options,
                                  .files    = files,
                                  .urls     = all,
                                  .noptions = 2,
                                  .nfiles   = 1,
                                  .nurls    = MIN(n, 16),
                                  .status   = jobs == 1,
                                  .jobs     = jobs,
                                  .each_ms  = -12000});
}

/**
 * Run addresses and check what comes out.
 * @param jobs (const char*)
 * @param urls (const char* const*) ends with NULL
 * @param want (const char*)
 * @param code (int)
 * @return (void)
 */
static void check(const char* jobs, const char* const* urls, const char* want, int code) {
    VEC(const char*) argv = {0};
    OsChild c;
    Buf b = {0};
    char some[4096];
    int got = -1;
    vec_push(&argv, self);
    vec_push(&argv, "--all");
    vec_push(&argv, jobs);
    while (*urls)
        vec_push(&argv, *urls++);
    vec_push(&argv, NULL);
    CHECK(os_spawn(argv.p, true, &c));
    for (ptrdiff_t n; (n = os_read(c.out, some, sizeof some)) > 0;)
        buf_put(&b, some, (size_t)n);
    while (!os_child_done(&c, 1000, &got))
        ;
    CHECK_STR(buf_str(&b), str_c(want));
    CHECK(got == code);
    buf_free(&b);
    vec_free(&argv);
}

/**
 * With --status each address has a line of JSON, in their order.
 * @return (void)
 */
static void check_status(void) {
    const char* const argv[] = {self, "--all", "1", "a", "fail", NULL};
    OsChild c;
    Buf b = {0};
    char some[4096];
    int got = -1;
    CHECK(os_spawn(argv, true, &c));
    for (ptrdiff_t n; (n = os_read(c.out, some, sizeof some)) > 0;)
        buf_put(&b, some, (size_t)n);
    while (!os_child_done(&c, 1000, &got))
        ;
    const ptrdiff_t good = str_find(buf_str(&b), S("{\"url\":\"a\",\"ok\":true,\"exit\":0,")),
                    bad  = str_find(buf_str(&b), S("{\"url\":\"fail\",\"ok\":false,\"exit\":1,"));
    CHECK(good == 0 && bad > good && got == 1);
    buf_free(&b);
}

/**
 * PageHost.block: nothing is asked for.
 * @param ud (void*)
 * @param url (Str)
 * @param dest (Str)
 * @return (bool)
 */
static bool no_request(void* ud, Str url, Str dest) { return true; }

/**
 * The links and files of a page, one in each line; what is no address to load is left out.
 * @return (void)
 */
static void lists(void) {
    Browser* b = browser_new(&(BrowserConfig){.get_only = true});
    Page* p    = page_new(b, &(PageHost){.block = no_request}, 400, 300, 1);
    Buf out    = {0};
    page_load_html(p,
                   S("<!doctype html><link rel=stylesheet href=s.css><a href=/a>a</a><a>none</a>"
                     "<a href='javascript:1'>js</a><img src='data:image/gif,x'><img src=p.png>"
                     "<form action=f></form><script src='//b.example/x.js'></script>"),
                   S("https://a.example/d/"));
    page_run(p, 100);
    heads_list(p, false, &out);
    CHECK_STR(buf_str(&out), S("link https://a.example/a\nform https://a.example/d/f\n"));
    out.n = 0;
    heads_list(p, true, &out);
    CHECK_STR(buf_str(&out), S("style https://a.example/d/s.css\nimage https://a.example/d/p.png\n"
                               "script https://b.example/x.js\n"));
    buf_free(&out);
    page_free(p);
    browser_free(b);
}

/**
 * Run all checks, or be one of the processes they start.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    self = argv[0];
    if (argc > 3 && !strcmp(argv[1], "--all"))
        return start_all(atoi(argv[2]), argv + 3, argc - 3);
    if (argc == 6 && !strcmp(argv[1], "--act") && !strcmp(argv[4], "--"))
        return act(argv[5], argv[3], atoi(argv[2] + strlen("--memory=")));
    check("3", (const char* const[]){"slow", "a", "b", "c", NULL},
          "==> slow <==\nslow wrote --screenshot=/x.y/page-1.png\n"
          "\n==> a <==\na wrote --screenshot=/x.y/page-2.png\n"
          "\n==> b <==\nb wrote --screenshot=/x.y/page-3.png\n"
          "\n==> c <==\nc wrote --screenshot=/x.y/page-4.png\n",
          0);
    check_status();
    check("2", (const char* const[]){"fail", "crash", "hang", "large", "a", NULL},
          "==> fail <== failed\nfail wrote --screenshot=/x.y/page-1.png\n"
          "\n==> crash <== failed\ncrash wrote --screenshot=/x.y/page-2.png\n"
          "\n==> hang <== failed\nhang wrote --screenshot=/x.y/page-3.png\n"
          "\n==> large <== failed\nlarge wrote --screenshot=/x.y/page-4.png\n"
          "\n==> a <==\na wrote --screenshot=/x.y/page-5.png\n",
          1);
    lists();
    TEST_DONE();
}
