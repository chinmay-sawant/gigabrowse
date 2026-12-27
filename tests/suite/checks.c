#include <stdatomic.h>
#include "../../src/shell/shell.h"
#include "kit/kit.h"

typedef enum Way { BY_ANSWER, BY_SCRIPT, BY_FRAME, BY_REDIRECT, WAYS } Way;

typedef enum End { QUIT, KILL, SLEEP, SLEEP_AND_QUIT, ENDS } End;

static atomic_int shown;
static atomic_int strangers;
static Way way;
static const char* attributes;
static char home[64], service[64];

/**
 * Answer /site: the page for those who have passed, else the check.
 * @param x (Exchange*) on the server's thread, as below
 * @return (void)
 */
static void site(Exchange* x) {
    if (str_find(headers_get(&x->in, S("cookie")), S("clear=1")) >= 0) {
        answer_text(x, "text/html", "<title>content</title><body style='height:9000px'>in");
        return;
    }
    atomic_fetch_add(&shown, 1);
    x->status = 403;
    if (way == BY_REDIRECT) {
        x->status = 302;
        buf_printf(&x->head, "Location: %s/verify\r\n", service);
        return;
    }
    if (way == BY_FRAME)
        answer_text(x, "text/html",
                    "<title>check</title><body><script>onmessage = e => { f.submit() }</script>"
                    "<form id=f method=post action=/pass?to=1></form>"
                    "<iframe style='width:300px;height:100px' src='%s/widget'></iframe>",
                    service);
    else if (way == BY_SCRIPT)
        answer_text(x, "text/html",
                    "<title>check</title><script>document.cookie = 'clear=1; path=/; "
                    "max-age=1800; secure'; location.reload()</script>");
    else
        answer_text(x, "text/html",
                    "<title>check</title><script>fetch('/pass', {method: 'POST'})"
                    ".then(() => location.reload())</script>");
}

/**
 * Answer /pass: the cookie, and the way back when the page was sent here.
 * @param x (Exchange*)
 * @return (void)
 */
static void pass(Exchange* x) {
    buf_printf(&x->head, "Set-Cookie: clear=1; Path=/; Max-Age=1800; %s\r\n", attributes);
    if (*param(x, "to")) {
        x->status = 303;
        buf_puts(&x->head, S("Location: /site\r\n"));
    }
}

/**
 * Answer /widget: the frame of the service, which knows its visitors by a cookie of its own.
 * @param x (Exchange*)
 * @return (void)
 */
static void widget(Exchange* x) {
    if (str_find(headers_get(&x->in, S("cookie")), S("known=1")) < 0)
        atomic_fetch_add(&strangers, 1);
    buf_puts(&x->head, S("Set-Cookie: known=1; Path=/; Max-Age=1800; Secure; HttpOnly; "
                         "SameSite=None; Partitioned\r\n"));
    answer_text(x, "text/html", "<body><script>parent.postMessage('token', '*')</script>");
}

/**
 * Answer /verify: a page of the service that the user is sent through.
 * @param x (Exchange*)
 * @return (void)
 */
static void verify(Exchange* x) {
    buf_puts(&x->head, S("Set-Cookie: track=1; Path=/; Max-Age=1800; Secure\r\n"));
    answer_text(x, "text/html",
                "<title>service</title><script>location.replace('%s/pass?to=1')</script>", home);
}

/**
 * Serve all of it for a case.
 * @param w (Way)
 * @param attrs (const char*) of the cookie
 * @return (void)
 */
static void open_site(Way w, const char* attrs) {
    way        = w;
    attributes = attrs;
    snprintf(home, sizeof home, "%s", text("~sb~"));
    snprintf(service, sizeof service, "%s", text("~s~"));
    serve_with("/site", site);
    serve_with("/pass", pass);
    serve_with("/widget", widget);
    serve_with("/verify", verify);
    atomic_store(&shown, 0);
    atomic_store(&strangers, 0);
}

/**
 * Follow a link from another site and get through the check, touching nothing.
 * @return (void)
 */
static void arrive(void) {
    go("~sa~/r?body=%3Ctitle%3Efrom%3C/title%3E%3Ca id=l href='~sb~/site'%3Ego%3C/a%3E");
    click("#l");
    see("title=\"content\"");
    loaded();
}

/**
 * Let something happen to the browser and come back to the page.
 * @param e (End)
 * @return (void)
 */
static void come_back(End e) {
    if (e >= SLEEP) {
        ask("open ~sa~/r?body=<title>other</title>");
        loaded();
        rest(500);
        command(CMD_SLEEP_OTHERS);
        see(" asleep=1 ");
    }
    if (e != SLEEP) {
        if (e == KILL) {
            rest(3500);
            tell("wheel 500 400 0 -200");
            rest(6000);
            browser_kill();
        } else
            browser_quit();
        browser_start((Start){0});
    }
    if (e >= SLEEP)
        ask("cmd %d", CMD_PREV_TAB);
    see("title=\"content\"");
    loaded();
    go("~sb~/site");
}

/**
 * Pass the check in each way, and come back after each thing that may happen.
 * @return (void)
 */
static void ways(void) {
    static const char* const names[] = {"answer", "script", "frame", "redirect"};
    static const char* const after[] = {"quit", "kill", "sleep", "sleep and quit"};
    Buf bad                          = {0};
    spoil();
    for (int e = 0; e < ENDS; e++)
        for (int w = 0; w < WAYS; w++) {
            if (e >= SLEEP && w == BY_FRAME)
                continue;
            fresh();
            open_site((Way)w, "Secure; HttpOnly; SameSite=None; Partitioned");
            arrive();
            const int first = atomic_load(&shown);
            come_back((End)e);
            if (first != 1 || atomic_load(&shown) != 1 ||
                atomic_load(&strangers) != (w == BY_FRAME))
                buf_printf(&bad, "%s/%s: %d then %d; ", names[w], after[e], first,
                           atomic_load(&shown));
        }
    if (bad.n)
        fail(STR_FMT, STR_ARG(buf_str(&bad)));
}

/**
 * One click, and then a crash: what the site gave is there.
 * @return (void)
 */
static void clicked(void) {
    spoil();
    fresh();
    open_site(BY_ANSWER, "Secure; HttpOnly");
    arrive();
    rest(1000);
    tell("click 600 400");
    rest(6000);
    browser_kill();
    browser_start((Start){0});
    see("title=\"content\"");
    CHECK(atomic_load(&shown) == 1);
}

/**
 * A cookie for the same site only is there when the page of the check loads itself anew, also after
 * a link from elsewhere, and when it sends a form.
 * @return (void)
 */
static void strict(void) {
    for (int w = 0; w < BY_REDIRECT; w++) {
        fresh();
        open_site((Way)w, "Secure; HttpOnly; SameSite=Strict");
        arrive();
        if (atomic_load(&shown) != 1)
            fail("way %d: shown %d times", w, atomic_load(&shown));
    }
}

#define SELF                                                                                       \
    "[navigator.userAgent, navigator.languages.join(), navigator.hardwareConcurrency, "            \
    "navigator.deviceMemory, navigator.platform, JSON.stringify(navigator.userAgentData), "        \
    "Intl.DateTimeFormat().resolvedOptions().timeZone].join('|')"

/**
 * Return the value of a header in what /echo shows.
 * @param echoed (const char*)
 * @param name (const char*) with the colon and the space
 * @return (const char*)
 */
static const char* header(const char* echoed, const char* name) {
    const char* at = strstr(echoed, text("\n%s", name));
    return at ? text("%.*s", (int)strcspn(at + 1 + strlen(name), "\n"), at + 1 + strlen(name)) : "";
}

/**
 * Pages, workers of all kinds and what they ask for say the same of the browser, over HTTP/1.1 and
 * HTTP/2, in a frame, and when the site is opened anew after its process has ended.
 * @return (void)
 */
static void one_browser(void) {
    static const char* const names[] = {"user-agent: ", "sec-ch-ua: ", "sec-ch-ua-platform: ",
                                        "accept-language: ", "accept-encoding: "};
    char first[2000]                 = "";
    serve("/say.js", "text/javascript",
          "const say = async p => p.postMessage([" SELF ", await (await fetch('/echo?w')).text()]);"
          " onconnect = e => say(e.ports[0]); onmessage = e => say(e.ports[0] || self)");
    serve("/in", "text/html", "<script>parent.postMessage([" SELF ", ''], '*')</script>");
    for (int round = 0; round < 3; round++) {
        go(round == 1 ? "~b~/r?body=x" : "~sb~/r?body=x");
        const char* own = text("%s", js(SELF));
        if (!round)
            snprintf(first, sizeof first, "%s", own);
        if (strcmp(first, own))
            fail("round %d: %s, before: %s", round, own, first);
        js("window.said = {}; const take = n => e => { said[n] = e.data }; "
           "onmessage = take('frame'); const f = document.createElement('iframe'); f.src = '/in'; "
           "document.body.append(f); fetch('/echo?p').then(r => r.text()).then(t => "
           "take('page')({data: ['', t]})); const w = new Worker('/say.js'); "
           "w.onmessage = take('worker'); w.postMessage(1); const s = new SharedWorker('/say.js'); "
           "s.port.onmessage = take('shared'); const c = new MessageChannel(); "
           "c.port1.onmessage = take('service'); navigator.serviceWorker.register('/say.js').then("
           "r => (r.installing || r.active).postMessage(1, [c.port2])); 1");
        expect("Object.keys(said).sort().join()", "frame,page,service,shared,worker");
        expect("Object.keys(said).filter(k => said[k][0] && said[k][0] != " SELF ").join()", "");
        const char* page = text("%s", js("said.page[1]"));
        for (size_t i = 0; i < ARRAY_LEN(names); i++) {
            CHECK(*header(page, names[i]));
            for (int k = 0; k < 3; k++) {
                static const char* const kinds[] = {"worker", "shared", "service"};
                const char* got = header(js(text("said.%s[1]", kinds[k])), names[i]);
                if (strcmp(got, header(page, names[i])))
                    fail("%s of a %s: %s", names[i], kinds[k], got);
            }
        }
        go("~sa~/r?body=y");
    }
}

/**
 * An icon that a site does not have is asked for once, not with each of its pages.
 * @return (void)
 */
static void no_icon(void) {
    spoil();
    fresh();
    for (int i = 0; i < 4; i++)
        go(text("~sb~/r?body=%d", i));
    rest(300);
    if (hits("/favicon.ico") != 1)
        fail("asked for %d times", hits("/favicon.ico"));
}

/**
 * Answer /barred: a page of those who have passed, else a check by the script of a service.
 * @param x (Exchange*)
 * @return (void)
 */
static void barred_site(Exchange* x) {
    if (str_find(headers_get(&x->in, S("cookie")), S("clear=1")) >= 0) {
        answer_text(x, "text/html", "<title>content</title>in");
        return;
    }
    x->status = 403;
    answer_text(x, "text/html", "<title>check</title><script src='%s/perimeterx/px.js'></script>",
                service);
}

/**
 * A filter list that names the service of a check as a tracker, as EasyPrivacy does, keeps the user
 * out. The card of the site says so, and with blocking off for that site the check is passed.
 * @return (void)
 */
static void barred(void) {
    static const char rules[] = "[Adblock Plus 2.0]\n! Title: Private\n/perimeterx/px.\n";
    spoil();
    fresh();
    browser_quit();
    host_make_dir(text("~dir~/profile/filters"));
    CHECK(file_write(text("~dir~/profile/filters/private.txt"), str_c(rules)));
    browser_start((Start){0});
    snprintf(service, sizeof service, "%s", text("~s~"));
    serve_with("/barred", barred_site);
    serve("/perimeterx/px.js", "text/javascript",
          "document.cookie = 'clear=1; path=/; max-age=1800; secure'; location.reload()");
    go("~sb~/barred");
    rest(1000);
    CHECK(hits("/perimeterx/px.js") == 0 && hits("/barred") == 1);
    command(CMD_SITE);
    see_ask("ax", "Your lists may block the check of this site");
    command(CMD_SITE);
    command(CMD_BLOCK_SITE);
    see("title=\"content\"");
    loaded();
    CHECK(hits("/perimeterx/px.js") == 1);
    command(CMD_SITE);
    CHECK(!has(ask("ax"), "Your lists may block"));
}

static const Case cases[] = {
    RUN("passed is passed", ways), RUN("a click and a crash", clicked),
    RUN("strict cookies", strict), RUN("one browser", one_browser),
    RUN("no icon", no_icon),       RUN("a check that lists refuse", barred),
};

SUITE_MAIN("checks", cases)
