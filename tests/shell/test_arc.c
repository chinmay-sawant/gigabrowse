#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "rows.h"
#include "../../src/shell/import.h"
#include <sys/stat.h>

/**
 * Append the entry of one item of the sidebar: its id, then the item.
 * @param b (Buf*)
 * @param id (int)
 * @param parent (const char*)
 * @param title (const char*) NULL for null
 * @param children (Str) ids with quotes, as in a list
 * @param data (const char*)
 * @return (void)
 */
static void put_item(Buf* b, int id, const char* parent, const char* title, Str children,
                     const char* data) {
    buf_printf(b, "\"I%d\",{\"id\":\"I%d\",\"parentID\":\"%s\",\"childrenIds\":[" STR_FMT "],", id,
               id, parent, STR_ARG(children));
    buf_puts(b, S("\"createdAt\":700000000.5,\"isUnread\":false,\"originatingDevice\":\"D\","));
    buf_printf(b, title ? "\"title\":\"%s\"," : "\"title\":null,", title);
    buf_printf(b, "\"data\":{%s}},", data);
}

/**
 * Append the items of a tree written as "a(Xb(Yc))d": small letters are tabs, a large one after a
 * bracket is the name of a folder. What is deeper comes first in the file, as the order there means
 * nothing.
 * @param b (Buf*)
 * @param at (const char**) moves to the end of the folder
 * @param parent (const char*)
 * @param id (int*) the last one that was given
 * @return (Buf) the ids of the children
 */
static Buf put_tree(Buf* b, const char** at, const char* parent, int* id) {
    Buf ids = {0};
    char data[120], own[16], name[2] = {0};
    for (; **at && **at != ')'; ++*at) {
        int me = ++*id;
        buf_printf(&ids, "%s\"I%d\"", ids.n ? "," : "", me);
        if (**at != '(') {
            snprintf(data, sizeof data,
                     "\"tab\":{\"savedTitle\":\"T%c\",\"savedURL\":\"https://%c.example/\"}", **at,
                     **at);
            put_item(b, me, parent, NULL, S(""), data);
            continue;
        }
        name[0] = *++*at;
        ++*at;
        snprintf(own, sizeof own, "I%d", me);
        Buf in = put_tree(b, at, own, id);
        put_item(b, me, parent, name, buf_str(&in), "\"list\":{}");
        buf_free(&in);
    }
    return ids;
}

/**
 * Append a container of a space with what is in it.
 * @param b (Buf*)
 * @param name (const char*) its id
 * @param tree (const char*)
 * @param id (int*)
 * @return (void)
 */
static void put_container(Buf* b, const char* name, const char* tree, int* id) {
    Buf in = put_tree(b, &tree, name, id);
    buf_printf(b, "\"%s\",{\"id\":\"%s\",\"parentID\":null,\"childrenIds\":[" STR_FMT "],", name,
               name, STR_ARG(buf_str(&in)));
    buf_puts(b, S("\"title\":null,\"data\":{\"itemContainer\":{\"containerType\":{}}}},"));
    buf_free(&in);
}

/**
 * Write a sidebar of Arc into the home folder of the test.
 * @param home (const char*)
 * @param n (int) spaces
 * @param trees (const char* const*) of their pinned tabs
 * @param favorites (const char*)
 * @return (void)
 */
static void put_sidebar(const char* home, int n, const char* const* trees, const char* favorites) {
    Buf b  = {0};
    int id = 0;
    char name[16], path[300];
    buf_puts(&b, S("{\"version\":1,\"sidebar\":{\"containers\":[{\"global\":{}},{\"items\":["));
    for (int i = 0; i < n; i++) {
        snprintf(name, sizeof name, "P%d", i);
        put_container(&b, name, trees[i], &id);
    }
    put_container(&b, "TOP", favorites, &id);
    buf_puts(&b, S("\"\"],\"topAppsContainerIDs\":[{\"default\":true},\"TOP\"],\"spaces\":["));
    for (int i = 0; i < n; i++)
        buf_printf(&b,
                   "%s\"S%d\",{\"id\":\"S%d\",\"title\":\"Space %d\",\"containerIDs\":"
                   "[\"unpinned\",\"U%d\",\"pinned\",\"P%d\"]}",
                   i ? "," : "", i, i, i, i, i);
    buf_puts(&b, S("]}]}}"));
    static const char* const dirs[] = {"", "/Library", "/Library/Application Support",
                                       "/Library/Application Support/Arc"};
    for (size_t i = 0; i < ARRAY_LEN(dirs); i++) {
        snprintf(path, sizeof path, "%s%s", home, dirs[i]);
        mkdir(path, 0700);
    }
    snprintf(path + strlen(path), sizeof path - strlen(path), "/StorableSidebar.json");
    FILE* f = fopen(path, "w");
    CHECK(f && fwrite(b.p, 1, b.n, f) == b.n);
    if (f)
        fclose(f);
    buf_free(&b);
}

/**
 * Import what is there from Arc.
 * @return (ImportReport)
 */
static ImportReport take(void) {
    int i = 0;
    while (import_source(i) && strcmp(import_source(i), "Arc"))
        i++;
    return import_run(&app.prof, i, false);
}

/**
 * Tell whether a space holds these pinned tabs and folders, with every folder open.
 * @param w (Win*)
 * @param space (int)
 * @param want (const char*) see pins_are
 * @return (bool)
 */
static bool holds(Win* w, int space, const char* want) {
    space_select(w, space);
    win_command(w, CMD_FOLDERS_OPEN);
    settle(w);
    return pins_are(w, want) && sound(w);
}

/**
 * Check that the whole tree comes, once, and is still there after a new start.
 * @param home (const char*)
 * @param dir (char*) the profile
 * @return (void)
 */
static void whole_tree(const char* home, char* dir) {
    static const char* const trees[] = {"a(Wb(Dc(Ed))e(N))(Wf)g", "(Xh(Y(Zj)))k", ""};
    put_sidebar(home, 3, trees, "xy");
    Win* w         = app.wins.p[0];
    ImportReport r = take();
    CHECK(r.state == IMPORT_DONE && r.spaces.added == 3 && r.tabs.added == 10 && !r.damaged);
    CHECK(w->folders.list.n == 8 && r.favs.added == 2 && app.prof.set.favs.n == 2);
    for (size_t i = 0; i < w->folders.list.n; i++)
        CHECK(w->folders.list.p[i]->shut);
    CHECK(holds(w, 0, "a(b(c(d))e())(f)g") && holds(w, 1, "(h((j)))k"));
    static const char names[] = "WDENWXYZ";
    for (size_t i = 0; i < 8; i++)
        CHECK(w->folders.list.p[i]->name[0] == names[i]);
    r = take();
    CHECK(!r.spaces.added && !r.tabs.added && r.tabs.known == 10 && r.favs.known == 2 &&
          w->folders.list.n == 8);
    static const char* const more[] = {"a(Wb(Dc(Eqd))e(N))(Wfr)g", "(Xh(Y(Zj)))k", ""};
    put_sidebar(home, 3, more, "xy");
    r = take();
    CHECK(r.tabs.added == 2 && w->folders.list.n == 8);
    CHECK(holds(w, 0, "a(b(c(dq))e())(fr)g"));
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    CHECK(holds(w, 0, "a(b(c(dq))e())(fr)g") && holds(w, 1, "(h((j)))k"));
}

/**
 * Check that folders deeper than there can be lose no tab.
 * @param home (const char*)
 * @return (void)
 */
static void too_deep(const char* home) {
    Win* w  = app.wins.p[0];
    Buf b   = {0};
    int all = 40;
    for (int i = 0; i < all; i++)
        buf_printf(&b, "(%c%c", 'A' + i % 26, 'a' + i % 26);
    for (int i = 0; i < all; i++)
        buf_puts(&b, S(")"));
    buf_putc(&b, 0);
    const char* tree = b.p;
    start_over(w);
    put_sidebar(home, 1, &tree, "");
    ImportReport r = take();
    CHECK(r.tabs.added == (size_t)all && w->folders.list.n == (size_t)all && !r.damaged);
    int deepest = 0;
    for (size_t i = 0; i < w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        deepest         = MAX(deepest, level_in(f));
        CHECK(f->n >= 1);
    }
    CHECK(deepest == FOLDER_DEPTH && sound(w));
    buf_free(&b);
}

/**
 * Check that an archive of many years comes as a whole, and fast.
 * @param home (const char*)
 * @return (void)
 */
static void archive(const char* home) {
    Win* w = app.wins.p[0];
    Buf b  = {0};
    for (int i = 0; i < 1500; i++)
        buf_puts(&b, S("(Aabcd(Bef(Cgh)))"));
    buf_putc(&b, 0);
    const char* tree = b.p;
    start_over(w);
    put_sidebar(home, 1, &tree, "");
    f64 at         = cpu_ms();
    ImportReport r = take();
    f64 ms         = cpu_ms() - at;
    CHECK(r.tabs.added == 12000 && !r.damaged && w->folders.list.n == 4500 && sound(w));
#if !__has_feature(address_sanitizer)
    CHECK(ms < 1000);
#endif
    printf("12000 tabs in 4500 folders: %.0f ms\n", ms);
    buf_free(&b);
}

/**
 * Check that a second import takes the folders away that hold nothing new, also when there were
 * more folders than there is room for.
 * @param home (const char*)
 * @return (void)
 */
static void crowded(const char* home) {
    Win* w = app.wins.p[0];
    Buf b  = {0};
    for (int i = 0; i < FOLDER_LIMIT + 50; i++)
        buf_puts(&b, i % 2 ? S("(Aa(Bb))") : S("(Ac)"));
    buf_putc(&b, 0);
    const char* tree = b.p;
    start_over(w);
    put_sidebar(home, 1, &tree, "");
    ImportReport r = take();
    size_t all     = r.tabs.added;
    CHECK(all == (FOLDER_LIMIT + 50) / 2 * 3 && w->folders.list.n == FOLDER_LIMIT && sound(w));
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->folder = NULL;
    while (w->folders.list.n)
        folder_free(w, vec_last(&w->folders.list));
    r = take();
    CHECK(!r.tabs.added && r.tabs.known == all && !w->folders.list.n && sound(w));
    buf_free(&b);
}

/**
 * Entry point.
 * @return (int)
 */
int main(void) {
    ScratchPath home;
    char dir[sizeof home + 10];
    if (!scratch_new(home, "test_arc"))
        return 1;
    snprintf(dir, sizeof dir, "%s/profile", home);
    setenv("HOME", home, 1);
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    whole_tree(home, dir);
    too_deep(home);
    archive(home);
    crowded(home);
    app_free();
    CHECK(scratch_free(home));
    TEST_DONE();
}
