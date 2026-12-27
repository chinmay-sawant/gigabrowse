#include "../../src/shell/shell.h"
#include "kit/kit.h"
#include "os.h"

#define THINGS                                                                                     \
    "<p><a id=link href='/r?body=other'>link</a></p><p><a id=both href='/r?body=other'><img "      \
    "id=in alt='' style='width:40px;height:40px' src='/dot.gif'></a></p><img id=img alt='' "       \
    "style='width:40px;height:40px' src='/dot.gif'><p><input id=field value='some text'></p>"      \
    "<p><span id=words>words</span></p><div id=empty style='height:80px'></div><p>end</p>"

/**
 * Close menus and refuse whatever is asked until nothing is asked any more.
 * @return (void)
 */
static void refuse(void) {
    for (int i = 0; i < 10; i++) {
        const char* s = ask("state");
        if (strncmp(s, "ask ", 4))
            return;
        if (has(s, "ask menu"))
            ask("unmenu");
        else if (has(ask("button Cancel"), "no Cancel") && has(ask("button Stay"), "no Stay"))
            ask("button OK");
    }
    fail("it asks for ever: %.300s", ask("state"));
}

/**
 * Go back to one window with one tab that shows the things, whatever an item has done.
 * @return (void)
 */
static void settle(void) {
    refuse();
    for (int i = 0; i < 20 && !strncmp(ask("state"), "private", 7); i++) {
        command(CMD_CLOSE_WINDOW);
        refuse();
    }
    if (has(ask("state"), "no window"))
        command(CMD_NEW_WINDOW);
    for (int i = 0; i < 20 && count_of(ask("windows"), "window ") > 1; i++) {
        command(CMD_CLOSE_WINDOW);
        refuse();
    }
    key("esc");
    for (int i = 0; i < 40 && count_of(ask("state"), "\n  tab ") > 1; i++) {
        command(CMD_CLOSE_TAB);
        refuse();
    }
    go("~h~/things");
    refuse();
    expect("document.title", "things");
}

/**
 * Serve the page with the things.
 * @return (void)
 */
static void start(void) {
    spoil();
    serve("/things", "text/html", text("<!DOCTYPE html><title>things</title>%s", THINGS));
    serve_bytes("/dot.gif", "image/gif",
                str_n("GIF89a\1\0\1\0\x80\0\0\xff\0\0\0\0\0,\0\0\0\0\1\0\1\0\0\2\2D\1\0;", 35));
    settle();
}

/**
 * Take the name of the next item that can be pressed out of a list.
 * @param at (const char**) goes on behind it
 * @return (const char*) NULL at the end
 */
static const char* next_item(const char** at) {
    for (const char* s; (s = strstr(*at, "  item "));) {
        s += strlen("  item ");
        size_t n = strcspn(s, "\n");
        *at      = s + n;
        Str t    = str_n(s, n);
        if (str_eq(t, S("--")) || str_ends(t, S(" (off)")))
            continue;
        if (str_ends(t, S(" (on)")))
            t.n -= strlen(" (on)");
        return text("%.*s", STR_ARG(t));
    }
    return NULL;
}

/**
 * Press every item of the menu bar, each from the same page.
 * @return (void)
 */
static void menu_bar(void) {
    start();
    const char* list = ask("menubar");
    int pressed      = 0;
    if (has(list, "none on this system"))
        return;
    for (const char* item; (item = next_item(&list));) {
        if (has(item, "/Quit "))
            continue;
        const char* s = ask("menubar %s", item);
        if (has(s, "menubar: no "))
            fail("%s: %.200s", item, s);
        pressed += !*s;
        settle();
    }
    if (pressed < 50)
        fail("only %d items could be pressed", pressed);
    CHECK(has(ask("menubar File/Nothing Like It"), "no File/Nothing Like It"));
    CHECK(has(ask("menubar"), "/Restart to Update (off)"));
    CHECK(has(ask("menubar GigaBrowse/Hide Others"), "not in a hidden run"));
}

/**
 * Press every item of the menu that a line of the script opens, each from the same page.
 * @param before (const char*) code to run in the page first
 * @param open (const char*)
 * @param want (const char*) an item that has to be there
 * @param first (const char*) NULL, or a line to begin with in a new browser for each item: these
 *     items change the part of the interface that the menu belongs to
 * @return (void)
 */
static void walk(const char* before, const char* open, const char* want, const char* first) {
    if (first) {
        fresh();
        settle();
        ask("%s", first);
    }
    js(before);
    if (has(ask("%s", open), "no "))
        fail("nothing to open a menu of: %s in %.900s", open, ask("ax"));
    see("ask menu");
    const char* list = ask("unmenu");
    if (!has(list, want))
        fail("%s: no \"%s\" in %.600s", open, want, list);
    for (const char* item; (item = next_item(&list));) {
        if (first)
            fresh();
        settle();
        if (!os_brand.meta_keys && str_starts(str_c(item), S("Close")))
            continue;
        if (first)
            ask("%s", first);
        js(before);
        ask("%s", open);
        see("ask menu");
        const char* s = ask("pick %s", item);
        if (has(s, "pick: no"))
            fail("%s: %.200s", open, s);
    }
    settle();
}

/**
 * Press every item of the context menus of a page.
 * @return (void)
 */
static void page_menus(void) {
    static const struct {
        const char *before, *selector, *want;
    } on[] = {{"1", "#link", "Preview Link"},
              {"1", "#in", "Copy Image Address"},
              {"1", "#img", "Open Image in New Tab"},
              {"document.getElementById('field').select()", "#field", "Select All"},
              {"getSelection().selectAllChildren(words)", "#words", "Search with"},
              {"1", "#empty", "View Page Source"}};

    start();
    for (size_t i = 0; i < ARRAY_LEN(on); i++) {
        const char* find = text("at %s", on[i].selector);
        ask("%s", find);
        walk(on[i].before, "click @ 2", on[i].want, NULL);
    }
}

/**
 * Press every item of the menus of the interface around the page.
 * @return (void)
 */
static void chrome_menus(void) {
    start();
    walk("1", "axdo accessibilityPerformShowMenu things", "Duplicate", "access motion 1");
    walk("1", "axdo accessibilityPerformShowMenu Address and search, ~h~/things", "Site Settings",
         "access motion 1");
    walk("1", "axdo accessibilityPerformShowMenu Back", "Tabs in Sidebar", "access motion 1");
    if (has(ask("menubar"), "none on this system"))
        return;
    walk("1", "axdo accessibilityPerformShowMenu New Folder, open folder, 1 tab", "Rename",
         "menubar Window/New Folder with This Tab");
}

static const Case cases[] = {
    RUN("menu bar", menu_bar),
    RUN("context menus of pages", page_menus),
    RUN("menus around the page", chrome_menus),
};
SUITE_MAIN("menus", cases)
