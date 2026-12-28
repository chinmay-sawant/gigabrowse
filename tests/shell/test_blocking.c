#include "../../src/shell/cosmetic.h"
#include "../../src/shell/permit.h"
#include "../../src/shell/procedure.h"
#include "../../src/shell/scriptlets.h"
#include "../../src/shell/standins.h"
#include "sandbox.h"
#include "ext_app.h"

#define A "a.localhost"

static const Route routes[] = {
    {"/secret", "text/html",
     "<!doctype html><title>s</title><body><button id=b onclick=\"history.pushState(0, '', "
     "'/secret-' + document.title); document.title += 1\">x</button><p class=card>Sponsored</p>",
     0, 0, NULL, 0},
    {"/suicide", "text/html",
     "<!doctype html><body><p class=card>Sponsored</p><button id=b "
     "onclick='frameElement.remove()'>x</button><script>if (location.search) new "
     "MutationObserver(() => frameElement.remove()).observe(document.body, {attributes: true, "
     "subtree: true})</script>",
     0, 0, NULL, 0},
    {"/marks", "text/html", "<!doctype html><title>m</title><body><p class=card id=c>Sponsored</p>",
     0, 0, NULL, 0},
    {"/worker.js", "text/javascript",
     "fetch('/tracker?w').then(r => r.text()).then(t => postMessage('got ' + t), () => "
     "postMessage('failed'))",
     0, 0, NULL, 0},
    {"/sw.js", "text/javascript",
     "onactivate = e => e.waitUntil(clients.claim()); onfetch = e => { if "
     "(e.request.url.includes('tracker')) e.respondWith(fetch(e.request.url).then(async r => new "
     "Response('sw ' + await r.text()))) }",
     0, 0, NULL, 0},
    {"/again", "text/html", "<!doctype html><title>again</title>", 0, 0,
     "Set-Cookie: seen=; path=/; max-age=0\r\n", 0},
    {"/p", "text/html", "<!doctype html><title>One</title><body><p>text</p>", 0, 0, NULL, 0},
    {"/strict", "text/html",
     "<!doctype html><title>s</title><body><script>document.title = 'ran'</script>", 0, 0, NULL, 0},
    {"/files", "text/html",
     "<!doctype html><title>f</title><body><img id=i src=/ad.gif><iframe id=f "
     "src=/ad.html></iframe>"
     "<script src=/tag/gpt.js></script><script>googletag.cmd.push(function() { document.title = "
     "googletag.defineSlot('/1/a', [1, 2], 'x').addService(googletag.pubads()).setTargeting('a', 1)"
     ".getSlotElementId() })</script>",
     0, 0, NULL, 0},
    {"/queue", "text/html",
     "<!doctype html><title>q</title><body><script>window.googletag = {cmd: [function() { "
     "document.title = 'ran ' + googletag.apiReady }]}</script><script async "
     "src=/tag/gpt.js></script>",
     0, 0, NULL, 0},
    {"/tag/gpt.js", "text/javascript", "document.title = 'the real one'", 0, 0, NULL, 0},
    {"/ima.js", "text/javascript", "document.title = 'the real one'", 0, 0, NULL, 0},
    {"/ga.js", "text/javascript", "document.title = 'the real one'", 0, 0, NULL, 0},
    {"/ad.html", "text/html", "<p id=ad>ad</p>", 0, 0, NULL, 0},
    {"/film", "text/html",
     "<!doctype html><title>film</title><body><script src=/ima.js></script><script>"
     "var ima = google.ima, box = new ima.AdDisplayContainer(document.body), l = new "
     "ima.AdsLoader(box);"
     "l.addEventListener(ima.AdsManagerLoadedEvent.Type.ADS_MANAGER_LOADED, () => document.title = "
     "'ads');"
     "l.addEventListener(ima.AdErrorEvent.Type.AD_ERROR, function(e) { document.title = 'film ' + "
     "e.getError().getErrorCode() + this.x + e.getUserRequestContext() }, false, {x: 'y'});"
     "box.initialize(); l.getSettings().setLocale('de'); var r = new ima.AdsRequest(); r.adTagUrl "
     "= '/v'; "
     "l.requestAds(r, 'ctx')</script>",
     0, 0, NULL, 0},
    {"/count", "text/html",
     "<!doctype html><title>c</title><body><script>window.ga = window.ga || function() { (ga.q = "
     "ga.q "
     "|| []).push(arguments) }; ga('create', 'U'); ga('send', 'event', {hitCallback: () => "
     "document.title = 'gone on'})</script><script async src=/ga.js></script>",
     0, 0, NULL, 0},
    {"/hop", "text/plain", "", 0, 302, "Location: /tracker\r\nAccess-Control-Allow-Origin: *\r\n",
     0},
    {"/tracker", "text/plain", "followed", 0, 0, NULL, 0},
    {"/win-hop", "text/html", "", 0, 302, "Location: /casino\r\n", 0},
    {"/casino", "text/html", "<title>casino</title>", 0, 0, NULL, 0},
    {"/fine", "text/html", "<title>fine</title>", 0, 0, NULL, 0},
    {"/feed", "text/html",
     "<!doctype html><title>feed</title><style>.promo i { opacity: .5 }</style><body>"
     "<div class=card id=c1><b>News</b><p>Nice weather</p></div>"
     "<div class=card id=c2><b>Sponsored</b><p>Buy this</p></div>"
     "<div class=wrap id=w><div><span class=tag>Ad</span></div></div>"
     "<div class=promo id=pr><i>x</i></div>"
     "<div class='box lock' id=bx data-ad=yes title=long-enough>text of some length</div>"
     "<a id=l1 href='/out?to=https%3A%2F%2Fshop.example%2Fx&s=1'>link</a>"
     "<iframe id=f src=/inner></iframe>",
     0, 0, NULL, 0},
    {"/inner", "text/html",
     "<body><p id=in class=framed>in a frame</p><script>document.title = "
     "window.flag</script>",
     0, 0, NULL, 0},
    {"/early", "text/html",
     "<!doctype html><title>e</title><script>var log = [];</script>"
     "<script>window.conf = {ads: {on: true, n: 3}}; log.push(conf.ads.on, conf.ads.n)</script>"
     "<script>log.push('before'); detector.run(); log.push('after')</script>"
     "<script>try { adblockTest = 1; log.push('wrote') } catch (e) { log.push(e.name) }</script>"
     "<script>/* marker */ log.push('inline'); document.createComment('x'); log.push('went "
     "on')</script>"
     "<script>log.push('evil words')</script>"
     "<script>document.createComment('y'); log.push('other')</script>"
     "<script>setTimeout(function() { log.push('nag') }, 5); setTimeout(function() { "
     "log.push('timer') }, 5); setTimeout(function() { log.push('count') }, 1000);"
     "addEventListener('click', function() { log.push('pop') }); addEventListener('click', "
     "function()"
     " { log.push('clicked') }); dispatchEvent(new Event('click'))</script>",
     0, 0, NULL, 0},
    {"/watch", "text/html",
     "<!doctype html><title>watch</title><body><div id=player></div><script>"
     "var ytInitialPlayerResponse = {videoDetails: {title: 'Cats'}, adPlacements: [1], playerAds: "
     "[2],"
     " adSlots: [3], streamingData: {formats: [1, 2]}};</script><script>"
     "var seen = []; function show(r) { seen.push([r.videoDetails.title, r.adPlacements ? 'ads' : "
     "'none', "
     "r.adSlots ? 'slots' : 'none', r.streamingData.formats.length].join()) }"
     "show(ytInitialPlayerResponse);"
     "fetch('/youtubei/v1/player?key=1', {method: 'POST', body: '{}'}).then(r => "
     "r.json()).then(show)"
     ".then(() => fetch('/youtubei/v1/next')).then(r => r.text()).then(t => { "
     "seen.push(t.includes('adPlacements') ? 'text' : 'clean'); var x = new XMLHttpRequest(); "
     "x.open('GET', '/youtubei/v1/player?xhr'); x.responseType = 'json'; x.onload = () => { "
     "show(x.response); document.title = seen.join(' / ') }; x.send() })</script>",
     0, 0, NULL, 0},
    {"/youtubei/v1/player", "application/json",
     "{\"videoDetails\":{\"title\":\"Dogs\"},\"adPlacements\":[{\"a\":1}],\"adSlots\":[1],"
     "\"streamingData\":{\"formats\":[1]}}",
     0, 0, NULL, 0},
    {"/youtubei/v1/next", "application/json",
     "{\"videoDetails\":{\"title\":\"Birds\"},\"adPlacements\":[{\"a\":1}]}", 0, 0, NULL, 0},
    {"/notice", "text/html",
     "<!doctype html><title>n</title><body class=locked><script>document.title = document.cookie + "
     "'|' + "
     "localStorage.getItem('consent')</script><script>setTimeout(() => { "
     "document.body.insertAdjacent"
     "HTML('beforeend', '<div id=cmp><button id=more>More</button></div>'); more.onclick = () => "
     "cmp.innerHTML = '<button id=no>Reject</button>' ; }, 60); document.addEventListener('click', "
     "e => "
     "{ if (e.target.id == 'no') { cmp.remove(); document.title = 'refused' } })</script>",
     0, 0, NULL, 0},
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
 * Tell whether the server saw a text in the head of a request since the last question.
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
 * Put rules in the place of the list that may use everything, and forget what the server saw.
 * @param text (const char*)
 * @return (void)
 */
static void rules(const char* text) {
    char path[700];
    int n;
    snprintf(path, sizeof path, "%s/filters", fx_profile);
    os_make_dir(path);
    snprintf(path, sizeof path, "%s/filters/ublock-filters.txt", fx_profile);
    CHECK(file_write(path, str_c(text)));
    lists_all(&n);
    CHECK(n == 1);
    block_rules_changed();
    pthread_mutex_lock(&seen.mu);
    seen.heads.n = 0;
    pthread_mutex_unlock(&seen.mu);
}

/**
 * Requests: what stands in, what goes, what is refused behind a redirect.
 * @return (void)
 */
static void test_requests(void) {
    rules("/tag/gpt.js$script,redirect=googletagservices_gpt.js\n/ad.gif$image,redirect=32x32.png\n"
          "/ad.html$frame,redirect=noopframe\n/ima.js$script,redirect=google-ima.js\n"
          "/ga.js$script,redirect=google-analytics_analytics.js\n/tracker$xhr\n");
    visit(A, "/files");
    EVAL("document.title", "x");
    EVAL("i.naturalWidth + '/' + i.complete", "32/true");
    EVAL("f.contentDocument ? 'open' : 'closed'", "closed");
    CHECK(!saw("/tag/gpt.js") && !saw("/ad.gif") && !saw("/ad.html"));
    CHECK(block_count(front(), NULL, NULL) == 3);
    visit(A, "/queue");
    EVAL("document.title", "ran true");
    visit(A, "/film");
    EVAL("document.title", "film 1009yctx");
    visit(A, "/count");
    EVAL("document.title", "gone on");
    EVAL("fetch('/hop').then(r => r.text()).then(t => document.title = t, () => document.title = "
         "'stopped'); 1",
         "1");
    EVAL("document.title", "stopped");
    CHECK(saw("/hop") && !saw("/tracker"));
    block_set_site(str_c(front()->url), false);
    visit(A, "/files");
    CHECK(saw("/tag/gpt.js") && saw("/ad.gif") && saw("/ad.html"));
    block_set_site(str_c(front()->url), true);
}

/**
 * Documents: parameters and policies.
 * @return (void)
 */
static void test_documents(void) {
    char url[200];
    rules("$removeparam=/^spy_/\n||a.localhost^$csp=script-src 'none',domain=a.localhost\n"
          "@@||a.localhost^*/p$csp\n");
    snprintf(url, sizeof url, "http://%s:%d/p?a=1&spy_id=77&b=2", A, srv_port);
    win_navigate(app.wins.p[0], str_c(url));
    EVAL("location.search", "?a=1&b=2");
    CHECK(!saw("spy_id"));
    EVAL("fetch('/fine?spy_x=1&k=1').then(r => document.title = r.url.split('?')[1]); 1", "1");
    EVAL("document.title", "k=1");
    visit(A, "/strict");
    EVAL("document.title", "s");
}

/**
 * Windows that a page opens for ads.
 * @return (void)
 */
static void test_popups(void) {
    rules("/casino$popup\n");
    visit(A, "/p");
    Str origin = page_origin(front()->page);
    permit_set(&app.prof, origin, &(Grant){.what = PERM_POPUPS, .state = PERM_ALLOW});
    const size_t before = app.wins.p[0]->tabs.n;
    EVAL("open('/casino') === null", "true");
    rest(30);
    CHECK(app.wins.p[0]->tabs.n == before && !saw("/casino"));
    EVAL("open('/win-hop'); 1", "1");
    rest(300);
    CHECK(app.wins.p[0]->tabs.n == before && saw("/win-hop") && !saw("/casino"));
    EVAL("open('/fine') === null", "false");
    rest(100);
    CHECK(app.wins.p[0]->tabs.n == before + 1 && saw("/fine"));
    win_command(app.wins.p[0], CMD_CLOSE_TAB);
    rest(30);
    visit(A, "/casino");
    EVAL("document.title", "casino");
}

#define SHOWN(id) "(getComputedStyle(document.getElementById('" id "')).display != 'none')"

/**
 * Elements that a selector alone does not find.
 * @return (void)
 */
static void test_elements(void) {
    rules("a.localhost##.card:has-text(/^Sponsored/)\na.localhost##.tag:has-text(Ad):upward(2)\n"
          "a.localhost##.promo:has(i:matches-css(opacity: 0.5))\n"
          "a.localhost##.box:style(color: rgb(1, 2, 3) !important)\n"
          "a.localhost##.box:matches-attr(\"/^data-/"
          "\"=\"yes\"):min-text-length(5):remove-class(lock)\n"
          "a.localhost##.never:remove()\na.localhost##.framed\n"
          "a.localhost##+js(set, flag, true)\na.localhost##+js(href-sanitizer, a, ?to)\n");
    visit(A, "/feed");
    EVAL(SHOWN("c2") " + '/' + " SHOWN("w") " + '/' + " SHOWN("pr"), "false/false/false");
    EVAL(SHOWN("c1") " + '/' + " SHOWN("bx"), "true/true");
    EVAL("getComputedStyle(bx).color + bx.className", "rgb(1, 2, 3)box");
    EVAL("l1.href", "https://shop.example/x");
    EVAL("f.contentDocument.title + f.contentWindow.getComputedStyle(f.contentDocument"
         ".getElementById('in')).display",
         "truenone");
    EVAL("document.body.insertAdjacentHTML('beforeend', '<div class=card id=c3><b></b>Sponsored too"
         "</div><p class=never id=nv>x</p>'); 1",
         "1");
    EVAL(SHOWN("c3") " + '/' + !!document.getElementById('nv')", "false/false");
    EVAL("c3.textContent = 'Not at all'; 1", "1");
    EVAL(SHOWN("c3"), "true");
    block_set_site(str_c(front()->url), false);
    visit(A, "/feed");
    EVAL(SHOWN("c2") " + '/' + " SHOWN("w"), "true/true");
    block_set_site(str_c(front()->url), true);
}

static const struct {
    const char *text, *want;
} procedures[] = {
    {".card:has-text(Sponsored)", "c2"},
    {".card:has-text(/news/i)", "c1"},
    {".card:has(b:has-text(News))", "c1"},
    {".card:not(:has-text(News))", "c2"},
    {".card:has(> b:has-text(News)) + .card", "c2"},
    {".tag:upward(.wrap)", "w"},
    {".tag:upward(1):upward(1)", "w"},
    {"#w:xpath(//div[@class='promo'])", "pr"},
    {":xpath(//div[@id='bx'])", "bx"},
    {".box:matches-path(/feed)", "bx"},
    {".box:matches-path(/^\\/other/)", ""},
    {":matches-path(feed) .box", "bx"},
    {".box:matches-attr(data-ad)", "bx"},
    {".box:matches-attr(title=\"/^long/\")", "bx"},
    {".box:min-text-length(1000)", ""},
    {".card:-abp-contains(Sponsored)", "c2"},
    {".card:-abp-has(p:-abp-contains(Buy))", "c2"},
    {".box:matches-css(display: block)", "bx"},
    {".box:watch-attr(id):has-text(some)", "bx"},
    {".card:has-text(a), .box", "?"},
    {".card:has-text()", "?"},
    {".card:upward(0)", "?"},
    {".card:others()", "?"},
    {".card:has-text(/(/)", "?"},
    {".card:has(", "?"},
    {".card:has-text(x):remove() b", "?"},
};

/**
 * Write the ids of what a procedure finds in the page in front.
 * @param text (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void found(Str text, Buf* out) {
    Procedure* x = procedure_new(text);
    Found f      = {0};
    out->n       = 0;
    if (!x) {
        buf_putc(out, '?');
        return;
    }
    CHECK(procedure_find(x, front()->page, &f));
    for (size_t i = 0; i < f.n; i++)
        buf_printf(out, "%s" STR_FMT, i ? " " : "", STR_ARG(el_get(f.p[i], A_id)));
    vec_free(&f);
    procedure_free(x);
}

/**
 * Procedures one by one, and then hundreds that are damaged.
 * @return (void)
 */
static void test_procedures(void) {
    Buf b = {0};
    rules("! none\n");
    visit(A, "/feed");
    for (size_t i = 0; i < ARRAY_LEN(procedures); i++) {
        found(str_c(procedures[i].text), &b);
        if (!str_eq(buf_str(&b), str_c(procedures[i].want)))
            fprintf(stderr, "%s\n", procedures[i].text);
        CHECK_STR(buf_str(&b), str_c(procedures[i].want));
    }
    static const char* const bits[]  = {":has(", ":not(", ":has-text(", "/",        ")",       "(",
                                        "[",     "\\",    "\"",         ":upward(", ":xpath(", ":",
                                        ",",     ">",     " ",          "'",        "*",       "|"};
    static const char* const calls[] = {
        "set, conf.a.b, {}",
        "json-prune, a.[].b *.c, d.{}.e",
        "acs, document.title, /x(a+)+/, y",
        "aeld, /./, `x`",
        "set-cookie, a, 1",
        "ra, class|id, .box, stay",
        "rmnt, #text, link",
        "href-sanitizer, a, ?to [x] text #",
        "trusted-click-element, '.card, #w >>> b', cookie:a",
        "aopr, a.b.c.d",
        "json-prune-xhr-response, a, b, propsToMatch, url:x method:GET",
        "nostif, '!x', 1"};
    char* env  = getenv("FUZZ");
    u32 seed   = 9;
    int rounds = env ? atoi(env) : 600;
    char text[200];
    for (int r = 0; r < rounds; r++) {
        const bool call  = r % 4 == 3;
        const char* from = call ? calls[r / 4 % (int)ARRAY_LEN(calls)]
                                : procedures[r % (int)ARRAY_LEN(procedures)].text;
        size_t n         = (size_t)snprintf(text, sizeof text, "%s", from);
        for (u32 k = 1 + r % 5; k--;) {
            seed             = seed * 1103515245u + 12345u;
            const size_t at  = (seed >> 9) % n;
            const char* bit  = bits[(seed >> 5) % ARRAY_LEN(bits)];
            const size_t len = MIN(strlen(bit), n - at);
            if (seed & 0x100000)
                memcpy(text + at, bit, len);
            else
                text[at] = (char)(seed >> 11 & 0xff ? seed >> 11 : 'x');
        }
        const Str s = str_n(text, n - (seed >> 7) % MIN(n, 4));
        if (!call)
            found(s, &b);
        else if (scriptlet_known(s, true))
            scriptlets_begin(front()->page, &s, 1);
        if (r % 50 == 0)
            rest(1);
    }
    page_eval(front()->page,
              S("JSON.parse('{\"a\":[{\"b\":{\"c\":1}}]}'); setTimeout(() => 1, 1); 1"), &b);
    scriptlets_again(front()->page);
    CHECK(rounds > 0);
    buf_free(&b);
}

/**
 * Scriptlets that watch what scripts of the page do.
 * @return (void)
 */
static void test_traps(void) {
    rules("a.localhost##+js(set, conf.ads.on, false)\na.localhost##+js(set, conf.ads.n, 0)\n"
          "a.localhost##+js(aopr, detector)\na.localhost##+js(aopw, adblockTest)\n"
          "a.localhost##+js(acs, document.createComment, marker)\n"
          "a.localhost##+js(rmnt, script, evil words)\na.localhost##+js(nostif, nag)\n"
          "a.localhost##+js(nano-stb, count, 1000, 0.02)\na.localhost##+js(aeld, click, 'pop')\n"
          "a.localhost##+js(nano-stb, both, 17000, 0.01)\n");
    visit(A, "/early");
    rest(300);
    EVAL("log.join()", "false,0,before,ReferenceError,inline,other,clicked,timer,count");
    EVAL("setTimeout(function both(a, b) { window.got = a + b }, 17000, 'x', 'y') > 0", "true");
    rest(600);
    EVAL("window.got", "xy");
}

/**
 * Pages with films: the ads are gone from the data, the rest is there.
 * @return (void)
 */
static void test_films(void) {
    rules("! none\n");
    visit(A, "/watch");
    EVAL("document.title", "Cats,ads,slots,2 / Dogs,ads,slots,1 / text / Dogs,ads,slots,1");
    rules("a.localhost##+js(set, ytInitialPlayerResponse.adPlacements, undefined)\n"
          "a.localhost##+js(set, ytInitialPlayerResponse.adSlots, undefined)\n"
          "a.localhost##+js(json-prune, adPlacements adSlots, videoDetails)\n"
          "a.localhost##+js(trusted-rpfr, '\"adPlacements\"', '\"no_ads\"', /next)\n"
          "a.localhost##+js(json-prune-xhr-response, adPlacements adSlots, , propsToMatch, "
          "/player\\?/)\n");
    visit(A, "/watch");
    EVAL("document.title", "Cats,none,none,2 / Dogs,none,none,1 / clean / Dogs,none,none,1");
    rules("a.localhost##+js(no-fetch-if, /next, emptyObj)\na.localhost##+js(no-xhr-if, method:GET "
          "url:player)\n"
          "a.localhost##+js(trusted-replace-xhr-response, x, y, nothing)\n");
    visit(A, "/watch");
    EVAL("seen.length", "3");
    CHECK(!saw("v1/next") && !saw("player?xhr") && saw("player?key"));
}

/**
 * Cookie notices: answered before they ask, or by their own buttons.
 * @return (void)
 */
static void test_notices(void) {
    rules("a.localhost##+js(set-cookie, gdpr, rejected)\na.localhost##+js(set-cookie, id, "
          "user-4711)\n"
          "a.localhost##+js(set-local-storage-item, consent, false)\na.localhost##+js(rc, locked, "
          "body)\n");
    visit(A, "/notice");
    EVAL("document.title", "gdpr=rejected|false");
    EVAL("document.body.className", "");
    rules("a.localhost##+js(cookie-remover, gdpr)\na.localhost##+js(trusted-click-element, '#more, "
          "#no', , 20)\n");
    visit(A, "/notice");
    EVAL("document.title", "refused");
    EVAL("document.cookie", "");
    rules("a.localhost##+js(trusted-click-element, '#more, #no', '!localStorage:consent')\n");
    visit(A, "/notice");
    rest(200);
    EVAL("!!document.getElementById('more')", "true");
}

/**
 * Nothing that comes from a list stays when its document goes, and pages may go at any moment.
 * @return (void)
 */
static void test_leaving(void) {
    rules("a.localhost##.card:has-text(x)\na.localhost##+js(trusted-click-element, #none)\n"
          "a.localhost##+js(nostif, zzz)\na.localhost##+js(json-prune, a)\n");
    for (int i = 0; i < 6; i++) {
        visit(A, i % 2 ? "/feed" : "/watch");
        EVAL("document.body.appendChild(document.createElement('iframe')).src = '/early'; 1", "1");
        rest(i * 3);
        EVAL("window.keep = document.querySelector('iframe').contentWindow.setTimeout; "
             "document.querySelector('iframe').remove(); keep(function() {}, 1) > 0; 1",
             "1");
    }
    page_go(front()->page, -1);
    rest(100);
    win_open(app.wins.p[0], S("about:blank"), true, -1);
    win_close_tab(app.wins.p[0], 0);
    rest(50);
}

/**
 * Frames that go away while rules are at work in them.
 * @return (void)
 */
static void test_frames_gone(void) {
    rules("a.localhost##.card:has-text(Sponsored)\n"
          "a.localhost##+js(trusted-click-element, #b)\na.localhost##+js(rc, nothing)\n");
    static const char* const paths[] = {"/suicide", "/suicide?watch"};
    for (size_t i = 0; i < ARRAY_LEN(paths); i++) {
        char js[160];
        visit(A, "/p");
        snprintf(js, sizeof js,
                 "document.body.appendChild(document.createElement('iframe')).src = '%s'; 1",
                 paths[i]);
        EVAL(js, "1");
        rest(400);
        EVAL("document.querySelectorAll('iframe').length", "0");
    }
}

/**
 * The attribute that marks what a procedure finds must not tell one site what another has seen.
 * @return (void)
 */
static void test_marks(void) {
    static const char names[] = "document.getElementById('c').getAttributeNames().sort().join()";
    Buf one = {0}, two = {0};
    rules("##.none\na.localhost,b.localhost##.card:has-text(Sponsored)\n");
    for (int i = 0; i < 2; i++) {
        visit(i ? "b.localhost" : A, "/marks");
        EVAL("getComputedStyle(document.getElementById('c')).display", "none");
        page_eval(front()->page, str_c(names), i ? &two : &one);
    }
    CHECK(one.n > 9 && two.n > 9 && !str_eq(buf_str(&one), buf_str(&two)));
    buf_free(&one);
    buf_free(&two);
}

/**
 * Rules that aim at what the scriptlets need themselves: the page may break, the browser goes on.
 * @return (void)
 */
static void test_hostile(void) {
    static const char* const aims[] = {
        "acs, document, marker",
        "acs, document.currentScript, marker",
        "aopr, document.currentScript",
        "set, JSON.parse, noopFunc",
        "set, Object.getOwnPropertyDescriptor, throwFunc",
        "aopr, Promise",
        "set, EventTarget.prototype.addEventListener, noopFunc",
        "nostif, /(a+)+$/",
        "prevent-fetch, *",
        "set, __proto__.then, noopFunc",
        "aopw, window.window.window.window",
        "trusted-click-element, 'body, html, script, iframe'",
        "ra, src|href|id, *",
        "rmnt, #text, /./",
    };
    Buf all = {0};
    for (size_t i = 0; i <= ARRAY_LEN(aims); i++) {
        Buf one = {0};
        if (i < ARRAY_LEN(aims))
            buf_printf(&one, "a.localhost##+js(%s)\na.localhost##+js(json-prune, a.[].b)\n",
                       aims[i]);
        buf_puts(&all, buf_str(&one));
        buf_putc(&one, 0);
        rules(i < ARRAY_LEN(aims) ? one.p : (buf_putc(&all, 0), all.p));
        visit(A, i % 2 ? "/early" : "/watch");
        rest(150);
        buf_free(&one);
    }
    buf_free(&all);
    rules("! none\n");
    visit(A, "/p");
    EVAL("document.title", "One");
}

/**
 * What the lists do in a private window is done as one: nothing of it comes to the profile.
 * @return (void)
 */
static void test_private(void) {
    char url[100];
    rules("a.localhost##.card:has-text(Sponsored)\na.localhost##+js(trusted-click-element, "
          "'#b, #b, #b, #b, #b, #b, #b, #b')\n");
    const size_t known = app.prof.hist.n;
    snprintf(url, sizeof url, "http://%s:%d/secret", A, srv_port);
    private_window(str_c(url));
    app_enter(app_private());
    const Tab* t  = front();
    const f64 end = now_ms() + 6000;
    while (now_ms() < end && !str_eq(str_c(t->title), S("s11111111"))) {
        apps_pump(4);
        os_sleep(1);
    }
    CHECK_STR(str_c(t->title), S("s11111111"));
    CHECK(str_ends(str_c(t->url), S("/secret-s1111111")));
    while (app_private() && app.wins.n)
        win_command(vec_last(&app.wins), CMD_CLOSE_WINDOW);
    for (int i = 0; i < 100 && app_private(); i++)
        apps_pump(1);
    CHECK(!app_private() && app_now == app_home());
    CHECK(app.prof.hist.n == known);
}

/**
 * What cannot get a file in place of an answer is refused, and workers follow the rules too.
 * @return (void)
 */
static void test_quiet_requests(void) {
    rules("/tracker$redirect=nooptext\n");
    visit(A, "/p");
    EVAL("navigator.sendBeacon('/tracker?beacon', 'x')", "false");
    EVAL("var l = document.createElement('a'); l.href = '#'; l.ping = '/tracker?ping'; "
         "document.body.append(l); l.click(); 1",
         "1");
    EVAL("new Worker('/worker.js').onmessage = e => { window.told = e.data }; 1", "1");
    EVAL("window.told", "got ");
    EVAL("navigator.serviceWorker.register('/sw.js'); "
         "navigator.serviceWorker.oncontrollerchange = () => fetch('/tracker?sw').then(r => "
         "r.text()).then(t => { window.served = t }); 1",
         "1");
    EVAL("window.served", "sw ");
    EVAL("navigator.serviceWorker.getRegistration().then(r => r.unregister()).then(() => { "
         "window.over = 1 }); 1",
         "1");
    EVAL("window.over", "1");
    rest(50);
    CHECK(saw("/sw.js") && !saw("/tracker"));
}

/**
 * A notice that is answered by loading the page again, on a site that forgets the answer.
 * @return (void)
 */
static void test_reload(void) {
    rules("a.localhost##+js(set-cookie-reload, seen, 1)\n");
    visit(A, "/again");
    rest(500);
    pthread_mutex_lock(&seen.mu);
    int n    = 0;
    Str left = buf_str(&seen.heads);
    for (ptrdiff_t at; (at = str_find(left, S("GET /again"))) >= 0; n++)
        left = str_sub(left, (size_t)at + 1, left.n);
    pthread_mutex_unlock(&seen.mu);
    CHECK(n == 2);
    rest(20);
}

/**
 * Load a page some times and return what that costs.
 * @return (f64) ms of the processor for each
 */
static f64 page_cost(void) {
    const f64 from = cpu_ms();
    for (int i = 0; i < 10; i++) {
        win_navigate(app.wins.p[0], S("about:blank"));
        rest(5);
        visit(A, "/feed");
    }
    return (cpu_ms() - from) / 10;
}

/**
 * Say what 100,000 rules cost: once, and for each page.
 * @return (void)
 */
static void cost(void) {
    Buf b = {0};
    rules("! none\n");
    const f64 plain = page_cost();
    for (int i = 0; i < 100000; i++)
        if (i % 20 < 13)
            buf_printf(&b, "||x%x.com^%s\n", i * 7919, i % 3 ? "" : "$third-party");
        else if (i % 20 < 15)
            buf_printf(&b, "/ads%x/*/track%x.$script,domain=s%x.com\n", i, i, i);
        else if (i % 20 < 19)
            buf_printf(&b, "##.ad-%x\n", i * 31);
        else
            buf_printf(&b, "s%d.com##.x:has-text(%d)\ns%d.com##+js(set, a%d, 1)\n", i, i, i, i);
    buf_puts(&b,
             S("a.localhost##.card:has-text(/^Sponsored/)\na.localhost##+js(json-prune, a.b)\n"));
    buf_putc(&b, 0);
    f64 t = cpu_ms();
    rules(b.p);
    const f64 read = cpu_ms() - t;
    visit(A, "/feed");
    printf("100,000 rules: %.0f ms to read, a page costs %.1f ms with them and %.1f without\n",
           read, page_cost(), plain);
    buf_free(&b);
}

/**
 * The same with pages in processes of their own, which only have the rules that they are given.
 * @param self (const char*) the path of this program
 * @return (void)
 */
static void test_apart(const char* self) {
    char path[700];
    snprintf(path, sizeof path, "%s", self);
    char* end = strstr(path, "tests/");
    CHECK(end != NULL);
    if (!end)
        return;
    snprintf(end, sizeof path - (size_t)(end - path), "browser-child");
    sandbox_set_program(path);
    browser_use_processes(app.b, true);
    rules("! none\n");
    visit(A, "/p");
    CHECK(page_process(front()->page) != 0);
    EVAL("document.cookie = 'seen=; path=/; max-age=0'", "seen=; path=/; max-age=0");
    test_requests();
    test_documents();
    test_elements();
    test_traps();
    test_films();
    test_notices();
    test_leaving();
    test_frames_gone();
    test_marks();
    test_reload();
    test_hostile();
    CHECK(page_process(front()->page) != 0);
}

/**
 * Run all checks.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    UNUSED(argc);
    srv_seen = see;
    fx_start(routes);
    test_requests();
    test_documents();
    test_popups();
    test_elements();
    test_traps();
    test_films();
    test_notices();
    test_procedures();
    cost();
    test_leaving();
    test_frames_gone();
    test_marks();
    test_quiet_requests();
    test_reload();
    test_hostile();
    test_private();
    test_apart(argv[0]);
    fx_end();
    buf_free(&seen.heads);
    TEST_DONE();
}
