#include "../scratch.h"
#include "engine.h"
#include "../test.h"
#include "server.h"

static const Route routes[] = {
    {"/", "text/html",
     "<script>const p = r => new Promise((a, b) => { r.onsuccess = () => a(r.result); r.onerror = "
     "() => b(r.error); });\n"
     "const open = async () => { const o = indexedDB.open('d'); o.onupgradeneeded = () => "
     "o.result.createObjectStore('s'); const d = await p(o); d.onversionchange = () => { "
     "d.close(); window.told = 1; }; return d; };\n"
     "async function save() { localStorage.a = 'kept'; sessionStorage.b = 1; window.db = await "
     "open(); await p(db.transaction('s', 'readwrite').objectStore('s').put('stored', 1)); "
     "document.title = 'saved'; }\n"
     "async function hide() { const d = await p(indexedDB.open('n'.repeat(1500000))); d.close(); "
     "document.title = 'hidden'; }\n"
     "async function show() { const d = await open(); document.title = [localStorage.a, "
     "sessionStorage.b, await p(d.transaction('s').objectStore('s').get(1)), window.told].join(); "
     "d.close(); }</script>",
     0, 0, NULL, 0},
    {.path = NULL},
};
static Browser* b;

/**
 * Start a browser on a profile directory, NULL for none, and load the test page.
 * @param dir (const char*)
 * @return (Page*)
 */
static Page* start(const char* dir) {
    b       = browser_new(&(BrowserConfig){.profile_dir = dir, .insecure_test_mode = true});
    Page* p = page_new(b, &(PageHost){0}, 800, 600, 1);
    Buf u   = {0};
    buf_printf(&u, "http://localhost:%d/", srv_port);
    page_navigate(p, buf_str(&u));
    CHECK(page_run(p, 8000));
    buf_free(&u);
    return p;
}

/**
 * Run a script and tell whether the document's title becomes want.
 * @param p (Page*)
 * @param run (const char*)
 * @param want (const char*)
 * @return (bool)
 */
static bool shows(Page* p, const char* run, const char* want) {
    Buf t = {0};
    page_eval(p, str_c(run), &t);
    CHECK(page_run(p, 8000));
    t.n = 0;
    page_eval(p, S("document.title"), &t);
    bool same = str_eq(buf_str(&t), str_c(want));
    if (!same)
        fprintf(stderr, "got " STR_FMT ", want %s\n", STR_ARG(buf_str(&t)), want);
    buf_free(&t);
    return same;
}

/**
 * Free the page and the browser.
 * @param p (Page*)
 * @return (void)
 */
static void stop(Page* p) {
    page_free(p);
    browser_free(b);
}

/**
 * Test that site data survives a restart and is gone once cleared.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    CHECK(scratch_new(dir, "site_data"));
    srv_start(routes);
    for (int i = 0; i < 2; i++) {
        const char* d = i ? NULL : dir;
        Page* p       = start(d);
        CHECK(shows(p, "void save()", "saved"));
        CHECK(shows(p, "void show()", "kept,1,stored,"));
        if (d) {
            stop(p);
            p = start(d);
            CHECK(shows(p, "void show()", "kept,,stored,"));
            CHECK(shows(p, "void save()", "saved"));
        }
        JSRuntime* rt = browser_runtime(b);
        Net* net      = browser_net(b);
        u64 kept      = web_site_data(rt, net, S("localhost"), false);
        CHECK(kept > 20 && web_site_data(rt, net, S("example.org"), true) == 0);
        CHECK(shows(p, "void show()", "kept,1,stored,"));
        CHECK(web_site_data(rt, net, S("localhost"), true) == kept);
        CHECK(shows(p, "document.title = 'gone'", "gone"));
        CHECK(web_site_data(rt, net, S("localhost"), false) == 0);
        CHECK(shows(p, "void show()", ",,,1"));
        CHECK(shows(p, "void save()", "saved"));
        kept = web_site_data(rt, net, S("localhost"), false);
        CHECK(shows(p, "void hide()", "hidden"));
        CHECK(web_site_data(rt, net, S("localhost"), false) >= kept + (d ? 1500000 : 0));
        CHECK(web_site_size(str_c(d ? d : "/nowhere"), 0, S("localhost")) >=
              (d ? kept + 1500000 : 0));
        CHECK(web_site_data(rt, net, S("localhost"), true) >= kept);
        CHECK(shows(p, "document.title = 'gone'", "gone"));
        CHECK(web_site_data(rt, net, S("localhost"), false) == 0);
        web_clear_site_data(rt, net);
        CHECK(shows(p, "void show()", ",,,1"));
        stop(p);
        if (d) {
            p = start(d);
            CHECK(shows(p, "void show()", ",,,"));
            stop(p);
        }
    }
    CHECK(scratch_free(dir));
    TEST_DONE();
}
