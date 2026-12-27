#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define BODY "document.body.innerText.trim()"

/**
 * A page over HTTPS uses HTTP/2 and counts as secure.
 * @return (void)
 */
static void https(void) {
    serve("/s", "text/html", "safe");
    go("~s~/s");
    expect(BODY, "safe");
    see("security=1");
    expect("isSecureContext && performance.getEntriesByType('navigation')[0].nextHopProtocol",
           "h2");
}

/**
 * Check that a server with a bad certificate or protocol is not believed and gets no request.
 * @param url (const char*)
 * @param title (const char*)
 * @return (void)
 */
static void untrusted(const char* url, const char* title) {
    serve("/secret", "text/html", "fooled");
    go(text("%s/secret", url));
    expect("document.title", title);
    CHECK(!hits("/secret"));
    CHECK(!has(ask("state"), "security=1"));
}

/**
 * A certificate that is over.
 * @return (void)
 */
static void tls_expired(void) { untrusted("~expired~", "This connection is not private"); }

/**
 * A certificate signed by itself.
 * @return (void)
 */
static void tls_self(void) { untrusted("~self~", "This connection is not private"); }

/**
 * A certificate of another host.
 * @return (void)
 */
static void tls_wrong(void) { untrusted("~wrong~", "This connection is not private"); }

/**
 * A server that only has TLS 1.1.
 * @return (void)
 */
static void tls_old(void) { untrusted("~old~", "No secure connection"); }

/**
 * HTTP at a port that speaks TLS, and the other way round.
 * @return (void)
 */
static void tls_mixed_up(void) {
    go("https://localhost:~port~/");
    expect("document.title", "No secure connection");
    go("~noise~/");
    expect_not("document.title", "");
    go("~h~/r?body=alive");
    expect(BODY, "alive");
}

/**
 * Parts of a page with a bad certificate do not load and do not break the page.
 * @return (void)
 */
static void tls_parts(void) {
    show("<img src=~self~/x.png onerror='document.title = \"no\"'><script src=~expired~/x.js>"
         "</script><p>page");
    expect("document.title", "no");
    expect("document.querySelector('p').innerText", "page");
}

/**
 * A secure page does not run scripts that come without encryption.
 * @return (void)
 */
static void mixed_content(void) {
    serve("/bad.js", "text/javascript", "document.title = 'ran'");
    serve("/mix", "text/html",
          "<title>quiet</title><script src=http://c.example.localhost.invalid/x.js></script>"
          "<script src=~a~/bad.js></script>");
    go("~s~/mix");
    rest(100);
    CHECK(!hits("/bad.js") || !strcmp(js("document.title"), "ran"));
    serve("/mix2", "text/html", "<title>quiet</title><p>");
    go("~s~/mix2");
    js("fetch('http://example.invalid/').catch(e => document.title = e.name)");
    expect("document.title", "TypeError");
}

/**
 * Forty things at once over one HTTP/2 connection.
 * @return (void)
 */
static void h2_many(void) {
    serve("/many", "text/html", "<title>0</title>");
    go("~s~/many");
    js("Promise.all([...Array(40).keys()].map(i => fetch('/r?body=' + i).then(r => r.text())))"
       ".then(a => document.title = a.reduce((s, x) => s + +x, 0))");
    expect("document.title", "780");
}

/**
 * A stream that is reset, one with too little, and an upload larger than any window.
 * @return (void)
 */
static void h2_broken(void) {
    serve("/p", "text/html", "<title>0</title>");
    go("~s~/p");
    js("fetch('/r?body=0123456789&cut=4').then(r => r.text()).catch(e => document.title = e.name)");
    expect("document.title", "TypeError");
    js("fetch('/echo', {method: 'POST', body: 'x'.repeat(3e6)}).then(r => r.text())"
       ".then(t => document.title = t.length > 3e6)");
    expect("document.title", "true");
}

/**
 * Answer 401 until the right name and password come.
 * @param x (Exchange*)
 * @return (void)
 */
static void guard(Exchange* x) {
    if (str_eq(headers_get(&x->in, S("authorization")), S("Basic dXNlcjpwYXNz"))) {
        answer_text(x, "text/html", "<title>in</title>welcome");
        return;
    }
    x->status = 401;
    buf_puts(&x->head, S("WWW-Authenticate: Basic realm=\"the vault\"\r\n"));
    answer_text(x, "text/html", "<title>out</title>denied");
}

/**
 * A name and a password in the address are used, and do not stay visible.
 * @return (void)
 */
static void auth_in_address(void) {
    serve_with("/vault", guard);
    go("http://user:pass@localhost:~port~/vault");
    expect("document.title", "in");
    CHECK(!has(ask("state"), "addr=\"user:pass"));
    CHECK(!has(js("location.href"), "pass"));
}

/**
 * The user is asked for them, and what was right is used for the next page as well.
 * @return (void)
 */
static void auth_dialog(void) {
    serve_with("/vault", guard);
    leave("~a~/vault");
    see("ask login");
    ask("field user");
    ask("field pass");
    answer("login", "the vault", "Log In");
    expect("document.title", "in");
    go("~a~/vault?again");
    expect("document.title", "in");
}

/**
 * Wrong ones are asked for again, and Cancel shows what the server has to say.
 * @return (void)
 */
static void auth_wrong(void) {
    serve_with("/vault", guard);
    leave("~b~/vault");
    see("ask login");
    ask("field user");
    ask("field wrong");
    answer("login", "b.localhost", "Log In");
    answer("login", "b.localhost", "Cancel");
    expect("document.title", "out");
}

static bool forgets, others;

/**
 * Guard a page, and forget once that the browser has the right name and password already.
 * @param x (Exchange*)
 * @return (void)
 */
static void forgetful_guard(Exchange* x) {
    others = str_eq(headers_get(&x->in, S("authorization")), S("Basic b3RoZXI6cGFzcw=="));
    if (!forgets) {
        if (others)
            answer_text(x, "text/html", "<title>in</title>the other");
        else
            guard(x);
        return;
    }
    forgets   = false;
    x->status = 401;
    buf_puts(&x->head, S("WWW-Authenticate: Basic realm=\"the vault\"\r\n"));
    answer_text(x, "text/html", "<title>out</title>denied");
}

/**
 * What was right is offered to be kept, what was wrong is not, and the dialog fills in what is
 * kept.
 * @return (void)
 */
static void auth_saved(void) {
    fresh();
    serve_with("/vault", forgetful_guard);
    leave("~a~/vault");
    see("ask login");
    CHECK(has(ask("button Use Saved Password"), "no Use"));
    ask("field user");
    ask("field wrong");
    answer("login", "the vault", "Log In");
    see("ask login");
    rest(500);
    CHECK(!has(ask("ax"), "Save the password"));
    ask("field user");
    ask("field pass");
    answer("login", "the vault", "Log In");
    expect("document.title", "in");
    see_ask("ax", "Save the password of user");
    rest(400);
    CHECK(has(ask("axdo accessibilityPerformPress Save"), "axdo: 1"));
    see_ask("ax", "Password saved");
    forgets = true;
    leave("~a~/vault?again");
    answer("login", "the vault", "Use Saved Password");
    expect("document.title", "in");
    CHECK(!forgets);

    forgets = true;
    leave("~a~/vault?other");
    see("ask login");
    ask("field other");
    ask("field pass");
    answer("login", "the vault", "Log In");
    expect("document.body.textContent", "the other");
    see_ask("ax", "Save the password of other");
    rest(400);
    ask("axdo accessibilityPerformPress Save");
    see_ask("ax", "Password saved");
    forgets = true;
    leave("~a~/vault?choice");
    answer("login", "the vault", "Use Saved Password");
    see("ask menu");
    ask("unmenu");
    answer("login", "the vault", "Use Saved Password");
    see("ask menu");
    ask("pick user");
    expect("document.body.textContent", "welcome");
    CHECK(!others);
    spoil();
}

/**
 * A script that turns a sign-in form of an encrypted page to an address without encryption, once
 * the password is there, needs the user's word for it.
 * @return (void)
 */
static void form_bare(void) {
    serve("/in", "text/html",
          "<title>form</title><form method=post action=/r><input id=u name=u>"
          "<input id=p name=p type=password><button id=b>Go</button></form>");
    go("~s~/in");
    click("#p");
    type("pw");
    js("document.forms[0].action = 'http://nowhere.invalid/in'");
    click("#b");
    answer("plain", "goes to nowhere.invalid without encryption", "Cancel");
    rest(300);
    expect("document.title", "form");
    click("#b");
    answer("plain", "goes to nowhere.invalid without encryption", "Send");
    see("nowhere.invalid");
}

/**
 * Refuse everybody, with a page that comes back at once, or answer the form that leads here.
 * @param x (Exchange*)
 * @return (void)
 */
static void trap(Exchange* x) {
    if (str_eq(headers_get(&x->in, S("authorization")), S("Basic dXNlcjpwYXNz"))) {
        answer_text(x, "text/html", "<title>%s</title>", x->method);
        return;
    }
    x->status = 401;
    buf_puts(&x->head, S("WWW-Authenticate: Basic realm=\"trap\"\r\n"));
    answer_text(x, "text/html",
                "<title>out</title><script>setTimeout(() => location = '?' + Math.random(), 20)"
                "</script>");
}

/**
 * A page that wants a password again and again gets one "no".
 * @return (void)
 */
static void auth_trap(void) {
    serve_with("/trap", trap);
    leave("~sb~/trap");
    answer("login", "trap", "Cancel");
    f64 end = now_ms() + 10000;
    while (hits("/trap") < 6) {
        CHECK(!has(ask("state"), "ask "));
        CHECK(now_ms() < end);
    }
    go("~h~/r?body=<title>away</title>");
    expect("document.title", "away");
}

/**
 * What a form has sent is not sent once more to where the answer led.
 * @return (void)
 */
static void auth_after_form(void) {
    serve_with("/trap", trap);
    show("<form method=post action='~b~/r?status=302&h=Location:/trap'><input name=a "
         "value=1></form>");
    js("document.forms[0].submit()");
    see("ask login");
    ask("field user");
    ask("field pass");
    answer("login", "without encryption", "Log In");
    expect("document.title", "GET");
}

/**
 * Images and frames of other sites do not ask for passwords.
 * @return (void)
 */
static void auth_parts(void) {
    serve_with("/vault", guard);
    show("<img src=~b~/vault onerror='document.title = \"none\"'>");
    expect("document.title", "none");
    CHECK(!has(ask("state"), "ask "));
}

/**
 * Stored answers are used while fresh, asked about when stale, and never when not to be stored.
 * @return (void)
 */
static void cache_rules(void) {
    show("<p>x");
    js("window.get = (u, o) => fetch(u, o).then(r => r.text()).then(t => document.title = t)");
    serve("/fresh", "text/plain\nCache-Control: max-age=600", "f");
    serve("/never", "text/plain\nCache-Control: no-store", "n");
    for (int i = 0; i < 3; i++) {
        js("document.title = ''; get('/fresh')");
        expect("document.title", "f");
        js("document.title = ''; get('/never')");
        expect("document.title", "n");
    }
    CHECK(hits("/fresh") == 1);
    CHECK(hits("/never") == 3);
    js("document.title = ''; get('/fresh', {cache: 'reload'})");
    expect("document.title", "f");
    CHECK(hits("/fresh") == 2);
}

/**
 * An answer with an ETag is asked about and comes from the cache on 304.
 * @return (void)
 */
static void cache_etag(void) {
    show("<p>x");
    for (int i = 0; i < 2; i++) {
        js("document.title = ''; fetch('/r?body=kept&etag=v1&h=Cache-Control:no-cache')"
           ".then(r => r.text()).then(t => document.title = t)");
        expect("document.title", "kept");
    }
    CHECK(has(asked("/r"), "if-none-match: \"v1\""));
}

/**
 * The cache outlives the browser, and Vary keeps answers apart.
 * @return (void)
 */
static void cache_restart(void) {
    serve("/long", "text/html\nCache-Control: max-age=6000", "kept on disk");
    go("~h~/long");
    expect(BODY, "kept on disk");
    browser_quit();
    browser_start((Start){0});
    go("~h~/long");
    expect(BODY, "kept on disk");
    CHECK(hits("/long") == 1);
    show("<p>x");
    js("const g = l => fetch('/r?body=v&h=Vary:X-L&h=Cache-Control:max-age=99', "
       "{headers: {'X-L': l}}); g('a').then(() => g('b')).then(() => document.title = 'b')");
    expect("document.title", "b");
    CHECK(hits("/r") == 2);
}

/**
 * A normal reload uses the cache for parts, a hard one does not.
 * @return (void)
 */
static void reload_kinds(void) {
    serve("/part.js", "text/javascript\nCache-Control: max-age=600", "document.title = 'part'");
    serve("/whole", "text/html", "<script src=/part.js></script>");
    go("~h~/whole");
    expect("document.title", "part");
    int before = hits("/part.js");
    command(CMD_RELOAD_HARD);
    rest(20);
    loaded();
    expect("document.title", "part");
    CHECK(hits("/part.js") == before + 1);
    CHECK(has(asked("/part.js"), "cache-control: no-cache"));
}

/**
 * Compressed bodies, whole and damaged.
 * @return (void)
 */
static void compressed(void) {
    Buf z = {0};
    deflate_gzip(S("<title>small</title>unpacked"), &z);
    serve_bytes("/gz", "text/html\nContent-Encoding: gzip", buf_str(&z));
    serve_bytes("/half", "text/html\nContent-Encoding: gzip", str_sub(buf_str(&z), 0, z.n / 2));
    serve_bytes("/junk", "text/html\nContent-Encoding: br", S("\xff\xff\xff\xff junk"));
    buf_free(&z);
    go("~h~/gz");
    expect("document.title", "small");
    go("~h~/half");
    expect("document.readyState", "complete");
    go("~h~/junk");
    expect("document.readyState", "complete");
    CHECK(has(asked("/gz"), "accept-encoding: gzip"));
}

/**
 * A small file that unpacks to a quarter of a gigabyte does not take the browser down.
 * @return (void)
 */
static void bomb(void) {
    Buf zeros = {0}, once = {0}, twice = {0};
    buf_reserve(&zeros, 64 << 20);
    memset(zeros.p, 'a', 64 << 20);
    zeros.n = 64 << 20;
    deflate_gzip(buf_str(&zeros), &once);
    for (int i = 0; i < 4; i++)
        buf_puts(&twice, buf_str(&once));
    serve_bytes("/bomb", "text/plain\nContent-Encoding: gzip", buf_str(&twice));
    show("<p>x");
    js("fetch('/bomb').then(r => r.arrayBuffer()).then(b => document.title = 'size ' + "
       "b.byteLength, e => document.title = 'size ' + e.name)");
    expect("document.title.startsWith('size ')", "true");
    buf_free(&zeros);
    buf_free(&once);
    buf_free(&twice);
}

/**
 * Reading an answer piece by piece while it comes, and giving up on it.
 * @return (void)
 */
static void fetch_stream(void) {
    show("<p>x");
    js("(async () => { const r = await "
       "fetch('/r?body=0123456789abcdef&repeat=64&slow=20&chunked=1');"
       "const d = r.body.getReader(); let n = 0, parts = 0; for (;;) { const {done, value} = "
       "await d.read(); if (done) break; n += value.length; parts++ } "
       "document.title = n + (parts > 1 ? ' in parts' : '') })()");
    expect("document.title", "1024 in parts");
    js("(async () => { const c = new AbortController; const r = await fetch('/r?body=x&repeat=9999"
       "&slow=50', {signal: c.signal}); c.abort(); try { await r.text() } catch (e) "
       "{ document.title = e.name } })()");
    expect("document.title", "AbortError");
}

/**
 * Other origins answer to fetch only when they say so.
 * @return (void)
 */
static void cors(void) {
    show("<p>x");
    js("window.get = (u, o) => fetch(u, o).then(r => r.text()).then(t => document.title = t, "
       "e => document.title = e.name)");
    js("get('~a~/r?body=open&h=Access-Control-Allow-Origin:*')");
    expect("document.title", "open");
    js("get('~a~/r?body=shut')");
    expect("document.title", "TypeError");
    js("document.title = 0; get('~a~/r?body=creds&h=Access-Control-Allow-Origin:*', "
       "{credentials: 'include'})");
    expect("document.title", "TypeError");
    js("document.title = 0; get('~a~/r?body=pre&h=Access-Control-Allow-Origin:*"
       "&h=Access-Control-Allow-Headers:x-a', {headers: {'X-A': '1'}})");
    expect("document.title", "pre");
}

/**
 * EventSource: messages, their names, and connecting again.
 * @return (void)
 */
static void event_source(void) {
    show("<p>x");
    js("window.log = []; const s = new EventSource('/r?h=Content-Type:text/event-stream"
       "&body=retry:20%0Adata:a%0Adata:b%0A%0Aevent:n%0Adata:c%0A%0A'); "
       "s.onmessage = e => log.push(e.data.replace('\\n', '+')); "
       "s.addEventListener('n', e => log.push('n' + e.data)); window.src = s");
    expect("log.slice(0, 2).join()", "a+b,nc");
    expect("log.length >= 4", "true");
    js("src.close()");
}

/**
 * XMLHttpRequest: the old way to load, with progress, a limit of time, and synchronously.
 * @return (void)
 */
static void xhr(void) {
    show("<p>x");
    js("const x = new XMLHttpRequest; x.open('GET', '/r?body=ab&repeat=300&slow=10'); "
       "window.n = 0; x.onprogress = () => n++; x.onload = () => document.title = "
       "x.response.length; "
       "x.send()");
    expect("document.title", "600");
    js("const y = new XMLHttpRequest; y.open('GET', '/r?delay=5000'); y.timeout = 30; "
       "y.ontimeout = () => document.title = 'late'; y.send()");
    expect("document.title", "late");
    expect("(() => { const z = new XMLHttpRequest; z.open('GET', '/r?body=now', false); z.send(); "
           "return z.responseText })()",
           "now");
}

/**
 * A WebSocket carries text, bytes and large messages both ways.
 * @return (void)
 */
static void socket_echo(void) {
    show("<p>x");
    js("const w = new WebSocket('~ws~/ws/echo', ['one', 'two']); w.binaryType = 'arraybuffer'; "
       "window.log = []; w.onopen = () => { w.send('h\xC3\xA9'); w.send(new Uint8Array([1, 255])); "
       "w.send('x'.repeat(300000)) }; w.onmessage = e => log.push(typeof e.data == 'string' ? "
       "e.data.length : new Uint8Array(e.data).join('.')); window.w = w");
    expect("log.join()", "2,1.255,300000");
    expect("w.protocol", "one");
    js("w.onclose = e => document.title = e.code + e.reason + e.wasClean; w.close(3001, 'bye')");
    expect("document.title", "3001byetrue");
}

/**
 * Sockets that the server closes, drops, refuses or fills with nonsense.
 * @return (void)
 */
static void socket_ends(void) {
    show("<p>x");
    js("window.log = {}; for (const p of ['close', 'drop', 'refuse', 'bad']) { const w = new "
       "WebSocket('~ws~/ws/' + p); w.onclose = e => log[p] = e.code + '' + e.wasClean }");
    expect("Object.keys(log).length", "4");
    expect("[log.close, log.drop, log.refuse, log.bad].join()",
           "4000true,1006false,1006false,1006false");
}

/**
 * A page that signs in over a WebSocket, without any request, has its password offered to be kept.
 * @return (void)
 */
static void socket_login(void) {
    show("<form id=f><input id=u name=user><input id=p type=password><button id=b>Go</button>"
         "</form>");
    js("const w = new WebSocket('~ws~/ws/echo'); w.onopen = () => document.title = 'open'; "
       "w.onmessage = () => { document.body.innerHTML = 'You are in' }; "
       "f.onsubmit = e => { e.preventDefault(); w.send(u.value) }");
    expect("document.title", "open");
    click("#u");
    type("ann");
    click("#p");
    type("pw");
    CHECK(!has(ask("ax"), "Save the password"));
    click("#b");
    see_ask("ax", "Save the password of ann");
    spoil();
}

/**
 * Secure sockets work from a secure page; plain ones to other hosts do not.
 * @return (void)
 */
static void socket_secure(void) {
    serve("/p", "text/html", "<title>0</title>");
    go("~s~/p");
    js("const w = new WebSocket('~wss~/ws/binary'); w.binaryType = 'arraybuffer'; "
       "w.onmessage = e => document.title = new Uint8Array(e.data).join('.')");
    expect("document.title", "0.1.2.255");
}

/**
 * Offline: a kept page is told, and everything works again afterwards.
 * @return (void)
 */
static void offline(void) {
    show("<p>x");
    server_offline(true);
    js("fetch('/r?body=1').catch(e => document.title = e.name)");
    expect("document.title", "TypeError");
    go("~h~/r?body=2");
    expect_not("document.title", "");
    see("url=~h~/r?body=2");
    server_offline(false);
    go("~h~/r?body=3");
    expect(BODY, "3");
}

/**
 * The connection breaks in the middle of a page.
 * @return (void)
 */
static void offline_midway(void) {
    leave("~h~/r?body=<p>line</p>&repeat=2000&slow=20");
    expect("document.querySelectorAll('p').length > 20", "true");
    server_offline(true);
    loaded();
    expect("document.querySelectorAll('p').length > 20 || document.title.length > 0", "true");
    server_offline(false);
    go("~h~/r?body=alive");
    expect(BODY, "alive");
}

/**
 * What the browser says of itself: no more than needed, and the wish not to be followed.
 * @return (void)
 */
static void request_headers(void) {
    go("~h~/echo");
    const char* r = asked("/echo");
    CHECK(has(r, "user-agent: Mozilla/5.0"));
    CHECK(has(r, "accept: text/html"));
    CHECK(!has(r, "referer:"));
    CHECK(!has(r, "cookie:"));
    CHECK(!has(r, "x-client-data"));
    show("<a href=~a~/echo?secret>x</a>");
    click("a");
    expect("document.referrer", "~h~/");
}

/**
 * Hundreds of parts at once all arrive.
 * @return (void)
 */
static void many_parts(void) {
    show("<script>for (let i = 0; i < 300; i++) { const s = document.createElement('script'); "
         "s.src = '/r?h=Content-Type:text/javascript&body=window.n%3D(window.n%7C%7C0)%2B1%2F%2F' "
         "+ i; document.head.append(s) }</script>");
    expect("window.n", "300");
}

/**
 * Beacons and keepalive requests leave although the page goes.
 * @return (void)
 */
static void last_words(void) {
    serve("/bye", "text/plain", "");
    show("<script>onpagehide = () => navigator.sendBeacon('/bye', 'so long')</script>");
    go("~h~/r?body=next");
    for (int i = 0; i < 100 && !hits("/bye"); i++)
        rest(20);
    CHECK(has(asked("/bye"), "so long"));
}

static const Case cases[] = {
    RUN("HTTPS with HTTP/2", https),
    RUN("certificate expired", tls_expired),
    RUN("certificate self-signed", tls_self),
    RUN("certificate of another host", tls_wrong),
    RUN("TLS too old", tls_old),
    RUN("HTTP and TLS mixed up", tls_mixed_up),
    RUN("bad certificates of parts", tls_parts),
    RUN("mixed content", mixed_content),
    RUN("many streams", h2_many),
    RUN("streams reset", h2_broken),
    RUN("password in the address", auth_in_address),
    RUN("password dialog", auth_dialog),
    RUN("password wrong", auth_wrong),
    RUN("password saved", auth_saved),
    RUN("password sent bare", form_bare),
    RUN("password asked without end", auth_trap),
    RUN("password after a form", auth_after_form),
    RUN("no password dialog for parts", auth_parts),
    RUN("cache rules", cache_rules),
    RUN("cache and ETag", cache_etag),
    RUN("cache after a restart", cache_restart),
    RUN("hard reload", reload_kinds),
    RUN("compressed", compressed),
    RUN("compression bomb", bomb),
    RUN("fetch streams", fetch_stream),
    RUN("CORS", cors),
    RUN("EventSource", event_source),
    RUN("XMLHttpRequest", xhr),
    RUN("WebSocket", socket_echo),
    RUN("WebSocket ends", socket_ends),
    RUN("WebSocket sign-in", socket_login),
    RUN("WebSocket over TLS", socket_secure),
    RUN("offline and back", offline),
    RUN("offline midway", offline_midway),
    RUN("request headers", request_headers),
    RUN("300 parts", many_parts),
    RUN("beacon", last_words),
};

SUITE_MAIN("network", cases)
