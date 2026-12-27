#include "kit.h"
#include "pick.h"
#include "live.h"
#include "shelf.h"
#include "motion.h"
#include <stdio.h>

#define SIDE_MIN 216.f
#define SIDE_MAX 400.f
#define PAD 8.f
#define BTN (app.touch ? 40.f : 28.f)
#define LINE_H (app.prof.set.compact ? 13.f : 17.f)

/**
 * Return the width of the sidebar in this window.
 * @param w (const Win*)
 * @return (f32)
 */
f32 side_width(const Win* w) {
    if (win_phone(w))
        return phone_side(w);
    f32 want = CLAMP(app.prof.set.side_w, SIDE_MIN, SIDE_MAX);
    return roundf(MAX(SIDE_MIN, MIN(want, w->w * .5f)));
}

/**
 * Tell whether the sidebar stands beside the page and does not float over it.
 * @param w (const Win*)
 * @return (bool)
 */
bool side_docked(const Win* w) { return win_side(w) && !win_tucked(w); }

/**
 * Place the first two rows: window buttons, navigation and the address.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_head(Win* w, Geom* g) {
    Rect s = g->side;
    f32 y = 6, right = s.x + s.w - PAD;
    f32 x       = s.x + (w->fullscreen || app.own_frame ? PAD : 82);
    g->menu     = app.own_frame ? (Rect){x, y, BTN, BTN} : (Rect){0};
    g->toggle   = (Rect){x + (app.own_frame ? BTN + 2 : 0), y, BTN, BTN};
    g->reload   = (Rect){right - BTN, y, BTN, BTN};
    g->forward  = (Rect){right - 2 * BTN, y, BTN, BTN};
    g->back     = (Rect){right - 3 * BTN, y, BTN, BTN};
    g->pill     = (Rect){s.x + PAD, y + BTN + 8, s.w - 2 * PAD,
                     app.touch              ? 42
                         : app.prof.set.compact ? 28
                                                : 32};
    f32 in_y    = g->pill.y + (g->pill.h - 24) / 2;
    g->security = (Rect){g->pill.x + 3, in_y, 26, 24};
    f32 end     = g->pill.x + g->pill.w - 4;
    g->shield   = (Rect){0};
    g->star     = (Rect){0};
    if (shield_shown(w)) {
        f32 sw    = shield_width(w);
        g->shield = (Rect){end - sw, in_y, sw, 24};
        end -= sw;
    }
    if (star_shown(w)) {
        g->star = (Rect){end - 26, in_y, 26, 24};
        end -= 26;
    }
    g->reader = reader_shown(w) ? (Rect){end - 26, in_y, 26, 24} : (Rect){0};
    end -= rect_empty(g->reader) ? 0 : 26;
    end -= permit_icon_layout(w, g, end, in_y);
    f32 tx       = g->pill.x + 31;
    g->pill_text = (Rect){tx, g->pill.y, MAX(10, end - tx - 2), g->pill.h};
}

/**
 * Scroll the list to the row with the keyboard, or to the active tab.
 * @param w (Win*) the pinned rows have their places from 0 down
 * @param g (const Geom*)
 * @param above (f32) height of the pinned rows
 * @return (void)
 */
static void scroll_to_row(Win* w, const Geom* g, f32 above) {
    HitId row = access_row(w);
    f32 at = above + LINE_H + SIDE_STEP, tall = SIDE_STEP;
    if (w->focus == FOCUS_CHROME && (w->kbd.kind == H_NEW_TAB || w->kbd.kind == H_TIDY)) {
        at = above;
        tall += LINE_H;
    } else if (row.kind == H_FOLDER)
        at = w->folders.list.p[row.i]->y;
    else if (row.i >= (int)w->tabs.n || w->tabs.p[row.i]->fav)
        return;
    else if (w->tabs.p[row.i]->pinned)
        at = w->tabs.p[row.i]->ty;
    else
        for (int i = 0; i < row.i; i++)
            at += tab_shown(w, w->tabs.p[i]) && !w->tabs.p[i]->pinned ? SIDE_STEP : 0;
    w->tab_scroll  = MIN(w->tab_scroll, at - FADE);
    w->tab_scroll  = MAX(w->tab_scroll, at + tall + FADE - g->list.h);
    w->show_active = false;
}

/**
 * Give every tab of the space its row, pinned tabs first, and place the line and the button.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_rows(Win* w, Geom* g) {
    int pins = tabs_count(w, true), rest = tabs_count(w, false), r = 0;
    bool invite = !pins && !folders_here(w) && w->drag.on && w->drag.moved;
    f32 above   = invite ? SIDE_STEP : folders_layout(w, PAD, g->side.w - 2 * PAD);
    g->list_h   = above + LINE_H + SIDE_STEP * (f32)(rest + 1);
    f32 was     = w->tab_scroll;
    if (w->show_active)
        scroll_to_row(w, g, above);
    w->tab_scroll = CLAMP(w->tab_scroll, 0, MAX(0, g->list_h - g->list.h));
    g->pins_y     = g->list.y - w->tab_scroll;
    g->line       = (Rect){g->side.x + PAD, g->pins_y + above, g->side.w - 2 * PAD, LINE_H};
    g->new_tab    = (Rect){g->line.x, g->line.y + LINE_H, g->line.w, SIDE_ROW};
    g->rest_y     = g->new_tab.y + SIDE_STEP;
    g->tidy       = (Rect){0};
    w->line_y += was - w->tab_scroll;
    if (tidy_count(w))
        g->tidy = (Rect){g->line.x + g->line.w - 46, g->line.y + LINE_H / 2 - 10.5f, 46, 20};
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        if (t->fav)
            continue;
        t->vy += was - w->tab_scroll;
        if (!tab_shown(w, t)) {
            t->tw = 0;
            continue;
        }
        if (t->pinned) {
            t->ty += g->pins_y;
            continue;
        }
        t->tx = PAD;
        t->tw = g->side.w - 2 * PAD;
        t->ty = g->rest_y + SIDE_STEP * (f32)r++;
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f->vy += was - w->tab_scroll;
        f->y += f->space == w->space ? g->pins_y : 0;
        f->end += f->space == w->space ? g->pins_y : 0;
    }
}

/**
 * Place the last row: downloads, a dot for every space, and the button for a new one.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_foot(Win* w, Geom* g) {
    Rect s       = g->side;
    f32 y        = s.h - BTN - 7;
    int n        = space_count();
    g->downloads = app.prof.dls.n ? (Rect){s.x + PAD, y, BTN, BTN} : (Rect){0};
    g->space_add = (Rect){s.x + s.w - PAD - BTN, y, BTN, BTN};
    g->ndots     = n > 1 ? n : 0;
    f32 step     = MIN(20, (s.w - 2 * (PAD + BTN) - 8) / (f32)n);
    for (int i = 0; i < g->ndots; i++)
        g->dots[i] = (Rect){s.x + s.w / 2 + ((f32)i - (f32)n / 2) * step, y + 4, step, 20};
}

/**
 * Compute the geometry of the sidebar, which may be partly out of the window.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void side_layout(Win* w, Geom* g) {
    f32 W = side_width(w), a = side_docked(w) ? 1 : w->side_a;
    g->side = (Rect){-snap((1 - a) * (W + 24), w->dpr), 0, W, w->h};
    layout_head(w, g);
    f32 y         = favs_layout(w, g, g->pill.y + g->pill.h + 8);
    g->space_name = (Rect){0};
    if (space_count() > 1) {
        g->space_name = (Rect){g->side.x + PAD, y, g->side.w - 2 * PAD, 24};
        y += 26;
    }
    y = private_row(g, y);
    y += ext_side_layout(w, g, (Rect){g->pill.x, y, g->pill.w, 28});
    const f32 play = player_layout(w, g, w->h - SIDE_FOOT);
    g->list        = (Rect){g->side.x, y, g->side.w, MAX(0, w->h - y - SIDE_FOOT - play)};
    layout_rows(w, g);
    layout_foot(w, g);
}

/**
 * Return the row of a tab as drawn.
 * @param w (Win*)
 * @param i (int)
 * @return (Rect)
 */
static Rect row_rect(Win* w, int i) {
    Tab* t = w->tabs.p[i];
    return (Rect){w->g.side.x + t->vx, t->vy, w->g.side.w - PAD - t->vx, SIDE_ROW};
}

/**
 * Return where a row takes clicks: also beside it, where the lines of its folders are.
 * @param w (const Win*)
 * @param r (Rect) the row as drawn
 * @return (Rect)
 */
Rect side_reach(const Win* w, Rect r) {
    f32 x = MIN(r.x, w->g.line.x);
    return (Rect){x, r.y, r.x + r.w - x, r.h};
}

/**
 * Return the close button of a row, empty for a pinned tab that was closed. It dismisses an entry
 * of a feed.
 * @param w (Win*)
 * @param i (int)
 * @return (Rect)
 */
Rect side_close_rect(Win* w, int i) {
    Rect r = row_rect(w, i);
    if ((tab_off(w->tabs.p[i]) && !live_unopened(w->tabs.p[i])) || w->tabs.p[i]->fav)
        return (Rect){0};
    const f32 size = app.touch ? 40 : 22;
    return (Rect){r.x + r.w - size - 5, r.y + (r.h - size) / 2, size, size};
}

/**
 * Return what is at a point of the list of tabs.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
static HitId hit_list(Win* w, f32 x, f32 y) {
    Geom* g = &w->g;
    if (in(g->tidy, x, y))
        return (HitId){H_TIDY, 0};
    if (in(g->new_tab, x, y))
        return (HitId){H_NEW_TAB, 0};
    HitId f = folder_hit(w, x, y);
    if (f.kind)
        return f;
    for (int i = 0; i < (int)w->tabs.n; i++) {
        Rect r = row_rect(w, i);
        r.h    = SIDE_STEP * tab_share(w->tabs.p[i]);
        if (w->tabs.p[i]->tw > 0 && !w->tabs.p[i]->fav && in(side_reach(w, r), x, y))
            return (HitId){in(side_close_rect(w, i), x, y) ? H_TAB_CLOSE : H_TAB, i};
    }
    return (HitId){H_CHROME, 0};
}

/**
 * Return what is at a point of the sidebar.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
HitId side_hit(Win* w, f32 x, f32 y) {
    static const u8 kinds[] = {H_SIDE_TOGGLE, H_BACK, H_FORWARD,   H_RELOAD,    H_SECURITY,
                               H_SHIELD,      H_STAR, H_DOWNLOADS, H_SPACE_ADD, H_READER,
                               H_PERMIT_ICON, H_PILL, H_MENU};
    Geom* g                 = &w->g;
    if (x >= g->side.x + g->side.w - 3)
        return (HitId){H_SIDE_EDGE, 0};
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        if (in(chrome_rect(w, (HitId){kinds[i], 0}), x, y))
            return (HitId){kinds[i], 0};
    for (int i = 0; i < g->ndots; i++)
        if (in(g->dots[i], x, y))
            return (HitId){H_SPACE, i};
    const HitId ext = ext_hit(g, x, y);
    if (ext.kind)
        return ext;
    const HitId play = player_hit(w, x, y);
    if (play.kind)
        return play;
    if (in(g->list, x, y))
        return hit_list(w, x, y);
    HitId fav = favs_hit(w, x, y);
    if (fav.kind)
        return fav;
    return (HitId){y < g->strip_h ? H_TITLEBAR : H_CHROME, 0};
}

/**
 * Return the row of a tab or a folder, or the field in it, cut to the visible part of the list.
 * @param w (Win*)
 * @param h (HitId) H_TAB, H_FOLDER or H_FOLDER_NAME
 * @return (Rect) empty when it is scrolled away or in another space
 */
Rect side_rect(Win* w, HitId h) {
    size_t i = (size_t)h.i;
    if (h.kind == H_TAB && (i >= w->tabs.n || !(w->tabs.p[i]->tw > 0)))
        return (Rect){0};
    if (h.kind == H_TAB && w->tabs.p[i]->fav)
        return fav_rect(w, h.i);
    Rect r = h.kind == H_FOLDER        ? folder_rect(w, h.i)
             : h.kind == H_FOLDER_NAME ? folder_name_box(w)
                                       : row_rect(w, h.i),
         l = w->g.list;
    f32 y = MAX(r.y, l.y), end = MIN(r.y + r.h, l.y + l.h);
    return end > y ? (Rect){r.x, y, r.w, end - y} : (Rect){0};
}

/**
 * Move a hidden sidebar in or out.
 * @param w (Win*)
 * @param dt (f32) ms
 * @return (bool) true while it moves
 */
bool side_animate(Win* w, f32 dt) {
    f32 to = w->side_open && win_side(w) ? 1 : 0;
    if (side_docked(w))
        return false;
    return motion_go(&w->side_a, to, MOTION_SLIDE, dt, .01f);
}

/**
 * Tell whether a tab is being dragged.
 * @param w (Win*)
 * @param i (int)
 * @return (bool)
 */
static bool lifted_row(Win* w, int i) {
    return w->drag.on && w->drag.moved && w->drag.tab == w->tabs.p[i];
}

/**
 * Draw what is under the text of a tab: raised, lit by the mouse, or lit because it is on screen.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param r (Rect)
 * @return (void)
 */
static void paint_ground(Win* w, Canvas* c, const Theme* t, int i, Rect r) {
    bool lifted = lifted_row(w, i);
    if (i == w->active || lifted) {
        ui_shadow(c, r, 8, lifted ? 3 : .5f, lifted ? 6 : 1.2f,
                  col_a(t->shadow, lifted ? .9f : .45f));
        ui_rrect(c, r, 8, t->tab);
        ui_border(c, grow(r, t->dark ? 0 : 1 / w->dpr), 8, 1 / w->dpr, t->tab_edge);
    } else if (folder_pairs(w, w->tabs.p[i])) {
        ui_rrect(c, r, 8, chosen_color(t, false));
        ui_border(c, r, 8, 1.5f, col_a(t->accent, .75f));
    } else {
        if (win_layer(w->tabs.p[i]) != L__N)
            ui_rrect(c, r, 8, col_a(t->tab, .5f));
        paint_warm(w, c, t, r, 8, H_TAB, H_TAB_CLOSE, i);
    }
    if (pick_has(w, w->tabs.p[i]))
        pick_ground(c, t, r, i == w->active);
}

/**
 * Return the color of the name of a tab.
 * @param w (Win*)
 * @param t (const Theme*)
 * @param tab (Tab*)
 * @param lit (bool) it is the active one, or news
 * @return (Color)
 */
static Color row_ink(Win* w, const Theme* t, Tab* tab, bool lit) {
    if (w->tabs.p[w->active] != tab && pick_has(w, tab))
        return chosen_text(t, false);
    return lit ? t->text : tab_awake(tab) ? t->rest : t->dim;
}

/**
 * Tell whether what is dragged would go into a folder: it is drawn small then, so that the name of
 * what is below it shows.
 * @param w (const Win*)
 * @return (bool)
 */
static bool goes_in(const Win* w) { return w->folders.into || w->folders.armed; }

/**
 * Say on the row of a tab that letting go of another one makes a folder of the two.
 * @param w (const Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param tab (const Tab*)
 * @param r (Rect)
 * @return (f32) the room that this takes from the name
 */
static f32 paint_offer(const Win* w, Canvas* c, const Theme* t, const Tab* tab, Rect r) {
    if (!folder_pairs(w, tab))
        return 0;
    return 42 + ui_text(c, r, S("New Folder"), T_SMALL, chosen_text(t, false), TX_RIGHT);
}

/**
 * Draw the button that closes a tab; it comes into sight with the light on the row.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param x (Rect) its place
 * @return (void)
 */
static void paint_close(Win* w, Canvas* c, const Theme* t, int i, Rect x) {
    const f32 on = glow_of(w, H_TAB_CLOSE, i), row = MIN(1, glow_of(w, H_TAB, i) + on);
    paint_hot(w, c, t, x, 6, H_TAB_CLOSE, i);
    ui_icon(c, IC_CLOSE, x.x + x.w / 2, x.y + x.h / 2, 13,
            col_a(hot(w, H_TAB_CLOSE, i) ? t->text : t->dim, app.touch ? 1 : row));
}

/**
 * Draw one tab.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param now (f64)
 * @return (void)
 */
static void paint_row(Win* w, Canvas* c, const Theme* t, int i, f64 now) {
    Tab* tab = w->tabs.p[i];
    Rect r = row_rect(w, i), x = side_close_rect(w, i);
    bool on = i == w->active, veiled = tab->veil > 0;
    bool lifted  = lifted_row(w, i);
    bool hovered = hot(w, H_TAB_CLOSE, i) || hot(w, H_TAB, i);
    r.y          = snap(r.y - (app.reduce_motion ? 0 : 6 * tab->veil), w->dpr);
    bool chip    = lifted && goes_in(w);
    if (chip)
        r = (Rect){r.x + r.w - 36, r.y + 1, 30, r.h - 2};
    if (veiled)
        canvas_push_layer(c, grow(r, 6), 1 - tab->veil, BLEND_SRC_OVER, NULL, 0);
    paint_ground(w, c, t, i, r);
    if (chip) {
        paint_tab_icon(c, t, tab, r.x + 15, r.y + r.h / 2, now);
        return;
    }
    panes_icons(c, t, tab, r.x + 17, r.y + r.h / 2, now);
    if (tab_naming(w) == tab && !lifted) {
        folder_paint_name(w, c, t, now);
        if (veiled)
            canvas_pop_layer(c);
        return;
    }
    bool show_x = (hovered || app.touch) && !rect_empty(x) && !lifted;
    f32 tx      = r.x + 34 + panes_icons_w(tab),
        end     = (show_x ? x.x - 2 : r.x + r.w - 10) - (lifted ? pick_badge(w, c, t, r) : 0);
    if (tab->till > 0 && !show_x)
        end -= until_paint(c, (Rect){end - 50, r.y, 50, r.h}, tab->till, t->faint);
    bool fresh = live_state(tab) == ENTRY_NEW;
    if (fresh && !show_x) {
        live_paint_mark(c, t, end - 4, r.y + r.h / 2);
        end -= 14;
    }
    end -= paint_offer(w, c, t, tab, (Rect){end - 122, r.y, 90, r.h});
    ui_text(c, (Rect){tx, r.y, end - tx, r.h}, tab_label(tab), on ? T_TAB_ON : T_TAB,
            row_ink(w, t, tab, on || fresh), TX_FADE);
    if (show_x)
        paint_close(w, c, t, i, x);
    if (veiled)
        canvas_pop_layer(c);
}

/**
 * Let the rows fade where the list goes on above or below what is shown.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_ends(Win* w, Canvas* c, const Theme* t) {
    Rect l   = w->g.list;
    f32 left = w->g.list_h - l.h - w->tab_scroll;
    paint_fade(c, t, (Rect){l.x, l.y, l.w, FADE}, (Point){0, 1}, w->tab_scroll);
    paint_fade(c, t, (Rect){l.x, l.y + l.h - FADE, l.w, FADE}, (Point){0, -1}, left);
}

/**
 * Draw one tab, or as much of it as shows while its folder opens or closes.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param now (f64)
 * @return (void)
 */
static void paint_part(Win* w, Canvas* c, const Theme* t, int i, f64 now) {
    f32 share  = tab_share(w->tabs.p[i]);
    bool along = pick_moves(w, w->tabs.p[i]);
    if (along)
        canvas_push_layer(c, grow(row_rect(w, i), 6), .4f, BLEND_SRC_OVER, NULL, 0);
    if (share < 1) {
        Rect r = grow(row_rect(w, i), 3);
        r.h    = SIDE_STEP * share + 3;
        canvas_save(c);
        canvas_clip_rect(c, r);
        canvas_set_alpha(c, share);
    }
    paint_row(w, c, t, i, now);
    if (share < 1)
        canvas_restore(c);
    if (along)
        canvas_pop_layer(c);
}

/**
 * Tell whether a row is not scrolled out of the list, its shadow included.
 * @param w (Win*)
 * @param i (int)
 * @return (bool)
 */
static bool in_view(Win* w, int i) {
    Rect r = row_rect(w, i);
    return r.y < w->g.list.y + w->g.list.h + 4 && r.y + r.h > w->g.list.y - 4;
}

/**
 * Draw the line between pinned and other tabs, the button that tidies up, and the one below.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_line(Win* w, Canvas* c, const Theme* t) {
    Geom* g = &w->g;
    f32 px = 1 / w->dpr, end = g->line.x + g->line.w - 6;
    if (!rect_empty(g->tidy)) {
        end = g->tidy.x - 4;
        paint_hot(w, c, t, g->tidy, 6, H_TIDY, 0);
        ui_text(c, g->tidy, S("Tidy"), T_SMALL, hot(w, H_TIDY, 0) ? t->text : t->dim, TX_CENTER);
    }
    bool pins = tabs_count(w, true) > 0 || folders_here(w), dragged = w->drag.on && w->drag.moved;
    Paint p = paint_color(col_a(t->text, app.more_contrast ? .55f : .13f));
    if (pins || dragged || !rect_empty(g->tidy))
        canvas_fill_rect(c,
                         (Rect){g->line.x + 6, snap(g->line.y + LINE_H / 2 - 1.5f, w->dpr),
                                end - g->line.x - 6, px},
                         &p);
    if (dragged && !pins) {
        Rect z = {g->line.x, g->pins_y, g->line.w, SIDE_ROW};
        ui_border(c, z, 8, 1, col_a(t->accent, .5f));
        ui_text(c, z, S("Drop here to pin"), T_SMALL, t->dim, TX_CENTER);
    }
    Rect n = g->new_tab;
    paint_hot(w, c, t, n, 8, H_NEW_TAB, 0);
    ui_icon(c, IC_PLUS, n.x + 17, n.y + n.h / 2, 14, t->dim);
    ui_text(c, (Rect){n.x + 34, n.y, n.w - 80, n.h}, S("New Tab"), T_TAB, t->dim, TX_FADE);
    const f32 lit = glow_of(w, H_NEW_TAB, 0);
    if (lit > 0)
        ui_text(c, (Rect){n.x + n.w - 50, n.y, 40, n.h}, str_c(command_keys(CMD_NEW_TAB)), T_SMALL,
                col_a(t->faint, lit), TX_RIGHT);
}

/**
 * Draw the address, which opens the command bar when pressed.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_pill(Win* w, Canvas* c, const Theme* t) {
    Geom* g  = &w->g;
    Tab* tab = bar_tab(w);
    Str url  = tab_url(tab);
    Rect r   = g->pill;
    ui_rrect(c, r, 8, pill_color(t));
    ui_rrect(c, r, 8, col_a(t->hover, (t->dark ? .6f : .4f) * glow_of(w, H_PILL, 0)));
    ui_border(c, r, 8, 1 / w->dpr, t->field_edge);
    paint_security(w, c, t, tab, url);
    if (pages_is_new_tab(url))
        ui_text(c, g->pill_text, S("Search or enter address"), ADDR_STYLE, t->faint, TX_FADE);
    else {
        UrlDisplay d = omni_display(url);
        if (d.host.n && tab->security == 1)
            ui_text(c, g->pill_text, d.host, ADDR_STYLE, t->text, TX_FADE);
        else
            paint_url(c, t, tab, url, g->pill_text);
    }
    paint_star(w, c, t, url);
    paint_shield(w, c, t, tab);
    paint_reader(w, c, t, tab);
    paint_permit_icon(w, c, t);
    if (tab->bar_a > 0)
        paint_load_bar(c, t, tab, r);
}

/**
 * Draw a space by the first letter of its name, for those who do not go by color.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @return (void)
 */
static void paint_letter(Win* w, Canvas* c, const Theme* t, int i) {
    Str name      = space_name(i);
    const char* p = name.p;
    u32 cp        = utf8_next(&p, name.p + name.n);
    char up[4];
    Rect d  = w->g.dots[i];
    bool on = i == w->space;
    if (on)
        ui_border(c, d, 5, 1, t->text);
    else
        paint_hot(w, c, t, d, 5, H_SPACE, i);
    int n = utf8_put(up, cp >= 'a' && cp <= 'z' ? cp - 32 : cp);
    ui_text(c, d, str_n(up, (size_t)n), (TextStyle){11, on ? 700 : 500, false},
            on ? t->text : t->dim, TX_CENTER | TX_CLIP);
}

/**
 * Draw the dots of all spaces.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_spaces(Win* w, Canvas* c, const Theme* t) {
    Geom* g = &w->g;
    int to;
    f32 way = swipe_share(w, &to);
    for (int i = 0; i < g->ndots; i++) {
        Rect d       = g->dots[i];
        f32 on       = i == w->space ? 1 - way : i == to ? way : 0;
        f32 rad      = 3 + MAX(1.5f * on, glow_of(w, H_SPACE, i));
        Color ground = theme_ground(t, d.y), k = color_fit(space_color(space_tint(i)), &ground, 1,
                                                           app.more_contrast ? 4.5f : 3.1f);
        if (app.no_color_only) {
            paint_letter(w, c, t, i);
            continue;
        }
        if (*space_icon(i)) {
            if (on || hot(w, H_SPACE, i))
                ui_rrect(c, d, 6, on ? col_a(k, t->dark ? .3f : .2f) : t->hover);
            canvas_save(c);
            canvas_set_alpha(c, on ? 1 : .75f);
            space_mark(c, i, d.x + d.w / 2, d.y + d.h / 2, on ? 14 : 13, on ? t->text : t->dim);
            canvas_restore(c);
            continue;
        }
        ui_rrect(c, (Rect){d.x + d.w / 2 - rad, d.y + d.h / 2 - rad, 2 * rad, 2 * rad}, rad, k);
    }
    button(w, c, t, H_SPACE_ADD, g->space_add, IC_PLUS, true, 13);
}

/**
 * Draw the name of the space on show and its list, but for the ground they are on.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void side_paint_list(Win* w, Canvas* c, const Theme* t, f64 now) {
    Geom* g = &w->g;
    if (!rect_empty(g->space_name))
        ui_text(c, (Rect){g->space_name.x + 9, g->space_name.y, g->space_name.w - 18, 24},
                space_name(w->space), (TextStyle){11.5f, 600, false}, t->dim, TX_FADE);
    canvas_save(c);
    canvas_clip_rect(c, g->list);
    canvas_save(c);
    canvas_concat(c, (Mat){1, 0, 0, 1, 0, snap(w->line_y - g->line.y, w->dpr)});
    paint_line(w, c, t);
    canvas_restore(c);
    pick_frame(w);
    ghosts_paint(w, c);
    folders_paint(w, c, t, false, now);
    for (int i = 0; i < (int)w->tabs.n; i++)
        if (w->tabs.p[i]->tw > 0 && !lifted_row(w, i) && in_view(w, i))
            paint_part(w, c, t, i, now);
    canvas_restore(c);
}

/**
 * Draw one tab as it is in the list.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @return (void)
 */
void side_paint_alone(Win* w, Canvas* c, const Theme* t, int i) { paint_row(w, c, t, i, now_ms()); }

/**
 * Draw the sidebar; one that floats over the page gets an edge and a shadow.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param now (f64)
 * @return (void)
 */
void side_paint(Win* w, Canvas* c, f64 now) {
    Theme t = chrome_theme(w);
    Geom* g = &w->g;
    if (!side_docked(w)) {
        ui_shadow(c, g->side, 0, 0, 9, t.shadow);
        Paint edge = paint_color(t.card_edge);
        canvas_fill_rect(c, (Rect){g->side.x + g->side.w, 0, 1 / w->dpr, g->side.h}, &edge);
    }
    theme_fill(c, &t, g->side);
    if (!win_tab(w))
        return;
    button(w, c, &t, H_MENU, g->menu, IC_MENU, true, 15);
    button(w, c, &t, H_SIDE_TOGGLE, g->toggle, IC_SIDEBAR, true, 16);
    paint_nav(w, c, &t);
    paint_pill(w, c, &t);
    ext_paint(w, c, &t);
    if (!swipe_paint(w, c, &t)) {
        side_paint_list(w, c, &t, now);
        canvas_save(c);
        canvas_clip_rect(c, g->list);
        paint_ends(w, c, &t);
        if (w->drag.on && w->drag.moved && !w->drag.tab->fav && rect_empty(g->drop))
            paint_row(w, c, &t, tabs_find(w, w->drag.tab), now);
        folders_paint(w, c, &t, true, now);
        canvas_restore(c);
    }
    player_paint(w, c, &t);
    paint_downloads_button(w, c, &t);
    paint_spaces(w, c, &t);
    private_paint(w, c, &t);
    favs_paint(w, c, &t, now);
    favs_paint_lifted(w, c, &t, now);
}
