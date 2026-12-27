#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define SITE "http://site.t.example:~port~"
#define FAR "http://far.t.example:~port~"
#define BIG 4800000

static int lines, made;

/**
 * Start the browser with the proxy named on the command line, and begin to count.
 * @param scheme (const char*)
 * @param env (const char*) or NULL
 * @return (void)
 */
static void behind(const char* scheme, const char* env) {
    proxy_does(PROXY_CARRIES);
    browser_quit();
    browser_start((Start){.option = text("--proxy-server=%s://localhost:%d", scheme, proxy_port()),
                          .env    = env});
    lines = server_lines();
    made  = proxy_made();
}

/**
 * Check that all connections to the server were made by the proxy.
 * @param least (int) that many there were
 * @return (void)
 */
static void check_all_through(int least) {
    const int to = server_lines() - lines, by = proxy_made() - made;
    if (to != by || to < least)
        fail("%d connections have come to the server, the proxy made %d", to, by);
}

/**
 * Load a page with all kinds of things in it, from its own site and another one.
 * @param scheme (const char*)
 * @return (void)
 */
static void everything(const char* scheme) {
    behind(scheme, NULL);
    serve("/s.css", "text/css", "p { color: rgb(1, 2, 3) }");
    serve("/s.js", "text/javascript", "window.script = 1");
    serve("/w.js", "text/javascript",
          "fetch('/r?body=worker').then(r => r.text()).then(t => postMessage(t))");
    serve("/frame", "text/html", "<script>parent.postMessage('frame', '*')</script>");
    serve("/all", "text/html",
          "<title>x</title><link rel=preconnect href=" FAR "><link rel=stylesheet href=" FAR
          "/s.css><script src=" FAR "/s.js></script><p>text</p><script>window.got = {};"
          "onmessage = e => got[e.data] = 1;"
          "new Worker('/w.js').onmessage = e => got[e.data] = 1;"
          "fetch('/r?body=fetched').then(r => r.text()).then(t => got[t] = 1);"
          "navigator.sendBeacon('/beacon', 'b');"
          "const s = new WebSocket('ws://sock.t.example:~port~/ws/echo');"
          "s.onopen = () => s.send('echo'); s.onmessage = e => got[e.data] = 1;"
          "</script><iframe src=" FAR "/frame></iframe>");
    go(SITE "/all");
    expect("Object.keys(got).sort().join()", "echo,fetched,frame,worker");
    expect("window.script + getComputedStyle(document.querySelector('p')).color", "1rgb(1, 2, 3)");
    check_all_through(3);
}

/**
 * The same through a proxy of HTTP.
 * @return (void)
 */
static void by_http(void) { everything("http"); }

/**
 * And of SOCKS.
 * @return (void)
 */
static void by_socks(void) { everything("socks5"); }

/**
 * HTTPS, with HTTP/2 through the tunnel.
 * @return (void)
 */
static void encrypted(void) {
    behind("http", NULL);
    serve("/s", "text/html", "safe");
    go(text("https://site.t.example:%s/s", strrchr(text("~s~"), ':') + 1));
    expect("document.body.innerText.trim()", "safe");
    see("security=1");
    expect("performance.getEntriesByType('navigation')[0].nextHopProtocol", "h2");
    CHECK(has(proxy_asked_for(), "site.t.example:"));
    check_all_through(1);
}

/**
 * Serve a large file, from where and as far as it is asked for.
 * @param x (Exchange*)
 * @return (void)
 */
static void large(Exchange* x) {
    const Str range = headers_get(&x->in, S("range"));
    int from = 0, to = BIG - 1;
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\nETag: \"v1\"\r\n"
                         "Accept-Ranges: bytes\r\n"));
    if (str_starts(range, S("bytes="))) {
        const char* dash = memchr(range.p, '-', range.n);
        from             = atoi(range.p + 6);
        to        = dash && dash + 1 < range.p + range.n ? MIN(atoi(dash + 1), BIG - 1) : BIG - 1;
        x->status = 206;
        buf_printf(&x->head, "Content-Range: bytes %d-%d/%d\r\n", from, to, BIG);
    }
    x->slow = 1;
    for (int i = from; i <= to; i++)
        buf_putc(&x->out, (char)(i * 7 % 251));
}

/**
 * A download in several parts at once.
 * @return (void)
 */
static void download(void) {
    behind("socks5", NULL);
    serve_with("/large", large);
    leave(SITE "/large");
    see(text(" state=%d ", DL_DONE));
    Buf b = {0};
    file_read(text("~dir~/home/Downloads/large"), &b);
    CHECK(b.n == BIG);
    for (size_t i = 0; i < b.n; i++)
        if (b.p[i] != (char)(i * 7 % 251))
            fail("byte %zu is wrong", i);
    buf_free(&b);
    CHECK(hits("/large") > 1);
    check_all_through(2);
}

/**
 * A proxy that is gone or says nothing: a page says so, and the server hears of nobody.
 * @return (void)
 */
static void gone(void) {
    browser_quit();
    browser_start((Start){
        .option = text("--proxy-server=http://localhost:%s", strrchr(text("~closed~"), ':') + 1)});
    lines = server_lines();
    made  = proxy_made();
    go(SITE "/r?body=no");
    expect("document.title", "The proxy does not answer");
    go(text("https://site.t.example:%s/s", strrchr(text("~s~"), ':') + 1));
    expect("document.title", "The proxy does not answer");
    check_all_through(0);
    CHECK(server_lines() == lines);
    go("~h~/r?body=<title>here</title>");
    expect("document.title", "here");
}

/**
 * The user chooses one in the settings: it holds from then on, for private windows and after a
 * restart too, and one that is none is not taken.
 * @return (void)
 */
static void chosen(void) {
    proxy_does(PROXY_CARRIES);
    browser_quit();
    browser_start((Start){0});
    go("about:settings#proxy");
    js("document.querySelector('#proxy + .set a:last-child').click()");
    expect("document.querySelector('[name=proxyurl]').value", "");
    js("(f => { f.value = 'http://a/b'; f.form.requestSubmit() })"
       "(document.querySelector('[name=proxyurl]'))");
    expect("document.body.innerText.includes('No proxy can be at this address')", "true");
    js(text("(f => { f.value = 'socks5://127.0.0.1:%d'; f.form.requestSubmit() })"
            "(document.querySelector('[name=proxyurl]'))",
            proxy_port()));
    expect("document.body.innerText.includes('Everything that the browser loads goes through')",
           "true");
    lines = server_lines();
    made  = proxy_made();
    go(SITE "/r?body=<title>one</title>");
    expect("document.title", "one");
    command(CMD_NEW_PRIVATE);
    see("private\n");
    go(FAR "/r?body=<title>two</title>");
    expect("document.title", "two");
    check_all_through(2);
    command(CMD_CLOSE_WINDOW);
    browser_quit();
    browser_start((Start){0});
    go(SITE "/r?body=<title>three</title>");
    expect("document.title", "three");
    check_all_through(3);
    spoil();
}

/**
 * A proxy that wants a login: the user is asked, again after a wrong one, and the one that has
 * worked is offered to be saved.
 * @return (void)
 */
static void login(void) {
    behind("http", NULL);
    proxy_does(PROXY_WANTS_NAME);
    leave(SITE "/r?body=<title>in</title>");
    see("ask login");
    ask("field me");
    ask("field wrong");
    answer("login", "Your connections go through this proxy", "Log In");
    ask("field me");
    ask("field a b:c");
    answer("login", "It did not take the last ones", "Log In");
    expect("document.title", "in");
    answer("confirm", "It is kept with your other passwords", "OK");
    check_all_through(1);
    go(text("https://site.t.example:%s/r?body=<title>safe</title>", strrchr(text("~s~"), ':') + 1));
    expect("document.title", "safe");
    check_all_through(2);
    proxy_does(PROXY_CARRIES);
    spoil();
}

/**
 * Cancel leaves the page that says why.
 * @return (void)
 */
static void login_not(void) {
    behind("http", NULL);
    proxy_does(PROXY_WANTS_NAME);
    leave(SITE "/r?body=<title>in</title>");
    answer("login", "Your connections go through this proxy", "Cancel");
    expect("document.title", "The proxy asks for a password");
    check_all_through(0);
    proxy_does(PROXY_CARRIES);
}

/**
 * A login from the environment, for runs that nobody watches.
 * @return (void)
 */
static void login_env(void) {
    behind("socks5", "BROWSER_PROXY_LOGIN=me:a b:c");
    proxy_does(PROXY_WANTS_NAME);
    go(FAR "/r?body=<title>by itself</title>");
    expect("document.title", "by itself");
    check_all_through(1);
    proxy_does(PROXY_CARRIES);
}

static const Case cases[] = {
    RUN("everything by http", by_http),
    RUN("everything by socks", by_socks),
    RUN("https and http/2", encrypted),
    RUN("a download in parts", download),
    RUN("a proxy that is gone", gone),
    RUN("chosen in the settings", chosen),
    RUN("a login", login),
    RUN("no login", login_not),
    RUN("a login from the environment", login_env),
};

SUITE_MAIN("proxy", cases)
