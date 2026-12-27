#include <stdio.h>
#include "../../src/shell/palette.h"
#include "../test.h"

/**
 * List the commands that fit, in order.
 * @param typed (const char*)
 * @param l (SeekList*) empty
 * @return (void)
 */
static void find(const char* typed, SeekList* l) {
    const CommandRow* c;
    Seek q;
    seek_begin(&q, str_c(typed));
    for (int i = 0; (c = command_row(i)); i++) {
        const CommandLook* look = command_look(c->cmd);
        seek_add(l, (SeekRow){.group = SEEK_COMMANDS,
                              .id    = c->cmd,
                              .risky = look->how == 'x',
                              .score = seek_fit(&q, str_c(c->title), str_c(look->also)),
                              .title = c->title});
    }
    seek_end(&q);
    seek_sort(l, SEEK_GROUP_MAX);
}

/**
 * Print the first finds of a case that failed.
 * @param typed (const char*)
 * @param l (const SeekList*)
 * @return (void)
 */
static void tell(const char* typed, const SeekList* l) {
    printf("\"%s\":", typed);
    for (size_t i = 0; i < l->rows.n && i < 4; i++)
        printf(" %s (%.0f)", l->rows.p[i].title, (double)l->rows.p[i].score);
    printf("\n");
}

/**
 * Check what comes first for many things that people type.
 * @return (void)
 */
static void firsts(void) {
    static const struct {
        const char* typed;
        int first;
    } cases[] = {
        {"close tab", CMD_CLOSE_TAB},
        {"close", CMD_CLOSE_TAB},
        {"tab close", CMD_CLOSE_TAB},
        {"clo ta", CMD_CLOSE_TAB},
        {"CLOSE TAB", CMD_CLOSE_TAB},
        {"closetab", CMD_CLOSE_TAB},
        {"dark", CMD_THEME_DARK},
        {"light", CMD_THEME_LIGHT},
        {"settings", CMD_SETTINGS},
        {"sett", CMD_SETTINGS},
        {"history", CMD_HISTORY},
        {"downloads", CMD_DOWNLOADS},
        {"print", CMD_PRINT},
        {"split", CMD_SPLIT},
        {"split view", CMD_SPLIT},
        {"new folder", CMD_FOLDER_NEW},
        {"close the tab", CMD_CLOSE_TAB},
        {"copy my address", CMD_COPY_URL},
        {"ct", CMD_CLOSE_TAB},
        {"nt", CMD_NEW_TAB},
        {"nw", CMD_NEW_WINDOW},
        {"npw", CMD_NEW_PRIVATE},
        {"pip", CMD_PIP},
        {"fop", CMD_FIND},
        {"rct", CMD_REOPEN},
        {"splt view", CMD_SPLIT},
        {"spltview", CMD_SPLIT},
        {"clsoe", CMD_CLOSE_TAB},
        {"clsoe tab", CMD_CLOSE_TAB},
        {"clsetab", CMD_CLOSE_TAB},
        {"dwonloads", CMD_DOWNLOADS},
        {"donwloads", CMD_DOWNLOADS},
        {"setings", CMD_SETTINGS},
        {"settigns", CMD_SETTINGS},
        {"histroy", CMD_HISTORY},
        {"bokmarks", CMD_BOOKMARKS},
        {"pritn", CMD_PRINT},
        {"extentions", CMD_EXTENSIONS},
        {"passwrods", CMD_PASSWORDS},
        {"relaod", CMD_RELOAD},
        {"nwtb", CMD_NEW_TAB},
        {"incognito", CMD_NEW_PRIVATE},
        {"incog", CMD_NEW_PRIVATE},
        {"screenshot", CMD_PICTURE},
        {"kill", CMD_CLOSE_TAB},
        {"kill tab", CMD_CLOSE_TAB},
        {"exit", CMD_QUIT},
        {"system theme", CMD_THEME_AUTO},
        {"dark mode", CMD_THEME_DARK},
        {"refresh", CMD_RELOAD},
        {"hard refresh", CMD_RELOAD_HARD},
        {"devtools", CMD_INSPECT},
        {"developer tools", CMD_INSPECT},
        {"preferences", CMD_SETTINGS},
        {"adblock", CMD_BLOCK_SITE},
        {"reading mode", CMD_READER},
        {"zen", CMD_FULL_PAGE},
        {"rss", CMD_LIVE},
        {"hotkeys", CMD_SHORTCUTS},
        {"log out", CMD_SIGN_OUT},
        {"undo close", CMD_REOPEN},
        {"recently closed", CMD_ARCHIVE},
        {"vertical tabs", CMD_SIDEBAR_MODE},
        {"vertcal tabs", CMD_SIDEBAR_MODE},
        {"spellcheck", CMD_SPELLING},
        {"clear history", CMD_CLEAR_HISTORY},
        {"kitchen", 0},
        {"zzz", 0},
        {"weather berlin", 0},
        {"xq", 0},
    };

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        SeekList l = {0};
        find(cases[i].typed, &l);
        const int id = l.rows.n ? l.rows.p[0].id : 0;
        if (id != cases[i].first)
            tell(cases[i].typed, &l);
        CHECK(id == cases[i].first);
        seek_free(&l);
    }
}

/**
 * Check that what erases is never the first find of a loose match, whatever is typed: each title
 * and each other word of such a command with one letter missing, or two swapped.
 * @return (void)
 */
static void risky_never_first(void) {
    const CommandRow* c;
    int tried = 0;
    for (int i = 0; (c = command_row(i)); i++) {
        const CommandLook* look = command_look(c->cmd);
        if (look->how != 'x')
            continue;
        Buf all = {0};
        buf_printf(&all, "%s,%s", c->title, look->also);
        for (size_t a = 0, b; a < all.n; a = b + 1) {
            for (b = a; b < all.n && all.p[b] != ',';)
                b++;
            const Str word = str_trim(str_sub(buf_str(&all), a, b));
            for (size_t k = 0; k + 1 < word.n; k++)
                for (int swap = 0; swap < 2; swap++) {
                    char t[80];
                    SeekList l = {0};
                    snprintf(t, sizeof t, STR_FMT, STR_ARG(word));
                    if (swap) {
                        t[k]     = word.p[k + 1];
                        t[k + 1] = word.p[k];
                    } else
                        memmove(t + k, t + k + 1, strlen(t + k));
                    find(t, &l);
                    const SeekRow* r = l.rows.n ? l.rows.p : NULL;
                    if (r && r->risky && r->score < SEEK_SURE && r->group != SEEK_RISKY)
                        tell(t, &l);
                    CHECK(!r || !r->risky || r->score >= SEEK_SURE || r->group == SEEK_RISKY);
                    seek_free(&l);
                    tried++;
                }
        }
        buf_free(&all);
    }
    CHECK(tried > 300);
}

/**
 * Check the order of groups: commands, tabs, pages; the web last; one that fits much better first.
 * @return (void)
 */
static void groups(void) {
    SeekList l = {0};
    seek_add(&l, (SeekRow){.group = SEEK_WEB, .score = 1, .title = "web"});
    seek_add(&l, (SeekRow){.group = SEEK_PAGES, .score = 85, .title = "page"});
    seek_add(&l, (SeekRow){.group = SEEK_TABS, .score = 88, .title = "tab"});
    seek_add(&l, (SeekRow){.group = SEEK_COMMANDS, .score = 80, .title = "command"});
    seek_add(&l, (SeekRow){.group = SEEK_COMMANDS, .score = 40, .title = "loose"});
    seek_add(&l, (SeekRow){.group = SEEK_SETTINGS, .score = 0, .title = "nothing"});
    seek_sort(&l, 6);
    CHECK(l.rows.n == 4);
    CHECK(!strcmp(l.rows.p[0].title, "command") && !strcmp(l.rows.p[1].title, "tab"));
    CHECK(!strcmp(l.rows.p[2].title, "page") && !strcmp(l.rows.p[3].title, "web"));
    seek_clear(&l);
    seek_add(&l, (SeekRow){.group = SEEK_COMMANDS, .score = 40, .title = "loose"});
    seek_add(&l, (SeekRow){.group = SEEK_TABS, .score = 88, .title = "tab"});
    seek_add(&l, (SeekRow){.group = SEEK_WEB, .score = 1, .title = "web"});
    seek_add(&l, (SeekRow){.group = SEEK_COMMANDS, .score = 41, .risky = true, .title = "erase"});
    seek_sort(&l, 6);
    CHECK(l.rows.n == 3);
    CHECK(!strcmp(l.rows.p[0].title, "tab") && !strcmp(l.rows.p[1].title, "loose"));
    seek_clear(&l);
    seek_add(&l, (SeekRow){.group = SEEK_COMMANDS, .score = 41, .risky = true, .title = "erase"});
    seek_add(&l, (SeekRow){.group = SEEK_WEB, .score = 1, .title = "web"});
    seek_sort(&l, 6);
    CHECK(l.rows.n == 2 && !strcmp(l.rows.p[0].title, "web"));
    seek_free(&l);
}

/**
 * A stand-in for the pages that are kept.
 * @param q (Seek*)
 * @param out (SeekList*)
 * @return (void)
 */
static void kept(Seek* q, SeekList* out) {
    seek_add(out,
             (SeekRow){.group = SEEK_KEEPS,
                       .kind  = SEEK_PAGE,
                       .score = seek_page_fit(q, S("Otters of Norway"), S("https://o.example/")),
                       .title = "Otters of Norway",
                       .url   = "https://o.example/"});
}

/**
 * Check that another part of the browser can add finds of its own.
 * @return (void)
 */
static void sources(void) {
    SeekList l = {0};
    Seek q;
    seek_source(kept);
    seek_source(kept);
    seek_begin(&q, S("norway"));
    seek_sources(&q, &l);
    seek_end(&q);
    CHECK(l.rows.n == 1 && l.rows.p[0].group == SEEK_KEEPS);
    seek_clear(&l);
    seek_begin(&q, S("sweden"));
    seek_sources(&q, &l);
    seek_end(&q);
    CHECK(!l.rows.n);
    seek_free(&l);
}

/**
 * Check titles in other scripts and with accents, and text that is no text.
 * @return (void)
 */
static void scripts(void) {
    static const struct {
        const char *typed, *title;
        f32 least, most;
    } cases[] = {
        {"schließen", "Tab schließen", 80, 100},
        {"schliessen", "Tab schließen", 0, 45},
        {"tab schl", "Tab schließen", 80, 100},
        {"francais", "Français", 129, 131},
        {"タブ", "新規タブ", 70, 100},
        {"वापस", "वापस", 129, 131},
        {"\xff\xfe\x80", "Close Tab", 0, 0},
        {"   ", "Close Tab", 1, 1},
        {"--", "Close Tab", 0, 0},
        {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab", 0,
         0},
    };

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        Seek q;
        seek_begin(&q, str_c(cases[i].typed));
        const f32 r = seek_fit(&q, str_c(cases[i].title), S(""));
        if (r < cases[i].least || r > cases[i].most)
            printf("%s in %s: %.1f\n", cases[i].typed, cases[i].title, (double)r);
        CHECK(r >= cases[i].least && r <= cases[i].most);
        seek_end(&q);
    }
}

/**
 * Test the engine of Command-K.
 * @return (int)
 */
int main(void) {
    firsts();
    risky_never_first();
    groups();
    sources();
    scripts();
    TEST_DONE();
}
