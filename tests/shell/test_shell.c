#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/shell.h"
#include "../test.h"

/**
 * Return the text of a field.
 * @param f (const TextField*)
 * @return (Str)
 */
static Str ft(const TextField* f) { return buf_str(&f->text); }

/**
 * Check moving, selecting, deleting, undo and marked text in a text field.
 * @return (void)
 */
static void test_field(void) {
    TextField f = {0};
    field_set(&f, S("https://a.example/path"), false);
    CHECK(f.caret == 22);
    field_command(&f, "moveWordLeft");
    CHECK(f.caret == 18);
    field_command(&f, "moveWordLeftAndModifySelection");
    CHECK(f.caret == 10 && f.anchor == 18);
    CHECK_STR(field_selection(&f), S("example/"));
    field_command(&f, "moveLeft");
    CHECK(f.caret == 10 && f.anchor == 10);
    field_command(&f, "selectAll");
    field_insert(&f, S("ab\ncd\t"));
    CHECK_STR(ft(&f), S("abcd "));
    field_command(&f, "undo");
    CHECK_STR(ft(&f), S("https://a.example/path"));
    field_command(&f, "redo");
    CHECK_STR(ft(&f), S("abcd "));
    field_set(&f, S("e\xCC\x81x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9"), false);
    field_command(&f, "deleteBackward");
    CHECK_STR(ft(&f), S("e\xCC\x81x"));
    field_command(&f, "moveLeft");
    field_command(&f, "deleteBackward");
    CHECK_STR(ft(&f), S("x"));
    field_set(&f, S(""), false);
    field_insert(&f, S("a"));
    field_insert(&f, S("b"));
    field_insert(&f, S("c"));
    field_command(&f, "undo");
    CHECK_STR(ft(&f), S(""));
    field_set(&f, S("ab"), false);
    field_mark(&f, S("\xE3\x81\x8B"), 3, 3);
    CHECK(f.mark_a == 2 && f.mark_b == 5);
    field_mark(&f, S("\xE3\x81\x8B\xE3\x81\x8D"), 6, 6);
    CHECK(f.mark_b == 8);
    field_insert(&f, S("\xE6\x9F\xBF"));
    CHECK_STR(ft(&f), S("ab\xE6\x9F\xBF"));
    CHECK(f.mark_a == f.mark_b);
    field_command(&f, "undo");
    CHECK_STR(ft(&f), S("ab"));
    field_mark(&f, S("zz"), 2, 2);
    field_mark(&f, S(""), 0, 0);
    CHECK_STR(ft(&f), S("ab"));
    field_set(&f, S("abc"), false);
    field_command(&f, "transpose");
    CHECK_STR(ft(&f), S("acb"));
    field_command(&f, "deleteToBeginningOfLine");
    CHECK_STR(ft(&f), S(""));
    CHECK(!field_command(&f, "insertNewline"));
    u32 a, b;
    field_set(&f, S("foo.bar"), false);
    field_word_at(&f, 5, &a, &b);
    CHECK(a == 4 && b == 7);
    CHECK(off8_from16(S("a\xF0\x9F\x98\x80z"), 3) == 5);
    static const char* const cmds[] = {"moveLeft",
                                       "moveRight",
                                       "moveWordLeft",
                                       "moveWordRight",
                                       "moveLeftAndModifySelection",
                                       "moveWordRightAndModifySelection",
                                       "deleteBackward",
                                       "deleteForward",
                                       "deleteWordBackward",
                                       "undo",
                                       "redo",
                                       "transpose",
                                       "moveToEndOfLine",
                                       "deleteToEndOfLine",
                                       "selectAll"};
    static const char* const ins[]  = {
        "a", " ", "\xC3\xA9", "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", "/x.y", "\xE3\x81\x8B"};
    srand(7);
    bool ok = true;
    for (int i = 0; i < 20000; i++) {
        int r = rand();
        if (r % 3 == 0)
            field_insert(&f, str_c(ins[(size_t)(r >> 4) % ARRAY_LEN(ins)]));
        else if (r % 17 == 0)
            field_mark(&f, str_c(ins[(size_t)(r >> 4) % ARRAY_LEN(ins)]), 0, 1);
        else
            field_command(&f, cmds[(size_t)(r >> 4) % ARRAY_LEN(cmds)]);
        if (f.text.n > 400)
            field_set(&f, S("q"), true);
        ok = ok && f.caret <= f.text.n && f.anchor <= f.text.n && f.mark_b <= f.text.n &&
             (f.mark_a != f.mark_b ||
              ((f.caret == f.text.n || ((u8)f.text.p[f.caret] & 0xc0) != 0x80)));
    }
    CHECK(ok);
    field_free(&f);
}

/**
 * Check how address input is classified, and its URL when url is not NULL.
 * @param in (const char*)
 * @param k (OmniKind)
 * @param url (const char*)
 * @return (void)
 */
static void cls(const char* in, OmniKind k, const char* url) {
    Buf u      = {0};
    OmniKind g = omni_classify(str_c(in), 0, &u);
    if (g != k)
        fprintf(stderr, "  input: %s -> %d " STR_FMT "\n", in, g, STR_ARG(buf_str(&u)));
    CHECK(g == k);
    if (url)
        CHECK_STR(buf_str(&u), str_c(url));
    buf_free(&u);
}

/**
 * Check what input is a URL or a search, and how addresses are shown.
 * @return (void)
 */
static void test_classify(void) {
    cls("", OMNI_EMPTY, NULL);
    cls("  ", OMNI_EMPTY, NULL);
    cls("example.com", OMNI_URL, "https://example.com/");
    cls(" Example.COM/a b ", OMNI_URL, "https://example.com/a%20b");
    cls("http://x.test", OMNI_URL, "http://x.test/");
    cls("localhost:8080/x", OMNI_URL, "http://localhost:8080/x");
    cls("127.0.0.1", OMNI_URL, "http://127.0.0.1/");
    cls("[::1]:3000", OMNI_URL, "http://[::1]:3000/");
    cls("nas:8080", OMNI_URL, "http://nas:8080/");
    cls("intranet/", OMNI_URL, "http://intranet/");
    cls("node.js", OMNI_SEARCH, "https://duckduckgo.com/?q=node.js");
    cls("what is 1.5", OMNI_SEARCH, NULL);
    cls("1.5", OMNI_SEARCH, NULL);
    cls("c++ & c", OMNI_SEARCH, "https://duckduckgo.com/?q=c%2B%2B%20%26%20c");
    cls("hello", OMNI_SEARCH, NULL);
    cls("a: b", OMNI_SEARCH, NULL);
    cls("javascript:alert(1)", OMNI_SEARCH, NULL);
    cls("about:version", OMNI_URL, "about:version");
    cls("view-source:example.com", OMNI_URL, "view-source:https://example.com/");
    cls("view-source:view-source:example.com", OMNI_SEARCH, NULL);
    cls("https://", OMNI_SEARCH, NULL);
    if (os_is_path(S("/etc/hosts")))
        cls("/etc/hosts", OMNI_URL, "file:///etc/hosts");
    else
        cls("C:/windows", OMNI_URL, "file:///C:/windows");
    cls("/no/such/file", OMNI_SEARCH, NULL);
    cls("foo.bar.unknowntld/x", OMNI_URL, "https://foo.bar.unknowntld/x");
    cls("m\xC3\xBCnchen.de", OMNI_URL, "https://xn--mnchen-3ya.de/");
    cls("site:example.com foo", OMNI_SEARCH, NULL);
    cls("..", OMNI_SEARCH, NULL);
    cls("user@example.com", OMNI_SEARCH, NULL);
    CHECK_STR(url_host_of(S("https://google.com@evil.example:44/x@y")), S("evil.example"));
    CHECK_STR(url_host_of(S("https://[::1]:80/")), S("[::1]"));
    CHECK_STR(url_host_of(S("about:blank")), S(""));
    UrlDisplay d = omni_display(S("https://user:pw@www.example.com:81/a?b"));
    CHECK_STR(d.host, S("example.com"));
    CHECK_STR(d.rest, S(":81/a?b"));
    CHECK_STR(d.pre, S(""));
    d = omni_display(S("http://a.com/"));
    CHECK_STR(d.pre, S("http://"));
    CHECK_STR(d.rest, S(""));
}

/**
 * Check that a profile survives a restart, is private, and loads from damaged files.
 * @param dir (const char*)
 * @return (void)
 */
static void test_profile(const char* dir) {
    Profile p, q;
    bool busy;
    CHECK(profile_open(&p, dir, &busy));
    CHECK(!profile_open(&q, dir, &busy) && busy);
    CHECK(scratch_private(dir));
    profile_visit(&p, S("https://github.com/a/b"), S("Tab\tand\\n\nline"), true);
    profile_visit(&p, S("https://github.com/a/b"), S(""), false);
    profile_visit(&p, S("https://gitlab.com/"), S("GitLab"), false);
    profile_visit(&p, S("about:history"), S("x"), false);
    profile_visit(&p, S("https://gone.com/"), S("x"), false);
    profile_forget(&p, S("https://gone.com/"));
    profile_mark_add(&p, S("https://m.org/"), S("M"), -1);
    profile_mark_add(&p, S("https://first.org/"), S(""), 0);
    p.set.engine = 2;
    p.set.theme  = THEME_DARK;
    profile_set_zoom(&p, S("github.com"), 1.25f);
    Session s = {0};
    SessWin w = {.frame = {-5, 6, 700, 500}, .active = 1};
    vec_push(&w.tabs,
             (SessTab){.url = str_dupz(S("https://a/")), .title = str_dupz(S("A")), .mate = -1});
    vec_push(&w.tabs,
             (SessTab){.url = str_dupz(S("https://b/")), .title = str_dupz(S("")), .mate = -1});
    vec_push(&s, w);
    session_save(&p, &s);
    session_free(&s);
    Surface* ic = surface_new(16, 16);
    for (int i = 0; i < 256; i++)
        ic->px[i] = 0xff336699;
    profile_set_icon(&p, S("https://github.com/x"), ic);
    surface_free(ic);
    profile_close(&p);
    char file[600];
    Buf text = {0};
    snprintf(file, sizeof file, "%s/history", dir);
    CHECK(file_read(file, &text) && str_find(buf_str(&text), S("gitlab")) >= 0);
    CHECK(str_find(buf_str(&text), S("gone.com")) < 0);
    buf_free(&text);
    CHECK(profile_open(&p, dir, &busy));
    CHECK(p.hist.n == 2);
    HistEnt* h = map_get(&p.hist_ix, S("https://github.com/a/b"));
    CHECK(h && h->visits == 2 && h->typed == 1);
    if (h)
        CHECK_STR(str_c(h->title), S("Tab\tand\\n\nline"));
    CHECK(p.marks.n == 2 && profile_mark_find(&p, S("https://m.org/")) == 1);
    CHECK(p.set.engine == 2 && p.set.theme == THEME_DARK);
    CHECK(profile_zoom(&p, S("github.com")) == 1.25f && profile_zoom(&p, S("x")) == 1);
    session_load(&p, &s);
    CHECK(s.n == 1 && s.p[0].tabs.n == 2 && s.p[0].active == 1 && s.p[0].frame.x == -5);
    session_free(&s);
    const Surface* i2 = profile_icon(&p, S("https://github.com/"));
    CHECK(i2 && i2->w == 16 && i2->px[0] == 0xff336699);
    char path[600];
    static const char* const files[] = {"history", "bookmarks", "session", "settings"};
    for (size_t i = 0; i < ARRAY_LEN(files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, files[i]);
        CHECK(scratch_private(path));
    }
    profile_clear_history(&p);
    CHECK(!p.hist.n && !profile_icon(&p, S("https://github.com/")));
    profile_close(&p);
}

/**
 * Check that damaged files load as whatever is left of them.
 * @param dir (const char*)
 * @return (void)
 */
static void test_damaged_files(const char* dir) {
    Profile p;
    Session s = {0};
    bool busy;
    char path[600];
    srand(3);
    static const char* const all[] = {"history", "bookmarks", "session", "settings", "downloads"};
    for (int r = 0; r < 150; r++) {
        for (size_t i = 0; i < ARRAY_LEN(all); i++) {
            char b[400];
            int n = rand() % 400;
            for (int k = 0; k < n; k++) {
                static const char al[] = "evtdw\t\t\n\n\\0123-9.x/:h";
                b[k] = rand() % 9 ? al[(size_t)rand() % (sizeof al - 1)] : (char)rand();
            }
            snprintf(path, sizeof path, "%s/%s", dir, all[i]);
            file_write(path, str_n(b, (size_t)n));
        }
        if (profile_open(&p, dir, &busy)) {
            session_load(&p, &s);
            session_free(&s);
            profile_close(&p);
        } else
            CHECK(false);
    }
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, all[i]);
        os_remove(path);
    }
    snprintf(path, sizeof path, "%s/bookmarks", dir);
    file_write(path, S("\0\tNo address\nhttps://a\0.test/\t\\\0B\n"));
    CHECK(profile_open(&p, dir, &busy) && p.marks.n == 1 &&
          !strcmp(p.marks.p[0].url, "https://a.test/") && !strcmp(p.marks.p[0].title, "\\B"));
    profile_close(&p);
    os_remove(path);
}

/**
 * Check that numbers in the session file that no clock and no screen has are saved again safely.
 * @param dir (const char*)
 * @return (void)
 */
static void test_session_numbers(const char* dir) {
    Profile p;
    bool busy;
    Session s = {0};
    char path[600];
    snprintf(path, sizeof path, "%s/session", dir);
    file_write(path, S("w\t1e38\t-1e38\t1e300\t800\t0\nt\thttps://a.test/\tA\n"
                       "+\t1\t0\t1\t1.5e120\thttps://home.test/\n"));
    CHECK(profile_open(&p, dir, &busy));
    for (int round = 0; round < 2; round++) {
        session_load(&p, &s);
        CHECK(s.n == 1 && s.p[0].tabs.n == 1);
        CHECK(s.n && s.p[0].tabs.p[0].seen > 0 && s.p[0].tabs.p[0].seen < 1e15);
        CHECK(s.n && !strcmp(s.p[0].tabs.p[0].home, "https://home.test/"));
        session_save(&p, &s);
        session_free(&s);
    }
    profile_close(&p);
    os_remove(path);
}

/**
 * Check suggestions and inline completion.
 * @return (void)
 */
static void test_suggest(void) {
    Profile p;
    profile_open(&p, NULL, NULL);
    Omnibox o = {0};
    Buf c     = {0};
    for (int i = 0; i < 5; i++)
        profile_visit(&p, S("https://github.com/llvm/llvm-project"), S("LLVM"), false);
    profile_visit(&p, S("https://www.gitlab.com/"), S("GitLab"), false);
    profile_mark_add(&p, S("https://news.example/"), S("Morning news"), -1);
    omni_update(&o, &p, S("git"), true, &c);
    CHECK_STR(buf_str(&c), S("hub.com"));
    CHECK(o.n >= 3 && o.s[0].kind == SUG_URL);
    CHECK_STR(str_c(o.s[0].url), S("https://github.com/"));
    CHECK(o.s[o.n - 1].kind == SUG_SEARCH);
    omni_update(&o, &p, S("github.com/ll"), true, &c);
    CHECK_STR(buf_str(&c), S("vm/llvm-project"));
    CHECK_STR(str_c(o.s[0].url), S("https://github.com/llvm/llvm-project"));
    omni_update(&o, &p, S("git"), false, &c);
    CHECK(!c.n && o.s[0].kind == SUG_SEARCH);
    omni_update(&o, &p, S("news morn"), true, &c);
    CHECK(o.n == 2 && o.s[1].kind == SUG_BOOKMARK);
    omni_update(&o, &p, S("node.js"), true, &c);
    CHECK(o.n == 2 && o.s[0].kind == SUG_SEARCH && o.s[1].kind == SUG_URL);
    omni_update(&o, &p, S(""), true, &c);
    CHECK(!o.n && !o.open);
    buf_free(&c);
    omni_clear(&o);
    profile_close(&p);
}

enum { PG_OWN, PG_ERROR, PG_SOURCE };

/**
 * Build an internal, error or source page and return its markup in out.
 * @param kind (int)
 * @param p (Profile*)
 * @param url (Str)
 * @param arg (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool markup(int kind, Profile* p, Str url, Str arg, Buf* out) {
    Document* d = doc_new(true);
    bool ok     = true;
    if (kind == PG_OWN)
        ok = pages_build(p, NULL, d, url);
    else if (kind == PG_ERROR)
        pages_error(NULL, d, url, arg);
    else
        pages_source(NULL, d, url, arg);
    out->n = 0;
    html_serialize(&d->n, false, out);
    doc_free(d);
    return ok;
}

/**
 * Tell whether a text contains another.
 * @param h (Str)
 * @param n (const char*)
 * @return (bool)
 */
static bool has(Str h, const char* n) { return str_find(h, str_c(n)) >= 0; }

/**
 * Check internal pages: escaping, one-time action tokens, errors and source view.
 * @return (void)
 */
static void test_pages(void) {
    Profile p;
    profile_open(&p, NULL, NULL);
    Buf b = {0};
    profile_visit(&p, S("https://evil.example/?\"><script>x"), S("<script>alert(1)</script>"),
                  false);
    profile_mark_add(&p, S("https://b.example/'\""), S("<b>"), -1);
    static const char* const urls[] = {"about:newtab",    "about:history",   "about:history?q=evil",
                                       "about:bookmarks", "about:downloads", "about:settings",
                                       "about:version",   "about:searches"};
    for (size_t i = 0; i < ARRAY_LEN(urls); i++) {
        CHECK(markup(PG_OWN, &p, str_c(urls[i]), S(""), &b));
        CHECK(!has(buf_str(&b), "<script") && !has(buf_str(&b), "\"><scr") &&
              has(buf_str(&b), "</html>"));
    }
    CHECK(!markup(PG_OWN, &p, S("about:nonsense"), S(""), &b));
    CHECK(!markup(PG_OWN, &p, S("https://a/"), S(""), &b));
    markup(PG_OWN, &p, S("about:settings?t=00000000000000000000000000000000&search=1"), S(""), &b);
    CHECK(p.set.engine == 0);
    markup(PG_OWN, &p, S("about:settings"), S(""), &b);
    ptrdiff_t at = str_find(buf_str(&b), S("?t="));
    CHECK(at > 0);
    Buf u = {0};
    buf_puts(&u, S("about:settings"));
    buf_puts(&u, str_sub(buf_str(&b), (size_t)at, (size_t)at + 35));
    buf_puts(&u, S("&search=1"));
    markup(PG_OWN, &p, buf_str(&u), S(""), &b);
    CHECK(p.set.engine == 1);
    CHECK(has(buf_str(&b), "data-key=\"search\" tabindex=\"0\" autofocus"));
    p.set.engine = 0;
    markup(PG_OWN, &p, buf_str(&u), S(""), &b);
    CHECK(!has(buf_str(&b), "data-key=\"search\" tabindex"));
    CHECK(p.set.engine == 0);
    markup(PG_ERROR, NULL, S("https://x.example/<i>"), S("certificate verify failed <b>"), &b);
    CHECK(has(buf_str(&b), "not private") && !has(buf_str(&b), "<i>") &&
          !has(buf_str(&b), "without encryption"));
    markup(PG_ERROR, NULL, S("https://x.example/"), S("connection refused"), &b);
    CHECK(has(buf_str(&b), "refused") && has(buf_str(&b), "href=\"http://x.example/"));
    markup(PG_ERROR, NULL, S("https://x.example/"), S("dns: host not found"), &b);
    CHECK(has(buf_str(&b), "Server not found") && !has(buf_str(&b), "Without Encryption"));
    markup(PG_ERROR, NULL, S("https://x.example/"), S("status: 404"), &b);
    CHECK(has(buf_str(&b), "does not exist") && !has(buf_str(&b), "Without Encryption"));
    markup(PG_ERROR, NULL, S("https://x.example/"), S("status: 503"), &b);
    CHECK(has(buf_str(&b), "has a problem"));
    markup(PG_SOURCE, NULL, S("https://x/"),
           S("<p class=\"a<b\">1 < 2 &amp; <!-- <x> --><script>if(a<b)</script><"), &b);
    CHECK(has(buf_str(&b), "&lt;!-- &lt;x&gt; --&gt;") && has(buf_str(&b), "&amp;amp;") &&
          !has(buf_str(&b), "<script"));
    srand(5);
    for (int i = 0; i < 2000; i++) {
        char t[80];
        int n = rand() % 80;
        for (int k = 0; k < n; k++)
            t[k] = "<>!-\"'a/ =&"[rand() % 11];
        markup(PG_SOURCE, NULL, S("u"), str_n(t, (size_t)n), &b);
    }
    buf_free(&b);
    buf_free(&u);
    profile_close(&p);
}

/**
 * Empty the fake engine's log.
 * @return (void)
 */
static void log_reset(void) { fake.b.n = 0; }

/**
 * Click the middle of a rectangle.
 * @param w (Win*)
 * @param r (Rect)
 * @return (void)
 */
static void press(Win* w, Rect r) {
    f32 x = r.x + r.w / 2, y = r.y + r.h / 2;
    Mods m = {0};
    win_mouse_move(w, x, y, m, 0, 0);
    win_mouse_down(w, x, y, 0, 1, m, 0, 0);
    if (!w->closing)
        win_mouse_up(w, x, y, 0, 1, m, 0, 0);
}

/**
 * Run window animations to their end.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    for (int i = 0; i < 60; i++)
        win_frame(w, 1e6 + i * 16);
}

/**
 * Open an address typed into the field, then go back and forward with the buttons.
 * @param w (Win*) showing a new tab, 1000 by 700 at 2x
 * @return (void)
 */
static void window_navigation(Win* w) {
    Tab* t = win_tab(w);
    CHECK_STR(str_c(t->url), S("about:newtab"));
    CHECK(w->focus == FOCUS_ADDR);
    CHECK(has(fake_html(t->page), "New Tab"));
    win_insert_text(w, S("example.org/p"));
    CHECK(w->omni.open);
    win_edit(w, "insertNewline");
    CHECK_STR(str_c(t->url), S("https://example.org/p"));
    CHECK(w->focus == FOCUS_PAGE && fake.focused && !w->omni.open && t->loading);
    os_sleep(40);
    app_pump(1);
    CHECK(!t->loading);
    CHECK(app.prof.hist.n == 1 && app.prof.hist.p[0]->typed == 1);
    int pw, ph;
    f32 dpr;
    fake_size(t->page, &pw, &ph, &dpr);
    CHECK(pw == 1000 && ph == 700 - (int)w->g.chrome_h && dpr == 2);
    bool ck;
    CHECK(win_command_enabled(w, CMD_BACK, &ck) && !win_command_enabled(w, CMD_FORWARD, &ck));
    settle(w);
    press(w, w->g.back);
    CHECK_STR(str_c(t->url), S("about:newtab"));
    press(w, w->g.forward);
    CHECK_STR(str_c(t->url), S("https://example.org/p"));
}

/**
 * Check completion: typing replaces the suggested tail, deleting it does not offer it again.
 * @param w (Win*)
 * @return (void)
 */
static void address_completion(Win* w) {
    Tab* t = win_tab(w);
    win_command(w, CMD_LOCATION);
    CHECK_STR(field_selection(&t->addr), S("https://example.org/p"));
    win_insert_text(w, S("e"));
    win_insert_text(w, S("x"));
    CHECK_STR(ft(&t->addr), S("example.org"));
    CHECK_STR(field_selection(&t->addr), S("ample.org"));
    win_edit(w, "deleteBackward");
    CHECK_STR(ft(&t->addr), S("ex"));
    CHECK(w->omni.s[0].kind == SUG_SEARCH);
    win_edit(w, "moveDown");
    CHECK(w->omni.sel == 1);
    CHECK_STR(ft(&t->addr), S("https://example.org/p"));
    win_edit(w, "moveUp");
    CHECK_STR(ft(&t->addr), S("ex"));
    win_edit(w, "cancelOperation");
    CHECK(!w->omni.open);
    win_edit(w, "cancelOperation");
    CHECK_STR(ft(&t->addr), S("https://example.org/p"));
    win_edit(w, "cancelOperation");
    CHECK(w->focus == FOCUS_PAGE);
    win_command(w, CMD_LOCATION);
    win_edit(w, "copy");
    win_insert_text(w, S("z"));
    win_edit(w, "selectAll");
    win_edit(w, "paste");
    CHECK_STR(ft(&t->addr), S("https://example.org/p"));
    win_edit(w, "cancelOperation");
    win_edit(w, "cancelOperation");
    win_edit(w, "cancelOperation");
}

/**
 * Open, drag, select, close, reopen and move tabs; one is left.
 * @param w (Win*)
 * @return (void)
 */
static void window_tabs(Win* w) {
    win_open(w, S("https://two.example/"), true, -1);
    win_open(w, S("https://three.example/"), false, -1);
    CHECK(w->tabs.n == 3 && w->active == 1);
    CHECK(map_get(&app.prof.hist_ix, S("https://three.example/")) != NULL);
    settle(w);
    chrome_layout(w);
    Tab *a = w->tabs.p[0], *b = w->tabs.p[1], *c = w->tabs.p[2];
    Mods m = {0};
    f32 x0 = a->vx + 40, step = w->g.tab_w + TAB_GAP;
    win_mouse_down(w, x0, 20, 0, 1, m, 0, 0);
    CHECK(w->active == 0);
    win_mouse_move(w, x0 + step * 2, 20, m, 0, 0);
    win_mouse_up(w, x0 + step * 2, 20, 0, 1, m, 0, 0);
    CHECK(w->tabs.p[0] == b && w->tabs.p[1] == c && w->tabs.p[2] == a && w->active == 2);
    settle(w);
    win_command(w, CMD_TAB_1);
    CHECK(w->active == 0);
    win_command(w, CMD_PREV_TAB);
    CHECK(w->active == 2);
    win_command(w, CMD_TAB_9);
    CHECK(w->active == 2);
    win_command(w, CMD_CLOSE_TAB);
    CHECK(w->tabs.n == 2 && w->active == 1);
    win_command(w, CMD_REOPEN);
    CHECK(w->tabs.n == 3);
    CHECK_STR(str_c(win_tab(w)->url), S("https://example.org/p"));
    app_pump(1);
    CHECK(!app.dead.n);
    settle(w);
    {
        Tab* u = w->tabs.p[0];
        press(w, (Rect){u->vx + u->vw - 20, 16, 10, 10});
    }
    CHECK(w->tabs.n == 2);
    win_command(w, CMD_MOVE_TAB_WINDOW);
    CHECK(app.wins.n == 2 && w->tabs.n == 1);
    Win* w2 = app.wins.p[1];
    CHECK(w2->tabs.n == 1 && w2->tabs.p[0]->win == w2 && w2->tabs.p[0]->page);
    win_command(w2, CMD_CLOSE_WINDOW);
    CHECK(app.wins.n == 1);
    app_pump(1);
}

/**
 * Check that the bookmarks bar changes the page height and that its buttons navigate.
 * @param w (Win*)
 * @return (void)
 */
static void bookmarks_bar(Win* w) {
    int pw, ph;
    f32 dpr;
    settle(w);
    f32 ch = w->g.chrome_h;
    win_command(w, CMD_BOOKMARK);
    CHECK(app.prof.marks.n == 1);
    settle(w);
    CHECK(w->g.chrome_h > ch);
    fake_size(win_tab(w)->page, &pw, &ph, &dpr);
    CHECK(ph == 700 - (int)w->g.chrome_h);
    press(w, w->g.marks.p[0]);
    CHECK(win_tab(w)->loading);
}

/**
 * Check which mouse and wheel events reach the page.
 * @param w (Win*)
 * @return (void)
 */
static void page_mouse(Win* w) {
    Mods m = {0};
    log_reset();
    win_mouse_move(w, 200, 300, m, 0, 0);
    CHECK(fake.mx == 200 && fake.my == 300 - w->g.chrome_h && w->cursor == CUR_POINTER);
    win_mouse_down(w, 200, 300, 0, 1, m, 0, 0);
    win_mouse_move(w, 200, 10, m, 0, 0);
    CHECK(fake.my < 0);
    win_mouse_up(w, 200, 10, 0, 1, m, 0, 0);
    CHECK_STR(buf_str(&fake.b), S("down up leave"));
    win_wheel(w, 200, 300, 0, 12, m);
    CHECK(fake.wheel == 12);
    if (!os_brand.meta_keys) {
        const f32 was = page_zoom(win_tab(w)->page);
        for (int i = 0; i < 5; i++)
            win_wheel(w, 200, 300, 0, -20, (Mods){.ctrl = true});
        CHECK(page_zoom(win_tab(w)->page) > was);
        win_wheel(w, 200, 300, 0, 100, (Mods){.ctrl = true});
        CHECK(fabsf(page_zoom(win_tab(w)->page) - was) < .01f);
    }
    win_mouse_down(w, 200, 300, 2, 1, m, 0, 0);
    CHECK(!w->ctx_on && !w->page_down);
}

extern int fake_find_count;
extern bool fake_find_busy;

/**
 * Check the find bar and the zoom commands.
 * @param w (Win*)
 * @return (void)
 */
static void find_and_zoom(Win* w) {
    win_command(w, CMD_FIND);
    win_insert_text(w, S("abc"));
    CHECK(w->find_n == 7);
    fake_find_busy  = true;
    fake_find_count = 0;
    app_pump(1);
    CHECK(w->find_n == 0 && w->find_busy);
    fake_find_busy  = false;
    fake_find_count = 12;
    app_pump(1);
    CHECK(w->find_n == 12 && w->find_i == 1 && !w->find_busy);
    fake_find_count = -1;
    settle(w);
    CHECK(chrome_hit(w, w->g.find_next.x + 5, w->g.find_next.y + 5).kind == H_FIND_NEXT);
    win_edit(w, "cancelOperation");
    CHECK(!w->find_open && w->focus == FOCUS_PAGE);
    win_command(w, CMD_ZOOM_IN);
    CHECK(fabsf(page_zoom(win_tab(w)->page) - 1.1f) < .001f);
    win_command(w, CMD_ZOOM_RESET);
    CHECK(page_zoom(win_tab(w)->page) == 1);
}

/**
 * Check window.close(), and that a page with unsaved work keeps its tab, window and the app.
 * @param w (Win*)
 * @return (void)
 */
static void closing_pages(Win* w) {
    Tab* vic = win_open(w, S("https://victim.example/"), true, -1);
    app.in_page++;
    fake_host(vic->page)->close(vic);
    CHECK(!vic->win);
    fake_host(vic->page)->title(vic, S("late"));
    app.in_page--;
    app_pump(1);
    CHECK(!app.dead.n);
    size_t k   = w->tabs.n;
    Tab* u     = win_open(w, S("https://edit.example/"), true, -1);
    fake.holds = true;
    win_command(w, CMD_CLOSE_TAB);
    win_command(w, CMD_CLOSE_WINDOW);
    CHECK(w->tabs.n == k + 1 && u->win == w && !app_may_quit());
    win_select(w, (int)k);
    u->muted_dialogs = true;
    win_command(w, CMD_CLOSE_TAB);
    CHECK(w->tabs.n == k);
    fake.holds = false;
    CHECK(app_may_quit());
    app_pump(1);
}

/**
 * Check that a size set while the page was on the stack reaches it with the next frame.
 * @param w (Win*)
 * @return (void)
 */
static void late_resize(Win* w) {
    int pw, ph;
    f32 dpr;
    app.in_page++;
    win_resize(w, 900, 640, 2);
    win_frame(w, now_ms());
    fake_size(win_tab(w)->page, &pw, &ph, &dpr);
    CHECK(pw != 900);
    app.in_page--;
    CHECK(win_wants_frame(w));
    win_frame(w, now_ms());
    fake_size(win_tab(w)->page, &pw, &ph, &dpr);
    CHECK(pw == 900);
    win_resize(w, 1000, 700, 2);
}

/**
 * Check the error page of a failed load, and view-source without a network.
 * @param w (Win*)
 * @return (void)
 */
static void error_pages(Win* w) {
    win_navigate(w, S("https://fail.example/"));
    CHECK(has(fake_html(win_tab(w)->page), "Server not found"));
    CHECK(win_tab(w)->failed && !map_has(&app.prof.hist_ix, S("https://fail.example/")));
    CHECK(stable_hash(S("example.org")) == 0xee71606461e2bc49u);
    win_command(w, CMD_SOURCE);
    CHECK(has(fake_html(win_tab(w)->page), "could not be loaded"));
}

/**
 * Save the session, start again and check that the tabs are back, then close everything.
 * @param w (Win*)
 * @param dir (const char*) profile directory
 * @return (void)
 */
static void session_round_trip(Win* w, const char* dir) {
    win_command(w, CMD_TAB_1);
    size_t n    = w->tabs.n;
    char* first = str_dupz(str_c(w->tabs.p[0]->url));
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial((Str[]){S("extra.org")}, 1);
    CHECK(app.wins.n == 1);
    w = app.wins.p[0];
    CHECK(w->tabs.n == n + 1);
    CHECK_STR(str_c(w->tabs.p[0]->url), str_c(first));
    CHECK(w->tabs.p[0]->page && !w->tabs.p[1]->page);
    CHECK_STR(str_c(win_tab(w)->url), S("https://extra.org/"));
    free(first);
    win_command(w, CMD_CLOSE_WINDOW);
    CHECK(!app.wins.n);
    app_pump(1);
    win_command(NULL, CMD_NEW_TAB);
    CHECK(app.wins.n == 1);
    app_free();
}

/**
 * Drive a window through navigation, tabs, menus, search and drags.
 * @param dir (const char*)
 * @return (void)
 */
static void test_window(const char* dir) {
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app.prof.set.sidebar = false;
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1000, 700, 2);
    window_navigation(w);
    address_completion(w);
    window_tabs(w);
    bookmarks_bar(w);
    page_mouse(w);
    find_and_zoom(w);
    closing_pages(w);
    late_resize(w);
    error_pages(w);
    session_round_trip(w, dir);
}

/**
 * Check downloads: file names made safe and unique, and source view of data.
 * @param dir (const char*)
 * @return (void)
 */
static void test_download(const char* dir) {
    char home[600], p[900];
    snprintf(home, sizeof home, "%s/home", dir);
    os_make_dir(home);
    snprintf(p, sizeof p, "%s/Downloads", home);
    os_make_dir(p);
    char* old = str_dupz(str_c(getenv("HOME")));
    setenv("HOME", home, 1);
    fake_with_net = true;
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    app_open_initial(NULL, 0);
    app_download(0, S("data:text/plain,hello"),
                 S("../../ev/il\xE2\x80\xAE"
                   "fdp.txt"),
                 NULL);
    app_download(0, S("data:text/plain,again"), S("../../ev/ilfdp.txt"), NULL);
    f64 end = now_ms() + 5000;
    while (now_ms() < end &&
           (app.prof.dls.p[0]->state == DL_ACTIVE || app.prof.dls.p[1]->state == DL_ACTIVE)) {
        app_pump(1);
        os_sleep(2);
    }
    Download *d = app.prof.dls.p[0], *e = app.prof.dls.p[1];
    CHECK(d->state == DL_DONE && e->state == DL_DONE);
    snprintf(p, sizeof p, "%s/Downloads/_.._ev_ilfdp.txt", home);
    CHECK_STR(str_c(d->path), str_c(p));
    snprintf(p, sizeof p, "%s/Downloads/_.._ev_ilfdp (2).txt", home);
    CHECK_STR(str_c(e->path), str_c(p));
    Buf b = {0};
    CHECK(file_read(d->path, &b));
    CHECK_STR(buf_str(&b), S("hello"));
    buf_free(&b);
    os_remove(d->path);
    os_remove(e->path);
    win_navigate(app.wins.p[0], S("view-source:data:text/html,<p>hi</p>"));
    end      = now_ms() + 3000;
    Page* pg = win_tab(app.wins.p[0])->page;
    while (now_ms() < end && !has(fake_html(pg), "&lt;p")) {
        app_pump(1);
        os_sleep(2);
    }
    CHECK(has(fake_html(pg), "&lt;p</span>"));
    app_free();
    fake_with_net = false;
    setenv("HOME", old, 1);
    free(old);
}

/**
 * Test the shell without AppKit.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbshell"))
        return 1;
    ScratchPath sub;
    snprintf(sub, sizeof sub, "%s/p", dir);
    test_field();
    test_classify();
    test_suggest();
    test_pages();
    test_profile(sub);
    test_damaged_files(sub);
    test_session_numbers(sub);
    snprintf(sub, sizeof sub, "%s/q", dir);
    test_window(sub);
    if (str_starts(str_c(os_folder(OS_DOWNLOADS)), str_c(os_folder(OS_HOME))))
        test_download(dir);
    scratch_free(dir);
    TEST_DONE();
}
