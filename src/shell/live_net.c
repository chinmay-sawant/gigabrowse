#include "live.h"
#include "window_priv.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SECOND 1e3
#define MINUTE (60 * SECOND)
#define HOUR (60 * MINUTE)
#define DAY (24 * HOUR)
#define FIRST_WAIT (30 * SECOND)
#define LONGEST (30 * SECOND)
#define APART (3 * SECOND)
#define TAG_LIFE (7 * DAY)
#define WAIT_MOST (7 * DAY)
#define LOOK_AGAIN (5 * MINUTE)

#define GITHUB "https://api.github.com/"

/**
 * Tell whether a live folder asks the public interface of GitHub.
 * @param l (const LiveFolder*)
 * @return (bool)
 */
bool live_github(const LiveFolder* l) { return str_starts(str_c(l->url), S(GITHUB)); }

/**
 * Read for how long a site wants to be left alone.
 * @param h (const Headers*)
 * @param status (int)
 * @return (f64) ms; 0 when it does not say
 */
static f64 wait_of(const Headers* h, int status) {
    Str after = str_trim(headers_get(h, S("retry-after")));
    f64 wait  = 0;
    if (after.n && (status == 429 || status == 503 || status == 403))
        wait = ch_digit(after.p[0]) ? to_num(after) * SECOND : text_date(after) - wall_ms();
    if (str_eq(headers_get(h, S("x-ratelimit-remaining")), S("0")))
        wait =
            MAX(wait, to_num(headers_get(h, S("x-ratelimit-reset"))) * SECOND - wall_ms() + SECOND);
    return CLAMP(wait, 0, WAIT_MOST);
}

/**
 * Fetch: keep what the answer says about itself.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    LiveFetch* f     = &app_home()->live->now;
    const Headers* h = &r->raw_headers;
    f->status        = r->raw_status;
    f->wait          = wait_of(h, r->raw_status);
    set_z(&f->type, headers_get(h, S("content-type")));
    set_z(&f->url, r->raw_url.href);
    set_z(&f->tag, headers_get(h, S("etag")));
    set_z(&f->modified, headers_get(h, S("last-modified")));
}

/**
 * Fetch: collect the feed, or as much of it as is read of one.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {
    LiveFetch* f = &app_home()->live->now;
    size_t room  = FEED_BYTES - MIN(f->text.n, FEED_BYTES);
    if (f->status >= 200 && f->status < 300)
        buf_puts(&f->text, str_sub(s, 0, MIN(room, s.n)));
    if (s.n > room && !f->cut) {
        f->cut = true;
        plat_wake();
    }
}

/**
 * Fetch: note how it ended; live_pump does the rest, outside of all network code.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    LiveFetch* f = &app_home()->live->now;
    f->req       = NULL;
    f->over      = true;
    if (err && !f->cut) {
        f->inside = str_starts(str_c(err), S("blocked: "));
        f->status = -1;
    }
    plat_wake();
}

/**
 * Forget the request, which ends if it is still going on.
 * @return (void)
 */
void live_cancel(void) {
    LiveFetch* f = &app.live->now;
    if (f->req)
        net_cancel(f->req);
    buf_free(&f->text);
    free(f->type);
    free(f->url);
    free(f->tag);
    free(f->modified);
    *f = (LiveFetch){0};
}

/**
 * Ask for the feed of a folder.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void ask(LiveFolder* l) {
    LiveFetch* f = &app.live->now;
    Headers h    = {0};
    Buf url      = {0};
    f64 now      = wall_ms();
    live_cancel();
    *f        = (LiveFetch){.id = l->id, .status = -1, .began = now_ms()};
    l->wanted = false;
    l->asked  = now;
    buf_puts(&url, str_c(l->url));
    if (live_github(l)) {
        buf_printf(&url, "&per_page=%d", l->show);
        headers_add(&h, S("Accept"), S("application/vnd.github+json"));
    } else
        headers_add(&h, S("Accept"),
                    S("application/atom+xml, application/rss+xml, application/feed+json, "
                      "application/xml;q=0.9, text/xml;q=0.9, */*;q=0.5"));
    bool known = l->filled && l->tagged > now - TAG_LIFE && l->tagged <= now;
    if (!known)
        l->tagged = 0;
    if (known && *l->tag)
        headers_add(&h, S("If-None-Match"), str_c(l->tag));
    if (known && *l->modified)
        headers_add(&h, S("If-Modified-Since"), str_c(l->modified));
    NetFetch q      = {.method   = S("GET"),
                       .url      = buf_str(&url),
                       .headers  = &h,
                       .mode     = MODE_NO_CORS,
                       .cred     = CRED_OMIT,
                       .cache    = CACHE_NO_STORE,
                       .dest     = S("document"),
                       .priority = -1,
                       .discreet = true,
                       .outside  = host_is_inside(url_host_of(str_c(l->url))) ? 0 : NEAR_ALL};
    NetCallbacks cb = {.headers = on_headers, .data = on_data, .done = on_done};
    NetRequest* r   = net_fetch(browser_net(app.b), &q, &cb);
    if (!f->over)
        f->req = r;
    f->over |= !r;
    headers_free(&h);
    buf_free(&url);
    live_touch();
}

/**
 * Return the time between two requests that the user has chosen.
 * @param l (const LiveFolder*)
 * @return (f64) ms; that of a day when it is by hand only
 */
static f64 span(const LiveFolder* l) { return l->every == LIVE_HOUR ? HOUR : DAY; }

/**
 * Set the time of the next request, a bit later than it would be, so that not everybody comes on
 * the hour.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void plan(LiveFolder* l) {
    f64 now = wall_ms(), wait = span(l), n = pow(2, MIN(l->fails, 10));
    if (l->trouble == LIVE_NO_ANSWER)
        wait = MIN(wait, 5 * MINUTE * n);
    else if (l->fails)
        wait = MIN(wait * n, WAIT_MOST);
    l->due = MAX(now + wait * (1 + random_below(1000) / 1e4), l->hold);
}

/**
 * Note that the last request brought nothing.
 * @param l (LiveFolder*)
 * @param why (LiveTrouble)
 * @param status (int) or 0
 * @return (void)
 */
static void fail(LiveFolder* l, LiveTrouble why, int status) {
    l->trouble = (u8)why;
    l->status  = MAX(status, 0);
    l->fails   = MIN(l->fails + 1, 100);
}

/**
 * Follow the feed that a page names instead of the page, once.
 * @param l (LiveFolder*)
 * @param found (const Feed*)
 * @return (bool) false when there is none
 */
static bool go_on(LiveFolder* l, const Feed* found) {
    if (l->moved || l->filled || !found->links.n)
        return false;
    l->moved  = true;
    l->wanted = true;
    set_z(&l->url, str_c(found->links.p[0].url));
    return true;
}

/**
 * Call the folder as its feed is called, unless the user has given it a name.
 * @param l (LiveFolder*)
 * @param title (const char*) or NULL
 * @return (void)
 */
static void rename_once(LiveFolder* l, const char* title) {
    Win* w    = NULL;
    Folder* f = live_place(l->id, &w);
    Str name  = folder_fit_name(str_c(title ? title : ""));
    if (l->filled || !f || !name.n || strcmp(f->name, l->name) || folder_renaming(w) == f)
        return;
    set_z(&f->name, name);
    set_z(&l->name, name);
}

/**
 * Read an answer that has a body.
 * @param l (LiveFolder*)
 * @param f (LiveFetch*)
 * @return (void)
 */
static void read_answer(LiveFolder* l, LiveFetch* f) {
    Feed feed = {0};
    FeedKind kind =
        feed_parse(buf_str(&f->text), f->cut, str_c(f->type), str_c(f->url), wall_ms(), &feed);
    if (kind == FEED_OK) {
        l->trouble = LIVE_FINE;
        l->fails = l->status = 0;
        l->read              = wall_ms();
        l->tagged            = l->tagged > 0 ? l->tagged : l->read;
        set_z(&l->tag, f->tag ? str_cut(str_c(f->tag), 500) : S(""));
        set_z(&l->modified, f->modified ? str_cut(str_c(f->modified), 100) : S(""));
        rename_once(l, feed.title);
        live_take(l, &feed);
    } else if (kind != FEED_PAGE || !go_on(l, &feed))
        fail(l, f->cut ? LIVE_TOO_LARGE : LIVE_NO_FEED, 0);
    feed_free(&feed);
}

/**
 * Keep all folders that ask a host from doing so before a time.
 * @param host (Str)
 * @param until (f64)
 * @return (void)
 */
static void hold_host(Str host, f64 until) {
    for (size_t i = 0; i < app.live->v.n; i++)
        if (str_eq(url_host_of(str_c(app.live->v.p[i]->url)), host))
            app.live->v.p[i]->hold = MAX(app.live->v.p[i]->hold, until);
}

/**
 * Take over how the request went.
 * @return (void)
 */
static void finish(void) {
    LiveFetch* f  = &app.live->now;
    LiveFolder* l = live_by_id(f->id);
    Str host      = url_host_of(str_c(f->url ? f->url : ""));
    int s         = f->status;
    if (!l) {
        live_cancel();
        return;
    }
    if (s > 0)
        set_z(&l->host, str_eq(host, url_host_of(str_c(l->url))) ? S("") : host);
    l->hold = 0;
    if (f->wait > 0)
        hold_host(url_host_of(str_c(l->url)), wall_ms() + f->wait);
    if (s < 0)
        fail(l, f->inside ? LIVE_INSIDE : LIVE_NO_ANSWER, 0);
    else if (s >= 200 && s < 300)
        read_answer(l, f);
    else if (s == 304 && l->filled) {
        l->trouble = LIVE_FINE;
        l->fails = l->status = 0;
        l->read              = wall_ms();
    } else
        fail(l, s == 410 ? LIVE_ENDED : f->wait > 0 ? LIVE_LIMIT : LIVE_REFUSED, s);
    plan(l);
    live_cancel();
    live_touch();
}

/**
 * Tell whether the user is doing something in the sidebar that rows must not move under.
 * @param w (Win*)
 * @return (bool)
 */
static bool busy(Win* w) {
    return w->drag.on || w->press.kind || w->folders.lifted || w->focus == FOCUS_FOLDER ||
           plat_menu_open();
}

/**
 * Put into the folders what has come for them.
 * @return (bool) false when one has to wait
 */
static bool fill_all(void) {
    bool all = true;
    for (size_t i = 0; i < app.live->v.n; i++) {
        LiveFolder* l   = app.live->v.p[i];
        Win* w          = NULL;
        const Folder* f = l->fresh ? live_place(l->id, &w) : NULL;
        if (!f || space_shut(f->space))
            continue;
        if (busy(w))
            all = false;
        else
            live_fill(l);
    }
    return all;
}

/**
 * Load the open pages about live folders again after a change, but not under what the user types,
 * nor the one that has just made the change and says so.
 * @return (void)
 */
static void refresh_pages(void) {
    const Page* told = app.live->told;
    app.live->stale  = false;
    app.live->told   = NULL;
    EACH_TAB(t) {
        if (t->page && t->page != told && !t->pending && str_eq(str_c(t->url), S("about:live")) &&
            !page_typed(t->page))
            PG(page_reload(t->page, false));
    }
}

/**
 * Return when a folder may ask for its feed.
 * @param l (const LiveFolder*)
 * @param own (bool*) it is because of the time and not of the user
 * @return (f64) wall_ms, or INFINITY
 */
static f64 turn_of(const LiveFolder* l, bool* own) {
    f64 now = wall_ms(), hold = l->hold < now + 2 * WAIT_MOST ? l->hold : 0,
        due = l->due < now + 2 * WAIT_MOST ? l->due : 0;
    *own    = !l->wanted;
    if (l->wanted)
        return MAX(hold, l->asked <= now ? l->asked + APART : 0);
    if (l->every == LIVE_HAND || l->trouble == LIVE_ENDED)
        return INFINITY;
    return MAX(MAX(due, hold), app.live->start + FIRST_WAIT);
}

/**
 * Tell whether a folder is in a space that is locked now.
 * @param id (int)
 * @return (bool)
 */
static bool shut_away(int id) {
    const Folder* f = live_place(id, NULL);
    return f && space_shut(f->space);
}

/**
 * Ask for the feed whose turn it is.
 * @return (f64) when the next one has its turn, wall_ms
 */
static f64 next_turn(void) {
    f64 now = wall_ms(), next = INFINITY;
    for (size_t i = 0; i < app.live->v.n; i++) {
        LiveFolder* l = app.live->v.p[i];
        bool own;
        f64 at = turn_of(l, &own);
        if (at == INFINITY || !live_place(l->id, NULL) || shut_away(l->id))
            continue;
        if (at <= now && own && app.live->sparing())
            at = now + LOOK_AGAIN;
        if (at <= now) {
            ask(l);
            return INFINITY;
        }
        next = MIN(next, at);
    }
    return next;
}

/**
 * Go on with the live folders.
 * @param now (f64) now_ms
 * @return (f64) when to call again, in the same time
 */
f64 live_pump(f64 now) {
    if (!app.live || !app.live->v.n || !app.prof.set.sidebar)
        return INFINITY;
    Win* w       = NULL;
    Folder* to   = live_place(app.live->go, &w);
    app.live->go = 0;
    if (to && !space_shut(to->space)) {
        plat_window_raise(w);
        folder_go(w, to);
    }
    LiveFetch* f = &app.live->now;
    if (f->id && shut_away(f->id))
        live_cancel();
    if (f->id && (f->over || f->cut || now > f->began + LONGEST)) {
        if (!f->over && !f->cut)
            f->status = -1;
        finish();
    }
    f64 next = fill_all() ? INFINITY : now + 300;
    if (app.live->stale)
        refresh_pages();
    if (f->id)
        return MIN(next, f->began + LONGEST + 1);
    f64 turn = next_turn();
    if (f->id)
        return MIN(next, f->began + LONGEST + 1);
    return MIN(next, now + (turn - wall_ms()));
}

/**
 * Ask for the feed of a folder as soon as that may be.
 * @param l (LiveFolder*)
 * @return (void)
 */
void live_ask(LiveFolder* l) {
    if (app.live->now.id != l->id)
        l->wanted = true;
    plat_wake();
}
