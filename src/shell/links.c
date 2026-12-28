#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMPARED 4096
#define WAITING 100

typedef struct Arrived {
    char *url, *from;
} Arrived;

static VEC(Arrived) g_waiting;
static bool g_started, g_opening;
static LinkRules g_before;
static bool g_changed;

/**
 * Tell whether an address is one that sites have.
 * @param u (const Url*)
 * @return (bool)
 */
static bool of_web(const Url* u) {
    return str_eq(u->scheme, S("http")) || str_eq(u->scheme, S("https"));
}

/**
 * Return a host without the "www." before and dots after it, which make it no other site.
 * @param host (Str)
 * @return (Str)
 */
static Str plain_host(Str host) {
    while (str_ends(host, S(".")))
        host.n--;
    return str_starts(host, S("www.")) && str_find_ch(str_sub(host, 4, host.n), '.') >= 0
               ? str_sub(host, 4, host.n)
               : host;
}

/**
 * Append the pattern for a site, and for what its addresses begin with.
 * @param u (const Url*) of the web
 * @param path (Str) with the slash before it
 * @param query (Str) or empty
 * @param out (Buf*)
 * @return (void)
 */
static void put_site(const Url* u, Str path, Str query, Buf* out) {
    buf_puts(out, plain_host(u->host));
    if (u->port >= 0)
        buf_printf(out, ":%d", u->port);
    buf_puts(out, path);
    if (query.n) {
        buf_putc(out, '?');
        buf_puts(out, query);
    }
}

/**
 * Append the pattern for a text that is anywhere in an address, in the form it has there.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool) false when there is none, or too much
 */
static bool put_part(Str s, Buf* out) {
    s = str_trim(s);
    if (!s.n)
        return false;
    buf_putc(out, '*');
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] >= 0x80 || s.p[i] == ' ')
            buf_printf(out, "%%%02X", (u8)s.p[i]);
        else
            buf_putc(out, s.p[i]);
    return out->n <= LINK_PATTERN;
}

/**
 * Read a character that put_part has encoded: a space or one beyond ASCII.
 * @param s (Str) begins with it
 * @param out (Buf*) gets it
 * @return (size_t) how much of s it was, 0 when something else is there
 */
static size_t take_coded(Str s, Buf* out) {
    char z[4];
    int n = 0;
    for (int a, b; n < 4 && s.n >= 3 * (size_t)n + 3 && s.p[3 * n] == '%'; n++) {
        a = ch_hex((u8)s.p[3 * n + 1]);
        b = ch_hex((u8)s.p[3 * n + 2]);
        if (a < 0 || b < 0)
            break;
        z[n] = (char)(a << 4 | b);
    }
    if (!n)
        return 0;
    const char* end = z;
    u32 ch          = utf8_next(&end, z + n);
    if (ch != ' ' && (ch < 0x80 || ch == 0xFFFD || (ch >= 0xD800 && ch < 0xE000)))
        return 0;
    buf_puts(out, str_n(z, (size_t)(end - z)));
    return 3 * (size_t)(end - z);
}

/**
 * Append the text of a pattern for a part as it was typed.
 * @param pattern (Str) with its star
 * @param out (Buf*)
 * @return (void)
 */
void link_part_text(Str pattern, Buf* out) {
    for (size_t i = 1, n; i < pattern.n; i += MAX(n, 1)) {
        n = take_coded(str_sub(pattern, i, pattern.n), out);
        if (!n)
            buf_putc(out, pattern.p[i]);
    }
}

/**
 * Tell whether what was typed before the first slash is meant as a host.
 * @param s (Str)
 * @return (bool)
 */
static bool names_host(Str s) {
    return str_find_ch(s, '.') >= 0 || str_find_ch(s, ':') >= 0 || str_ieq(s, S("localhost"));
}

/**
 * Turn what the user typed into a pattern: a site, the start of an address, or a part of one.
 * @param typed (Str)
 * @param out (Buf*) empty
 * @return (bool) false when it is neither
 */
bool link_pattern(Str typed, Buf* out) {
    Str s = str_trim(typed);
    if (s.n > 2 * LINK_PATTERN)
        return false;
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] < ' ' || s.p[i] == 0x7f)
            return false;
    if (str_starts(s, S("*.")))
        s = str_sub(s, 2, s.n);
    if (str_starts(s, S("*")))
        return put_part(str_sub(s, 1, s.n), out);
    size_t head = 0;
    while (head < s.n && !strchr("/?#", s.p[head]))
        head++;
    bool scheme = str_find(s, S("://")) > 0;
    if (!scheme && !names_host(str_sub(s, 0, head)))
        return put_part(s, out);
    if (str_ends(s, S("/*")))
        s.n--;
    Buf full = {0};
    if (!scheme)
        buf_puts(&full, S("http://"));
    buf_puts(&full, s);
    Url u;
    bool ok = url_parse(buf_str(&full), NULL, &u);
    buf_free(&full);
    if (!ok)
        return false;
    ok = of_web(&u) && plain_host(u.host).n && u.host.n < LINK_PATTERN;
    if (ok)
        put_site(&u, u.path, u.query, out);
    url_free(&u);
    return ok && out->n <= LINK_PATTERN;
}

/**
 * Append the pattern for the site of a page; nothing when it has none.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void link_site(Str url, Buf* out) {
    Url u;
    if (!url_parse(url, NULL, &u))
        return;
    if (of_web(&u) && plain_host(u.host).n && u.host.n < LINK_PATTERN)
        put_site(&u, S("/"), S(""), out);
    url_free(&u);
}

/**
 * Append a pattern as people read it.
 * @param pattern (Str)
 * @param out (Buf*)
 * @return (void)
 */
void link_pattern_text(Str pattern, Buf* out) {
    if (!pattern.n)
        buf_puts(out, tr_text(S("Any address")));
    else if (pattern.p[0] == '*') {
        buf_puts(out, S("\xE2\x80\x9C"));
        link_part_text(pattern, out);
        buf_puts(out, S("\xE2\x80\x9D"));
    } else {
        ptrdiff_t slash = str_find_ch(pattern, '/');
        if (slash > 0 && !names_host(str_sub(pattern, 0, (size_t)slash)))
            buf_puts(out, S("http://"));
        buf_puts(out,
                 slash + 1 == (ptrdiff_t)pattern.n ? str_sub(pattern, 0, pattern.n - 1) : pattern);
    }
}

/**
 * Tell whether a text is anywhere in another one, without regard to case.
 * @param s (Str)
 * @param part (Str)
 * @return (bool)
 */
static bool has_part(Str s, Str part) {
    for (size_t i = 0; i + part.n <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + part.n), part))
            return true;
    return false;
}

/**
 * Tell whether an address is on a host or below it, and on its port if the pattern names one.
 * @param site (Str) "host" or "host:port"
 * @param u (const Url*) of the web
 * @return (bool)
 */
static bool on_site(Str site, const Url* u) {
    Str host        = plain_host(u->host);
    ptrdiff_t colon = str_ends(site, S("]")) ? -1 : str_find_ch(site, ':');
    if (site.n && site.p[0] == '[')
        colon = str_find(site, S("]:")) < 0 ? -1 : str_find(site, S("]:")) + 1;
    if (colon >= 0) {
        int port = u->port >= 0 ? u->port : str_eq(u->scheme, S("https")) ? 443 : 80;
        char z[8];
        snprintf(z, sizeof z, "%d", port);
        if (!str_eq(str_sub(site, (size_t)colon + 1, site.n), str_c(z)))
            return false;
        site = str_sub(site, 0, (size_t)colon);
    }
    return site.n && str_ends(host, site) &&
           (host.n == site.n || host.p[host.n - site.n - 1] == '.');
}

/**
 * Tell whether an address is one that a pattern is about.
 * @param pattern (Str) of link_pattern, or empty for all
 * @param u (const Url*)
 * @return (bool)
 */
bool link_matches(Str pattern, const Url* u) {
    if (!pattern.n)
        return true;
    if (!of_web(u))
        return false;
    Str after = u->path;
    if (u->has_query)
        after = str_n(u->path.p, (size_t)(u->query.p + u->query.n - u->path.p));
    after = str_sub(after, 0, COMPARED);
    if (pattern.p[0] == '*') {
        Str part = str_sub(pattern, 1, pattern.n);
        return has_part(u->host, part) || has_part(after, part) ||
               has_part(str_sub(u->fragment, 0, COMPARED), part);
    }
    ptrdiff_t slash = str_find_ch(pattern, '/');
    if (slash < 0 || !on_site(str_sub(pattern, 0, (size_t)slash), u))
        return false;
    Str path = str_sub(pattern, (size_t)slash, pattern.n);
    if (!str_ieq(str_sub(after, 0, path.n), path))
        return false;
    return path.p[path.n - 1] == '/' || str_find_ch(path, '?') >= 0 || after.n == path.n ||
           after.p[path.n] == '/' || after.p[path.n] == '?';
}

/**
 * Say where a link opens.
 * @param url (Str)
 * @param from (Str) identifier of the program it comes from, or empty
 * @return (LinkGoal)
 */
LinkGoal link_goal(Str url, Str from) {
    const Settings* set = &app.prof.set;
    LinkGoal to         = {set->links == LINK_QUICK ? LINK_QUICK : LINK_WINDOW, 0, -1};
    Buf plain           = {0};
    Url u;
    address_tidy(url, &plain);
    bool ok = url_parse(buf_str(&plain), NULL, &u);
    buf_free(&plain);
    if (!ok)
        return to;
    for (size_t i = 0; i < set->rules.n && to.rule < 0; i++) {
        const LinkRule* r = &set->rules.p[i];
        if ((*r->from && !str_ieq(str_c(r->from), from)) || !link_matches(str_c(r->what), &u))
            continue;
        to = (LinkGoal){r->place, CLAMP(r->space, 0, space_count() - 1), (int)i};
    }
    url_free(&u);
    return to;
}

/**
 * Append the name of a place where links open.
 * @param place (u8)
 * @param space (int)
 * @param out (Buf*)
 * @return (void)
 */
void link_goal_text(u8 place, int space, Buf* out) {
    static const char* const names[LINK__N] = {[LINK_WINDOW] = "Last Window",
                                               [LINK_QUICK]  = "Quick Window",
                                               [LINK_TAB]    = "Tab with the Site"};
    if (place == LINK_SPACE && space_count() < 2)
        place = LINK_WINDOW;
    if (place == LINK_SPACE)
        buf_puts(out, space_name(MIN(space, space_count() - 1)));
    else
        buf_puts(out, str_c(names[MIN(place, LINK__N - 1)]));
}

/**
 * Free the texts of a rule.
 * @param r (LinkRule*)
 * @return (void)
 */
static void rule_free(LinkRule* r) {
    free(r->what);
    free(r->from);
    free(r->program);
}

/**
 * Free a list of rules.
 * @param l (LinkRules*)
 * @return (void)
 */
void link_rules_free(LinkRules* l) {
    for (size_t i = 0; i < l->n; i++)
        rule_free(&l->p[i]);
    vec_free(l);
}

/**
 * Return a rule with texts of its own.
 * @param r (const LinkRule*)
 * @return (LinkRule)
 */
static LinkRule rule_copy(const LinkRule* r) {
    return (LinkRule){str_dupz(str_c(r->what)), str_dupz(str_c(r->from)),
                      str_dupz(str_c(r->program)), r->place, r->space};
}

/**
 * Keep the rules as they are, for Undo.
 * @return (LinkRules*) those in use
 */
static LinkRules* change(void) {
    LinkRules* l = &app.prof.set.rules;
    g_changed    = true;
    plat_wake();
    link_rules_free(&g_before);
    for (size_t i = 0; i < l->n; i++)
        vec_push(&g_before, rule_copy(&l->p[i]));
    return l;
}

/**
 * Add a rule before all others, or put it in the place of one.
 * @param i (int) the one it replaces, or -1
 * @param r (const LinkRule*) copied
 * @return (bool) false when it says nothing or there are too many
 */
bool link_rule_put(int i, const LinkRule* r) {
    if ((!*r->what && !*r->from) || r->place >= LINK__N)
        return false;
    LinkRules* l  = &app.prof.set.rules;
    bool replaces = i >= 0 && (size_t)i < l->n;
    if (!replaces && l->n >= LINK_RULES)
        return false;
    LinkRule made = rule_copy(r);
    change();
    if (replaces) {
        rule_free(&l->p[i]);
        l->p[i] = made;
    } else {
        i = 0;
        vec_insert(l, 0, made);
    }
    for (size_t k = l->n; k-- > 0;)
        if ((int)k != i && !strcmp(l->p[k].what, made.what) &&
            str_ieq(str_c(l->p[k].from), str_c(made.from))) {
            rule_free(&l->p[k]);
            vec_remove(l, k);
            i -= (int)k < i;
        }
    profile_save_settings(&app.prof);
    return true;
}

/**
 * Remove a rule.
 * @param i (int)
 * @return (void)
 */
void link_rule_remove(int i) {
    if (i < 0 || (size_t)i >= app.prof.set.rules.n)
        return;
    LinkRules* l = change();
    rule_free(&l->p[i]);
    vec_remove(l, (size_t)i);
    profile_save_settings(&app.prof);
}

/**
 * Move a rule up or down: the first that fits a link counts.
 * @param i (int)
 * @param by (int) 1 or -1
 * @return (void)
 */
void link_rule_move(int i, int by) {
    int n = (int)app.prof.set.rules.n, to = i + by;
    if (i < 0 || i >= n || to < 0 || to >= n)
        return;
    LinkRules* l = change();
    LinkRule r   = l->p[i];
    l->p[i]      = l->p[to];
    l->p[to]     = r;
    profile_save_settings(&app.prof);
}

/**
 * Take the last change of the rules back; a second time, make it again.
 * @return (void)
 */
void link_undo(void) {
    LinkRules now      = app.prof.set.rules;
    app.prof.set.rules = g_before;
    g_before           = now;
    g_changed          = true;
    profile_save_settings(&app.prof);
}

/**
 * Have the rules follow when a space is removed and its tabs go to another one.
 * @param i (int)
 * @param to (int)
 * @return (void)
 */
void link_space_gone(int i, int to) {
    LinkRules* both[] = {&app.prof.set.rules, &g_before};
    if (app.prof.incognito)
        return;
    g_changed = true;
    for (size_t k = 0; k < ARRAY_LEN(both); k++)
        for (size_t j = 0; j < both[k]->n; j++) {
            int* at = &both[k]->p[j].space;
            *at     = *at == i ? to : *at > i ? *at - 1 : *at;
        }
}

static const char* const place_words[LINK__N] = {
    [LINK_WINDOW] = "window", [LINK_QUICK] = "quick", [LINK_SPACE] = "space", [LINK_TAB] = "tab"};

/**
 * Append what a rule does as the settings file has it: place, number of the space, program.
 * @param r (const LinkRule*)
 * @param out (Buf*)
 * @return (void)
 */
void link_line(const LinkRule* r, Buf* out) {
    buf_printf(out, "%s %d", place_words[r->place], r->space);
    if (*r->from)
        buf_printf(out, " %s %s", r->from, r->program);
}

/**
 * Take over a line of the settings file about links.
 * @param s (Settings*)
 * @param f (const Str[3]) "link", the pattern, and what link_line wrote
 * @return (void)
 */
void link_load(Settings* s, const Str f[3]) {
    if (!str_eq(f[0], S("link")) || s->rules.n >= LINK_RULES)
        return;
    Str part[3] = {0}, rest = f[2];
    for (int i = 0; i < 3; i++) {
        ptrdiff_t sp = str_find_ch(rest, ' ');
        size_t end   = sp < 0 ? rest.n : (size_t)sp;
        part[i]      = str_sub(rest, 0, end);
        rest         = str_sub(rest, end + 1, rest.n);
    }
    int place = LINK__N;
    for (int i = 0; i < LINK__N; i++)
        if (str_eq(part[0], str_c(place_words[i])))
            place = i;
    Buf what = {0}, full = {0};
    if (f[1].n && f[1].p[0] != '*')
        buf_puts(&full, S("http://"));
    buf_puts(&full, f[1]);
    if (place < LINK__N && (f[1].n ? link_pattern(buf_str(&full), &what) : part[2].n > 0)) {
        int space = part[1].n == 1 && ch_digit(part[1].p[0]) ? part[1].p[0] - '0' : 0;
        vec_push(&s->rules, (LinkRule){str_dupz(buf_str(&what)), str_dupz(part[2]),
                                       str_dupz(str_cut(rest, 100)), (u8)place, space});
    }
    buf_free(&full);
    buf_free(&what);
}

/**
 * Find the rule that is about just the site of an address, wherever its links come from.
 * @param url (Str)
 * @return (int) its index, or -1
 */
int link_site_rule(Str url) {
    int at   = -1;
    Buf what = {0};
    link_site(url, &what);
    for (size_t i = app.prof.set.rules.n; what.n && i-- > 0;) {
        const LinkRule* r = &app.prof.set.rules.p[i];
        if (!*r->from && str_eq(str_c(r->what), buf_str(&what)))
            at = (int)i;
    }
    buf_free(&what);
    return at;
}

/**
 * Tell whether there is a rule by which links to just this site open in a space.
 * @param url (Str)
 * @param space (int)
 * @return (bool)
 */
bool link_opens_in(Str url, int space) {
    int i             = link_site_rule(url);
    const LinkRule* r = i < 0 ? NULL : &app.prof.set.rules.p[i];
    return r && r->place == LINK_SPACE && r->space == space;
}

/**
 * Say what became of the links to a site, with Undo.
 * @param w (Win*)
 * @param url (Str)
 * @return (void)
 */
static void say_site(Win* w, Str url) {
    LinkGoal to = link_goal(url, S(""));
    if (space_count() < 2 && to.place == LINK_SPACE)
        to.place = LINK_WINDOW;
    Buf b = {0}, what = {0};
    link_site(url, &what);
    buf_puts(&b, tr_text(S("Links to ")));
    Buf site = {0};
    link_pattern_text(buf_str(&what), &site);
    buf_puts(&b, str_cut(buf_str(&site), 40));
    buf_puts(&b, to.place == LINK_SPACE ? tr_text(S(" open in ")) : tr_text(S(" open in the ")));
    if (to.place == LINK_TAB)
        buf_puts(&b, tr_text(S("tab that shows it")));
    else if (to.place == LINK_SPACE)
        link_goal_text(to.place, to.space, &b);
    else
        buf_puts(&b,
                 to.place == LINK_QUICK ? tr_text(S("quick window")) : tr_text(S("last window")));
    buf_putc(&b, 0);
    win_toast(w, b.p, UNDO_LINKS);
    buf_free(&b);
    buf_free(&what);
    buf_free(&site);
}

/**
 * Have links to a site open in a place from now on, and say so.
 * @param w (Win*)
 * @param url (Str) of a page of the site
 * @param place (u8)
 * @param space (int)
 * @return (void)
 */
void link_site_place(Win* w, Str url, u8 place, int space) {
    Buf what = {0};
    link_site(url, &what);
    buf_putc(&what, 0);
    LinkRule r = {what.p, "", "", place, space};
    if (what.n > 1 && link_rule_put(link_site_rule(url), &r))
        say_site(w, url);
    else if (what.n > 1)
        win_toast(w, "There is no room for more rules", 0);
    buf_free(&what);
}

/**
 * Have links to a site open where others do, and say so.
 * @param w (Win*)
 * @param url (Str)
 * @return (void)
 */
void link_site_usual(Win* w, Str url) {
    int i = link_site_rule(url);
    if (i < 0)
        return;
    link_rule_remove(i);
    say_site(w, url);
}

/**
 * Let the user choose where links to a site open.
 * @param w (Win*)
 * @param url (Str)
 * @param x (f32) of the menu
 * @param y (f32)
 * @return (void)
 */
void link_site_menu(Win* w, Str url, f32 x, f32 y) {
    enum { USUAL = 1, LAST, QUICK, TAB, RULES, SPACE_0 = 10 };

    int i             = link_site_rule(url);
    const LinkRule* r = i < 0 ? NULL : &app.prof.set.rules.p[i];
    char* kept        = str_dupz(url);
    char names[SPACE_MAX][48];
    MenuItem it[SPACE_MAX + 8] = {{"Usual Place", USUAL, false, !r}, {0}};
    int n                      = 2;
    for (int k = 0; k < space_count() && space_count() > 1; k++) {
        snprintf(names[k], sizeof names[k], STR_FMT, STR_ARG(space_name(k)));
        it[n++] =
            (MenuItem){names[k], SPACE_0 + k, false, r && r->place == LINK_SPACE && r->space == k};
    }
    if (n > 2)
        it[n++] = (MenuItem){0};
    bool last = r && (r->place == LINK_WINDOW || (r->place == LINK_SPACE && space_count() < 2));
    it[n++]   = (MenuItem){"Last Window", LAST, false, last};
    it[n++]   = (MenuItem){"Quick Window", QUICK, false, r && r->place == LINK_QUICK};
    it[n++]   = (MenuItem){"Tab with This Site", TAB, false, r && r->place == LINK_TAB};
    it[n++]   = (MenuItem){0};
    it[n++]   = (MenuItem){"All Rules\xE2\x80\xA6", RULES, false, false};
    int pick  = plat_menu(w, x, y, it, n);
    if (pick == USUAL)
        link_site_usual(w, str_c(kept));
    else if (pick == LAST || pick == QUICK || pick == TAB)
        link_site_place(w, str_c(kept),
                        pick == LAST    ? LINK_WINDOW
                        : pick == QUICK ? LINK_QUICK
                                        : LINK_TAB,
                        0);
    else if (pick == RULES)
        win_command(w, CMD_LINKS);
    else if (pick >= SPACE_0)
        link_site_place(w, str_c(kept), LINK_SPACE, pick - SPACE_0);
    free(kept);
}

/**
 * Note that the page about links has made the last change itself and shows it; what other copies
 * of it link to is no longer valid.
 * @return (void)
 */
void links_shown(void) { g_changed = false; }

/**
 * Load the open pages about links again after a change from outside: what they link to are the
 * numbers of rules.
 * @return (void)
 */
static void refresh_pages(void) {
    if (!g_changed || app.in_page)
        return;
    g_changed = false;
    EACH_TAB(t) {
        if (t->page && !t->pending && str_eq(str_c(t->url), S("about:links")))
            PG(page_reload(t->page, false));
    }
}

/**
 * Find the tab that shows an address, or else the one used last of those that a rule is about.
 * @param url (Str)
 * @param rule (int)
 * @return (Tab*) or NULL
 */
static Tab* tab_with(Str url, int rule) {
    Buf site  = {0};
    Tab* best = NULL;
    if (rule >= 0 && (size_t)rule < app.prof.set.rules.n)
        buf_puts(&site, str_c(app.prof.set.rules.p[rule].what));
    if (!site.n || site.p[0] == '*') {
        site.n = 0;
        link_site(url, &site);
    }
    for (size_t i = 0; site.n && i < app.wins.n; i++)
        for (size_t k = 0; !app.wins.p[i]->quick && k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            Url u;
            if (t->away || tab_shut(t) || !url_parse(str_c(t->url), NULL, &u))
                continue;
            bool same = best && str_eq(str_c(best->url), url), now = str_eq(u.href, url);
            if (link_matches(buf_str(&site), &u) &&
                (!best || (now && !same) || (now == same && t->seen > best->seen)))
                best = t;
            url_free(&u);
        }
    buf_free(&site);
    return best;
}

/**
 * Show a link in the tab that has its site; the page there may refuse to go.
 * @param url (Str)
 * @param rule (int)
 * @return (bool) false when there is no such tab
 */
static bool open_in_tab(Str url, int rule) {
    Tab* t = tab_with(url, rule);
    if (!t)
        return false;
    Win* w = t->win;
    plat_window_raise(w);
    win_select(w, tabs_find(w, t));
    if (win_base(w) != t || str_eq(str_c(t->url), url))
        return true;
    bool typed = t->page && page_typed(tab_web_page(t));
    if (typed || !tab_may_leave(t) || t->win != w) {
        if (w->closing)
            return false;
        win_open(w, url, true, w->active + 1);
        return true;
    }
    win_navigate(w, url);
    t->typed = false;
    return true;
}

/**
 * Open a link in a new tab of a space.
 * @param w (Win*) an ordinary one
 * @param url (Str)
 * @param space (int)
 * @return (void)
 */
static void open_in_space(Win* w, Str url, int space) {
    if (space_shut(space))
        space = MAX(0, locks_elsewhere(space));
    if (!space_shut(space))
        locks_uncover(w);
    if (w->space != space)
        w->tab_scroll = 0;
    w->space = space;
    win_open(w, url, true, -1);
    if (win_base(w) && !win_base(w)->fav)
        w->space = win_base(w)->space;
    plat_backdrop(w);
}

/**
 * Return the start page that a window shows alone and untouched.
 * @param w (const Win*)
 * @return (const Tab*) or NULL
 */
static const Tab* lone_start(const Win* w) {
    const Tab* t = w->tabs.n == 1 ? w->tabs.p[0] : NULL;
    return t && !t->pinned && !t->fav && !t->addr_dirty && !t->addr.text.n && !tab_shut(t) &&
                   pages_is_new_tab(tab_url(t)) && !(t->page && page_can_go(t->page, -1))
               ? t
               : NULL;
}

/**
 * Open a link where the rules say.
 * @param url (Str)
 * @param from (Str)
 * @return (void)
 */
static void open_link(Str url, Str from) {
    LinkGoal to = link_goal(url, from);
    if (to.place == LINK_QUICK && quick_count() < QUICK_WINDOWS) {
        quick_open(url);
        return;
    }
    if (to.place == LINK_TAB && open_in_tab(url, to.rule))
        return;
    Win* w = win_main();
    if (!w)
        w = win_new(NULL, false);
    else if (w != app_front() || app_ahead() != app_now)
        plat_window_raise(w);
    const Tab* start = lone_start(w);
    open_in_space(w, url, to.place == LINK_SPACE ? to.space : w->space);
    if (start && w->tabs.n > 1 && w->tabs.p[0] == start)
        win_drop_tab(w, 0);
}

/**
 * Tell whether other programs may have an address opened: pages of the web and files, never pages
 * of the browser, script or data.
 * @param url (Str)
 * @param out (Buf*) the address as the parser writes it
 * @return (bool)
 */
bool link_allowed(Str url, Buf* out) {
    Url u;
    if (url.n > LINK_LONGEST || !url_parse(url, NULL, &u))
        return false;
    bool ok = of_web(&u) || str_eq(u.scheme, S("file"));
    if (ok)
        buf_puts(out, u.href);
    url_free(&u);
    return ok;
}

/**
 * Take a link that another program sent.
 * @param url (Str)
 * @param from (Str) identifier of that program; empty when it is not known
 * @return (void)
 */
void link_arrived(Str url, Str from) {
    Buf b = {0};
    if (g_waiting.n < WAITING && link_allowed(url, &b))
        vec_push(&g_waiting, (Arrived){str_dupz(buf_str(&b)), str_dupz(str_cut(from, 200))});
    buf_free(&b);
    links_pump();
    if (g_waiting.n)
        plat_wake();
}

/**
 * Open the links that wait, unless the browser is still starting or a page is on the stack.
 * @return (void)
 */
void links_pump(void) {
    KEEP_APP;
    app_enter(app_home());
    refresh_pages();
    if (!g_started || g_opening)
        return;
    g_opening = true;
    while (g_waiting.n && !app.in_page && !app.quitting && !print_nested()) {
        Arrived a = g_waiting.p[0];
        vec_remove(&g_waiting, 0);
        open_link(str_c(a.url), str_c(a.from));
        free(a.url);
        free(a.from);
    }
    g_opening = false;
}

/**
 * Open links from now on: the windows of the last session are there.
 * @return (void)
 */
void links_start(void) {
    g_started = true;
    links_pump();
}

/**
 * Forget the links that wait and what Undo would bring back.
 * @return (void)
 */
void links_free(void) {
    for (size_t i = 0; i < g_waiting.n; i++) {
        free(g_waiting.p[i].url);
        free(g_waiting.p[i].from);
    }
    vec_free(&g_waiting);
    link_rules_free(&g_before);
    g_started = false;
}
