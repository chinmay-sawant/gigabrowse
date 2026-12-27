#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define COOKIES "document.cookie.split('; ').sort().join()"

/**
 * Open /r on a host with Set-Cookie lines and return nothing.
 * @param host (const char*) such as "~a~"
 * @param cookies (const char*) values of Set-Cookie, separated by a bar
 * @return (void)
 */
static void bake(const char* host, const char* cookies) {
    Buf b = {0};
    buf_printf(&b, "%s/r?body=ok", host);
    for (const char* s = cookies; *s;) {
        size_t n = strcspn(s, "|");
        buf_puts(&b, S("&h=Set-Cookie:"));
        url_percent_encode(str_n(s, n), "component", &b);
        s += n + (s[n] == '|');
    }
    buf_putc(&b, 0);
    go(b.p);
    buf_free(&b);
}

/**
 * Cookies come back with the next request, and only to the paths and hosts they are for.
 * @return (void)
 */
static void cookie_scope(void) {
    bake("~a~", "root=1; Path=/|deep=2; Path=/echo|other=3; Path=/no");
    go("~a~/echo");
    CHECK(has(asked("/echo"), "cookie: deep=2; root=1\n"));
    go("~b~/echo");
    CHECK(!has(asked("/echo"), "cookie:"));
    go("http://x.a.localhost:~port~/echo");
    CHECK(!has(asked("/echo"), "cookie:"));
    bake("http://x.a.localhost:~port~", "wide=1; Domain=a.localhost|evil=1; Domain=b.localhost");
    go("~a~/echo");
    CHECK(has(asked("/echo"), "wide=1"));
    CHECK(!has(asked("/echo"), "evil"));
}

/**
 * Scripts do not see HttpOnly cookies and cannot make or replace them.
 * @return (void)
 */
static void cookie_http_only(void) {
    bake("~h~", "h=1; HttpOnly|v=2");
    expect(COOKIES, "v=2");
    js("document.cookie = 'h=9'; document.cookie = 'n=1; HttpOnly'");
    expect(COOKIES, "v=2");
    go("~h~/echo");
    CHECK(has(asked("/echo"), "h=1"));
}

/**
 * Secure cookies stay on secure connections, and the prefixes keep their promise.
 * @return (void)
 */
static void cookie_secure(void) {
    bake("~sa~", "s=1; Secure|__Host-x=1; Secure; Path=/|__Host-y=1; Secure; Domain=a.localhost|"
                 "__Secure-z=1");
    go("~sa~/echo");
    CHECK(has(asked("/echo"), "s=1"));
    CHECK(has(asked("/echo"), "__Host-x=1"));
    CHECK(!has(asked("/echo"), "__Host-y"));
    CHECK(!has(asked("/echo"), "__Secure-z"));
}

/**
 * Cookies end when they say so, and a date in the past deletes one.
 * @return (void)
 */
static void cookie_end(void) {
    bake("http://end.localhost:~port~",
         "a=1; Max-Age=4|b=1; Max-Age=1000|c=1; Expires=Wed, 21 Oct 2065 07:28:00 GMT|"
         "d=1; Max-Age=0|e=1; Expires=garbage");
    expect(COOKIES, "a=1,b=1,c=1,e=1");
    js("document.cookie = 'b=; expires=Thu, 01 Jan 1970 00:00:00 GMT'");
    expect(COOKIES ".includes('b=')", "false");
    expect(COOKIES, "c=1,e=1");
}

/**
 * SameSite: another site does not get strict and lax ones with parts and posts.
 * @return (void)
 */
static void cookie_same_site(void) {
    bake("~a~", "strict=1; SameSite=Strict|lax=1; SameSite=Lax|bare=1");
    go("~b~/r?body=%3Ca href='~a~/echo'%3Ego%3C/a%3E%3Cimg src='~a~/echo?img'%3E");
    expect("document.querySelector('img').complete", "true");
    CHECK(!has(asked("/echo"), "strict=1") && !has(asked("/echo"), "lax=1"));
    click("a");
    expect("location.pathname", "/echo");
    CHECK(has(asked("/echo"), "lax=1") && !has(asked("/echo"), "strict=1"));
}

/**
 * Cookies of others in a page are kept apart or refused, so that nobody is followed.
 * @return (void)
 */
static void cookie_third_party(void) {
    serve("/track", "text/html\nSet-Cookie: id=77; SameSite=None; Secure; Path=/", "t");
    serve("/one", "text/html", "<iframe src=~sb~/track></iframe>");
    go("~sa~/one");
    go("~sb~/echo");
    CHECK(!has(asked("/echo"), "id=77"));
}

/**
 * Cookies that are too large, too many or badly written do no harm.
 * @return (void)
 */
static void cookie_limits(void) {
    show("<p>x");
    js("document.cookie = 'big=' + 'x'.repeat(5000); document.cookie = '=nameless'; "
       "document.cookie = ''; document.cookie = 'ctl=a\\x01b'; document.cookie = 'fine=1'");
    CHECK(!has(js("document.cookie"), "big="));
    expect("document.cookie.includes('fine=1')", "true");
    js("for (let i = 0; i < 5000; i++) document.cookie = 'k' + i + '=' + i");
    expect("document.cookie.split(';').length <= 400", "true");
    go("~h~/echo");
    expect("document.body.innerText.length > 0", "true");
    go("~h~/r?body=ok&h=Set-Cookie:bad%0Acookie");
    expect("document.body.innerText", "ok");
}

/**
 * Cookies with an end outlive the browser. Those without do while a tab of their site comes back,
 * and are over when it was closed, or when tabs do not come back.
 * @return (void)
 */
static void cookie_restart(void) {
    spoil();
    fresh();
    bake("~h~", "keep=1; Max-Age=9999|open=1");
    bake("~a~", "keep=2; Max-Age=9999|shut=1");
    go("~h~/r?body=away");
    browser_quit();
    browser_start((Start){.arg = "~h~/echo"});
    expect("location.pathname", "/echo");
    CHECK(has(asked("/echo"), "keep=1") && has(asked("/echo"), "open=1"));
    go("~a~/echo?a");
    CHECK(has(asked("/echo"), "keep=2") && !has(asked("/echo"), "shut=1"));
    go("about:settings");
    js("document.querySelector(`a[href*='restore=0']`).scrollIntoView()");
    click("a[href*='restore=0']");
    see_file("profile/settings", "restore\t0");
    browser_quit();
    browser_start((Start){.arg = "~h~/echo?off"});
    expect("location.search", "?off");
    CHECK(has(asked("/echo"), "keep=1") && !has(asked("/echo"), "open=1"));
}

/**
 * localStorage is one for all tabs of an origin and apart from other origins.
 * @return (void)
 */
static void local_storage(void) {
    go("~a~/r?body=x");
    js("localStorage.clear(); localStorage.k = 'v\\u0000\\ud83d\\ude00'; localStorage[''] = "
       "'empty'");
    expect("localStorage.length + localStorage.k.length + localStorage.getItem('')", "6empty");
    go("~b~/r?body=x");
    expect("localStorage.length", "0");
    ask("open ~a~/r?body=y");
    loaded();
    expect("localStorage.k.length", "4");
    js("onstorage = e => document.title = e.key + e.newValue");
    ask("open ~a~/r?body=z");
    loaded();
    js("localStorage.n = 'news'");
    see("title=\"nnews\"");
}

/**
 * localStorage is full at some point, says so, and keeps what it had.
 * @return (void)
 */
static void local_storage_full(void) {
    go("~a~/r?body=x");
    js("localStorage.clear(); localStorage.a = 'kept'");
    expect("(() => { try { for (let i = 0; i < 100; i++) localStorage['b' + i] = "
           "'x'.repeat(200000) } catch (e) { return e.name } return 'no end' })()",
           "QuotaExceededError");
    expect("localStorage.a", "kept");
    js("localStorage.clear()");
    expect("localStorage.length", "0");
}

/**
 * localStorage outlives a power cut a moment after it was written.
 * @return (void)
 */
static void local_storage_kill(void) {
    go("~a~/r?body=x");
    js("localStorage.life = 42");
    rest(1500);
    browser_kill();
    browser_start((Start){0});
    go("~a~/r?body=x");
    expect("localStorage.life", "42");
}

/**
 * sessionStorage belongs to the tab and lasts from page to page.
 * @return (void)
 */
static void session_storage(void) {
    go("~h~/r?body=1");
    js("sessionStorage.t = 'mine'");
    go("~b~/r?body=2");
    expect("sessionStorage.length", "0");
    go("~h~/r?body=3");
    expect("sessionStorage.t", "mine");
    ask("open ~h~/r?body=4");
    loaded();
    expect("sessionStorage.length", "0");
}

/**
 * A database: write, read, an index, a failed transaction, and its version.
 * @return (void)
 */
static void database(void) {
    go("~a~/r?body=x");
    js("window.o = indexedDB.open('d', 2); o.onupgradeneeded = () => { const s = "
       "o.result.createObjectStore('s', {keyPath: 'id'}); s.createIndex('by', 'n') }; "
       "o.onsuccess = () => { const t = o.result.transaction('s', 'readwrite'), s = "
       "t.objectStore('s'); for (let i = 0; i < 500; i++) s.put({id: i, n: i % 7, b: new "
       "Uint8Array([i])}); t.oncomplete = () => { const r = o.result.transaction('s')"
       ".objectStore('s').index('by').getAll(3); r.onsuccess = () => document.title = "
       "r.result.length + ' ' + r.result[1].b[0] } }");
    expect("document.title", "71 10");
    js("const t = o.result.transaction('s', 'readwrite'); t.objectStore('s').add({id: 1}); "
       "t.onabort = () => document.title = t.error.name");
    expect("document.title", "ConstraintError");
    js("const e = indexedDB.open('d', 1); e.onerror = () => document.title = e.error.name");
    expect("document.title", "VersionError");
}

/**
 * A database is there again after the browser was killed.
 * @return (void)
 */
static void database_kill(void) {
    go("~a~/r?body=x");
    js("const o = indexedDB.open('k', 1); o.onupgradeneeded = () => "
       "o.result.createObjectStore('s');"
       "o.onsuccess = () => { const t = o.result.transaction('s', 'readwrite'); "
       "t.objectStore('s').put('safe', 1); t.oncomplete = () => document.title = 'written' }");
    expect("document.title", "written");
    browser_kill();
    browser_start((Start){0});
    go("~a~/r?body=x");
    js("const o = indexedDB.open('k', 1); o.onsuccess = () => { const r = "
       "o.result.transaction('s').objectStore('s').get(1); r.onsuccess = () => "
       "document.title = r.result }; o.onupgradeneeded = () => document.title = 'lost'");
    expect("document.title", "safe");
}

/**
 * The Cache API of a secure page.
 * @return (void)
 */
static void cache_api(void) {
    go("~sa~/r?body=x");
    js("(async () => { const c = await caches.open('c'); await c.put('/k', new Response('v')); "
       "await c.add('/r?body=net'); const a = await (await c.match('/k')).text(), "
       "b = await (await caches.match('/r?body=net')).text(); await caches.delete('c'); "
       "document.title = a + b + (await caches.keys()).length })()");
    expect("document.title", "vnet0");
}

/**
 * Files of the origin in a private folder.
 * @return (void)
 */
static void quota(void) {
    go("~sa~/r?body=x");
    js("navigator.storage.estimate().then(e => document.title = e.quota > 1e6 && e.usage >= 0)");
    expect("document.title", "true");
}

/**
 * Frames of other sites do not find what they keep as a page of their own.
 * @return (void)
 */
static void partitioned(void) {
    go("~b~/r?body=x");
    js("localStorage.who = 'known'");
    serve("/peek", "text/html",
          "<script>let v; try { v = localStorage.who } catch (e) { v = e.name } "
          "parent.postMessage(String(v), '*')</script>");
    go("~a~/r?body=%3Cscript%3Eonmessage=e=%3Edocument.title=e.data%3C/script%3E"
       "%3Ciframe src='~b~/peek'%3E%3C/iframe%3E");
    expect_not("document.title", "");
    CHECK(strcmp(js("document.title"), "known"));
}

/**
 * Open a page that stores its number again as long as it is there.
 * @return (void)
 */
static void open_keeper(void) {
    serve("/keeps", "text/html",
          "<input><script>let id = localStorage.id || (localStorage.id = Math.random()); "
          "setInterval(() => { localStorage.id = id; document.cookie = 'id=' + id }, 10)</script>");
    go("~h~/keeps");
    js("window.old = 1");
}

/**
 * Clearing the history asks first, empties the page and the file.
 * @return (void)
 */
static void clear_history(void) {
    go("~h~/r?body=secretplace");
    see_file("profile/history", "secretplace");
    command(CMD_CLEAR_HISTORY);
    answer("confirm", "", "Cancel");
    see_file("profile/history", "secretplace");
    command(CMD_CLEAR_HISTORY);
    answer("confirm", "", "OK");
    rest(100);
    Buf b = {0};
    file_read(text("~dir~/profile/history"), &b);
    bool left = str_find(buf_str(&b), S("secretplace")) >= 0;
    buf_free(&b);
    CHECK(!left);
    expect("history.length", "1");
}

/**
 * A page that is open while the history is cleared cannot store its number again, but one in which
 * the user has typed stays as it is.
 * @return (void)
 */
static void clear_history_open(void) {
    open_keeper();
    command(CMD_CLEAR_HISTORY);
    answer("confirm", "", "OK");
    expect("typeof old + (id == localStorage.id)", "undefinedtrue");
    js("window.name = 'number'");
    ask("open ~b~/r?body=x");
    command(CMD_SLEEP_OTHERS);
    command(CMD_CLEAR_HISTORY);
    answer("confirm", "", "OK");
    command(CMD_CLOSE_TAB);
    expect("name + (id == localStorage.id)", "true");
    js("window.old = 1");
    click("input");
    type("words");
    command(CMD_CLEAR_HISTORY);
    answer("confirm", "", "OK");
    rest(100);
    expect("old + document.querySelector('input').value", "1words");
}

/**
 * Clear in the card about the site removes its cookies and its storage, and no one else's.
 * @return (void)
 */
static void clear_site(void) {
    go("~b~/r?body=x&h=Set-Cookie:other=1%3BMax-Age=999");
    go("~a~/r?body=x&h=Set-Cookie:mine=1%3BMax-Age=999");
    js("localStorage.x = 1");
    command(CMD_SITE);
    press("Clear cookies and site data");
    rest(450);
    press("Clear now");
    see_ask("js localStorage.length", "js: 0");
    key("esc");
    go("~b~/r?body=x");
    expect("document.cookie", "other=1");
    open_keeper();
    command(CMD_SITE);
    press("Clear cookies and site data");
    rest(450);
    press("Clear now");
    expect("typeof old + (id == localStorage.id)", "undefinedtrue");
}

/**
 * Clearing the sign-ins of a space reaches its open pages too.
 * @return (void)
 */
static void clear_space(void) {
    open_keeper();
    command(CMD_CLEAR_SPACE);
    answer("confirm", "", "OK");
    expect("typeof old + (id == localStorage.id)", "undefinedtrue");
}

/**
 * Clear-Site-Data of an answer does what it says, and leaves the storage of the origin next to it.
 * @return (void)
 */
static void clear_site_data(void) {
    go("~a~/r?body=x");
    js("localStorage.kept = 1");
    go("~sa~/r?body=x&h=Set-Cookie:c=1");
    js("localStorage.x = 1");
    go("~sa~/r?body=x&h=Clear-Site-Data:%22cookies%22,%22storage%22");
    expect("document.cookie + localStorage.length", "0");
    go("~a~/r?body=x");
    expect("localStorage.kept", "1");
}

/**
 * Damaged files of cookies, storage and the cache are survived, and new ones are written.
 * @return (void)
 */
static void damaged(void) {
    bake("~h~", "k=1; Max-Age=9999");
    js("localStorage.x = 1");
    browser_quit();
    const char* const names[] = {"cookies", "cookies.txt", "hsts", "storage", "cache/index"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        Buf b = {0};
        if (file_read(text("~dir~/profile/%s", names[i]), &b))
            file_write(text("~dir~/profile/%s", names[i]),
                       S("\xff\0\x01\x80garbage\n\t\t\t\n9999999999999999999999\t-1\t\xf0\n"));
        buf_free(&b);
    }
    browser_start((Start){0});
    bake("~h~", "new=1; Max-Age=9999");
    expect("document.cookie.includes('new=1')", "true");
    js("localStorage.y = 2");
    expect("localStorage.y", "2");
}

/**
 * With the disk full, pages go on and storage says that it failed or keeps it in memory.
 * @return (void)
 */
static void disk_full(void) {
    if (in_processes())
        return;
    browser_kill();
    host_remove(text("~dir~/profile"));
    browser_start((Start){.file_max = 4096});
    spoil();
    go("~h~/r?body=works&h=Set-Cookie:a=1%3BMax-Age=99");
    js("try { localStorage.x = 'y'.repeat(100000) } catch (e) {}");
    js("const o = indexedDB.open('f', 1); o.onupgradeneeded = () => "
       "o.result.createObjectStore('s');"
       "o.onsuccess = () => { const t = o.result.transaction('s', 'readwrite'); try { "
       "t.objectStore('s').put('z'.repeat(1e6), 1) } catch (e) { document.title = 'thrown' } "
       "t.oncomplete = t.onabort = e => document.title = e.type }; "
       "o.onerror = () => document.title = 'refused'");
    expect_not("document.title", "");
    for (int i = 0; i < 20; i++)
        go(text("~h~/r?body=%d&repeat=2000&h=Cache-Control:max-age=99", i));
    expect("document.body.innerText.startsWith('19')", "true");
    browser_quit();
}

static const Case cases[] = {
    RUN("cookie paths and hosts", cookie_scope),
    RUN("HttpOnly", cookie_http_only),
    RUN("Secure and prefixes", cookie_secure),
    RUN("cookies end", cookie_end),
    RUN("SameSite", cookie_same_site),
    RUN("third-party cookies", cookie_third_party),
    RUN("cookie limits", cookie_limits),
    RUN("cookies after a restart", cookie_restart),
    RUN("localStorage", local_storage),
    RUN("localStorage full", local_storage_full),
    RUN("localStorage after kill -9", local_storage_kill),
    RUN("sessionStorage", session_storage),
    RUN("IndexedDB", database),
    RUN("IndexedDB after kill -9", database_kill),
    RUN("Cache API", cache_api),
    RUN("storage estimate", quota),
    RUN("storage of frames is apart", partitioned),
    RUN("clear history", clear_history),
    RUN("clear history with a page open", clear_history_open),
    RUN("clear a site", clear_site),
    RUN("clear a space", clear_space),
    RUN("Clear-Site-Data", clear_site_data),
    RUN("damaged files", damaged),
    RUN("disk full", disk_full),
};

SUITE_MAIN("storage", cases)
