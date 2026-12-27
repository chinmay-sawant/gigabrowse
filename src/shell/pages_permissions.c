#include "pages_priv.h"
#include "os.h"
#include <stdio.h>
#include <time.h>

typedef struct Kind {
    const char *about, *ask;
} Kind;

static const Kind kinds[PERM__N] = {
    [PERM_LOCATION]   = {"Rounded to about a kilometer unless you say otherwise.", "Ask"},
    [PERM_NOTIFY]     = {"Asked only after you did something in the page.", "Ask"},
    [PERM_CAMERA]     = {"A red dot on the tab shows when it is in use.", "Ask"},
    [PERM_MICROPHONE] = {"A red dot on the tab shows when it is in use.", "Ask"},
    [PERM_CLIPBOARD]  = {"What you copied elsewhere. Pasting needs no permission.", "Ask"},
    [PERM_STORAGE]    = {"Data that stays until you delete it.", "Ask"},
    [PERM_POPUPS]     = {"Windows that open without a click.", "Block and Tell"},
    [PERM_SOUND]      = {"Playing sound at all.", NULL},
    [PERM_DOWNLOADS]  = {"More than one file without a click.", "Ask"},
    [PERM_SCREEN]     = {"Asked for each time, and you pick what is shown.", "Ask"},
    [PERM_DIRECT]     = {"For calls. The others see the address of your network.", "Ask"},
    [PERM_PUSH]       = {"At any time. For them a connection to " PUSH_NAME " stays open.", "Ask"},
    [PERM_DEVICES]    = {"Requests of a page of the internet to your router or printer.", "Ask"},
    [PERM_PROGRAMS]   = {"Requests of a page of the internet to what runs here.", "Ask"}};

/**
 * Return an origin without what is usual, "https://".
 * @param origin (Str)
 * @return (Str)
 */
static Str bare(Str origin) {
    return str_starts(origin, S("https://")) ? str_sub(origin, 8, origin.n) : origin;
}

/**
 * Append a link that sets a kind for a site, or the choice alone when it holds already.
 * @param seg (Element*)
 * @param jar (int) the sign-ins that it is for
 * @param origin (Str)
 * @param what (int) Permission
 * @param s (PermState)
 * @param now (PermState)
 * @param label (const char*)
 * @return (void)
 */
static void put_choice(Element* seg, int jar, Str origin, int what, PermState s, PermState now,
                       const char* label) {
    if (s == now) {
        say(seg, T_b, NULL, str_c(label));
        one_of(seg, true);
        return;
    }
    Buf v = {0}, keep = {0}, name = {0};
    buf_printf(&v, "%d %d %d " STR_FMT, what, (int)s, jar, STR_ARG(origin));
    if (!str_eq(origin, ALL_SITES)) {
        buf_puts(&keep, S("site="));
        url_percent_encode(origin, "component", &keep);
        buf_printf(&keep, "&with=%d", jar);
    }
    Element* a = act_link(seg, "act", "permissions", "set", buf_str(&v), buf_str(&keep));
    buf_printf(&name, "%s: %s", tr(permit_names[what]), tr(label));
    el_set(a, ATOM("aria-label"), buf_str(&name));
    text(a, str_c(label));
    one_of(seg, false);
    buf_free(&v);
    buf_free(&keep);
    buf_free(&name);
}

/**
 * Append a row for each kind with its choices for a site, or for all sites without an answer.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @param jar (int)
 * @param origin (Str) or ALL_SITES
 * @return (void)
 */
static void put_kinds(const Profile* p, Doc* o, int jar, Str origin) {
    bool all = str_eq(origin, ALL_SITES);
    for (int i = 0; i < PERM__N; i++) {
        if (i == PERM_PUSH && !push_service_url())
            continue;
        PermState now =
            all ? permit_default(p, (Permission)i) : permit_state(p, jar, origin, (Permission)i);
        Element* r = add(o->main, T_div, "set");
        say(say(r, T_span, "what", str_c(permit_names[i])), T_span, "sub", str_c(kinds[i].about));
        Element* seg = setting_choices(r, permit_names[i]);
        if (kinds[i].ask)
            put_choice(seg, jar, origin, i, PERM_ASK, now, kinds[i].ask);
        if (!all || !kinds[i].ask)
            put_choice(seg, jar, origin, i, PERM_ALLOW, now, "Allow");
        put_choice(seg, jar, origin, i, PERM_BLOCK, now, all ? "Block All" : "Block");
    }
}

/**
 * Append which spaces have sign-ins of their own.
 * @param jar (int) not 0
 * @param out (Buf*)
 * @return (void)
 */
static void put_spaces(int jar, Buf* out) {
    const size_t at = out->n;
    jar_names(jar, -1, out);
    if (out->n == at)
        buf_puts(out, tr_text(S("a favorite with its own sign-ins")));
}

/**
 * Append what an answer says and since when.
 * @param g (const Grant*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_answer(const Grant* g, Buf* out) {
    char day[40] = "";
    time_t when  = (time_t)(g->when / 1000);
    struct tm tm = {0};
    if (os_local_time(when, &tm))
        words_time(day, sizeof day, "%e %b %Y", &tm);
    buf_printf(out, "%s %s%s", tr(permit_names[g->what]),
               g->state == PERM_ALLOW ? tr("allowed") : tr("blocked"),
               g->exact ? tr(" with the exact position") : "");
    if (g->jar) {
        buf_puts(out, tr_text(S(", in ")));
        put_spaces(g->jar, out);
    }
    if (g->session)
        buf_puts(out, tr_text(S(", until the browser quits")));
    else if (g->when > 0)
        buf_printf(out, tr(", since %s"), day + (day[0] == ' '));
}

/**
 * Order answers for qsort: by site, then by kind.
 * @param a (const void*) const Grant* const*
 * @param b (const void*)
 * @return (int)
 */
static int by_site(const void* a, const void* b) {
    const Grant *x = *(const Grant* const*)a, *y = *(const Grant* const*)b;
    int d = str_cmp(url_host_of(str_c(x->origin)), url_host_of(str_c(y->origin)));
    d     = d ? d : strcmp(x->origin, y->origin);
    d     = d ? d : x->jar - y->jar;
    return d ? d : x->what - y->what;
}

/**
 * Append every answer that is remembered, with a button that takes it back.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @return (void)
 */
static void put_grants(const Profile* p, Doc* o) {
    VEC(const Grant*) v = {0};
    for (size_t i = 0; p->grants && i < p->grants->list.n; i++)
        if (strcmp(p->grants->list.p[i].origin, "*") != 0)
            vec_push(&v, &p->grants->list.p[i]);
    if (v.n)
        qsort(v.p, v.n, sizeof *v.p, by_site);
    el_set(say(o->main, T_h2, NULL, S("Answers you gave")), A_id, S("given"));
    for (size_t i = 0; i < v.n; i++) {
        const Grant* g = v.p[i];
        Element *r = add(o->main, T_div, "filter"), *what = add(r, T_span, "what");
        Buf b = {0}, url = {0};
        buf_puts(&url, S("about:permissions?site="));
        url_percent_encode(str_c(g->origin), "component", &url);
        buf_printf(&url, "&with=%d", g->jar);
        link_to(what, NULL, buf_str(&url), bare(str_c(g->origin)));
        put_answer(g, &b);
        say(what, T_span, "sub", buf_str(&b));
        b.n = 0;
        buf_printf(&b, "%d %d %d %s", g->what, PERM_ASK, g->jar, g->origin);
        Element* a = act_link(r, "act", "permissions", "set", buf_str(&b), S(""));
        text(a, S("Remove"));
        b.n = 0;
        buf_printf(&b, tr("Remove %s, %s"), tr(permit_names[g->what]), g->origin);
        el_set(a, ATOM("aria-label"), buf_str(&b));
        buf_free(&b);
        buf_free(&url);
    }
    if (!v.n)
        say(o->main, T_p, "dim", S("None so far. Sites ask when they need something."));
    else if (v.n > 1) {
        Element* a = act_link(add(o->main, T_div, "buttons"), "btn alt", "permissions", "none",
                              S("1"), S(""));
        text(a, S("Remove All"));
    }
    vec_free(&v);
}

/**
 * Cut a number off the front of a text.
 * @param s (Str*)
 * @return (int) -1 when there is none that ends with a space or the text
 */
static int cut_number(Str* s) {
    int v    = 0;
    size_t i = 0;
    for (; i < s->n && i < 9 && ch_digit(s->p[i]); i++)
        v = v * 10 + (s->p[i] - '0');
    const bool ok = i && (i == s->n || s->p[i] == ' ');
    *s            = str_sub(*s, MIN(i + 1, s->n), s->n);
    return ok ? v : -1;
}

/**
 * Take over a change that a link of the page asks for: "KIND STATE SIGN-INS ORIGIN".
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
static void act_on(Profile* p, const Query* q) {
    Str v = query_get(q, "set");
    if (query_get(q, "none").n)
        permit_forget_all(p);
    const int what = cut_number(&v), state = cut_number(&v), jar = cut_number(&v);
    if (what < 0 || what >= PERM__N || state < 0 || state > PERM_BLOCK || jar < 0 || !v.n)
        return;
    permit_set(p, v, &(Grant){.what = (u8)what, .state = (u8)state, .jar = jar});
}

/**
 * Build about:permissions, for one site when the address names it.
 * @param p (Profile*)
 * @param q (const Query*)
 * @param act (bool) the link was ours
 * @param o (Doc*)
 * @return (void)
 */
void page_permissions(Profile* p, const Query* q, bool act, Doc* o) {
    if (act)
        act_on(p, q);
    Buf b   = {0};
    Str one = permit_origin(query_get(q, "site"), &b);
    page_head(o, S("Permissions"));
    if (one.n) {
        Str with      = query_get(q, "with");
        const int jar = MAX(cut_number(&with), 0);
        Buf in        = {0};
        say(o->main, T_h1, NULL, bare(one));
        if (jar) {
            put_spaces(jar, &in);
            say(o->main, T_p, "dim", buf_str(&in));
        }
        buf_free(&in);
        put_kinds(p, o, jar, one);
        link_to(add(o->main, T_div, "buttons"), "btn alt", S("about:permissions"),
                S("Show All Sites"));
        buf_free(&b);
        return;
    }
    say(o->main, T_h1, NULL, S("Permissions"));
    put_grants(p, o);
    say(o->main, T_h2, NULL, S("For all other sites"));
    put_kinds(p, o, 0, ALL_SITES);
    buf_free(&b);
}
