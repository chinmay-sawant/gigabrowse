#include "../../src/shell/keep_find.h"
#include "../../src/shell/keep_show.h"
#include "../../src/shell/keep_ui.h"
#include "../../src/shell/marks.h"
#include "../../src/shell/palette.h"
#include "../scratch.h"
#include "../test.h"
#include "os.h"

static ScratchPath g_dir;

/**
 * Return the window.
 * @return (Win*)
 */
static Win* win(void) { return app.wins.p[0]; }

/**
 * Let what is due happen.
 * @param rounds (int)
 * @return (void)
 */
static void rest(int rounds) {
    for (int i = 0; i < rounds; i++) {
        app_pump(4);
        win_frame(win(), now_ms());
        os_sleep(1);
    }
}

/**
 * Show markup in the front tab as if it had come from the web.
 * @param html (const char*)
 * @param url (const char*)
 * @return (Tab*)
 */
static Tab* show(const char* html, const char* url) {
    Tab* t = win_tab(win());
    set_z(&t->url, str_c(url));
    page_load_html(t->page, str_c(html), str_c(url));
    page_run(t->page, 3000);
    page_update_rendering(t->page);
    t->failed = false;
    keep_watch(t);
    rest(12);
    return t;
}

/**
 * Return the text of the copy of a page.
 * @param url (const char*)
 * @param out (Buf*)
 * @return (Str) empty when there is none
 */
static Str copy_of(const char* url, Buf* out) {
    const Keep* x = keeps_find(keeps_all(), str_c(url));
    KeepCopy c;
    out->n = 0;
    if (!x || !keep_copy_read(keeps_all(), x, &c))
        return S("");
    buf_puts(out, c.text);
    keep_copy_free(&c);
    return buf_str(out);
}

/**
 * Select a text of the page in front.
 * @param t (Tab*)
 * @param what (const char*)
 * @param nth (int) which one, from 0
 * @return (void)
 */
static void choose(Tab* t, const char* what, int nth) {
    Document* d = page_document(t->page);
    for (Node* n = &d->n; n; n = node_next(n, NULL)) {
        const ptrdiff_t at = is_text(n) ? str_find(buf_str(&((Text*)n)->data), str_c(what)) : -1;
        if (at < 0 || nth--)
            continue;
        page_set_selection(t->page, (DomPoint){n, (u32)at},
                           (DomPoint){n, (u32)((size_t)at + strlen(what))});
        return;
    }
    CHECK(false);
}

/**
 * Command-D keeps at once; the card has a note, a collection and the way back.
 * @return (void)
 */
static void keeping(void) {
    Win* w = win();
    Buf b  = {0};
    win_focus(w, FOCUS_PAGE);
    show("<title>Tea</title><h1>Tea</h1><p>Green tea is steeped at 80 degrees."
         "<form><input value='my secret'><input type=password value='hunter2'>"
         "<textarea>a draft of mine</textarea><div contenteditable>typed by me</div></form>"
         "<p style='display:none'>hidden words<p hidden>more of them",
         "https://tea.example/");
    win_command(w, CMD_BOOKMARK);
    CHECK(profile_mark_find(&app.prof, S("https://tea.example/")) == 0 && kept_on(w));
    CHECK(w->focus == FOCUS_PAGE);
    rest(6);
    const Str copy = copy_of("https://tea.example/", &b);
    CHECK(str_find(copy, S("steeped at 80 degrees")) >= 0);
    static const char* const never[] = {"secret",      "hunter2",      "draft of mine",
                                        "typed by me", "hidden words", "more of them"};
    for (size_t i = 0; i < ARRAY_LEN(never); i++)
        CHECK(str_find(copy, str_c(never[i])) < 0);
    CHECK(!rect_empty(kept_rect(w, KC_NOTE)) && !rect_empty(kept_rect(w, KC_COPY)));

    win_command(w, CMD_BOOKMARK);
    CHECK(app.prof.marks.n == 1 && w->focus == FOCUS_KEPT);
    win_insert_text(w, S("for the guests"));
    win_edit(w, "insertNewline");
    CHECK(!kept_on(w) && w->focus == FOCUS_PAGE);
    CHECK_STR(str_c(keeps_find(keeps_all(), S("https://tea.example/"))->note), S("for the guests"));
    win_command(w, CMD_BOOKMARK);
    win_insert_text(w, S("not this"));
    win_edit(w, "cancelOperation");
    CHECK_STR(str_c(keeps_find(keeps_all(), S("https://tea.example/"))->note), S("for the guests"));

    show("<title>Mistake</title><p>Something else", "https://mistake.example/");
    win_command(w, CMD_BOOKMARK);
    rest(6);
    CHECK(app.prof.marks.n == 2);
    kept_press(w, KC_REMOVE, 0, 1, false);
    CHECK(app.prof.marks.n == 2);
    w->kept->since -= 1000;
    kept_press(w, KC_REMOVE, 0, 1, false);
    CHECK(app.prof.marks.n == 1 && !keeps_find(keeps_all(), S("https://mistake.example/")));

    show("<title>Alone</title><p>It goes by itself", "https://alone.example/");
    win_command(w, CMD_BOOKMARK);
    w->kept->until = 1;
    w->hover       = (HitId){0};
    rest(2);
    CHECK(!kept_on(w) && app.prof.marks.n == 2);
    buf_free(&b);
}

/**
 * Taking a bookmark away and bringing it back keeps its note and its copy.
 * @return (void)
 */
static void brought_back(void) {
    Buf b       = {0};
    const int i = profile_mark_find(&app.prof, S("https://tea.example/"));
    marks_remove(win(), i);
    CHECK(profile_mark_find(&app.prof, S("https://tea.example/")) < 0);
    toast_undo(win());
    CHECK(profile_mark_find(&app.prof, S("https://tea.example/")) == i);
    CHECK(copy_of("https://tea.example/", &b).n > 0);
    buf_free(&b);
}

/**
 * Highlights: the right one of several places, again after the page has changed, and gone when
 * the same text is marked again.
 * @return (void)
 */
static void highlights(void) {
    static const char* const url = "https://marks.example/";
    Win* w                       = win();
    Tab* t = show("<title>Marks</title><p>First the red fox runs.<p>Then the red fox sleeps.", url);
    choose(t, "red fox", 1);
    win_command(w, CMD_HIGHLIGHT);
    rest(8);
    const Keep* x = keeps_find(keeps_all(), str_c(url));
    CHECK(x && x->highs.n == 1 && profile_mark_find(&app.prof, str_c(url)) >= 0);
    CHECK(x && !strcmp(x->highs.p[0].text, "red fox") &&
          str_find(str_c(x->highs.p[0].after), S("sleeps")) >= 0);
    t = show("<title>Marks</title><p>News: a red fox was seen.<p>First the red fox runs."
             "<p>Then the <b>red</b> fox sleeps.",
             url);
    const PageMark m = {str_c(x->highs.p[0].text), str_c(x->highs.p[0].before),
                        str_c(x->highs.p[0].after)};
    CHECK(page_marks_set(t->page, &m, 1, -1) == 1);
    const PageMark gone = {S("a blue whale"), S(""), S("")};
    CHECK(page_marks_set(t->page, &gone, 1, 0) == 0);
    choose(t, "First the red fox runs.", 0);
    win_command(w, CMD_HIGHLIGHT);
    rest(8);
    CHECK(x->highs.n == 2);
    choose(t, "First the red fox runs.", 0);
    win_command(w, CMD_HIGHLIGHT);
    rest(8);
    CHECK(x->highs.n == 1);
}

/**
 * A bookmark of before gets its copy when its page is opened, and one that is there stays as it
 * was.
 * @return (void)
 */
static void opened_again(void) {
    Buf b = {0};
    profile_mark_add(&app.prof, S("https://old.example/"), S("Old"), -1);
    CHECK(!keeps_find(keeps_all(), S("https://old.example/")));
    show("<title>Old</title><p>The words of the first day", "https://old.example/");
    CHECK(str_find(copy_of("https://old.example/", &b), S("first day")) >= 0);
    CHECK(!keep_unread(keeps_find(keeps_all(), S("https://old.example/"))));
    show("<title>Old</title><p>This domain is for sale", "https://old.example/");
    CHECK(str_find(copy_of("https://old.example/", &b), S("first day")) >= 0);
    app.prof.set.keep_copies = false;
    profile_mark_add(&app.prof, S("https://none.example/"), S("None"), -1);
    show("<title>None</title><p>No copy of this", "https://none.example/");
    CHECK(!copy_of("https://none.example/", &b).n);
    app.prof.set.keep_copies = true;
    buf_free(&b);
}

/**
 * What is in the copies is found in the address field and by the page.
 * @return (void)
 */
static void found(void) {
    Win* w        = win();
    KeepHits hits = {0};
    keeps_search(S("steeped"), 10, 10, &hits);
    CHECK(hits.n == 1 && hits.p[0].in == FOUND_TEXT &&
          str_find(str_c(hits.p[0].passage), S("steeped at 80")) >= 0);
    keep_hits_free(&hits);
    keeps_search(S("guests"), 10, 10, &hits);
    CHECK(hits.n == 1 && hits.p[0].in == FOUND_NOTE);
    keep_hits_free(&hits);
    keeps_search(S("has:highlight"), 10, 10, &hits);
    CHECK(hits.n == 1);
    keep_hits_free(&hits);
    keeps_search(S("steeped site:other.example"), 10, 10, &hits);
    CHECK(!hits.n);
    win_command(w, CMD_LOCATION);
    win_insert_text(w, S("steeped"));
    bool row = false;
    for (int i = 0; i < w->omni.n; i++)
        row |= w->omni.s[i].kind == SUG_KEPT && !strcmp(w->omni.s[i].url, "https://tea.example/") &&
               w->omni.s[i].note && strstr(w->omni.s[i].note, "80 degrees");
    CHECK(row && w->omni.s[0].kind == SUG_SEARCH);
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_BAR);
    win_insert_text(w, S("steeped"));
    row = false;
    for (size_t i = 0; palette_on(w) && i < w->palette->list.rows.n; i++)
        row |= w->palette->list.rows.p[i].group == SEEK_KEEPS;
    CHECK(row);
    palette_edit(w, S("cancelOperation"));
    win_focus(w, FOCUS_PAGE);
}

/**
 * Count the elements of a kind below another.
 * @param e (Element*)
 * @param tag (Atom)
 * @return (int)
 */
static int count(Element* e, Atom tag) {
    int n = 0;
    for (Node* k = &e->n; k; k = node_next(k, &e->n))
        n += el_is(k, tag);
    return n;
}

/**
 * A copy is shown as text: whatever is in it, only our own elements come out, no pictures, and
 * links to the web alone.
 * @return (void)
 */
static void shown(void) {
    static const char* const hostile =
        "# Head\n\nText **bold** and *slanted* [link](https://x.example/a_\\(b\\)) "
        "[bad](javascript:alert(1)) [file](file:///etc/passwd) ![a "
        "picture](https://t.example/p.gif)"
        "\n\n<script>alert(1)</script> <img src=x onerror=y>\n\n- one\n- two\n  - deep\n\n1. "
        "first\n"
        "2. second\n\n> quoted\n> more\n\n```js\nlet a = `<b>`;\n```\n\n| a | b |\n| --- | --- |\n"
        "| 1 | 2 \\| 3 |\n";
    Document* d  = doc_new(true);
    Element* top = el_new(d, NS_HTML, T_div);
    markdown_show(top, str_c(hostile));
    CHECK(count(top, T_script) == 0 && count(top, T_img) == 0);
    CHECK(count(top, T_a) == 1 && count(top, T_strong) == 1 && count(top, T_li) == 5);
    CHECK(count(top, T_pre) == 1 && count(top, T_blockquote) == 1 && count(top, T_td) == 2);
    Buf text = {0};
    node_text_content(&top->n, &text);
    CHECK(str_find(buf_str(&text), S("<script>alert(1)</script>")) >= 0);
    CHECK(str_find(buf_str(&text), S("2 | 3")) >= 0);
    CHECK(str_find(buf_str(&text), S("a picture")) >= 0);
    buf_free(&text);
    static const char* const rows[] = {"*", "[", "> ", "`", "- ", "![", "<", "| ", "**a ", "[a]("};
    for (size_t i = 0; i < ARRAY_LEN(rows); i++) {
        Buf b           = {0};
        const f64 start = cpu_ms();
        while (b.n < 100000)
            buf_puts(&b, str_c(rows[i]));
        markdown_show(el_new(d, NS_HTML, T_div), buf_str(&b));
        if (cpu_ms() - start > 1500)
            fprintf(stderr, "\"%s\" took %.0f ms\n", rows[i], cpu_ms() - start);
        CHECK(cpu_ms() - start < 1500);
        buf_free(&b);
    }
    doc_free(d);
}

/**
 * Private windows keep the address alone, unless the user asks for a copy.
 * @return (void)
 */
static void in_private(void) {
    Tab* t = private_window(S("about:blank"));
    CHECK(t != NULL);
    if (!t)
        return;
    Win* w = t->win;
    KEEP_APP;
    app_enter(w->owner);
    const size_t known = keeps_all()->all.n;
    set_z(&t->url, S("https://quiet.example/"));
    page_load_html(t->page, S("<title>Quiet</title><p>Words that nobody else reads"),
                   S("https://quiet.example/"));
    page_run(t->page, 2000);
    win_command(w, CMD_BOOKMARK);
    for (int i = 0; i < 10; i++) {
        app_pump(4);
        os_sleep(1);
    }
    CHECK(profile_mark_find(&app_home()->prof, S("https://quiet.example/")) >= 0);
    CHECK(keeps_all()->all.n == known);
    win_command(w, CMD_CLOSE_WINDOW);
    app_pump(4);
}

/**
 * All of it is there after a new start.
 * @return (void)
 */
static void after_a_start(void) {
    bool busy;
    Buf b = {0};
    app_free();
    CHECK(app_init(g_dir, false, &busy));
    CHECK(!keeps_there());
    app_open_initial(NULL, 0);
    rest(3);
    CHECK(str_find(copy_of("https://tea.example/", &b), S("80 degrees")) >= 0);
    CHECK(keeps_find(keeps_all(), S("https://marks.example/"))->highs.n == 1);
    buf_free(&b);
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    bool busy;
    alarm(120);
    keep_settle_ms = 1;
    if (!scratch_new(g_dir, "keepui"))
        return 1;
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(win(), 1200, 800, 1);
    rest(3);
    keeping();
    brought_back();
    highlights();
    opened_again();
    found();
    shown();
    in_private();
    after_a_start();
    app_free();
    file_remove_all(g_dir);
    TEST_DONE();
}
