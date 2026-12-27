#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define TABLE "<table id=t><tr><th>Name<th>Sum<tr><td id=c>oil<td>-12<tr><td>=1+1<td>7</table>"

/**
 * Start the browser with pages in processes of their own, or without.
 * @param apart (bool)
 * @return (void)
 */
static void begin(bool apart) {
    spoil();
    browser_quit();
    browser_start((Start){.env = apart ? "BROWSER_PROCESSES=1" : "BROWSER_PROCESSES=0"});
}

/**
 * Choose an item from the context menu of an element.
 * @param selector (const char*)
 * @param item (const char*)
 * @return (void)
 */
static void choose(const char* selector, const char* item) {
    ask("at %s", selector);
    ask("click @ 2");
    see("ask menu");
    const char* s = ask("pick %s", item);
    if (has(s, "pick: no"))
        fail("%s: %.300s", item, s);
}

/**
 * Take a page along in every way that menus and commands have.
 * @return (void)
 */
static void ways(void) {
    show("<h1>Head</h1><p id=p style='display:inline-block'>Some <b>bold</b> and <a "
         "href='/q?utm_source=1&k=2'>link</a></p>" TABLE);
    js("document.title = 'a/b: ../../.x'");
    see("title=\"a/b");
    command(CMD_PAGE_MARKDOWN);
    see_ask("clip", "# Head\n\nSome **bold** and [link](");
    CHECK(has(ask("clip"), "/q?k=2)"));
    js("getSelection().selectAllChildren(document.querySelector('b'))");
    command(CMD_TEXT_MARKDOWN);
    see_ask("clip", "clip: **bold**\n");
    js("getSelection().selectAllChildren(p)");
    choose("#p", "Copy as Markdown");
    see_ask("clip", "clip: Some **bold** and [link](");
    choose("#c", "Copy Table");
    see_ask("clip", "clip: Name\tSum\noil\t-12\n'=1+1\t7\n");
    choose("#c", "Save Table as CSV\xE2\x80\xA6");
    see("ask save");
    CHECK(has(ask("state"), "a-b- ..-..-.x.csv"));
    ask("field ~dir~/t.csv");
    answer("save", "", "Save");
    see_file("t.csv", "Name,Sum\r\noil,-12\r\n\"'=1+1\",7\r\n");
    choose("#c", "Save Table as JSON\xE2\x80\xA6");
    see("ask save");
    ask("field ~dir~/t.json");
    answer("save", "", "Save");
    see_file("t.json", "{\"Name\": \"oil\", \"Sum\": \"-12\"}");
    command(CMD_SAVE_MARKDOWN);
    see("ask save");
    ask("field ~dir~/p.md");
    answer("save", "", "Save");
    see_file("p.md", "/page/");
    see_file("p.md", "| oil | -12 |");
    command(CMD_SAVE_MARKDOWN);
    see("ask save");
    ask("field ~dir~/none.md");
    answer("save", "", "Cancel");
    rest(200);
    no_file("none.md");
}

/**
 * The same with the page in a process of its own.
 * @return (void)
 */
static void ways_apart(void) {
    begin(true);
    ways();
    CHECK(process_of(0) > 0);
}

/**
 * And in that of the browser.
 * @return (void)
 */
static void ways_here(void) {
    begin(false);
    ways();
    CHECK(process_of(0) == 0);
}

/**
 * What is selected in a frame of the page is taken from there.
 * @return (void)
 */
static void in_frame(void) {
    begin(true);
    serve("/inner", "text/html", "<p id=q>in the <i>frame</i></p>");
    show("<p>outside</p><iframe src=/inner width=300 height=100></iframe>");
    expect("document.querySelector('iframe').contentDocument.body.innerText.trim()",
           "in the frame");
    click("iframe");
    js("{const w = document.querySelector('iframe').contentWindow; "
       "w.getSelection().selectAllChildren(w.document.querySelector('p'))}");
    command(CMD_TEXT_MARKDOWN);
    see_ask("clip", "clip: in the *frame*\n");
}

/**
 * A page can neither ask for any of this nor change what is copied after the user has asked.
 * @return (void)
 */
static void hostile(void) {
    begin(true);
    show("<p>first</p>");
    command(CMD_PAGE_MARKDOWN);
    see_ask("clip", "first");
    show("<script>for (const c of ['copyAsMarkdown', 'exportMarkdown', 'savePage']) "
         "document.execCommand(c); document.title = 'x'.repeat(1e5) + '/../../y'</script>second"
         "<p>[a](javascript:alert(1)) <a href='javascript:alert(1)'>go</a>"
         "<p style='display:none'>unseen</p>");
    rest(200);
    CHECK(has(ask("clip"), "first") && !has(ask("clip"), "second"));
    command(CMD_PAGE_MARKDOWN);
    see_ask("clip", "second\n\n\\[a](javascript:alert(1)) go");
    CHECK(!has(ask("clip"), "unseen"));
    command(CMD_SAVE_MARKDOWN);
    see("ask save");
    CHECK(!has(ask("state"), "/../"));
    answer("save", "", "Cancel");
}

/**
 * A page that hangs keeps no window waiting, and its text comes when it goes on.
 * @return (void)
 */
static void slow(void) {
    begin(true);
    show("<p>late</p><script>onclick = () => { const t = Date.now(); while (Date.now() - t < "
         "1500); }</script>");
    click("p");
    command(CMD_PAGE_MARKDOWN);
    see("tab ");
    see_ask("clip", "clip: late");
}

/**
 * A private window leaves nothing of what was copied or saved in the profile.
 * @return (void)
 */
static void in_private(void) {
    begin(true);
    serve("/quokka", "text/html", "<title>quokka</title><p>quokka text</p>");
    command(CMD_NEW_PRIVATE);
    see("private\n");
    go("~h~/quokka");
    command(CMD_PAGE_MARKDOWN);
    see_ask("clip", "clip: quokka text");
    command(CMD_SAVE_MARKDOWN);
    see("ask save");
    ask("field ~dir~/kept.md");
    answer("save", "", "Save");
    see_file("kept.md", "# quokka");
    browser_quit();
    static const char* const files[] = {"history", "session", "downloads", "sites", "settings"};
    for (size_t i = 0; i < ARRAY_LEN(files); i++) {
        Buf b = {0};
        file_read(text("~dir~/profile/%s", files[i]), &b);
        CHECK(str_find(buf_str(&b), S("quokka")) < 0);
        buf_free(&b);
    }
    browser_start((Start){0});
}

/**
 * The reader and the page below give the same article.
 * @return (void)
 */
static void in_reader(void) {
    begin(true);
    show(
        "<nav>Menu</nav><main><h1>Lamp</h1><script>for (let i = 0; i < 20; i++) document.write("
        "'<p>The keeper climbed the stairs every evening, lit the lamp, and wrote in the book what "
        "the weather had been, and which ships had passed since the morning.</p>')</script>");
    command(CMD_READER);
    expect("location.href", "about:reader");
    command(CMD_PAGE_MARKDOWN);
    see_ask("clip", "clip: # Lamp\n\nThe keeper climbed");
    CHECK(!has(ask("clip"), "Menu"));
}

static const Case cases[] = {
    RUN("page in its process", ways_apart),
    RUN("page in this process", ways_here),
    RUN("selection in a frame", in_frame),
    RUN("hostile page", hostile),
    RUN("page that hangs", slow),
    RUN("private window", in_private),
    RUN("reader", in_reader),
};
SUITE_MAIN("export", cases)
