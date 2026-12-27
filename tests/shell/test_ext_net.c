#include "ext_app.h"

#define A "a.localhost"
#define PADDING "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"

static int menu_during(Win* w, f32 x, f32 y, const MenuItem* it, int n);

#define plat_menu menu_during
#include "../../src/shell/ext_ui.c"
#undef plat_menu

static const Route routes[] = {
    {"/p", "text/html",
     "<!doctype html><title>One</title><body><p>text</p><script src=/block.js></script>"
     "<script src=/fine.js></script><script src=/old.js></script><script src=/rule.js></script>",
     0, 0, NULL, 0},
    {"/block.js", "text/javascript", "document.body.dataset.block = 1", 0, 0,
     "Access-Control-Allow-Origin: *\r\n", 0},
    {"/rule.js", "text/javascript", "document.body.dataset.rule = 1", 0, 0, NULL, 0},
    {"/fine.js", "text/javascript", "document.body.dataset.fine = 1", 0, 0, NULL, 0},
    {"/old.js", "text/javascript", "document.body.dataset.old = 1", 0, 0, NULL, 0},
    {"/new.js", "text/javascript", "document.body.dataset.neu = 1", 0, 0, NULL, 0},
    {"/data", "text/plain", "data", 0, 0, "X-Gone: 1\r\n", 0},
    {"/ad", "text/plain", "ad", 0, 0, NULL, 0},
    {0}};

static struct {
    pthread_mutex_t mu;
    Buf heads;
} seen = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Keep a request head.
 * @param head (const char*)
 * @return (void)
 */
static void see(const char* head) {
    pthread_mutex_lock(&seen.mu);
    buf_puts(&seen.heads, str_c(head));
    pthread_mutex_unlock(&seen.mu);
}

/**
 * Tell whether the server saw a text in the head of a request.
 * @param what (const char*)
 * @return (bool)
 */
static bool saw(const char* what) {
    pthread_mutex_lock(&seen.mu);
    const bool there = str_find(buf_str(&seen.heads), str_c(what)) >= 0;
    pthread_mutex_unlock(&seen.mu);
    return there;
}

/**
 * Forget all request heads.
 * @return (void)
 */
static void unsee(void) {
    pthread_mutex_lock(&seen.mu);
    seen.heads.n = 0;
    pthread_mutex_unlock(&seen.mu);
}

static const FxFile old_files[] = {
    {"manifest.json",
     "{\"manifest_version\":2,\"name\":\"Old\",\"version\":\"1\",\"permissions\":[\"webRequest\","
     "\"webRequestBlocking\",\"storage\",\"<all_urls>\"],\"background\":{\"scripts\":[\"one.js\","
     "\"two.js\"]},\"browser_action\":{\"default_popup\":\"pop.html\"}}"},
    {"one.js",
     "var log = {}, keep = (k, v) => { log[k] = v; chrome.storage.local.set({[k]: v}) };"
     "const all = {urls: ['<all_urls>']}, on = chrome.webRequest;"
     "on.onBeforeRequest.addListener(d => {"
     "  if (d.url.endsWith('/block.js')) { keep('kind', [d.type, d.method, d.tabId > 0, "
     "d.frameId]); return {cancel: true} }"
     "  if (d.url.endsWith('/old.js')) return {redirectUrl: d.url.replace('old', 'new')};"
     "  if (d.url.endsWith('/ad')) return {redirectUrl: 'http://ads.doubleclick.net/x'};"
     "  if (d.type == 'websocket') return {cancel: true};"
     "}, all, ['blocking']);"
     "on.onBeforeSendHeaders.addListener(d => { const h = d.requestHeaders.filter(x => "
     "!['referer', "
     "'sec-gpc', 'dnt'].includes(x.name.toLowerCase())); h.push({name: 'X-Mark', value: 'yes'}, "
     "{name: 'Bad\\r\\nName', value: 'a'}, {name: 'X-Bad', value: 'a\\r\\nX-Split: 1'}); return "
     "{requestHeaders: h} }, {urls: ['*://*/data*']}, ['blocking', 'requestHeaders']);"},
    {"two.js",
     "on.onHeadersReceived.addListener(d => { const h = d.responseHeaders.filter(x => "
     "x.name.toLowerCase() != 'x-gone'); h.push({name: 'X-New', value: '2'}); return "
     "{responseHeaders: h} }, {urls: ['*://*/data*']}, ['blocking', 'responseHeaders']);"
     "on.onErrorOccurred.addListener(d => { if (d.url.includes('/x') || d.url.includes('/ad')) "
     "keep('error', d.error) }, all);"
     "on.onCompleted.addListener(d => { if (d.url.includes('/data')) keep('status', d.statusCode) "
     "}, all);"
     "chrome.browserAction.setBadgeText({text: 'old'}); keep('windows', typeof window + typeof "
     "chrome.scripting);"},
    {"pop.html", "<!doctype html><title>Pop</title><script src=pop.js></script>"},
    {"pop.js", "const b = chrome.extension.getBackgroundPage(); document.title = [typeof b.log, "
               "b.document.location.pathname, chrome.extension.getViews({type: 'popup'}).length, "
               "chrome.extension.getViews({type: 'popup'})[0] == window].join()"},
};

/**
 * webRequest: what listeners say is done, but not against the protection of the browser.
 * @return (void)
 */
static void test_old(void) {
    Ext* e = install(old_files, ARRAY_LEN(old_files));
    if (!e)
        return;
    KEPT(e, "windows", "\"objectundefined\"");
    unsee();
    visit(A, "/p");
    EVAL("document.body.dataset.fine + document.body.dataset.block + document.body.dataset.old + "
         "document.body.dataset.neu",
         "1undefinedundefined1");
    CHECK(!saw("/block.js") && !saw("/old.js") && saw("/new.js"));
    KEPT(e, "kind", "[\"script\",\"GET\",true,0]");
    EVAL("fetch('/data').then(r => document.title = [r.headers.get('x-new'), "
         "r.headers.get('x-gone')].join()); 1",
         "1");
    EVAL("document.title", "2,");
    KEPT(e, "status", "200");
    CHECK(saw("X-Mark: yes") || saw("x-mark: yes"));
    CHECK(!saw("Bad\r\n") && !saw("X-Split: 1\r\n") && !saw("x-split: 1\r\n"));
    CHECK(saw("sec-gpc: 1") || saw("Sec-GPC: 1"));
    EVAL("fetch('/ad').then(() => document.title = 'came', () => document.title = 'stopped'); 1",
         "1");
    EVAL("document.title", "stopped");
    KEPT(e, "error", "\"net::ERR_BLOCKED_BY_CLIENT\"");
    unsee();
    EVAL("{ const s = new WebSocket(location.origin.replace('http', 'ws') + '/ws'); s.onerror = () "
         "=> document.title = 'no socket' }; 1",
         "1");
    EVAL("document.title", "no socket");
    CHECK(!saw("/ws"));
    CHECK_STR(ext_title(e, front()->id), S(""));
    ext_button_run(app.wins.p[0], e);
    EVAL("document.title", "object,/_generated_background_page.html,1,true");
    win_command(app.wins.p[0], CMD_CLOSE_TAB);
    ext_site_set(e, S(A), false);
    visit(A, "/p");
    EVAL("document.body.dataset.block", "1");
    ext_remove(e);
    rest(30);
}

static const FxFile new_files[] = {
    {"manifest.json",
     "{\"manifest_version\":3,\"name\":\"New\",\"version\":\"1\",\"permissions\":["
     "\"declarativeNetRequest\",\"storage\",\"activeTab\"],\"host_permissions\":["
     "\"http://a.localhost/*\"],\"action\":{},\"options_page\":\"o.html\","
     "\"declarative_net_request\":{\"rule_resources\":[{\"id\":\"r\",\"enabled\":true,\"path\":"
     "\"r.json\"}]},\"web_accessible_resources\":[{\"resources\":[\"with.js\"],\"matches\":["
     "\"<all_urls>\"]}]}"},
    {"r.json",
     "[{\"id\":1,\"condition\":{\"urlFilter\":\"/rule.js\",\"resourceTypes\":[\"script\"]},"
     "\"action\":{\"type\":\"block\"}},{\"id\":2,\"condition\":{\"urlFilter\":\"/old.js|\"},"
     "\"action\":{\"type\":\"redirect\",\"redirect\":{\"extensionPath\":\"/with.js\"}}},{\"id\":3,"
     "\"condition\":{\"urlFilter\":\"/data\"},\"action\":{\"type\":\"modifyHeaders\","
     "\"requestHeaders\":[{\"header\":\"x-rule\",\"operation\":\"set\",\"value\":\"r\"},{"
     "\"header\":\"sec-gpc\",\"operation\":\"remove\"}],\"responseHeaders\":[{\"header\":"
     "\"x-gone\",\"operation\":\"remove\"}]}}]"},
    {"with.js", "document.body.dataset.withit = 1"},
    {"o.html", "<!doctype html><title>O</title>"},
};

/**
 * declarativeNetRequest: rules of a file, and rules that come and go.
 * @return (void)
 */
static void test_new(void) {
    Ext* e = install(new_files, ARRAY_LEN(new_files));
    if (!e)
        return;
    unsee();
    visit(A, "/p");
    EVAL("['fine', 'block', 'rule', 'old', 'withit'].map(k => document.body.dataset[k] ?? "
         "0).join()",
         "1,1,0,0,1");
    CHECK(!saw("/rule.js") && !saw("/old.js"));
    EVAL("fetch('/data').then(r => document.title = r.headers.get('x-gone') + 1); 1", "1");
    EVAL("document.title", "1");
    CHECK(saw("x-rule: r") && (saw("sec-gpc: 1") || saw("Sec-GPC: 1")));
    own_page(e, "o.html");
    EVAL(
        "chrome.declarativeNetRequest.updateDynamicRules({addRules: [{id: 7, priority: 2, "
        "condition: {urlFilter: '/block.js'}, action: {type: 'block'}}, {id: 8, priority: 9, "
        "condition: {urlFilter: '/rule.js'}, action: {type: 'allow'}}]}).then(() => document.title "
        "= 'set', x => document.title = x.message); 1",
        "1");
    EVAL("document.title", "set");
    EVAL("chrome.declarativeNetRequest.getDynamicRules(r => document.title = r.map(x => "
         "x.id).join()); 1",
         "1");
    EVAL("document.title", "7,8");
    EVAL("chrome.declarativeNetRequest.updateDynamicRules({addRules: [{id: 9, action: {type: "
         "'explode'}}]}).then(() => document.title = 'taken', x => document.title = 'refused'); 1",
         "1");
    EVAL("document.title", "refused");
    char server[80];
    snprintf(server, sizeof server, "window.server = 'http://" A ":%d'; 1", srv_port);
    EVAL(server, "1");
    EVAL("chrome.declarativeNetRequest.updateSessionRules({addRules: [{id: 1, condition: "
         "{urlFilter: '/data?1'}, action: {type: 'redirect', redirect: {url: "
         "'file:///etc/hosts'}}}, {id: 2, condition: {urlFilter: '/data?2'}, action: {type: "
         "'redirect', redirect: {transform: {scheme: 'file', host: '', path: '/etc/hosts'}}}}, "
         "{id: 3, condition: {urlFilter: '/data?3'}, action: {type: 'redirect', redirect: {url: "
         "'chrome-extension://abcdefghijklmnopabcdefghijklmnop/o.html'}}}]}).then(() => "
         "Promise.all([1, 2, 3].map(i => fetch(window.server + '/data?' + i).then(r => "
         "r.url.slice(0, 5) + r.status)))).then(a => document.title = a.join(), x => "
         "document.title = x.message); 1",
         "1");
    EVAL("document.title", "http:200,http:200,http:200");
    win_close_tab(app.wins.p[0], app.wins.p[0]->active);
    visit(A, "/p");
    EVAL("[document.body.dataset.block, document.body.dataset.rule].join()", ",1");
    ext_switch(e, false);
    visit(A, "/p");
    EVAL("[document.body.dataset.block, document.body.dataset.rule].join()", "1,1");
    ext_remove(e);
    rest(30);
}

static char works_on[200];

/**
 * Stand in for plat_menu: the page goes to another site while the menu is open, and then the item
 * about the site is chosen.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int)
 */
static int menu_during(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int id = 0;
    for (int i = 0; i < n; i++)
        if (it[i].id == PICK_SITE) {
            id = it[i].id;
            snprintf(works_on, sizeof works_on, "%s", it[i].title);
        }
    visit("b.localhost", "/p");
    return id;
}

/**
 * The menu names the end of a long host, and what is chosen there is about that site, also when
 * the page has gone to another one meanwhile.
 * @return (void)
 */
static void test_site_menu(void) {
    Ext* e = install(new_files, ARRAY_LEN(new_files));
    if (!e)
        return;
    visit("bank.example." PADDING "." A, "/p");
    ext_button_menu(app.wins.p[0], 0, 10, 10);
    CHECK(str_starts(str_c(works_on), S("Works on ")) && str_ends(str_c(works_on), S("." A)));
    CHECK(str_find(str_c(works_on), S("bank")) < 0);
    CHECK(e->sites.n == 1 && !strcmp(e->sites.p[0], "bank.example." PADDING "." A));
    CHECK(ext_allowed(e, S("http://b.localhost/")));
    ext_remove(e);
    rest(30);
}

/**
 * Open the question about a package.
 * @param name (const char*) of a file in the folder of the test
 * @return (void)
 */
static void offer(const char* name) {
    char url[700];
    snprintf(url, sizeof url, "about:extensions?file=%s/%s", fx_dir, name);
    win_open(app.wins.p[0], str_c(url), true, -1);
    rest(60);
}

/**
 * Close the tab in front.
 * @return (void)
 */
static void shut(void) {
    win_close_tab(app.wins.p[0], app.wins.p[0]->active);
    rest(20);
}

#define YES "document.querySelector('.btn')"
#define NO "document.querySelector('.alt')"

/**
 * No server hears of a start early while an extension that decides about requests is on.
 * @param want (bool) one may hear
 * @return (void)
 */
static void early(bool want) {
    Buf got = {0};
    ahead_address((Str[]){S("https://a.example/")}, 1, &got);
    CHECK(want == (got.n > 0));
    buf_free(&got);
}

/**
 * Add, replace and remove an extension with the links of the page.
 * @return (void)
 */
static void test_page(void) {
    char path[600];
    Buf b = {0};
    snprintf(path, sizeof path, "%s/broken.crx", fx_dir);
    CHECK(file_write(path, S("Cr24 this is no package")));
    offer("broken.crx");
    EVAL("document.querySelector('h1').textContent", "This extension cannot be added");
    shut();
    offer("absent.zip");
    EVAL("document.querySelector('h1').textContent", "This extension cannot be added");
    shut();
    fx_zip(&b, new_files, ARRAY_LEN(new_files));
    snprintf(path, sizeof path, "%s/new.zip", fx_dir);
    CHECK(file_write(path, buf_str(&b)));
    buf_free(&b);
    offer("new.zip");
    EVAL("document.querySelector('h1').textContent", "Add this extension?");
    CHECK(!exts.n);
    press(NO);
    CHECK(!exts.n);
    shut();
    offer("new.zip");
    press(YES);
    CHECK(exts.n == 1);
    if (!exts.n)
        return;
    char id[33];
    memcpy(id, exts.p[0]->id, sizeof id);
    CHECK_STR(str_c(front()->url), S("about:extensions"));
    EVAL("document.querySelectorAll('.ext').length", "1");
    press("[...document.querySelectorAll('.ext a')].find(a => a.textContent == 'Off')");
    CHECK(exts.n == 1 && !exts.p[0]->on);
    early(true);
    press("[...document.querySelectorAll('.ext a')].find(a => a.textContent == 'On')");
    CHECK(exts.n == 1 && exts.p[0]->on);
    early(false);
    press("[...document.querySelectorAll('.ext a')].find(a => a.textContent.startsWith('Only'))");
    CHECK(exts.n == 1 && exts.p[0]->only);
    shut();
    offer("new.zip");
    EVAL("document.querySelector('h1').textContent", "Replace this extension?");
    press(YES);
    CHECK(exts.n == 1 && !strcmp(exts.p[0]->id, id) && exts.p[0]->only);
    shut();
    visit(A, "/p");
    char js[200];
    snprintf(js, sizeof js, "location.href = 'about:extensions?gone=%s'; 1", id);
    EVAL(js, "1");
    rest(100);
    CHECK(exts.n == 1 && str_ends(str_c(front()->url), S("/p")));
    win_open(app.wins.p[0], S("about:extensions"), true, -1);
    rest(60);
    press("[...document.querySelectorAll('.ext a')].find(a => a.textContent.startsWith('Remove'))");
    EVAL("document.querySelector('h1').textContent", "Remove this extension?");
    press(NO);
    CHECK(exts.n == 1);
    press("[...document.querySelectorAll('.ext a')].find(a => a.textContent.startsWith('Remove'))");
    press(YES);
    CHECK(!exts.n);
    shut();
}

static const FxFile all_files[] = {
    {"manifest.json",
     "{\"manifest_version\":3,\"name\":\"All\",\"version\":\"1\",\"permissions\":[\"activeTab\","
     "\"alarms\",\"bookmarks\",\"contextMenus\",\"cookies\",\"declarativeNetRequest\","
     "\"declarativeNetRequestFeedback\",\"favicon\",\"fontSettings\",\"history\",\"idle\","
     "\"management\",\"notifications\",\"offscreen\",\"privacy\",\"scripting\",\"sessions\","
     "\"storage\",\"tabs\",\"topSites\",\"webNavigation\",\"webRequest\"],\"host_permissions\":["
     "\"http://a.localhost/*\"],\"background\":{\"service_worker\":\"w.js\"},\"action\":{},"
     "\"content_scripts\":[{\"matches\":[\"http://a.localhost/*\"],\"js\":[\"c.js\"]}]}"},
    {"w.js", "chrome.runtime.onMessage.addListener(() => true)"},
    {"c.js", "chrome.runtime.sendMessage(1)"},
    {"i.html", "<!doctype html><title>All</title>"},
};

static u32 dice = 0x2545F491;

/**
 * Return a number below n that looks random, the same ones on each run.
 * @param n (u32)
 * @return (u32)
 */
static u32 roll(u32 n) {
    dice ^= dice << 13;
    dice ^= dice >> 17;
    dice ^= dice << 5;
    return dice % n;
}

/**
 * Append a value that no function expects.
 * @param b (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void junk(Buf* b, int depth) {
    static const char* const plain[] = {"null",
                                        "true",
                                        "false",
                                        "0",
                                        "1",
                                        "2",
                                        "-1",
                                        "-2",
                                        "1e308",
                                        "2147483648",
                                        "-0.5",
                                        "4294967295",
                                        "\"\"",
                                        "\"x\"",
                                        "\"http://a.localhost/\"",
                                        "\"*://*/*\"",
                                        "\"<all_urls>\"",
                                        "\"file:///etc/passwd\"",
                                        "\"about:extensions\"",
                                        "\"javascript:1\"",
                                        "\"i.html\"",
                                        "\"../../x\"",
                                        "\"/w.js\"",
                                        "\"\\u0000\"",
                                        "\"\\ud800\"",
                                        "\"#ff0000\"",
                                        "\"r\"",
                                        "\"complete\"",
                                        "\"MAIN\"",
                                        "\"() => 1\"",
                                        "\"data:image/png;base64,AAAA\"",
                                        "\"checkbox\"",
                                        "\"document_start\"",
                                        "\"block\"",
                                        "\"DOM_PARSER\""};
    static const char* const keys[]  = {"tabId",
                                        "url",
                                        "urls",
                                        "active",
                                        "id",
                                        "ids",
                                        "key",
                                        "file",
                                        "files",
                                        "js",
                                        "css",
                                        "matches",
                                        "path",
                                        "popup",
                                        "text",
                                        "color",
                                        "title",
                                        "name",
                                        "domain",
                                        "value",
                                        "target",
                                        "frameIds",
                                        "allFrames",
                                        "func",
                                        "code",
                                        "width",
                                        "height",
                                        "left",
                                        "index",
                                        "windowId",
                                        "type",
                                        "iconUrl",
                                        "message",
                                        "when",
                                        "delayInMinutes",
                                        "periodInMinutes",
                                        "addRules",
                                        "removeRuleIds",
                                        "enableRulesetIds",
                                        "reasons",
                                        "justification",
                                        "origins",
                                        "permissions",
                                        "condition",
                                        "action",
                                        "urlFilter",
                                        "regexFilter",
                                        "priority",
                                        "contexts",
                                        "parentId",
                                        "documentIds",
                                        "world",
                                        "args",
                                        "imageData",
                                        "openerTabId",
                                        "pinned",
                                        "muted",
                                        "query",
                                        "maxResults",
                                        "startTime",
                                        "state",
                                        "focused",
                                        "options"};
    if (depth > 3 || roll(5) < 3) {
        buf_puts(b, str_c(plain[roll(ARRAY_LEN(plain))]));
        return;
    }
    const bool list = roll(3) == 0;
    buf_putc(b, list ? '[' : '{');
    for (u32 i = 0, n = roll(6); i < n; i++) {
        buf_puts(b, i ? S(",") : S(""));
        if (!list)
            buf_printf(b, "\"%s\":", keys[roll(ARRAY_LEN(keys))]);
        junk(b, depth + 1);
    }
    buf_putc(b, list ? ']' : '}');
}

/**
 * Close all but the first tab and window.
 * @return (void)
 */
static void tidy(void) {
    while (app.wins.n > 1)
        win_free(app.wins.p[app.wins.n - 1]);
    Win* w = app.wins.p[0];
    while (w->tabs.n > 1)
        win_close_tab(w, (int)w->tabs.n - 1);
}

/**
 * Send calls with random arguments to all functions of a table.
 * @param rows (const ExtApiRow*)
 * @param e (Ext*)
 * @return (void)
 */
static void storm(const ExtApiRow* rows, Ext* e) {
    static const char* const spare[] = {"search.query", "downloads.download", "runtime.reload"};
    for (; rows->name; rows++) {
        bool skip = false;
        for (size_t i = 0; i < ARRAY_LEN(spare); i++)
            skip |= !strcmp(rows->name, spare[i]);
        for (int k = 0; k < 24 && !skip; k++) {
            Buf b = {0};
            buf_putc(&b, '[');
            for (u32 i = 0, n = roll(4); i < n; i++) {
                buf_puts(&b, i ? S(",") : S(""));
                junk(&b, 0);
            }
            buf_putc(&b, ']');
            for (size_t i = 0; i < peers.n; i++)
                if (peers.p[i]->e == e && roll(2)) {
                    ExtWire* m = wire_new(WIRE_CALL, peers.p[i]->id, 900000 + roll(99),
                                          str_c(rows->name), buf_str(&b));
                    PG(ext_message(peers.p[i], m));
                    free(m);
                    break;
                }
            buf_free(&b);
            if (k % 8 == 7)
                rest(1);
        }
        tidy();
    }
}

/**
 * Scripts of an extension that send whatever they like.
 * @return (void)
 */
static void test_storm(void) {
    static const char* const bodies[] = {"",         "[",    "{}",    "null",
                                         "[[[[[[[[", "[1,2", "\"x\"", "[{\"tabId\":{}}]"};
    static const char* const names[]  = {"",
                                         "runtime.connect",
                                         "tabs.connect",
                                         "tabs.sendMessage",
                                         "runtime.sendMessage",
                                         "nothing.at.all",
                                         "storage.local.set",
                                         "action.setIcon"};
    Ext* e                            = install(all_files, ARRAY_LEN(all_files));
    if (!e)
        return;
    visit(A, "/p");
    rest(100);
    CHECK(peers.n >= 2);
    for (int i = 0; i < 6000; i++) {
        const u32 to  = roll(3) && peers.n ? peers.p[roll((u32)peers.n)]->id : roll(1u << 20);
        const u8 kind = (u8)roll(WIRE_HANGUP + 3);
        if (kind == WIRE_GONE || kind == WIRE_READY)
            continue;
        ExtWire* m =
            wire_new((WireKind)kind, to, roll(9) ? roll(40) : UINT64_MAX,
                     str_c(names[roll(ARRAY_LEN(names))]), str_c(bodies[roll(ARRAY_LEN(bodies))]));
        ext_take(m);
        free(m);
        if (i % 500 == 499)
            rest(1);
    }
    rest(50);
    const ExtApiRow* const all[] = {api_base, api_store, api_tabs, api_script, api_net, api_face};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        storm(all[i], e);
    for (size_t i = 0; i < app.wins.p[0]->tabs.n; i++)
        CHECK(!str_starts(str_c(app.wins.p[0]->tabs.p[i]->url), S("file:")));
    CHECK(exts.n == 1 && exts.p[0] == e);
    visit(A, "/p");
    own_page(e, "i.html");
    EVAL("chrome.tabs.query({}).then(t => document.title = typeof t.length); 1", "1");
    EVAL("document.title", "number");
    ext_remove(e);
    rest(30);
    CHECK(!peers.n);
}

/**
 * Test requests, the page about extensions, and nonsense.
 * @return (int)
 */
int main(void) {
    srv_seen = see;
    fx_start(routes);
    test_old();
    test_new();
    test_site_menu();
    test_page();
    test_storm();
    fx_end();
    buf_free(&seen.heads);
    TEST_DONE();
}
