#include "keep_ui.h"
#include "marks.h"
#include "motion.h"
#include <math.h>
#include <stdio.h>

#define CARD_W 332.f
#define CARD_W_LARGE 392.f
#define PAD 14.f
#define HEAD_H 40.f
#define FIELD_H 32.f
#define ROW_H 30.f
#define LINE 16.f
#define STAYS_MS 7000.0
#define SURE_MS 250

enum { PLACE_NEW = 1, PLACE_NONE, PLACE_FOLDERS = 10 };

/**
 * Return the bookmark that the card is about.
 * @param c (const KeptCard*)
 * @return (int) -1: it is gone
 */
static int mark_of(const KeptCard* c) { return profile_mark_find(&app.prof, str_c(c->url)); }

/**
 * Tell whether the card is on show.
 * @param w (const Win*)
 * @return (bool)
 */
bool kept_on(const Win* w) { return w->kept != NULL; }

/**
 * Return where a control of the card is.
 * @param w (const Win*)
 * @param item (int) KeptControl
 * @return (Rect) empty when it is not there
 */
Rect kept_rect(const Win* w, int item) {
    return w->kept && item >= 0 && item < KC__N ? w->kept->r[item] : (Rect){0};
}

/**
 * Return the note that the card changes.
 * @param c (const KeptCard*)
 * @return (Str)
 */
static Str note_of(const KeptCard* c) {
    const Keep* x = keeps_find(keeps_all(), str_c(c->url));
    return !x                              ? S("")
           : !c->high                      ? str_c(x->note)
           : (size_t)c->high <= x->highs.n ? str_c(x->highs.p[c->high - 1].note)
                                           : S("");
}

/**
 * Write the note down if it was changed.
 * @param w (Win*)
 * @return (void)
 */
static void save_note(Win* w) {
    KeptCard* c    = w->kept;
    const Str note = str_cut(str_trim(buf_str(&c->note.text)), KEEP_NOTE_MOST);
    if (mark_of(c) < 0 || str_eq(note, note_of(c)))
        return;
    const Tab* t = tab_with_id(c->tab);
    Keep* x      = t ? keep_of(t, str_c(c->url)) : keeps_get(keeps_all(), str_c(c->url));
    if (!c->high)
        set_z(&x->note, note);
    else if ((size_t)c->high <= x->highs.n)
        set_z(&x->highs.p[c->high - 1].note, note);
    keeps_put(keeps_all(), x);
    pages_touch(LIB_BOOKMARKS);
}

/**
 * Take the card away. What was written stays.
 * @param w (Win*)
 * @return (void)
 */
void kept_close(Win* w) {
    KeptCard* c = w->kept;
    if (!c)
        return;
    save_note(w);
    w->kept = NULL;
    field_free(&c->note);
    free(c->url);
    free(c);
    if (w->focus == FOCUS_KEPT && !w->closing)
        win_focus(w, FOCUS_PAGE);
    win_dirty(w, DIRTY_UI);
}

/**
 * Show the card about a bookmark.
 * @param w (Win*)
 * @param t (const Tab*) that shows its page
 * @param url (Str) of the bookmark
 * @param high (int) KeptCard.high
 * @param fresh (bool)
 * @return (void)
 */
void kept_open(Win* w, const Tab* t, Str url, int high, bool fresh) {
    char* own = str_dupz(url);
    if (w->kept)
        kept_close(w);
    KeptCard* c = w->kept = xcalloc(1, sizeof *c);
    c->tab                = t->id;
    c->url                = own;
    c->high               = high;
    c->fresh              = fresh;
    c->since              = now_ms();
    c->until              = c->since + STAYS_MS;
    c->told = fresh && !app.prof.incognito && app.prof.set.keep_copies && !app.prof.set.keep_told;
    if (c->told) {
        app.prof.set.keep_told = true;
        profile_save_settings(&app.prof);
        c->until += STAYS_MS;
    }
    field_set(&c->note, note_of(c), false);
    w->dl_open = false;
    access_say(w, "%s",
               fresh ? tr("Kept. Press the same keys again to write a note")
                     : tr("This page is kept"));
    win_dirty(w, DIRTY_UI);
}

/**
 * Give the keyboard to the line for the note.
 * @param w (Win*)
 * @return (void)
 */
void kept_focus(Win* w) {
    if (!w->kept)
        return;
    w->kept->until = 0;
    win_focus(w, FOCUS_KEPT);
    if (w->kept)
        field_select(&w->kept->note, 0, (u32)w->kept->note.text.n);
}

/**
 * Return the line for the note while it has the keyboard.
 * @param w (Win*)
 * @return (TextField*) or NULL
 */
TextField* kept_field(Win* w) { return w->kept && w->focus == FOCUS_KEPT ? &w->kept->note : NULL; }

/**
 * Return where the text of the note is.
 * @param w (const Win*)
 * @return (Rect)
 */
Rect kept_field_box(const Win* w) {
    const Rect r = kept_rect(w, KC_NOTE);
    return (Rect){r.x + 10, r.y, r.w - 20, r.h};
}

/**
 * Let the card go when its time is over, or when its page is no longer in front.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to come again
 */
f64 kept_tick(Win* w, f64 now) {
    KeptCard* c  = w->kept;
    const Tab* t = win_tab(w);
    if (!c)
        return INFINITY;
    const int at = t && t->id == c->tab ? kept_find(str_c(t->url)) : -1;
    if (at < 0 || strcmp(app.prof.marks.p[at].url, c->url)) {
        kept_close(w);
        return INFINITY;
    }
    if (w->focus == FOCUS_KEPT || w->focus == FOCUS_CHROME)
        return INFINITY;
    if (!c->until)
        c->until = now + STAYS_MS;
    if (w->hover.kind == H_KEPT || app.voiceover)
        c->until = MAX(c->until, now + 2000);
    if (now >= c->until) {
        kept_close(w);
        return INFINITY;
    }
    return c->until;
}

/**
 * Append what the card says about the copy.
 * @param c (const KeptCard*)
 * @param out (Buf*)
 * @return (void)
 */
static void copy_state(const KeptCard* c, Buf* out) {
    const Keep* x = keeps_find(keeps_all(), str_c(c->url));
    if (keep_copying(str_c(c->url)))
        buf_puts(out, tr_text(S("Making a copy\xE2\x80\xA6")));
    else if (x && x->copied) {
        Buf size = {0};
        size_text(&size, x->bytes);
        buf_printf(out, tr("Kept Copy, " STR_FMT), STR_ARG(buf_str(&size)));
        buf_free(&size);
    } else
        buf_puts(out, tr_text(S("Keep a Copy Too")));
}

/**
 * Return the name of the collection that a bookmark is in.
 * @param c (const KeptCard*)
 * @return (Str)
 */
static Str place_name(const KeptCard* c) {
    const int i = mark_of(c), up = i >= 0 ? marks_up(&app.prof, i) : -1;
    return up >= 0 ? str_c(app.prof.marks.p[up].title) : tr_text(S("No Collection"));
}

/**
 * Return the word on the button that takes back.
 * @param c (const KeptCard*)
 * @return (Str)
 */
static Str remove_word(const KeptCard* c) {
    return c->fresh ? S("Undo") : c->high ? S("Remove Highlight") : S("Remove");
}

/**
 * Append what assistive technology calls a control.
 * @param w (Win*)
 * @param item (int) KeptControl
 * @param out (Buf*)
 * @return (void)
 */
void kept_name(Win* w, int item, Buf* out) {
    const KeptCard* c = w->kept;
    if (!c)
        return;
    if (item == KC_CARD)
        buf_puts(out, c->high ? tr_text(S("Highlight")) : tr_text(S("This page is kept")));
    else if (item == KC_CLOSE)
        buf_puts(out, tr_text(S("Close")));
    else if (item == KC_NOTE)
        buf_puts(out, tr_text(S("Note")));
    else if (item == KC_PLACE)
        buf_printf(out, tr("Collection: " STR_FMT), STR_ARG(place_name(c)));
    else if (item == KC_COPY)
        copy_state(c, out);
    else if (item == KC_REMOVE)
        buf_puts(out, tr_text(remove_word(c)));
    else if (item == KC_DONE)
        buf_puts(out, tr_text(S("Done")));
}

/**
 * Return the role of a control by its AppKit name.
 * @param item (int) KeptControl
 * @return (const char*)
 */
const char* kept_role(int item) {
    return item == KC_CARD    ? "AXStaticText"
           : item == KC_NOTE  ? "AXTextField"
           : item == KC_PLACE ? "AXPopUpButton"
                              : "AXButton";
}

/**
 * Place the card below the star, or below the address in the sidebar. It gives way to any other.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void kept_layout(Win* w, Geom* g) {
    KeptCard* c = w->kept;
    if (!c)
        return;
    memset(c->r, 0, sizeof c->r);
    if (!rect_empty(g->card) || !rect_empty(g->sug) || !rect_empty(g->dlp) ||
        !rect_empty(g->site) || !rect_empty(g->permit) || !rect_empty(g->agent[AG_CARD]) ||
        !rect_empty(g->find) || w->sw.shown)
        return;
    const bool side = win_side(w),
               seen = side ? side_docked(w) || w->side_a > .5f : g->chrome_h > 0;
    const Rect from = side ? g->pill : rect_empty(g->star) ? g->addr : g->star;
    const f32 wide  = MIN(app.prof.set.text == TEXT_LARGE ? CARD_W_LARGE : CARD_W, w->w - 16);
    const f32 right = from.x + from.w + 4;
    f32 x           = !seen ? g->area.x + 10 : side ? from.x : right - wide;
    x               = roundf(CLAMP(x, 8, MAX(8, w->w - 8 - wide)));
    const f32 top   = roundf(seen ? from.y + from.h + 6 : g->area.y + 10);
    const f32 in_x = x + PAD, in_w = wide - 2 * PAD;
    f32 y          = top + HEAD_H;
    c->r[KC_CLOSE] = (Rect){x + wide - 34, top + 8, 26, 26};
    c->r[KC_NOTE]  = (Rect){in_x, y, in_w, FIELD_H};
    y += FIELD_H + 8;
    if (!c->high) {
        c->r[KC_PLACE] = (Rect){in_x, y, in_w, ROW_H};
        y += ROW_H + 2;
        c->r[KC_COPY] = (Rect){in_x, y, in_w, ROW_H};
        y += ROW_H + (c->told ? 2 * LINE + 6 : 0);
        y += 8;
    }
    c->r[KC_REMOVE] = (Rect){in_x, y, (in_w - 8) / 2, ROW_H};
    c->r[KC_DONE]   = (Rect){in_x + (in_w + 8) / 2, y, (in_w - 8) / 2, ROW_H};
    c->r[KC_CARD]   = (Rect){x, top, wide, y + ROW_H + PAD - top};
}

/**
 * Return what is at a point of the card.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE when it is not there
 */
HitId kept_hit(const Win* w, f32 x, f32 y) {
    if (!in(kept_rect(w, KC_CARD), x, y))
        return (HitId){0, 0};
    for (int i = KC_CARD + 1; i < KC__N; i++)
        if (in(kept_rect(w, i), x, y))
            return (HitId){H_KEPT, i};
    return (HitId){H_KEPT, KC_CARD};
}

/**
 * Show the collections and put the bookmark into the one that is chosen.
 * @param w (Win*)
 * @return (void)
 */
static void choose_place(Win* w) {
    char* url    = str_dupz(str_c(w->kept->url));
    const Rect r = w->kept->r[KC_PLACE];
    const int i = mark_of(w->kept), up = i >= 0 ? marks_up(&app.prof, i) : -1;
    MarkMenu m    = {0};
    const u32 gen = app.prof.marks_gen;
    vec_push(&m.items, ((MenuItem){"No Collection", PLACE_NONE, false, up < 0}));
    vec_push(&m.levels, 0);
    VEC(char*) names = {0};
    for (int k = 0; k < (int)app.prof.marks.n; k++) {
        const Bookmark* b = &app.prof.marks.p[k];
        if (!mark_is_folder(b))
            continue;
        Buf name = {0};
        for (int n = 0; n < b->level; n++)
            buf_puts(&name, S("\xE2\x80\x83"));
        buf_puts(&name, str_c(b->title));
        vec_push(&names, str_dupz(buf_str(&name)));
        vec_push(&m.items, ((MenuItem){vec_last(&names), PLACE_FOLDERS + k, false, k == up}));
        vec_push(&m.levels, 0);
        buf_free(&name);
    }
    vec_push(&m.items, ((MenuItem){0}));
    vec_push(&m.levels, 0);
    vec_push(&m.items, ((MenuItem){"New Collection\xE2\x80\xA6", PLACE_NEW, false, false}));
    vec_push(&m.levels, 0);
    int to = plat_menu_tree(w, r.x, r.y + r.h, m.items.p, m.levels.p, (int)m.items.n);
    marks_menu_free(&m);
    for (size_t k = 0; k < names.n; k++)
        free(names.p[k]);
    vec_free(&names);
    if (to == PLACE_NEW) {
        Buf name = {0};
        if (plat_dialog(w, 2, "New Collection", S("Name of the collection"), S(""), &name, NULL) ==
                1 &&
            str_trim(buf_str(&name)).n)
            to = PLACE_FOLDERS +
                 marks_folder_new(&app.prof, str_trim(buf_str(&name)), (int)app.prof.marks.n, 0);
        else
            to = 0;
        buf_free(&name);
    } else if (gen != app.prof.marks_gen)
        to = 0;
    const int now = profile_mark_find(&app.prof, str_c(url));
    if (to && now >= 0) {
        marks_put(&app.prof, now, to == PLACE_NONE ? -1 : to - PLACE_FOLDERS, NULL);
        marks_changed();
    }
    if (w->kept)
        w->kept->until = w->kept->until ? now_ms() + STAYS_MS : 0;
    free(url);
}

/**
 * Take the bookmark or the highlight away again.
 * @param w (Win*)
 * @return (void)
 */
static void take_back(Win* w) {
    KeptCard* c = w->kept;
    char* url   = str_dupz(str_c(c->url));
    const int i = mark_of(c), high = c->high;
    const bool fresh = c->fresh;
    kept_close(w);
    if (high) {
        Keep* x = keeps_find(keeps_all(), str_c(url));
        if (x) {
            keep_high_cut(x, (size_t)high - 1);
            keeps_put(keeps_all(), x);
            keep_marks_again(str_c(url));
        }
    } else if (i >= 0 && fresh) {
        profile_mark_del(&app.prof, i);
        if (!app.prof.incognito)
            keeps_drop(keeps_all(), str_c(url));
        win_toast(w, "The page is not kept", 0);
    } else if (i >= 0)
        marks_remove(w, i);
    marks_changed();
    free(url);
}

/**
 * Do what a control of the card is for.
 * @param w (Win*)
 * @param item (int) KeptControl
 * @param x (f32) of the pointer
 * @param clicks (int)
 * @param shift (bool)
 * @return (void)
 */
void kept_press(Win* w, int item, f32 x, int clicks, bool shift) {
    KeptCard* c = w->kept;
    if (!c || app.in_page || rect_empty(kept_rect(w, item)))
        return;
    win_dirty(w, DIRTY(L_POPUP) | DIRTY(L_CHROME));
    if (item == KC_NOTE) {
        if (w->focus != FOCUS_KEPT)
            kept_focus(w);
        win_field_press(w, &c->note, kept_field_box(w), x, clicks, shift);
    } else if (item == KC_PLACE)
        choose_place(w);
    else if (item == KC_COPY) {
        const Keep* k = keeps_find(keeps_all(), str_c(c->url));
        Tab* t        = tab_with_id(c->tab);
        if (k && k->copied) {
            char* url = str_dupz(str_c(c->url));
            kept_close(w);
            keep_show_copy(w, str_c(url));
            free(url);
        } else if (t)
            keep_copy_now(t, str_c(c->url));
    } else if (item == KC_REMOVE && pressed_after(c->since, SURE_MS))
        take_back(w);
    else if (item == KC_CLOSE || item == KC_DONE)
        kept_close(w);
}

/**
 * Run a command that means something special in the line for the note.
 * @param w (Win*)
 * @param cmd (Str)
 * @return (bool)
 */
bool kept_command(Win* w, Str cmd) {
    if (str_eq(cmd, S("insertNewline")))
        kept_close(w);
    else if (str_eq(cmd, S("cancelOperation"))) {
        field_set(&w->kept->note, note_of(w->kept), false);
        kept_close(w);
    } else if (str_eq(cmd, S("insertTab")))
        access_enter(w, (HitId){H_KEPT, w->kept->high ? KC_REMOVE : KC_PLACE});
    else if (str_eq(cmd, S("insertBacktab")))
        access_enter(w, (HitId){H_KEPT, KC_CLOSE});
    else
        return false;
    return true;
}

/**
 * Draw a row with an icon, a text and what a press gives.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param item (int) KeptControl
 * @param ic (Icon)
 * @param s (Str)
 * @param end (Icon) at its right end
 * @return (void)
 */
static void paint_row(Win* w, Canvas* c, const Theme* t, int item, Icon ic, Str s, Icon end) {
    const Rect r = kept_rect(w, item);
    if (rect_empty(r))
        return;
    paint_hot(w, c, t, grow(r, 0), 7, H_KEPT, item);
    ui_icon(c, ic, r.x + 13, r.y + r.h / 2, 14.5f, t->dim);
    ui_text(c, (Rect){r.x + 30, r.y, r.w - 56, r.h}, s, T_BODY, t->text, TX_FADE);
    if (end != IC__N)
        ui_icon(c, end, r.x + r.w - 13, r.y + r.h / 2, 11, t->dim);
}

/**
 * Draw the card.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void kept_paint(Win* w, Canvas* c, const Theme* t, f64 now) {
    KeptCard* k  = w->kept;
    const Rect r = kept_rect(w, KC_CARD);
    if (!k || rect_empty(r))
        return;
    const f32 px = 1 / w->dpr;
    const int i  = mark_of(k);
    Buf b        = {0};
    paint_card(c, t, r, 12, px);
    ui_icon(c, IC_STAR_FULL, r.x + 27, r.y + HEAD_H / 2 + 1, 15, t->mark);
    const Str head = k->high ? tr_text(S("Highlight")) : tr_text(S("Kept"));
    const f32 hw   = ui_text_w(head, T_BOLD);
    ui_text(c, (Rect){r.x + PAD + 30, r.y, hw + 2, HEAD_H + 2}, head, T_BOLD, t->text, TX_CLIP);
    const f32 tx = r.x + PAD + 30 + hw + 10;
    ui_text(c, (Rect){tx, r.y, k->r[KC_CLOSE].x - 6 - tx, HEAD_H + 2},
            i >= 0 ? str_cut(str_c(app.prof.marks.p[i].title), 200) : S(""), T_SMALL, t->dim,
            TX_FADE);
    paint_hot(w, c, t, k->r[KC_CLOSE], 7, H_KEPT, KC_CLOSE);
    ui_icon(c, IC_CLOSE, k->r[KC_CLOSE].x + 13, k->r[KC_CLOSE].y + 13, 13, t->dim);
    const Rect f     = k->r[KC_NOTE];
    const bool typed = w->focus == FOCUS_KEPT;
    ui_rrect(c, f, 7, typed ? t->field_hot : t->field);
    if (typed)
        ui_border(c, grow(f, 2), 9, 2, col_a(t->accent, w->key ? .42f : .2f));
    ui_border(c, f, 7, px, typed ? col_a(t->accent, .8f) : t->line);
    paint_text_field(w, c, t, &k->note, kept_field_box(w), typed, "Add a note", now);
    paint_row(w, c, t, KC_PLACE, IC_FOLDER, place_name(k), IC_DOWN);
    copy_state(k, &b);
    const Keep* x = keeps_find(keeps_all(), str_c(k->url));
    paint_row(w, c, t, KC_COPY, IC_COPY, buf_str(&b), x && x->copied ? IC_FORWARD : IC__N);
    if (k->told && !k->high) {
        const Rect at = k->r[KC_COPY];
        ui_text(c, (Rect){at.x + 30, at.y + at.h, at.w - 34, LINE},
                S("The copy shows the page as you see it now,"), T_SMALL, t->dim, TX_FADE);
        ui_text(c, (Rect){at.x + 30, at.y + at.h + LINE, at.w - 34, LINE},
                S("also behind a sign-in. It stays on this computer."), T_SMALL, t->dim, TX_FADE);
    }
    const Rect no = k->r[KC_REMOVE], yes = k->r[KC_DONE];
    paint_quiet(c, t, no, px);
    paint_hot(w, c, t, no, 7, H_KEPT, KC_REMOVE);
    ui_text(c, no, remove_word(k), T_TAB_ON, t->text, TX_CENTER | TX_CLIP);
    ui_rrect(c, yes, 7, t->fill);
    ui_rrect(c, yes, 7,
             col_a(t->on_accent,
                   .1f * (glow_of(w, H_KEPT, KC_DONE) + glow_pressed(w, H_KEPT, KC_DONE))));
    ui_text(c, yes, S("Done"), T_TAB_ON, t->on_accent, TX_CENTER | TX_CLIP);
    buf_free(&b);
}
