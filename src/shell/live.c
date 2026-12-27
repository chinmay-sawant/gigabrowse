#include "live.h"
#include "same.h"
#include "shelf.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define FILE_NAME "live"

/**
 * Return the live folder with an id.
 * @param id (int)
 * @return (LiveFolder*) or NULL
 */
LiveFolder* live_by_id(int id) {
    for (size_t i = 0; id && app.live && i < app.live->v.n; i++)
        if (app.live->v.p[i]->id == id)
            return app.live->v.p[i];
    return NULL;
}

/**
 * Return the live folder that follows an address and is in a window, where it may be named.
 * @param url (Str)
 * @return (LiveFolder*) or NULL
 */
LiveFolder* live_by_url(Str url) {
    for (size_t i = 0; app.live && i < app.live->v.n; i++) {
        LiveFolder* l   = app.live->v.p[i];
        const Folder* f = str_eq(str_c(l->url), url) ? live_place(l->id, NULL) : NULL;
        if (f && !space_shut(f->space))
            return l;
    }
    return NULL;
}

/**
 * Return what fills a folder.
 * @param f (const Folder*)
 * @return (LiveFolder*) NULL for an ordinary one
 */
LiveFolder* live_of(const Folder* f) { return f ? live_by_id(f->live) : NULL; }

/**
 * Find a live folder in the open windows.
 * @param id (int)
 * @param w (Win**) its window; may be NULL
 * @return (Folder*) or NULL
 */
Folder* live_place(int id, Win** w) {
    for (size_t i = 0; id && i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->folders.list.n; k++)
            if (app.wins.p[i]->folders.list.p[k]->live == id) {
                if (w)
                    *w = app.wins.p[i];
                return app.wins.p[i]->folders.list.p[k];
            }
    return NULL;
}

/**
 * Return the id that a folder made from a record may have: none when its feed is not known, or when
 * another folder has it.
 * @param id (int)
 * @return (int)
 */
int live_join(int id) { return live_by_id(id) && !live_place(id, NULL) ? id : 0; }

/**
 * Note that something about the folders has changed, for the file and for the open pages.
 * @return (void)
 */
void live_touch(void) {
    app.live->changed = app.live->stale = true;
    app.live->told                      = NULL;
    session_touch();
}

/**
 * Free the entries of a list.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void items_free(LiveFolder* l) {
    for (size_t i = 0; i < l->items.n; i++) {
        free(l->items.p[i].url);
        free(l->items.p[i].title);
    }
    vec_free(&l->items);
}

/**
 * Free a live folder.
 * @param l (LiveFolder*)
 * @return (void)
 */
static void live_free(LiveFolder* l) {
    items_free(l);
    free(l->url);
    free(l->name);
    free(l->tag);
    free(l->modified);
    free(l->host);
    free(l);
}

/**
 * Make a live folder with nothing in it yet.
 * @param id (int)
 * @param url (Str)
 * @param name (Str)
 * @return (LiveFolder*)
 */
static LiveFolder* live_new(int id, Str url, Str name) {
    LiveFolder* l = xcalloc(1, sizeof *l);
    *l            = (LiveFolder){.id       = id,
                                 .url      = str_dupz(url),
                                 .name     = str_dupz(name),
                                 .every    = LIVE_DAY,
                                 .show     = 10,
                                 .tag      = str_dupz(S("")),
                                 .modified = str_dupz(S("")),
                                 .host     = str_dupz(S(""))};
    vec_push(&app.live->v, l);
    return l;
}

/**
 * Follow an address in a new folder below the pinned tabs of the space on show, and ask it for its
 * entries at once.
 * @param w (Win*) an ordinary window
 * @param url (Str)
 * @param name (Str) until the feed says what it is called
 * @return (LiveFolder*) NULL when there is no room for another folder
 */
LiveFolder* live_follow(Win* w, Str url, Str name) {
    if (!app.live || app.live->v.n >= LIVE_FOLDERS || w->folders.list.n >= FOLDER_LIMIT)
        return NULL;
    int id;
    do
        id = 1 + (int)random_below(1000000000);
    while (live_by_id(id));
    name   = folder_fit_name(name);
    Rows r = {0};
    rows_list(w, w->space, &r);
    Folder* f = folder_add(w, name.n ? name : S("Live Folder"), NULL, w->space, INT_MAX, false);
    f->live   = id;
    vec_push(&r, ((Row){f, NULL}));
    rows_apply(w, w->space, &r);
    vec_free(&r);
    folder_show(w, f);
    f->vx         = f->x;
    f->vy         = f->y;
    LiveFolder* l = live_new(id, url, str_c(f->name));
    for (size_t i = 0; i < app.live->v.n; i++)
        if (str_eq(url_host_of(str_c(app.live->v.p[i]->url)), url_host_of(url)))
            l->hold = MAX(l->hold, app.live->v.p[i]->hold);
    live_ask(l);
    live_touch();
    return l;
}

/**
 * Stop following a feed. Its folder stays as an ordinary one with all that is in it.
 * @param l (LiveFolder*) gone afterwards
 * @return (void)
 */
void live_stop(LiveFolder* l) {
    Win* w    = NULL;
    Folder* f = live_place(l->id, &w);
    if (app.live->now.id == l->id)
        live_cancel();
    if (f) {
        f->live = 0;
        win_dirty(w, DIRTY_UI);
    }
    for (size_t i = 0; i < app.live->v.n; i++)
        if (app.live->v.p[i] == l)
            vec_remove(&app.live->v, i);
    live_free(l);
    live_touch();
}

/**
 * Forget what sites have called their answers, as they could know this browser by that.
 * @return (void)
 */
void live_forget(void) {
    for (size_t i = 0; app.live && i < app.live->v.n; i++) {
        set_z(&app.live->v.p[i]->tag, S(""));
        set_z(&app.live->v.p[i]->modified, S(""));
        live_touch();
    }
}

/**
 * Tell what a tab is in its live folder.
 * @param t (const Tab*)
 * @return (EntryState) ENTRY_NONE for ordinary tabs, also in such a folder, and for kept ones
 */
EntryState live_state(const Tab* t) {
    return t->live && t->folder && t->folder->live == t->live ? t->entry_state : ENTRY_NONE;
}

/**
 * Tell whether a tab is an entry that is not loaded: closing it dismisses it.
 * @param t (const Tab*)
 * @return (bool)
 */
bool live_unopened(const Tab* t) { return live_state(t) != ENTRY_NONE && tab_off(t) && !t->split; }

/**
 * Count the entries of a live folder that are in a state.
 * @param f (const Folder*)
 * @param s (EntryState)
 * @return (int)
 */
static int count(const Folder* f, EntryState s) {
    int n = 0;
    Win* w;
    if (!f->live || live_place(f->live, &w) != f)
        return 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        n += w->tabs.p[i]->folder == f && live_state(w->tabs.p[i]) == s;
    return n;
}

/**
 * Count the new entries of a folder.
 * @param f (const Folder*)
 * @return (int) 0 for an ordinary one
 */
int live_new_in(const Folder* f) { return count(f, ENTRY_NEW); }

/**
 * Count the entries of a folder that the user has opened.
 * @param f (const Folder*)
 * @return (int) 0 for an ordinary one
 */
int live_opened_in(const Folder* f) { return count(f, ENTRY_OPENED); }

/**
 * Find an entry of a live folder.
 * @param l (const LiveFolder*)
 * @param key (u64)
 * @return (LiveItem*) or NULL
 */
static LiveItem* item_of(const LiveFolder* l, u64 key) {
    for (size_t i = 0; i < l->items.n; i++)
        if (l->items.p[i].key == key)
            return &l->items.p[i];
    return NULL;
}

/**
 * Find the tab of an entry in its folder.
 * @param w (const Win*)
 * @param f (const Folder*)
 * @param key (u64)
 * @return (Tab*) or NULL
 */
static Tab* tab_of(const Win* w, const Folder* f, u64 key) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->folder == f && w->tabs.p[i]->entry == key &&
            live_state(w->tabs.p[i]) != ENTRY_NONE)
            return w->tabs.p[i];
    return NULL;
}

/**
 * Take over what a feed says now. Entries that are not in it any more are remembered if they were
 * in the folder, so that a feed that brings them back does not bring back what was dismissed.
 * @param l (LiveFolder*)
 * @param f (const Feed*)
 * @return (void)
 */
void live_take(LiveFolder* l, const Feed* f) {
    LiveFolder was = *l;
    l->items.p     = NULL;
    l->items.n = l->items.cap = 0;
    for (size_t i = 0; i < f->items.n && i < LIVE_SHOWN; i++) {
        const FeedItem* x   = &f->items.p[i];
        const LiveItem* old = item_of(&was, x->key);
        vec_push(&l->items, ((LiveItem){.key    = x->key,
                                        .url    = str_dupz(str_c(x->url)),
                                        .title  = str_dupz(str_c(x->title)),
                                        .placed = old && old->placed}));
    }
    size_t n = l->items.n;
    for (size_t i = 0; i < was.items.n && l->items.n < n + LIVE_GONE; i++)
        if (was.items.p[i].placed && !item_of(l, was.items.p[i].key))
            vec_push(&l->items,
                     ((LiveItem){.key = was.items.p[i].key, .placed = true, .gone = true}));
    items_free(&was);
    l->fresh = true;
}

/**
 * Return how many entries of a feed its folder shows, the newest first.
 * @param l (const LiveFolder*)
 * @return (size_t)
 */
static size_t shown(const LiveFolder* l) {
    size_t n = 0;
    while (n < l->items.n && n < (size_t)l->show && !l->items.p[n].gone)
        n++;
    return n;
}

/**
 * Take the entries away that nobody has opened and that the feed no longer has, or has so far down
 * that they are not shown.
 * @param l (LiveFolder*)
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (void)
 */
static void drop_old(LiveFolder* l, Win* w, const Folder* f) {
    for (int i = (int)w->tabs.n; i-- > 0;) {
        Tab* t       = w->tabs.p[i];
        EntryState s = t->folder == f ? live_state(t) : ENTRY_NONE;
        if (s == ENTRY_NONE || s == ENTRY_OPENED || t->page || t->memo || t->split ||
            i == w->active)
            continue;
        LiveItem* x = item_of(l, t->entry);
        if (x && x < l->items.p + shown(l))
            continue;
        if (x)
            x->placed = false;
        win_drop_tab(w, i);
    }
}

/**
 * Make the tab of an entry, or bring the one that is there up to date.
 * @param w (Win*)
 * @param f (Folder*)
 * @param l (const LiveFolder*)
 * @param x (LiveItem*)
 * @param fresh (bool) it is new in the feed
 * @return (Tab*) a new one, in no list yet; else NULL
 */
static Tab* place_item(Win* w, Folder* f, const LiveFolder* l, LiveItem* x, bool fresh) {
    Tab* t = tab_of(w, f, x->key);
    if (t && t->entry_state != ENTRY_OPENED && !t->page && !t->memo) {
        Tab* h = same_home(t);
        set_z(&h->title, str_c(x->title));
        set_z(&t->home_title, str_c(x->title));
        set_z(&h->url, str_c(x->url));
        set_z(&t->home, str_c(x->url));
    }
    bool put  = !t && !x->placed;
    x->placed = true;
    if (!put)
        return NULL;
    t             = tab_make(w, str_c(x->url), str_c(x->title));
    t->pinned     = true;
    t->home       = str_dupz(str_c(x->url));
    t->home_title = str_dupz(str_c(x->title));
    tab_follow(t, &(Tab){.space = f->space, .jar = space_jar(f->space)});
    t->folder      = f;
    t->live        = l->id;
    t->seen        = SEEN_NEVER;
    t->entry       = x->key;
    t->entry_state = fresh ? ENTRY_NEW : ENTRY_PLAIN;
    return t;
}

/**
 * Put new tabs of a folder in front of those of the entries that come after them in the feed.
 * @param l (const LiveFolder*)
 * @param w (Win*)
 * @param f (Folder*)
 * @param made (Tab* const*) in the order of the feed, at the end of the folder now
 * @param n (size_t)
 * @return (void)
 */
static void sort_in(const LiveFolder* l, Win* w, Folder* f, Tab* const* made, size_t n) {
    Rows r = {0};
    rows_list(w, f->space, &r);
    for (size_t i = shown(l), k = n; k > 0 && i-- > 0;) {
        if (l->items.p[i].key != made[k - 1]->entry)
            continue;
        const Tab* next = NULL;
        for (size_t j = i + 1; !next && j < shown(l); j++)
            next = tab_of(w, f, l->items.p[j].key);
        for (size_t j = 0; !next && j < r.n; j++)
            next = r.p[j].t && r.p[j].f == f && live_state(r.p[j].t) == ENTRY_OPENED &&
                           item_of(l, r.p[j].t->entry) >= l->items.p + shown(l)
                       ? r.p[j].t
                       : NULL;
        size_t from = rows_find(&r, NULL, made[--k]), to = next ? rows_find(&r, NULL, next) : r.n;
        if (to < r.n && to != from)
            rows_move(&r, from, to, f);
    }
    rows_apply(w, f->space, &r);
    vec_free(&r);
}

/**
 * Put what the feed says into the folder: new entries come where they stand in the feed, old ones
 * leave unless they were opened, and all others stay where the user has put them.
 * @param l (LiveFolder*) its folder is in a window
 * @return (void)
 */
void live_fill(LiveFolder* l) {
    Win* w         = NULL;
    Folder* f      = live_place(l->id, &w);
    VEC(Tab*) made = {0};
    l->fresh       = false;
    if (!f)
        return;
    drop_old(l, w, f);
    size_t known = 0;
    for (size_t i = 0; i < shown(l); i++)
        known = l->items.p[i].placed ? i + 1 : known;
    for (size_t i = 0; i < shown(l); i++) {
        Tab* t = place_item(w, f, l, &l->items.p[i], l->filled && (i < known || !known));
        if (t)
            vec_push(&made, t);
    }
    if (made.n) {
        tabs_take(w, made.p, made.n);
        sort_in(l, w, f, made.p, made.n);
        chrome_layout(w);
    }
    for (size_t i = 0; i < made.n; i++) {
        made.p[i]->vx   = made.p[i]->tx;
        made.p[i]->vy   = made.p[i]->ty;
        made.p[i]->vw   = made.p[i]->tw;
        made.p[i]->veil = app.prof.set.sidebar;
    }
    l->filled |= l->read > 0;
    vec_free(&made);
    win_dirty(w, DIRTY_UI);
    live_touch();
}

/**
 * Add what a tab is in its live folder to a record of it.
 * @param t (const Tab*)
 * @param out (SessTab*)
 * @return (void)
 */
void live_note(const Tab* t, SessTab* out) {
    if (live_state(t) == ENTRY_NONE)
        return;
    out->live        = t->live;
    out->entry       = t->entry;
    out->entry_state = t->entry_state;
}

/**
 * Put an entry that was dismissed back into its folder.
 * @param w (Win*) that asks for it
 * @param c (const ClosedTab*)
 * @param show (bool) go there
 * @return (bool) false when it was no entry, or its folder is gone
 */
bool live_back(Win* w, const ClosedTab* c, bool show) {
    Win* in       = w;
    Folder* f     = live_place(c->past.live, &in);
    LiveFolder* l = live_of(f);
    if (!l)
        return false;
    if (tab_of(in, f, c->past.entry))
        return true;
    LiveItem* x = item_of(l, c->past.entry);
    SessTab s   = c->past;
    s.url       = c->url;
    s.title     = c->title;
    s.name      = c->name;
    s.home      = x && x->url ? x->url : c->url;
    s.pinned    = true;
    s.space     = f->space;
    Tab* t      = tab_from(in, &s);
    t->folder   = f;
    tabs_take(in, &t, 1);
    if (x && !x->gone)
        sort_in(l, in, f, &t, 1);
    else
        folders_tidy(in);
    if (c->view)
        split_rejoin(in, t, c);
    if (show && t->entry_state == ENTRY_OPENED)
        win_select(in, tabs_find(in, t));
    else if (show || in->space == f->space)
        folder_show(in, f);
    session_touch();
    win_dirty(in, DIRTY_UI);
    return true;
}

/**
 * Write a number without decimals.
 * @param t (char[32])
 * @param v (f64)
 * @return (Str)
 */
static Str num(char t[32], f64 v) { return str_n(t, (size_t)snprintf(t, 32, "%.0f", v)); }

/**
 * Append a live folder and its entries to the file.
 * @param b (Buf*)
 * @param l (const LiveFolder*)
 * @return (void)
 */
static void put_live(Buf* b, const LiveFolder* l) {
    char t[7][32];
    put_rec(b, 7,
            (Str[]){S("feed"), num(t[0], l->id), num(t[1], l->every), num(t[2], l->show),
                    num(t[3], l->filled), str_c(l->url), str_c(l->name)});
    put_rec(b, 9,
            (Str[]){S("times"), num(t[0], l->asked), num(t[1], l->read), num(t[2], l->due),
                    num(t[3], l->hold), num(t[4], l->fails), num(t[5], l->trouble),
                    num(t[6], l->status), str_c(l->host)});
    if (*l->tag || *l->modified)
        put_rec(b, 4, (Str[]){S("tag"), num(t[0], l->tagged), str_c(l->tag), str_c(l->modified)});
    for (size_t i = 0; i < l->items.n; i++) {
        const LiveItem* x = &l->items.p[i];
        char key[20];
        snprintf(key, sizeof key, "%llx", (unsigned long long)x->key);
        put_rec(b, x->gone ? 3 : 5,
                (Str[]){S("item"), str_c(key), x->placed ? S("1") : S("0"),
                        str_c(x->url ? x->url : ""), str_c(x->title ? x->title : "")});
    }
}

/**
 * Tell whether a live folder is in a window, waits for one, or can be brought back.
 * @param id (int)
 * @return (bool)
 */
static bool in_use(int id) {
    if (live_place(id, NULL))
        return true;
    for (size_t i = 0; i < app.kept.n; i++)
        for (size_t k = 0; k < app.kept.p[i].folders.n; k++)
            if (app.kept.p[i].folders.p[k].live == id)
                return true;
    const ClosedList* in[] = {archive_all(), &app.shelf.gone, &app.shelf.cleared};
    for (size_t l = 0; l < ARRAY_LEN(in); l++)
        for (size_t i = 0; i < in[l]->n; i++)
            if (in[l]->p[i].folder && folder_had(in[l]->p[i].folder, id))
                return true;
    return false;
}

/**
 * Write the live folders to the profile, without those whose folder has been deleted for good.
 * @return (void)
 */
void live_save(void) {
    if (!app.live)
        return;
    for (size_t i = app.live->v.n; win_main() && i-- > 0;)
        if (!in_use(app.live->v.p[i]->id))
            live_stop(app.live->v.p[i]);
    for (size_t i = 0; i < app.live->v.n; i++) {
        LiveFolder* l   = app.live->v.p[i];
        const Folder* f = live_place(l->id, NULL);
        bool quiet      = f ? space_quiet(f->space) : l->quiet;
        app.live->changed |= quiet != l->quiet;
        l->quiet = quiet;
    }
    if (!app.live->changed)
        return;
    app.live->changed = false;
    Buf b = {0}, own = {0};
    for (size_t i = 0; i < app.live->v.n; i++) {
        put_live(&own, app.live->v.p[i]);
        put_lines(&app.prof, &b, &own, app.live->v.p[i]->quiet);
    }
    session_held('l', &b);
    buf_free(&own);
    profile_write(&app.prof, FILE_NAME, buf_str(&b));
    buf_free(&b);
}

/**
 * Read a line of the file about the live folder that was read last.
 * @param l (LiveFolder*)
 * @param f (const Str*)
 * @param n (int) fields
 * @return (void)
 */
static void read_line(LiveFolder* l, const Str* f, int n) {
    if (n == 9 && str_eq(f[0], S("times"))) {
        l->asked   = to_wall_ms(f[1]);
        l->read    = to_wall_ms(f[2]);
        l->due     = to_wall_ms(f[3]);
        l->hold    = to_wall_ms(f[4]);
        l->fails   = (int)CLAMP(to_num(f[5]), 0, 100);
        l->trouble = (u8)CLAMP(to_num(f[6]), 0, LIVE_LIMIT);
        l->status  = (int)CLAMP(to_num(f[7]), 0, 999);
        set_z(&l->host, f[8]);
    } else if (n == 4 && str_eq(f[0], S("tag"))) {
        l->tagged = to_wall_ms(f[1]);
        set_z(&l->tag, f[2]);
        set_z(&l->modified, f[3]);
    } else if ((n == 3 || n == 5) && str_eq(f[0], S("item")) &&
               l->items.n < LIVE_SHOWN + LIVE_GONE) {
        LiveItem x = {.key = strtoull(f[1].p, NULL, 16), .placed = str_eq(f[2], S("1"))};
        Buf url    = {0};
        x.gone     = n == 3 || !text_address(f[3], str_c(l->url), true, &url);
        if (!x.gone) {
            x.url   = str_dupz(buf_str(&url));
            x.title = str_dupz(f[4]);
        }
        buf_free(&url);
        vec_push(&l->items, x);
    }
}

/**
 * Read the first line about a live folder.
 * @param f (const Str*) seven fields
 * @return (LiveFolder*) NULL when it is damaged, known, or one too many
 */
static LiveFolder* read_first(const Str* f) {
    int id        = (int)CLAMP(to_num(f[1]), 0, INT_MAX);
    Buf url       = {0};
    LiveFolder* l = NULL;
    if (id && !live_by_id(id) && app.live->v.n < LIVE_FOLDERS &&
        text_address(f[5], S(""), true, &url)) {
        l         = live_new(id, buf_str(&url), f[6]);
        l->every  = (u8)CLAMP(to_num(f[2]), 0, LIVE_EVERY__N - 1);
        l->show   = (int)CLAMP(to_num(f[3]), 1, LIVE_SHOWN);
        l->filled = str_eq(f[4], S("1"));
    }
    buf_free(&url);
    return l;
}

/**
 * Read lines of the file, which may hold sealed ones.
 * @param b (Buf*)
 * @param quiet (bool) they were sealed themselves
 * @return (void)
 */
static void read_lines(Buf* b, bool quiet) {
    Str f[9];
    size_t pos    = 0;
    LiveFolder* l = NULL;
    for (int n; (n = next_rec(b, &pos, f, 9)) > 0;) {
        Buf open = {0};
        if (n == 7 && str_eq(f[0], S("feed"))) {
            l = read_first(f);
            if (l)
                l->quiet = quiet;
        } else if (n == 2 && !quiet && str_eq(f[0], S("sealed"))) {
            if (session_unseal(app.prof.dir, f[1], &open))
                read_lines(&open, true);
            else {
                LOGW("profile", "a sealed live folder cannot be read");
                session_hold('l', f[1]);
            }
        } else if (l)
            read_line(l, f, n);
        buf_free(&open);
    }
}

/**
 * Read the live folders of the profile of the App at work; they are at work from now on.
 * @return (void)
 */
void live_open(void) {
    Buf b             = {0};
    app.live          = xcalloc(1, sizeof *app.live);
    app.live->start   = wall_ms();
    app.live->sparing = plat_sparing;
    if (load_file(&app.prof, FILE_NAME, &b))
        read_lines(&b, false);
    buf_free(&b);
}

/**
 * Forget the live folders, but not their file.
 * @return (void)
 */
void live_close(void) {
    if (!app.live)
        return;
    live_cancel();
    for (size_t i = 0; i < app.live->v.n; i++)
        live_free(app.live->v.p[i]);
    vec_free(&app.live->v);
    feed_free(&app.live->found);
    free(app.live->found_on);
    free(app.live);
    app.live = NULL;
}
