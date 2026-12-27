#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/window_priv.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/pages_priv.h"
#include "../../src/shell/access.h"
#include "../scratch.h"
#include "../test.h"

/**
 * Build one of our pages and return its markup in out.
 * @param p (Profile*)
 * @param url (const char*)
 * @param out (Buf*)
 * @return (Str)
 */
static Str markup(Profile* p, const char* url, Buf* out) {
    Document* d = doc_new(true);
    out->n      = 0;
    if (pages_build(p, NULL, d, str_c(url)))
        html_serialize(&d->n, false, out);
    doc_free(d);
    return buf_str(out);
}

/**
 * Tell whether a text contains another.
 * @param h (Str)
 * @param n (const char*)
 * @return (bool)
 */
static bool has(Str h, const char* n) { return str_find(h, str_c(n)) >= 0; }

/**
 * Follow the first link of a page whose address contains a text, as a click does.
 * @param p (Profile*)
 * @param page (const char*) address of the page
 * @param what (const char*)
 * @return (bool) false when there is no such link
 */
static bool follow(Profile* p, const char* page, const char* what) {
    Buf b = {0}, u = {0};
    Str s       = markup(p, page, &b);
    ptrdiff_t i = str_find(s, str_c(what));
    if (i > 0) {
        size_t from = (size_t)i, to = (size_t)i;
        while (from && s.p[from - 1] != '"')
            from--;
        while (to < s.n && s.p[to] != '"')
            to++;
        for (; from < to; from++)
            if (str_starts(str_sub(s, from, to), S("&amp;"))) {
                buf_putc(&u, '&');
                from += 4;
            } else
                buf_putc(&u, s.p[from]);
        buf_putc(&u, 0);
        markup(p, u.p, &b);
    }
    buf_free(&b);
    buf_free(&u);
    return i > 0;
}

/**
 * Tell whether the start page lists exactly these sites; a pinned one is written with a "*".
 * @param p (const Profile*)
 * @param want (const char*) hosts with a space after each
 * @return (bool)
 */
static bool sites(const Profile* p, const char* want) {
    StartSites l = {0};
    Buf b        = {0};
    start_sites(p, &l);
    for (size_t i = 0; i < l.n; i++) {
        buf_puts(&b, l.p[i].pinned ? S("*") : S(""));
        buf_puts(&b, url_host_of(str_c(l.p[i].url)));
        buf_putc(&b, ' ');
    }
    bool ok = str_eq(buf_str(&b), str_c(want));
    if (!ok)
        printf("sites: %.*s\n", (int)b.n, b.p);
    buf_free(&b);
    start_sites_free(&l);
    return ok;
}

/**
 * Visit an address a number of times.
 * @param p (Profile*)
 * @param url (const char*)
 * @param n (int)
 * @return (void)
 */
static void visit(Profile* p, const char* url, int n) {
    for (int i = 0; i < n; i++)
        profile_visit(p, str_c(url), S("T"), false);
}

/**
 * Check which sites are listed, and that they can be pinned, moved, removed and brought back.
 * @param w (Win*)
 * @return (void)
 */
static void listing(Win* w) {
    Profile* p = &app.prof;
    Buf b      = {0};
    CHECK(sites(p, ""));
    CHECK(has(markup(p, "about:newtab", &b), "about:import") && !has(buf_str(&b), "id=\"tile0\""));
    visit(p, "https://a.example/x", 3);
    visit(p, "https://a.example/y", 3);
    visit(p, "https://b.example/", 5);
    visit(p, "https://c.example/deep/page?q=1", 4);
    visit(p, "https://d.example/", 1);
    CHECK(sites(p, "a.example b.example c.example d.example "));
    CHECK(has(markup(p, "about:newtab", &b), "href=\"https://c.example/\""));
    start_pin(p, S("https://c.example/"), true);
    visit(p, "https://d.example/", 30);
    CHECK(sites(p, "d.example a.example *c.example b.example "));
    start_move(p, S("https://b.example/"), 0);
    CHECK(sites(p, "*b.example d.example a.example *c.example "));
    start_move(p, S("https://b.example/"), 99);
    start_move(p, S("https://b.example/"), -1);
    start_move(p, S("https://else.example/"), 1);
    start_pin(p, S(""), true);
    start_remove(p, S(""));
    CHECK(p->set.pins.n == 2 && !p->set.unlisted.n);
    start_remove(p, S("https://else.example/"));
    CHECK(p->set.pins.n == 2 && p->set.unlisted.n == 1);
    start_undo();
    CHECK(p->set.pins.n == 2 && !p->set.unlisted.n);
    start_remove(p, S("http://www.b.example/"));
    CHECK(p->set.pins.n == 1 && map_has(&p->set.unlisted, S("b.example")) &&
          w->toast.undo == UNDO_START);
    visit(p, "https://b.example/", 50);
    CHECK(!has(markup(p, "about:newtab", &b), "b.example"));
    toast_undo(w);
    start_undo();
    CHECK(p->set.pins.n == 2 && !p->set.unlisted.n);
    CHECK(p->set.pins.p[0].slot + p->set.pins.p[1].slot == 3);
    StartSites l = {0};
    start_sites(p, &l);
    CHECK(l.n == 4 && l.p[0].pinned && has(str_c(l.p[0].url), "b.example"));
    start_sites_free(&l);
    buf_free(&b);
}

/**
 * Check the links of the tiles: they need the nonce, once, and take odd values.
 * @return (void)
 */
static void tile_links(void) {
    Profile* p = &app.prof;
    Buf b      = {0};
    markup(p, "about:newtab?t=00000000000000000000000000000000&remove=https://a.example/", &b);
    markup(p, "about:newtab?remove=https://a.example/", &b);
    CHECK(!p->set.unlisted.n);
    CHECK(follow(p, "about:newtab", "&amp;unpin="));
    CHECK(p->set.pins.n == 1);
    CHECK(follow(p, "about:newtab", "&amp;remove="));
    CHECK(p->set.unlisted.n == 1);
    CHECK(follow(p, "about:settings", "relist="));
    CHECK(!p->set.unlisted.n && !has(markup(p, "about:settings", &b), "relist="));
    CHECK(!has(markup(p, "about:newtab", &b), "id=\"clock\""));
    CHECK(follow(p, "about:settings", "&amp;clock=1") && p->set.clock);
    CHECK(has(markup(p, "about:newtab", &b), "id=\"clock\""));
    f64 now = now_ms(), next = start_pump(now);
    CHECK(next > now && next <= now + 60100);
    for (int i = 0; i < 40; i++) {
        char u[60];
        snprintf(u, sizeof u, "https://s%d.example/<b>\"", i);
        visit(p, u, 60);
    }
    Str s = markup(p, "about:newtab", &b);
    CHECK(has(s, "id=\"tile11\"") && !has(s, "id=\"tile12\"") && !has(s, "<b>"));
    buf_free(&b);
}

/**
 * Check that the answers of the welcome are kept and that every step can be skipped.
 * @param w (Win*)
 * @return (void)
 */
static void welcome(Win* w) {
    Profile* p                       = &app.prof;
    Buf b                            = {0};
    static const char* const steps[] = {"about:welcome", "about:welcome?step=2",
                                        "about:welcome?step=3", "about:welcome?step=4",
                                        "about:welcome?step=5"};
    for (size_t i = 0; i < ARRAY_LEN(steps); i++) {
        Str s = markup(p, steps[i], &b);
        CHECK(has(s, "href=\"about:newtab\"") && has(s, "autofocus") && !has(s, "<script"));
    }
    CHECK(has(buf_str(&b), "<kbd>") && has(buf_str(&b), "&amp;try="));
    CHECK(has(markup(p, steps[1], &b), "about:import"));
    char keys[24];
    snprintf(keys, sizeof keys, "&amp;try=%d", CMD_BAR);
    win_focus(w, FOCUS_PAGE);
    markup(p, "about:welcome?t=00000000000000000000000000000000&step=5&try=7", &b);
    welcome_pump();
    CHECK(w->focus != FOCUS_ADDR);
    CHECK(follow(p, steps[4], keys));
    win_tab(w)->loading = false;
    welcome_pump();
    CHECK(w->focus == FOCUS_ADDR);
    win_focus(w, FOCUS_PAGE);
    static const char* const odd[] = {"about:welcome?step=", "about:welcome?step=-7",
                                      "about:welcome?step=99999999999999999999",
                                      "about:welcome?step=x&step=3&a&b&c&d&e"};
    for (size_t i = 0; i < ARRAY_LEN(odd); i++)
        CHECK(has(markup(p, odd[i], &b), "</html>"));
    CHECK(p->set.sidebar && follow(p, steps[0], "&amp;side=0") && !p->set.sidebar);
    CHECK(follow(p, steps[0], "&amp;side=1") && p->set.sidebar);
    CHECK(follow(p, steps[0], "&amp;theme=2") && p->set.theme == THEME_DARK);
    CHECK(follow(p, steps[0], "&amp;theme=0") && p->set.theme == THEME_AUTO);
    CHECK(follow(p, steps[2], "&amp;search=1") && p->set.engine == 1);
    CHECK(follow(p, steps[2], "&amp;block=0") && !p->set.block);
    CHECK(follow(p, steps[2], "&amp;block=1") && p->set.block);
    win_command(w, CMD_WELCOME);
    CHECK(str_eq(tab_url(win_tab(w)), S("about:welcome")));
    buf_free(&b);
}

/**
 * Return the tip for what is at the middle of a rectangle.
 * @param w (Win*)
 * @param r (Rect)
 * @param b (Buf*)
 * @return (Str)
 */
static Str tip_at(Win* w, Rect r, Buf* b) {
    b->n     = 0;
    w->hover = chrome_hit(w, r.x + r.w / 2, r.y + r.h / 2);
    return str_c(chrome_tip(w, b));
}

/**
 * Check the low rows of the sidebar, that the active tab stays in view, and the hints.
 * @param w (Win*)
 * @return (void)
 */
static void density(Win* w) {
    Buf b = {0};
    for (int i = 0; i < 40; i++)
        win_open(w, S("https://t.example/"), false, -1);
    chrome_layout(w);
    chrome_settle(w);
    f32 step = w->tabs.p[2]->ty - w->tabs.p[1]->ty;
    CHECK(step == SIDE_STEP && !app.prof.set.compact);
    win_command(w, CMD_COMPACT);
    chrome_layout(w);
    chrome_settle(w);
    CHECK(app.prof.set.compact && w->tabs.p[2]->ty - w->tabs.p[1]->ty < step);
    bool ck = false;
    CHECK(win_command_enabled(w, CMD_COMPACT, &ck) && ck);
    for (int pass = 0; pass < 2; pass++) {
        win_select(w, 30);
        win_resize(w, 1200, pass ? 420 : 900, 2);
        const Tab* t = w->tabs.p[30];
        CHECK(t->ty - FADE >= w->g.list.y &&
              t->ty + SIDE_ROW + FADE <= w->g.list.y + w->g.list.h + 1);
    }
    win_resize(w, 1200, 900, 2);
    CHECK(has(tip_at(w, w->g.back, &b), os_brand.meta_keys ? "⌘[" : "Alt+Left"));
    CHECK(has(tip_at(w, w->g.reload, &b), os_brand.meta_keys ? "⌘." : "Esc"));
    CHECK(!tip_at(w, w->g.new_tab, &b).n);
    win_command(w, CMD_SIDEBAR_MODE);
    CHECK(!win_command_enabled(w, CMD_COMPACT, &ck));
    CHECK(has(tip_at(w, w->g.new_tab, &b), os_brand.meta_keys ? "⌘T" : "Ctrl+T"));
    win_select(w, 0);
    chrome_layout(w);
    chrome_settle(w);
    CHECK(has(tip_at(w, (Rect){w->g.tabs_x + 8, 10, 4, 4}, &b),
              os_brand.meta_keys ? "⌘1" : "Ctrl+1"));
    win_command(w, CMD_SIDEBAR_MODE);
    CHECK(follow(&app.prof, "about:settings", "&amp;compact=0") && !app.prof.set.compact);
    buf_free(&b);
}

/**
 * Check the start page and low rows beside folders, the keyboard and the lists of pages.
 * @param w (Win*)
 * @return (void)
 */
static void together(Win* w) {
    Profile* p = &app.prof;
    win_open(w, S("about:newtab"), true, -1);
    Tab* t = win_tab(w);
    CHECK(pages_is_new_tab(tab_url(t)));
    for (LibraryKind k = 0; k < LIB__N; k++) {
        t->stale = false;
        pages_touch(k);
        pages_refresh();
        CHECK(t->stale == (k < LIB_DOWNLOADS || k == LIB_KEYS));
    }
    start_remove(p, S("https://a.example/"));
    CHECK(w->toast.undo == UNDO_START);
    size_t n = w->tabs.n;
    access_close(w, 1);
    CHECK(w->tabs.n == n - 1 && w->toast.undo == 1);
    toast_undo(w);
    CHECK(w->tabs.n == n && p->set.unlisted.n == 1);
    start_undo();
    CHECK(!p->set.unlisted.n);
    p->set.compact = true;
    win_resize(w, 1200, 420, 2);
    folder_new(w, w->tabs.p[1]);
    win_focus(w, FOCUS_PAGE);
    chrome_layout(w);
    chrome_settle(w);
    folders_settle(w);
    Rect f = folder_rect(w, 0);
    CHECK(w->tabs.p[0]->folder && f.h == SIDE_ROW && w->tabs.p[0]->ty - f.y == SIDE_STEP);
    w->hover  = (HitId){H_FOLDER, 0};
    w->tip_on = true;
    chrome_layout(w);
    CHECK(w->g.tip.x > w->g.side.w && fabsf(w->g.tip.y + 12 - f.y - f.h / 2) < 1);
    w->tip_on      = false;
    p->set.compact = false;
}

/**
 * Check that sites removed one after the other come back with one Undo, each to its place.
 * @param w (Win*)
 * @return (void)
 */
static void several(Win* w) {
    Profile* p     = &app.prof;
    StartSites was = {0}, now = {0};
    start_sites(p, &was);
    CHECK(was.n == START_MAX);
    w->toast.undo = 0;
    start_pin(p, str_c(was.p[2].url), true);
    for (int i = 1; i < 4; i++)
        start_remove(p, str_c(was.p[i].url));
    CHECK(p->set.unlisted.n == 3);
    CHECK_STR(str_c(w->toast.text), S("Removed 3 sites"));
    toast_undo(w);
    start_sites(p, &now);
    CHECK(!p->set.unlisted.n && now.n == was.n && now.p[2].pinned);
    CHECK_STR(str_c(now.p[2].url), str_c(was.p[2].url));
    start_pin(p, str_c(was.p[2].url), false);
    start_remove(p, str_c(was.p[1].url));
    w->toast.until = now_ms();
    start_remove(p, str_c(was.p[2].url));
    toast_undo(w);
    CHECK(p->set.unlisted.n == 1);
    map_free(&p->set.unlisted);
    p->set.unlisted = (Map){0};
    start_sites_free(&was);
    start_sites_free(&now);
}

/**
 * Check that servers on two ports of one machine are two sites, with an icon each.
 * @return (void)
 */
static void ports(void) {
    Profile* p = &app.prof;
    Buf b      = {0};
    CHECK_STR(url_site_of(S("http://me@localhost:3000/a:9")), S("localhost:3000"));
    CHECK_STR(url_site_of(S("http://[::1]:80")), S("[::1]:80"));
    CHECK_STR(url_site_of(S("https://a.example/:1")), S("a.example"));
    CHECK(!url_site_of(S("about:blank")).n);
    visit(p, "http://localhost:3000/", 90000);
    visit(p, "http://localhost:5000/x", 80000);
    Str s = markup(p, "about:newtab", &b);
    CHECK(has(s, "href=\"http://localhost:3000/\"") && has(s, "href=\"http://localhost:5000/\""));
    CHECK(has(s, ">localhost:3000<"));
    start_remove(p, S("http://localhost:3000/"));
    s = markup(p, "about:newtab", &b);
    CHECK(!has(s, "localhost:3000") && has(s, "localhost:5000"));
    start_undo();
    Surface* ic = surface_new(16, 16);
    profile_set_icon(p, S("http://localhost:3000/"), ic);
    CHECK(profile_icon(p, S("http://localhost:3000/x")));
    CHECK(!profile_icon(p, S("http://localhost:5000/")));
    b.n = 0;
    icon_url(p, S("http://localhost:3000/"), &b);
    size_t n = b.n;
    icon_url(p, S("http://localhost:5000/"), &b);
    CHECK(n > 0 && b.n == n);
    surface_free(ic);
    buf_free(&b);
}

/**
 * Append the address of the first link of a page of ours that contains a text.
 * @param pg (Page*) the page it is built for; only compared
 * @param url (const char*)
 * @param what (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void link_of(Page* pg, const char* url, const char* what, Buf* out) {
    Document* d = doc_new(true);
    pages_build(&app.prof, pg, d, str_c(url));
    for (Node* n = &d->n; n; n = node_walk(n, &d->n, false))
        if (el_is(n, T_a) && has(el_get((Element*)n, A_href), what)) {
            buf_puts(out, el_get((Element*)n, A_href));
            break;
        }
    buf_putc(out, 0);
    doc_free(d);
}

/**
 * Check that what is done in one page of ours leaves the links of another one good, that a link is
 * good once, and in its own page only.
 * @return (void)
 */
static void own_links(void) {
    Settings* set = &app.prof.set;
    Page *one = (Page*)&set->text, *two = (Page*)&set->sleep;
    Buf a = {0}, b = {0}, none = {0};
    set->compact = set->clock = false;
    link_of(one, "about:settings", "&compact=1", &a);
    link_of(two, "about:settings", "&clock=1", &b);
    link_of(two, a.p, "none", &none);
    CHECK(!set->compact);
    link_of(one, a.p, "none", &none);
    CHECK(set->compact);
    link_of(two, b.p, "none", &none);
    CHECK(set->clock);
    set->clock = false;
    link_of(two, b.p, "none", &none);
    CHECK(!set->clock);
    set->compact = false;
    for (size_t i = 0; i < 200; i++)
        link_of((Page*)((char*)set + i), "about:settings", "none", &none);
    a.n = 0;
    link_of(one, "about:settings", "&compact=1", &a);
    link_of(one, a.p, "none", &none);
    CHECK(set->compact);
    set->compact = false;
    buf_free(&a);
    buf_free(&b);
    buf_free(&none);
}

/**
 * Check that open settings show what a command or another window has changed.
 * @param w (Win*)
 * @return (void)
 */
static void settings_follow(Win* w) {
    Tab* t = win_open(w, S("about:settings"), true, -1);
    app_pump(1);
    os_sleep(60);
    app_pump(1);
    t->loading = false;
    start_pump(now_ms());
    fake.b.n = 0;
    start_pump(now_ms());
    CHECK(!fake.b.n && !t->stale);
    win_command(w, CMD_SIDEBAR_MODE);
    start_pump(now_ms());
    CHECK(has(buf_str(&fake.b), "reload"));
    t->loading = false;
    fake.b.n   = 0;
    win_command(w, CMD_SIDEBAR_MODE);
    settings_stale(t->page);
    start_pump(now_ms());
    CHECK(!has(buf_str(&fake.b), "reload"));
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Check that the choices are read again, also from a damaged file, and what counts as new.
 * @param dir (const char*)
 * @return (void)
 */
static void saving(const char* dir) {
    char file[120];
    Profile p;
    bool busy;
    snprintf(file, sizeof file, "%s/s", dir);
    CHECK(profile_open(&p, file, &busy) && p.fresh);
    p.set.compact = p.set.clock = true;
    visit(&p, "https://a.example/", 2);
    visit(&p, "https://b.example/", 1);
    start_move(&p, S("https://b.example/"), 0);
    start_remove(&p, S("https://a.example/"));
    profile_close(&p);
    CHECK(profile_open(&p, file, &busy) && !p.fresh);
    CHECK(p.set.compact && p.set.clock && sites(&p, "*b.example "));
    profile_clear_history(&p);
    CHECK(!p.set.unlisted.n && sites(&p, "*b.example "));
    profile_close(&p);
    snprintf(file, sizeof file, "%s/s/settings", dir);
    FILE* f = fopen(file, "wb");
    CHECK(f);
    if (!f)
        return;
    fputs("start-pin\t\t3\nstart-pin\nstart-pin\thttps://x.example/\nstart-without\t\ncompact\n"
          "start-pin\tjavascript:alert(1)\t2\nclock\tyes\n",
          f);
    for (int i = 0; i < 30; i++)
        fprintf(f, "start-pin\thttps://p%d.example/\t%s\n", i, i % 2 ? "-9999999999" : "77777");
    fclose(f);
    snprintf(file, sizeof file, "%s/s", dir);
    CHECK(profile_open(&p, file, &busy));
    CHECK(p.set.pins.n == START_MAX && !p.set.compact && !p.set.unlisted.n);
    StartSites l = {0};
    start_sites(&p, &l);
    CHECK(l.n == START_MAX);
    start_sites_free(&l);
    for (int i = 0; i < 300; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://p%d.example/", rand() % 16);
        start_move(&p, str_c(url), rand() % 14 - 1);
        start_pin(&p, str_c(url), rand() % 2);
        if (i % 40 == 0)
            start_remove(&p, str_c(url));
    }
    CHECK(p.set.pins.n <= START_MAX);
    profile_close(&p);
}

/**
 * Check that the page shows a new icon of a site, and none once the history is cleared.
 * @return (void)
 */
static void icons(void) {
    Profile* p = &app.prof;
    Buf a = {0}, b = {0}, again = {0};
    Surface* ic = surface_new(16, 16);
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < 256; k++)
            ic->px[k] = i ? 0xFF2040C0 : 0xFFC04020;
        profile_set_icon(p, S("https://s39.example/"), ic);
        CHECK(has(markup(p, "about:newtab", i ? &b : &a), "data:image/png"));
        CHECK(str_eq(buf_str(i ? &b : &a), markup(p, "about:newtab", &again)));
    }
    CHECK(!str_eq(buf_str(&a), buf_str(&b)));
    for (int i = 0; i < 200; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://i%d.example/", i);
        profile_set_icon(p, str_c(url), ic);
        b.n = 0;
        icon_url(p, str_c(url), &b);
        CHECK(b.n > 40);
    }
    CHECK(p->icon_urls.n <= 64);
    profile_clear_history(p);
    CHECK(!p->icon_urls.n && !has(markup(p, "about:newtab", &b), "data:image/png"));
    surface_free(ic);
    buf_free(&a);
    buf_free(&again);
    buf_free(&b);
}

/**
 * Tell whether a start with the saved session of one tab connects to this address ahead of it.
 * @param t (SessTab) without its texts
 * @param want (const char*) empty: to none
 * @return (bool)
 */
static bool ahead_of(SessTab t, const char* want) {
    Session s = {0};
    SessWin w = {.active = 1};
    Buf got   = {0};
    vec_push(&w.tabs, (SessTab){.url   = str_dupz(S("https://other.example/")),
                                .title = str_dupz(S("")),
                                .mate  = -1});
    t.url   = str_dupz(S("https://last.example/a?b"));
    t.title = str_dupz(S(""));
    t.mate  = -1;
    vec_push(&w.tabs, t);
    vec_push(&s, w);
    session_save(&app.prof, &s);
    session_free(&s);
    ahead_address(NULL, 0, &got);
    const bool ok = str_eq(buf_str(&got), str_c(want));
    buf_free(&got);
    return ok;
}

/**
 * The server of the page that comes up first hears of the start early; no other, and none when
 * nothing is to be loaded or the sign-ins are not those that all tabs share.
 * @return (void)
 */
static void ahead(void) {
    Buf got              = {0};
    const bool was       = app.prof.set.restore;
    app.prof.set.restore = true;
    CHECK(ahead_of((SessTab){0}, "https://last.example/a?b"));
    CHECK(ahead_of((SessTab){.jar = 2}, ""));
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home")), .lock = 5});
    CHECK(ahead_of((SessTab){0}, ""));
    ahead_address((Str[]){S("https://a.example/")}, 1, &got);
    CHECK(!got.n);
    app.prof.set.spaces.p[0].lock = 0;
    CHECK(ahead_of((SessTab){0}, "https://last.example/a?b"));
    app.prof.set.restore = false;
    CHECK(ahead_of((SessTab){0}, ""));
    app.prof.set.restore = was;
    ahead_address((Str[]){S("https://a.example/"), S("https://b.example/")}, 2, &got);
    CHECK(str_find(buf_str(&got), S("://b.example/")) > 0);
    ahead_address((Str[]){S("README.md")}, 1, &got);
    CHECK(str_starts(buf_str(&got), S("file://")));
    start_private = true;
    ahead_address((Str[]){S("https://a.example/")}, 1, &got);
    CHECK(!got.n);
    start_private                = false;
    app.prof.set.spaces.p[0].jar = 2;
    ahead_address((Str[]){S("https://a.example/")}, 1, &got);
    CHECK(!got.n);
    app.prof.set.spaces.p[0].jar = 0;
    buf_free(&got);
}

/**
 * Test the first impression.
 * @return (int)
 */
int main(void) {
    ScratchPath dir, sub;
    if (!scratch_new(dir, "cbstart"))
        return 1;
    bool busy;
    snprintf(sub, sizeof sub, "%s/p", dir);
    CHECK(app_init(sub, false, &busy) && app.prof.fresh);
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    listing(w);
    tile_links();
    several(w);
    welcome(w);
    density(w);
    together(w);
    icons();
    own_links();
    settings_follow(w);
    ports();
    ahead();
    app_free();
    saving(dir);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
