#include "kit.h"
#include "window_priv.h"
#include "motion.h"
#include <stdio.h>

#define GAP 4.f
#define LINE 2.f
#define FRAME 2.f
#define BAR 24.f
#define BUTTON 24.f
#define NEAR 34.f
#define BAND 26.f
#define REACH .3f
#define SETTLE 2

/**
 * Return the room that a view leaves around its pages: only a line in Full Page View.
 * @param w (const Win*)
 * @return (SplitRoom)
 */
static SplitRoom room(const Win* w) { return (SplitRoom){w->bare.on ? LINE : GAP, 170, 130}; }

/**
 * Tell whether the page with the input has an element in fullscreen, which gets all the room.
 * @param base (const Tab*)
 * @return (bool)
 */
static bool one_alone(const Tab* base) {
    return base->split && base->page && page_filled(base->page);
}

/**
 * Return where a dragged tab, link or page would go.
 * @param w (Win*)
 * @return (Rect) empty when it would go nowhere
 */
static Rect landing(Win* w) {
    const Tab* at = w->panes.at;
    if (!at || tabs_find(w, at) < 0)
        return (Rect){0};
    if (w->panes.swap)
        return w->g.panes.pane[split_pane(at)];
    bool here = w->panes.lift && w->panes.lift->split == at->split;
    if (!here && split_count(at) >= PANE_MAX)
        return (Rect){0};
    int k;
    SplitPlaces g;
    SplitPlan p = split_with(at, here ? w->panes.lift : NULL, w->panes.edge, w->panes.all, &k);
    split_place(&p, w->g.area, room(w), &g);
    return g.pane[k];
}

/**
 * Place the pages of the view on show, their bars and what is between them.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void panes_layout(Win* w, Geom* g) {
    Tab* base = win_base(w);
    int rest  = w->peek ? 1 : 0;
    g->page   = g->area;
    if (base && base->split && !one_alone(base)) {
        split_place(&base->split->plan, g->area, room(w), &g->panes);
        g->pane_bar = w->bare.on ? 0 : BAR;
        for (int i = 0; i < g->panes.npanes; i++) {
            Rect p          = grow(g->panes.pane[i], w->bare.on ? 0 : -FRAME);
            f32 bar         = g->pane_bar;
            g->pane_page[i] = (Rect){p.x, p.y + bar, MAX(0, p.w), MAX(0, p.h - bar)};
            if (split_tab(base, i) == base)
                g->page = g->pane_page[i];
            else
                g->rest[rest++] = g->pane_page[i];
        }
    }
    if (w->peek)
        g->rest[0] = g->page;
    g->drop = landing(w);
}

/**
 * Return the bar of a pane.
 * @param g (const Geom*)
 * @param i (int)
 * @return (Rect) empty when there are fewer
 */
Rect panes_bar(const Geom* g, int i) {
    if (i >= g->panes.npanes || !(g->pane_bar > 0))
        return (Rect){0};
    Rect p = grow(g->panes.pane[i], -FRAME);
    return (Rect){p.x, p.y, MAX(0, p.w), BAR};
}

/**
 * Return a control of the bar of a pane, or the whole bar.
 * @param g (const Geom*)
 * @param i (int) as HitId.i of H_PANE
 * @return (Rect) empty when it is not shown
 */
Rect panes_rect(const Geom* g, int i) {
    int pane = i / PP__N;
    if (i < 0 || pane >= g->panes.npanes || !(g->pane_bar > 0))
        return (Rect){0};
    Rect b = panes_bar(g, pane);
    f32 y = b.y + 1, h = BAR - 2, left = b.x + 3 * BUTTON + 2, right = b.x + b.w - BUTTON;
    f32 even = b.x + b.w - (left - b.x);
    switch (i % PP__N) {
    case PP_GRIP:
        return (Rect){b.x, y, BUTTON, h};
    case PP_BACK:
        return (Rect){b.x + BUTTON, y, BUTTON, h};
    case PP_RELOAD:
        return (Rect){b.x + 2 * BUTTON, y, BUTTON, h};
    case PP_CLOSE:
        return (Rect){right, y, BUTTON, h};
    default:
        right = even - left > 170 ? even : right - 2;
        return (Rect){left, y, MAX(0, right - left), h};
    }
}

/**
 * Return the room between two panes as it can be grabbed, up to the pages.
 * @param g (const Geom*)
 * @param i (int)
 * @return (Rect) empty when there are fewer
 */
Rect panes_divider(const Geom* g, int i) {
    if (i < 0 || i >= g->panes.nbars)
        return (Rect){0};
    const SplitBar* b = &g->panes.bar[i];
    f32 x = b->down ? 0 : FRAME, y = b->down ? FRAME : 0;
    return (Rect){b->r.x - x, b->r.y - y, b->r.w + 2 * x, b->r.h + 2 * y};
}

/**
 * Return what is at a point of the pages.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
HitId panes_hit(Win* w, f32 x, f32 y) {
    const Geom* g = &w->g;
    for (int i = 0; i < g->panes.nbars; i++)
        if (in(panes_divider(g, i), x, y))
            return (HitId){H_SPLIT_BAR, i};
    for (int i = 0; i < g->panes.npanes; i++) {
        if (!in(g->panes.pane[i], x, y))
            continue;
        for (int k = 0; k < PP__N; k++)
            if (in(panes_rect(g, i * PP__N + k), x, y))
                return (HitId){H_PANE, i * PP__N + k};
        if (!in(g->pane_page[i], x, y))
            return (HitId){H_PANE, i * PP__N + PP_GRIP};
        return split_tab(win_base(w), i) == win_base(w) ? (HitId){H_PAGE, 0} : (HitId){H_PAGE2, i};
    }
    return (HitId){H_PAGE, 0};
}

/**
 * Return the pointer for what it is on.
 * @param w (const Win*)
 * @param h (HitId)
 * @return (int) CUR_
 */
int panes_cursor(const Win* w, HitId h) {
    if (w->panes.lift)
        return CUR_GRABBING;
    if (h.kind == H_SPLIT_BAR && h.i < w->g.panes.nbars)
        return w->g.panes.bar[h.i].down ? CUR_ROW_RESIZE : CUR_COL_RESIZE;
    return h.kind == H_PANE && h.i % PP__N == PP_GRIP ? CUR_GRAB : CUR_DEFAULT;
}

/**
 * Append the name of a control of a bar.
 * @param w (Win*)
 * @param i (int)
 * @param b (Buf*)
 * @return (void)
 */
void panes_name(Win* w, int i, Buf* b) {
    static const char* const names[] = {[PP_GRIP]   = "Drag to move this page, click for more",
                                        [PP_BACK]   = "Back",
                                        [PP_RELOAD] = "Reload",
                                        [PP_ADDR]   = "",
                                        [PP_CLOSE]  = "Close this page"};
    const Tab* t                     = split_tab(win_base(w), i / PP__N);
    if (!t)
        return;
    if (i % PP__N == PP_ADDR)
        buf_puts(b, str_sub(pages_is_new_tab(tab_url(t)) ? tab_label(t) : tab_url(t), 0, 160));
    else
        buf_puts(b, i % PP__N == PP_RELOAD && t->loading ? tr_text(S("Stop loading"))
                                                         : str_c(names[i % PP__N]));
}

/**
 * Tell whether the buttons of a bar are wanted: the pointer or the keyboard is near.
 * @param w (Win*)
 * @param i (int) the pane
 * @return (bool)
 */
static bool wanted(Win* w, int i) {
    HitId k = access_at(w), at = w->press.kind == H_PANE ? w->press : k;
    if (at.kind == H_PANE)
        return at.i / PP__N == i;
    Rect r = panes_bar(&w->g, i);
    r.h += NEAR;
    return !w->page_down && !w->peek && !w->drag.on && in(r, w->mx, w->my);
}

/**
 * Have the bars drawn whose buttons should come or go now that the pointer has moved.
 * @param w (Win*)
 * @return (void)
 */
void panes_point(Win* w) {
    for (int i = 0; i < w->g.panes.npanes; i++)
        if (w->panes.near[i] != wanted(w, i))
            win_dirty(w, DIRTY(L_BAR1 + i));
}

/**
 * Let the buttons of the bars come and go.
 * @param w (Win*)
 * @param dt (f32) ms
 * @return (bool) true while some do
 */
bool panes_animate(Win* w, f32 dt) {
    bool moving = false;
    for (int i = 0; i < w->g.panes.npanes; i++) {
        if (!motion_fade(&w->panes.near[i], wanted(w, i), MOTION_ENTER, dt))
            continue;
        w->dirty |= DIRTY(L_BAR1 + i);
        moving = true;
    }
    return moving;
}

/**
 * Draw the frame of a dragged view's landing place, with the icon and the title of what goes there.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void panes_paint_landing(Win* w, Canvas* c, const Theme* t) {
    Rect r   = w->g.drop;
    Tab* tab = w->panes.lift ? w->panes.lift : w->drag.on ? w->drag.tab : NULL;
    ui_rrect(c, r, 9, col_a(t->accent, .22f));
    ui_border(c, r, 9, 2, col_a(t->accent, .8f));
    f32 cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (!tab) {
        ui_icon(c, IC_SPLIT, cx, cy, 30, t->accent);
        return;
    }
    Str title = str_sub(tab_label(tab), 0, 200);
    f32 tw = MIN(ui_text_w(title, T_TAB_ON), MAX(0, MIN(260, r.w - 76))), all = tw + 44;
    Rect card = {roundf(cx - all / 2), roundf(cy - 17), all, 34};
    paint_card(c, t, card, 9, 1 / w->dpr);
    paint_tab_icon(c, t, tab, card.x + 18, cy, now_ms());
    ui_text(c, (Rect){card.x + 32, card.y, tw + 1, card.h}, title, T_TAB_ON, t->text, TX_FADE);
}

/**
 * Draw the room between two panes while the pointer or the keyboard has it: a line to pull at.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @return (void)
 */
void panes_paint_divider(Win* w, Canvas* c, const Theme* t, int i) {
    Rect r    = panes_divider(&w->g, i);
    bool grab = w->press.kind == H_SPLIT_BAR || access_at(w).kind == H_SPLIT_BAR;
    bool flat = r.w > r.h;
    f32 len   = MIN(44, (flat ? r.w : r.h) / 2);
    Point m   = {r.x + r.w / 2, r.y + r.h / 2};
    Rect line =
        flat ? (Rect){m.x - len / 2, m.y - 2, len, 4} : (Rect){m.x - 2, m.y - len / 2, 4, len};
    ui_rrect(c, line, 2, grab ? t->accent : col_a(t->text, .45f));
}

/**
 * Return the divider to draw: the one that is dragged, has the keyboard or is under the pointer.
 * @param w (Win*)
 * @return (int) -1 for none
 */
int panes_lit(Win* w) {
    HitId k = access_at(w);
    return w->press.kind == H_SPLIT_BAR               ? w->press.i
           : k.kind == H_SPLIT_BAR                    ? k.i
           : w->hover.kind == H_SPLIT_BAR && !w->peek ? w->hover.i
                                                      : -1;
}

/**
 * Draw one button of a bar.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int) as HitId.i
 * @param ic (Icon)
 * @param a (f32) how much of it shows
 * @return (void)
 */
static void bar_button(Win* w, Canvas* c, const Theme* t, int i, Icon ic, f32 a) {
    Rect r = panes_rect(&w->g, i);
    if (a > 0)
        paint_hot(w, c, t, r, 6, H_PANE, i);
    ui_icon(c, ic, r.x + r.w / 2, r.y + r.h / 2, 13, col_a(t->text, a));
}

/**
 * Draw the handle of a bar: two columns of dots.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int) as HitId.i
 * @param a (f32) how much of it shows
 * @return (void)
 */
static void paint_grip(Win* w, Canvas* c, const Theme* t, int i, f32 a) {
    Rect r = panes_rect(&w->g, i);
    if (a > 0)
        paint_hot(w, c, t, r, 6, H_PANE, i);
    for (int k = 0; k < 6; k++) {
        Point m = {r.x + r.w / 2 + (k % 2 ? 2.5f : -2.5f), r.y + r.h / 2 + (f32)(k / 2 - 1) * 5};
        ui_rrect(c, (Rect){m.x - 1.2f, m.y - 1.2f, 2.4f, 2.4f}, 1.2f, col_a(t->text, a * .75f));
    }
}

/**
 * Return what a bar calls its page: the host, or the title of a page that has none.
 * @param t (const Tab*)
 * @return (Str)
 */
static Str bar_label(const Tab* t) {
    Str h = url_host_of(tab_url(t));
    if (str_starts(h, S("www.")))
        h = str_sub(h, 4, h.n);
    return str_sub(h.n ? h : tab_label(t), 0, 120);
}

/**
 * Draw the bar of a pane. Its buttons show while the pointer is near.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param i (int)
 * @return (void)
 */
void panes_paint_bar(Win* w, Canvas* c, int i) {
    Theme t  = chrome_theme(w);
    Tab* tab = split_tab(win_base(w), i);
    int id   = i * PP__N;
    f32 a    = w->panes.near[i];
    if (!tab || i >= w->g.panes.npanes)
        return;
    bool back = tab->page && page_can_go(tab_web_page(tab), -1), on = tab == win_base(w);
    if (a > 0) {
        paint_grip(w, c, &t, id + PP_GRIP, a);
        bar_button(w, c, &t, id + PP_BACK, IC_BACK, a * (back ? 1 : .3f));
        bar_button(w, c, &t, id + PP_RELOAD, tab->loading ? IC_STOP : IC_RELOAD, a);
        bar_button(w, c, &t, id + PP_CLOSE, IC_CLOSE, a);
    }
    Rect r    = panes_rect(&w->g, id + PP_ADDR);
    Str label = bar_label(tab);
    f32 tw    = MIN(ui_text_w(label, T_SMALL), MAX(0, r.w - 30)),
        x     = roundf(r.x + (r.w - tw - 20) / 2);
    paint_hot(w, c, &t, (Rect){x - 8, r.y, tw + 36, r.h}, 6, H_PANE, id + PP_ADDR);
    canvas_save(c);
    if (!on && !app.more_contrast)
        canvas_set_alpha(c, .7f);
    paint_tab_icon(c, &t, tab, x + 7, r.y + r.h / 2, now_ms());
    canvas_restore(c);
    ui_text(c, (Rect){x + 20, r.y, tw + 1, r.h}, label, T_SMALL, on ? t.text : t.dim, TX_FADE);
    if (tab->bar_a > 0)
        paint_load_bar(c, &t, tab, panes_bar(&w->g, i));
}

/**
 * Return the frame that tells which page of the view has the input.
 * @param w (Win*)
 * @param color (Color*) the accent color while that page has the keyboard
 * @return (Rect) empty when there is one page only
 */
Rect panes_frame(Win* w, Color* color) {
    const Tab* t = win_base(w);
    if (!t || !w->g.panes.npanes || w->peek || w->bare.on)
        return (Rect){0};
    Theme th = chrome_theme(w);
    *color   = w->key && w->focus == FOCUS_PAGE ? th.accent : col_a(th.text, .3f);
    return w->g.panes.pane[split_pane(t)];
}

/**
 * Forget what was being dragged to a place in the view.
 * @param w (Win*)
 * @return (void)
 */
void panes_aim_off(Win* w) {
    if (!w->panes.at && !w->panes.lift && !w->panes.out)
        return;
    w->panes.at   = NULL;
    w->panes.lift = NULL;
    w->panes.out  = false;
    win_dirty(w, DIRTY_UI);
}

/**
 * Find where in the view something would go that is dropped at a point, and show that.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param reach (f32) share of a pane that counts as its edge
 * @return (bool) false when it would not go into the view
 */
bool panes_aim(Win* w, f32 x, f32 y, f32 reach) {
    Tab *base = win_base(w), *was = w->panes.at, *own = w->panes.lift, *at = NULL;
    Rect a = w->g.area, r = a;
    u8 edge  = w->panes.edge;
    bool all = false, swap = false;
    if (base && !w->peek && !w->cover && in(a, x, y)) {
        at = base;
        for (int i = 0; i < w->g.panes.npanes; i++)
            if (in(grow(w->g.panes.pane[i], GAP / 2), x, y)) {
                at = split_tab(base, i);
                r  = w->g.panes.pane[i];
            }
        f32 whole[] = {x - a.x, a.x + a.w - x, y - a.y, a.y + a.h - y};
        f32 part[]  = {(x - r.x) / r.w, (r.x + r.w - x) / r.w, (y - r.y) / r.h,
                       (r.y + r.h - y) / r.h};
        int wide = 0, near = 0;
        for (int i = 1; i < 4; i++) {
            wide = whole[i] < whole[wide] ? i : wide;
            near = part[i] < part[near] ? i : near;
        }
        all  = split_count(base) > (own ? 2 : 1) && whole[wide] < BAND;
        edge = (u8)(all ? wide : near);
        swap = own && !all && part[near] >= reach;
        if (!all && (at == own || (!own && part[near] >= reach)))
            at = NULL;
    }
    if (at != was ||
        (at && (edge != w->panes.edge || all != w->panes.all || swap != w->panes.swap)))
        win_dirty(w, DIRTY(L_TIP));
    w->panes.at   = at;
    w->panes.edge = edge;
    w->panes.all  = all;
    w->panes.swap = swap;
    return at != NULL;
}

/**
 * Put a tab where panes_aim has found a place.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void panes_land(Win* w, Tab* t) {
    Tab* at = w->panes.at;
    if (t && at && w->panes.swap)
        split_swap(t, at);
    else if (at)
        split_add(w, at, t, w->panes.edge, w->panes.all);
    panes_aim_off(w);
}

/**
 * Follow the pointer while a bar or a divider is pressed.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false when none is
 */
bool panes_drag(Win* w, f32 x, f32 y) {
    HitId p   = w->press;
    Tab* base = win_base(w);
    if (p.kind == H_SPLIT_BAR && base->split && p.i < w->g.panes.nbars) {
        f32 to = (w->g.panes.bar[p.i].down ? y : x) - w->drag.grab;
        split_move(&base->split->plan, w->g.area, room(w), p.i, to);
        chrome_layout(w);
        win_dirty(w, DIRTY_UI);
        return true;
    }
    if (p.kind != H_PANE || (p.i % PP__N != PP_GRIP && p.i % PP__N != PP_ADDR))
        return p.kind == H_SPLIT_BAR;
    Tab* t = split_tab(base, p.i / PP__N);
    if (!w->panes.lift && t && base->split &&
        fabsf(x - w->drag.start_x) + fabsf(y - w->drag.start_y) > 5) {
        w->panes.lift = t;
        w->tip_on     = false;
        plat_cursor(w, CUR_GRABBING);
    }
    if (!w->panes.lift)
        return true;
    if (!base->split || t != w->panes.lift) {
        panes_aim_off(w);
        w->press = (HitId){0, 0};
        return true;
    }
    w->panes.out = !panes_aim(w, x, y, REACH) && !in(w->g.area, x, y);
    win_dirty(w, DIRTY(L_TIP));
    return true;
}

/**
 * Get ready to drag what is pressed; a second click on a divider makes the panes at it even.
 * @param w (Win*)
 * @param h (HitId) a divider or a part of a bar
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @return (void)
 */
void panes_press(Win* w, HitId h, f32 x, f32 y, int clicks) {
    Tab* base       = win_base(w);
    w->drag.start_x = x;
    w->drag.start_y = y;
    if (h.kind == H_PANE) {
        Tab* t = split_tab(base, h.i / PP__N);
        if (t && h.i % PP__N != PP_CLOSE)
            win_select(w, tabs_find(w, t));
        return;
    }
    const SplitBar* b = &w->g.panes.bar[h.i];
    w->drag.grab      = b->down ? y - (b->r.y + b->r.h / 2) : x - (b->r.x + b->r.w / 2);
    if (clicks < 2 || !base->split)
        return;
    split_even(&base->split->plan, b->line);
    w->press = (HitId){0, 0};
    split_refit(w);
}

/**
 * Let go of a page that is dragged by its bar: at another place of the view, over the list of tabs
 * or outside of the window.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false when none is
 */
bool panes_drop(Win* w, f32 x, f32 y) {
    Tab* t   = w->panes.lift;
    bool out = w->panes.out;
    if (!t)
        return false;
    plat_cursor(w, CUR_DEFAULT);
    if (tabs_find(w, t) < 0 || !t->split || !out) {
        panes_land(w, tabs_find(w, t) < 0 ? NULL : t);
        return true;
    }
    panes_aim_off(w);
    split_end(t);
    if (win_select_tab(w, t) && (x < -40 || y < -40 || x > w->w + 40 || y > w->h + 40))
        win_command(w, CMD_MOVE_TAB_WINDOW);
    return true;
}

/**
 * Add a tab to the view on show where the user names no place: in the largest pane, beside or below
 * its page, so that four become a grid. Of panes as large as each other the active one is taken.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (bool) false when there is no room
 */
bool panes_join(Win* w, Tab* t) {
    Tab *base = win_base(w), *at = base;
    chrome_layout(w);
    Rect r = base->split && w->g.panes.npanes ? w->g.panes.pane[split_pane(base)] : w->g.area;
    for (int i = 0; i < w->g.panes.npanes; i++) {
        Rect p = w->g.panes.pane[i];
        if (p.w * p.h > r.w * r.h * 1.1f && split_tab(base, i) != t) {
            at = split_tab(base, i);
            r  = p;
        }
    }
    return split_add(w, at, t, base->split && r.h > r.w ? EDGE_BOTTOM : EDGE_RIGHT, false);
}

/**
 * Show the menu of a pane, which gets the input, and do what is chosen.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void panes_menu(Win* w, int i, f32 x, f32 y) {
    Tab* t = split_tab(win_base(w), i);
    if (!t || !t->split)
        return;
    t = win_select_tab(w, t);
    if (!t)
        return;
    bool full     = split_count(t) >= PANE_MAX;
    MenuItem it[] = {{"Add a Page\xE2\x80\xA6", CMD_SPLIT, full, 0},
                     {0},
                     {"Swap with Next Page", CMD_PANE_SWAP, 0, 0},
                     {"Swap Rows and Columns", CMD_PANES_TURN, 0, 0},
                     {"Make Sizes Even", CMD_PANES_EVEN, 0, 0},
                     {0},
                     {"Take Out into a Tab", CMD_PANE_OUT, 0, 0},
                     {"End Split View", CMD_PANES_APART, 0, 0},
                     {"Close This Page", CMD_PANE_CLOSE, 0, 0}};
    int r         = plat_menu(w, x, y, it, ARRAY_LEN(it));
    if (r)
        win_command(w, r);
}

/**
 * Do what a click on a control of a bar does.
 * @param w (Win*)
 * @param i (int) as HitId.i
 * @return (void)
 */
void panes_click(Win* w, int i) {
    Tab* t = split_tab(win_base(w), i / PP__N);
    Rect r = panes_rect(&w->g, i);
    if (!t)
        return;
    if (i % PP__N == PP_CLOSE) {
        pane_close(t);
        return;
    }
    if (!win_select_tab(w, t))
        return;
    if (i % PP__N == PP_GRIP)
        panes_menu(w, i / PP__N, r.x, r.y + r.h);
    else
        win_command(w, i % PP__N == PP_BACK   ? CMD_BACK
                       : i % PP__N == PP_ADDR ? CMD_LOCATION
                       : t->loading           ? CMD_STOP
                                              : CMD_RELOAD);
}

/**
 * Move a divider with the keyboard, along the axis it moves on.
 * @param w (Win*)
 * @param i (int)
 * @param by (int) steps
 * @return (void)
 */
void panes_step(Win* w, int i, int by) {
    Tab* t = win_base(w);
    if (!t->split || i >= w->g.panes.nbars)
        return;
    const SplitBar* b = &w->g.panes.bar[i];
    f32 at            = b->down ? b->r.y + b->r.h / 2 : b->r.x + b->r.w / 2;
    split_move(&t->split->plan, w->g.area, room(w), i, at + 24 * (f32)by);
    split_refit(w);
}

/**
 * Tell whether a page waits for its new size: while a divider is dragged, one that takes long to
 * lay out must not hold up the pointer.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @param now (f64)
 * @return (bool)
 */
bool panes_wait(const Win* w, const Tab* t, f64 now) {
    return w->press.kind == H_SPLIT_BAR && now < t->fit_at + t->fit_ms * SETTLE;
}

/**
 * Return how much wider the icons of the view of a tab are than one.
 * @param t (const Tab*)
 * @return (f32)
 */
f32 panes_icons_w(const Tab* t) { return (f32)(split_count(t) - 1) * VIEW_ICON; }

/**
 * Draw the icons of all pages in the view of a tab, the one with the input at full strength.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param tab (Tab*)
 * @param x (f32) middle of the first
 * @param y (f32)
 * @param now (f64)
 * @return (void)
 */
void panes_icons(Canvas* c, const Theme* t, Tab* tab, f32 x, f32 y, f64 now) {
    for (int i = 0; i < split_count(tab); i++) {
        Tab* p = split_tab(tab, i);
        canvas_save(c);
        if (p != tab && !app.more_contrast)
            canvas_set_alpha(c, .6f);
        paint_tab_icon(c, t, p, x + (f32)i * VIEW_ICON, y, now);
        canvas_restore(c);
    }
}
