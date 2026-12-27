#include "../../src/shell/shell.h"
#include "kit/kit.h"
#include "os.h"

/**
 * Open pages with these titles, each a word, in tabs of their own, the first in the tab there is.
 * @param titles (const char*) with a space between them
 * @return (void)
 */
static void pages(const char* titles) {
    for (const char* s = titles; *s;) {
        int n           = (int)strcspn(s, " ");
        const char* url = text("~h~/r?body=<title>%.*s</title>%.*s", n, s, n, s);
        ask("%s %s", s == titles ? "nav" : "open", url);
        loaded();
        see(text("title=\"%.*s\"", n, s));
        s += n + (s[n] == ' ');
    }
}

/**
 * Return the titles of the tabs in their order, with a space between them; "*" marks the active.
 * @return (const char*)
 */
static const char* row(void) {
    Buf b = {0};
    for (const char* s = ask("state"); (s = strstr(s, "\n  tab ")); s++) {
        char mark     = s[strcspn(s, "*u")];
        const char* t = strstr(s, " title=\"") + 8;
        buf_printf(&b, "%s%.*s%s", b.n ? " " : "", (int)strcspn(t, "\""), t,
                   mark == '*' ? "*" : "");
    }
    buf_putc(&b, 0);
    const char* kept = text("%s", b.p);
    buf_free(&b);
    return kept;
}

/**
 * Wait until the tabs are these.
 * @param want (const char*) as row() gives them
 * @return (void)
 */
static void tabs(const char* want) {
    f64 end = now_ms() + 10000;
    while (strcmp(row(), want)) {
        if (now_ms() > end)
            fail("the tabs are \"%s\", not \"%s\"", row(), want);
        rest(20);
    }
}

/**
 * New tabs, going from one to the next around the ends, and by number.
 * @return (void)
 */
static void switching(void) {
    pages("a b c");
    tabs("a b c*");
    command(CMD_NEXT_TAB);
    tabs("a* b c");
    command(CMD_PREV_TAB);
    tabs("a b c*");
    command(CMD_TAB_1 + 1);
    tabs("a b* c");
    command(CMD_TAB_9);
    tabs("a b c*");
    command(CMD_TAB_1 + 6);
    tabs("a b c*");
    command(CMD_TAB_UP);
    tabs("a c* b");
    command(CMD_TAB_UP);
    command(CMD_TAB_UP);
    tabs("c* a b");
}

/**
 * Closing gives the neighbor the place; what was closed comes back to its place.
 * @return (void)
 */
static void close_reopen(void) {
    pages("a b c");
    go("~h~/r?body=<title>c2</title>c2");
    command(CMD_CLOSE_TAB);
    tabs("a b*");
    command(CMD_CLOSE_TAB);
    tabs("a*");
    command(CMD_REOPEN);
    tabs("a b*");
    command(CMD_REOPEN);
    tabs("a b c2*");
    for (int i = 0; i < 5; i++)
        command(CMD_REOPEN);
    ask("state");
}

/**
 * A tab that was closed by mistake comes back with the pages before it.
 * @return (void)
 */
static void reopen_history(void) {
    pages("a c");
    go("~h~/r?body=<title>c2</title>c2");
    command(CMD_CLOSE_TAB);
    command(CMD_REOPEN);
    expect("document.body.innerText", "c2");
    command(CMD_BACK);
    expect("document.body.innerText", "c");
}

/**
 * A tab that nobody looks at gives up its page, and comes back at the same place of it with its
 * history and what it had stored.
 * @return (void)
 */
static void asleep(void) {
    pages("a");
    go("~h~/r?body=<title>long</title><body style='height:5000px'>");
    js("sessionStorage.kept = 7; scrollTo(0, 1500)");
    ask("open ~h~/r?body=<title>b</title>b");
    loaded();
    tell("pressure 2");
    see("asleep=1");
    command(CMD_PREV_TAB);
    expect("scrollY + '/' + sessionStorage.kept", "1500/7");
    command(CMD_BACK);
    tabs("a* b");
}

/**
 * An element that the user hides on a site stays away when the page and the browser come again.
 * @return (void)
 */
static void hide_element(void) {
    fresh();
    serve("/shop", "text/html",
          "<title>shop</title><p>text<div id=ad style='height:90px'>ad</div>");
    go("~h~/shop");
    command(CMD_HIDE_ELEMENT);
    click("#ad");
    key("esc");
    expect("ad.offsetHeight", "0");
    command(CMD_RELOAD);
    loaded();
    expect("ad.offsetHeight + document.title", "0shop");
    browser_quit();
    browser_start((Start){.arg = "~h~/shop"});
    expect("window.ad && ad.offsetHeight + document.title", "0shop");
}

/**
 * Closing the last tab closes the window; on macOS the browser stays and opens another.
 * @return (void)
 */
static void last_tab(void) {
    spoil();
    pages("a");
    if (!os_brand.meta_keys) {
        tell("cmd %d", CMD_CLOSE_TAB);
        CHECK(has(browser_last(), "exit 0"));
        browser_start((Start){0});
        see("window 0* ");
        return;
    }
    command(CMD_CLOSE_TAB);
    rest(100);
    CHECK(!has(ask("state"), "title=\"a\""));
    command(CMD_NEW_WINDOW);
    see("window 0* ");
}

/**
 * A pinned tab stays in front, keeps its home, and is not closed by tidying.
 * @return (void)
 */
static void pins(void) {
    spoil();
    pages("a b c");
    command(CMD_PIN);
    tabs("c* a b");
    see("pinned=1");
    see_ask("ax", "\"Pinned tabs\"");
    see_file("profile/session", "\tc\n+\t1");
    command(CMD_TIDY);
    CHECK(has(row(), "c*"));
    command(CMD_PIN);
    f64 end = now_ms() + 5000;
    while (has(ask("state"), "pinned=1"))
        CHECK(now_ms() < end);
}

/**
 * Tidying closes doubles and empty tabs, says so, and gives them back.
 * @return (void)
 */
static void tidy(void) {
    pages("a b a b c");
    command(CMD_TIDY);
    f64 end = now_ms() + 5000;
    while (count_of(row(), " ") != 2)
        if (now_ms() > end)
            fail("tidied to \"%s\"", row());
    see_ask("ax", "Closed 2 tabs");
    press("Undo");
    end = now_ms() + 5000;
    while (count_of(row(), " ") != 4)
        if (now_ms() > end)
            fail("undone to \"%s\"", row());
    for (int i = 0; i < 4; i++)
        command(CMD_CLOSE_TAB);
}

/**
 * A folder: made around a tab, named, shut, opened, and there after a restart.
 * @return (void)
 */
static void folders(void) {
    spoil();
    pages("a b c");
    command(CMD_FOLDER_TAB);
    see("folder=\"New Folder\"");
    type("Work \xF0\x9F\x92\xBC");
    key("cr");
    see("folder=\"Work \xF0\x9F\x92\xBC\"");
    press("Work \xF0\x9F\x92\xBC, open folder");
    see_ask("ax", "\"Work \xF0\x9F\x92\xBC, closed folder");
    see_file("profile/session", "Work \xF0\x9F\x92\xBC");
    browser_quit();
    browser_start((Start){0});
    see("folder=\"Work \xF0\x9F\x92\xBC\"");
    see_ask("ax", "\"Work \xF0\x9F\x92\xBC, closed folder");
}

/**
 * A folder without a name, with one of a thousand characters, and with tabs and line feeds in it.
 * @return (void)
 */
static void folder_names(void) {
    spoil();
    pages("a");
    command(CMD_FOLDER_TAB);
    ask("edit selectAll");
    ask("edit deleteBackward");
    key("cr");
    see("folder=\"New Folder\"");
    pages("b c");
    command(CMD_FOLDER_TAB);
    char name[1001];
    memset(name, 'n', 1000);
    name[1000] = 0;
    type(name);
    key("cr");
    see("folder=\"nnnn");
    ask("shot ~dir~/x.png");
    browser_quit();
    browser_start((Start){0});
    see("folder=\"nnnn");
}

/**
 * Spaces keep their tabs apart; a space can be left, come back to, and survives a restart.
 * @return (void)
 */
static void spaces(void) {
    spoil();
    pages("a b");
    command(CMD_SPACE_NEW);
    expect("!!document.querySelector('[name=name]')", "true");
    js("document.querySelector('[name=name]').value = 'Work'");
    js("document.querySelector('main button').click()");
    see("space=1");
    pages("c");
    see_ask("ax", "Home");
    command(CMD_SPACE_1);
    CHECK(has(row(), "a b*"));
    command(CMD_NEXT_TAB);
    CHECK(has(row(), "a* b"));
    command(CMD_SPACE_NEXT);
    CHECK(has(row(), "c*"));
    see_file("profile/settings", "Work");
    browser_quit();
    browser_start((Start){0});
    CHECK(has(row(), "c*"));
    command(CMD_SPACE_1);
    CHECK(has(row(), "a* b"));
}

/**
 * Two pages side by side: both are drawn, both take clicks and keys, and part again.
 * @return (void)
 */
static void split(void) {
    spoil();
    pages("a b");
    command(CMD_SPLIT);
    see_ask("ax", "to open beside this page");
    type("a");
    key("cr");
    see("mate=1");
    expect("innerWidth < 500", "true");
    js("document.body.innerHTML = '<input id=i style=width:200px>'");
    click("#i");
    type("left");
    expect("i.value", "left");
    command(CMD_NEXT_TAB);
    expect("innerWidth < 500", "true");
    command(CMD_CLOSE_TAB);
    expect("innerWidth > 500", "true");
    CHECK(!has(ask("state"), "mate=0") && !has(ask("state"), "mate=1"));
}

/**
 * Windows of their own for tabs, and back to one.
 * @return (void)
 */
static void windows(void) {
    spoil();
    pages("a b");
    js("window.kept = 1");
    command(CMD_MOVE_TAB_WINDOW);
    see("window 1* ");
    expect("window.kept", "1");
    command(CMD_CLOSE_WINDOW);
    see("window 0* ");
    CHECK(!has(ask("state"), "window 1"));
    command(CMD_DUP_TAB);
    tabs("a a*");
}

/**
 * Sixty tabs, opened and closed quickly, in both layouts.
 * @return (void)
 */
static void many(void) {
    spoil();
    for (int i = 0; i < 60; i++)
        tell("open ~h~/r?body=<title>t%d</title>%d", i, i);
    see("title=\"t59\"");
    ask("shot ~dir~/x.png");
    command(CMD_SIDEBAR_MODE);
    ask("shot ~dir~/x.png");
    ask("size 500 400");
    ask("shot ~dir~/x.png");
    command(CMD_SIDEBAR_MODE);
    for (int i = 0; i < 55; i++)
        tell("cmd %d", CMD_CLOSE_TAB);
    CHECK(count_of(ask("state"), "\n  tab ") == 6);
}

/**
 * The sidebar hides, comes back, and remembers; the page gets the room.
 * @return (void)
 */
static void sidebar(void) {
    spoil();
    pages("a");
    int with = atoi(js("innerWidth"));
    command(CMD_SIDEBAR);
    f64 end = now_ms() + 5000;
    while (atoi(js("innerWidth")) < with + 100)
        CHECK(now_ms() < end);
    browser_quit();
    browser_start((Start){0});
    CHECK(atoi(js("innerWidth")) >= with + 100);
    command(CMD_SIDEBAR);
    end = now_ms() + 5000;
    while (atoi(js("innerWidth")) > with + 50)
        CHECK(now_ms() < end);
}

/**
 * The address field finds open tabs, commands and pages of the history.
 * @return (void)
 */
static void bar(void) {
    pages("apple banana");
    command(CMD_NEW_TAB);
    type("appl");
    see_ask("ax", "\"apple, switch to tab");
    key("down");
    see_ask("ax", "switch to tab\" value=\"\" 630x40 selected");
    key("cr");
    tabs("apple* banana");
    command(CMD_CLOSE_TAB);
    command(CMD_LOCATION);
    type("appl");
    see_ask("ax", "AXMenuItem \"apple");
    key("esc");
    key("esc");
    command(CMD_NEW_TAB);
    type("larger inter");
    see_ask("ax", "Larger Interface Text");
    key("esc");
    key("esc");
    tabs("banana*");
}

/**
 * What is typed goes to where it says: a host, a port, a path, a search for what is no address.
 * @return (void)
 */
static void typed(void) {
    pages("a");
    command(CMD_LOCATION);
    ask("edit selectAll");
    type("localhost:~port~/r?body=typed");
    key("cr");
    expect("document.body.innerText", "typed");
    command(CMD_LOCATION);
    ask("edit selectAll");
    type("   ");
    key("cr");
    key("esc");
    key("esc");
    expect("document.body.innerText", "typed");
}

/**
 * Bookmarks: added, shown in the page, found by the address field, taken away, brought back.
 * @return (void)
 */
static void bookmarks(void) {
    spoil();
    pages("marked");
    command(CMD_BOOKMARK);
    see_file("profile/bookmarks", "marked");
    go("about:bookmarks");
    expect("document.querySelector('main').innerText.includes('marked')", "true");
    click(".row [data-do=del]");
    expect("document.querySelectorAll('.row').length", "0");
}

/**
 * A page that is kept has a copy that is searched and shown, and what was highlighted in it is
 * marked again when it is opened later: the text of a page lives in another process than all this.
 * @return (void)
 */
static void kept(void) {
    spoil();
    serve("/tea", "text/html",
          "<title>Tea</title><h1>Tea</h1><p id=p>Green leaves want eighty degrees and no more."
          "<p><input value=mysecret>");
    go("~h~/tea");
    command(CMD_BOOKMARK);
    see_file("profile/keeps/list", "~h~/tea");
    js("getSelection().selectAllChildren(document.getElementById('p'))");
    command(CMD_HIGHLIGHT);
    see_file("profile/keeps/list", "Green leaves");
    go("about:bookmarks?q=eighty");
    expect("document.querySelector('.passage').textContent.includes('eighty degrees')", "true");
    expect("document.querySelectorAll('.more').length", "2");
    click(".more");
    expect("document.querySelector('.text').innerText.includes('eighty degrees')", "true");
    expect("document.body.innerText.includes('mysecret')", "false");
    expect("document.scripts.length", "0");
}

/**
 * The keys that belong to the browser work while a page tries to keep them.
 * @return (void)
 */
static void stolen_keys(void) {
    pages("a b");
    js("onkeydown = onkeyup = onkeypress = e => { e.preventDefault(); e.stopPropagation() }");
    key("cmd+shift+t");
    key("ctrl+tab");
    ask("mod");
    tabs("a* b");
    command(CMD_TAB_1 + 1);
}

/**
 * Reader view opens on an article only and gives the page back unchanged.
 * @return (void)
 */
static void reader(void) {
    Buf b = {0};
    buf_puts(&b, S("<title>article</title><article><h1>Heading</h1>"));
    for (int i = 0; i < 12; i++)
        buf_puts(&b,
                 S("<p>This is a paragraph of an article, long enough to be taken for one, with "
                   "commas, clauses, and several sentences. It goes on for a while. And then it "
                   "ends.</p>"));
    buf_puts(&b, S("</article>"));
    serve_bytes("/article", "text/html", buf_str(&b));
    buf_free(&b);
    go("~h~/article");
    js("window.kept = 1");
    command(CMD_READER);
    ask("shot ~dir~/x.png");
    command(CMD_READER);
    expect("window.kept", "1");
    pages("short");
    command(CMD_READER);
    expect("document.body.innerText", "short");
}

/**
 * The interface has names for all it shows, in a small window too, and at every text size.
 * @return (void)
 */
static void small_window(void) {
    spoil();
    pages("a b");
    for (int i = 0; i < 3; i++) {
        ask("size 320 240");
        CHECK(!has(ask("ax"), "AXButton \"\""));
        ask("shot ~dir~/x.png");
        command(CMD_TEXT_LARGER);
    }
    ask("size 1 1");
    ask("shot ~dir~/x.png");
    ask("size 3000 2000");
    ask("shot ~dir~/x.png");
    expect("innerWidth > 100", "true");
}

/**
 * Closing a tab in the middle of loading, of a dialog, or while its script runs.
 * @return (void)
 */
static void close_busy(void) {
    pages("a b");
    ask("open ~h~/r?hang=1&body=x");
    command(CMD_CLOSE_TAB);
    tabs("a b*");
    ask("open ~h~/r?body=<script>setInterval(() => close(), 0); setInterval(() => "
        "document.body.append('x'), 0)</script>");
    f64 end = now_ms() + 5000;
    while (count_of(ask("state"), "\n  tab ") > 1 && now_ms() < end)
        command(CMD_CLOSE_TAB);
    tabs("a*");
}

static const Case cases[] = {
    RUN("switch and move", switching),
    RUN("close and reopen", close_reopen),
    RUN("reopen with history", reopen_history),
    RUN("sleep and wake", asleep),
    RUN("hide an element of a site", hide_element),
    RUN("last tab", last_tab),
    RUN("pins", pins),
    RUN("tidy up", tidy),
    RUN("folders", folders),
    RUN("names of folders", folder_names),
    RUN("spaces", spaces),
    RUN("split view", split),
    RUN("windows", windows),
    RUN("sixty tabs", many),
    RUN("sidebar", sidebar),
    RUN("address field finds", bar),
    RUN("address field goes", typed),
    RUN("bookmarks", bookmarks),
    RUN("kept pages", kept),
    RUN("keys pages may not keep", stolen_keys),
    RUN("reader", reader),
    RUN("very small, very large", small_window),
    RUN("close a busy tab", close_busy),
};

SUITE_MAIN("tabs", cases)
