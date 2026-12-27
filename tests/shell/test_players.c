#include "../../src/shell/cosmetic.h"
#include "../../src/shell/edits.h"
#include "ext_app.h"
#include "../media/make.h"
#include "../media/standin.h"

#define SITE "a.localhost"
#define EMBED "b.localhost"

#define FILM(title)                                                                                \
    "\"videoDetails\":{\"title\":\"" title                                                         \
    "\",\"shortDescription\":\"a \\\"adSlots\\\":[1] \\u0026 "                                     \
    "\xf0\x9f\x98\xba\"},\"streamingData\":{\"formats\":[{\"itag\":18,\"url\":\"/v.mp4\"}],"       \
    "\"expiresInSeconds\":\"21540\"}"
#define ADS                                                                                        \
    "\"adPlacements\":[{\"adPlacementRenderer\":{\"config\":{\"kind\":\"AD_PLACEMENT_KIND_"        \
    "START\"},"                                                                                    \
    "\"renderer\":{\"text\":\"]}\\\"\"}}}],\"adBreakHeartbeatParams\":\"Q0FB\","
#define MORE_ADS                                                                                   \
    ",\"playerAds\":[{\"playerLegacyDesktopWatchAdsRenderer\":{}}],\"adSlots\":[{"                 \
    "\"adSlotRenderer\":"                                                                          \
    "{\"slot\":[1,2]}}]"
#define ANSWER(title) "{" ADS FILM(title) MORE_ADS "}"
#define CLEAN(title) "{" FILM(title) "}"
#define SHORT(id, ad)                                                                              \
    "{\"command\":{\"reelWatchEndpoint\":{\"videoId\":\"" id "\",\"adClientParams\":{\"isAd\":" ad \
    "}}}}"

#define PLAYER                                                                                     \
    "<!doctype html><meta charset=utf-8><title>p</title><body><video id=v muted width=320 "        \
    "height=180></video><script>var log = [];"                                                     \
    "function play(r) { const ads = ['adPlacements', 'adSlots', 'playerAds', "                     \
    "'adBreakHeartbeatParams'].filter(n => n in r); log.push(r.videoDetails.title + ' ' + "        \
    "(ads.length ? 'ads ' + ads.length : 'film')); if (!ads.length) { v.src = "                    \
    "r.streamingData.formats[0].url; v.play() } document.title = log.join() }"                     \
    "</script>"

static const Route routes[] = {
    {"/watch", "text/html",
     PLAYER "<script nonce=x>var ytInitialPlayerResponse = " ANSWER(
         "One") ";var meta = document.createElement('meta');</script><script>var ytInitialData = "
                "{\"contents\":{\"adSlots\":[1]}};play(ytInitialPlayerResponse)</script>"
                "<ytd-player-legacy-desktop-watch-ads-renderer "
                "id=c4></ytd-player-legacy-desktop-watch-ads-renderer><ytd-ad-slot-renderer "
                "id=c1>card</ytd-ad-slot-renderer>"
                "<ytd-rich-item-renderer id=c2><div id=content><ytd-ad-slot-renderer>ad"
                "</ytd-ad-slot-renderer></div></ytd-rich-item-renderer>"
                "<ytd-rich-item-renderer id=c3><div id=content>film</div></ytd-rich-item-renderer>",
     0, 0, NULL, 700},
    {"/empty", "text/html", PLAYER, 0, 0, NULL, 0},
    {"/embed/x", "text/html",
     PLAYER "<script>window['ytInitialPlayerResponse'] = " ANSWER(
         "Zero") ";play(ytInitialPlayerResponse)</script>",
     0, 0, NULL, 0},
    {"/outside", "text/html", "<!doctype html><title>o</title><iframe id=f></iframe>", 0, 0, NULL,
     0},
    {"/youtubei/v1/player", "application/json", ANSWER("Two"), 0, 0, NULL, 30},
    {"/youtubei/v1/get_watch", "application/json",
     "[{\"playerResponse\":" ANSWER("Three") "},{\"watchNextResponse\":{\"n\":1}}]", 0, 0, NULL, 0},
    {"/playlist", "application/json", "{\"playerResponse\":" ANSWER("Four") "}", 0, 0, NULL, 0},
    {"/youtubei/v1/reel/reel_watch_sequence", "application/json",
     "{\"entries\":[" SHORT("a", "true") "," SHORT("b", "false") "," SHORT("c", "true") "," SHORT(
         "d", "false") "]}",
     0, 0, NULL, 0},
    {"/youtubei/v1/broken", "application/json", "{\"adSlots\":[{\"a\":", 0, 0, NULL, 0},
    {"/other", "application/json", ANSWER("Other"), 0, 0, NULL, 0},
    {"/sw.js", "text/javascript",
     "onactivate = e => e.waitUntil(clients.claim()); onfetch = e => { if "
     "(e.request.url.includes('youtubei')) e.respondWith(fetch(e.request)) }",
     0, 0, NULL, 0},
    {"/v.mp4", "video/mp4", "@binary", 0, 0, NULL, 0},
    {0}};

/**
 * Put a file with rules in the place of the list that may use everything.
 * @param text (Str)
 * @return (void)
 */
static void rules(Str text) {
    char path[700];
    int n;
    snprintf(path, sizeof path, "%s/filters", fx_profile);
    os_make_dir(path);
    snprintf(path, sizeof path, "%s/filters/ublock-filters.txt", fx_profile);
    CHECK(file_write(path, text));
    lists_all(&n);
    CHECK(n == 1);
    block_rules_changed();
}

/**
 * Write the rules that come with the browser with names of this machine in place of YouTube's.
 * @param out (Buf*)
 * @return (void)
 */
static void rules_here(Buf* out) {
    static const struct {
        Str is, here;
    } names[] = {{S("youtube.com"), S(SITE)}, {S("youtube-nocookie.com"), S(EMBED)}};

    Str s = str_c(block_players);
    while (s.n) {
        size_t took = 0;
        for (size_t i = 0; i < ARRAY_LEN(names) && !took; i++)
            if (str_starts(s, names[i].is)) {
                took = names[i].is.n;
                buf_puts(out, names[i].here);
                if (took < s.n && s.p[took] == '/')
                    buf_printf(out, ":%d", srv_port);
            }
        if (!took)
            buf_putc(out, s.p[took++]);
        s = str_sub(s, took, s.n);
    }
}

/**
 * Rule callback: count.
 * @param ud (void*) int
 * @param s (Str)
 * @return (void)
 */
static void count(void* ud, Str s) {
    UNUSED(s);
    ++*(int*)ud;
}

/**
 * Without any list the rules are there, for the sites they are for and no others.
 * @return (void)
 */
static void test_built_in(void) {
    static const struct {
        const char *page, *url, *dest;
        bool wants;
    } all[] = {
        {"https://www.youtube.com/", "https://www.youtube.com/youtubei/v1/player?key=1", "", true},
        {"https://www.youtube.com/", "https://www.youtube.com/youtubei/v1/get_watch", "", true},
        {"https://m.youtube.com/", "https://m.youtube.com/youtubei/v1/reel/reel_watch_sequence", "",
         true},
        {"https://www.youtube.com/watch?v=x", "https://www.youtube.com/watch?v=x", "document",
         true},
        {"https://news.example/", "https://www.youtube.com/embed/x", "iframe", true},
        {"https://news.example/", "https://www.youtube-nocookie.com/youtubei/v1/player", "", true},
        {"https://www.youtube.com/", "https://www.youtube.com/s/player/base.js", "script", false},
        {"https://www.youtube.com/", "https://r1.googlevideo.com/videoplayback?x", "", false},
        {"https://news.example/", "https://news.example/youtubei/v1/player", "", false},
        {"https://notyoutube.com/", "https://notyoutube.com/watch?v=x", "document", false},
    };

    int hidden = 0, calls = 0;
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        NetSieve s = edits_for(str_c(all[i].page), str_c(all[i].url), str_c(all[i].dest));
        CHECK((s.put != NULL) == all[i].wants);
        if (s.free)
            s.free(s.ud);
    }
    lists_each(S("https://www.youtube.com/"), HIDE_PLAIN, count, &hidden);
    lists_each(S("https://www.youtube.com/"), HIDE_SCRIPT, count, &calls);
    CHECK(hidden >= 5 && calls == 1);
    hidden = calls = 0;
    lists_each(S("https://news.example/"), HIDE_PLAIN, count, &hidden);
    lists_each(S("https://news.example/"), HIDE_SCRIPT, count, &calls);
    CHECK(!hidden && !calls);
    Buf b = {0};
    rules_here(&b);
    Filters* f = filters_new();
    size_t n   = 0;
    for (size_t i = 0; i < b.n; i++)
        n += b.p[i] == '\n';
    CHECK(filters_add(f, buf_str(&b)) == n);
    filters_build(f);
    filters_free(f);
    buf_free(&b);
}

#define SHOWN(id) "(getComputedStyle(document.getElementById('" id "')).display != 'none')"
#define PLAYS "v.currentTime > 0.05 && !v.error"

/**
 * The first load: the data in the page, the cards, and the film.
 * @return (void)
 */
static void test_first_load(void) {
    visit(SITE, "/watch");
    EVAL("document.title", "One film");
    EVAL(PLAYS, "true");
    EVAL("JSON.stringify(ytInitialPlayerResponse) == JSON.stringify(" CLEAN("One") ")", "true");
    EVAL("document.scripts[1].text.startsWith('var ytInitialPlayerResponse = {\"videoDetails\"')",
         "true");
    EVAL("ytInitialData.contents.adSlots.length", "1");
    EVAL(SHOWN("c4") " + '/' + " SHOWN("c1") " + '/' + " SHOWN("c2") " + '/' + " SHOWN("c3"),
         "false/false/false/true");
}

/**
 * Moves inside the site: fetch, XMLHttpRequest of each kind, and the bytes of what is left.
 * @return (void)
 */
static void test_moves(void) {
    visit(SITE, "/empty");
    EVAL("fetch('/youtubei/v1/player?k=1', {method: 'POST', body: '{}'}).then(r => { window.len = "
         "r.headers.get('content-length'); return r.json() }).then(play); 1",
         "1");
    EVAL("document.title", "Two film");
    EVAL("window.len", "null");
    EVAL(PLAYS, "true");
    EVAL("fetch('/youtubei/v1/player').then(r => r.text()).then(t => { window.text = t }); 1", "1");
    EVAL("window.text", CLEAN("Two"));
    EVAL("fetch('/youtubei/v1/get_watch').then(r => r.text()).then(t => { window.text = t }); 1",
         "1");
    EVAL("window.text",
         "[{\"playerResponse\":" CLEAN("Three") "},{\"watchNextResponse\":{\"n\":1}}]");
    EVAL("fetch('/playlist?list=1').then(r => r.json()).then(r => play(r.playerResponse)); 1", "1");
    EVAL("document.title", "Two film,Four film");
    EVAL("var x = new XMLHttpRequest(); x.open('POST', '/youtubei/v1/player'); x.responseType = "
         "'json'; x.onload = () => { window.got = JSON.stringify(x.response) }; x.send('{}'); 1",
         "1");
    EVAL("window.got == JSON.stringify(" CLEAN("Two") ")", "true");
    EVAL("var y = new XMLHttpRequest(); y.open('GET', '/youtubei/v1/player', false); y.send(); "
         "y.responseText",
         CLEAN("Two"));
    EVAL("fetch('/youtubei/v1/player').then(async r => { const all = r.body.getReader(); let n = "
         "0; for (let p; !(p = await all.read()).done;) n += p.value.length; window.n = n }); 1",
         "1");
    char want[20];
    snprintf(want, sizeof want, "%zu", sizeof CLEAN("Two") - 1);
    EVAL("window.n", want);
    EVAL("fetch('/youtubei/v1/broken').then(r => r.text()).then(t => { window.text = t }); 1", "1");
    EVAL("window.text", "{\"adSlots\":[{\"a\":");
    EVAL("fetch('/other').then(r => r.text()).then(t => { window.text = t }); 1", "1");
    EVAL("window.text", ANSWER("Other"));
}

/**
 * Quick use: requests given up at any moment, frames that go away while their answer comes, the
 * same page again before it was there.
 * @return (void)
 */
static void test_haste(void) {
    visit(SITE, "/empty");
    EVAL("var ok = 0, off = 0; Promise.all(Array.from({length: 60}, (_, i) => { const c = new "
         "AbortController; if (i % 3) setTimeout(() => c.abort(), i); return "
         "fetch('/youtubei/v1/player?' + i, {signal: c.signal}).then(r => r.text()).then(t => { ok "
         "+= t.startsWith('{\"videoDetails\"') && !t.includes('adPlacements') }, () => { off++ "
         "}) })).then(() => { window.all = ok + off; window.whole = ok >= 20 }); 1",
         "1");
    EVAL("window.all + ' ' + window.whole", "60 true");
    EVAL("for (let i = 0; i < 12; i++) { const f = document.createElement('iframe'); f.src = "
         "'/watch?' + i; document.body.append(f); setTimeout(() => f.remove(), i * 15) }; 1",
         "1");
    rest(400);
    EVAL("document.querySelectorAll('iframe').length", "0");
    for (int i = 0; i < 4; i++) {
        char url[100];
        snprintf(url, sizeof url, "http://" SITE ":%d/watch", srv_port);
        win_navigate(app.wins.p[0], str_c(url));
        rest(i * 7);
    }
    visit(SITE, "/watch");
    EVAL("document.title", "One film");
}

/**
 * The list of short films has no entries that are ads.
 * @return (void)
 */
static void test_shorts(void) {
    visit(SITE, "/empty");
    EVAL("fetch('/youtubei/v1/reel/reel_watch_sequence').then(r => r.json()).then(r => { "
         "window.ids = r.entries.map(e => e.command.reelWatchEndpoint.videoId).join() }); 1",
         "1");
    EVAL("window.ids", "b,d");
}

/**
 * A player in a page of another site.
 * @return (void)
 */
static void test_embed(void) {
    char js[200];
    visit("news.localhost", "/outside");
    snprintf(js, sizeof js, "f.src = 'http://" EMBED ":%d/embed/x'; 1", srv_port);
    EVAL(js, "1");
    rest(300);
    Page* frame = page_frame(front()->page, 0);
    CHECK(frame != NULL);
    if (!frame)
        return;
    eval_at(frame, "fetch('/youtubei/v1/player').then(r => r.json()).then(play); typeof play",
            "function", __LINE__);
    eval_at(frame, "log.join()", "Zero film,Two film", __LINE__);
}

/**
 * Answers that come by way of a service worker of the site.
 * @return (void)
 */
static void test_worker(void) {
    visit(SITE, "/empty");
    EVAL("navigator.serviceWorker.register('/sw.js'); navigator.serviceWorker.oncontrollerchange = "
         "() => fetch('/youtubei/v1/player').then(r => r.json()).then(play); 1",
         "1");
    EVAL("document.title", "Two film");
    EVAL("navigator.serviceWorker.getRegistration().then(r => r.unregister()).then(() => { "
         "window.over = 1 }); 1",
         "1");
    EVAL("window.over", "1");
}

/**
 * The wait in place of an ad is short; other waits are what they were.
 * @return (void)
 */
static void test_wait(void) {
    visit(SITE, "/empty");
    EVAL("var t0 = performance.now(); new Promise(r => setTimeout(r, 17000)).then(() => { "
         "window.waited = performance.now() - t0 }); setTimeout(() => { window.early = 1 }, "
         "16000); 1",
         "1");
    EVAL("window.waited > 100 && window.waited < 3000", "true");
    EVAL("window.early", "undefined");
}

/**
 * Off for the site, all comes as the server sent it; and on again.
 * @return (void)
 */
static void test_switch(void) {
    visit(SITE, "/watch");
    block_set_site(str_c(front()->url), false);
    visit(SITE, "/watch");
    EVAL("document.title", "One ads 4");
    EVAL(SHOWN("c1"), "true");
    EVAL("fetch('/youtubei/v1/player').then(r => { window.len = r.headers.get('content-length'); "
         "return r.text() }).then(t => { window.text = t }); 1",
         "1");
    EVAL("window.text", ANSWER("Two"));
    block_set_site(str_c(front()->url), true);
    visit(SITE, "/watch");
    EVAL("document.title", "One film");
}

/**
 * A private window has the rules too.
 * @return (void)
 */
static void test_private(void) {
    char url[100];
    snprintf(url, sizeof url, "http://" SITE ":%d/watch", srv_port);
    private_window(str_c(url));
    app_enter(app_private());
    EVAL("document.title", "One film");
    EVAL(SHOWN("c1"), "false");
    while (app_private() && app.wins.n)
        win_command(vec_last(&app.wins), CMD_CLOSE_WINDOW);
    for (int i = 0; i < 100 && app_private(); i++)
        apps_pump(1);
    CHECK(!app_private() && app_now == app_home());
}

/**
 * Replacements of a list, alone and after a cut; an exception takes the cut back.
 * @return (void)
 */
static void test_replace(void) {
    rules(S("||a.localhost^$xhr,replace=/\"title\":\"(\\w+)\"/\"title\":\"$1\\, too\"/\n"
            "||a.localhost^*/player$xhr,cut=adPlacements|adBreakHeartbeatParams|adSlots\n"
            "||a.localhost^*/other$xhr,replace=/\"ad(\\w+)\":/\"no$1\":/\n"
            "||a.localhost^*/playlist$xhr,replace=/\"ad(\\w+)\":/\"no$1\":/g\n"));
    visit(SITE, "/empty");
    EVAL("fetch('/youtubei/v1/player').then(r => r.json()).then(play); 1", "1");
    EVAL("document.title", "Two, too ads 1");
    EVAL("fetch('/other').then(r => r.text()).then(t => { window.text = t.match(/\"no\\w+/g) + ''"
         " }); 1",
         "1");
    EVAL("window.text", "\"noPlacements");
    EVAL("fetch('/playlist').then(r => r.text()).then(t => { window.text = t.match(/\"no\\w+/g) + "
         "'' }); 1",
         "1");
    EVAL("window.text", "\"noPlacements,\"noPlacementRenderer,\"noBreakHeartbeatParams,\"noSlots,"
                        "\"noSlotRenderer");
    rules(S("||a.localhost^$xhr,cut=adPlacements|adBreakHeartbeatParams|adSlots|playerAds\n"
            "@@||a.localhost^*/player$xhr,cut\n"));
    visit(SITE, "/empty");
    EVAL("fetch('/youtubei/v1/player').then(r => r.json()).then(play); 1", "1");
    EVAL("document.title", "Two ads 4");
}

/**
 * Run all checks.
 * @return (int)
 */
int main(void) {
    Buf film = {0}, here = {0};
    media_set_platform(&fake);
    media_set_silent(true);
    make_file(&film, MAKE_MP4, 50);
    srv_binary = buf_str(&film);
    fx_start(routes);
    test_built_in();
    rules_here(&here);
    rules(buf_str(&here));
    test_first_load();
    test_moves();
    test_haste();
    test_shorts();
    test_embed();
    test_worker();
    test_wait();
    test_switch();
    test_private();
    test_replace();
    fx_end();
    buf_free(&film);
    buf_free(&here);
    TEST_DONE();
}
