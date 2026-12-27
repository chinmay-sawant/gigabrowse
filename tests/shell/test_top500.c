#include "../../tools/top500_report.h"
#include "../../tools/top500_sites.h"
#include "../test.h"
#include <sys/stat.h>
#include <unistd.h>

/**
 * Check who may look at a start page.
 * @return (void)
 */
static void test_robots(void) {
    CHECK(robots_allow(S("")));
    CHECK(robots_allow(S("User-agent: *\nDisallow:\n")));
    CHECK(!robots_allow(S("User-agent: *\nDisallow: /")));
    CHECK(!robots_allow(S("user-agent: a\r\nUSER-AGENT: * # all\r\ndisallow : /  \r\n")));
    CHECK(robots_allow(S("User-agent: GPTBot\nDisallow: /\n\nUser-agent: *\nDisallow: /search")));
    CHECK(robots_allow(S("User-agent: *\nDisallow: /\nAllow: /$\n")));
    CHECK(robots_allow(S("User-agent: *\nAllow: /\nDisallow: /\n")));
    CHECK(robots_allow(S("User-agent: *\nDisallow: /*?q=\nDisallow: /*/x\n")));
    CHECK(!robots_allow(S("User-agent: *\nDisallow: *\n")));
    CHECK(!robots_allow(S("User-agent: *\nCrawl-delay: 9\nDisallow: /*\nUser-agent: b\nAllow: /")));
    CHECK(robots_allow(S("<!DOCTYPE html><p>Disallow: /")));
}

/**
 * Judge a page by the line that it says about itself.
 * @param line (const char*)
 * @param uniform (f64)
 * @return (SiteResult)
 */
static SiteResult judged(const char* line, f64 uniform) {
    SiteResult r      = {0};
    const SiteFacts f = facts_read(str_c(line));
    CHECK(f.there);
    site_judge(&f, uniform, &r);
    return r;
}

/**
 * Check what becomes of a page.
 * @return (void)
 */
static void test_judge(void) {
    static const char* const lines[] = {
        "noise\nfacts\t200\t900\t300\t9\t0\thttps://a.test/\tA shop\tWelcome\n",
        "facts\t200\t0\t30\t0\t0\thttps://a.test/\t\t",
        "facts\t202\t0\t12\t0\t0\thttps://a.test/\t\t",
        "facts\t200\t0\t11\t0\t0\thttps://a.test/\t \t",
        "facts\t403\t900\t300\t9\t0\thttps://a.test/\tA shop\tWelcome",
        "facts\t200\t80\t30\t0\t0\thttps://a.test/\tJust a Moment...\tWait",
        "facts\t200\t80\t30\t0\t0\thttps://a.test/\tShop\tPlease verify you are human now",
        "facts\t200\t9000\t30\t0\t0\thttps://a.test/\tNews\tAre you a robot? An essay",
        "facts\t502\t80\t30\t0\t0\thttps://a.test/\tOh\tBad gateway",
        "facts\t200\t800\t30\t5\t0\thttps://a.test/\tApp\tSomething went wrong. Reload",
        "facts\t200\t10\t30\t1\t0\thttps://a.test/\tApp\tLoading"};
    Buf row = {0};
    SiteResult back;
    result_write(&(SiteResult){.host    = "a.test",
                               .reason  = "r",
                               .verdict = SITE_BLANK,
                               .mb      = 7,
                               .status  = 200,
                               .error   = "E: x"},
                 &row);
    CHECK(result_read(site_take(&(Str){row.p, row.n}, '\n'), &back) && back.mb == 7 &&
          back.verdict == SITE_BLANK && back.status == 200 && !strcmp(back.error, "E: x"));
    buf_free(&row);
    static const SiteVerdict wanted[] = {SITE_OK,      SITE_REFUSED, SITE_REFUSED, SITE_REFUSED,
                                         SITE_REFUSED, SITE_REFUSED, SITE_REFUSED, SITE_OK,
                                         SITE_STATUS,  SITE_BROKEN,  SITE_BROKEN};
    for (size_t i = 0; i < ARRAY_LEN(lines); i++)
        CHECK(judged(lines[i], .5).verdict == wanted[i]);
    CHECK(judged(lines[0], 1).verdict == SITE_BLANK);
    CHECK(!facts_read(S("facts")).there && !facts_read(S("")).there);
    CHECK(facts_read(S("facts\t200")).status == 200);
}

/**
 * Check how even a picture is found to be.
 * @return (void)
 */
static void test_uniform(void) {
    Surface* s = surface_new(10, 10);
    CHECK(site_uniform(s) == 1);
    for (int i = 0; i < 25; i++)
        s->px[i / 10 * s->stride + i % 10] = 0xFF000000u + (u32)i;
    CHECK(site_uniform(s) == .75);
    surface_free(s);
}

/**
 * Write the files of a run.
 * @param dir (const char*)
 * @param lines (const char*) results.tsv
 * @param log (const char*) stderr of a.test
 * @return (void)
 */
static void make_run(const char* dir, const char* lines, const char* log) {
    char path[600];
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/results.tsv", dir);
    CHECK(file_write(path, str_c(lines)));
    snprintf(path, sizeof path, "%s/a.test.err", dir);
    CHECK(file_write(path, str_c(log)));
}

/**
 * Compare two runs, one of them with a line that was cut short and a site that was visited twice.
 * @return (void)
 */
static void test_report(void) {
    char was[] = "/tmp/top500.XXXXXX", now[80], path[100];
    CHECK(mkdtemp(was));
    snprintf(now, sizeof now, "%s/2026-12-26", was);
    make_run(was,
             "a.test\tok\t\t200\t900\t30\t2\t0\t0\t800\t20\t400\t100\t\n"
             "b.test\tblank\tx\t200\t0\t30\t2\t0\t0\t800\t20\t400\t100\t\n",
             "");
    make_run(now,
             "a.test\tbroken\told\t200\t1\t1\t0\t0\t0\t1\t1\t1\t1\t\n"
             "a.test\tcrashed\tsignal 11\t0\t0\t0\t0\t0\t1\t0\t20\t900\t500\tTypeError: <b>|x\n"
             "b.test\tok\t\t200\t900\t30\t2\t0\t0\t800\t20\t900\t100\t\n"
             "c.test\tref",
             "console: Uncaught TypeError: <b>|x (https://a.test/x.js:1)\n"
             "console: Uncaught (in promise) TypeError: <b>|x (https://a.test/x.js:9)\nwork\n");
    Buf out = {0};
    CHECK(report_make(now, was, &out));
    const Str page = buf_str(&out);
    CHECK(str_find(page, S("2 sites, beside the run")) > 0);
    CHECK(str_find(page, S("Got worse: a.test (crashed, was ok)")) > 0);
    CHECK(str_find(page, S("Got better: b.test (ok, was blank)")) > 0);
    CHECK(str_find(page, S("| 1 | TypeError:  b  x | a.test |")) > 0);
    CHECK(str_find(page, S("- a.test, crashed: signal 11")) > 0);
    buf_free(&out);
    CHECK(!report_make("/nonexistent", "", &out));
    static const char* const files[] = {"%s/results.tsv", "%s/a.test.err"};
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, files[i % 2], i < 2 ? now : was);
        unlink(path);
    }
    rmdir(now);
    rmdir(was);
}

/**
 * Check the table: 500 different hosts, and none that is to be left out.
 * @return (void)
 */
static void test_sites(void) {
    Map seen = {0};
    CHECK(ARRAY_LEN(top_sites) == 500);
    for (size_t i = 0; i < ARRAY_LEN(top_sites); i++) {
        const Str host = str_c(top_sites[i]);
        CHECK(!map_has(&seen, host) && host.n < 60 && str_find(host, S("youtube")) < 0);
        map_set(&seen, host, (void*)1);
    }
    map_free(&seen);
}

/**
 * Give the readers damaged input, each in memory of its own size so that the checks of the debug
 * build see a byte too many.
 * @return (void)
 */
static void test_damaged(void) {
    static const char bits[]         = "*/$#:\r\n\t \0a\xFF";
    static const char* const words[] = {
        "user-agent:",        "disallow:",     "allow:",      "facts\t",
        "console: Uncaught ", "(in promise) ", "a.test\tok\t"};
    u32 seed = 7;
    for (int round = 0; round < 20000; round++) {
        Buf b = {0};
        for (int k = 0; k < 12; k++) {
            seed = seed * 1103515245u + 12345u;
            if (seed >> 16 & 1)
                buf_puts(&b, str_c(words[(seed >> 17) % ARRAY_LEN(words)]));
            else
                buf_putc(&b, bits[(seed >> 17) % (sizeof bits - 1)]);
        }
        char* own = memcpy(xmalloc(b.n), b.p, b.n);
        Str text  = {own, b.n};
        SiteResult r;
        char message[8];
        robots_allow(text);
        const SiteFacts f = facts_read(text);
        site_judge(&f, .5, &r);
        result_read(text, &r);
        while (site_next_error(&text, message, sizeof message))
            CHECK(strlen(message) < sizeof message);
        free(own);
        buf_free(&b);
    }
}

/**
 * Test the parts of the tool that need no network.
 * @return (int)
 */
int main(void) {
    test_robots();
    test_judge();
    test_uniform();
    test_report();
    test_sites();
    test_damaged();
    TEST_DONE();
}
