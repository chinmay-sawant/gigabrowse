#include "cssc.h"
#include "window_priv.h"
#include <stdio.h>
#include <string.h>

#define MAX_SITES 5000
#define MAX_HIDDEN 200
#define MAX_SELECTOR 1000
#define MAX_UNDO 32

/**
 * Return the site that a page belongs to: its host without "www.".
 * @param url (Str)
 * @return (Str) borrowed; empty for pages that are not from the web
 */
Str boost_site(Str url) {
    if (!str_starts(url, S("http://")) && !str_starts(url, S("https://")))
        return S("");
    Str host = url_host_of(url);
    return str_starts(host, S("www.")) ? str_sub(host, 4, host.n) : host;
}

/**
 * Return how a site is to look.
 * @param site (Str)
 * @return (Boost*) or NULL
 */
Boost* boost_of(Str site) { return site.n ? map_get(&app.prof.set.boosts, site) : NULL; }

/**
 * Return the look of a site from a map, or put one there that changes nothing.
 * @param boosts (Map*)
 * @param site (Str)
 * @return (Boost*) NULL when the site has no name or there are too many
 */
static Boost* find_or_add(Map* boosts, Str site) {
    Boost* b = site.n ? map_get(boosts, site) : NULL;
    if (b || !site.n || site.n > 255 || boosts->n >= MAX_SITES)
        return b;
    b       = xcalloc(1, sizeof *b);
    b->text = 100;
    map_set(boosts, site, b);
    return b;
}

/**
 * Return how a site is to look, for changing it; boost_changed is to follow.
 * @param site (Str)
 * @return (Boost*) or NULL
 */
Boost* boost_make(Str site) { return find_or_add(&app.prof.set.boosts, site); }

/**
 * Tell whether a look changes nothing.
 * @param b (const Boost*)
 * @return (bool)
 */
bool boost_empty(const Boost* b) {
    return !b->dark && !b->font && !b->width && b->text == 100 && !b->hidden.n;
}

/**
 * Forget the sheet that hides elements; the next one who asks makes another.
 * @param b (Boost*)
 * @return (void)
 */
static void drop_sheet(Boost* b) {
    if (b->hiding)
        sheet_unref(b->hiding);
    b->hiding = NULL;
}

/**
 * Free the look of a site.
 * @param b (Boost*)
 * @return (void)
 */
static void boost_free(Boost* b) {
    drop_sheet(b);
    for (size_t i = 0; i < b->hidden.n; i++)
        free(b->hidden.p[i]);
    vec_free(&b->hidden);
    free(b);
}

/**
 * Free a map of looks with all in it.
 * @param boosts (Map*)
 * @return (void)
 */
void boost_clear(Map* boosts) {
    for (size_t i = 0; i < boosts->cap; i++)
        if (boosts->ents[i].used)
            boost_free(boosts->ents[i].val);
    map_free(boosts);
}

/**
 * Hide what a selector matches.
 * @param b (Boost*)
 * @param selector (Str)
 * @return (bool) false when it is no selector, or there are too many
 */
bool boost_hide(Boost* b, Str selector) {
    if (!selector.n || selector.n > MAX_SELECTOR || b->hidden.n >= MAX_HIDDEN)
        return false;
    for (size_t i = 0; i < b->hidden.n; i++)
        if (str_eq(str_c(b->hidden.p[i]), selector))
            return true;
    Selector* s = selector_parse(selector, false, false);
    if (!s)
        return false;
    selector_free(s);
    vec_push(&b->hidden, str_dupz(selector));
    drop_sheet(b);
    return true;
}

/**
 * Show again what the i-th selector hides.
 * @param b (Boost*)
 * @param i (size_t)
 * @return (void)
 */
void boost_show(Boost* b, size_t i) {
    if (i >= b->hidden.n)
        return;
    free(b->hidden.p[i]);
    vec_remove(&b->hidden, i);
    drop_sheet(b);
}

/* clang-format off */
#define HAS(v) {.t = CS_ATTR, .sub = '*', .flag = 'i', .atom = A_class, .val = v}
#define TEXT                                                                                       \
    SEL(ANY, NOT(TAG(i), OR, HAS("icon"), OR, HAS("fa-"), OR, HAS("symbol"), OR, HAS("glyph"), OR, \
                 HAS("material"), OR, {.t = CS_ATTR, .sub = '=', .name = "aria-hidden",            \
                 .val = "true"}, OR, TAG(pre), OR, TAG(code), OR, TAG(kbd), OR, TAG(samp), OR,     \
                 TAG(tt), OR, TAG(pre), DESC, ANY, OR, TAG(code), DESC, ANY))
static const CRule sans[]   = {R(TEXT, DI(font_family, KW(system_ui), COMMA, KW(sans_serif)))};
static const CRule serif[]  = {R(TEXT, DI(font_family, STR("Charter"), COMMA, STR("Georgia"), COMMA, KW(serif)))};
static const CRule mono[]   = {R(TEXT, DI(font_family, KW(ui_monospace), COMMA, KW(monospace)))};
#define LIMIT(w) R(SEL(IS_(root)), DI(max_width, PX(w)), DI(margin_inline, KW(auto)))
static const CRule wide[]   = {LIMIT(1200)};
static const CRule medium[] = {LIMIT(960)};
static const CRule narrow[] = {LIMIT(720)};
static const CRule hide[]   = {R(SEL(ANY), DI(display, KW(none)))};
/* clang-format on */

/**
 * Return one of a few sheets, made when it is first asked for.
 * @param made (Sheet**) where it is kept
 * @param rule (const CRule*) its only rule
 * @return (Sheet*) borrowed
 */
static Sheet* kept(Sheet** made, const CRule* rule) {
    if (!*made)
        *made = sheet_from_table(rule, 1, ORIGIN_USER);
    return *made;
}

/**
 * Return the sheet that hides elements. A selector stands for a rule of its own, so that one which
 * this version does not know leaves the others alone.
 * @param b (Boost*)
 * @return (Sheet*) borrowed
 */
static Sheet* hiding_sheet(Boost* b) {
    if (b->hiding)
        return b->hiding;
    b->hiding = sheet_from_table(NULL, 0, ORIGIN_USER);
    for (size_t i = 0; i < b->hidden.n; i++) {
        const int at = sheet_nrules(b->hiding);
        const char* exc;
        sheet_add_table(b->hiding, hide, 1);
        if (!rule_set_prelude(sheet_rule(b->hiding, at), str_c(b->hidden.p[i])))
            sheet_delete_rule(b->hiding, at, &exc);
    }
    return b->hiding;
}

/**
 * Collect the sheets with what the user wants of a page.
 * @param url (Str) of the page
 * @param main (bool) for the page itself, not for a frame or a shadow tree in it
 * @param out (Sheet**) borrowed sheets
 * @param max (int)
 * @return (int) how many
 */
int boost_sheets(Str url, bool main, Sheet** out, int max) {
    static const CRule* const fonts[FONT__N]   = {NULL, sans, serif, mono};
    static const CRule* const widths[WIDTH__N] = {NULL, wide, medium, narrow};
    static Sheet *of_font[FONT__N], *of_width[WIDTH__N];
    Boost* b = boost_of(boost_site(url));
    int n    = 0;
    if (!b)
        return 0;
    if (b->font && n < max)
        out[n++] = kept(&of_font[b->font], fonts[b->font]);
    if (main && b->width && n < max)
        out[n++] = kept(&of_width[b->width], widths[b->width]);
    if (main && b->hidden.n && n < max)
        out[n++] = hiding_sheet(b);
    return n;
}

/**
 * Tell the page of a tab how the site at url is to look. The reader has a look of its own.
 * @param t (Tab*)
 * @param url (Str)
 * @return (void)
 */
void boost_look(Tab* t, Str url) {
    const Boost* b = boost_of(boost_site(url));
    PageLook look  = {0};
    if (b)
        look = (PageLook){.text = b->text == 100 ? 0 : (f32)b->text / 100, .darken = b->dark};
    if (t->page)
        PG(page_set_look(tab_web_page(t), look));
}

/**
 * Give a tab the present look of a site if it shows a page of it.
 * @param t (Tab*) or NULL
 * @param site (Str)
 * @return (void)
 */
static void restyle(Tab* t, Str site) {
    if (!t || !t->page || t->failed || !str_eq(boost_site(str_c(t->url)), site))
        return;
    boost_look(t, str_c(t->url));
    PG(page_user_style_changed(tab_web_page(t)));
}

/**
 * Show a change of the look of a site in all windows, and save it.
 * @param site (Str)
 * @return (void)
 */
void boost_changed(Str site) {
    char* own = str_dupz(site);
    site      = str_c(own);
    Boost* b  = boost_of(site);
    if (b && boost_empty(b)) {
        map_del(&app.prof.set.boosts, site);
        boost_free(b);
    }
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            restyle(w->tabs.p[k], site);
        restyle(w->peek, site);
        win_dirty(w, DIRTY(L_BOOST));
    }
    profile_save_settings(&app.prof);
    free(own);
}

/**
 * Let a site look the way it wants to.
 * @param site (Str)
 * @return (void)
 */
void boost_forget(Str site) {
    Boost* b = boost_of(site);
    if (!b)
        return;
    char* own = str_dupz(site);
    map_del(&app.prof.set.boosts, site);
    boost_free(b);
    boost_changed(str_c(own));
    free(own);
}

/**
 * Remove an entry of the changes that can be taken back.
 * @param i (size_t)
 * @return (Boost*) the look that it held, now the caller's
 */
static Boost* undo_take(size_t i) {
    Boost* was = app.boost_undos.p[i].was;
    free(app.boost_undos.p[i].site);
    vec_remove(&app.boost_undos, i);
    return was;
}

/**
 * Forget the changes that could be taken back.
 * @return (void)
 */
void boost_undo_clear(void) {
    while (app.boost_undos.n)
        boost_free(undo_take(app.boost_undos.n - 1));
    vec_free(&app.boost_undos);
}

/**
 * Remember how a site looks now, before a change that boost_back is to take back.
 * @param site (Str)
 * @return (void)
 */
void boost_remember(Str site) {
    const Boost* b = boost_of(site);
    Boost* was     = xcalloc(1, sizeof *was);
    *was = b ? (Boost){.dark = b->dark, .font = b->font, .width = b->width, .text = b->text}
             : (Boost){.text = 100};
    for (size_t i = 0; b && i < b->hidden.n; i++)
        vec_push(&was->hidden, str_dupz(str_c(b->hidden.p[i])));
    if (app.boost_undos.n >= MAX_UNDO)
        boost_free(undo_take(0));
    vec_push(&app.boost_undos, (BoostUndo){str_dupz(site), was});
}

/**
 * Take back the last change of the look of a site that was remembered.
 * @param site (Str)
 * @return (void)
 */
void boost_back(Str site) {
    size_t i = app.boost_undos.n;
    while (i > 0 && !str_eq(str_c(app.boost_undos.p[i - 1].site), site))
        i--;
    if (!i)
        return;
    Boost *was = undo_take(i - 1), *b = boost_of(site);
    if (b)
        boost_free(b);
    map_set(&app.prof.set.boosts, site, was);
    boost_changed(site);
}

/**
 * Append what is changed on a site: "Dark page, text 120%, 2 hidden elements".
 * @param b (const Boost*)
 * @param out (Buf*)
 * @return (void)
 */
void boost_note(const Boost* b, Buf* out) {
    static const char* const fonts[FONT__N]   = {"", "sans font", "serif font", "mono font"};
    static const char* const widths[WIDTH__N] = {"", "wide", "medium width", "narrow"};
    const size_t from                         = out->n;
    if (b->dark)
        buf_puts(out, tr_text(S("dark page, ")));
    if (b->text != 100)
        buf_printf(out, tr("text %d%%, "), b->text);
    if (b->font)
        buf_printf(out, "%s, ", tr(fonts[b->font]));
    if (b->width)
        buf_printf(out, "%s, ", tr(widths[b->width]));
    if (b->hidden.n) {
        buf_printf(out, trn(b->hidden.n, "%zu hidden element", "%zu hidden elements"), b->hidden.n);
        buf_puts(out, S(", "));
    }
    if (out->n > from)
        out->n -= 2;
}

/**
 * Write what a line of the settings file says of a look, apart from hidden elements.
 * @param b (const Boost*)
 * @param out (char[32])
 * @return (void)
 */
void boost_line(const Boost* b, char out[32]) {
    snprintf(out, 32, "%d %d %d %d", b->dark, b->text, b->font, b->width);
}

/**
 * Take over a line of the settings file: "style", a site and its look, or "hide", a site and a
 * selector. Lines that make no sense are left out.
 * @param s (Settings*)
 * @param f (const Str[3])
 * @return (void)
 */
void boost_load(Settings* s, const Str f[3]) {
    const bool style = str_eq(f[0], S("style"));
    if (!style && !str_eq(f[0], S("hide")))
        return;
    int v[4] = {0, 100, 0, 0};
    char line[40];
    snprintf(line, sizeof line, STR_FMT, STR_ARG(f[2]));
    if (style && sscanf(line, "%9d %9d %9d %9d", &v[0], &v[1], &v[2], &v[3]) != 4)
        return;
    Boost* b = find_or_add(&s->boosts, f[1]);
    if (!b)
        return;
    if (!style) {
        boost_hide(b, f[2]);
        return;
    }
    b->dark  = v[0] != 0;
    b->text  = CLAMP(v[1], BOOST_TEXT_LOW, BOOST_TEXT_HIGH);
    b->font  = v[2] > 0 && v[2] < FONT__N ? (u8)v[2] : FONT_SITE;
    b->width = v[3] > 0 && v[3] < WIDTH__N ? (u8)v[3] : WIDTH_SITE;
}
