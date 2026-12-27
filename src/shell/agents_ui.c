/* agents_ui.c - the card on which the user decides what an agent may do in a space, and the sign
 * that is in every window for as long as one may do something, with a button that stops them all.
 * No page can reach either, and an agent's clicks go into pages alone. */
#include "agents.h"
#include "kit.h"
#include "spaces.h"
#include "window_priv.h"
#include "words.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CARD_W 348.f
#define CARD_W_LARGE 412.f
#define PAD 16.f
#define LINE 18.f
#define ROW_H 44.f
#define BTN_H 30.f
#define SIGN_H 34.f
#define SIGN_W 460.f
#define STOP_W 54.f    /* or as wide as the word */
#define SURE_MS 500.0  /* a click that was on its way when the card came up is no answer */
#define BUSY_MS 4000.0 /* for so long the sign says what was done */

static const struct {
    u8 may;
    const char *what, *about;
} rights[] = {[AG_READ] = {MAY_READ, "Read pages", "With what your sign-ins show"},
              [AG_ACT]  = {MAY_ACT, "Click and type", "It can send, buy and delete as you"},
              [AG_OPEN] = {MAY_OPEN, "Open tabs", "Behind yours, with your sign-ins"}};

static bool was_busy; /* the sign says what was done */

/* ---- words ---- */
/**
 * Append what the card says about where and how long.
 * @param out (Buf*)
 * @return (void)
 */
static void put_where(Buf* out) {
    const int space = agent_space_of(agent_ask.space);
    if (app_home()->prof.set.spaces.n && space >= 0) {
        buf_printf(out, tr("In the space “" STR_FMT "”, until it leaves or you stop it"),
                   STR_ARG(str_cut(space_name(space), 24)));
    } else
        buf_puts(out, tr_text(S("Until it leaves or you stop it")));
}

/**
 * Find the agent that did something last.
 * @return (const Agent*) or NULL when that is a while ago
 */
static const Agent* busy_one(void) {
    const Agent* best = NULL;
    for (size_t i = 0; i < agents_count(); i++) {
        const Agent* a = agent_at(i);
        if (a->what && now_ms() - a->busy < BUSY_MS && (!best || a->busy > best->busy))
            best = a;
    }
    return best;
}

/**
 * Append what the sign says.
 * @param out (Buf*)
 * @return (void)
 */
static void put_sign(Buf* out) {
    const Agent *busy = busy_one(), *one = NULL;
    int n = 0;
    for (size_t i = 0; i < agents_count(); i++)
        if (agent_has_right(agent_at(i))) {
            one = agent_at(i);
            n++;
        }
    if (busy)
        buf_printf(out, "%s %s", busy->name, busy->what);
    else if (n == 1)
        buf_printf(out, tr("%s can use your pages"), one->name);
    else
        buf_printf(out, tr("%d agents can use your pages"), n);
}

/**
 * Tell when the sign has to say something else, and have it drawn when that is now.
 * @param now (f64)
 * @return (f64)
 */
f64 agents_sign_due(f64 now) {
    const Agent* a = busy_one();
    KEEP_APP;
    if (!a && was_busy) {
        app_enter(app_home());
        for (size_t i = 0; i < app.wins.n; i++)
            win_dirty(app.wins.p[i], DIRTY(L_AGENT));
    }
    was_busy = a != NULL;
    return a ? MAX(now + 50, a->busy + BUSY_MS + 1) : INFINITY;
}

/**
 * Append what assistive technology calls a part of the card or of the sign.
 * @param item (int) AgentItem
 * @param out (Buf*)
 * @return (void)
 */
void agents_name(int item, Buf* out) {
    const Agent* a = agent_by(agent_ask.agent);
    if (item == AG_CARD) {
        buf_printf(out, tr("“%s”, an AI agent on this computer, wants to use your pages."),
                   a ? a->name : "");
        buf_putc(out, ' ');
        put_where(out);
        buf_puts(out, S(". "));
        buf_puts(out, tr_text(S("It never gets passwords, payment cards, private windows or other "
                                "spaces.")));
    } else if (item >= AG_READ && item <= AG_OPEN)
        buf_printf(out, "%s. %s", tr(rights[item].what), tr(rights[item].about));
    else if (item == AG_SIGN)
        put_sign(out);
    else
        buf_puts(out, tr_text(item == AG_ALLOW    ? S("Allow")
                              : item == AG_REFUSE ? S("Don’t Allow")
                                                  : S("Stop all agents")));
}

/**
 * Return the role of a part by its AppKit name.
 * @param item (int) AgentItem
 * @return (const char*)
 */
const char* agents_role(int item) {
    return item == AG_CARD                      ? "AXStaticText"
           : item >= AG_READ && item <= AG_OPEN ? "AXCheckBox"
                                                : "AXButton";
}

/**
 * Tell whether a switch of the card is on.
 * @param item (int) AgentItem
 * @return (bool)
 */
bool agents_chosen(int item) {
    return item >= AG_READ && item <= AG_OPEN && agent_ask.chosen & rights[item].may;
}

/* ---- geometry ---- */
/**
 * Tell whether the card is to be seen in a window: in the one used last, in the space it is about,
 * and not while another card is there.
 * @param w (Win*)
 * @param g (const Geom*)
 * @return (bool)
 */
static bool card_fits(Win* w, const Geom* g) {
    return agent_ask.on && w == win_main() && w->tabs.n && !w->cover && !w->sw.shown &&
           agent_space_of(agent_ask.space) == w->space && rect_empty(g->card) &&
           rect_empty(g->sug) && rect_empty(g->dlp) && rect_empty(g->site) && rect_empty(g->permit);
}

/**
 * Place the card in the corner of the page.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_card(Win* w, Geom* g) {
    Rect* it    = g->agent;
    const f32 W = MIN(app.prof.set.text == TEXT_LARGE ? CARD_W_LARGE : CARD_W, w->w - 16);
    const f32 h = PAD + 3 * LINE + 8 + 3 * ROW_H + 8 + LINE + 12 + BTN_H + PAD;
    const f32 x = CLAMP(g->area.x + 10, 8, MAX(8, w->w - 8 - W));
    const f32 y = MAX(4, MIN(g->area.y + 10, w->h - 8 - h));
    it[AG_CARD] = (Rect){roundf(x), roundf(y), W, h};
    f32 at      = it[AG_CARD].y + PAD + 3 * LINE + 8;
    for (int i = AG_READ; i <= AG_OPEN; i++, at += ROW_H)
        it[i] = (Rect){it[AG_CARD].x + 8, at, W - 16, ROW_H};
    at += 8 + LINE + 12;
    const f32 bw  = (W - 2 * PAD - 8) / 2;
    it[AG_REFUSE] = (Rect){it[AG_CARD].x + PAD, at, bw, BTN_H};
    it[AG_ALLOW]  = (Rect){it[AG_CARD].x + PAD + bw + 8, at, bw, BTN_H};
}

/**
 * Place the card and the sign.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void agents_layout(Win* w, Geom* g) {
    memset(g->agent, 0, sizeof g->agent);
    if (w->owner != app_home())
        return;
    const bool card = card_fits(w, g);
    if (card)
        layout_card(w, g);
    if (card && agent_ask.at != w) {
        Buf b           = {0};
        agent_ask.at    = w;
        agent_ask.since = now_ms();
        agents_name(AG_CARD, &b);
        access_say(w, tr(STR_FMT " F6 goes to the answers."), STR_ARG(buf_str(&b)));
        buf_free(&b);
        pointer_back(w); /* to answer with */
    } else if (!card && agent_ask.at == w)
        agent_ask.at = NULL;
    if (!agents_any())
        return;
    Buf b = {0};
    put_sign(&b);
    const f32 word = MAX(STOP_W, roundf(ui_text_w(S("Stop"), T_TAB_ON)) + 24);
    const f32 want = ui_text_w(buf_str(&b), T_BODY) + 34 + word + 12;
    const f32 sw   = roundf(MAX(word + 42, MIN(want, MIN(SIGN_W, g->area.w - 24))));
    buf_free(&b);
    g->agent[AG_SIGN] = (Rect){roundf(g->area.x + g->area.w - 12 - sw),
                               roundf(g->area.y + g->area.h - 12 - SIGN_H), sw, SIGN_H};
    const Rect r      = g->agent[AG_SIGN];
    g->agent[AG_STOP] = (Rect){r.x + sw - word - 4, r.y + 4, word, SIGN_H - 8};
}

/**
 * Return all that is drawn of the sign.
 * @param w (const Win*)
 * @return (Rect) empty when there is none
 */
Rect agents_drawn(const Win* w) {
    const Rect r = w->g.agent[AG_SIGN];
    return rect_empty(r) ? r : grow(r, 24);
}

/**
 * Return what is at a point of the card or the sign.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE when neither is there
 */
HitId agents_hit(const Win* w, f32 x, f32 y) {
    static const u8 order[] = {AG_READ,  AG_ACT,  AG_OPEN, AG_REFUSE,
                               AG_ALLOW, AG_CARD, AG_STOP, AG_SIGN};
    for (size_t i = 0; i < ARRAY_LEN(order); i++)
        if (in(w->g.agent[order[i]], x, y))
            return (HitId){H_AGENT, order[i]};
    return (HitId){0, 0};
}

/* ---- presses ---- */
/**
 * Turn a switch of the card: who may click has to read, or it finds nothing to click.
 * @param item (int)
 * @return (void)
 */
static void turn(int item) {
    agent_ask.chosen ^= rights[item].may;
    if (item == AG_ACT && agent_ask.chosen & MAY_ACT)
        agent_ask.chosen |= MAY_READ;
    if (item == AG_READ && !(agent_ask.chosen & MAY_READ))
        agent_ask.chosen &= (u8)~MAY_ACT;
}

/**
 * Do what a part of the card or the sign is for.
 * @param w (Win*)
 * @param item (int) AgentItem
 * @return (void)
 */
void agents_press(Win* w, int item) {
    if (item == AG_STOP) { /* at any time, also while a page is at work */
        agents_stop();
        win_toast(w, "All agents are stopped", 0);
        return;
    }
    if (item == AG_SIGN) {
        win_command(w, CMD_AGENTS);
        return;
    }
    chrome_layout(w); /* the question may be gone, or be another one by now */
    if (app.in_page || item <= AG_CARD || item >= AG__N || rect_empty(w->g.agent[item]) ||
        agent_ask.at != w || !pressed_after(agent_ask.since, SURE_MS))
        return;
    win_dirty(w, DIRTY(L_POPUP) | DIRTY(L_AGENT));
    if (item <= AG_OPEN) {
        turn(item);
        return;
    }
    agent_answer(item == AG_ALLOW);
    if (w->focus == FOCUS_CHROME && !w->closing)
        win_focus(w, FOCUS_PAGE);
}

/* ---- painting ---- */
/**
 * Draw the card.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void agents_paint_card(Win* w, Canvas* c, const Theme* t) {
    const Rect *it = w->g.agent, r = it[AG_CARD], no = it[AG_REFUSE], yes = it[AG_ALLOW];
    const Agent* a = agent_by(agent_ask.agent);
    const f32 x = r.x + PAD, tw = r.w - 2 * PAD;
    f32 y = r.y + PAD;
    Buf b = {0};
    paint_card(c, t, r, 12, 1 / w->dpr);
    buf_printf(&b, tr("“%s” wants to use your pages"), a ? a->name : "");
    ui_text(c, (Rect){x, y, tw, LINE}, buf_str(&b), T_BOLD, t->text, TX_FADE);
    ui_text(c, (Rect){x, y += LINE, tw, LINE}, S("An AI agent on this computer"), T_BODY, t->text,
            TX_FADE);
    b.n = 0;
    put_where(&b);
    ui_text(c, (Rect){x, y + LINE, tw, LINE}, buf_str(&b), T_BODY, t->text, TX_FADE);
    buf_free(&b);
    for (int i = AG_READ; i <= AG_OPEN; i++) {
        const Rect k = it[i];
        if (hot(w, H_AGENT, i))
            ui_rrect(c, k, 7, t->hover);
        ui_text(c, (Rect){x, k.y + 5, k.w - 70, LINE}, str_c(rights[i].what), T_BODY, t->text,
                TX_FADE);
        ui_text(c, (Rect){x, k.y + 5 + LINE, k.w - 70, 16}, str_c(rights[i].about), T_SMALL, t->dim,
                TX_FADE);
        paint_switch(c, t, (Rect){k.x + k.w - 42, k.y + (k.h - 20) / 2, 34, 20},
                     agents_chosen(i) ? 1 : 0);
    }
    ui_text(c, (Rect){x, no.y - 12 - LINE, tw, LINE},
            S("Never passwords, payment cards or private windows"), T_SMALL, t->dim, TX_FADE);
    paint_quiet(c, t, no, 1 / w->dpr);
    if (hot(w, H_AGENT, AG_REFUSE))
        ui_rrect(c, no, 7, down(w, H_AGENT, AG_REFUSE) ? t->press : t->hover);
    ui_text(c, no, S("Don’t Allow"), T_TAB_ON, t->text, TX_CENTER | TX_CLIP);
    ui_rrect(c, yes, 7, t->fill);
    if (hot(w, H_AGENT, AG_ALLOW))
        ui_rrect(c, yes, 7, col_a(t->on_accent, down(w, H_AGENT, AG_ALLOW) ? .2f : .1f));
    ui_text(c, yes, S("Allow"), T_TAB_ON, t->on_accent, TX_CENTER | TX_CLIP);
}

/**
 * Draw the sign: a dot, who may do something or has just done it, and the button that ends it.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void agents_paint_sign(Win* w, Canvas* c, const Theme* t) {
    const Rect r = w->g.agent[AG_SIGN], stop = w->g.agent[AG_STOP];
    if (rect_empty(r))
        return;
    Buf b = {0};
    put_sign(&b);
    paint_card(c, t, r, 10, 1 / w->dpr);
    if (hot(w, H_AGENT, AG_SIGN))
        ui_rrect(c, r, 10, t->hover);
    ui_rrect(c, (Rect){r.x + 13, r.y + r.h / 2 - 4, 8, 8}, 4, busy_one() ? t->accent : t->dim);
    ui_text(c, (Rect){r.x + 30, r.y, stop.x - r.x - 38, r.h}, buf_str(&b), T_BODY, t->text,
            TX_FADE);
    paint_quiet(c, t, stop, 1 / w->dpr);
    if (hot(w, H_AGENT, AG_STOP))
        ui_rrect(c, stop, 7, down(w, H_AGENT, AG_STOP) ? t->press : t->hover);
    ui_text(c, stop, S("Stop"), T_TAB_ON, t->bad, TX_CENTER | TX_CLIP);
    buf_free(&b);
}

/**
 * Draw the dot on the icon of a tab that an agent works with.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param tab (const Tab*)
 * @param x (f32) center of the icon
 * @param y (f32)
 * @return (void)
 */
void agents_paint_dot(Canvas* c, const Theme* t, const Tab* tab, f32 x, f32 y) {
    if (!agent_on_tab(tab))
        return;
    ui_rrect(c, (Rect){x + 1, y + 1, 10, 10}, 5, t->tab);
    ui_rrect(c, (Rect){x + 2.5f, y + 2.5f, 7, 7}, 3.5f, t->accent);
}
