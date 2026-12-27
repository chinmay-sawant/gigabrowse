#ifndef EXT_APP_H
#define EXT_APP_H
#include "../../src/shell/ext.h"
#include "../../src/shell/window_priv.h"
#include "../engine/server.h"
#include "../scratch.h"
#include "ext_fixture.h"
#include <sys/stat.h>

static char fx_dir[512], fx_profile[600];

/**
 * Let everything run for some time.
 * @param ms (f64)
 * @return (void)
 */
static inline void rest(f64 ms) {
    const f64 end = now_ms() + ms;
    do {
        app_pump(4);
        for (size_t i = 0; i < app.wins.n; i++)
            win_frame(app.wins.p[i], now_ms());
        usleep(1000);
    } while (now_ms() < end);
}

/**
 * Start the browser with the profile of this test.
 * @return (void)
 */
static inline void begin(void) {
    bool busy;
    CHECK(app_init(fx_profile, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 1);
    rest(20);
}

/**
 * Make the folder of the test and start.
 * @param routes (const Route*)
 * @return (void)
 */
static inline void fx_start(const Route* routes) {
    fx_folder(fx_dir);
    snprintf(fx_profile, sizeof fx_profile, "%s/profile", fx_dir);
    srv_start(routes);
    begin();
}

/**
 * End the browser and remove the folder.
 * @return (void)
 */
static inline void fx_end(void) {
    app_free();
    CHECK(scratch_free(fx_dir));
}

/**
 * Install a package made of a table of files, as if the user had agreed.
 * @param f (const FxFile*)
 * @param n (size_t)
 * @return (Ext*) or NULL
 */
static inline Ext* install(const FxFile* f, size_t n) {
    char path[600];
    const char* why = NULL;
    Buf b           = {0};
    snprintf(path, sizeof path, "%s/x.zip", fx_dir);
    fx_zip(&b, f, n);
    CHECK(file_write(path, buf_str(&b)));
    buf_free(&b);
    ExtDraft* d = draft_open(path, &why);
    Ext* e      = d ? draft_install(d, &why) : NULL;
    if (!e)
        fprintf(stderr, "not installed: %s\n", why ? why : "?");
    CHECK(e != NULL);
    return e;
}

/**
 * Return the tab that has the input.
 * @return (Tab*)
 */
static inline Tab* front(void) { return win_tab(app.wins.p[0]); }

/**
 * Check the value of a script in a page as text, and wait for it.
 * @param p (Page*)
 * @param js (const char*)
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static inline void eval_at(Page* p, const char* js, const char* want, int line) {
    Buf b         = {0};
    const f64 end = now_ms() + 6000;
    do {
        b.n = 0;
        page_eval(p, str_c(js), &b);
        if (str_eq(buf_str(&b), str_c(want)))
            break;
        rest(4);
    } while (now_ms() < end);
    if (!str_eq(buf_str(&b), str_c(want)))
        fprintf(stderr, "line %d: %s\n", line, js);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

#define EVAL(js, want) eval_at(front()->page, js, want, __LINE__)

/**
 * Return what an extension keeps under a name, in JSON.
 * @param e (Ext*)
 * @param k (ExtAreaKind)
 * @param key (const char*)
 * @return (Str) empty when it is not there
 */
static inline Str kept(Ext* e, ExtAreaKind k, const char* key) {
    const char* v = map_get(&ext_area(e, k)->vals, str_c(key));
    return v ? str_c(v) : S("");
}

/**
 * Check what an extension keeps under a name, and wait for it.
 * @param e (Ext*)
 * @param key (const char*)
 * @param want (const char*) in JSON
 * @param line (int)
 * @return (void)
 */
static inline void kept_at(Ext* e, const char* key, const char* want, int line) {
    const f64 end = now_ms() + 6000;
    while (!str_eq(kept(e, AREA_LOCAL, key), str_c(want)) && now_ms() < end)
        rest(4);
    if (!str_eq(kept(e, AREA_LOCAL, key), str_c(want)))
        fprintf(stderr, "line %d: %s (%s)\n", line, key, e->note ? e->note : "no error");
    CHECK_STR(kept(e, AREA_LOCAL, key), str_c(want));
}

#define KEPT(e, key, want) kept_at(e, key, want, __LINE__)

/**
 * Go to a path of the server in the tab in front and wait until it is there.
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static inline void visit(const char* host, const char* path) {
    char url[300];
    snprintf(url, sizeof url, "http://%s:%d%s", host, srv_port, path);
    win_navigate(app.wins.p[0], str_c(url));
    const f64 end = now_ms() + 6000;
    rest(10);
    while (now_ms() < end && (front()->loading || !str_eq(str_c(front()->url), str_c(url))))
        rest(4);
    CHECK_STR(str_c(front()->url), str_c(url));
}

/**
 * Open a page of the extension in a tab and return it.
 * @param e (Ext*)
 * @param path (const char*)
 * @return (Tab*)
 */
static inline Tab* own_page(Ext* e, const char* path) {
    char url[100];
    snprintf(url, sizeof url, "chrome-extension://%s/%s", e->id, path);
    Tab* t = win_open(app.wins.p[0], str_c(url), true, -1);
    rest(100);
    return t;
}

/**
 * Click something on a page of the browser.
 * @param js (const char*) that finds it
 * @return (void)
 */
static inline void press(const char* js) {
    char all[300];
    snprintf(all, sizeof all, "%s.click(); 1", js);
    EVAL(all, "1");
    rest(60);
}
#endif
