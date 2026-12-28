#include "../../src/shell/keep_find.h"
#include "../../src/shell/keep_show.h"
#include "../../src/shell/keep_side.h"
#include "../../src/shell/keep_ui.h"
#include "../../src/shell/layers.h"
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
 * Find how many pages a search gives.
 * @param typed (const char*)
 * @return (int)
 */
static int many(const char* typed) {
    KeepHits hits = {0};
    keeps_search(str_c(typed), SIZE_MAX, 0, &hits);
    const int n = (int)hits.n;
    keep_hits_free(&hits);
    return n;
}

/**
 * Return the place of the bookmark that is in a collection.
 * @return (int)
 */
static int tea_at(void) { return profile_mark_find(&app.prof, S("https://tea.example/")); }

/**
 * Collections, smart ones, what is still to be read, and the mark for a site.
 * @return (void)
 */
static void collected(void) {
    Win* w      = win();
    const int f = marks_folder_new(&app.prof, S("Two words"), (int)app.prof.marks.n, 0);
    const int i = profile_mark_find(&app.prof, S("https://tea.example/"));
    CHECK(marks_put(&app.prof, i, f, NULL));
    CHECK(many("in:\"Two words\"") == 1 && many("in:\"two words\" steeped") == 1);
    CHECK(many("in:Other") == 0 && many("in:\"Two words\" is:unread") == 1);
    CHECK(many("after:2020 before:2024") == 0 && many("steeped after:2020") == 1);
    keeps_view_put(keeps_all(), 0, S("Tea to read"), S("steeped is:unread"));

    const int unread = many("is:unread");
    show("<title>Tea</title><p>Green tea is steeped<div style='height:5000px'></div>",
         "https://tea.example/");
    win_tab(w)->t_load = now_ms() - 10000;
    rest(3);
    CHECK(many("is:unread") == unread);
    page_scroll_to(win_tab(w)->page, 0, 1e6f, false);
    for (int n = 0; n < 600 && many("is:unread") == unread; n++)
        rest(1);
    CHECK(many("is:unread") == unread - 1);

    CHECK(keep_of_site(S("https://tea.example/other")) == 1);
    CHECK(keep_of_site(S("https://never.example/")) == 0);
    Keep* tea = keeps_find(keeps_all(), S("https://tea.example/"));
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Shut")), .id = 77, .lock = true});
    tea->space = 77;
    CHECK(keep_of_site(S("https://tea.example/")) == 0);
    keep_pump(now_ms());
    CHECK(keep_of_site(S("https://tea.example/")) == 0 && many("steeped") == 0);
    CHECK(marks_inside(&app.prof, marks_up(&app.prof, tea_at()), NULL) == 0);
    tea->space = 0;
    free(app.prof.set.spaces.p[--app.prof.set.spaces.n].name);
    keep_pump(now_ms());
    CHECK(keep_of_site(S("https://tea.example/")) == 1);

    win_navigate(w, S("about:bookmarks"));
    rest(30);
    Document* d   = page_document(win_tab(w)->page);
    Element* side = doc_by_id(d, ATOM("aside"));
    Buf text      = {0};
    CHECK(side != NULL);
    if (side)
        node_text_content(&side->n, &text);
    static const char* const parts[] = {"All", "To Read", "With Highlights", "Tea to read",
                                        "Two words"};
    for (size_t k = 0; k < ARRAY_LEN(parts); k++)
        CHECK(str_find(buf_str(&text), str_c(parts[k])) >= 0);
    text.n = 0;
    int n;
    keeps_markdown(S(""), false, &text, &n);
    CHECK(n >= 5 && str_find(buf_str(&text), S("## Tea\n")) >= 0 &&
          str_find(buf_str(&text), S("for the guests")) >= 0 &&
          str_find(buf_str(&text), S("> red fox")) >= 0 &&
          str_find(buf_str(&text), S("steeped at 80")) < 0);
    text.n = 0;
    keeps_markdown(S("guests"), true, &text, &n);
    CHECK(n == 1 && str_find(buf_str(&text), S("steeped at 80")) >= 0);
    buf_free(&text);
}

/**
 * A collection with quotes in its name is found, and opened from the column.
 * @return (void)
 */
static void quoted(void) {
    static const char* const names[] = {"The \"best\" tea", "\"Tea\"", "\"", "7\"\" and 5\"",
                                        "tea\\"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        const int up = marks_up(&app.prof, profile_mark_find(&app.prof, S("https://tea.example/")));
        Buf q = {0}, now = {0};
        CHECK(up >= 0);
        if (up < 0)
            return;
        set_z(&app.prof.marks.p[up].title, str_c(names[i]));
        keep_query_in(&q, str_c(names[i]));
        buf_puts(&q, S(" steeped"));
        buf_putc(&q, 0);
        CHECK(many(q.p) == 1);
        win_navigate(win(), S("about:bookmarks"));
        rest(30);
        page_eval(win_tab(win())->page,
                  S("[...document.querySelectorAll('#aside .one')].pop().click()"), &now);
        rest(10);
        now.n = 0;
        page_eval(win_tab(win())->page,
                  S("document.querySelectorAll('.row, #aside .keepit').length + "
                    "document.querySelector('#aside [aria-current] .label').textContent"),
                  &now);
        CHECK(now.n && now.p[0] == '1');
        CHECK_STR(str_sub(buf_str(&now), 1, now.n), str_c(names[i]));
        buf_free(&q);
        buf_free(&now);
    }
    CHECK(many("in:\"tea") == 0 && many("in:\"tea\\") == 1);
}

/**
 * With PICTURES=folder in the environment: draw the window into a file.
 * @param tag (const char*) the language
 * @param wide (int)
 * @return (void)
 */
static void picture(const char* tag, int wide) {
    const char* dir = getenv("PICTURES");
    char path[700];
    Buf b    = {0};
    Layers k = {0};
    Rect damage;
    if (!dir)
        return;
    Surface* s = surface_new(wide, 600);
    snprintf(path, sizeof path, "%s/keeps-%s-%d.png", dir, tag, wide);
    win_dirty(win(), DIRTY_UI | DIRTY_PAGES);
    layers_draw(win(), &k, &damage);
    layers_compose(win(), &k, s, (Rect){0, 0, win()->w, win()->h});
    CHECK(png_encode(s, &b) && file_write(path, buf_str(&b)));
    layers_free(&k);
    surface_free(s);
    buf_free(&b);
}

/**
 * The title and the buttons beside it stay in a narrow window in every language.
 * @return (void)
 */
static void narrow(void) {
    static const int widths[] = {640, 480, 360};
    for (int i = 0; i < LANGUAGES * (int)ARRAY_LEN(widths); i++) {
        const char* tag = words_languages[i / ARRAY_LEN(widths)].tag;
        const int wide  = widths[i % ARRAY_LEN(widths)];
        Buf out         = {0};
        language_choose(tag);
        win_resize(win(), (f32)wide, 600, 1);
        win_navigate(win(), S("about:bookmarks"));
        rest(30);
        page_eval(win_tab(win())->page,
                  S("[...document.querySelectorAll('.bar h1, #tools > *, #aside > *')].filter(e => "
                    "{ const r = e.getBoundingClientRect(), t = document.querySelector('.top')"
                    ".getBoundingClientRect(); return r.width && (r.left < t.left || r.right > "
                    "t.right || e.matches('h1') && e.scrollWidth > e.clientWidth + 1); })"
                    ".map(e => e.textContent).join('|')"),
                  &out);
        if (out.n)
            fprintf(stderr, "%s %d: %.*s\n", tag, wide, (int)out.n, out.p);
        CHECK(!out.n);
        picture(tag, wide);
        buf_free(&out);
    }
    language_choose("en");
    win_resize(win(), 1200, 800, 1);
    rest(10);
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
 * Start again without the list of what is kept.
 * @return (void)
 */
static void start_without_list(void) {
    bool busy;
    char path[700];
    app_free();
    snprintf(path, sizeof path, "%s/keeps/list", g_dir);
    CHECK(os_remove(path));
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    rest(3);
}

/**
 * Take out of a sealed copy what older versions did not write: the space it was made in.
 * @param path (const char*)
 * @return (void)
 */
static void make_older(const char* path) {
    Buf file = {0}, small = {0}, plain = {0}, out = {0};
    CHECK(file_read(path, &file) && file.n > 8);
    CHECK(session_unseal(g_dir, str_sub(buf_str(&file), 8, file.n), &small));
    CHECK(inflate_raw(buf_str(&small), &plain, 1 << 20) && plain.n > 8);
    small.n = 0;
    deflate_raw(str_sub(buf_str(&plain), 0, plain.n - 8), &small);
    buf_puts(&out, str_sub(buf_str(&file), 0, 8));
    CHECK(session_seal(g_dir, buf_str(&small), &out) && file_write(path, buf_str(&out)));
    buf_free(&file);
    buf_free(&small);
    buf_free(&plain);
    buf_free(&out);
}

/**
 * What was kept in a space with a lock stays behind it when the list is made again out of copies.
 * @return (void)
 */
static void lock_after_loss(void) {
    const Str url = S("https://behind.example/");
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Shut")), .id = 77, .lock = true});
    profile_save_settings(&app.prof);
    profile_mark_add(&app.prof, url, S("Behind"), -1);
    Keep* x  = keeps_get(keeps_all(), url);
    x->space = 77;
    CHECK(keep_copy_write(keeps_all(), x, &(KeepCopy){.title = S("Behind"), .text = S("text")}));
    CHECK(keep_hides(url));
    start_without_list();
    x = keeps_find(keeps_all(), url);
    CHECK(x && x->space == 77 && keep_hides(url));
    char* path = keep_copy_path(keeps_all(), x ? x->file : 0);
    make_older(path);
    free(path);
    start_without_list();
    x = keeps_find(keeps_all(), url);
    CHECK(x && x->space && x->copied > 0 && keep_hides(url));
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
    collected();
    quoted();
    narrow();
    in_private();
    after_a_start();
    lock_after_loss();
    app_free();
    file_remove_all(g_dir);
    TEST_DONE();
}
