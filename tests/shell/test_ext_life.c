#include "ext_app.h"

#define A "a.localhost"
#define B "b.localhost"

#define CACHED "Cache-Control: max-age=60\r\n"

static const Route routes[] = {
    {"/p", "text/html", "<!doctype html><title>One</title><p>text</p>", 0, 0, CACHED, 0},
    {"/q", "text/html", "<!doctype html><title>Two</title><p>text</p>", 0, 0, CACHED, 0},
    {0}};

#define MANIFEST(version)                                                                          \
    "{\"manifest_version\":3,\"name\":\"Lasting\",\"version\":\"" version                          \
    "\",\"permissions\":[\"storage\",\"declarativeNetRequest\"],\"host_permissions\":[\"http://"   \
    "a.localhost/*\"],\"background\":{\"service_worker\":\"sw.js\"},\"content_scripts\":[{"        \
    "\"matches\":[\"http://a.localhost/*\"],\"js\":[\"cs.js\"]}],\"declarative_net_request\":{"    \
    "\"rule_resources\":[{\"id\":\"r\",\"enabled\":true,\"path\":\"r.json\"}]}}"

#define FILES(version)                                                                             \
    {{"manifest.json", MANIFEST(version)},                                                         \
     {"sw.js", "chrome.runtime.onMessage.addListener((m, s, reply) => reply(m + 1));"},            \
     {"cs.js", "document.body.dataset.cs = 1;"},                                                   \
     {"r.json", "[{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":"         \
                "\"||blocked.localhost^\"}}]"},                                                    \
     {"o.html", "<!doctype html><title>Own</title>"}}

static const FxFile first[] = FILES("1"), second[] = FILES("2");

/**
 * Check that the script of the extension in the page in front can talk to the worker.
 * @param e (Ext*)
 * @param line (int)
 * @return (void)
 */
static void talks(Ext* e, int line) {
    ExtPeer* p = script_peer(e, front()->page, false);
    CHECK(p != NULL);
    if (!p)
        return;
    Web* w = web_world(page_web(front()->page), e, false);
    PG(ctx_run(w, p->ctx, 0,
               S("chrome.runtime.sendMessage(4, r => document.body.dataset.said = r)"), S("test"),
               false, S("")));
    eval_at(front()->page, "document.body.dataset.said", "5", line);
    EVAL("delete document.body.dataset.said", "true");
}

/**
 * Pages in which an extension works load anew with Back; all others come back as they were.
 * @param e (Ext*)
 * @return (void)
 */
static void test_back(Ext* e) {
    Win* w = app.wins.p[0];
    visit(B, "/p");
    EVAL("window.mark = 1", "1");
    visit(A, "/p");
    EVAL("window.mark = 1", "1");
    EVAL("document.body.dataset.cs", "1");
    talks(e, __LINE__);
    browser_drop_resting(app.b);
    rest(20);
    talks(e, __LINE__);
    visit(B, "/q");
    EVAL("window.mark = 2", "2");
    rest(300);
    win_command(w, CMD_BACK);
    EVAL("document.body.dataset.cs", "1");
    EVAL("typeof mark", "undefined");
    talks(e, __LINE__);
    win_command(w, CMD_FORWARD);
    EVAL("document.title + window.mark", "Two2");
    ext_switch(e, false);
    visit(A, "/p");
    ext_switch(e, true);
    win_command(w, CMD_BACK);
    EVAL("document.title", "Two");
}

/**
 * No connection is made in advance to where a rule would let no request go.
 * @return (void)
 */
static void test_connect(void) {
    visit(A, "/p");
    CHECK(ext_no_connect(NULL, front()->page, S("http://blocked.localhost/")));
    CHECK(!ext_no_connect(NULL, front()->page, S("http://open.localhost/")));
}

#define OWN_KEPT                                                                                   \
    "window.r = 0; { const q = indexedDB.open('d', 1); q.onupgradeneeded = () => "                 \
    "q.result.createObjectStore('s'); q.onsuccess = () => { const g = "                            \
    "q.result.transaction('s').objectStore('s').get('k'); g.onsuccess = () => { r = "              \
    "localStorage.k + '/' + g.result; q.result.close() } } } 1"

/**
 * Check what the pages of an extension have in localStorage and in a database.
 * @param e (Ext*)
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static void own_kept(Ext* e, const char* want, int line) {
    own_page(e, "o.html");
    EVAL(OWN_KEPT, "1");
    eval_at(front()->page, "window.r + ''", want, line);
    win_close_tab(app.wins.p[0], app.wins.p[0]->active);
    rest(20);
}

/**
 * Let a page of the extension store something in every way.
 * @param e (Ext*)
 * @return (void)
 */
static void store(Ext* e) {
    own_kept(e, "undefined/undefined", __LINE__);
    own_page(e, "o.html");
    EVAL("localStorage.k = 'L'; { const q = indexedDB.open('d', 1); q.onsuccess = () => { const t "
         "= q.result.transaction('s', 'readwrite'); t.objectStore('s').put('D', 'k'); t.oncomplete "
         "= () => { document.title = 'put'; q.result.close() } } } chrome.storage.local.set({k: "
         "'S'}); 1",
         "1");
    EVAL("document.title", "put");
    KEPT(e, "k", "\"S\"");
    win_close_tab(app.wins.p[0], app.wins.p[0]->active);
}

/**
 * Count the files of an extension in the profile.
 * @param id (const char*)
 * @param start (const char*) of their names
 * @return (int)
 */
static int count(const char* id, const char* start) {
    char path[900];
    int n = 0;
    snprintf(path, sizeof path, "%s/extensions/%s", fx_profile, id);
    OsDir* d = os_dir_open(path);
    for (const char* name; (name = os_dir_next(d));)
        n += str_starts(str_c(name), str_c(start));
    os_dir_close(d);
    return n;
}

/**
 * Start the browser anew.
 * @param id (const char*)
 * @return (Ext*) the extension
 */
static Ext* again(const char* id) {
    app_free();
    begin();
    Ext* e = ext_find(str_c(id));
    CHECK(e != NULL);
    return e;
}

/**
 * What an extension keeps outlives a restart, a newer version and the clearing of site data, and
 * goes with the extension.
 * @param e (Ext*)
 * @return (void)
 */
static void test_kept(Ext* e) {
    char id[33], path[800];
    memcpy(id, e->id, sizeof id);
    store(e);
    if (!(e = again(id)))
        return;
    own_kept(e, "L/D", __LINE__);
    CHECK(count(id, "rules-") == 1);
    e = install(second, ARRAY_LEN(second));
    if (!e)
        return;
    CHECK(!strcmp(e->id, id));
    CHECK_STR(e->m->number, S("2"));
    CHECK(count(id, "rules-") == 1);
    CHECK_STR(kept(e, AREA_LOCAL, "k"), S("\"S\""));
    own_kept(e, "L/D", __LINE__);
    web_clear_site_data(browser_runtime(app.b), browser_net(app.b));
    own_kept(e, "L/D", __LINE__);
    app_free();
    snprintf(path, sizeof path, "%s/extensions/%s/local.json", fx_profile, id);
    CHECK(file_write(path, S("{\"k\":\"S\",\"half")));
    begin();
    if (!(e = ext_find(str_c(id))))
        return;
    CHECK_STR(kept(e, AREA_LOCAL, "k"), S(""));
    CHECK(count(id, "local.json.damaged") == 1);
    ext_remove(e);
    rest(100);
    CHECK(!count(id, ""));
    e = install(first, ARRAY_LEN(first));
    if (e)
        own_kept(e, "undefined/undefined", __LINE__);
}

/**
 * A worker that never answers does not run for ever.
 * @param e (Ext*)
 * @return (void)
 */
static void test_stuck(Ext* e) {
    visit(A, "/p");
    talks(e, __LINE__);
    CHECK(e->back.ctx);
    e->back.ready = false;
    e->back.used  = now_ms() - 60000;
    rest(20);
    CHECK(e->back.ctx);
    e->back.used -= 300000;
    rest(20);
    CHECK(!e->back.ctx);
    talks(e, __LINE__);
}

/**
 * After several crashes in a row extensions are off, so that none can keep the browser from
 * starting, until the user switches them on again.
 * @param e (Ext*)
 * @return (void)
 */
static void test_crashes(Ext* e) {
    char id[33], path[800];
    memcpy(id, e->id, sizeof id);
    app_free();
    snprintf(path, sizeof path, "%s/running", fx_profile);
    CHECK(file_write(path, S("2\n")));
    begin();
    e = ext_find(str_c(id));
    CHECK(e && !e->on && e->note && !e->back.page);
    e = e ? again(id) : NULL;
    CHECK(e && !e->on);
    if (!e)
        return;
    ext_switch(e, true);
    visit(A, "/p");
    talks(e, __LINE__);
}

/**
 * Test how extensions live with the rest of the browser over time.
 * @return (int)
 */
int main(void) {
    fx_start(routes);
    Ext* e = install(first, ARRAY_LEN(first));
    if (e) {
        test_back(e);
        test_connect();
        test_stuck(e);
        test_crashes(e);
        test_kept(exts.p[0]);
    }
    fx_end();
    TEST_DONE();
}
