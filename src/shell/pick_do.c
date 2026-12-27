#include "foldtree.h"
#include "kit.h"
#include "marks.h"
#include "pick.h"
#include "shelf.h"
#include "same.h"
#include "window_priv.h"
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>

#define NAMED 16

enum {
    DO_COPY = 1,
    DO_MARKDOWN,
    DO_PIN,
    DO_FOLDER_NEW,
    DO_FOLDER_OUT,
    DO_WINDOW_NEW,
    DO_SPLIT,
    DO_BOOKMARK,
    DO_RELOAD,
    DO_SLEEP,
    DO_CLOSE,
    DO_SPACE  = 20,
    DO_WINDOW = 1000,
    DO_FOLDER = 100000
};

/**
 * Write the addresses of tabs one per line, without what follows people about; empty tabs have
 * none.
 * @param v (const Tabs*)
 * @param markdown (bool) as a list of links, or as one link when there is one
 * @param out (Buf*)
 * @return (void)
 */
void pick_addresses(const Tabs* v, bool markdown, Buf* out) {
    for (size_t i = 0; i < v->v.n; i++) {
        const Tab* t = v->v.p[i];
        if (!*t->url || pages_is_new_tab(str_c(t->url)))
            continue;
        if (out->n)
            buf_putc(out, '\n');
        if (!markdown) {
            address_tidy(str_c(t->url), out);
            continue;
        }
        if (v->v.n > 1)
            buf_puts(out, S("- "));
        markdown_link(t, out);
    }
}

/**
 * Put the addresses of the chosen tabs on the clipboard.
 * @param w (Win*)
 * @param markdown (bool)
 * @return (void)
 */
static void copy_all(Win* w, bool markdown) {
    Tabs v  = {0};
    Buf out = {0};
    pick_tabs(w, &v);
    pick_addresses(&v, markdown, &out);
    int n = out.n > 0;
    for (size_t i = 0; i < out.n; i++)
        n += out.p[i] == '\n';
    if (!n)
        win_toast(w, "Empty tabs have no address", 0);
    else {
        char m[200];
        plat_clip_write(buf_str(&out));
        if (n == 1)
            snprintf(m, sizeof m, "%s",
                     markdown ? tr("Markdown link copied") : tr("Address copied"));
        else
            snprintf(
                m, sizeof m,
                markdown ? tr("%d links copied as a Markdown list") : tr("%d addresses copied"), n);
        win_toast(w, m, 0);
    }
    buf_free(&out);
    vec_free(&v.v);
}

/**
 * Apply a list that was changed, and say what was done.
 * @param w (Win*)
 * @param s (PickStep*) from before
 * @param l (Order*) freed here
 * @param ok (bool) false: it cannot be done, and everything stays as it is
 * @param text (const char*) what was done, "%d" in it
 * @param n (int) tabs
 * @return (bool) ok
 */
static __attribute__((format(printf, 5, 0))) bool finish(Win* w, PickStep* s, Order* l, bool ok,
                                                         const char* text, int n) {
    if (ok) {
        order_apply(w, l);
        pick_clear(w);
        step_show(w);
        if (s)
            step_done(w, s, text, n);
    } else {
        step_free(s);
        win_toast(w, "The tabs cannot go there", 0);
    }
    order_free(l);
    return ok;
}

/**
 * Pin the chosen tabs after the pinned ones, or let them go before the others.
 * @param w (Win*)
 * @param on (bool)
 * @return (void)
 */
static void pin_all(Win* w, bool on) {
    PickStep* s = step_take(w);
    Order l     = {0};
    int n       = pick_count(w);
    order_take(w, &l);
    Target to = {.space = w->space, .pinned = on, .before = -1};
    if (!on)
        to.before = order_last(&l, 0, INT_MAX);
    bool ok = order_move(&l, to, on ? MOVE_OTHERS : MOVE_PINNED);
    finish(w, s, &l, ok,
           on ? trn((u64)n, "Pinned %d tab", "Pinned %d tabs")
              : trn((u64)n, "Unpinned %d tab", "Unpinned %d tabs"),
           n);
}

/**
 * Put the chosen tabs and folders into a new folder where the first pinned one of them is, and have
 * it named.
 * @param w (Win*)
 * @return (void)
 */
static void new_folder(Win* w) {
    if (w->folders.list.n >= FOLDER_LIMIT) {
        win_toast(w, "There is no room for more folders", 0);
        return;
    }
    PickStep* s = step_take(w);
    Order l     = {0};
    int n = pick_count(w), first = 0;
    order_take(w, &l);
    while (!l.items.p[first].on)
        first++;
    int up = l.items.p[first].up;
    if (!l.items.p[first].pinned) {
        first = order_last(&l, 0, w->space);
        up    = 0;
    }
    s->folder = order_folder(&l, first, up, w->space, str_c(tr("New Folder")));
    int id    = s->folder;
    bool ok   = order_move(&l, (Target){w->space, id, -1, true}, MOVE_ALL);
    if (!finish(w, s, &l, ok, trn((u64)n, "New folder with %d tab", "New folder with %d tabs"),
                n) ||
        w->closing)
        return;
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == id) {
            Folder* f = w->folders.list.p[i];
            chrome_layout(w);
            f->vx = f->x;
            f->vy = f->y;
            folder_rename(w, f);
            return;
        }
}

/**
 * Move the chosen tabs and folders into a folder of their space.
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (void)
 */
static void into_folder(Win* w, const Folder* f) {
    PickStep* s = step_take(w);
    Order l     = {0};
    Buf text = {0}, said = {0};
    int n = pick_count(w);
    order_take(w, &l);
    bool any = false;
    for (size_t i = 0; i < l.items.n; i++) {
        l.items.p[i].on &= l.items.p[i].up != f->id;
        any |= l.items.p[i].on;
    }
    buf_printf(&said,
               trn((u64)n, "Moved %d tab to \xE2\x80\x9C%s\xE2\x80\x9D",
                   "Moved %d tabs to \xE2\x80\x9C%s\xE2\x80\x9D"),
               n, f->name);
    for (size_t i = 0; i < said.n; i++)
        buf_puts(&text, said.p[i] == '%' ? S("%%") : str_n(said.p + i, 1));
    buf_free(&said);
    buf_putc(&text, 0);
    bool ok = !any || order_move(&l, (Target){f->space, f->id, -1, true}, MOVE_ALL);
    finish(w, s, &l, ok, text.p, n);
    buf_free(&text);
}

/**
 * Take the chosen tabs and folders out of the folder that the first of them is in, to the place
 * after it.
 * @param w (Win*)
 * @return (void)
 */
static void out_of_folders(Win* w) {
    PickStep* s = step_take(w);
    Order l     = {0};
    int n = 0, first = -1;
    order_take(w, &l);
    for (int i = 0, end = 0; i < (int)l.items.n; i++) {
        Item* x = &l.items.p[i];
        if (i >= end && !x->up)
            x->on = false;
        first = first < 0 && x->on ? i : first;
        n += x->on ? x->n : 0;
        if (i >= end && x->on)
            end = order_end(&l, i);
    }
    bool ok = first >= 0;
    if (ok) {
        int in    = order_index(&l, l.items.p[first].up);
        Target to = {w->space, l.items.p[in].up, order_end(&l, in), true};
        ok        = order_move(&l, to, MOVE_ALL);
    }
    finish(w, s, &l, ok,
           trn((u64)n, "Took %d tab out of the folder", "Took %d tabs out of the folder"), n);
}

/**
 * Move the chosen tabs and folders to another space, pinned ones after those that are there.
 * @param w (Win*)
 * @param space (int)
 * @return (void)
 */
static void to_space(Win* w, int space) {
    PickStep* s = step_take(w);
    step_aside(w, s);
    int n = pick_count(w);
    if (!n) {
        step_free(s);
        return;
    }
    Order l = {0};
    order_take(w, &l);
    bool pins = order_move(&l, (Target){space, 0, -1, true}, MOVE_PINNED);
    bool rest = order_move(&l, (Target){space, 0, -1, false}, MOVE_OTHERS);
    bool jar  = space_jar(space) != space_jar(w->space);
    if (!finish(w, NULL, &l, pins || rest, "%d", n)) {
        step_free(s);
        return;
    }
    step_done(w, s, trn((u64)n, "Moved %d tab to " STR_FMT "%s", "Moved %d tabs to " STR_FMT "%s"),
              n, STR_ARG(space_name(space)),
              jar ? tr(". Its sign-ins are others, so the pages load again") : "");
}

/**
 * Bring the pages of the chosen tabs to their window.
 * @param w (Win*)
 * @param shown (bool) also those that another window shows
 * @return (void)
 */
static void take_all(Win* w, bool shown) {
    Tabs v = {0};
    pick_tabs(w, &v);
    for (size_t i = 0; i < v.v.n; i++)
        if (v.v.p[i]->win == w && (shown || v.v.p[i]->away != AWAY_SHOWN))
            same_take(w, v.v.p[i]);
    vec_free(&v.v);
}

/**
 * Open a window a bit to the side of another.
 * @param w (Win*)
 * @return (Win*) without tabs
 */
Win* window_beside(Win* w) {
    Rect f;
    bool have = plat_window_frame(w, &f);
    if (have) {
        f.x += 30;
        f.y -= 30;
    }
    Win* n   = win_new(have ? &f : NULL, false);
    n->space = w->space;
    return n;
}

/**
 * Tell whether every tab of a window but its favorites is chosen.
 * @param w (const Win*)
 * @return (bool)
 */
static bool all_chosen(const Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->fav && !pick_has(w, split_head(w->tabs.p[i])))
            return false;
    return true;
}

/**
 * Show in a window that has got its first tabs the one that was in front before, or the first.
 * @param to (Win*)
 * @param part (const Order*) what it has got
 * @param id (int) Tab.id of that one
 * @return (void)
 */
static void show_first(Win* to, const Order* part, int id) {
    const Tab* show = NULL;
    for (size_t i = 0; i < part->items.n; i++)
        for (int k = 0; k < part->items.p[i].n; k++) {
            const Tab* t = part->items.p[i].page[k].t;
            show         = !show || t->id == id ? t : show;
        }
    if (!show)
        return;
    to->space = show->space;
    favs_fit();
    plat_backdrop(to);
    win_select(to, tabs_find(to, show));
}

/**
 * List the folders that came to a list.
 * @param had (const Ids*) Folder.id of those before
 * @param l (const Order*)
 * @param out (Ids*)
 * @return (void)
 */
static void new_folders(const Ids* had, const Order* l, Ids* out) {
    Ids has = {0};
    order_folders(l, &has);
    for (size_t i = 0; i < has.n; i++) {
        bool old = false;
        for (size_t k = 0; k < had->n; k++)
            old |= had->p[k] == has.p[i];
        if (!old)
            vec_push(out, has.p[i]);
    }
    vec_free(&has);
}

/**
 * Say that tabs were moved to another window, and close the one they were in if it is empty.
 * @param w (Win*) they were there
 * @param to (Win*)
 * @param s (PickStep*)
 * @param n (int) how many
 * @param fresh (bool) that window is new and lies over the other: the message is there
 * @return (void)
 */
static void say_moved(Win* w, Win* to, PickStep* s, int n, bool fresh) {
    if (s->window_gone)
        plat_window_close(w);
    else
        step_show(w);
    s->home = fresh && !s->window_gone && !w->closing ? w : NULL;
    s->window_gone |= fresh && w->closing;
    step_done(fresh || s->window_gone ? to : w, s,
              fresh ? trn((u64)n, "Moved %d tab to a new window", "Moved %d tabs to a new window")
                    : trn((u64)n, "Moved %d tab to the other window",
                          "Moved %d tabs to the other window"),
              n);
}

/**
 * Move the chosen tabs to another window: pages move along and are not loaded again, and a folder
 * goes with its tabs. A window without tabs closes.
 * @param w (Win*)
 * @param to (Win*) NULL for a new one
 * @return (void)
 */
void pick_to_window(Win* w, Win* to) {
    bool all = all_chosen(w);
    if (same_window(w, to)) {
        Tabs v = {0};
        pick_tabs(w, &v);
        pick_clear(w);
        if (v.v.n && !to)
            same_to_window(w, v.v.p[0]);
        vec_free(&v.v);
        return;
    }
    if (!pick_count(w) || to == w || (all && !to) || (to && (to->quick || to->closing)))
        return;
    take_all(w, true);
    PickStep* s = step_take(w);
    s->frame    = (Rect){0, 0, w->w, w->h};
    plat_window_frame(w, &s->frame);
    if (all)
        step_leave(w);
    else
        step_aside(w, s);
    int n = pick_count(w);
    if (w->closing || !n || (to && to->closing)) {
        step_free(s);
        return;
    }
    s->window_gone = all_chosen(w);
    bool fresh     = !to;
    to             = to ? to : window_beside(w);
    Order from = {0}, part = {0}, there = {0};
    order_take(w, &from);
    for (size_t i = 0; s->window_gone && i < from.items.n; i++)
        from.items.p[i].on = true;
    order_part(&from, &part);
    order_take(to, &there);
    Ids had = {0};
    order_folders(&there, &had);
    order_add(&there, &part);
    new_folders(&had, &there, &s->came);
    vec_free(&had);
    bool first    = order_empty(to);
    s->host_stays = first && !fresh;
    pick_clear(w);
    pick_clear(to);
    order_apply(w, &from);
    order_apply(to, &there);
    chrome_layout(to);
    chrome_settle(to);
    if (first)
        show_first(to, &part, s->active);
    order_free(&from);
    order_free(&part);
    order_free(&there);
    say_moved(w, to, s, n, fresh);
}

/**
 * Ask the pages of the chosen tabs that have unsaved work; those that stay are let go of.
 * @param w (Win*)
 * @return (int) how many may be closed
 */
static int ask_all(Win* w) {
    take_all(w, true);
    Tabs v = {0};
    pick_tabs(w, &v);
    for (size_t i = 0; i < v.v.n; i++) {
        Tab* t = v.v.p[i];
        if (t->win == w && !tab_may_leave(t) && t->win == w)
            pick_mark(t, false);
    }
    vec_free(&v.v);
    if (!w->closing && w->focus != FOCUS_CHROME)
        win_focus(w, FOCUS_CHROME);
    return w->closing ? 0 : pick_count(w);
}

/**
 * Take the chosen tabs that are not pinned out of a list. Those that were pinned before they came
 * into such a view are pinned again.
 * @param l (Order*)
 * @param out (Tabs*) gets what is to be closed
 * @param pins (Tabs*) gets the others, which only lose their pages
 * @return (void)
 */
static void sort_out(Order* l, Tabs* out, Tabs* pins) {
    Order gone = {0}, back = {0};
    for (size_t i = 0; i < l->items.n; i++) {
        const Item* x = &l->items.p[i];
        if (!x->on || x->folder)
            continue;
        if (!x->pinned)
            vec_push(&gone.items, *x);
        for (int k = 0; k < x->n; k++) {
            const RowPage* p = &x->page[k];
            vec_push(x->pinned || p->home ? &pins->v : &out->v, p->t);
            if (x->pinned || !p->home)
                continue;
            Item one    = {.space = x->space, .pinned = true, .n = 1, .plan = split_plan(1)};
            one.page[0] = (RowPage){p->id, p->t, str_dupz(str_c(p->home)),
                                    str_dupz(str_c(p->home_title ? p->home_title : ""))};
            vec_push(&back.items, one);
        }
    }
    Order copy = {0};
    order_copy(&gone, &copy);
    vec_free(&gone.items);
    order_drop(l, &copy, NULL);
    order_add(l, &back);
    order_free(&copy);
    order_free(&back);
}

/**
 * Remember closed tabs in the list that Reopen Closed Tab goes through, the last ones of very many.
 * @param w (const Win*) still with them
 * @param v (const Tabs*) in their order
 * @return (void)
 */
static void remember(const Win* w, const Tabs* v) {
    size_t i = 0;
    for (size_t at = 0; at < w->tabs.n && i < v->v.n; at++) {
        if (w->tabs.p[at] != v->v.p[i])
            continue;
        if (i + CLOSED_MAX >= v->v.n)
            remember_closed_at(v->v.p[i], (int)(at - i));
        i++;
    }
}

/**
 * Close the chosen tabs. Pinned ones keep their place without a page, as always. In private windows
 * that is for good, too.
 * @param w (Win*)
 * @return (void)
 */
static void close_all(Win* w) {
    if (w->peek)
        peek_close(w);
    if (w->closing || !ask_all(w))
        return;
    PickStep* s = step_take(w);
    step_aside(w, s);
    int n = pick_count(w);
    if (w->closing || !n) {
        step_free(s);
        return;
    }
    Order l  = {0};
    Tabs out = {0}, pins = {0};
    order_take(w, &l);
    sort_out(&l, &out, &pins);
    for (size_t i = 0; i < out.v.n; i++)
        step_keep(s, out.v.p[i], true);
    for (size_t i = 0; i < pins.v.n; i++)
        if (!tab_off(pins.v.p[i]))
            step_keep(s, pins.v.p[i], false);
    remember(w, &out);
    pick_clear(w);
    order_apply(w, &l);
    order_free(&l);
    for (size_t i = 0; i < out.v.n; i++)
        tab_bury(out.v.p[i]);
    for (size_t i = 0; i < pins.v.n; i++)
        if (pins.v.p[i]->win == w)
            tab_unload(pins.v.p[i]);
    const char* kept = pins.v.n ? tr("; the pinned stay in the list") : "";
    vec_free(&out.v);
    vec_free(&pins.v);
    step_show(w);
    if (app.prof.incognito) {
        step_free(s);
        s = NULL;
    }
    char many[96];
    snprintf(many, sizeof many, trn((u64)n, "Closed %d tab", "Closed %d tabs"), n);
    step_done(w, s, "%s%s", many, kept);
}

/**
 * Load the pages of the chosen tabs again. Those that sleep are loaded when they are looked at.
 * @param w (Win*)
 * @return (void)
 */
static void reload_all(Win* w) {
    Tabs v = {0};
    int n = 0, asleep     = 0;
    char m[120], more[96] = "", both[220];
    pick_tabs(w, &v);
    for (size_t i = 0; i < v.v.n; i++) {
        Tab* t = same_home(v.v.p[i]);
        if (!t->win || !t->page) {
            asleep++;
            continue;
        }
        tab_reload(t);
        n++;
    }
    vec_free(&v.v);
    if (asleep)
        snprintf(more, sizeof more, tr("; %d will load when shown"), asleep);
    snprintf(m, sizeof m, trn((u64)n, "Reloading %d tab", "Reloading %d tabs"), n);
    snprintf(both, sizeof both, "%s%s", m, more);
    win_toast(w, both, 0);
}

/**
 * Have the chosen tabs sleep that can, one after the other.
 * @param w (Win*)
 * @return (void)
 */
static void sleep_all(Win* w) {
    Tabs v = {0};
    int n = 0, up         = 0;
    char m[120], more[96] = "", both[220];
    take_all(w, false);
    pick_tabs(w, &v);
    for (size_t i = 0; i < v.v.n; i++) {
        Tab* t = v.v.p[i];
        if (!tab_awake(t))
            continue;
        t->drowsy = t->page && tab_may_sleep(t);
        n += t->drowsy;
        up += !t->drowsy;
    }
    vec_free(&v.v);
    app.sleep_due = 0;
    if (up)
        snprintf(more, sizeof more, tr("; %d in use"), up);
    snprintf(m, sizeof m,
             n || up ? trn((u64)n, "Put %d tab to sleep", "Put %d tabs to sleep")
                     : tr("All of them are asleep already"),
             n);
    snprintf(both, sizeof both, "%s%s", m, more);
    win_toast(w, both, 0);
}

/**
 * Bookmark the pages of the chosen tabs that are not yet.
 * @param w (Win*)
 * @return (void)
 */
static void bookmark_all(Win* w) {
    Tabs v           = {0};
    Map have         = {0};
    VEC(MarkNew) add = {0};
    pick_tabs(w, &v);
    PickStep* s = xcalloc(1, sizeof *s);
    for (size_t i = 0; i < app.prof.marks.n; i++)
        map_set(&have, str_c(app.prof.marks.p[i].url), (void*)1);
    for (size_t i = 0; i < v.v.n; i++) {
        const Tab* t = v.v.p[i];
        Str url      = str_c(t->url);
        if (!is_web_url(url) || map_get(&have, url))
            continue;
        map_set(&have, url, (void*)1);
        char* own = str_dupz(url);
        vec_push(&s->marks, own);
        vec_push(&add, (MarkNew){.url = own, .title = str_dupz(tab_called(t))});
    }
    marks_merge(&app.prof, NULL, 0, add.p, add.n);
    for (size_t i = 0; i < add.n; i++)
        free((char*)add.p[i].title);
    vec_free(&add);
    map_free(&have);
    vec_free(&v.v);
    int n = (int)s->marks.n;
    if (!n) {
        step_free(s);
        win_toast(w, "There is nothing new to bookmark", 0);
        return;
    }
    marks_changed();
    step_done(w, s, trn((u64)n, "Bookmarked %d page", "Bookmarked %d pages"), n);
}

/**
 * Show the chosen tabs in one view, in their order; the active one keeps the input.
 * @param w (Win*)
 * @return (void)
 */
static void view_all(Win* w) {
    Order l = {0};
    order_take(w, &l);
    if (!order_join(&l)) {
        order_free(&l);
        return;
    }
    PickStep* s = step_take(w);
    Tab* on     = win_behind(w);
    Tabs v      = {0};
    pick_tabs(w, &v);
    int n     = (int)v.v.n;
    Tab* show = v.v.p[0];
    for (int i = 0; i < n; i++)
        show = v.v.p[i] == on ? on : show;
    vec_free(&v.v);
    order_apply(w, &l);
    order_free(&l);
    pick_clear(w);
    win_focus(w, FOCUS_PAGE);
    if (show->win == w)
        win_select(w, tabs_find(w, show));
    step_done(w, s, tr("%d pages in one view"), n);
}

/**
 * Tell whether all chosen tabs are pinned.
 * @param w (const Win*)
 * @return (bool)
 */
static bool all_pinned(const Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (pick_has(w, w->tabs.p[i]) && !w->tabs.p[i]->pinned)
            return false;
    return true;
}

/**
 * Tell whether the chosen tabs can be shown in one view: they are not one already.
 * @param w (const Win*)
 * @return (bool)
 */
static bool fit_view(const Win* w) {
    int n = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        n += pick_has(w, w->tabs.p[i]);
    return n > 1 && pick_count(w) <= PANE_MAX && !w->peek;
}

/**
 * Tell whether a command is about the chosen tabs and makes sense for them.
 * @param w (const Win*) or NULL
 * @param cmd (int)
 * @return (int) 1 yes, 0 no, -1 when it is not about them or none is chosen
 */
static int pick_fits(const Win* w, int cmd) {
    if (w && cmd == CMD_PICK_ALL)
        return !w->quick && !w->cover && tabs_count(w, true) + tabs_count(w, false) > 0;
    if (!w || !pick_count(w))
        return -1;
    switch (cmd) {
    case CMD_COPY_URL:
    case CMD_COPY_MARKDOWN:
    case CMD_PIN:
    case CMD_CLOSE_TAB:
    case CMD_RELOAD:
    case CMD_BOOKMARK:
        return 1;
    case CMD_FOLDER_TAB:
        return win_side(w);
    case CMD_SPLIT:
        return fit_view(w);
    case CMD_MOVE_TAB_WINDOW:
        return !all_chosen(w);
    default:
        return -1;
    }
}

/**
 * Tell whether an item of the menu bar can be chosen: it may be about all chosen tabs.
 * @param w (Win*) or NULL
 * @param cmd (int)
 * @param checked (bool*) gets whether it has a check mark
 * @param title (const char**) gets what it says, lasting until the next call; or NULL: as always
 * @return (bool)
 */
bool pick_enabled(Win* w, int cmd, bool* checked, const char** title) {
    static const struct {
        int cmd;
        const char *one, *more;
    } names[] = {
        {CMD_COPY_URL, "Copy %d Address", "Copy %d Addresses"},
        {CMD_COPY_MARKDOWN, "Copy %d Markdown Link", "Copy %d Markdown Links"},
        {CMD_PIN, "Pin %d Tab", "Pin %d Tabs"},
        {CMD_CLOSE_TAB, "Close %d Tab", "Close %d Tabs"},
        {CMD_RELOAD, "Reload %d Tab", "Reload %d Tabs"},
        {CMD_BOOKMARK, "Bookmark %d Tab", "Bookmark %d Tabs"},
        {CMD_FOLDER_TAB, "New Folder with %d Tab", "New Folder with %d Tabs"},
        {CMD_MOVE_TAB_WINDOW, "Move to New Window: %d Tab", "Move to New Window: %d Tabs"}};

    static char text[200];

    int fits = pick_fits(w, cmd);
    *title   = NULL;
    if (fits < 0)
        return win_command_enabled(w, cmd, checked);
    int n = pick_count(w);
    for (size_t i = 0; n && i < ARRAY_LEN(names); i++)
        if (names[i].cmd == cmd) {
            snprintf(text, sizeof text, trn((u64)n, names[i].one, names[i].more), n);
            *title = text;
        }
    *checked = cmd == CMD_PIN && n && all_pinned(w);
    return fits;
}

/**
 * Do to the chosen tabs what an item of their menu says.
 * @param w (Win*)
 * @param what (int) DO_
 * @return (void)
 */
static void pick_do(Win* w, int what) {
    static void (*const acts[])(Win*) = {
        [DO_FOLDER_NEW] = new_folder, [DO_FOLDER_OUT] = out_of_folders, [DO_SPLIT] = view_all,
        [DO_BOOKMARK] = bookmark_all, [DO_RELOAD] = reload_all,         [DO_SLEEP] = sleep_all,
        [DO_CLOSE] = close_all};
    if (w->peek)
        peek_close(w);
    if (w->closing || !pick_count(w))
        return;
    if (what >= DO_SPACE && what < DO_SPACE + space_count())
        to_space(w, what - DO_SPACE);
    else if (what == DO_COPY || what == DO_MARKDOWN)
        copy_all(w, what == DO_MARKDOWN);
    else if (what == DO_PIN)
        pin_all(w, !all_pinned(w));
    else if (what == DO_WINDOW_NEW)
        pick_to_window(w, NULL);
    else if ((size_t)what < ARRAY_LEN(acts) && acts[what])
        acts[what](w);
}

/**
 * Run a command for all chosen tabs, or the one that chooses them.
 * @param w (Win*) with tabs
 * @param cmd (int)
 * @return (bool) false when it is for the active tab
 */
bool pick_command(Win* w, int cmd) {
    static const struct {
        int cmd, what;
    } all[] = {{CMD_COPY_URL, DO_COPY},
               {CMD_COPY_MARKDOWN, DO_MARKDOWN},
               {CMD_PIN, DO_PIN},
               {CMD_CLOSE_TAB, DO_CLOSE},
               {CMD_RELOAD, DO_RELOAD},
               {CMD_BOOKMARK, DO_BOOKMARK},
               {CMD_FOLDER_TAB, DO_FOLDER_NEW},
               {CMD_SPLIT, DO_SPLIT},
               {CMD_MOVE_TAB_WINDOW, DO_WINDOW_NEW}};

    int fits = pick_fits(w, cmd);
    if (fits < 0 || app.in_page)
        return false;
    if (fits && cmd == CMD_PICK_ALL)
        pick_all(w);
    for (size_t i = 0; fits && i < ARRAY_LEN(all); i++)
        if (all[i].cmd == cmd)
            pick_do(w, all[i].what);
    return true;
}

typedef struct Menu {
    MenuItem it[24 + 2 * NAMED + SPACE_MAX];
    char text[12 + 2 * NAMED][200];
    int n, used;
} Menu;

/**
 * Add an item with a text of its own.
 * @param m (Menu*)
 * @param id (int)
 * @param off (bool)
 * @param fmt (const char*) as for printf
 * @return (void)
 */
static __attribute__((format(printf, 4, 5))) void item(Menu* m, int id, bool off, const char* fmt,
                                                       ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->text[m->used], sizeof m->text[0], fmt, ap);
    va_end(ap);
    m->it[m->n++] = (MenuItem){m->text[m->used++], id, off, false};
}

/**
 * Add the folders that the chosen tabs can go to: not those that are chosen themselves.
 * @param w (Win*)
 * @param m (Menu*)
 * @param n (int) chosen tabs
 * @return (void)
 */
static void folder_places(Win* w, Menu* m, int n) {
    bool in = false;
    item(m, DO_FOLDER_NEW, false, trn((u64)n, "New Folder with %d Tab", "New Folder with %d Tabs"),
         n);
    pick_frame(w);
    for (size_t i = 0, k = 0; i < w->folders.list.n && k < NAMED; i++) {
        const Folder *f = w->folders.list.p[i], *up = f;
        while (up && !up->chosen)
            up = up->up;
        if (f->space != w->space || up)
            continue;
        item(m, DO_FOLDER + f->id, false, tr("Move to \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D"),
             STR_ARG(str_cut(str_c(f->name), 60)));
        k++;
    }
    for (size_t i = 0; i < w->tabs.n; i++)
        in |= pick_has(w, w->tabs.p[i]) && w->tabs.p[i]->folder &&
              (!w->tabs.p[i]->folder->chosen || w->tabs.p[i]->folder->up);
    if (in)
        m->it[m->n++] = (MenuItem){"Take Out of Folder", DO_FOLDER_OUT, false, false};
}

/**
 * Add the folders, spaces and windows that the chosen tabs can go to.
 * @param w (Win*)
 * @param m (Menu*)
 * @param n (int) chosen tabs
 * @return (void)
 */
static void place_items(Win* w, Menu* m, int n) {
    m->it[m->n++] = (MenuItem){0};
    item(m, DO_PIN, false,
         all_pinned(w) ? trn((u64)n, "Unpin %d Tab", "Unpin %d Tabs")
                       : trn((u64)n, "Pin %d Tab", "Pin %d Tabs"),
         n);
    if (win_side(w))
        folder_places(w, m, n);
    for (int i = 0; i < space_count(); i++)
        if (i != w->space)
            m->it[m->n++] = (MenuItem){space_label(i), DO_SPACE + i, false, false};
    m->it[m->n++] = (MenuItem){"Move to New Window", DO_WINDOW_NEW, all_chosen(w), false};
    for (size_t i = 0, k = 0; i < app.wins.n && k < NAMED; i++) {
        Win* o = app.wins.p[i];
        if (o == w || o->quick || !win_behind(o) || same_window(w, o))
            continue;
        Str name = o->cover ? space_name(o->space) : tab_label(win_behind(o));
        item(m, DO_WINDOW + (int)i, false, tr("Move to Window \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D"),
             STR_ARG(str_cut(name, 60)));
        k++;
    }
}

/**
 * Do what was chosen in the menu, unless what it is about has gone since.
 * @param w (Win*)
 * @param r (int) number of the item
 * @param to (Win*) the window that it names, or NULL
 * @return (void)
 */
static void menu_choice(Win* w, int r, Win* to) {
    if (r < DO_WINDOW) {
        pick_do(w, r);
        return;
    }
    if (to) {
        bool open = false;
        for (size_t i = 0; i < app.wins.n; i++)
            open |= app.wins.p[i] == to;
        if (w->peek && open)
            peek_close(w);
        if (open && !w->closing)
            pick_to_window(w, to);
        return;
    }
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == r - DO_FOLDER) {
            into_folder(w, w->folders.list.p[i]);
            return;
        }
}

/**
 * Show the menu of the chosen tabs, if the one it is asked for is among them; the choice ends when
 * it is not.
 * @param w (Win*)
 * @param i (int) a tab
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false when the tab has its own menu
 */
bool pick_menu(Win* w, int i, f32 x, f32 y) {
    if (!pick_live(w))
        return false;
    if (!pick_has(w, w->tabs.p[i])) {
        pick_clear(w);
        return false;
    }
    Menu m = {0};
    int n  = pick_count(w);
    if (n == 1)
        m.it[m.n++] = (MenuItem){"Copy Address", DO_COPY, false, false};
    else
        item(&m, DO_COPY, false, trn((u64)n, "Copy %d Address", "Copy %d Addresses"), n);
    m.it[m.n++] = (MenuItem){n == 1 ? "Copy as Markdown Link" : "Copy as Markdown List",
                             DO_MARKDOWN, false, false};
    place_items(w, &m, n);
    m.it[m.n++] = (MenuItem){0};
    if (fit_view(w))
        m.it[m.n++] = (MenuItem){"Open in One View", DO_SPLIT, false, false};
    item(&m, DO_BOOKMARK, false, trn((u64)n, "Bookmark %d Tab", "Bookmark %d Tabs"), n);
    item(&m, DO_RELOAD, false, trn((u64)n, "Reload %d Tab", "Reload %d Tabs"), n);
    item(&m, DO_SLEEP, false, trn((u64)n, "Put %d Tab to Sleep", "Put %d Tabs to Sleep"), n);
    m.it[m.n++] = (MenuItem){0};
    item(&m, DO_CLOSE, false, trn((u64)n, "Close %d Tab", "Close %d Tabs"), n);
    Win* wins[NAMED * 64];
    size_t nwins = MIN(app.wins.n, ARRAY_LEN(wins));
    for (size_t k = 0; k < nwins; k++)
        wins[k] = app.wins.p[k];
    int r   = plat_menu(w, x, y, m.it, m.n);
    Win* to = r >= DO_WINDOW && (size_t)(r - DO_WINDOW) < nwins ? wins[r - DO_WINDOW] : NULL;
    if (r && !w->closing && pick_live(w))
        menu_choice(w, r, to);
    return true;
}

/**
 * Find the tabs of a list from before a drag again, but not those that have gone to another window
 * since: a drag does not bring them back.
 * @param l (Order*)
 * @param w (Win*)
 * @return (bool) false when none is left
 */
static bool find_own(Order* l, Win* w) {
    bool any = false;
    if (!order_find(l, w, 0))
        return false;
    for (size_t i = 0; i < l->items.n; i++) {
        for (int k = l->items.p[i].n; k-- > 0;)
            if (l->items.p[i].page[k].t->win != w)
                order_drop_page(&l->items.p[i], k);
        any |= l->items.p[i].n > 0;
    }
    order_strip(l, false);
    return any;
}

/**
 * Put all tabs back to where they stood when a drag began to move. What came since stays.
 * @param w (Win*)
 * @param s (PickStep*)
 * @return (void)
 */
static void put_back(Win* w, PickStep* s) {
    Order l = {0};
    order_copy(&s->was, &l);
    if (find_own(&l, w))
        order_apply(w, &l);
    order_free(&l);
}

/**
 * End a drag of tabs and leave everything where it was before it.
 * @param w (Win*)
 * @return (bool) false when nothing was moved
 */
bool pick_back(Win* w) {
    PickStep* s = w->pick.dragged;
    if (!s)
        return false;
    w->pick.dragged = NULL;
    w->pick.held    = false;
    put_back(w, s);
    step_free(s);
    step_show(w);
    return true;
}

/**
 * Find where a dragged row stands now, as a place in the list from before the drag.
 * @param now (const Order*)
 * @param was (const Order*) with the chosen ones marked
 * @param t (const Tab*) that stands for it
 * @param to (Target*)
 * @return (bool) false when it is not there
 */
static bool landed(const Order* now, const Order* was, const Tab* t, Target* to) {
    int at = 0, n = (int)now->items.n;
    while (at < n &&
           (now->items.p[at].folder || now->items.p[at].page[now->items.p[at].lead].t != t))
        at++;
    if (at == n)
        return false;
    const Item* x = &now->items.p[at];
    *to           = (Target){x->space, x->up, -1, x->pinned};
    int next      = at + 1;
    while (next < n && now->items.p[next].on && now->items.p[next].level == x->level)
        next = order_end(now, next);
    const Item* y = next < n ? &now->items.p[next] : NULL;
    if (!y || y->pinned != x->pinned || (y->pinned && (y->space != x->space || y->up != x->up)))
        return true;
    for (int i = 0; i < (int)was->items.n && to->before < 0; i++) {
        const Item* z = &was->items.p[i];
        if (y->folder ? z->folder == y->folder : z->n && z->page[0].id == y->page[0].id)
            to->before = i;
    }
    return true;
}

/**
 * End the dragging of a chosen tab: the others go where it is, in the order they had, and chosen
 * folders with all that is in them.
 * @param w (Win*)
 * @param t (Tab*) that was under the pointer, already in its new place
 * @param torn (bool) let go of outside of the list, for a window of their own
 * @return (bool) false when it is not a chosen one
 */
bool pick_drop(Win* w, Tab* t, bool torn) {
    PickStep* s = w->pick.dragged;
    t           = split_head(t);
    if (!s || !w->pick.held || !pick_has(w, t)) {
        step_free(s);
        w->pick.dragged = NULL;
        w->pick.held    = false;
        return false;
    }
    if (torn) {
        pick_back(w);
        if (!w->closing && !all_chosen(w))
            pick_to_window(w, NULL);
        return true;
    }
    w->pick.dragged = NULL;
    w->pick.held    = false;
    if (w->folders.into)
        folder_put(w, w->folders.into, t);
    w->folders.into = NULL;
    int n           = pick_count(w);
    Order now = {0}, l = {0};
    Target to;
    order_take(w, &now);
    order_copy(&s->was, &l);
    bool ok = find_own(&l, w) && landed(&now, &l, t, &to) && order_move(&l, to, MOVE_ALL);
    order_free(&now);
    if (!ok)
        put_back(w, s);
    finish(w, s, &l, ok, trn((u64)n, "Moved %d tab", "Moved %d tabs"), n);
    return true;
}
