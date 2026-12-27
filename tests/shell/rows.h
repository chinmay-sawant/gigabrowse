#include "fake_engine.c"
#include "../../src/shell/foldtree.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Lay the window out and run its animations to their end.
 * @param w (Win*)
 * @return (void)
 */
static inline void settle(Win* w) {
    bool still        = app.reduce_motion;
    app.reduce_motion = true;
    chrome_layout(w);
    chrome_animate(w, now_ms());
    app.reduce_motion = still;
    chrome_layout(w);
    chrome_settle(w);
}

/**
 * Press, move or release the left button.
 * @param w (Win*)
 * @param what (char) 'd' down, 'm' move, 'u' up
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @return (void)
 */
static inline void mouse(Win* w, char what, f32 x, f32 y, int clicks) {
    if (what == 'd')
        win_mouse_down(w, x, y, 0, clicks, (Mods){0}, x, y);
    else if (what == 'u')
        win_mouse_up(w, x, y, 0, clicks, (Mods){0}, x, y);
    else
        win_mouse_move(w, x, y, (Mods){0}, x, y);
}

/**
 * Click a place.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @return (void)
 */
static inline void click_at(Win* w, f32 x, f32 y, int clicks) {
    mouse(w, 'm', x, y, 0);
    mouse(w, 'd', x, y, clicks);
    mouse(w, 'u', x, y, clicks);
    settle(w);
}

/**
 * Drag from one height of the sidebar to another in small steps.
 * @param w (Win*)
 * @param from (f32)
 * @param to (f32)
 * @return (void)
 */
static inline void drag(Win* w, f32 from, f32 to) {
    int n = (int)(fabsf(to - from) / 3) + 2;
    mouse(w, 'm', 100, from, 0);
    mouse(w, 'd', 100, from, 1);
    for (int i = 1; i <= n; i++) {
        mouse(w, 'm', 100, from + (to - from) * (f32)i / (f32)n, 0);
        win_frame(w, now_ms());
    }
    mouse(w, 'u', 100, to, 1);
    settle(w);
}

/**
 * Return the middle of the row of a tab.
 * @param t (const Tab*)
 * @return (f32)
 */
static inline f32 mid(const Tab* t) { return t->ty + 16; }

/**
 * Return the middle of the row of a folder.
 * @param f (const Folder*)
 * @return (f32)
 */
static inline f32 head(const Folder* f) { return f->y + 16; }

/**
 * Return a folder of a window by its place in the list, which has to have it.
 * @param w (Win*)
 * @param i (size_t)
 * @return (Folder*)
 */
static inline Folder* folder(Win* w, size_t i) {
    if (i >= w->folders.list.n) {
        fprintf(stderr, "there is no folder %zu\n", i);
        exit(1);
    }
    return w->folders.list.p[i];
}

/**
 * Choose an item of the menu of a tab by its title.
 * @param w (Win*)
 * @param t (Tab*)
 * @param title (const char*)
 * @return (bool) false when it is not offered
 */
static inline bool choose(Win* w, Tab* t, const char* title) {
    MenuItem it[FOLDER_ITEMS];
    int n = folder_items(w, t, it);
    for (int i = 0; i < n; i++)
        if (it[i].title && !strcmp(it[i].title, title)) {
            bool ok = folder_choice(w, t, it[i].id);
            settle(w);
            return ok;
        }
    return false;
}

/**
 * Close every tab and folder but a new empty tab.
 * @param w (Win*)
 * @return (void)
 */
static inline void start_over(Win* w) {
    Tab* keep = win_open(w, S(""), true, -1);
    for (int i = (int)w->tabs.n; i-- > 0;)
        if (w->tabs.p[i] != keep)
            win_close_tab(w, i);
    while (w->folders.list.n)
        folder_remove(w, 0);
    app_pump(1);
    settle(w);
}

/**
 * Open pinned tabs a.example, b.example and so on.
 * @param w (Win*)
 * @param n (int)
 * @param t (Tab**) n of them
 * @return (void)
 */
static inline void open_pins(Win* w, int n, Tab** t) {
    for (int i = 0; i < n; i++) {
        char url[] = "https://a.example/";
        url[8]     = (char)('a' + i);
        t[i]       = win_open(w, str_c(url), true, -1);
        tab_pin(t[i], true);
    }
    settle(w);
}

/**
 * Find the pinned tab or the folder whose row comes next below a height.
 * @param w (Win*)
 * @param y (f32*) moves to that row
 * @return (Row) with neither when there is none
 */
static inline Row next_row(Win* w, f32* y) {
    Row r    = {0};
    f32 best = INFINITY;
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* x = w->tabs.p[i];
        if (x->pinned && !x->fav && x->tw > 0 && x->ty > *y && x->ty < best) {
            r    = (Row){x->folder, x};
            best = x->ty;
        }
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* x = w->folders.list.p[i];
        if (x->space == w->space && x->share > 0 && x->y > *y && x->y < best) {
            r    = (Row){x, NULL};
            best = x->y;
        }
    }
    *y = best;
    return r;
}

/**
 * Tell whether the pinned tabs of the space are these, in this order, as in "ab(c(d)e)": those in
 * brackets are in a folder. An empty folder is "()".
 * @param w (Win*)
 * @param want (const char*)
 * @return (bool)
 */
static inline bool pins_are(Win* w, const char* want) {
    char got[200];
    int n = 0;
    chrome_layout(w);
    f32 y      = -INFINITY;
    Folder* in = NULL;
    for (;;) {
        Row r  = next_row(w, &y);
        bool e = !r.f && !r.t;
        for (; in && (e || !folder_within(row_up(r), in)); in = in->up)
            got[n++] = ')';
        if (e || n > 180)
            break;
        got[n++] = r.t ? r.t->url[8] : '(';
        in       = r.t ? in : r.f;
    }
    got[n] = 0;
    if (strcmp(got, want))
        fprintf(stderr, "  the pinned tabs are %s\n", got);
    return !strcmp(got, want);
}

/**
 * Tell whether a pinned tab is next to the others of its folder and drawn below what is before it.
 * @param w (Win*)
 * @param k (size_t) its index
 * @return (bool)
 */
static inline bool in_place(Win* w, size_t k) {
    Tab *t = w->tabs.p[k], *prev = NULL;
    Folder* f  = t->folder;
    bool begun = false, known = !f;
    if (!split_leads(t))
        return !f && split_head(t)->pinned;
    for (size_t i = 0; i < k; i++)
        if (w->tabs.p[i]->space == t->space && split_leads(w->tabs.p[i])) {
            prev = w->tabs.p[i];
            begun |= f && prev->folder == f;
        }
    for (size_t i = 0; i < w->folders.list.n; i++)
        known |= w->folders.list.p[i] == f;
    if (!known || (f && f->space != t->space) || (begun && !folder_within(prev->folder, f)))
        return false;
    if (t->space != w->space || !app.prof.set.sidebar || !(t->tw > 0))
        return true;
    return (!f || t->ty > f->y - (f->share < 1)) && (!prev || t->ty >= prev->ty);
}

/**
 * Tell whether the folders of a window and the tabs in them fit together.
 * @param w (Win*)
 * @return (bool)
 */
static inline bool sound(Win* w) {
    chrome_layout(w);
    if (!w->tabs.n || !win_tab(w))
        return false;
    if (win_base(w)->fav ? !tab_shown(w, win_base(w)) : win_base(w)->space != w->space)
        return false;
    bool ok = win_base(w)->tw > 0 || w->folders.lifted;
    for (size_t k = 0; k < w->tabs.n; k++) {
        Tab* t = w->tabs.p[k];
        ok     = ok && split_tab(t, split_pane(t)) == t;
        ok     = ok && (!t->fav || (t->space == -1 && t->pinned && !t->split && !t->folder));
        ok = ok && (t->pinned ? (!k || w->tabs.p[k - 1]->pinned) && in_place(w, k) : !t->folder);
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        ok              = ok && f->name && *f->name && f->space >= 0 && f->space < space_count();
    }
    return ok;
}
