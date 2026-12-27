#include "engine.h"
#include "../test.h"
#include "../scratch.h"
#include "server.h"
#include <unistd.h>

#define SITE                                                                                       \
    "<title>-</title><script>const p = r => new Promise((a, b) => { r.onsuccess = () => "          \
    "a(r.result); r.onerror = () => b(r.error); });\n"                                             \
    "const open = () => { const o = indexedDB.open('d'); o.onupgradeneeded = () => "               \
    "o.result.createObjectStore('s'); return p(o); };\n"                                           \
    "async function put(v) { const d = await open(); await p(d.transaction('s', "                  \
    "'readwrite').objectStore('s').put(v, 1)); d.close(); const c = await caches.open('c'); "      \
    "await c.put('/c', new Response(v)); document.title = 'put'; }\n"                              \
    "async function show() { const d = await open(); const q = await "                             \
    "p(d.transaction('s').objectStore('s').get(1)); d.close(); const c = await "                   \
    "caches.match('/c'), r = c && await c.text(); document.title = "                               \
    "[document.cookie, localStorage.theme, q === r ? q : 'cache ' + r].join(); }</script>"

static const Route routes[] = {
    {"/", "text/html", SITE, 0, 0, NULL, 0},
    {"/ann", "text/html", SITE, 0, 0, "Set-Cookie: user=ann; Max-Age=9999\r\n", 0},
    {"/bob", "text/html", SITE, 0, 0, "Set-Cookie: user=bob; Max-Age=9999\r\n", 0},
    {"/out", "text/html", SITE, 0, 0, "Set-Cookie: user=; Max-Age=0\r\n", 0},
    {.path = NULL},
};

enum { HOME, WORK, PLAY, NB };

static char dirs[NB][64];
static Browser* b[NB];
static Page* tab[NB];

/**
 * Go to a page of the site.
 * @param i (int)
 * @param path (const char*)
 * @return (void)
 */
static void go(int i, const char* path) {
    Buf u = {0};
    buf_printf(&u, "http://localhost:%d%s", srv_port, path);
    page_navigate(tab[i], buf_str(&u));
    CHECK(page_run(tab[i], 8000));
    buf_free(&u);
}

/**
 * Start all browsers with a tab each.
 * @return (void)
 */
static void start(void) {
    for (int i = 0; i < NB; i++) {
        b[i]   = browser_new(&(BrowserConfig){
              .profile_dir = dirs[i], .insecure_test_mode = true, .apart = i != HOME});
        tab[i] = page_new(b[i], &(PageHost){0}, 800, 600, 1);
        go(i, "/");
    }
}

/**
 * End all browsers.
 * @return (void)
 */
static void stop(void) {
    for (int i = 0; i < NB; i++) {
        page_free(tab[i]);
        browser_free(b[i]);
    }
}

/**
 * Run a script and tell whether the title of the document becomes want.
 * @param i (int)
 * @param run (const char*)
 * @param want (const char*)
 * @return (bool)
 */
static bool shows(int i, const char* run, const char* want) {
    Buf t = {0};
    page_eval(tab[i], str_c(run), &t);
    CHECK(page_run(tab[i], 8000));
    t.n = 0;
    page_eval(tab[i], S("document.title"), &t);
    bool same = str_eq(buf_str(&t), str_c(want));
    if (!same)
        fprintf(stderr, "%d %s: got " STR_FMT ", want %s\n", i, run, STR_ARG(buf_str(&t)), want);
    buf_free(&t);
    return same;
}

/**
 * Load the site afresh everywhere and check what each browser finds there.
 * @param home (const char*)
 * @param work (const char*)
 * @param play (const char*)
 * @return (void)
 */
static void expect(const char* home, const char* work, const char* play) {
    const char* const want[NB] = {home, work, play};
    for (int i = 0; i < NB; i++) {
        go(i, "/");
        CHECK(shows(i, "void show()", want[i]));
    }
}

/**
 * Sign in as two people, change a theme, sign out in one place, restart, clear.
 * @return (int)
 */
int main(void) {
    strcpy(dirs[HOME], "/tmp/signins_XXXXXX");
    CHECK(mkdtemp(dirs[HOME]) != NULL);
    for (int i = WORK; i < NB; i++)
        snprintf(dirs[i], sizeof dirs[i], "%.40s/signins/%d", dirs[HOME], i);
    srv_start(routes);
    start();
    expect(",,", ",,", ",,");
    go(WORK, "/ann");
    go(PLAY, "/bob");
    CHECK(shows(WORK, "localStorage.theme = 'dark'; void put('a')", "put"));
    CHECK(shows(PLAY, "void put('b')", "put"));
    expect(",,", "user=ann,dark,a", "user=bob,,b");
    go(PLAY, "/out");
    CHECK(shows(HOME, "localStorage.theme = 'light'; void put('h')", "put"));
    expect(",light,h", "user=ann,dark,a", ",,b");
    Str site = S("http://localhost/");
    net_set_protection(browser_net(b[WORK]), site, false);
    CHECK(net_protection(browser_net(b[HOME]), site) && net_protection(browser_net(b[PLAY]), site));
    stop();

    start();
    CHECK(!net_protection(browser_net(b[WORK]), site));
    CHECK(net_protection(browser_net(b[HOME]), site) && net_protection(browser_net(b[PLAY]), site));
    expect(",light,h", "user=ann,dark,a", ",,b");
    for (int i = WORK; i < NB; i++)
        CHECK(web_site_size(str_c(dirs[i]), net_serial(browser_net(b[i])), S("localhost")) > 0);
    net_clear_data(browser_net(b[WORK]), true, true);
    web_clear_site_data(browser_runtime(b[WORK]), browser_net(b[WORK]));
    expect(",light,h", ",,", ",,b");
    CHECK(shows(PLAY, "void put('new')", "put"));
    stop();
    start();
    expect(",light,h", ",,", ",,new");
    stop();
    CHECK(scratch_free(dirs[HOME]));
    TEST_DONE();
}
