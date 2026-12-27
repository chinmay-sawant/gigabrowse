#include "sync.h"
#include "foldtree.h"
#include "same.h"
#include "shelf.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>

#define HOME 1

enum { P_TITLE = 0, P_NAME = 1 };

enum { W_LOOK = 0, W_ICON = 1, W_IS = 2 };

typedef struct Look {
    int color, color2, own, lock;
} Look;

/**
 * Read how a space looks out of its record.
 * @param s (Str)
 * @return (Look)
 */
static Look look_read(Str s) {
    int v[4] = {0};
    for (size_t i = 0, k = 0; i < s.n && k < 4; i++)
        if (ch_digit(s.p[i]))
            v[k] = MIN(v[k], 100000) * 10 + (s.p[i] - '0');
        else
            k++;
    return (Look){MIN(v[0], SPACE_COLORS - 1), MIN(v[1], SPACE_COLORS - 1), v[2] != 0,
                  MIN(v[3], LOCK_MAX)};
}

/**
 * Tell whether everything that is pinned is in a window now. While a window is closing or none is
 * open, what is missing was not deleted.
 * @return (bool)
 */
bool sync_pins_ready(void) {
    return win_main() && !app.kept.n && !app.quitting && !app.in_page && !app.prof.incognito;
}

/**
 * Tell whether the pinned tabs of a window count: not those of a small one, and of windows that
 * show the same tabs only those of the first.
 * @param w (const Win*)
 * @return (bool)
 */
static bool counts(const Win* w) {
    for (size_t i = 0; w->same_in && app.wins.p[i] != w; i++)
        if (app.wins.p[i]->same_in && !app.wins.p[i]->closing)
            return false;
    return !w->quick && !w->closing;
}

/**
 * Return the window that gets what other devices have pinned.
 * @return (Win*) or NULL
 */
static Win* home_win(void) {
    Win* w = win_main();
    for (size_t i = 0; w && !counts(w) && i < app.wins.n; i++)
        w = app.wins.p[i]->same_in && counts(app.wins.p[i]) ? app.wins.p[i] : w;
    return w;
}

/**
 * Give what other windows have for the same tabs and folders the ids of the first.
 * @return (void)
 */
static void tell_copies(void) {
    const Win* w = home_win();
    for (size_t i = 0; w && w->same_in && i < app.wins.n; i++) {
        Win* o = app.wins.p[i];
        if (o == w || !o->same_in)
            continue;
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->sync)
                same_here(o, w->tabs.p[k])->sync = w->tabs.p[k]->sync;
        for (size_t k = 0; k < w->folders.list.n; k++)
            for (size_t j = 0; j < o->folders.list.n; j++)
                if (o->folders.list.p[j]->id == w->folders.list.p[k]->id)
                    o->folders.list.p[j]->sync = w->folders.list.p[k]->sync;
    }
}

/**
 * Tell whether a tab is one that other devices are to have.
 * @param t (const Tab*)
 * @return (bool)
 */
static bool tab_told(const Tab* t) {
    return t->pinned && !t->fav && !(t->till > 0) && !t->live && !t->leaving &&
           is_web_url(str_c(t->home ? t->home : t->url));
}

/**
 * Tell whether a folder is, with all that are around it.
 * @param f (const Folder*) or NULL
 * @return (bool)
 */
static bool folder_told(const Folder* f) {
    for (; f; f = f->up)
        if (f->live || f->till > 0)
            return false;
    return true;
}

typedef struct Notes {
    SyncNodes nodes;
    VEC(u64*) ids;
    VEC(char*) texts;
} Notes;

/**
 * Append a node.
 * @param n (Notes*)
 * @param id (u64*)
 * @param node (SyncNode)
 * @return (int) its index
 */
static int push(Notes* n, u64* id, SyncNode node) {
    node.id = *id;
    vec_push(&n->nodes, node);
    vec_push(&n->ids, id);
    return (int)n->nodes.n - 1;
}

/**
 * Append a pinned tab.
 * @param n (Notes*)
 * @param t (Tab*)
 * @param up (int)
 * @return (void)
 */
static void push_tab(Notes* n, Tab* t, int up) {
    if (tab_told(t))
        push(n, &t->sync,
             (SyncNode){.up   = up,
                        .what = str_c(t->home ? t->home : t->url),
                        .f    = {str_c(t->home_title ? t->home_title : t->title), str_c(t->name)}});
}

/**
 * Append the pinned tabs and folders of a space in a window.
 * @param n (Notes*)
 * @param w (Win*)
 * @param space (int)
 * @param at (int) index of its node
 * @return (void)
 */
static void push_rows(Notes* n, Win* w, int space, int at) {
    Rows rows = {0};
    rows_list(w, space, &rows);
    for (size_t i = 0; i < rows.n; i++) {
        const Row r      = rows.p[i];
        const Folder* in = row_up(r);
        if (!folder_told(r.f))
            continue;
        const int up = in ? in->number : at;
        if (!r.t)
            r.f->number =
                push(n, &r.f->sync, (SyncNode){.up = up, .folder = true, .what = str_c(r.f->name)});
        else if (!r.t->split)
            push_tab(n, r.t, up);
        else
            for (int k = 0; k < r.t->split->plan.panes; k++)
                push_tab(n, r.t->split->tab[k], up);
    }
    vec_free(&rows);
}

/**
 * Append a space.
 * @param l (const SyncLog*)
 * @param n (Notes*)
 * @param i (int)
 * @param none (u64*) stands for the id of the space of a profile without any
 * @return (int) its index
 */
static int push_space(const SyncLog* l, Notes* n, int i, u64* none) {
    const bool real = i < (int)app.prof.set.spaces.n;
    const Space s   = real ? app.prof.set.spaces.p[i] : (Space){0};
    u64* id         = real ? &app.prof.set.spaces.p[i].id : none;
    Str name        = str_c(s.name).n ? str_c(s.name) : S("Home");
    Look was        = {.own = s.jar != 0};
    char key[32], look[64];
    if (!*id && !i && str_eq(name, S("Home")))
        *id = HOME;
    sync_node_key(key, 't', *id);
    const SyncRec* r = *id ? sync_find(l, key) : NULL;
    if (r) {
        Buf hold = {0};
        Str f[SYNC_NODE_FIELDS];
        sync_fields(r, &hold, f, SYNC_NODE_FIELDS);
        was = look_read(f[NODE_VAL + W_LOOK]);
        buf_free(&hold);
    }
    snprintf(look, sizeof look, "%d %d %d %d", s.color, s.color2, was.own,
             secret_proves() ? s.lock : was.lock);
    vec_push(&n->texts, str_dupz(str_c(look)));
    const char* icon = app.prof.set.spaces.n ? space_icon(i) : "";
    return push(n, id,
                (SyncNode){.up     = -1,
                           .folder = true,
                           .still  = true,
                           .what   = name,
                           .f      = {str_c(vec_last(&n->texts)), str_c(icon), S("space")}});
}

/**
 * Note the spaces and what is pinned in them as they are now.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_pins_note(SyncLog* l) {
    Notes n  = {0};
    u64 none = 0;
    same_run();
    for (int i = 0; i < space_count(); i++) {
        const int at = push_space(l, &n, i, &none);
        for (size_t k = 0; k < app.wins.n; k++)
            if (counts(app.wins.p[k]))
                push_rows(&n, app.wins.p[k], i, at);
    }
    sync_tree_note(l, 't', &n.nodes);
    bool news = false;
    for (size_t i = 0; i < n.ids.n; i++) {
        news |= *n.ids.p[i] != n.nodes.p[i].id;
        *n.ids.p[i] = n.nodes.p[i].id;
    }
    if (news) {
        tell_copies();
        profile_save_settings(&app.prof);
        session_touch();
    }
    for (size_t i = 0; i < n.texts.n; i++)
        free(n.texts.p[i]);
    vec_free(&n.texts);
    vec_free(&n.nodes);
    vec_free(&n.ids);
}

/**
 * Find a pinned tab.
 * @param id (u64)
 * @param at (int*) gets its index in its window; may be NULL
 * @return (Tab*) or NULL
 */
static Tab* tab_by_id(u64 id, int* at) {
    for (size_t i = 0; id && i < app.wins.n; i++)
        for (size_t k = 0; counts(app.wins.p[i]) && k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->sync == id && app.wins.p[i]->tabs.p[k]->pinned) {
                if (at)
                    *at = (int)k;
                return app.wins.p[i]->tabs.p[k];
            }
    return NULL;
}

/**
 * Find a folder.
 * @param id (u64)
 * @param w (Win**) gets its window
 * @return (Folder*) or NULL
 */
static Folder* folder_by_id(u64 id, Win** w) {
    for (size_t i = 0; id && i < app.wins.n; i++)
        for (size_t k = 0; counts(app.wins.p[i]) && k < app.wins.p[i]->folders.list.n; k++)
            if (app.wins.p[i]->folders.list.p[k]->sync == id) {
                *w = app.wins.p[i];
                return app.wins.p[i]->folders.list.p[k];
            }
    return NULL;
}

/**
 * Find a space.
 * @param id (u64)
 * @return (int) or -1
 */
static int space_by_id(u64 id) {
    const Settings* s = &app.prof.set;
    for (size_t i = 0; i < s->spaces.n; i++)
        if (s->spaces.p[i].id == id)
            return (int)i;
    return !s->spaces.n && id == HOME ? 0 : -1;
}

/**
 * Take a tab off the pinned ones because another device did. With a page it stays as an ordinary
 * tab, else it goes to the archive.
 * @param t (Tab*)
 * @param at (int)
 * @return (void)
 */
static void let_go(Tab* t, int at) {
    const Tab* h = same_home(t);
    t->sync      = 0;
    if (h->page || h->memo || t->split || t == win_behind(t->win))
        tab_pin(t, false);
    else
        win_close_tab(t->win, at);
}

/**
 * Take away what others have deleted: tabs, folders, then spaces. A space that is shut here, or the
 * only one, has to wait.
 * @param l (SyncLog*)
 * @return (void)
 */
static void show_deleted(SyncLog* l) {
    for (size_t i = 0; i < l->recs.n; i++) {
        SyncRec* r = l->recs.p[i];
        if (r->key[0] != 't' || !r->away || !r->dead)
            continue;
        int at;
        Win* w       = NULL;
        const u64 id = id_of(str_c(r->key + 2));
        Tab* t       = tab_by_id(id, &at);
        Folder* f    = folder_by_id(id, &w);
        const int s  = space_by_id(id);
        if (t)
            let_go(t, at);
        if (f)
            folder_remove(w, folder_index(w, f));
        if (s >= 0 && (space_shut(s) || space_count() < 2))
            continue;
        if (s >= 0)
            space_remove(s);
        r->away = false;
    }
}

/**
 * Give a space the look of its record. A lock comes from others at once, but goes only while the
 * space is open here.
 * @param s (Space*)
 * @param x (const SyncLeaf*)
 * @return (bool) false: the lock is to go, but has to stay until the space is opened
 */
static bool space_dress(Space* s, const SyncLeaf* x) {
    const Look k = look_read(x->f[W_LOOK]);
    if (x->what.n)
        set_z(&s->name, str_cut(x->what, 160));
    s->color  = (u8)k.color;
    s->color2 = (u8)k.color2;
    look_clean(x->f[W_ICON], s->icon);
    if (k.lock && !s->lock && secret_proves()) {
        s->open = true;
        s->used = wall_ms();
    }
    if (!s->lock || s->open)
        s->lock = secret_proves() ? (u16)k.lock : 0;
    return k.lock || !s->lock;
}

/**
 * Find or make the space of a record.
 * @param x (const SyncLeaf*)
 * @return (int) -1: there is no room, or it has a lock and this system cannot lock
 */
static int space_for_leaf(const SyncLeaf* x) {
    Settings* s  = &app.prof.set;
    const Look k = look_read(x->f[W_LOOK]);
    int i        = space_by_id(x->id);
    if (i < 0 && (space_count() >= SPACE_MAX || (k.lock && !secret_proves())))
        return -1;
    if (i < 0) {
        if (!s->spaces.n)
            vec_push(&s->spaces, (Space){.name = str_dupz(S("Home")), .id = HOME});
        Space made = {.name = str_dupz(S("Space")), .id = x->id, .jar = k.own ? jar_new() : 0};
        vec_push(&s->spaces, made);
        i                 = (int)s->spaces.n - 1;
        s->spaces.p[i].id = x->id;
    } else if (!x->rec->away || !s->spaces.n) {
        x->rec->away = false;
        return i;
    }
    x->rec->away = !space_dress(&s->spaces.p[i], x);
    spaces_changed();
    return i;
}

typedef struct Spot {
    int space;
    Win* w;
    Folder* f;
    Tab* t;
} Spot;

/**
 * Find or make the folder of a record.
 * @param x (const SyncLeaf*)
 * @param in (Spot) what it is in
 * @return (Spot)
 */
static Spot folder_for_leaf(const SyncLeaf* x, Spot in) {
    Folder* over = in.f;
    Win* w       = NULL;
    Folder* f    = folder_by_id(x->id, &w);
    while (over && over->level >= FOLDER_DEPTH - 1)
        over = over->up;
    Str name = folder_fit_name(x->what);
    name     = name.n ? name : S("Folder");
    if (f && w != in.w && in.f)
        folder_remove(w, folder_index(w, f));
    if (!f || (w != in.w && in.f)) {
        w       = in.w;
        f       = folder_add(w, name, over, in.space, INT_MAX / 2, false);
        f->sync = x->id;
    }
    if (f->space != in.space)
        folder_to_space(w, f, in.space);
    if (!folder_within(over, f)) {
        f->up    = over;
        f->level = level_in(over);
    }
    set_z(&f->name, name);
    return (Spot){in.space, w, f, NULL};
}

/**
 * Find or make the tab of a record.
 * @param x (const SyncLeaf*)
 * @param in (Spot)
 * @return (Tab*)
 */
static Tab* tab_for_leaf(const SyncLeaf* x, Spot in) {
    int at;
    Tab* t = tab_by_id(x->id, &at);
    if (t && t->win != in.w && in.f) {
        let_go(t, at);
        t = NULL;
    }
    if (!t) {
        char *url = str_dupz(x->what), *title = str_dupz(x->f[P_TITLE]),
             *name = str_dupz(x->f[P_NAME]);
        t          = tab_from(in.w, &(SessTab){.url    = url,
                                               .title  = title,
                                               .home   = url,
                                               .pinned = true,
                                               .space  = in.space,
                                               .mate   = -1,
                                               .seen   = SEEN_NEVER,
                                               .at     = -1,
                                               .name   = *name ? name : NULL,
                                               .id     = x->id});
        tabs_take(in.w, &t, 1);
        free(url);
        free(title);
        free(name);
        return t;
    }
    if (t->space != in.space && tabs_find(t->win, t) >= 0)
        tab_to_space(t->win, tabs_find(t->win, t), in.space);
    if (!t->pinned)
        tab_pin(t, true);
    set_z(&t->home, x->what);
    set_z(&t->home_title, x->f[P_TITLE]);
    free(t->name);
    t->name = tab_name_new(x->f[P_NAME]);
    if (!t->page && !t->memo && !t->away) {
        set_z(&t->url, x->what);
        set_z(&t->title, x->f[P_TITLE]);
    }
    return t;
}

typedef struct Order {
    const SyncTree* tree;
    const Spot* spots;
    Win* w;
    int space;
    Rows was, now;
    bool* used;
} Order;

/**
 * Move a row to the end of the new order.
 * @param o (Order*)
 * @param f (Folder*) a head, or the folder of t
 * @param t (Tab*) or NULL
 * @return (void)
 */
static void order_put(Order* o, Folder* f, Tab* t) {
    const size_t i = rows_find(&o->was, f, t);
    if (i == o->was.n || o->used[i])
        return;
    o->used[i] = true;
    vec_push(&o->now, (Row){f, t});
}

/**
 * Append what is in a folder: first what the records have, then what only this device knows.
 * @param o (Order*)
 * @param in (Folder*) NULL for the space
 * @param at (int) index of its record, or -1
 * @return (void)
 */
static void order_fill(Order* o, Folder* in, int at) {
    for (size_t i = 0; at >= 0 && i < o->tree->all.n; i++) {
        const Spot* s = &o->spots[i];
        if (o->tree->all.p[i].in != at || s->w != o->w || s->space != o->space)
            continue;
        if (s->t)
            order_put(o, in, s->t);
        else if (s->f && s->f->up == in) {
            order_put(o, s->f, NULL);
            order_fill(o, s->f, (int)i);
        }
    }
    for (size_t i = 0; i < o->was.n; i++) {
        const Row r = o->was.p[i];
        if (o->used[i] || row_up(r) != in)
            continue;
        order_put(o, r.f, r.t);
        if (!r.t)
            order_fill(o, r.f, -1);
    }
}

/**
 * Put the rows of a space in a window in order.
 * @param t (const SyncTree*)
 * @param spots (const Spot*)
 * @param at (int) index of the record of the space
 * @param w (Win*)
 * @return (void)
 */
static void order_space(const SyncTree* t, const Spot* spots, int at, Win* w) {
    Order o = {.tree = t, .spots = spots, .w = w, .space = spots[at].space};
    rows_list(w, o.space, &o.was);
    o.used = xcalloc(o.was.n + 1, sizeof *o.used);
    order_fill(&o, NULL, at);
    if (o.now.n == o.was.n)
        rows_apply(w, o.space, &o.now);
    else
        LOGW("sync", "%zu rows became %zu", o.was.n, o.now.n);
    free(o.used);
    vec_free(&o.was);
    vec_free(&o.now);
}

/**
 * Tell whether a record is about a space, not about something whose space nobody knows.
 * @param x (const SyncLeaf*)
 * @return (bool)
 */
static bool is_space(const SyncLeaf* x) { return x->in < 0 && str_eq(x->f[W_IS], S("space")); }

/**
 * Make the spaces and what is pinned in them what the records say. Windows and open tabs stay.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_pins_show(SyncLog* l) {
    SyncTree t = {0};
    if (!sync_waits(l, 't'))
        return;
    show_deleted(l);
    sync_tree_list(l, 't', &t);
    Spot* spots = xcalloc(t.all.n + 1, sizeof *spots);
    int first   = -1;
    for (size_t i = 0; i < t.all.n; i++) {
        const SyncLeaf* x = &t.all.p[i];
        spots[i]          = (Spot){.space = -1};
        if (is_space(x)) {
            spots[i] = (Spot){.space = space_for_leaf(x), .w = home_win()};
            first    = first < 0 && spots[i].space >= 0 ? (int)i : first;
            continue;
        }
        const int up = x->in >= 0 ? x->in : first;
        if (up < 0 || spots[up].space < 0)
            continue;
        if (x->folder)
            spots[i] = folder_for_leaf(x, spots[up]);
        else {
            spots[i]                       = spots[up];
            spots[i].t                     = tab_for_leaf(x, spots[up]);
            spots[i].w                     = spots[i].t->win;
            split_head(spots[i].t)->folder = spots[up].f;
            spots[i].f                     = NULL;
        }
        x->rec->away = false;
    }
    for (size_t i = 0; i < t.all.n; i++)
        for (size_t k = 0; is_space(&t.all.p[i]) && spots[i].space >= 0 && k < app.wins.n; k++)
            if (counts(app.wins.p[k]))
                order_space(&t, spots, (int)i, app.wins.p[k]);
    free(spots);
    sync_tree_free(&t);
    session_touch();
    same_touch();
    app.fit_due = true;
    for (size_t i = 0; i < app.wins.n; i++) {
        chrome_layout(app.wins.p[i]);
        win_dirty(app.wins.p[i], DIRTY_UI);
    }
}
