#define FAKE_ENGINE_NO_MAIN
#include "rows.h"
#include "../scratch.h"
#include "../../src/shell/live.h"
#include "../../src/shell/spaces.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/stat.h>

#define HOUR 36e5
#define DAY (24 * HOUR)

typedef enum {
    FEED,
    NOT_CHANGED,
    BROKEN,
    LIMIT,
    ENDED,
    HUNG,
    ENDLESS,
    CLOSED,
    PAGE,
    PLAIN,
    EMPTY
} Mode;

static atomic_int g_mode, g_asked, g_first = 1, g_last = 5;
static int g_port, g_fd;
static char g_head[16384];

/**
 * Append the feed: entries g_last down to g_first.
 * @param b (Buf*)
 * @return (void)
 */
static void put_feed(Buf* b) {
    buf_puts(b, S("<?xml version='1.0'?><rss><channel><title>News &amp; More</title>"));
    for (int i = atomic_load(&g_last); i >= atomic_load(&g_first); i--)
        buf_printf(b, "<item><title>Entry %d</title><guid>n%d</guid><link>/e/%d</link></item>", i,
                   i, i);
    buf_puts(b, S("</channel></rss>"));
}

/**
 * Write to a socket until all is sent or the other side has enough.
 * @param fd (int)
 * @param s (Str)
 * @return (bool)
 */
static bool send_all(int fd, Str s) {
    for (ssize_t k; s.n; s = str_sub(s, (size_t)k, s.n))
        if ((k = write(fd, s.p, s.n)) <= 0)
            return false;
    return true;
}

/**
 * Answer a request.
 * @param fd (int)
 * @param feed (bool) it is for the feed itself
 * @return (void)
 */
static void answer(int fd, bool feed) {
    Mode mode = (Mode)atomic_load(&g_mode);
    Buf b = {0}, body = {0};
    int status = 200;
    if (mode == BROKEN || mode == LIMIT || mode == ENDED)
        status = mode == BROKEN ? 500 : mode == LIMIT ? 429 : 410;
    else if (mode == NOT_CHANGED && strstr(g_head, "\r\nIf-None-Match: \"m1\"\r\n"))
        status = 304;
    else if (mode == PLAIN || (mode == PAGE && !feed))
        buf_printf(&body, "<!DOCTYPE html><title>x</title>%s",
                   mode == PLAIN ? "" : "<link rel=alternate type=application/rss+xml href=/feed>");
    else if (mode != EMPTY)
        put_feed(&body);
    else
        buf_puts(&body, S("<rss><channel><title>None</title></channel></rss>"));
    buf_printf(&b,
               "HTTP/1.1 %d X\r\nConnection: close\r\nSet-Cookie: who=you\r\nETag: \"m1\"\r\n%s",
               status, mode == LIMIT ? "Retry-After: 3600\r\n" : "");
    if (mode == ENDLESS) {
        buf_puts(&b, S("\r\n"));
        send_all(fd, buf_str(&b));
        body.n -= 16;
        while (send_all(fd, buf_str(&body)))
            ;
    } else if (mode != CLOSED && mode != HUNG) {
        buf_printf(&b, "Content-Length: %zu\r\n\r\n", status == 304 ? 0 : body.n);
        buf_puts(&b, status == 304 ? S("") : buf_str(&body));
        send_all(fd, buf_str(&b));
    }
    while (mode == HUNG && atomic_load(&g_mode) == HUNG)
        usleep(2000);
    buf_free(&b);
    buf_free(&body);
}

/**
 * Thread: answer connections, one after the other.
 * @param ud (void*) not used
 * @return (void*) NULL
 */
static void* serve(void* ud) {
    UNUSED(ud);
    for (int fd; (fd = accept(g_fd, NULL, NULL)) >= 0; close(fd)) {
        size_t n = 0;
        for (ssize_t k; n < sizeof g_head - 1; n += (size_t)k) {
            g_head[n] = 0;
            if (strstr(g_head, "\r\n\r\n") ||
                (k = read(fd, g_head + n, sizeof g_head - 1 - n)) <= 0)
                break;
        }
        g_head[n] = 0;
        answer(fd, strstr(g_head, "GET /feed ") != NULL);
        atomic_fetch_add(&g_asked, 1);
    }
    return NULL;
}

/**
 * Tell the browser that the battery is low, or the connection costs money.
 * @return (bool)
 */
static bool sparing(void) { return true; }

/**
 * Tell it that it need not care.
 * @return (bool)
 */
static bool rich(void) { return false; }

/**
 * Let the browser work until its request is over and the entries are in their folders.
 * @param l (const LiveFolder*)
 * @return (void)
 */
static void run(const LiveFolder* l) {
    for (f64 end = now_ms() + 20000; now_ms() < end;) {
        app_pump(1);
        if (!l->wanted && !app.live->now.id && !l->fresh)
            break;
        usleep(500);
    }
    if (win_tab(app.wins.p[0]))
        settle(app.wins.p[0]);
}

/**
 * Refresh a folder by hand and wait for the end.
 * @param l (LiveFolder*)
 * @param mode (Mode) what the server does
 * @return (void)
 */
static void refresh(LiveFolder* l, Mode mode) {
    atomic_store(&g_mode, mode);
    l->asked = l->hold = 0;
    live_ask(l);
    run(l);
}

/**
 * Tell whether the entries in a folder are these, by their numbers from top to bottom, with "*"
 * after a new and "o" after an opened one; "-" stands for any other tab.
 * @param w (Win*)
 * @param f (const Folder*)
 * @param want (const char*)
 * @return (bool)
 */
static bool entries_are(Win* w, const Folder* f, const char* want) {
    Buf b  = {0};
    Rows r = {0};
    rows_list(w, f->space, &r);
    for (size_t i = 0; i < r.n; i++) {
        const Tab* t = r.p[i].t;
        if (!t || t->folder != f)
            continue;
        buf_puts(&b, b.n ? S(" ") : S(""));
        EntryState s = live_state(t);
        if (s == ENTRY_NONE)
            buf_puts(&b, S("-"));
        else
            buf_printf(&b, "%s%s", strrchr(t->home, '/') + 1,
                       s == ENTRY_NEW      ? "*"
                       : s == ENTRY_OPENED ? "o"
                                           : "");
    }
    vec_free(&r);
    bool same = str_eq(buf_str(&b), str_c(want));
    if (!same)
        fprintf(stderr, "  the entries are " STR_FMT "\n", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return same;
}

/**
 * Find the tab of an entry in a window.
 * @param w (Win*)
 * @param n (int) its number
 * @return (Tab*) which has to be there
 */
static Tab* entry(Win* w, int n) {
    char end[16];
    snprintf(end, sizeof end, "/e/%d", n);
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->home && str_ends(str_c(w->tabs.p[i]->home), str_c(end)))
            return w->tabs.p[i];
    fprintf(stderr, "there is no entry %d\n", n);
    exit(1);
}

/**
 * Follow the feed of the server in a new folder and wait until it is filled.
 * @param w (Win*)
 * @param path (const char*)
 * @return (LiveFolder*)
 */
static LiveFolder* follow(Win* w, const char* path) {
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s", g_port, path);
    LiveFolder* l = live_follow(w, str_c(url), S("Some feed"));
    run(l);
    return l;
}

/**
 * Check what is asked: nothing without a folder, and then the address without anything about the
 * user.
 * @param w (Win*)
 * @return (void)
 */
static void asking(Win* w) {
    start_over(w);
    for (int i = 0; i < 50; i++)
        app_pump(1);
    CHECK(!g_asked && !app.live->v.n);
    LiveFolder* l = follow(w, "/feed");
    Folder* f     = live_place(l->id, NULL);
    CHECK(g_asked == 1 && l->trouble == LIVE_FINE && l->every == LIVE_DAY && l->show == 10);
    CHECK(entries_are(w, f, "5 4 3 2 1") && sound(w));
    CHECK_STR(str_c(f->name), S("News & More"));
    CHECK(!strstr(g_head, "Cookie:") && !strstr(g_head, "Referer:") && !strstr(g_head, "Origin:"));
    CHECK(!strstr(g_head, "If-None-Match") && strstr(g_head, "Accept: application/atom+xml"));
    for (size_t i = 0; i < w->tabs.n; i++)
        CHECK(!w->tabs.p[i]->pinned || !w->tabs.p[i]->page);
    CHECK(l->due > wall_ms() + 23 * HOUR && l->due < wall_ms() + 27 * HOUR);
    refresh(l, NOT_CHANGED);
    CHECK(g_asked == 2 && strstr(g_head, "If-None-Match: \"m1\"") && !strstr(g_head, "Cookie:"));
    CHECK(l->trouble == LIVE_FINE && entries_are(w, f, "5 4 3 2 1"));
    l->tagged = wall_ms() - 6 * DAY;
    refresh(l, FEED);
    CHECK(g_asked == 3 && strstr(g_head, "If-None-Match: \"m1\""));
    CHECK(l->tagged < wall_ms() - 5 * DAY);
    l->tagged = wall_ms() - 8 * DAY;
    refresh(l, NOT_CHANGED);
    CHECK(g_asked == 4 && !strstr(g_head, "If-None-Match") && l->trouble == LIVE_FINE);
    CHECK(l->tagged > wall_ms() - DAY);
    live_forget();
    refresh(l, NOT_CHANGED);
    CHECK(g_asked == 5 && !strstr(g_head, "If-None-Match"));
}

/**
 * Check when a folder asks by itself.
 * @param w (Win*)
 * @return (void)
 */
static void by_itself(Win* w) {
    LiveFolder* l   = app.live->v.p[0];
    int before      = g_asked;
    app.live->start = wall_ms();
    l->due          = 1;
    l->asked        = 0;
    f64 next        = live_pump(now_ms());
    CHECK(!app.live->now.id && next > now_ms() + 10e3 && next < now_ms() + 60e3);
    app.live->start   = 0;
    app.live->sparing = sparing;
    next              = live_pump(now_ms());
    CHECK(!app.live->now.id && next > now_ms() + 60e3 && next < now_ms() + HOUR);
    app.live->sparing = rich;
    l->every          = LIVE_HAND;
    CHECK(live_pump(now_ms()) == INFINITY && !app.live->now.id);
    l->every             = LIVE_HOUR;
    app.prof.set.sidebar = false;
    CHECK(live_pump(now_ms()) == INFINITY && !app.live->now.id);
    app.prof.set.sidebar = true;
    CHECK(g_asked == before);
    live_pump(now_ms());
    CHECK(app.live->now.id == l->id);
    run(l);
    CHECK(g_asked == before + 1 && l->due > wall_ms() + HOUR - 1e4 &&
          l->due < wall_ms() + 1.2 * HOUR);
    l->due = wall_ms() + 400 * DAY;
    live_pump(now_ms());
    CHECK(app.live->now.id == l->id);
    run(l);
    Folder* f = live_place(l->id, NULL);
    f->live   = 0;
    l->due    = 1;
    live_ask(l);
    CHECK(live_pump(now_ms()) == INFINITY && g_asked == before + 2);
    f->live   = l->id;
    l->wanted = false;
    l->due    = wall_ms() + DAY;
}

/**
 * Check what follows from the ways in which a server can fail.
 * @param w (Win*)
 * @return (void)
 */
static void failing(Win* w) {
    LiveFolder* l = app.live->v.p[0];
    Folder* f     = live_place(l->id, NULL);
    f64 last      = 0;
    l->every      = LIVE_HOUR;
    for (int i = 0; i < 12; i++) {
        refresh(l, BROKEN);
        f64 wait = l->due - wall_ms();
        CHECK(l->trouble == LIVE_REFUSED && l->status == 500 && l->fails == i + 1);
        CHECK(wait > last * 1.5 || wait > 7 * DAY - 1e4);
        CHECK(wait < 8 * DAY);
        last = wait;
    }
    CHECK(live_troubled(l) && entries_are(w, f, "5 4 3 2 1"));
    refresh(l, FEED);
    CHECK(!l->fails && !live_troubled(l) && !l->trouble);
    refresh(l, CLOSED);
    CHECK(l->trouble == LIVE_NO_ANSWER && l->due < wall_ms() + 12 * 6e4 && !live_troubled(l));
    refresh(l, ENDLESS);
    CHECK(l->trouble == LIVE_FINE && l->items.n == 5);
    refresh(l, PLAIN);
    CHECK(l->trouble == LIVE_NO_FEED && entries_are(w, f, "5 4 3 2 1"));
    atomic_store(&g_mode, HUNG);
    l->asked = 0;
    live_ask(l);
    live_pump(now_ms());
    CHECK(app.live->now.id == l->id);
    live_pump(now_ms() + 31e3);
    CHECK(!app.live->now.id && l->trouble == LIVE_NO_ANSWER);
    refresh(l, LIMIT);
    CHECK(l->trouble == LIVE_LIMIT && l->hold > wall_ms() + HOUR - 1e4 && l->due >= l->hold);
    int before = g_asked;
    live_refresh(w, l);
    f64 next = live_pump(now_ms());
    CHECK(!app.live->now.id && g_asked == before && next > now_ms() + 50 * 6e4);
    CHECK(str_starts(str_c(w->toast.text), S("The site has asked")));
    refresh(l, ENDED);
    CHECK(l->trouble == LIVE_ENDED && live_troubled(l));
    l->due = 1;
    CHECK(live_pump(now_ms()) == INFINITY);
    refresh(l, EMPTY);
    CHECK(l->trouble == LIVE_FINE && f->n == 0 && l->filled && sound(w));
    refresh(l, FEED);
    CHECK(entries_are(w, f, "5* 4* 3* 2* 1*") && live_new_in(f) == 5);
}

/**
 * Check that no folder asks a site that wants to be left alone, whichever of them it told so.
 * @param w (Win*)
 * @return (void)
 */
static void left_alone(Win* w) {
    LiveFolder* l     = app.live->v.p[0];
    LiveFolder* other = follow(w, "/feed?other");
    refresh(l, LIMIT);
    CHECK(other->hold == l->hold && l->hold > wall_ms());
    int before = g_asked;
    live_ask(other);
    live_pump(now_ms());
    CHECK(!app.live->now.id && g_asked == before);
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/third", g_port);
    LiveFolder* third = live_follow(w, str_c(url), S("Third"));
    CHECK(third->hold == l->hold && live_pump(now_ms()) > now_ms() && g_asked == before);
    live_stop(third);
    live_stop(other);
    refresh(l, FEED);
    CHECK(!l->hold && l->trouble == LIVE_FINE);
}

/**
 * Check how entries come, are opened, kept and dismissed, and leave.
 * @param w (Win*)
 * @return (void)
 */
static void coming_and_going(Win* w) {
    start_over(w);
    app_save_session();
    CHECK(!app.live->v.n || app.closed.n);
    g_first       = 1;
    g_last        = 5;
    g_mode        = FEED;
    LiveFolder* l = follow(w, "/feed");
    Folder* f     = live_place(l->id, NULL);
    g_last        = 7;
    refresh(l, FEED);
    CHECK(entries_are(w, f, "7* 6* 5 4 3 2 1") && live_new_in(f) == 2 && sound(w));
    win_select(w, tabs_find(w, entry(w, 6)));
    CHECK(entries_are(w, f, "7* 6o 5 4 3 2 1") && entry(w, 6)->page && live_opened_in(f) == 1);
    size_t closed = app.closed.n;
    CHECK(live_dismiss(w, entry(w, 7)) && entries_are(w, f, "6o 5 4 3 2 1"));
    CHECK(live_dismiss(w, entry(w, 4)) && w->toast.undo == 2 && app.closed.n == closed + 2);
    refresh(l, FEED);
    CHECK(entries_are(w, f, "6o 5 3 2 1"));
    toast_undo(w);
    CHECK(entries_are(w, f, "7* 6o 5 4 3 2 1") && sound(w));
    CHECK(live_tab_choice(w, entry(w, 5), 100005));
    CHECK(entries_are(w, f, "7* 6o 4 3 2 1") && entry(w, 5)->pinned && !entry(w, 5)->folder);
    CHECK(live_state(entry(w, 5)) == ENTRY_NONE && !entry(w, 5)->page);
    g_first = 4;
    g_last  = 9;
    refresh(l, FEED);
    CHECK(entries_are(w, f, "9* 8* 7* 6o 4") && entry(w, 5)->pinned);
    l->show = 2;
    live_fill(l);
    CHECK(entries_are(w, f, "9* 8* 6o") && sound(w));
    l->show = 4;
    live_fill(l);
    CHECK(entries_are(w, f, "9* 8* 7* 6o"));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(entries_are(w, f, "9* 8* 7* 6o") && !entry(w, 6)->page);
    g_first = 10;
    g_last  = 12;
    refresh(l, FEED);
    CHECK(entries_are(w, f, "12* 11* 10* 6o") && sound(w));
    CHECK(live_folder_choice(w, f, 100002) && entries_are(w, f, "12 11 10 6o"));
    CHECK(live_folder_choice(w, f, 100003) && entries_are(w, f, "12 11 10"));
    g_first = 4;
    refresh(l, FEED);
    CHECK(entries_are(w, f, "12 11 10 9"));
}

/**
 * Check that a folder takes its entries along, also in another folder and space, and that the user
 * is not disturbed.
 * @param w (Win*)
 * @return (void)
 */
static void moving(Win* w) {
    LiveFolder* l = vec_last(&app.live->v);
    Folder* f     = live_place(l->id, NULL);
    if (!app.prof.set.spaces.n)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("A"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("B")), .color = 1});
    profile_save_settings(&app.prof);
    Folder* out = folder_add(w, S("Outer"), NULL, 0, 0, false);
    folders_tidy(w);
    CHECK(folder_nest(w, f, out));
    folder_to_space(w, out, 1);
    g_last = 13;
    refresh(l, FEED);
    CHECK(f->space == 1 && f->up == out && entries_are(w, f, "13* 12 11 10") && sound(w));
    CHECK(w->space == 0 && entry(w, 13)->space == 1);
    space_select(w, 1);
    settle(w);
    g_last = 14;
    Tab* t = entry(w, 12);
    mouse(w, 'm', 100, mid(t), 0);
    mouse(w, 'd', 100, mid(t), 1);
    atomic_store(&g_mode, FEED);
    l->asked = 0;
    live_ask(l);
    for (int i = 0; i < 400 && !(l->fresh && !app.live->now.id); i++) {
        app_pump(1);
        usleep(1000);
    }
    CHECK(l->fresh && entries_are(w, f, "13* 12o 11 10"));
    mouse(w, 'u', 300, 700, 1);
    run(l);
    CHECK(entries_are(w, f, "14* 13* 12o 11"));
    folder_put(w, out, entry(w, 11));
    CHECK(live_state(entry(w, 11)) == ENTRY_NONE && entries_are(w, f, "14* 13* 12o"));
    folder_put(w, f, entry(w, 11));
    CHECK(entries_are(w, f, "14* 13* 12o 11"));
    int i = folder_index(w, f);
    folder_delete(w, i);
    settle(w);
    app_save_session();
    CHECK(live_by_id(l->id) == l);
    reopen_tab(w, false, false);
    settle(w);
    f = live_place(l->id, NULL);
    CHECK(f && entries_are(w, f, "14* 13* 12o 11") && sound(w));
}

/**
 * Open the profile again.
 * @param dir (const char*)
 * @return (Win*)
 */
static Win* reopen(const char* dir) {
    bool busy;
    app_free();
    CHECK(app_init(dir, false, &busy));
    app.live->sparing = rich;
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    settle(app.wins.p[0]);
    return app.wins.p[0];
}

/**
 * Check that folders come back after a restart with all that is known about them.
 * @param w (Win*)
 * @param dir (const char*)
 * @return (Win*)
 */
static Win* restarting(Win* w, const char* dir) {
    LiveFolder* l = vec_last(&app.live->v);
    int id = l->id, asked = g_asked;
    f64 due  = l->due;
    l->every = LIVE_HOUR;
    live_touch();
    live_dismiss(w, entry(w, 13));
    win_select(w, tabs_find(w, entry(w, 12)));
    app_save_session();
    w         = reopen(dir);
    l         = live_by_id(id);
    Folder* f = live_place(id, NULL);
    CHECK(l && f && f->up && f->space == 1 && entries_are(w, f, "14* 12o 11") && sound(w));
    if (!l || !f)
        return w;
    CHECK(l->every == LIVE_HOUR && l->show == 4 && l->filled && fabs(l->due - due) < 2);
    for (int i = 0; i < 20; i++)
        app_pump(1);
    CHECK(g_asked == asked);
    refresh(l, NOT_CHANGED);
    CHECK(strstr(g_head, "If-None-Match: \"m1\"") != NULL);
    refresh(l, FEED);
    CHECK(entries_are(w, f, "14* 12o 11"));
    win_command(w, CMD_CLOSE_WINDOW);
    app_pump(1);
    CHECK(!app.wins.n && live_by_id(id));
    l->due = 1;
    live_pump(now_ms());
    CHECK(!app.live->now.id);
    w = reopen(dir);
    CHECK(live_place(id, NULL) && live_by_id(id));
    f = live_place(id, &w);
    folder_delete(w, folder_index(w, f));
    app_save_session();
    w = reopen(dir);
    CHECK(!live_place(id, NULL) && live_by_id(id));
    reopen_tab(w, true, false);
    settle(w);
    l = live_by_id(id);
    f = live_place(id, &w);
    CHECK(l && f && live_of(f) == l && entries_are(w, f, "14* 12o 11") && sound(w));
    if (l && f)
        refresh(l, NOT_CHANGED);
    return w;
}

/**
 * Check that a file with bytes changed or cut off anywhere does no harm.
 * @param dir (const char*)
 * @param name (const char*) of the file
 * @return (Win*)
 */
static Win* damaged(const char* dir, const char* name) {
    static const char odd[] = "\t\n0123456789-\\uif";
    char path[100];
    Buf whole = {0};
    Win* w    = app.wins.p[0];
    live_touch();
    app_save_session();
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK(file_read(path, &whole) && whole.n);
    for (int i = 0; i < 60; i++) {
        Buf text = {0};
        buf_puts(&text, buf_str(&whole));
        for (int k = 0; k <= i % 9; k++)
            text.p[(size_t)rand() % text.n] = odd[(size_t)rand() % (sizeof odd - 1)];
        text.n = i % 5 ? text.n : (size_t)rand() % text.n;
        app_free();
        CHECK(file_write(path, buf_str(&text)));
        bool busy;
        CHECK(app_init(dir, false, &busy));
        app.live->sparing = rich;
        app_open_initial(NULL, 0);
        w = app.wins.p[0];
        settle(w);
        CHECK(sound(w));
        for (size_t k = 0; k < app.live->v.n; k++)
            if (live_place(app.live->v.p[k]->id, NULL))
                live_fill(app.live->v.p[k]);
        CHECK(sound(w));
        app_free();
        CHECK(file_write(path, buf_str(&whole)));
        CHECK(app_init(dir, false, &busy));
        app_open_initial(NULL, 0);
        w = app.wins.p[0];
        buf_free(&text);
    }
    buf_free(&whole);
    win_resize(w, 1200, 800, 2);
    settle(w);
    return w;
}

/**
 * Tell whether a file of the profile has a text in it.
 * @param dir (const char*)
 * @param name (const char*)
 * @param what (const char*)
 * @return (bool)
 */
static bool file_says(const char* dir, const char* name, const char* what) {
    char path[100];
    Buf b = {0};
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK(file_read(path, &b) && b.n);
    bool says = str_find(buf_str(&b), str_c(what)) >= 0;
    buf_free(&b);
    return says;
}

/**
 * Check that a folder in a locked space asks for nothing, even when the user has asked for it.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void kept_quiet(LiveFolder* l) {
    l->asked = l->hold = l->due = 0;
    live_ask(l);
    for (f64 end = now_ms() + 300; now_ms() < end; usleep(1000))
        app_pump(1);
    CHECK(l->wanted && !app.live->now.id && l->asked == 0);
}

/**
 * Check that a space with a lock keeps its live folders to itself, on the disk as well, and that
 * they come back.
 * @param dir (const char*)
 * @return (Win*)
 */
static Win* locked_away(const char* dir) {
    Win* w = app.wins.p[0];
    start_over(w);
    app.live->sparing = rich;
    space_select(w, 1);
    settle(w);
    g_first       = 1;
    g_last        = 3;
    g_mode        = FEED;
    LiveFolder* l = follow(w, "/feed");
    char url[100];
    int id = l->id;
    snprintf(url, sizeof url, "%s", l->url);
    app_save_session();
    CHECK(file_says(dir, "live", url) && file_says(dir, "live", "Entry 2"));
    CHECK(file_says(dir, "session", "Entry 2"));
    locks_set(w, 1, 5);
    app_save_session();
    CHECK(!file_says(dir, "live", url) && !file_says(dir, "live", "Entry 2"));
    CHECK(!file_says(dir, "live", "News") && !file_says(dir, "session", "Entry 2"));
    CHECK(live_by_url(str_c(url)) == l);
    locks_shut(1);
    CHECK(!live_by_url(str_c(url)));
    w = reopen(dir);
    l = live_by_id(id);
    CHECK(l && l->quiet && live_place(id, NULL) && live_place(id, NULL)->n == 3);
    kept_quiet(l);
    CHECK(l->trouble == LIVE_FINE && w->cover && w->space == 1);
    app.live->go = id;
    app_pump(1);
    CHECK(w->cover != NULL);
    app.prof.set.spaces.p[1].open = true;
    locks_set(w, 1, 0);
    app_pump(1);
    run(l);
    CHECK(l->asked > 0 && !l->wanted);
    app_save_session();
    CHECK(file_says(dir, "live", url) && !l->quiet && !w->cover);
    return w;
}

/**
 * Return the root of the page about live folders that a window shows.
 * @param w (Win*)
 * @return (Element*)
 */
static Element* root_of(Win* w) {
    Node* n = page_document(win_tab(w)->page)->n.first;
    while (n && !as_el(n))
        n = n->next;
    return as_el(n);
}

/**
 * Check that after a change every page about live folders is made again but the one that made it.
 * @param w (Win*)
 * @param other (Win*)
 * @return (void)
 */
static void pages_follow(Win* w, Win* other) {
    Win* both[] = {w, other};
    for (int i = 0; i < 2; i++) {
        win_open(both[i], S("about:live"), true, -1);
        settle(both[i]);
    }
    app_pump(1);
    for (int i = 0; i < 2; i++)
        el_set(root_of(both[i]), ATOM("data-old"), S("1"));
    live_touch();
    app.live->told = win_tab(w)->page;
    app_pump(1);
    settle(other);
    CHECK(el_get(root_of(w), ATOM("data-old")).n && !el_get(root_of(other), ATOM("data-old")).n);
    live_touch();
    app_pump(1);
    settle(w);
    CHECK(!el_get(root_of(w), ATOM("data-old")).n);
    for (int i = 0; i < 2; i++)
        win_close_tab(both[i], both[i]->active);
}

/**
 * Check that a folder is shown in the window that has it, and that its entries have the sign-ins of
 * its space.
 * @param w (Win*) which shows the space of the last live folder
 * @return (void)
 */
static void two_windows(Win* w) {
    LiveFolder* l                = vec_last(&app.live->v);
    Folder* f                    = live_place(l->id, NULL);
    int own                      = jar_new();
    app.prof.set.spaces.p[1].jar = own;
    spaces_changed();
    app_pump(1);
    g_last = 4;
    space_select(w, 0);
    refresh(l, FEED);
    CHECK(entry(w, 4)->jar == own && !entry(w, 4)->jar_own && entry(w, 3)->jar == own);
    Win* other = win_new(NULL, true);
    win_resize(other, 1000, 700, 2);
    settle(other);
    CHECK(app.wins.n == 2 && win_main() == other);
    pages_follow(w, other);
    app.live->go = l->id;
    app_pump(1);
    CHECK(w->space == 1 && other->space == 0 && live_place(l->id, NULL) == f && !f->shut);
    g_last = 5;
    refresh(l, FEED);
    CHECK(entries_are(w, f, "5* 4* 3 2 1") && sound(w) && sound(other));
    win_command(other, CMD_CLOSE_WINDOW);
    app_pump(1);
    CHECK(app.wins.n == 1 && app.wins.p[0] == w);
}

/**
 * Check that a page leads to the feed that it names, and that nothing is followed twice.
 * @param w (Win*)
 * @return (void)
 */
static void by_page(Win* w) {
    g_mode        = PAGE;
    LiveFolder* l = follow(w, "/");
    run(l);
    CHECK(l->trouble == LIVE_FINE && str_ends(str_c(l->url), S("/feed")) && l->items.n);
    CHECK(live_by_url(str_c(l->url)) != NULL);
    live_stop(l);
    app.live->sparing = rich;
}

/**
 * Check that a private window has no live folders and leaves none behind.
 * @return (void)
 */
static void in_private(void) {
    KEEP_APP;
    int asked = g_asked;
    size_t n  = app.live->v.n;
    Tab* t    = private_window(S("http://a.example/"));
    app_enter(app_private());
    bool ck;
    CHECK(!app.live && !live_can(t, CMD_LIVE_FOLLOW));
    CHECK(!win_command_enabled(t->win, CMD_LIVE_REFRESH, &ck));
    CHECK(!live_follow(t->win, S("http://b.example/"), S("x")) && live_pump(now_ms()) == INFINITY);
    live_run(t->win, CMD_LIVE_FOLLOW);
    private_end();
    app_enter(app_home());
    CHECK(app.live->v.n == n && g_asked == asked && !app.live->found.links.n);
}

/**
 * Add an entry to a feed.
 * @param f (Feed*)
 * @param n (int) its number
 * @return (void)
 */
static void add_entry(Feed* f, int n) {
    char url[40];
    snprintf(url, sizeof url, "https://a.example/e/%d", n);
    vec_push(
        &f->items,
        ((FeedItem){.key = (u64)n, .url = str_dupz(str_c(url)), .title = str_dupz(str_c(url))}));
}

/**
 * Check that an old entry which moves up, as another one has left the feed or as more are shown, is
 * not called new.
 * @param w (Win*)
 * @return (void)
 */
static void moving_up(Win* w) {
    LiveFolder* l = live_follow(w, S("https://up.example/"), S("Up"));
    Folder* f     = live_place(l->id, NULL);
    l->wanted     = false;
    l->every      = LIVE_HAND;
    l->show       = 3;
    l->read       = 1;
    for (int left = 0; left < 2; left++) {
        Feed feed = {0};
        for (int i = 8 + left; i > 0; i--)
            if (!left || i != 7)
                add_entry(&feed, i);
        live_take(l, &feed);
        live_fill(l);
        CHECK(entries_are(w, f, left ? "9* 8 6" : "8 7 6"));
        feed_free(&feed);
    }
    l->show = 5;
    live_fill(l);
    CHECK(entries_are(w, f, "9* 8 6 5 4") && sound(w));
    live_stop(l);
}

/**
 * Give a folder a feed with some of forty entries, without the network.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void take_some(LiveFolder* l) {
    Feed f = {0};
    for (int i = 40; i > 0; i--)
        if (rand() % 3)
            add_entry(&f, i);
    l->read = wall_ms();
    live_take(l, &f);
    live_fill(l);
    feed_free(&f);
}

/**
 * Do something at random to a folder.
 * @param w (Win*)
 * @param what (int) 0 to 6
 * @return (void)
 */
static void shake_folder(Win* w, int what) {
    size_t n = w->folders.list.n;
    if (!n)
        return;
    Folder* f = w->folders.list.p[(size_t)rand() % n];
    if (what == 0)
        folder_put(w, f, w->tabs.p[(size_t)rand() % w->tabs.n]);
    else if (what == 1)
        folder_nest(w, f, w->folders.list.p[(size_t)rand() % n]);
    else if (what == 2 && rand() % 4 == 0)
        folder_delete(w, folder_index(w, f));
    else if (what == 3)
        live_folder_choice(w, f, 100002 + rand() % 2);
    else if (what == 4 && rand() % 4 == 0)
        folder_remove(w, folder_index(w, f));
    else if (what == 5)
        folder_toggle(w, folder_index(w, f));
    else if (what == 6)
        folder_to_space(w, f, rand() % space_count());
}

/**
 * Do something at random to a tab or a folder.
 * @param w (Win*)
 * @param what (int) 0 to 15
 * @return (void)
 */
static void shake(Win* w, int what) {
    Tab* t = w->tabs.p[(size_t)rand() % w->tabs.n];
    if (what == 7)
        win_select(w, tabs_find(w, t));
    else if (what == 8)
        live_dismiss(w, t);
    else if (what == 9 && live_state(t))
        live_tab_choice(w, t, 100004 + rand() % 3);
    else if (what == 10)
        reopen_tab(w, rand() % 2, rand() % 2);
    else if (what == 11)
        app_save_session();
    else if (what == 12 && w->tabs.n > 1)
        win_close_tab(w, tabs_find(w, t));
    else if (what == 13)
        win_command(w, w->tabs.n > 1 && rand() % 2 ? CMD_CLOSE_TAB : CMD_NEXT_TAB);
    else if (what == 14 && t->space == w->space)
        split_add(w, win_base(w), t, (PaneEdge)(rand() % 4), rand() % 2);
    else if (what == 15)
        split_apart(t);
    else
        shake_folder(w, what);
}

/**
 * Do things at random while entries come and go.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    char* seed = getenv("SEED");
    srand(seed ? (unsigned)atoi(seed) : 7);
    start_over(w);
    for (int i = 0; i < 3000; i++) {
        if (app.live->v.n < 4 && rand() % 8 == 0) {
            char url[40];
            snprintf(url, sizeof url, "https://f%d.example/", i);
            LiveFolder* l = live_follow(w, str_c(url), S("Feed"));
            l->every      = LIVE_HAND;
            l->wanted     = false;
        }
        LiveFolder* l = app.live->v.n ? app.live->v.p[(size_t)rand() % app.live->v.n] : NULL;
        if (l && rand() % 3 == 0)
            take_some(l);
        else if (l && rand() % 20 == 0)
            l->show = 1 + rand() % 20;
        else
            shake(w, rand() % 16);
        for (size_t k = 0; k < app.live->v.n; k++)
            app.live->v.p[k]->wanted = false;
        if (i % 7 == 0)
            app_pump(1);
        settle(w);
        CHECK(app.wins.n == 1 && sound(w));
        if (!app.wins.n)
            break;
    }
}

/**
 * Check what typed addresses stand for.
 * @return (void)
 */
static void addresses(void) {
    static const struct {
        const char* typed;
        size_t n;
        const char* first;
    } t[] = {
        {"example.org", 1, "https://example.org/"},
        {" http://example.org/feed#x ", 1, "http://example.org/feed"},
        {"feed:https://example.org/a.xml", 1, "https://example.org/a.xml"},
        {"feed://example.org/a.xml", 1, "https://example.org/a.xml"},
        {"example.org/feed", 1, "https://example.org/feed"},
        {"localhost:8080/feed", 1, "http://localhost:8080/feed"},
        {"192.168.1.5/feed", 1, "http://192.168.1.5/feed"},
        {"javascript:alert(1)", 0, NULL},
        {"file:///etc/passwd", 0, NULL},
        {"", 0, NULL},
        {"curl/curl", 3,
         "https://api.github.com/search/issues?q=repo%3Acurl%2Fcurl%20is%3Apr%20is%3Aopen"
         "&sort=created&order=desc"},
        {"https://github.com/curl/curl/tree/master/lib", 3,
         "https://api.github.com/search/issues?q=repo%3Acurl%2Fcurl%20is%3Apr%20is%3Aopen"
         "&sort=created&order=desc"},
        {"github.com/curl/curl/issues", 1,
         "https://api.github.com/search/issues?q=repo%3Acurl%2Fcurl%20is%3Aissue%20is%3Aopen"
         "&sort=created&order=desc"},
        {"https://github.com/curl/curl/pulls?q=is%3Apr+label%3Atls", 1,
         "https://api.github.com/search/issues?q=repo%3Acurl%2Fcurl%20is%3Apr%20label%3Atls"
         "&sort=created&order=desc"},
        {"https://github.com/search?q=webgpu&type=issues", 1,
         "https://api.github.com/search/issues?q=webgpu%20is%3Aissue&sort=created&order=desc"},
        {"https://github.com/curl/curl/releases.atom", 1,
         "https://github.com/curl/curl/releases.atom"},
        {"https://github.com/curl/curl/releases", 1, "https://github.com/curl/curl/releases.atom"},
        {"https://github.com/pulls", 0, NULL},
        {"https://github.com/issues?q=is%3Aopen+assignee%3A%40me", 0, NULL},
        {"https://github.com/settings/profile", 1, "https://github.com/settings/profile"},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Feed f          = {0};
        const char* why = live_find(str_c(t[i].typed), &f);
        CHECK((why == NULL) == (t[i].n > 0) && f.links.n == t[i].n);
        if (f.links.n && t[i].first)
            CHECK_STR(str_c(f.links.p[0].url), str_c(t[i].first));
        feed_free(&f);
    }
}

/**
 * Follow feeds of a server that also misbehaves.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbliveXXXXXX";
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    signal(SIGPIPE, SIG_IGN);
    setenv("HOME", dir, 1);
    fake_with_net        = true;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len        = sizeof a;
    g_fd                 = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!bind(g_fd, (struct sockaddr*)&a, len) && !listen(g_fd, 16));
    getsockname(g_fd, (struct sockaddr*)&a, &len);
    g_port = ntohs(a.sin_port);
    pthread_t t;
    pthread_create(&t, NULL, serve, NULL);
    addresses();
    CHECK(app_init(dir, false, &busy));
    app.live->sparing = rich;
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    asking(w);
    by_itself(w);
    failing(w);
    left_alone(w);
    coming_and_going(w);
    moving(w);
    w = restarting(w, dir);
    w = damaged(dir, "live");
    w = damaged(dir, "session");
    w = locked_away(dir);
    two_windows(w);
    w = app.wins.p[0];
    by_page(w);
    moving_up(w);
    anything(w);
    in_private();
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
