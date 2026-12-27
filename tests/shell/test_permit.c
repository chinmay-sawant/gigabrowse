#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/window_priv.h"
#include "../../src/shell/pages_priv.h"
#include "../scratch.h"
#include "../test.h"
#include "livemedia.h"
#include <math.h>
#include <unistd.h>

#define MAPS "https://maps.example/"
#define SITE S("https://maps.example")

/**
 * Let what is due happen and lay the window out.
 * @param w (Win*)
 * @return (void)
 */
static void rest(Win* w) {
    usleep(30000);
    app_pump(1);
    win_frame(w, now_ms());
    app_pump(1);
    chrome_layout(w);
}

/**
 * Press a control of the question, some time after it came up.
 * @param w (Win*)
 * @param item (int) PermitItem
 * @return (void)
 */
static void press(Win* w, int item) {
    chrome_layout(w);
    w->permit.since -= 1000;
    permit_press(w, item);
    app_pump(1);
    chrome_layout(w);
}

/**
 * Have the page of a tab ask for something.
 * @param t (Tab*)
 * @param what (u32) bits of Permission
 * @param clicked (bool)
 * @return (u32) the ticket, or 0 when nobody is asked
 */
static u32 ask(Tab* t, u32 what, bool clicked) {
    static u32 tickets;
    PageAsk a = {.ticket = ++tickets, .what = what, .origin = SITE, .clicked = clicked};
    bool yes;
    PG(yes = fake_host(t->page)->ask(t, &a));
    chrome_layout(t->win);
    return yes ? a.ticket : 0;
}

/**
 * Return what a page of a tab is told about a permission.
 * @param t (Tab*)
 * @param what (Permission)
 * @return (PermState)
 */
static PermState told(Tab* t, Permission what) {
    return fake_host(t->page)->permission(t, SITE, what);
}

/**
 * Check how answers are kept, and that a damaged file or one of a newer version does no harm.
 * @param dir (const char*)
 * @return (void)
 */
static void store(const char* dir) {
    Profile p;
    CHECK(profile_open(&p, dir, NULL));
    CHECK(permit_state(&p, 0, SITE, PERM_CAMERA) == PERM_ASK);
    CHECK(permit_state(&p, 0, SITE, PERM_SOUND) == PERM_ALLOW);
    permit_set(&p, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_ALLOW});
    permit_set(&p, SITE, &(Grant){.what = PERM_LOCATION, .state = PERM_ALLOW, .exact = true});
    permit_set(&p, SITE, &(Grant){.what = PERM_NOTIFY, .state = PERM_BLOCK, .session = true});
    permit_set(&p, ALL_SITES, &(Grant){.what = PERM_CLIPBOARD, .state = PERM_BLOCK});
    CHECK(permit_state(&p, 0, S("https://other.example"), PERM_CLIPBOARD) == PERM_BLOCK);
    CHECK(permit_state(&p, 0, S("http://maps.example"), PERM_CAMERA) == PERM_ASK);
    CHECK(permit_state(&p, 0, SITE, PERM_NOTIFY) == PERM_BLOCK);
    profile_close(&p);
    CHECK(profile_open(&p, dir, NULL));
    CHECK(permit_state(&p, 0, SITE, PERM_CAMERA) == PERM_ALLOW);
    const Grant* exact = permit_find(&p, 0, SITE, PERM_LOCATION);
    CHECK(exact && exact->exact && exact->when > 1e12);
    CHECK(permit_state(&p, 0, SITE, PERM_NOTIFY) == PERM_ASK);
    profile_write(&p, "permissions",
                  S("https://a.example\tcamera\tallow\t5\nhttps://a.example\tsmell\tallow\t5\n\n"
                    "\t\t\t\nx\n\x01\xff\tcamera\tperhaps\nhttps://a.example\tcamera\tblock\t6\n"
                    "https://a.example\tsound\tblock\t-1e999\tlater\tmore"));
    profile_close(&p);
    CHECK(profile_open(&p, dir, NULL));
    CHECK(permit_state(&p, 0, S("https://a.example"), PERM_CAMERA) == PERM_ALLOW);
    CHECK(permit_state(&p, 0, S("https://a.example"), PERM_SOUND) == PERM_BLOCK);
    permit_set(&p, S("https://a.example"), &(Grant){.what = PERM_CAMERA, .state = PERM_ASK});
    Buf b = {0};
    CHECK(profile_read(&p, "permissions", &b));
    CHECK(str_find(buf_str(&b), S("https://a.example\tsmell\tallow\t5\n")) >= 0);
    CHECK(str_find(buf_str(&b), S("camera\tallow")) < 0);
    buf_free(&b);
    permit_forget_all(&p);
    CHECK(permit_state(&p, 0, S("https://a.example"), PERM_SOUND) == PERM_ALLOW);
    profile_close(&p);
}

/**
 * Check the question: one at a time, not answered by a click that was on its way, and for how long
 * the answers hold.
 * @param w (Win*)
 * @return (void)
 */
static void question(Win* w) {
    Tab* t   = win_open(w, S(MAPS), true, -1);
    Tab* two = NULL;
    rest(w);
    CHECK(rect_empty(w->g.permit) && rect_empty(w->g.permit_icon));
    u32 a = ask(t, PERM_BIT(PERM_CAMERA) | PERM_BIT(PERM_MICROPHONE), true);
    u32 b = ask(t, PERM_BIT(PERM_LOCATION), false), c = ask(t, PERM_BIT(PERM_CAMERA), false);
    CHECK(a && b && c && w->permit.on && w->permit.ticket == a);
    CHECK(!rect_empty(w->g.permit) && !rect_empty(w->g.permit_icon) && w->focus != FOCUS_CHROME);
    CHECK(rect_empty(w->g.permit_item[PERMIT_EXACT]));
    Rect yes = w->g.permit_item[PERMIT_ALLOW];
    HitId at = chrome_hit(w, yes.x + 5, yes.y + 5);
    CHECK(at.kind == H_PERMIT && at.i == PERMIT_ALLOW);
    permit_press(w, PERMIT_ALLOW);
    CHECK(!fake_permits.answers);
    w->permit.since -= 1000;
    pressed_at = w->permit.since + 100;
    permit_press(w, PERMIT_ALLOW);
    CHECK(!fake_permits.answers);
    pressed_at = 0;
    press(w, PERMIT_ALLOW);
    CHECK(fake_permits.answers == 2 && fake_permits.ticket == c);
    CHECK(fake_permits.granted == PERM_BIT(PERM_CAMERA));
    CHECK(told(t, PERM_CAMERA) == PERM_ALLOW && fake_permits.changes);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_CAMERA) == PERM_ASK);
    CHECK(w->permit.ticket == b && !rect_empty(w->g.permit_item[PERMIT_EXACT]));
    two = win_open(w, S(MAPS), true, -1);
    rest(w);
    CHECK(rect_empty(w->g.permit) && told(two, PERM_CAMERA) == PERM_ASK);
    win_select(w, tabs_find(w, t));
    rest(w);
    CHECK(w->permit.on && w->permit.ticket == b);
    press(w, PERMIT_SESSION);
    press(w, PERMIT_BLOCK);
    CHECK(fake_permits.ticket == b && !fake_permits.granted);
    CHECK(told(two, PERM_LOCATION) == PERM_BLOCK && !w->permit.on);
    a = ask(t, PERM_BIT(PERM_CLIPBOARD), false);
    press(w, PERMIT_CLOSE);
    CHECK(fake_permits.ticket == a && told(t, PERM_CLIPBOARD) == PERM_ASK);
    CHECK(!ask(t, PERM_BIT(PERM_CLIPBOARD), false));
    CHECK(!ask(t, PERM_BIT(PERM_CLIPBOARD), true));
    fake_permits.activation = now_ms() + 1;
    a                       = ask(t, PERM_BIT(PERM_CLIPBOARD), true);
    CHECK(a);
    PG(fake_host(t->page)->ask_over(t, a));
    chrome_layout(w);
    CHECK(!w->permit.on);
    win_navigate(w, S("https://other.example/"));
    rest(w);
    CHECK(permit_now(t, PERM_CAMERA) == PERM_ASK);
    CHECK(!ask(t, PERM_BIT(PERM_CAMERA), true));
    win_close_tab(w, tabs_find(w, two));
    permit_forget_all(&app.prof);
}

/**
 * Check that one press closes all that a page asks about the same thing, and that no answer goes to
 * another site than the card named.
 * @param w (Win*)
 * @return (void)
 */
static void piles(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    fake_permits.activation = 0;
    for (int i = 0; i < 5; i++)
        CHECK(ask(t, PERM_BIT(i % 2 ? PERM_CAMERA : PERM_MICROPHONE), false));
    CHECK(ask(t, PERM_BIT(PERM_CAMERA) | PERM_BIT(PERM_MICROPHONE), false));
    CHECK(ask(t, PERM_BIT(PERM_LOCATION), false));
    int n = fake_permits.answers;
    press(w, PERMIT_CLOSE);
    CHECK(fake_permits.answers == n + 3 && w->permit.what == PERM_BIT(PERM_CAMERA));
    press(w, PERMIT_CLOSE);
    CHECK(fake_permits.answers == n + 5);
    press(w, PERMIT_CLOSE);
    press(w, PERMIT_CLOSE);
    CHECK(fake_permits.answers == n + 7 && !w->permit.on);
    for (int i = 0; i < 3; i++)
        permit_download(t, S(MAPS "file"), S(""), SITE, S(""));
    t->typed = false;
    for (int i = 0; i < 3; i++)
        permit_download(t, S(MAPS "file"), S(""), SITE, S(""));
    chrome_layout(w);
    CHECK(w->permit.on && w->permit.what == PERM_BIT(PERM_DOWNLOADS));
    win_navigate(w, S("https://other.example/"));
    press(w, PERMIT_ALLOW);
    CHECK(!w->permit.on && permit_now(t, PERM_DOWNLOADS) == PERM_ASK);
    CHECK(!t->permits->downloads.n);
    permit_answer(t, &(Answer){.what = PERM_BIT(PERM_CAMERA), .yes = true, .span = FOR_ALWAYS});
    CHECK(permit_now(t, PERM_CAMERA) == PERM_ASK);
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Check that a newer word on about:permissions counts in tabs with an answer for this visit, and
 * what "Remove All" leaves.
 * @param w (Win*)
 * @return (void)
 */
static void newer_word(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    ask(t, PERM_BIT(PERM_CAMERA), false);
    press(w, PERMIT_ALLOW);
    CHECK(told(t, PERM_CAMERA) == PERM_ALLOW);
    PG(fake_host(t->page)->capture(t, PERM_BIT(PERM_CAMERA)));
    rest(w);
    fake_permits.stops = 0;
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_BLOCK});
    CHECK(told(t, PERM_CAMERA) == PERM_BLOCK);
    rest(w);
    CHECK(fake_permits.stops == 1);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_ALLOW});
    rest(w);
    CHECK(fake_permits.stops == 1);
    permit_set(&app.prof, ALL_SITES, &(Grant){.what = PERM_LOCATION, .state = PERM_BLOCK});
    permit_forget_all(&app.prof);
    CHECK(told(t, PERM_CAMERA) == PERM_ASK && told(t, PERM_LOCATION) == PERM_BLOCK);
    rest(w);
    CHECK(fake_permits.stops == 2);
    permit_set(&app.prof, ALL_SITES, &(Grant){.what = PERM_LOCATION, .state = PERM_ASK});
    PG(fake_host(t->page)->capture(t, 0));
    CHECK(fake_host(t->page)->attended(t));
    win_set_key(w, false);
    CHECK(!fake_host(t->page)->attended(t));
    win_set_key(w, true);
    Tab* front = win_open(w, S("https://other.example/"), true, -1);
    rest(w);
    CHECK(!fake_host(t->page)->attended(t) && fake_host(front->page)->attended(front));
    win_close_tab(w, tabs_find(w, front));
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Check that push messages are allowed only by a question that names the service: that about
 * notifications does, and one of their own comes where the user had said yes before.
 * @param w (Win*)
 * @return (void)
 */
static void push_messages(Win* w) {
    static const u32 both = PERM_BIT(PERM_NOTIFY) | PERM_BIT(PERM_PUSH);
    Tab* t                = win_open(w, S(MAPS), true, -1);
    Buf b                 = {0};
    rest(w);
    CHECK(ask(t, both, true));
    rest(w);
    permit_name(w, PERMIT_CARD, &b);
    CHECK(w->permit.on && str_find(buf_str(&b), S(PUSH_NAME " stays open")) > 0);
    CHECK(str_find_ch(buf_str(&b), '\n') < 0);
    press(w, PERMIT_BLOCK);
    CHECK(told(t, PERM_NOTIFY) == PERM_BLOCK && told(t, PERM_PUSH) == PERM_ASK && !w->permit.on);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_NOTIFY, .state = PERM_ALLOW});
    rest(w);
    CHECK(told(t, PERM_PUSH) == PERM_ASK);
    CHECK(!ask(t, PERM_BIT(PERM_PUSH), false) && !w->permit.on);
    CHECK(permit_quiet(t) == PERM_BIT(PERM_PUSH));
    CHECK(ask(t, PERM_BIT(PERM_PUSH), true));
    rest(w);
    b.n = 0;
    permit_name(w, PERMIT_CARD, &b);
    CHECK(w->permit.on && str_find(buf_str(&b), S(PUSH_NAME " stays open")) > 0);
    press(w, PERMIT_ALLOW);
    CHECK(told(t, PERM_PUSH) == PERM_ALLOW && !permit_quiet(t));
    permit_forget_all(&app.prof);
    CHECK(ask(t, PERM_BIT(PERM_NOTIFY), true));
    rest(w);
    press(w, PERMIT_ALLOW);
    CHECK(told(t, PERM_NOTIFY) == PERM_ALLOW && told(t, PERM_PUSH) == PERM_ALLOW);
    permit_forget_all(&app.prof);
    CHECK(ask(t, PERM_BIT(PERM_NOTIFY), true));
    rest(w);
    press(w, PERMIT_NOW);
    press(w, PERMIT_ALLOW);
    CHECK(told(t, PERM_PUSH) == PERM_ALLOW);
    rest(w);
    int before = fake_permits.services;
    buf_free(&b);
    win_close_tab(w, tabs_find(w, t));
    rest(w);
    CHECK(fake_permits.services > before);
}

/**
 * Check that notifications wait for a click, and what happens to them on the screen.
 * @param w (Win*)
 * @return (void)
 */
static void notifications(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    CHECK(!ask(t, PERM_BIT(PERM_NOTIFY), false) && !w->permit.on);
    CHECK(!rect_empty(w->g.permit_icon));
    permit_icon_press(w);
    chrome_layout(w);
    CHECK(w->permit.on && w->permit.span == FOR_ALWAYS);
    press(w, PERMIT_ALLOW);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_NOTIFY) == PERM_ALLOW &&
          rect_empty(w->g.permit_icon));
    WebNotice n = {.id     = 7,
                   .origin = SITE,
                   .title  = S("Hello"),
                   .body   = S("World"),
                   .tag    = S("one"),
                   .url    = S(MAPS "page")};
    CHECK(fake_host(t->page)->notify(t, &n));
    CHECK_STR(str_c(pretended.title), S("Hello"));
    CHECK_STR(str_c(pretended.site), S("maps.example"));
    u32 key = pretended.key;
    app_pump(1);
    CHECK(fake_permits.notice == 7 && fake_permits.event == NOTICE_SHOWN);
    n.id  = 8;
    int k = pretended.taken;
    CHECK(fake_host(t->page)->notify(t, &n) && pretended.taken == k + 1);
    app_pump(1);
    int seen = fake_permits.notices;
    service_notice(key, NOTICE_CLICKED);
    app_pump(1);
    CHECK(fake_permits.notices == seen);
    Tab* front = win_open(w, S("https://other.example/"), true, -1);
    rest(w);
    service_notice(pretended.key, NOTICE_CLICKED);
    app_pump(1);
    CHECK(win_tab(w) == t && front && fake_permits.notice == 8);
    CHECK(fake_permits.event == NOTICE_CLICKED);
    size_t tabs = w->tabs.n;
    win_close_tab(w, tabs_find(w, t));
    app_pump(1);
    service_notice(pretended.key, NOTICE_CLICKED);
    app_pump(1);
    CHECK(w->tabs.n == tabs);
    CHECK_STR(str_c(win_tab(w)->url), S(MAPS "page"));
    service_notice(pretended.key, NOTICE_CLOSED);
    service_notice(pretended.key, NOTICE_CLICKED);
    app_pump(1);
    CHECK(w->tabs.n == tabs);
}

/**
 * Check that positions are rounded unless the user says otherwise, and wait for the tab to show.
 * @param w (Win*)
 * @return (void)
 */
static void location(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    ask(t, PERM_BIT(PERM_LOCATION), true);
    press(w, PERMIT_ALLOW);
    CHECK(!pretended.locating);
    fake_permits.places = 0;
    PG(fake_host(t->page)->locate(t, true));
    rest(w);
    CHECK(pretended.locating && fake_permits.places == 1 && permit_in_use(t));
    CHECK(fabs(fake_permits.fix.lat - 48.86) < 1e-9 && fake_permits.fix.accuracy >= 1000);
    CHECK(fabs(fake_permits.fix.lon - 2.294481) < .01 && isnan(fake_permits.fix.alt));
    Tab* front = win_open(w, S("https://other.example/"), true, -1);
    rest(w);
    service_fix(&(GeoFix){.lat = 10.123456, .lon = 20, .accuracy = 5, .when = wall_ms()});
    rest(w);
    CHECK(fake_permits.places == 1 && !pretended.locating);
    win_close_tab(w, tabs_find(w, front));
    win_select(w, tabs_find(w, t));
    rest(w);
    CHECK(fake_permits.places >= 2 && pretended.locating);
    permit_set(&app.prof, SITE,
               &(Grant){.what = PERM_LOCATION, .state = PERM_ALLOW, .exact = true});
    t->permits->now[PERM_LOCATION] = 0;
    service_fix(&(GeoFix){.lat = 10.123456, .lon = 20, .accuracy = 5, .when = wall_ms()});
    rest(w);
    CHECK(fake_permits.fix.lat == 10.123456 && fake_permits.fix.accuracy == 5);
    permit_stop(t);
    CHECK(told(t, PERM_LOCATION) == PERM_ASK);
    PG(fake_host(t->page)->locate(t, false));
    rest(w);
    CHECK(!pretended.locating && !permit_in_use(t));
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Wait for a picture of a size.
 * @param s (LiveSource*)
 * @param w (int)
 * @param h (int)
 * @return (bool)
 */
static bool arrives(LiveSource* s, int w, int h) {
    int a = 0, b = 0;
    for (int i = 0; i < 400 && (a != w || b != h); i++) {
        live_size(s, &a, &b, NULL);
        usleep(5000);
    }
    return a == w && b == h;
}

/**
 * Check the camera from the answer to the button that stops it.
 * @param w (Win*)
 * @return (void)
 */
static void camera(Win* w) {
    u32 both = PERM_BIT(PERM_CAMERA) | PERM_BIT(PERM_MICROPHONE);
    CaptureDevice d[4];
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    CHECK(fake_host(t->page)->devices(t, d, 4) == 3);
    pretended.access = PERM_ASK;
    int answers      = fake_permits.answers;
    ask(t, both, true);
    press(w, PERMIT_ALLOW);
    rest(w);
    CHECK(fake_permits.answers == answers && !w->permit.on);
    pretended.access = PERM_ALLOW;
    rest(w);
    CHECK(fake_permits.answers == answers + 1 && fake_permits.granted == both);
    pretended.access             = PERM_BLOCK;
    t->permits->now[PERM_CAMERA] = t->permits->now[PERM_MICROPHONE] = 0;
    ask(t, both, true);
    press(w, PERMIT_ALLOW);
    CHECK(fake_permits.answers == answers + 2 && !fake_permits.granted);
    pretended.access  = PERM_ALLOW;
    CaptureWish film  = {.what = PERM_CAMERA, .device = "test-camera", .w = 320, .h = 240},
                tone  = {.what = PERM_MICROPHONE, .device = "test-microphone"};
    const PageHost* h = fake_host(t->page);
    t->permits->now[PERM_CAMERA] = 1 + PERM_BLOCK;
    CHECK(!h->record(t, &film));
    t->permits->now[PERM_CAMERA] = t->permits->now[PERM_MICROPHONE] = 1 + PERM_ALLOW;
    LiveSource *small = h->record(t, &film), *sound = h->record(t, &tone);
    film.w            = 640;
    film.h            = 480;
    LiveSource* large = h->record(t, &film);
    CHECK(small && large && sound && pretended.recording == 2);
    CHECK(arrives(small, 320, 240) && arrives(large, 640, 480));
    strcpy(film.device, "test-camera-2");
    LiveSource* other = h->record(t, &film);
    CHECK(other && pretended.recording == 3);
    live_unref(small);
    CHECK(pretended.recording == 3);
    live_unref(large);
    live_unref(sound);
    live_unref(other);
    CHECK(!pretended.recording);
    PG(h->capture(t, both));
    rest(w);
    CHECK(permit_in_use(t) == both && !rect_empty(w->g.permit_icon));
    Buf b = {0};
    chrome_name(w, (HitId){H_PERMIT_ICON, 0}, &b);
    CHECK_STR(buf_str(&b), S("Camera and microphone in use"));
    buf_free(&b);
    permit_icon_press(w);
    chrome_layout(w);
    CHECK(w->focus == FOCUS_SITE && !rect_empty(w->g.site_item[SITE_STOP]));
    fake_permits.stops = 0;
    site_press(w, SITE_STOP);
    CHECK(fake_permits.stops == 1 && fake_permits.stopped == both);
    CHECK(told(t, PERM_CAMERA) == PERM_ASK);
    PG(fake_host(t->page)->capture(t, PERM_BIT(PERM_CAMERA)));
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_BLOCK});
    rest(w);
    CHECK(fake_permits.stops == 2 && fake_permits.stopped == PERM_BIT(PERM_CAMERA));
    PG(fake_host(t->page)->capture(t, 0));
    rest(w);
    CHECK(!permit_in_use(t));
    win_focus(w, FOCUS_PAGE);
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Check what a page may start without being asked to: a download, but not more, and no windows.
 * @param w (Win*)
 * @return (void)
 */
static void unasked(Win* w) {
    Str url = S(MAPS "file");
    Tab* t  = win_open(w, S(MAPS), true, -1);
    rest(w);
    t->typed                = false;
    fake_permits.activation = now_ms();
    CHECK(permit_download(t, url, S(""), SITE, S("")));
    CHECK(permit_download(t, url, S(""), SITE, S("")));
    CHECK(!permit_download(t, url, S(""), SITE, S("")));
    CHECK(!permit_download(t, url, S(""), SITE, S("")));
    chrome_layout(w);
    CHECK(w->permit.on && w->permit.what == PERM_BIT(PERM_DOWNLOADS));
    CHECK(t->permits->asks.n == 1 && t->permits->downloads.n == 2);
    press(w, PERMIT_BLOCK);
    CHECK(!w->permit.on && !t->permits->downloads.n);
    CHECK(!permit_download(t, url, S(""), SITE, S("")));
    fake_permits.activation = now_ms() + 1;
    CHECK(permit_download(t, url, S(""), SITE, S("")));
    size_t tabs = w->tabs.n;
    PG(fake_host(t->page)->popup_refused(t, S(MAPS "ad")));
    PG(fake_host(t->page)->popup_refused(t, S("")));
    PG(fake_host(t->page)->popup_refused(t, S("file:///etc/hosts")));
    PG(fake_host(t->page)->popup_refused(t, S("about:permissions")));
    chrome_layout(w);
    CHECK(!w->permit.on && !rect_empty(w->g.permit_icon));
    CHECK_STR(str_c(w->toast.text), S("Pop-up window blocked"));
    permit_icon_press(w);
    press(w, PERMIT_ALLOW);
    CHECK(vec_last(&w->tabs)->asker && !strcmp(win_tab(w)->asker, "https://maps.example"));
    CHECK(w->tabs.n == tabs + 2 && !t->permits->popups.n);
    CHECK(fake_host(t->page)->permission(t, SITE, PERM_POPUPS) == PERM_ALLOW);
}

/**
 * Check that a yes to sharing the screen is good for one time, whatever is remembered.
 * @param w (Win*)
 * @return (void)
 */
static void screen(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    const CaptureWish wish = {.what = PERM_SCREEN, .w = 640, .h = 480};
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_SCREEN, .state = PERM_ALLOW});
    CHECK(fake_host(t->page)->permission(t, SITE, PERM_SCREEN) == PERM_ASK);
    CHECK(!fake_host(t->page)->record(t, &wish));
    CHECK(ask(t, PERM_BIT(PERM_SCREEN), true));
    CHECK(w->permit.on && rect_empty(w->g.permit_item[PERMIT_NOW]) &&
          rect_empty(w->g.permit_item[PERMIT_ALWAYS]));
    w->permit.span = FOR_ALWAYS;
    press(w, PERMIT_ALLOW);
    CHECK(fake_host(t->page)->permission(t, SITE, PERM_SCREEN) == PERM_ALLOW);
    LiveSource* s = fake_host(t->page)->record(t, &wish);
    CHECK(s && fake_host(t->page)->permission(t, SITE, PERM_SCREEN) == PERM_ASK);
    CHECK(!fake_host(t->page)->record(t, &wish));
    const int stops = (int)fake_permits.stops;
    PG(fake_host(t->page)->capture(t, PERM_BIT(PERM_SCREEN)));
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_NOTIFY, .state = PERM_BLOCK});
    app_pump(1);
    CHECK((int)fake_permits.stops == stops);
    PG(fake_host(t->page)->capture(t, 0));
    live_unref(s);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_SCREEN, .state = PERM_ASK});
    win_close_tab(w, w->active);
}

/**
 * Check that the keyboard reaches the question and that it can be read out.
 * @param w (Win*)
 * @return (void)
 */
static void keyboard(Win* w) {
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    win_focus(w, FOCUS_PAGE);
    w->toast.until = 0;
    u32 a          = ask(t, PERM_BIT(PERM_CLIPBOARD), true);
    CHECK(app.said && strstr(app.said, "wants to read what you copied"));
    access_region(w, 1);
    CHECK(access_at(w).kind == H_PERMIT && access_at(w).i == PERMIT_BLOCK);
    HitIds kids = {0};
    ax_kids(w, ax_parent_of(w, access_at(w)), &kids);
    CHECK(kids.n == 7);
    for (size_t i = 0; i < kids.n; i++) {
        Buf b = {0};
        ax_name(w, kids.p[i], &b);
        CHECK(b.n && ax_role_of(w, kids.p[i]));
        buf_free(&b);
    }
    vec_free(&kids);
    w->permit.since -= 1000;
    access_edit(w, S("cancelOperation"));
    CHECK(fake_permits.ticket == a && !fake_permits.granted && w->focus == FOCUS_PAGE);
}

/**
 * Check about:permissions: what a link of the page does, and that an address alone does nothing.
 * @param w (Win*)
 * @return (void)
 */
static void page(Win* w) {
    permit_forget_all(&app.prof);
    Tab* t = win_open(w, S("about:permissions?set=2%201%20https://evil.example"), true, -1);
    rest(w);
    CHECK(permit_state(&app.prof, 0, S("https://evil.example"), PERM_CAMERA) == PERM_ASK);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_ALLOW});
    win_navigate(w, S("about:permissions"));
    rest(w);
    Str html = fake_html(t->page);
    CHECK(str_find(html, S("maps.example")) >= 0 && str_find(html, S("Camera allowed")) >= 0);
    ptrdiff_t at = str_find(html, S("set=2%200%20"));
    if (at < 0)
        at = str_find(html, S("set=2+0+"));
    CHECK(at > 0);
    Str before = str_sub(html, 0, (size_t)MAX(at, 0)), rest_of = str_sub(html, (size_t)at, html.n);
    size_t from = before.n;
    while (from > 0 && before.p[from - 1] != '"')
        from--;
    Buf url = {0};
    buf_puts(&url, str_sub(before, from, before.n));
    buf_puts(&url, str_sub(rest_of, 0, (size_t)str_find_ch(rest_of, '"')));
    for (ptrdiff_t k; (k = str_find(buf_str(&url), S("&amp;"))) >= 0;) {
        memmove(url.p + k + 1, url.p + k + 5, url.n - (size_t)k - 5);
        url.n -= 4;
    }
    win_navigate(w, buf_str(&url));
    buf_free(&url);
    rest(w);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_CAMERA) == PERM_ASK);
}

/**
 * Check that answers go with the sign-ins of a space: in the tab, in the file, and gone with them.
 * @param w (Win*)
 * @return (void)
 */
static void apart(Win* w) {
    permit_forget_all(&app.prof);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_ALLOW});
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_BLOCK, .jar = 7});
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_LOCATION, .state = PERM_ALLOW, .jar = 7});
    permit_set(&app.prof, ALL_SITES, &(Grant){.what = PERM_STORAGE, .state = PERM_BLOCK});
    CHECK(permit_state(&app.prof, 0, SITE, PERM_CAMERA) == PERM_ALLOW);
    CHECK(permit_state(&app.prof, 7, SITE, PERM_CAMERA) == PERM_BLOCK);
    CHECK(permit_state(&app.prof, 8, SITE, PERM_CAMERA) == PERM_ASK);
    CHECK(permit_state(&app.prof, 7, SITE, PERM_STORAGE) == PERM_BLOCK);
    Tab* t        = win_open(w, S(MAPS), true, -1);
    const int was = t->jar;
    rest(w);
    CHECK(told(t, PERM_CAMERA) == PERM_ALLOW && told(t, PERM_LOCATION) == PERM_ASK);
    t->jar = 7;
    permits_refresh(t);
    CHECK(told(t, PERM_CAMERA) == PERM_BLOCK && told(t, PERM_LOCATION) == PERM_ALLOW);
    t->jar = was;
    permits_refresh(t);

    permits_free(&app.prof);
    permits_load(&app.prof);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_CAMERA) == PERM_ALLOW);
    CHECK(permit_state(&app.prof, 7, SITE, PERM_CAMERA) == PERM_BLOCK);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_LOCATION) == PERM_ASK);
    permit_forget_jar(&app.prof, 7);
    CHECK(permit_state(&app.prof, 7, SITE, PERM_CAMERA) == PERM_ASK);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_CAMERA) == PERM_ALLOW);
    permit_forget_all(&app.prof);
}

/**
 * Let what is due happen in both kinds of windows, some times over.
 * @return (void)
 */
static void pump_all(void) {
    for (int i = 0; i < 5; i++)
        apps_pump(1);
}

/**
 * Check that private windows heed what is forbidden, know nothing of what is allowed, share the one
 * camera, show notifications in the window only, and leave nothing behind.
 * @param w (Win*) an ordinary one
 * @return (void)
 */
static void hidden(Win* w) {
    permit_forget_all(&app.prof);
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CAMERA, .state = PERM_ALLOW});
    permit_set(&app.prof, SITE, &(Grant){.what = PERM_CLIPBOARD, .state = PERM_BLOCK});
    permit_set(&app.prof, ALL_SITES, &(Grant){.what = PERM_STORAGE, .state = PERM_BLOCK});
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    WebNotice n = {.id = 1, .origin = SITE, .title = S("Open"), .tag = S("x"), .url = S(MAPS)};
    CHECK(fake_host(t->page)->notify(t, &n));
    pump_all();
    const int shown = pretended.shown, taken = pretended.taken;
    CaptureWish film = {.what = PERM_CAMERA, .device = "test-camera"};
    LiveSource* here = fake_host(t->page)->record(t, &film);
    pump_all();

    Tab* own = private_window(S(MAPS));
    CHECK(own && app_private() && app_now == app_home());
    if (!own)
        return;
    app_enter(app_private());
    CHECK(told(own, PERM_CAMERA) == PERM_ASK && told(own, PERM_CLIPBOARD) == PERM_BLOCK);
    CHECK(told(own, PERM_STORAGE) == PERM_BLOCK && told(own, PERM_LOCATION) == PERM_ASK);
    pump_all();
    CHECK(app_now == app_private() && here && pretended.recording == 1);
    CHECK(!fake_host(own->page)->record(own, &film));
    ask(own, PERM_BIT(PERM_LOCATION), true);
    chrome_layout(own->win);
    CHECK(own->win->permit.on && rect_empty(own->win->g.permit_item[PERMIT_ALWAYS]));
    own->win->permit.since -= 1000;
    permit_press(own->win, PERMIT_SESSION);
    permit_press(own->win, PERMIT_ALLOW);
    CHECK(told(own, PERM_LOCATION) == PERM_ALLOW);
    n.title = S("Secret");
    CHECK(fake_host(own->page)->notify(own, &n));
    pump_all();
    CHECK(pretended.shown == shown && pretended.taken == taken);
    CHECK_STR(str_c(own->win->toast.text), S("maps.example: Secret"));
    CHECK(fake_permits.event == NOTICE_SHOWN);
    own->permits->now[PERM_CAMERA] = 1 + PERM_ALLOW;
    LiveSource* there              = fake_host(own->page)->record(own, &film);
    CHECK(there && pretended.recording == 1);
    live_unref(here);
    CHECK(pretended.recording == 1);
    live_unref(there);
    CHECK(!pretended.recording);
    while (app_private() && app.wins.n)
        win_command(vec_last(&app.wins), CMD_CLOSE_WINDOW);
    pump_all();
    CHECK(!app_private() && app_now == app_home());
    CHECK(pretended.taken == taken);
    service_notice(pretended.key, NOTICE_CLICKED);
    pump_all();
    CHECK(win_tab(w) == t && fake_permits.event == NOTICE_CLICKED);
    CHECK(permit_state(&app.prof, 0, SITE, PERM_LOCATION) == PERM_ASK);
    Buf b = {0};
    CHECK(profile_read(&app.prof, "permissions", &b));
    CHECK(str_find(buf_str(&b), S("location")) < 0);
    buf_free(&b);
}

/**
 * Run all with a profile in a file, then the question of a window that keeps nothing.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbpermitXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    store(dir);
    services_pretend();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    question(w);
    piles(w);
    newer_word(w);
    push_messages(w);
    notifications(w);
    location(w);
    camera(w);
    unasked(w);
    screen(w);
    keyboard(w);
    page(w);
    apart(w);
    hidden(w);
    app_free();
    CHECK(app_init(NULL, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    Tab* t = win_open(w, S(MAPS), true, -1);
    rest(w);
    ask(t, PERM_BIT(PERM_STORAGE), true);
    CHECK(rect_empty(w->g.permit_item[PERMIT_ALWAYS]) && w->permit.span == FOR_SESSION);
    WebNotice n = {.id = 9, .origin = SITE, .title = S("Private"), .url = S(MAPS)};
    CHECK(fake_host(t->page)->notify(t, &n));
    int taken = pretended.taken;
    app_free();
    CHECK(pretended.taken == taken + 1);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
