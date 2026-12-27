#include "kit.h"
#include "vault.h"
#include "passkey_ask.h"
#include "picture.h"
#include "motion.h"
#include <stdio.h>

#define CARD_W 324.f
#define CARD_W_LARGE 384.f
#define SIDE_PAD 14.f
#define TEXT_X 44.f
#define TOP 12.f
#define LINE 18.f
#define NOTE 16.f
#define EXACT_H 34.f
#define SEG_H 28.f
#define BTN_H 30.f
#define SURE_MS 400

/**
 * Return the icon for what a site wants or uses; the camera stands for the microphone too.
 * @param what (u32) bits of Permission
 * @return (Icon)
 */
Icon permit_icon_of(u32 what) {
    static const u8 icons[PERM__N] = {
        [PERM_LOCATION] = IC_PLACE,     [PERM_NOTIFY] = IC_BELL,
        [PERM_CAMERA] = IC_CAMERA,      [PERM_MICROPHONE] = IC_MICROPHONE,
        [PERM_CLIPBOARD] = IC_COPY,     [PERM_STORAGE] = IC_FOLDER,
        [PERM_POPUPS] = IC_WINDOWS,     [PERM_SOUND] = IC_SOUND,
        [PERM_DOWNLOADS] = IC_DOWNLOAD, [PERM_SCREEN] = IC_WINDOWS,
        [PERM_DIRECT] = IC_GLOBE,       [PERM_PUSH] = IC_BELL,
        [PERM_DEVICES] = IC_HOME,       [PERM_PROGRAMS] = IC_WINDOWS};
    if (what & PERM_BIT(PERM_CAMERA))
        return IC_CAMERA;
    if (what & PERM_BIT(PERM_MICROPHONE))
        return IC_MICROPHONE;
    for (int i = 0; i < PERM__N; i++)
        if (what & PERM_BIT(i))
            return icons[i];
    return IC_INFO;
}

/**
 * Return the site that asks as the card names it: its origin, without what is usual.
 * @param t (const Tab*)
 * @return (Str)
 */
static Str asker(const Tab* t) {
    Str origin = str_c(t->permits && t->permits->origin ? t->permits->origin : "");
    return str_starts(origin, S("https://")) ? str_sub(origin, 8, origin.n) : origin;
}

/**
 * Append what the site wants, to be read after its name.
 * @param t (const Tab*)
 * @param what (u32)
 * @param out (Buf*)
 * @return (void)
 */
static void wish(const Tab* t, u32 what, Buf* out) {
    static const char* const words[PERM__N] = {
        [PERM_LOCATION]  = "wants to know where you are",
        [PERM_NOTIFY]    = "wants to send you notifications",
        [PERM_CLIPBOARD] = "wants to read what you copied",
        [PERM_STORAGE]   = "wants to keep its data on this device",
        [PERM_DOWNLOADS] = "wants to download more files",
        [PERM_SCREEN]    = "wants to share your screen",
        [PERM_DIRECT]    = "wants to connect you directly to others",
        [PERM_PUSH]      = "wants to notify you at any time",
        [PERM_DEVICES]   = "wants to reach devices in your network",
        [PERM_PROGRAMS]  = "wants to reach programs on this computer"};
    what     = what & PERM_BIT(PERM_NOTIFY) ? PERM_BIT(PERM_NOTIFY) : what;
    size_t n = t->permits ? t->permits->popups.n : 0;
    if (what & (PERM_BIT(PERM_CAMERA) | PERM_BIT(PERM_MICROPHONE))) {
        buf_puts(out, !(what & PERM_BIT(PERM_CAMERA)) ? tr_text(S("wants to use your microphone"))
                      : what & PERM_BIT(PERM_MICROPHONE)
                          ? tr_text(S("wants to use your camera and microphone"))
                          : tr_text(S("wants to use your camera")));
    } else if (what == PERM_BIT(PERM_POPUPS))
        buf_printf(out, trn(n, "wanted to open %zu window", "wanted to open %zu windows"), n);
    else
        for (int i = 0; i < PERM__N; i++)
            if (what == PERM_BIT(i))
                buf_puts(out, tr_text(str_c(words[i])));
}

/**
 * Append what a yes means, in one line or two.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @param out (Buf*)
 * @return (void)
 */
static void meaning(const Win* w, const Tab* t, Buf* out) {
    u32 what = w->permit.what;
    if (what == PERM_BIT(PERM_LOCATION))
        buf_puts(out, w->permit.exact ? tr_text(S("It learns the exact place, to a few meters."))
                                      : tr_text(S("It learns the area, about a kilometer wide.")));
    else if (what & PERM_BIT(PERM_NOTIFY))
        buf_printf(out,
                   !app.prof.dir ? tr("They show while its tab is open.")
                                 : tr("Also while its tab is closed, if it uses push:\n"
                                      "then a connection to %s stays open."),
                   PUSH_NAME);
    else if (what == PERM_BIT(PERM_PUSH))
        buf_printf(out,
                   tr("Also while its tab is closed. For that\na connection to %s stays open."),
                   PUSH_NAME);
    else if (what == PERM_BIT(PERM_CLIPBOARD))
        buf_puts(out, tr_text(S("That can be a password or a private text.")));
    else if (what == PERM_BIT(PERM_STORAGE))
        buf_puts(out, tr_text(S("It stays until you delete it.")));
    else if (what == PERM_BIT(PERM_POPUPS)) {
        Str to = str_c(t->permits && t->permits->popups.n ? t->permits->popups.p[0] : "");
        buf_puts(out, tr_text(S("It leads to ")));
        buf_puts(out, url_host_of(to).n ? url_host_of(to) : tr_text(S("an empty page")));
        buf_puts(out, t->permits && t->permits->popups.n > 1 ? tr_text(S(" first.")) : S("."));
    } else if (what == PERM_BIT(PERM_DOWNLOADS)) {
        size_t n = t->permits ? t->permits->downloads.n : 0;
        buf_printf(out, trn(n, "%zu file is waiting.", "%zu files are waiting."), n);
    } else if (what == PERM_BIT(PERM_SCREEN))
        buf_puts(out, tr_text(S("It gets this tab, or what you pick next.")));
    else if (what == PERM_BIT(PERM_DIRECT))
        buf_puts(out, tr_text(S("They can see the address of your network.")));
    else if (what == PERM_BIT(PERM_DEVICES))
        buf_puts(out, tr_text(S("Your router, a printer or a camera.")));
    else if (what == PERM_BIT(PERM_PROGRAMS))
        buf_puts(out, tr_text(S("Helper apps that wait for connections.")));
    else
        buf_puts(out, tr_text(S("The tab shows a red dot while it records.")));
}

/**
 * Append what assistive technology calls a control of the card, or all that the card says.
 * @param w (Win*)
 * @param item (int) PermitItem
 * @param out (Buf*)
 * @return (void)
 */
void permit_name(Win* w, int item, Buf* out) {
    static const char* const names[PERMIT__N] = {
        [PERMIT_CLOSE] = "Not now", [PERMIT_EXACT] = "Exact position",
        [PERMIT_NOW] = "This time", [PERMIT_SESSION] = "Until I quit the browser",
        [PERMIT_ALWAYS] = "Always", [PERMIT_BLOCK] = "Block",
        [PERMIT_ALLOW] = "Allow"};
    const Tab* t = win_tab(w);
    if (item != PERMIT_CARD) {
        buf_puts(out, str_c(item > 0 && item < PERMIT__N ? names[item] : ""));
        return;
    }
    buf_puts(out, asker(t));
    buf_putc(out, ' ');
    wish(t, w->permit.what, out);
    buf_puts(out, S(". "));
    size_t at = out->n;
    meaning(w, t, out);
    for (; at < out->n; at++)
        out->p[at] = out->p[at] == '\n' ? ' ' : out->p[at];
}

/**
 * Return the role of a control of the question by its AppKit name.
 * @param item (int) PermitItem
 * @return (const char*)
 */
const char* permit_role(int item) {
    return item == PERMIT_CARD                           ? "AXStaticText"
           : item == PERMIT_EXACT                        ? "AXCheckBox"
           : item >= PERMIT_NOW && item <= PERMIT_ALWAYS ? "AXRadioButton"
                                                         : "AXButton";
}

/**
 * Append what the icon in the address says.
 * @param w (const Win*)
 * @param out (Buf*)
 * @return (void)
 */
void permit_icon_name(const Win* w, Buf* out) {
    const Tab* t = win_tab((Win*)w);
    u32 use = permit_in_use(t), quiet = permit_quiet(t);
    size_t n = t->permits ? t->permits->popups.n : 0;
    if (use) {
        permit_in_words(use, out);
        buf_puts(out, tr_text(S(" in use")));
    } else if (quiet == PERM_BIT(PERM_POPUPS))
        buf_printf(out, trn(n, "%zu pop-up window blocked", "%zu pop-up windows blocked"), n);
    else if (quiet) {
        buf_puts(out, tr_text(S("The site ")));
        wish(t, quiet, out);
    } else
        buf_puts(out, tr_text(S("The site has a question")));
}

/**
 * Find the question that the window has to show.
 * @param w (const Win*)
 * @param t (const Tab*) or NULL
 * @param q (PermitQuestion*)
 * @return (bool) false when there is none
 */
static bool pick(const Win* w, const Tab* t, PermitQuestion* q) {
    const TabPermits* x = t ? t->permits : NULL;
    u32 quiet           = x && w->permit.open && w->permit.tab == t->id ? permit_quiet(t) : 0;
    if (x && x->asks.n)
        *q = x->asks.p[0];
    else if (quiet)
        *q = (PermitQuestion){.what = quiet & -quiet};
    else
        return false;
    return !q->system;
}

/**
 * Bring the card up to date with the tab in front: a new question begins with its own choices.
 * @param w (Win*)
 * @return (void)
 */
void permit_look(Win* w) {
    PermitCard* p    = &w->permit;
    Tab* t           = win_tab(w);
    PermitQuestion q = {0};
    if (t)
        permits_refresh(t);
    bool on   = pick(w, t, &q) && !w->sw.shown && w->focus != FOCUS_SITE;
    bool same = on && p->on && p->tab == t->id && p->ticket == q.ticket && p->what == q.what;
    if (!on && t && p->tab != t->id)
        p->open = false;
    if (same || (!on && !p->on))
        return;
    p->on = on;
    if (!on)
        return;
    bool lasting = q.what & (PERM_BIT(PERM_NOTIFY) | PERM_BIT(PERM_STORAGE) | PERM_BIT(PERM_PUSH));
    *p           = (PermitCard){.on     = true,
                                .open   = p->open,
                                .tab    = t->id,
                                .ticket = q.ticket,
                                .what   = q.what,
                                .span   = !lasting       ? FOR_NOW
                                          : app.prof.dir ? FOR_ALWAYS
                                                         : FOR_SESSION,
                                .since  = now_ms()};
    pointer_back(w);
    Buf b = {0};
    permit_name(w, PERMIT_CARD, &b);
    access_say(w, tr(STR_FMT " F6 goes to the answers."), STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * Do what a control of the card is for.
 * @param w (Win*)
 * @param item (int) PermitItem
 * @return (void)
 */
void permit_press(Win* w, int item) {
    chrome_layout(w);
    PermitCard* p = &w->permit;
    Tab* t        = win_tab(w);
    if (!p->on || app.in_page || item <= PERMIT_CARD || item >= PERMIT__N ||
        rect_empty(w->g.permit_item[item]) || !pressed_after(p->since, SURE_MS))
        return;
    win_dirty(w, DIRTY(L_POPUP) | DIRTY(L_CHROME));
    if (item == PERMIT_EXACT)
        p->exact = !p->exact;
    if (item >= PERMIT_NOW && item <= PERMIT_ALWAYS)
        p->span = (u8)(item - PERMIT_NOW);
    if (item != PERMIT_CLOSE && item != PERMIT_BLOCK && item != PERMIT_ALLOW)
        return;
    p->open = false;
    if (item == PERMIT_CLOSE)
        permit_dismiss(t, p->ticket, p->what);
    else
        permit_answer(t, &(Answer){p->ticket, p->what, item == PERMIT_ALLOW, p->exact, p->span});
    if (w->focus == FOCUS_CHROME && !w->closing)
        win_focus(w, FOCUS_PAGE);
}

/**
 * Do what a click on the icon in the address is for: ask about what was refused, or show the card
 * of the site, where what is in use can be stopped.
 * @param w (Win*)
 * @return (void)
 */
void permit_icon_press(Win* w) {
    const Tab* t = win_tab(w);
    if (permit_in_use(t) || !permit_quiet(t)) {
        site_open(w, H_SECURITY);
        return;
    }
    bool shown     = w->permit.on;
    w->permit.tab  = t->id;
    w->permit.open = !shown;
    w->dl_open     = false;
    win_dirty(w, DIRTY_UI);
}

/**
 * Tell whether a choice or the switch of the card is on.
 * @param w (const Win*)
 * @param item (int) PermitItem
 * @return (bool)
 */
bool permit_chosen(const Win* w, int item) {
    return item == PERMIT_EXACT ? w->permit.exact : item == PERMIT_NOW + w->permit.span;
}

/**
 * Place the icon at the end of the address while there is something to tell.
 * @param w (Win*)
 * @param g (Geom*)
 * @param end (f32) where it ends
 * @param y (f32)
 * @return (f32) the width that it takes
 */
f32 permit_icon_layout(Win* w, Geom* g, f32 end, f32 y) {
    const Tab* t = win_tab(w);
    bool on      = t && t->permits && !w->bar && w->focus != FOCUS_ADDR &&
              (permit_in_use(t) || permit_quiet(t) || t->permits->asks.n);
    g->permit_icon = on ? (Rect){end - 26, y, 26, 24} : (Rect){0};
    return on ? 26 : 0;
}

/**
 * Place the controls of the card.
 * @param w (const Win*)
 * @param g (Geom*) with permit
 * @param y (f32) below the text
 * @return (f32) where they end
 */
static f32 layout_items(const Win* w, Geom* g, f32 y) {
    Rect r = g->permit, *it = g->permit_item;
    f32 x = r.x + SIDE_PAD, width = r.w - 2 * SIDE_PAD;
    int spans = app.prof.dir ? FOR__N : FOR_ALWAYS;
    if (w->permit.what == PERM_BIT(PERM_SCREEN))
        spans = 0;
    it[PERMIT_CLOSE] = (Rect){r.x + r.w - 34, r.y + 8, 26, 26};
    if (w->permit.what == PERM_BIT(PERM_LOCATION)) {
        it[PERMIT_EXACT] = (Rect){r.x + 8, y - 2, r.w - 16, EXACT_H};
        y += EXACT_H + 2;
    }
    for (int i = 0; i < spans; i++)
        it[PERMIT_NOW + i] = (Rect){x + (f32)i * width / (f32)spans, y, width / (f32)spans, SEG_H};
    y += spans ? SEG_H + 10 : 0;
    f32 bw           = (width - 8) / 2;
    it[PERMIT_BLOCK] = (Rect){x, y, bw, BTN_H};
    it[PERMIT_ALLOW] = (Rect){x + bw + 8, y, bw, BTN_H};
    return y + BTN_H + SIDE_PAD;
}

/**
 * Place the card below the address, or in the corner of the page when that is out of sight. It
 * gives way to any other card.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void permit_layout(Win* w, Geom* g) {
    g->permit = (Rect){0};
    memset(g->permit_item, 0, sizeof g->permit_item);
    permit_look(w);
    bool other = !rect_empty(g->card) || !rect_empty(g->sug) || !rect_empty(g->dlp) ||
                 !rect_empty(g->site) || !rect_empty(login_rect(w, LC_NONE)) ||
                 !rect_empty(passkey_rect(w, PKC_NONE)) || !rect_empty(picture_rect(w, PC_BAR)) ||
                 w->sw.shown || (win_tab(w) && win_tab(w)->print);
    if (other || !w->permit.on || !win_tab(w)) {
        if (other)
            w->permit.since = now_ms();
        return;
    }
    bool side = win_side(w), seen = side ? side_docked(w) || w->side_a > .5f : g->chrome_h > 0;
    Rect from = side ? g->pill : g->addr;
    f32 W     = MIN(app.prof.set.text == TEXT_LARGE ? CARD_W_LARGE : CARD_W, w->w - 16);
    f32 x = seen ? from.x : g->area.x + 10, y = seen ? from.y + from.h + 6 : g->area.y + 10;
    g->permit = (Rect){roundf(CLAMP(x, 8, MAX(8, w->w - 8 - W))), roundf(y), W, 0};
    Buf note  = {0};
    meaning(w, win_tab(w), &note);
    f32 lines = str_find_ch(buf_str(&note), '\n') < 0 ? 1 : 2;
    buf_free(&note);
    f32 end     = layout_items(w, g, g->permit.y + TOP + 2 * LINE + lines * NOTE + 10);
    g->permit.h = end - g->permit.y;
    f32 up      = MAX(0, MIN(end - (w->h - 8), g->permit.y - 8));
    g->permit.y -= up;
    for (int i = 0; i < PERMIT__N; i++)
        g->permit_item[i].y -= up;
}

/**
 * Return what is at a point of the card.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE when it is not there
 */
HitId permit_hit(const Win* w, f32 x, f32 y) {
    if (!w->permit.on || !in(w->g.permit, x, y))
        return (HitId){0, 0};
    for (int i = PERMIT_CARD + 1; i < PERMIT__N; i++)
        if (in(w->g.permit_item[i], x, y))
            return (HitId){H_PERMIT, i};
    return (HitId){H_PERMIT, PERMIT_CARD};
}

/**
 * Move the switch of the card.
 * @param w (Win*)
 * @param dt (f32) ms
 * @return (bool) true while something moves
 */
bool permit_animate(Win* w, f32 dt) {
    PermitCard* p = &w->permit;
    if (!motion_go(&p->knob, (f32)p->exact, MOTION_ENTER, dt, .02f))
        return false;
    w->dirty |= DIRTY(L_POPUP);
    return true;
}

/**
 * Draw the icon in the address: red while the page records, in the accent color while it knows the
 * place or asks, quiet for what was refused.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void paint_permit_icon(Win* w, Canvas* c, const Theme* t) {
    Rect r = w->g.permit_icon;
    if (rect_empty(r))
        return;
    const Tab* tab = win_tab(w);
    u32 use = permit_in_use(tab), quiet = permit_quiet(tab);
    bool asks  = tab->permits->asks.n;
    u32 what   = use ? use : asks ? tab->permits->asks.p[0].what : quiet;
    bool films = use & (PERM_BIT(PERM_CAMERA) | PERM_BIT(PERM_MICROPHONE) | PERM_BIT(PERM_SCREEN));
    paint_hot(w, c, t, r, 6, H_PERMIT_ICON, 0);
    ui_icon(c, permit_icon_of(what), r.x + 13, r.y + r.h / 2, 15,
            films         ? t->bad
            : use || asks ? t->link
                          : t->dim);
    if (!use && !asks)
        ui_rrect(c, (Rect){r.x + 18, r.y + 5, 5, 5}, 2.5f, t->link);
}

/**
 * Draw the red dot on the icon of a tab that records.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param tab (const Tab*)
 * @param x (f32) center of the icon
 * @param y (f32)
 * @return (void)
 */
void paint_recording(Canvas* c, const Theme* t, const Tab* tab, f32 x, f32 y) {
    if (!tab->permits || !tab->permits->recording)
        return;
    ui_rrect(c, (Rect){x + 1, y + 1, 10, 10}, 5, t->tab);
    ui_rrect(c, (Rect){x + 2.5f, y + 2.5f, 7, 7}, 3.5f, t->bad);
}

/**
 * Draw how long the answer holds: three choices on one ground.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_spans(Win* w, Canvas* c, const Theme* t) {
    static const char* const names[FOR__N] = {"This time", "Until I quit", "Always"};
    const Rect* it                         = w->g.permit_item;
    int n                                  = rect_empty(it[PERMIT_ALWAYS]) ? FOR_ALWAYS : FOR__N;
    Rect all = {it[PERMIT_NOW].x, it[PERMIT_NOW].y, it[PERMIT_NOW].w * (f32)n, SEG_H};
    paint_quiet(c, t, all, 1 / w->dpr);
    for (int i = 0; i < n; i++) {
        Rect r  = grow(it[PERMIT_NOW + i], -2);
        bool on = w->permit.span == i;
        if (on) {
            ui_shadow(c, r, 5, .5f, 1, col_a(t->shadow, .6f));
            ui_rrect(c, r, 5, raised_color(t));
            if (app.more_contrast)
                ui_border(c, r, 5, 1.5f, t->text);
        } else
            paint_hot(w, c, t, r, 5, H_PERMIT, PERMIT_NOW + i);
        ui_text(c, r, str_c(names[i]), on ? T_TAB_ON : T_TAB, on ? t->text : t->rest,
                TX_CENTER | TX_CLIP);
    }
}

/**
 * Draw the two answers.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_answers(Win* w, Canvas* c, const Theme* t) {
    const Rect *it = w->g.permit_item, no = it[PERMIT_BLOCK], yes = it[PERMIT_ALLOW];
    paint_quiet(c, t, no, 1 / w->dpr);
    paint_hot(w, c, t, no, 7, H_PERMIT, PERMIT_BLOCK);
    ui_text(c, no, S("Block"), T_TAB_ON, t->text, TX_CENTER | TX_CLIP);
    ui_rrect(c, yes, 7, t->fill);
    ui_rrect(c, yes, 7,
             col_a(t->on_accent, .1f * (glow_of(w, H_PERMIT, PERMIT_ALLOW) +
                                        glow_pressed(w, H_PERMIT, PERMIT_ALLOW))));
    ui_text(c, yes, S("Allow"), T_TAB_ON, t->on_accent, TX_CENTER | TX_CLIP);
}

/**
 * Draw the card.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void permit_paint(Win* w, Canvas* c, const Theme* t) {
    const Tab* tab = win_tab(w);
    const Rect *it = w->g.permit_item, r = w->g.permit;
    f32 x = r.x + TEXT_X, tw = it[PERMIT_CLOSE].x - 4 - x, y = r.y + TOP;
    Buf b = {0};
    paint_card(c, t, r, 12, 1 / w->dpr);
    ui_icon(c, permit_icon_of(w->permit.what), r.x + 23, y + LINE / 2, 16, t->link);
    host_text(asker(tab), tw, &b);
    ui_text(c, (Rect){x, y, tw, LINE}, buf_str(&b), T_BOLD, t->text, TX_FADE);
    b.n = 0;
    wish(tab, w->permit.what, &b);
    tw = r.x + r.w - 10 - x;
    ui_text(c, (Rect){x, y + LINE, tw, LINE}, buf_str(&b), T_BODY, t->text, TX_FADE);
    b.n = 0;
    meaning(w, tab, &b);
    Str note       = buf_str(&b);
    ptrdiff_t fold = str_find_ch(note, '\n');
    if (fold >= 0)
        ui_text(c, (Rect){x, y + 2 * LINE + NOTE, tw, NOTE},
                str_sub(note, (size_t)fold + 1, note.n), T_SMALL, t->dim, TX_FADE);
    ui_text(c, (Rect){x, y + 2 * LINE, tw, NOTE}, fold < 0 ? note : str_sub(note, 0, (size_t)fold),
            T_SMALL, t->dim, TX_FADE);
    buf_free(&b);
    paint_hot(w, c, t, it[PERMIT_CLOSE], 7, H_PERMIT, PERMIT_CLOSE);
    ui_icon(c, IC_CLOSE, it[PERMIT_CLOSE].x + 13, it[PERMIT_CLOSE].y + 13, 13, t->dim);
    if (!rect_empty(it[PERMIT_EXACT])) {
        Rect e = it[PERMIT_EXACT];
        paint_hot(w, c, t, e, 7, H_PERMIT, PERMIT_EXACT);
        ui_text(c, (Rect){x, e.y, e.w - 90, e.h}, S("Exact position"), T_BODY, t->text, TX_FADE);
        paint_switch(c, t, (Rect){e.x + e.w - 40, e.y + (e.h - 20) / 2, 34, 20}, w->permit.knob);
    }
    if (!rect_empty(w->g.permit_item[PERMIT_NOW]))
        paint_spans(w, c, t);
    paint_answers(w, c, t);
}
