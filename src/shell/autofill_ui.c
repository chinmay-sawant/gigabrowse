#include "autofill.h"
#include "window_priv.h"
#include <math.h>

#define KEEP_MS 3e5
#define NOTHING "Nothing was filled: the form changed or is covered"

static u64 declined;

/**
 * Return the text of a set that a field takes, which the user may have begun to type.
 * @param s (const FillSet*)
 * @param kind (FillKind)
 * @param out (Buf*)
 * @return (void)
 */
static void value_of(const FillSet* s, FillKind kind, Buf* out) {
    Arena a = {0};
    Str v[FILL__N];
    fill_values(s, S(""), &a, v);
    buf_puts(out, v[kind == FILL_STREET ? FILL_LINE1 : kind]);
    arena_free(&a);
}

/**
 * List the sets that have something for the field and go on from what is typed there.
 * @param c (LoginCard*)
 * @return (bool) there are any
 */
static bool list(LoginCard* c) {
    const FillSpot* s = &c->fill;
    const Str typed   = str_c(s->typed);
    c->n = c->more = 0;
    if (s->card ? s->held > 0 : s->held >= sizeof s->typed)
        return false;
    for (size_t i = 0; i < fills_count(s->card); i++) {
        const FillSet* f = fills_at(s->card, i);
        Buf v            = {0};
        value_of(f, s->kind, &v);
        const bool fits =
            s->card || (v.n > typed.n && str_ieq(str_sub(buf_str(&v), 0, typed.n), typed));
        buf_free(&v);
        if (!fits)
            continue;
        if (c->n < PICK_MAX)
            c->ids[c->n++] = f->id;
        else
            c->more++;
    }
    return c->n > 0;
}

/**
 * Show the addresses or the cards for the field that has the focus.
 * @param w (Win*)
 * @param typing (bool) the user has typed into it, and nothing is on show
 * @return (bool) false when it is no such field, or there is nothing for it
 */
bool fill_look(Win* w, bool typing) {
    Tab* t = win_tab(w);
    FillSpot s;
    bool found = false;
    if (app.prof.set.autofill && t && t->page && w->focus == FOCUS_PAGE && !app.in_page &&
        !t->reader && !t->print && !page_tells(t->page))
        PG(found = page_fill_at(t->page, &s) && !s.barred);
    LoginCard* c = w->login;
    if (!found) {
        if (c)
            c->fills = false;
        if (login_mode(w) == LOGIN_FILL)
            login_show(w, LOGIN_OFF);
        return false;
    }
    if (!c) {
        login_show(w, LOGIN_FILL);
        login_show(w, LOGIN_OFF);
        c = w->login;
    }
    const bool again = c->mode == LOGIN_FILL && c->fill.at == s.at && c->fill.doc == s.doc;
    c->fill          = s;
    c->tab           = t->id;
    c->fills         = true;
    if (!list(c)) {
        if (c->mode == LOGIN_FILL)
            login_show(w, LOGIN_OFF);
        return false;
    }
    if (!again) {
        login_show(w, LOGIN_OFF);
        login_show(w, LOGIN_FILL);
    }
    return true;
}

/**
 * Tell whether the list still hangs from the field with the focus, and follow that.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (bool)
 */
static bool follow(Win* w, Tab* t) {
    LoginCard* c = w->login;
    FillSpot s;
    bool there;
    PG(there = page_fill_at(t->page, &s));
    if (!there || s.barred || s.page != c->fill.page || s.doc != c->fill.doc ||
        s.at != c->fill.at || strcmp(s.origin, c->fill.origin)) {
        c->fills = false;
        return false;
    }
    const FillSpot was = c->fill;
    c->fill            = s;
    if (fabsf(was.r.x - s.r.x) > 2 || fabsf(was.r.y - s.r.y) > 2) {
        c->since = now_ms();
        win_dirty(w, DIRTY(L_LOGIN));
    }
    if (was.held == s.held && !strcmp(was.typed, s.typed))
        return true;
    c->sel = LC_NONE;
    win_dirty(w, DIRTY(L_LOGIN));
    return list(c);
}

/**
 * Ask whether a frame of another site is to get a card, and name both.
 * @param w (Win*)
 * @param spot (const FillSpot*)
 * @return (bool)
 */
static bool may_get(Win* w, const FillSpot* spot) {
    Buf head = {0}, msg = {0}, whom = {0};
    vault_origin_shown(str_c(spot->origin), &whom);
    buf_printf(&head, tr("Give the card to %.*s?"), STR_ARG(buf_str(&whom)));
    buf_putc(&head, 0);
    const Str shop = url_host_of(tab_url(win_tab(w)));
    buf_printf(&msg, tr("This page belongs to %.*s, but the form belongs to %.*s."), STR_ARG(shop),
               STR_ARG(buf_str(&whom)));
    buf_putc(&msg, ' ');
    buf_puts(&msg, tr_text(S("Many shops leave payment to another company, which then gets the "
                             "number.")));
    const bool yes = plat_dialog(w, DIALOG_CARD, head.p, buf_str(&msg), S(""), NULL, NULL) == 1;
    buf_free(&head);
    buf_free(&msg);
    buf_free(&whom);
    return yes;
}

/**
 * Fill the form with a set. For a card the owner is asked, and the page stands still meanwhile.
 * @param w (Win*)
 * @param id (u32)
 * @return (void)
 */
static void fill_with(Win* w, u32 id) {
    const FillSpot spot = w->login->fill;
    const int tab       = w->login->tab;
    const FillSet* s    = fills_find(id);
    Buf number = {0}, why = {0};
    w->login->fills = false;
    login_show(w, LOGIN_OFF);
    if (!s)
        return;
    if (spot.foreign && !may_get(w, &spot))
        return;
    s = fills_find(id);
    if (s && s->card) {
        buf_printf(&why, tr("fill the card ending in %s on "), s->f[SET_NUMBER]);
        vault_origin_shown(str_c(spot.origin), &why);
        buf_putc(&why, 0);
        const bool agreed = secret_owner(why.p);
        buf_free(&why);
        if (!agreed || !fills_number(id, &number))
            return;
    }
    Tab* t  = login_still(w, tab);
    s       = fills_find(id);
    int did = 0;
    if (t && s) {
        Arena a = {0};
        Str v[FILL__N];
        fill_values(s, buf_str(&number), &a, v);
        PG(did = page_fill(t->page, &spot, v));
        arena_free(&a);
    }
    secret_free(&number);
    if (did && !app.prof.incognito)
        fills_used(id);
    if (!w->closing && t)
        win_toast(w, !did ? NOTHING : spot.card ? "Card filled" : "Address filled", 0);
}

/**
 * Return a number for what is in a draft.
 * @param d (const FillDraft*)
 * @return (u64)
 */
static u64 sum_of(const FillDraft* d) {
    Buf b = {0};
    for (int i = 0; i < SET__N; i++) {
        buf_puts(&b, d->f[i]);
        buf_putc(&b, '\n');
    }
    const u64 sum = str_hash(buf_str(&b));
    secret_free(&b);
    return sum;
}

/**
 * Free an offer.
 * @param o (FillOffer**)
 * @return (void)
 */
static void drop(FillOffer** o) {
    if (*o)
        fill_draft_free(&(*o)->d);
    free(*o);
    *o = NULL;
}

/**
 * Forget what was sent from a tab.
 * @param t (Tab*)
 * @return (void)
 */
void fill_drop(Tab* t) {
    drop(&t->fills[0]);
    drop(&t->fills[1]);
}

/**
 * Page host: the user has sent a form with an address or a card.
 * @param ud (void*)
 * @param s (const FillSent*)
 * @return (void)
 */
void fill_sent(void* ud, const FillSent* s) {
    Tab* t              = ud;
    const Settings* set = &app.prof.set;
    FillDraft d;
    u32 known;
    if (!t->win || !set->autofill || !set->autofill_keep || app.prof.incognito)
        return;
    if (!fill_draft(s, &d) || sum_of(&d) == declined || !fill_is_news(&d, s->card, &known)) {
        fill_draft_free(&d);
        return;
    }
    drop(&t->fills[s->card]);
    t->fills[s->card]  = xcalloc(1, sizeof(FillOffer));
    *t->fills[s->card] = (FillOffer){.card = s->card, .known = known, .d = d, .at = wall_ms()};
    plat_wake();
}

/**
 * Return what a window offers to keep, or NULL; our own pages are not covered by that.
 * @param w (const Win*)
 * @return (const FillOffer*)
 */
const FillOffer* fill_offer(const Win* w) {
    const Tab* t = win_tab((Win*)w);
    if (!t || login_offer(w) || str_starts(str_c(t->url), S("about:")))
        return NULL;
    return t->fills[1] ? t->fills[1] : t->fills[0];
}

/**
 * Bring the card up to date with the page and the tab that the window shows.
 * @param w (Win*)
 * @return (void)
 */
void fill_frame(Win* w) {
    Tab* t               = win_tab(w);
    const LoginMode mode = login_mode(w);
    const bool here      = mode && t->id == w->login->tab;
    if (mode == LOGIN_FILL && (!here || !t->page || w->focus != FOCUS_PAGE || !follow(w, t)))
        login_show(w, LOGIN_OFF);
    for (int i = 0; i < 2; i++)
        if (t->fills[i] && fabs(wall_ms() - t->fills[i]->at) > KEEP_MS)
            drop(&t->fills[i]);
    const FillOffer* o = fill_offer(w);
    if (mode == LOGIN_KEEP && (!here || !o))
        login_show(w, LOGIN_OFF);
    if (login_mode(w) != LOGIN_OFF || !o)
        return;
    login_show(w, LOGIN_KEEP);
    w->login->tab = t->id;
    access_say(w, tr("%s Press F6 to answer"), tr(keep_question(o->card, o->known)));
}

/**
 * Keep what the card is about, or not, and go on with the other one if there is one.
 * @param w (Win*)
 * @param t (Tab*)
 * @param yes (bool)
 * @return (void)
 */
static void answer(Win* w, Tab* t, bool yes) {
    const FillOffer* o = fill_offer(w);
    if (!o)
        return;
    const bool card = o->card, known = o->known != 0;
    if (yes) {
        Str f[SET__N];
        const FillSet* old = fills_find(o->known);
        for (int i = 0; i < SET__N; i++)
            f[i] = o->d.f[i].n || !old ? o->d.f[i] : str_c(old->f[i]);
        if (old && !o->d.f[SET_NUMBER].n)
            f[SET_NUMBER] = S("");
        if (!fills_put(o->known, card, f)) {
            win_toast(w, "This could not be saved", 0);
            return;
        }
        pages_touch(LIB_AUTOFILL);
        win_toast(w,
                  card    ? known ? "Card updated" : "Card saved"
                  : known ? "Address updated"
                          : "Address saved",
                  0);
    } else
        declined = sum_of(&o->d);
    drop(&t->fills[card]);
    login_show(w, LOGIN_OFF);
}

/**
 * Do what a control of the card is for.
 * @param w (Win*)
 * @param control (int) a LoginControl
 * @return (void)
 */
void fill_press(Win* w, int control) {
    LoginCard* c = w->login;
    if (c->mode == LOGIN_KEEP) {
        if (w->focus == FOCUS_CHROME)
            win_focus(w, FOCUS_PAGE);
        if (control != LC_NONE)
            answer(w, win_tab(w), control == LC_SAVE);
    } else if (control >= LC_ROW && control < LC_ROW + c->n)
        fill_with(w, (u32)c->ids[control - LC_ROW]);
    else if (control == LC_MORE) {
        login_show(w, LOGIN_OFF);
        win_command(w, CMD_AUTOFILL);
    }
    win_dirty(w, DIRTY(L_LOGIN));
}
