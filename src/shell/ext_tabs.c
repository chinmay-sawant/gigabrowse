#include "ext.h"
#include "window_priv.h"
#include <stdarg.h>
#include <stdio.h>

enum { WINDOW_NONE = -1, WINDOW_CURRENT = -2 };

typedef struct Seen {
    int id, win, index;
    u64 url, title;
    u32 doc;
    bool active, pinned, loading, asleep;
} Seen;

typedef struct SeenWin {
    const Win* w;
    int id;
    bool key;
} SeenWin;

static struct {
    VEC(Seen) tabs;
    VEC(SeenWin) wins;
    int next_win, focused;
    bool begun;
} seen = {.next_win = 1, .focused = WINDOW_NONE};

/**
 * Return the number of a window.
 * @param w (const Win*) may be NULL
 * @return (int) never used again after it is closed
 */
int win_id(const Win* w) {
    for (size_t i = 0; i < seen.wins.n; i++)
        if (seen.wins.p[i].w == w)
            return seen.wins.p[i].id;
    if (!w)
        return WINDOW_NONE;
    vec_push(&seen.wins, (SeenWin){w, seen.next_win++, w->key});
    return seen.next_win - 1;
}

/**
 * Find the window that an extension names.
 * @param from (const ExtCall*) for the current window
 * @param id (f64)
 * @return (Win*) or NULL
 */
static Win* win_named(const ExtCall* from, f64 id) {
    Win* w = NULL;
    if (id == WINDOW_CURRENT) {
        tab_by_id(from->from->tab, &w);
        return w ? w : app.wins.n ? app_front() : NULL;
    }
    for (size_t i = 0; i < app.wins.n; i++)
        if ((f64)win_id(app.wins.p[i]) == id)
            w = app.wins.p[i];
    return w;
}

/**
 * Tell whether an extension may know the address and the title of a tab.
 * @param e (const Ext*)
 * @param t (const Tab*)
 * @return (bool)
 */
bool ext_sees(const Ext* e, const Tab* t) {
    Url u;
    if (!ext_knows(t))
        return false;
    if (ext_has(e, EP_TABS))
        return ext_allowed(e, str_c(t->url)) || !is_web_url(str_c(t->url));
    if (!ext_allowed(e, str_c(t->url)) || !url_parse(str_c(t->url), NULL, &u))
        return false;
    bool may = ext_may(e, &u) || (url_is_extension(&u) && str_eq(u.host, str_c(e->id)));
    for (size_t i = 0; i < e->visits.n && !may; i++)
        may = e->visits.p[i].tab == t->id && str_eq(str_c(e->visits.p[i].host), u.host);
    url_free(&u);
    return may;
}

/**
 * The user used an extension in a tab: with activeTab it may do there what it wants until the tab
 * goes to another site.
 * @param e (Ext*)
 * @param t (Tab*)
 * @return (void)
 */
void ext_visit(Ext* e, Tab* t) {
    Url u;
    if (!ext_has(e, EP_ACTIVE_TAB) || !url_parse(str_c(t->url), NULL, &u))
        return;
    for (size_t i = e->visits.n; i-- > 0;)
        if (e->visits.p[i].tab == t->id) {
            free(e->visits.p[i].host);
            vec_remove(&e->visits, i);
        }
    vec_push(&e->visits, (ExtVisit){t->id, str_dupz(u.host)});
    url_free(&u);
}

/**
 * Forget what extensions keep for a tab.
 * @param tab (int)
 * @return (void)
 */
void ext_tab_gone(int tab) {
    ext_ask_gone(tab);
    for (size_t i = 0; i < exts.n; i++) {
        Ext* e = exts.p[i];
        for (size_t k = e->visits.n; k-- > 0;)
            if (e->visits.p[k].tab == tab) {
                free(e->visits.p[k].host);
                vec_remove(&e->visits, k);
            }
        for (size_t k = e->faces.n; k-- > 0;)
            if (e->faces.p[k].tab == tab && tab) {
                ExtFace f = e->faces.p[k];
                free(f.badge);
                free(f.title);
                free(f.popup);
                surface_free(f.icon);
                vec_remove(&e->faces, k);
            }
    }
}

/**
 * Append a tab, with what an extension may know of it.
 * @param e (const Ext*)
 * @param t (const Tab*)
 * @param b (Buf*)
 * @return (void)
 */
void tab_json(const Ext* e, const Tab* t, Buf* b) {
    const Win* w      = t->win;
    const bool active = w && w->tabs.n && w->tabs.p[w->active] == t;
    buf_printf(b,
               "{\"id\":%d,\"index\":%d,\"windowId\":%d,\"active\":%s,\"highlighted\":%s,"
               "\"selected\":%s,\"pinned\":%s,\"discarded\":%s,\"incognito\":false,"
               "\"audible\":false,\"autoDiscardable\":true,\"groupId\":-1,"
               "\"mutedInfo\":{\"muted\":false},\"status\":\"%s\",\"width\":%d,\"height\":%d",
               t->id, w ? tabs_find(w, t) : 0, win_id(w), active ? "true" : "false",
               active ? "true" : "false", active ? "true" : "false", t->pinned ? "true" : "false",
               t->page ? "false" : "true",
               t->loading ? "loading"
               : t->page  ? "complete"
                          : "unloaded",
               t->pw, t->ph);
    if (ext_sees(e, t)) {
        json_field(b, "url", str_c(t->url));
        json_field(b, "title", str_c(t->title));
        if (t->pending)
            json_field(b, "pendingUrl", str_c(t->pending));
    }
    buf_putc(b, '}');
}

/**
 * Append a window.
 * @param e (const Ext*)
 * @param w (const Win*)
 * @param tabs (bool) with its tabs
 * @param b (Buf*)
 * @return (void)
 */
static void win_json(const Ext* e, const Win* w, bool tabs, Buf* b) {
    Rect r = {0, 0, w->w, w->h};
    plat_window_frame((Win*)w, &r);
    buf_printf(b,
               "{\"id\":%d,\"focused\":%s,\"top\":%.0f,\"left\":%.0f,\"width\":%.0f,"
               "\"height\":%.0f,\"incognito\":false,\"type\":\"normal\",\"state\":\"%s\","
               "\"alwaysOnTop\":false",
               win_id(w), w->key && w == app.front ? "true" : "false", (f64)r.y, (f64)r.x, (f64)r.w,
               (f64)r.h, w->fullscreen ? "fullscreen" : "normal");
    if (tabs) {
        buf_puts(b, S(",\"tabs\":["));
        int n = 0;
        for (size_t i = 0; i < w->tabs.n; i++)
            if (ext_knows(w->tabs.p[i])) {
                buf_puts(b, n++ ? S(",") : S(""));
                tab_json(e, w->tabs.p[i], b);
            }
        buf_putc(b, ']');
    }
    buf_putc(b, '}');
}

/**
 * Reply with a tab.
 * @param c (const ExtCall*)
 * @param t (const Tab*) NULL: undefined
 * @return (void)
 */
static void done_tab(const ExtCall* c, const Tab* t) {
    Buf b = {0};
    if (t)
        tab_json(c->e, t, &b);
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * Return the tab that a call is about: the one it names, or the active one.
 * @param c (const ExtCall*) fails when there is none
 * @param j (const Json*) NULL for the active tab
 * @param w (Win**)
 * @return (Tab*) or NULL
 */
static Tab* tab_arg(const ExtCall* c, const Json* j, Win** w) {
    if (!j) {
        *w = win_named(c, WINDOW_CURRENT);
        if (!*w || !(*w)->tabs.n)
            return NULL;
        if (!ext_knows(win_base(*w)))
            call_fail(c, "No active tab.");
        return ext_knows(win_base(*w)) ? win_base(*w) : NULL;
    }
    Tab* t = j->number > 0 && j->number < 2e9 ? tab_by_id((int)j->number, w) : NULL;
    if (!t)
        call_fail(c, "No tab with id: %.0f.", j->number);
    return t;
}

/**
 * Work out where an address leads that a script gives, and refuse what it may not open.
 * @param e (const Ext*)
 * @param url (Str) relative ones are files of the extension
 * @param out (Buf*)
 * @return (bool)
 */
bool ext_url(const Ext* e, Str url, Buf* out) {
    Buf base = {0};
    Url b, u;
    buf_printf(&base, "chrome-extension://%s/", e->id);
    bool ok = url_parse(buf_str(&base), NULL, &b);
    if (ok && (ok = url_parse(url, &b, &u))) {
        ok = str_eq(u.scheme, S("http")) || str_eq(u.scheme, S("https")) ||
             (url_is_extension(&u) && str_eq(u.host, str_c(e->id))) ||
             str_eq(u.href, S("about:blank")) || str_eq(u.href, S("about:newtab")) ||
             str_eq(u.scheme, S("data"));
        buf_puts(out, u.href);
        url_free(&u);
        url_free(&b);
    }
    buf_free(&base);
    return ok;
}

/**
 * Tell whether a tab is one that a filter of tabs.query asks for.
 * @param e (const Ext*)
 * @param f (const Json*) the filter
 * @param urls (const ExtPatterns*) of the filter
 * @param t (const Tab*)
 * @param index (size_t)
 * @return (bool)
 */
static bool tab_fits(const Ext* e, const Json* f, const ExtPatterns* urls, const Tab* t,
                     size_t index) {
    static const char* const flags[] = {"active",    "highlighted", "pinned",
                                        "discarded", "audible",     "muted"};
    const bool active                = index == (size_t)t->win->active;
    const bool is[]                  = {active, active, t->pinned, !t->page, false, false};
    Str status = json_text(f, "status"), title = json_text(f, "title");
    Str now = t->loading ? S("loading") : t->page ? S("complete") : S("unloaded");
    for (size_t n = 0; n < ARRAY_LEN(flags); n++)
        if (json_get(f, flags[n]) && json_true(f, flags[n]) != is[n])
            return false;
    if ((status.n && !str_eq(status, now)) || json_num(f, "index", (f64)index) != (f64)index)
        return false;
    const bool by_url = json_get(f, "url") != NULL;
    if (!by_url && !title.n)
        return true;
    if (!ext_sees(e, t) || (title.n && !glob_fits(title, str_c(t->title), false)))
        return false;
    Url u;
    if (!by_url)
        return true;
    if (!url_parse(str_c(t->url), NULL, &u))
        return false;
    const bool fits = patterns_fit(urls, &u);
    url_free(&u);
    return fits;
}

/**
 * tabs.query(filter).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_query(ExtCall* c) {
    const Json *f = call_arg(c, 0), *url = json_get(f, "url"), *id = json_get(f, "windowId");
    const Win* only  = NULL;
    ExtPatterns urls = {0};
    ExtPattern p;
    Buf b = {0};
    if (id)
        only = win_named(c, id->number);
    else if (json_true(f, "currentWindow"))
        only = win_named(c, WINDOW_CURRENT);
    else if (json_true(f, "lastFocusedWindow") && app.wins.n)
        only = app_front();
    patterns_read(url, &urls);
    if (url && url->type == JSON_STRING && pattern_parse(url->text, &p))
        vec_push(&urls, p);
    buf_putc(&b, '[');
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n && ((!id && !only) || w == only); k++)
            if (ext_knows(w->tabs.p[k]) && tab_fits(c->e, f, &urls, w->tabs.p[k], k)) {
                buf_puts(&b, b.n > 1 ? S(",") : S(""));
                tab_json(c->e, w->tabs.p[k], &b);
            }
    }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    vec_free(&urls);
    buf_free(&b);
}

/**
 * tabs.get(id).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_get(ExtCall* c) {
    Win* w;
    const Tab* t = tab_arg(c, call_arg(c, 0), &w);
    if (t)
        done_tab(c, t);
}

/**
 * tabs.getCurrent().
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_current(ExtCall* c) {
    done_tab(c, c->from->role == ROLE_TAB ? tab_by_id(c->from->tab, NULL) : NULL);
}

/**
 * tabs.create(properties).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_create(ExtCall* c) {
    const Json* o = call_arg(c, 0);
    Str url       = json_text(o, "url");
    Buf to        = {0};
    Win* w        = win_named(c, json_num(o, "windowId", WINDOW_CURRENT));
    if (url.n && !ext_url(c->e, url, &to))
        call_fail(c, "An extension may not open this address.");
    else if (!w)
        call_fail(c, "No such window.");
    else {
        const Json* active = json_get(o, "active");
        const Json* chosen = active ? active : json_get(o, "selected");
        if (json_true(o, "active") && w->peek)
            peek_close(w);
        Tab* t = win_open(w, buf_str(&to), !chosen || chosen->number != 0,
                          (int)CLAMP(json_num(o, "index", -1), -1, 1e6));
        if (t && json_true(o, "pinned"))
            tab_pin(t, true);
        done_tab(c, t);
    }
    buf_free(&to);
}

/**
 * Send a tab to an address.
 * @param t (Tab*)
 * @param url (Str)
 * @return (void)
 */
static void tab_go(Tab* t, Str url) {
    set_z(&t->pending, url);
    t->addr_dirty = false;
    addr_sync(t);
    if (!t->page)
        set_z(&t->url, url);
    tab_ensure(t);
    if (t->win && t->page)
        PG(page_navigate(t->page, url));
    if (t->win)
        win_dirty(t->win, DIRTY_UI);
}

/**
 * tabs.update(id?, properties).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_update(ExtCall* c) {
    const Json* first = c->args ? c->args->child : NULL;
    const bool named  = first && first->type != JSON_OBJECT;
    const Json* o     = named ? first->next : first;
    Str url           = json_text(o, "url");
    Win* w;
    Tab* t = tab_arg(c, named ? call_arg(c, 0) : NULL, &w);
    Buf to = {0};
    if (!t)
        return;
    if (url.n && !ext_url(c->e, url, &to)) {
        call_fail(c, "An extension may not open this address.");
        buf_free(&to);
        return;
    }
    if (json_get(o, "pinned") && json_true(o, "pinned") != t->pinned)
        tab_pin(t, !t->pinned);
    if (url.n)
        tab_go(t, buf_str(&to));
    if (t->win && (json_true(o, "active") || json_true(o, "highlighted")))
        win_select(t->win, tabs_find(t->win, t));
    done_tab(c, t->win ? t : NULL);
    buf_free(&to);
}

/**
 * Call fn for each tab of an argument that is a number or a list of them.
 * @param c (const ExtCall*)
 * @param fn (void (*)(const ExtCall* c, Win* w, Tab* t))
 * @return (void)
 */
static void each_tab(const ExtCall* c, void (*fn)(const ExtCall* c, Win* w, Tab* t)) {
    const Json* j = call_arg(c, 0);
    j             = j && j->type == JSON_ARRAY ? j->child : j;
    for (; j; j = j->next) {
        Win* w = NULL;
        Tab* t = j->type == JSON_NUMBER && j->number > 0 && j->number < 2e9
                     ? tab_by_id((int)j->number, &w)
                     : NULL;
        if (t)
            fn(c, w, t);
    }
}

/**
 * Close a tab.
 * @param c (const ExtCall*)
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void close_one(const ExtCall* c, Win* w, Tab* t) {
    UNUSED(c);
    win_close_tab(w, tabs_find(w, t));
}

/**
 * tabs.remove(ids).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_remove(ExtCall* c) {
    each_tab(c, close_one);
    call_done(c, S(""));
}

/**
 * Move a tab inside its window or into another one.
 * @param c (const ExtCall*)
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void move_one(const ExtCall* c, Win* w, Tab* t) {
    const Json* o    = call_arg(c, 1);
    Win* to          = json_get(o, "windowId") ? win_named(c, json_num(o, "windowId", -1)) : w;
    int at           = (int)CLAMP(json_num(o, "index", -1), -1, 1e6);
    const bool other = to != w;
    if (!to || t->split || t->fav ||
        (other && (w->tabs.n < 2 || t->folder || to->cover || space_jar(to->space) != t->jar)))
        return;
    Tab* active = w->tabs.p[w->active];
    if (to != w && active == t)
        win_select(w, tabs_step(w, 1));
    if (t->win != w || w->closing || to->closing)
        return;
    active = w->tabs.p[w->active];
    vec_remove(&w->tabs, (size_t)tabs_find(w, t));
    w->active = active == t ? 0 : tabs_find(w, active);
    t->win    = to;
    t->space  = to->space;
    tab_insert(to, t, at);
    if (active == t)
        w->active = tabs_find(w, t);
    chrome_layout(w);
    win_dirty(w, DIRTY_UI);
    win_dirty(to, DIRTY_UI);
    session_touch();
}

/**
 * tabs.move(ids, {index, windowId?}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_move(ExtCall* c) {
    Win* w;
    const Json* j = call_arg(c, 0);
    each_tab(c, move_one);
    done_tab(c, j && j->type == JSON_NUMBER ? tab_by_id((int)j->number, &w) : NULL);
}

/**
 * tabs.reload(id?, {bypassCache?}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_reload(ExtCall* c) {
    const Json* first = call_arg(c, 0);
    const bool named  = first && first->type == JSON_NUMBER;
    Win* w;
    Tab* t = tab_arg(c, named ? first : NULL, &w);
    if (!t)
        return;
    if (t->page)
        PG(page_reload(t->page, json_true(call_arg(c, named), "bypassCache")));
    else
        tab_ensure(t);
    call_done(c, S(""));
}

/**
 * tabs.duplicate(id).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_duplicate(ExtCall* c) {
    Win* w;
    Tab* t = tab_arg(c, call_arg(c, 0), &w);
    if (t)
        done_tab(c, win_open(w, str_c(t->url), true, tabs_find(w, t) + 1));
}

/**
 * tabs.goBack(id?) and tabs.goForward(id?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_go(ExtCall* c) {
    const int by = str_eq(c->name, S("tabs.goBack")) ? -1 : 1;
    Win* w;
    Tab* t = tab_arg(c, call_arg(c, 0), &w);
    if (!t)
        return;
    if (!t->page || !page_can_go(t->page, by)) {
        call_fail(c, "Cannot find a next page in history.");
        return;
    }
    PG(page_go(t->page, by));
    call_done(c, S(""));
}

/**
 * tabs.discard(id?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_discard(ExtCall* c) {
    Win* w;
    Tab* t = tab_arg(c, call_arg(c, 0), &w);
    if (t && tab_may_sleep(t))
        tab_sleep(t);
    if (t)
        done_tab(c, t);
}

/**
 * tabs.highlight({tabs, windowId?}): the first of them is shown.
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_highlight(ExtCall* c) {
    const Json *o = call_arg(c, 0), *t = json_get(o, "tabs");
    Win* w = win_named(c, json_num(o, "windowId", WINDOW_CURRENT));
    Buf b  = {0};
    t      = t && t->type == JSON_ARRAY ? t->child : t;
    if (w && t && t->number >= 0 && t->number < (f64)w->tabs.n)
        win_select(w, (int)t->number);
    if (w)
        win_json(c->e, w, true, &b);
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * tabs.getZoom(id?), tabs.setZoom(id?, factor) and the settings of zoom, which are fixed.
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_zoom(ExtCall* c) {
    const bool set    = str_eq(c->name, S("tabs.setZoom"));
    const Json* first = c->args ? c->args->child : NULL;
    const bool named  = first && (!set || first->next) && first->type == JSON_NUMBER;
    Win* w;
    Tab* t = tab_arg(c, named ? first : NULL, &w);
    Buf b  = {0};
    if (!t)
        return;
    if (set) {
        const Json* f = named ? first->next : call_arg(c, 0);
        if (t->page && f && f->number > 0)
            PG(page_set_zoom(t->page, (f32)CLAMP(f->number, 0.25, 5.0)));
        else if (t->page)
            PG(page_set_zoom(t->page, 1));
        win_dirty(w, DIRTY_PAGES);
    } else if (str_eq(c->name, S("tabs.getZoom")))
        buf_printf(&b, "%g", t->page ? (f64)page_zoom(t->page) : 1.0);
    else
        buf_puts(&b,
                 S("{\"mode\":\"automatic\",\"scope\":\"per-origin\",\"defaultZoomFactor\":1}"));
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * tabs.captureVisibleTab(window?, {format, quality}?): a data: address of a picture.
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_capture(ExtCall* c) {
    const Json* first = call_arg(c, 0);
    const bool named  = first && first->type == JSON_NUMBER;
    const Json* o     = named ? call_arg(c, 1) : first;
    const bool png    = str_eq(json_text(o, "format"), S("png"));
    Win* w            = win_named(c, named ? first->number : WINDOW_CURRENT);
    Tab* t            = w && w->tabs.n && ext_knows(win_base(w)) ? win_base(w) : NULL;
    Url u;
    bool may = false;
    if (t && t->page && url_parse(str_c(t->url), NULL, &u)) {
        for (size_t i = 0; i < c->e->hosts.n; i++)
            may |= pattern_everywhere(&c->e->hosts.p[i]) && ext_may(c->e, &u);
        for (size_t i = 0; i < c->e->visits.n; i++)
            may |= c->e->visits.p[i].tab == t->id && str_eq(str_c(c->e->visits.p[i].host), u.host);
        may &= ext_allowed(c->e, str_c(t->url));
        url_free(&u);
    }
    if (!may) {
        call_fail(c, "The extension has no access to this page.");
        return;
    }
    f32 vw, vh, dpr;
    page_viewport(t->page, &vw, &vh, &dpr);
    Surface* s =
        surface_new((int)(vw * page_zoom(t->page) * dpr), (int)(vh * page_zoom(t->page) * dpr));
    Buf data = {0}, b = {0};
    if (s) {
        PG(page_paint(t->page, s));
        if (png)
            png_encode(s, &data);
        else
            jpeg_encode(s, (int)CLAMP(json_num(o, "quality", 92), 1, 100), &data);
        surface_free(s);
        page_mark_dirty(t->page);
    }
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    buf_printf(&b, "\"data:image/%s;base64,", png ? "png" : "jpeg");
    for (size_t i = 0; i < data.n; i += 3) {
        const u32 v = (u32)(u8)data.p[i] << 16 |
                      (i + 1 < data.n ? (u32)(u8)data.p[i + 1] << 8 : 0) |
                      (i + 2 < data.n ? (u32)(u8)data.p[i + 2] : 0);
        for (size_t k = 0; k < 4; k++)
            buf_putc(&b, i + k > data.n ? '=' : digits[v >> (18 - 6 * k) & 63]);
    }
    buf_putc(&b, '"');
    call_done(c, buf_str(&b));
    buf_free(&b);
    buf_free(&data);
}

/**
 * tabs.detectLanguage(id?): what is not known.
 * @param c (ExtCall*)
 * @return (void)
 */
static void tabs_language(ExtCall* c) { call_done(c, S("\"und\"")); }

/**
 * windows.get(id, info?), getCurrent(info?), getLastFocused(info?), getAll(info?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void windows_get(ExtCall* c) {
    const bool one = str_eq(c->name, S("windows.get")), all = str_eq(c->name, S("windows.getAll"));
    const bool tabs = json_true(call_arg(c, one), "populate");
    const Json* id  = one ? call_arg(c, 0) : NULL;
    Buf b           = {0};
    Win* w          = win_named(c, id ? id->number : WINDOW_CURRENT);
    if (!all && !w) {
        call_fail(c, "No such window.");
        return;
    }
    buf_puts(&b, all ? S("[") : S(""));
    for (size_t i = 0; i < app.wins.n && all; i++) {
        buf_puts(&b, i ? S(",") : S(""));
        win_json(c->e, app.wins.p[i], tabs, &b);
    }
    if (!all)
        win_json(c->e, w, tabs, &b);
    buf_puts(&b, all ? S("]") : S(""));
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * windows.create({url, tabId, ...}): a normal window; popups are, too.
 * @param c (ExtCall*)
 * @return (void)
 */
static void windows_create(ExtCall* c) {
    const Json *o = call_arg(c, 0), *url = json_get(o, "url");
    const Json* x = url && url->type == JSON_ARRAY ? url->child : url;
    Rect r        = {(f32)CLAMP(json_num(o, "left", 80), -9999, 9999),
                     (f32)CLAMP(json_num(o, "top", 80), -9999, 9999),
                     (f32)CLAMP(json_num(o, "width", 1200), 500, 4000),
                     (f32)CLAMP(json_num(o, "height", 800), 400, 3000)};
    Buf b         = {0};
    for (const Json* y = x; y; y = url->type == JSON_ARRAY ? y->next : NULL) {
        b.n = 0;
        if (!ext_url(c->e, y->text, &b)) {
            call_fail(c, "An extension may not open this address.");
            buf_free(&b);
            return;
        }
    }
    Win* w = win_new(json_get(o, "width") ? &r : NULL, !x);
    for (; x; x = url->type == JSON_ARRAY ? x->next : NULL) {
        b.n = 0;
        ext_url(c->e, x->text, &b);
        win_open(w, buf_str(&b), true, -1);
    }
    b.n = 0;
    win_json(c->e, w, true, &b);
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * windows.update(id, {focused}): it can come to the front.
 * @param c (ExtCall*)
 * @return (void)
 */
static void windows_update(ExtCall* c) {
    const Json* id = call_arg(c, 0);
    Win* w         = win_named(c, id ? id->number : WINDOW_CURRENT);
    Buf b          = {0};
    if (!w) {
        call_fail(c, "No such window.");
        return;
    }
    win_json(c->e, w, false, &b);
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * windows.remove(id).
 * @param c (ExtCall*)
 * @return (void)
 */
static void windows_remove(ExtCall* c) {
    const Json* id = call_arg(c, 0);
    Win* w         = id ? win_named(c, id->number) : NULL;
    if (w)
        plat_window_close(w);
    call_done(c, S(""));
}

/**
 * Fire an event with a tab in it at all extensions, each with what it may know.
 * @param event (const char*)
 * @param before (const char*) JSON of the arguments that come first, each with a comma
 * @param t (const Tab*)
 * @param s (const Seen*) for tabs.onUpdated: what the tab was; or NULL
 * @return (void)
 */
static void fire_tab(const char* event, const char* before, const Tab* t, const Seen* s) {
    for (size_t i = 0; i < exts.n; i++) {
        Ext* e = exts.p[i];
        Buf b  = {0};
        if (!e->on)
            continue;
        buf_printf(&b, "[%s", before);
        if (s) {
            const bool sees = ext_sees(e, t), url = s->url != str_hash(str_c(t->url));
            buf_putc(&b, '{');
            if (s->loading != t->loading || url || (t->page && s->doc != page_document_id(t->page)))
                json_field(&b, "status", t->loading ? S("loading") : S("complete"));
            if (sees && url)
                json_field(&b, "url", str_c(t->url));
            if (sees && s->title != str_hash(str_c(t->title)))
                json_field(&b, "title", str_c(t->title));
            if (s->pinned != t->pinned)
                buf_printf(&b, "%s\"pinned\":%s", b.p[b.n - 1] == '{' ? "" : ",",
                           t->pinned ? "true" : "false");
            if (s->asleep == (t->page != NULL))
                buf_printf(&b, "%s\"discarded\":%s", b.p[b.n - 1] == '{' ? "" : ",",
                           t->page ? "false" : "true");
            buf_puts(&b, S("},"));
        }
        tab_json(e, t, &b);
        buf_putc(&b, ']');
        if (!s || str_find(buf_str(&b), S(",{},")) < 0)
            ext_fire(e, str_c(event), buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Fire an event without secrets at all extensions.
 * @param event (const char*)
 * @param fmt (const char*) printf format of the arguments in JSON
 * @return (void)
 */
static void PRINTF_LIKE(2, 3) fire_plain(const char* event, const char* fmt, ...) {
    char args[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(args, sizeof args, fmt, ap);
    va_end(ap);
    ext_fire_all(str_c(event), EP__N, str_c(args));
}

/**
 * Compare a tab with what it was and tell extensions.
 * @param w (const Win*)
 * @param index (int)
 * @param t (const Tab*)
 * @param fires (bool) false at the first look
 * @return (Seen) what it is now
 */
static Seen tab_watch(const Win* w, int index, const Tab* t, bool fires) {
    const Seen now  = {.id      = t->id,
                       .win     = win_id(w),
                       .index   = index,
                       .url     = str_hash(str_c(t->url)),
                       .title   = str_hash(str_c(t->title)),
                       .doc     = t->page ? page_document_id(t->page) : 0,
                       .active  = index == w->active,
                       .pinned  = t->pinned,
                       .loading = t->loading,
                       .asleep  = !t->page};
    const Seen* old = NULL;
    char id[32];
    for (size_t i = 0; i < seen.tabs.n && !old; i++)
        if (seen.tabs.p[i].id == t->id)
            old = &seen.tabs.p[i];
    if (!fires)
        return now;
    snprintf(id, sizeof id, "%d,", t->id);
    if (!old)
        fire_tab("tabs.onCreated", "", t, NULL);
    else if (old->url != now.url || old->title != now.title || old->pinned != now.pinned ||
             old->loading != now.loading || old->asleep != now.asleep ||
             (old->doc != now.doc && now.doc))
        fire_tab("tabs.onUpdated", id, t, old);
    if (old && old->win != now.win) {
        fire_plain("tabs.onDetached", "[%d,{\"oldWindowId\":%d,\"oldPosition\":%d}]", t->id,
                   old->win, old->index);
        fire_plain("tabs.onAttached", "[%d,{\"newWindowId\":%d,\"newPosition\":%d}]", t->id,
                   now.win, index);
    }
    if (now.active && (!old || !old->active || old->win != now.win)) {
        fire_plain("tabs.onActivated", "[{\"tabId\":%d,\"windowId\":%d}]", t->id, now.win);
        fire_plain("tabs.onHighlighted", "[{\"tabIds\":[%d],\"windowId\":%d}]", t->id, now.win);
    }
    return now;
}

/**
 * Tell extensions of the tabs that are gone, and of those that have another place among the same
 * tabs.
 * @param now (const Seen*)
 * @param n (size_t)
 * @return (void)
 */
static void gone_watch(const Seen* now, size_t n) {
    bool same = seen.tabs.n == n, told = false;
    for (size_t i = 0; i < seen.tabs.n; i++) {
        const Seen* old = &seen.tabs.p[i];
        const Seen* is  = NULL;
        for (size_t k = 0; k < n && !is; k++)
            is = now[k].id == old->id ? &now[k] : NULL;
        same &= is && is->win == old->win;
        if (is)
            continue;
        bool closing = true;
        for (size_t k = 0; k < n; k++)
            closing &= now[k].win != old->win;
        fire_plain("tabs.onRemoved", "[%d,{\"windowId\":%d,\"isWindowClosing\":%s}]", old->id,
                   old->win, closing ? "true" : "false");
        ext_tab_gone(old->id);
    }
    for (size_t i = 0; same && !told && i < n; i++)
        for (size_t k = 0; k < n && !told; k++)
            if (seen.tabs.p[k].id == now[i].id && seen.tabs.p[k].index != now[i].index) {
                told = true;
                fire_plain("tabs.onMoved", "[%d,{\"windowId\":%d,\"fromIndex\":%d,\"toIndex\":%d}]",
                           now[i].id, now[i].win, seen.tabs.p[k].index, now[i].index);
            }
}

/**
 * Tell extensions of windows that came, went or got the focus.
 * @param fires (bool)
 * @return (void)
 */
static void windows_watch(bool fires) {
    int focused = WINDOW_NONE;
    for (size_t i = 0; i < app.wins.n; i++) {
        const int next = seen.next_win, id = win_id(app.wins.p[i]);
        focused = app.wins.p[i]->key && app.wins.p[i] == app.front ? id : focused;
        for (size_t k = 0; fires && id == next && k < exts.n; k++) {
            Buf b = {0};
            buf_putc(&b, '[');
            win_json(exts.p[k], app.wins.p[i], false, &b);
            buf_putc(&b, ']');
            if (exts.p[k]->on)
                ext_fire(exts.p[k], S("windows.onCreated"), buf_str(&b));
            buf_free(&b);
        }
    }
    for (size_t i = seen.wins.n; i-- > 0;) {
        size_t k = 0;
        while (k < app.wins.n && app.wins.p[k] != seen.wins.p[i].w)
            k++;
        if (k < app.wins.n)
            continue;
        if (fires)
            fire_plain("windows.onRemoved", "[%d]", seen.wins.p[i].id);
        vec_remove(&seen.wins, i);
    }
    if (fires && focused != seen.focused)
        fire_plain("windows.onFocusChanged", "[%d]", focused);
    seen.focused = focused;
}

/**
 * Look at all tabs and windows and tell extensions what is different since the last time.
 * @return (void)
 */
void tabs_watch(void) {
    VEC(Seen) now    = {0};
    const bool fires = seen.begun;
    windows_watch(fires);
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            if (ext_knows(app.wins.p[i]->tabs.p[k]))
                vec_push(&now, tab_watch(app.wins.p[i], (int)k, app.wins.p[i]->tabs.p[k], fires));
    if (fires)
        gone_watch(now.p, now.n);
    vec_free(&seen.tabs);
    seen.tabs.p   = now.p;
    seen.tabs.n   = now.n;
    seen.tabs.cap = now.cap;
    seen.begun    = true;
}

/**
 * Forget the tabs.
 * @return (void)
 */
void tabs_watch_end(void) {
    vec_free(&seen.tabs);
    vec_free(&seen.wins);
    seen.begun = false;
}

const ExtApiRow api_tabs[] = {
    {"tabs.query", 0, false, tabs_query},
    {"tabs.get", 0, false, tabs_get},
    {"tabs.getCurrent", 0, false, tabs_current},
    {"tabs.create", 0, false, tabs_create},
    {"tabs.update", 0, false, tabs_update},
    {"tabs.remove", 0, false, tabs_remove},
    {"tabs.move", 0, false, tabs_move},
    {"tabs.reload", 0, false, tabs_reload},
    {"tabs.duplicate", 0, false, tabs_duplicate},
    {"tabs.goBack", 0, false, tabs_go},
    {"tabs.goForward", 0, false, tabs_go},
    {"tabs.discard", 0, false, tabs_discard},
    {"tabs.highlight", 0, false, tabs_highlight},
    {"tabs.getZoom", 0, false, tabs_zoom},
    {"tabs.setZoom", 0, false, tabs_zoom},
    {"tabs.getZoomSettings", 0, false, tabs_zoom},
    {"tabs.setZoomSettings", 0, false, tabs_zoom},
    {"tabs.captureVisibleTab", 0, false, tabs_capture},
    {"tabs.detectLanguage", 0, false, tabs_language},
    {"windows.get", 0, false, windows_get},
    {"windows.getAll", 0, false, windows_get},
    {"windows.getCurrent", 0, false, windows_get},
    {"windows.getLastFocused", 0, false, windows_get},
    {"windows.create", 0, false, windows_create},
    {"windows.update", 0, false, windows_update},
    {"windows.remove", 0, false, windows_remove},
    {NULL, 0, false, NULL},
};
