#include "danger.h"
#include "pages_priv.h"
#include "window_priv.h"
#include <time.h>

#define BACK "about:danger?back"
#define ON "about:danger?on"
#define RED LD(0xa81e17, 0x5a1410)
#define PALE RGBA(255, 255, 255, .82)
#define FAINT LD(0xf4f4f6, 0x27272a)

static const CRule red_rules[] = {
    R(SEL(TAG(body)), D(background_color, RED), D(color, RGB(0xffffff))),
    R(SEL(CLASS("warn")), D(max_width, PX(616)),
      D(padding_top, FN(max, PX(32), COMMA, DIM(12, vh)))),
    R(SEL(CLASS("warn"), CHILD, CLASS("glyph")), D(margin, PX(0), PX(0), PX(18), PX(-3))),
    R(SEL(CLASS("host")), D(font_weight, NUM(600)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("btn")), D(background_color, RGB(0xffffff)), D(color, RGB(0x8c1812))),
    R(SEL(CLASS("btn"), IS_(hover)), D(background_color, RGB(0xffe9e7))),
    R(SEL(CLASS("btn"), IS_(focus_visible), OR, CLASS("on"), IS_(focus_visible)),
      D(outline, PX(3), KW(solid), RGBA(255, 255, 255, .55)), D(outline_offset, PX(2))),
    R(SEL(CLASS("small")), D(font_size, PX(13)), D(color, PALE), D(margin, PX(0), PX(0), PX(8))),
    R(SEL(CLASS("on")), D(color, PALE), D(text_decoration, KW(underline)),
      D(text_underline_offset, PX(2)), D(border_radius, PX(3))),
    R(SEL(CLASS("on"), IS_(hover)), D(color, RGB(0xffffff))),
};

static const CRule alike_rules[] = {
    R(SEL(CLASS("warn")), D(max_width, PX(616)),
      D(padding_top, FN(max, PX(32), COMMA, DIM(12, vh)))),
    R(SEL(CLASS("warn"), CHILD, CLASS("glyph")), D(margin, PX(0), PX(0), PX(18), PX(-3)),
      D(color, LD(0xb25c00, 0xf0a030))),
    R(SEL(CLASS("names")), D(display, KW(grid)), D(grid_template_columns, KW(auto), FR(1)),
      D(gap, PX(4), PX(18)), D(align_items, KW(baseline)), D(margin, PX(20), PX(0)),
      D(padding, PX(16), PX(18)), D(border_radius, PX(10)), D(background_color, FAINT)),
    R(SEL(CLASS("names"), DESC, TAG(code)), D(font_size, PX(20)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("odd")), D(color, LD(0xb25c00, 0xf0a030)), D(text_decoration, KW(underline)),
      D(text_underline_offset, PX(4))),
    R(SEL(CLASS("small")), D(font_size, PX(13)), D(color, GREY), D(margin, PX(0), PX(0), PX(8))),
    R(SEL(CLASS("on")), D(text_decoration, KW(underline)), D(text_underline_offset, PX(2))),
    R(SEL(CLASS("on"), IS_(hover)), D(color, LD(0x1d1d1f, 0xf1f1f3))),
};

static const CRule notice_rules[] = {
    R(SEL(TAG(body)), D(background_color, LD(0xfbeceb, 0x3a1a18)), D(font_size, PX(13))),
    R(SEL(TAG(main)), D(display, KW(flex)), D(flex_direction, KW(column)),
      D(align_items, KW(center)), D(justify_content, KW(center)), D(min_height, DIM(100, vh)),
      D(padding, PX(8)), D(text_align, KW(center))),
    R(SEL(TAG(main), CHILD, CLASS("glyph")), D(color, LD(0xb3261e, 0xff8a80)),
      D(margin_bottom, PX(6))),
    R(SEL(TAG(p)), D(margin, PX(0))),
    R(SEL(TAG(a)), D(text_decoration, KW(underline)), D(text_underline_offset, PX(2))),
};

typedef struct Reason {
    Str kind, key, meant;
} Reason;

/**
 * Take apart what danger_guard said.
 * @param why (Str)
 * @return (Reason) parts of why
 */
static Reason reason_of(Str why) {
    Str part[3] = {0};
    for (int i = 0; i < 3; i++) {
        ptrdiff_t sp = i < 2 ? str_find_ch(why, ' ') : -1;
        part[i]      = str_sub(why, 0, sp < 0 ? why.n : (size_t)sp);
        why          = str_sub(why, part[i].n + 1, why.n);
    }
    return (Reason){part[0], part[1], part[2]};
}

/**
 * Begin the page of a warning.
 * @param o (Doc*) with its rules
 * @param title (const char*)
 * @return (Element*)
 */
static Element* begin(Doc* o, const char* title) {
    Element* m = page_head(o, str_c(title));
    el_set(m, A_class, S("warn"));
    glyph(m, IC_WARN, 44);
    say(m, T_h1, NULL, str_c(title));
    return m;
}

/**
 * Append the way back. The keyboard is on it, never on the way on.
 * @param b (Element*)
 * @param cls (const char*)
 * @param first (bool) it is what Return does
 * @return (void)
 */
static void way_back(Element* b, const char* cls, bool first) {
    Element* a = link_to(b, cls, S(BACK), S("Go Back"));
    if (first)
        el_set(a, A_autofocus, S(""));
}

/**
 * Append a host with the letters set off that are not of the Latin alphabet.
 * @param parent (Element*)
 * @param host (Str)
 * @return (void)
 */
static void put_letters(Element* parent, Str host) {
    const char *p = host.p, *end = host.p + host.n;
    while (p < end) {
        const char* from = p;
        bool odd         = (u8)*p >= 0x80;
        while (p < end && ((u8)*p >= 0x80) == odd)
            p++;
        Str run = str_n(from, (size_t)(p - from));
        if (odd)
            say(parent, T_span, "odd", run);
        else
            text(parent, run);
    }
}

/**
 * Fill the page about a name that looks like that of a well-known site.
 * @param o (Doc*)
 * @param host (Str) as people read it
 * @param r (Reason)
 * @return (void)
 */
static void page_alike(Doc* o, Str host, Reason r) {
    Buf b    = {0};
    o->more  = alike_rules;
    o->nmore = ARRAY_LEN(alike_rules);
    buf_printf(&b, tr("Did you mean " STR_FMT "?"), STR_ARG(r.meant));
    buf_putc(&b, 0);
    Element* m = begin(o, b.p);
    say(m, T_p, NULL,
        S("The name of this site is almost that of a well-known one. Such names are used to pass "
          "for the real site and to get at passwords."));
    Element* t = add(m, T_div, "names");
    say(t, T_span, "dim", S("This site"));
    put_letters(add(t, T_code, NULL), host);
    if (!str_eq(host, r.key) && str_starts(r.key, S("xn--"))) {
        say(t, T_span, "dim", S("In plain letters"));
        say(t, T_code, NULL, r.key);
    }
    say(t, T_span, "dim", S("Well known"));
    say(t, T_code, NULL, r.meant);
    Element* buttons = add(m, T_p, "buttons");
    b.n              = 0;
    buf_printf(&b, tr("Go to " STR_FMT), STR_ARG(r.meant));
    Element* go = link_to(buttons, "btn", S(""), buf_str(&b));
    b.n         = 0;
    buf_printf(&b, "https://" STR_FMT "/", STR_ARG(r.meant));
    el_set(go, A_href, buf_str(&b));
    el_set(go, A_autofocus, S(""));
    way_back(buttons, "btn alt", false);
    buf_free(&b);
    Element* p =
        say(m, T_p, "small",
            app.prof.incognito
                ? S("If you know this site, it is fine to go on. ")
                : S("If you know this site, it is fine to go on. You will not be asked again. "));
    link_to(p, "on", S(ON), S("Open this site"));
    say(m, T_p, "small", S("The browser noticed this by itself and asked nobody."));
}

typedef struct Danger {
    const char *kind, *title, *does, *brief;
} Danger;

/**
 * Return the texts about a kind of danger.
 * @param kind (Str)
 * @return (const Danger*)
 */
static const Danger* danger_of(Str kind) {
    static const Danger dangers[] = {
        {"phishing", "This address is known for stealing passwords",
         " is on a list of places that pose as a bank, a shop or a service you use, to get your "
         "password, card number or money.",
         "is known for stealing passwords"},
        {"malware", "This address is known to spread malware",
         " is on a list of places that hand out harmful programs. They can read, change or lock up "
         "what is on your computer.",
         "is known to spread malware"},
        {"threat", "This address is known to be dangerous",
         " is on a list of places that steal passwords, hand out harmful programs or cheat people "
         "out of money.",
         "is known to be dangerous"},
        {"lookalike", NULL, NULL, "looks like a well-known site and is not"},
        {"plain", NULL, NULL, "has no encryption"},
    };
    for (size_t i = 0; i < ARRAY_LEN(dangers); i++)
        if (str_eq(kind, str_c(dangers[i].kind)))
            return &dangers[i];
    return &dangers[2];
}

/**
 * Say in a few words what is wrong with an address.
 * @param why (Str) as danger_guard says it
 * @param out (Buf*)
 * @return (void)
 */
void danger_words(Str why, Buf* out) {
    Reason r = reason_of(why);
    idna_to_unicode(r.key, out);
    buf_printf(out, " %s", danger_of(r.kind)->brief);
}

/**
 * Fill the page that asks before one opens without encryption.
 * @param o (Doc*)
 * @param host (Str) as people read it
 * @param url (Str) that was asked for; it may only have led to that host
 * @return (void)
 */
static void page_plain(Doc* o, Str host, Str url) {
    o->more    = alike_rules;
    o->nmore   = ARRAY_LEN(alike_rules);
    Element* m = page_head(o, S("Open without encryption?"));
    el_set(m, A_class, S("warn"));
    glyph(m, IC_UNLOCK, 40);
    say(m, T_h1, NULL, S("Open without encryption?"));
    say(m, T_p, "dim", host);
    say(m, T_p, NULL,
        S("This address has no encryption. Whoever runs the network can read what the page shows "
          "and what you enter, and can change it on the way."));
    Element* b = add(m, T_p, "buttons");
    way_back(b, "btn", true);
    if (str_starts(url, S("http://")) && !block_on(url)) {
        Buf safe = {0};
        buf_printf(&safe, "https://" STR_FMT, STR_ARG(str_sub(url, 7, url.n)));
        link_to(b, "btn alt", buf_str(&safe), S("Try With Encryption"));
        buf_free(&safe);
    }
    link_to(b, "btn alt", S(ON), S("Open Anyway"));
    say(m, T_p, "sub",
        S("Then this site is not asked about again until you quit. In Settings you have chosen to "
          "open only encrypted connections."));
}

/**
 * Fill the page about an address that is on a list.
 * @param o (Doc*)
 * @param host (Str) as people read it
 * @param r (Reason)
 * @return (void)
 */
static void page_listed(Doc* o, Str host, Reason r) {
    const Danger* what = danger_of(r.kind);
    o->more            = red_rules;
    o->nmore           = ARRAY_LEN(red_rules);
    Element* m         = begin(o, what->title);
    Element* p         = say(m, T_p, NULL, str_find_ch(r.key, '/') < 0 ? S("") : S("A page at "));
    say(p, T_span, "host", host);
    text(p, str_c(what->does));
    say(m, T_p, NULL, S("The page was not opened."));
    way_back(add(m, T_p, "buttons"), "btn", true);
    p = say(m, T_p, "small", S("Lists can be wrong. If you are sure about this address, "));
    link_to(p, "on", S(ON), S("open it anyway"));
    text(p, S("."));
    say(m, T_p, "small",
        S("The list is on this computer. Nobody was told which address you wanted."));
}

/**
 * Build the page that warns of an address.
 * @param pg (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param why (Str) as danger_guard says it
 * @return (void)
 */
void danger_page(Page* pg, Document* d, Str url, Str why) {
    Doc o    = {.page = pg, .d = d};
    Reason r = reason_of(why);
    Buf host = {0};
    Str at = url_host_of(url), key = r.key;
    size_t end = str_starts(key, S("[")) ? (size_t)MAX(str_find_ch(key, ']'), 0) : 0;
    while (end < key.n && key.p[end] != '/' && key.p[end] != ':')
        end++;
    key.n = end;
    idna_to_unicode(str_ends(at, key) ? at : key, &host);
    if (str_eq(r.kind, S("plain")))
        page_plain(&o, buf_str(&host), url);
    else if (r.meant.n)
        page_alike(&o, buf_str(&host), r);
    else
        page_listed(&o, buf_str(&host), r);
    buf_free(&host);
}

/**
 * Build what a frame shows in place of a dangerous document. There is no way on in here: the page
 * around it could lay something else over the link. It opens the address in a tab, which warns.
 * @param pg (Page*) the frame
 * @param d (Document*)
 * @param url (Str)
 * @return (void)
 */
void danger_notice(Page* pg, Document* d, Str url) {
    Doc o      = {.page = pg, .d = d, .more = notice_rules, .nmore = ARRAY_LEN(notice_rules)};
    Element* m = page_head(&o, S("Blocked"));
    glyph(m, IC_WARN, 20);
    say(m, T_p, NULL, S("A dangerous page was blocked here."));
    Element* a = link_to(m, NULL, url, S("Learn more"));
    el_set(a, A_target, S("_blank"));
}

/**
 * Do what a link of the warning in a tab says.
 * @param t (Tab*) whose document is an error page
 * @param url (Str) of the link
 * @return (bool) false when it is an ordinary link
 */
bool danger_follow(Tab* t, Str url) {
    Page* p = tab_web_page(t);
    if (!t->danger || !t->failed || !p)
        return false;
    if (str_eq(url, S(BACK))) {
        if (!page_can_go(p, -1))
            page_navigate(p, S("about:newtab"));
        else
            page_go(p, -1);
        return true;
    }
    if (!str_eq(url, S(ON)))
        return false;
    Reason r = reason_of(str_c(t->danger));
    if (str_eq(r.kind, S("plain")))
        danger_go_on(str_c(t->danger), true);
    else if (r.meant.n)
        danger_trust(r.key, true);
    else
        danger_go_on(r.key, true);
    page_reload(p, false);
    return true;
}

/**
 * Take over what the user chose in the settings or the welcome.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void danger_action(Profile* p, const Query* q) {
    Str v;
    if ((v = query_get(q, "danger")).n) {
        p->set.danger = str_eq(v, S("1"));
        danger_switch(p->set.danger);
    }
    if ((v = query_get(q, "dangerlists")).n)
        p->set.danger_fresh = str_eq(v, S("1"));
    if ((v = query_get(q, "dangerupdate")).n)
        danger_update();
    if ((v = query_get(q, "encrypted")).n) {
        p->set.only_encrypted = str_eq(v, S("1"));
        danger_only_encrypted(p->set.only_encrypted);
    }
    if ((v = query_get(q, "distrust")).n)
        danger_trust(v, false);
    plat_wake();
}

/**
 * Append what is known about a list: its size and its age.
 * @param o (Doc*)
 * @param list (int)
 * @return (bool) whether it is there
 */
static bool list_row(Doc* o, int list) {
    const DangerSource* s = danger_source(list);
    f64 when;
    size_t n   = danger_size(list, &when);
    Buf facts  = {0};
    Element *r = add(o->main, T_div, "filter"), *what = say(r, T_span, "what", str_c(s->what));
    buf_puts(&facts, str_c(s->by));
    say(what, T_span, "sub", buf_str(&facts));
    facts.n = 0;
    if (n) {
        put_count(&facts, n);
        buf_puts(&facts, tr_text(S(" addresses \xC2\xB7 ")));
        put_updated(&facts, when);
    } else
        buf_puts(&facts, tr_text(S("Not fetched")));
    say(r, T_span, "sub", buf_str(&facts));
    buf_free(&facts);
    return n > 0;
}

/**
 * Append the choice to be asked before a page opens without encryption.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void encrypted_setting(Profile* p, Doc* o) {
    Element* s = setting(o, "Only encrypted connections");
    choice(s, "encrypted", 1, p->set.only_encrypted, "On");
    choice(s, "encrypted", 0, !p->set.only_encrypted, "Off");
    say(el_first_child(s->n.parent), T_span, "sub",
        S("Asks before a page opens without encryption. Your own network is left out."));
}

/**
 * Append the settings about dangerous sites.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void danger_settings(Profile* p, Doc* o) {
    el_set(say(o->main, T_h2, NULL, S("Dangerous sites")), A_id, S("danger"));
    Element* s = setting(o, "Phishing, malware and look-alike names");
    choice(s, "danger", 1, p->set.danger, "Warn");
    choice(s, "danger", 0, !p->set.danger, "Don\xE2\x80\x99t Warn");
    if (!p->set.danger)
        return;
    s = setting(o, "Keep the lists up to date");
    choice(s, "dangerlists", 1, p->set.danger_fresh, "On");
    choice(s, "dangerlists", 0, !p->set.danger_fresh, "Off");
    bool any = false, busy;
    for (int i = 0; i < DANGER_LISTS; i++)
        any |= list_row(o, i);
    Str trouble    = danger_state(&busy);
    Element* tools = add(o->main, T_div, "update");
    if (busy)
        say(tools, T_span, "wait", S("Updating\xE2\x80\xA6"));
    else {
        Element* go =
            act_link(tools, any ? "btn alt" : "btn", "settings", "dangerupdate", S("1"), S(""));
        text(go, any ? S("Update Now") : S("Fetch the Lists"));
        stay_at(go, "danger");
    }
    if (trouble.n && !busy)
        say(tools, T_span, "bad", trouble);
    say(o->main, T_p, "dim sub",
        S("Every address is looked up on this computer and sent to nobody. The lists are fetched "
          "whole, "
          "one every day from cdn.jsdelivr.net and one every week from phish.co.za, about 3 MB a "
          "day: only when this is on, or when you press the button. As with any download, those "
          "servers see your IP address, but not which sites you visit. Names that look like those "
          "of well-known sites are noticed without a list."));
    keys_rows(o, &p->set.trusted, "Look-alike names you trust", "trusted", "distrust");
}
