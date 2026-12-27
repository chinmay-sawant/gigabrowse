#include "../../src/shell/cocoa.c"
#pragma clang diagnostic ignored "-Wunused-function"
#include "hidden.h"
#include "../../src/shell/pages_priv.h"
#include "../test.h"
#include "../scratch.h"
#include <unistd.h>

/**
 * Read a combination that has to be one.
 * @param s (const char*)
 * @return (KeyCombo)
 */
static KeyCombo combo(const char* s) {
    KeyCombo k;
    CHECK(combo_parse(str_c(s), &k));
    return k;
}

/**
 * Check how a combination is written for menus, in the file and in words, and that the first two
 * are read again.
 * @param glyphs (const char*)
 * @param text (const char*)
 * @param spoken (const char*)
 * @return (void)
 */
static void written(const char* glyphs, const char* text, const char* spoken) {
    KeyCombo a = combo(glyphs), b = combo(text);
    Buf o[3] = {0};
    CHECK(a.key == b.key && a.mods == b.mods);
    combo_glyphs(a, &o[0]);
    combo_text(a, &o[1]);
    combo_spell(a, &o[2]);
    CHECK_STR(buf_str(&o[0]), str_c(glyphs));
    CHECK_STR(buf_str(&o[1]), str_c(text));
    CHECK_STR(buf_str(&o[2]), str_c(spoken));
    for (int i = 0; i < 3; i++)
        buf_free(&o[i]);
}

/**
 * Check reading and writing.
 * @return (void)
 */
static void writing(void) {
    written("⇧⌘K", "shift+command+k", "Shift-Command-K");
    written("⌃⌥⇧⌘↑", "control+option+shift+command+up", "Control-Option-Shift-Command-Up Arrow");
    written("⌘+", "command++", "Command-+");
    written("⌘Ö", "command+ö", "Command-Ö");
    written("F6", "f6", "F6");
    written("⇧F20", "shift+f20", "Shift-F20");
    written("⌃Space", "control+space", "Control-Space");
    written("⌘⌫", "command+delete", "Command-Delete");
    CHECK(combo("Cmd+alt+T").mods == (KEY_META | KEY_ALT) && combo("ctrl+T").mods == KEY_CTRL);
    CHECK(combo("Command+Shift+K").mods == (KEY_META | KEY_SHIFT) && combo("command+K").key == 'k');
    static const char* const bad[] = {"",
                                      "k",
                                      "shift+k",
                                      "option+k",
                                      "command+",
                                      "command",
                                      "⌘",
                                      "command+kk",
                                      "command+command+k",
                                      "f21",
                                      "f0",
                                      "f",
                                      "command+f123",
                                      "super+k",
                                      "command+\x01",
                                      "command+\xFF",
                                      "tab"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        KeyCombo k;
        bool read = combo_parse(str_c(bad[i]), &k);
        if (read)
            printf("read: %s\n", bad[i]);
        CHECK(!read);
    }
}

/**
 * Return the command that a key press runs.
 * @param mods (int)
 * @param plain (u32)
 * @param shifted (u32)
 * @param place (u32)
 * @return (int)
 */
static int pressed(int mods, u32 plain, u32 shifted, u32 place) {
    return keys_command(&(KeyPress){(u8)mods, plain, shifted, place});
}

/**
 * Check which command key presses run in layouts of several countries.
 * @return (void)
 */
static void layouts(void) {
    const int cmd = KEY_META, up = KEY_META | KEY_SHIFT;
    CHECK(pressed(cmd, 't', 'T', 't') == CMD_NEW_TAB);
    CHECK(pressed(up, 't', 'T', 't') == CMD_REOPEN);
    CHECK(pressed(cmd, 'w', 'W', ',') == CMD_CLOSE_TAB);
    CHECK(pressed(cmd, ',', '<', 'w') == CMD_SETTINGS);
    CHECK(pressed(cmd, 'z', 'Z', 'y') != CMD_HISTORY);
    CHECK(pressed(cmd, 'y', 'Y', 'z') == CMD_HISTORY);
    CHECK(pressed(cmd, 0x435, 0x415, 't') == CMD_NEW_TAB);
    CHECK(pressed(up, 0x435, 0x415, 't') == CMD_REOPEN);
    CHECK(pressed(cmd, 0x5D0, 0x5D0, 't') == CMD_NEW_TAB);
    CHECK(pressed(cmd, 0, 0, 't') == CMD_NEW_TAB);
    CHECK(pressed(cmd, '&', '1', '1') == CMD_TAB_1);
    CHECK(pressed(cmd, 0xE9, '2', '2') == CMD_TAB_1 + 1);
    CHECK(pressed(cmd, '=', '+', '=') == CMD_ZOOM_IN);
    CHECK(pressed(up, '=', '+', '=') == CMD_ZOOM_IN);
    CHECK(pressed(cmd, '+', '*', ']') == CMD_ZOOM_IN);
    CHECK(pressed(0, 't', 'T', 't') == 0 && pressed(KEY_SHIFT, 't', 'T', 't') == 0);
    CHECK(pressed(0, KEY_F1 + 5, KEY_F1 + 5, KEY_F1 + 5) == CMD_REGION_NEXT);
    CHECK(pressed(cmd, 'j', 'J', 'j') == 0);
    KeyCombo k = combo_of(&(KeyPress){KEY_META, 0x443, 0x423, 'e'});
    CHECK(k.key == 'e' && k.mods == KEY_META);
    k = combo_of(&(KeyPress){KEY_META, 0xE9, '2', '2'});
    CHECK(k.key == 0xE9);
}

/**
 * Check who has a combination after changes, and that each has one owner.
 * @return (void)
 */
static void changes(void) {
    KeyCombo d = combo("⌘D"), t = combo("⌘T");
    CHECK(keys_owner(d) == CMD_BOOKMARK);
    keys_choose(CMD_PIN, d);
    CHECK(keys_owner(d) == CMD_PIN && !*command_keys(CMD_BOOKMARK));
    CHECK_STR(str_c(command_keys(CMD_PIN)), S("⌘D"));
    CHECK(keys_row(CMD_PIN)->own && !keys_row(CMD_BOOKMARK)->own);
    keys_undo();
    CHECK(keys_owner(d) == CMD_BOOKMARK && !app.prof.set.key_choices.n);
    keys_choose(CMD_PIN, d);
    keys_choose(CMD_HISTORY, d);
    CHECK(keys_owner(d) == CMD_HISTORY);
    CHECK_STR(str_c(command_keys(CMD_PIN)), S("⌥⌘P"));
    keys_reset(CMD_HISTORY);
    CHECK_STR(str_c(command_keys(CMD_HISTORY)), S("⌘Y"));
    CHECK(!app.prof.set.key_choices.n);
    keys_choose(CMD_NEW_TAB, (KeyCombo){0});
    CHECK(!*command_keys(CMD_NEW_TAB) && !keys_owner(t) && app.prof.set.key_choices.n == 1);
    keys_choose(CMD_PIN, t);
    keys_reset(CMD_NEW_TAB);
    CHECK(keys_owner(t) == CMD_NEW_TAB);
    CHECK_STR(str_c(command_keys(CMD_PIN)), S("⌥⌘P"));
    keys_choose(CMD_NEW_TAB, t);
    CHECK(!app.prof.set.key_choices.n);
    keys_choose(CMD_PIN, combo("⌃⌥⌘1"));
    keys_choose(CMD_DUP_TAB, combo("⌃⌥⌘2"));
    keys_reset_all();
    CHECK(!app.prof.set.key_choices.n && !*command_keys(CMD_DUP_TAB));
    keys_undo();
    CHECK(app.prof.set.key_choices.n == 2);
    keys_reset_all();
}

/**
 * Append a line of the settings to a buffer.
 * @param ud (void*) Buf*
 * @param id (Str)
 * @param keys (Str)
 * @return (void)
 */
static void put_line(void* ud, Str id, Str keys) {
    buf_printf(ud, STR_FMT " " STR_FMT "\n", STR_ARG(id), STR_ARG(keys));
}

/**
 * Write the shortcuts of all commands, one on a line.
 * @param out (Buf*)
 * @return (int) how many combinations have two owners
 */
static int all_keys(Buf* out) {
    int n, twice = 0;
    const KeyRow* r = keys_list(&n);
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 2; k++) {
            combo_text(r[i].k[k], out);
            buf_putc(out, ' ');
            twice += r[i].k[k].key && keys_owner(r[i].k[k]) != r[i].cmd;
        }
        buf_putc(out, '\n');
    }
    return twice;
}

/**
 * Change shortcuts at random: a combination keeps one owner, a command that got one has it, and the
 * lines of the settings bring all of it back.
 * @return (void)
 */
static void any_changes(void) {
    static const char* const some[] = {"⌘D", "⌘T", "⇧⌘T", "⌘1", "⌘=", "⌘+", "⌥⌘↑", "⌃1", "F6"};
    srand(3);
    for (int i = 0; i < 600; i++) {
        int n;
        const KeyRow* r = keys_list(&n);
        int cmd         = r[rand() % (rand() % 2 ? n : 12)].cmd;
        KeyCombo k = rand() % 5 ? combo(some[(size_t)rand() % ARRAY_LEN(some)]) : (KeyCombo){0};
        switch (rand() % 8) {
        case 0:
            keys_reset(cmd);
            break;
        case 1:
            keys_use(rand() % KEYS__N);
            break;
        case 2:
            keys_undo();
            break;
        default:
            keys_choose(cmd, k);
            r = keys_row(cmd);
            CHECK(k.key ? keys_owner(k) == cmd : !r->k[0].key && !r->k[1].key);
        }
        Buf was = {0}, now = {0}, lines = {0};
        CHECK(all_keys(&was) == 0);
        keys_save(&app.prof.set, put_line, &lines);
        app.prof.set.key_choices.n = 0;
        for (Str l = buf_str(&lines); l.n;) {
            ptrdiff_t end = str_find_ch(l, '\n'), gap = str_find_ch(l, ' ');
            keys_load(&app.prof.set, str_sub(l, 0, (size_t)gap),
                      str_sub(l, (size_t)gap + 1, (size_t)end));
            l = str_sub(l, (size_t)end + 1, l.n);
        }
        keys_forget();
        all_keys(&now);
        CHECK_STR(buf_str(&now), buf_str(&was));
        buf_free(&was);
        buf_free(&now);
        buf_free(&lines);
    }
    keys_reset_all();
    keys_use(KEYS_OWN);
}

/**
 * Check the sidebar keys.
 * @return (void)
 */
static void sidebar_keys(void) {
    static const struct {
        const char* keys;
        int cmd;
    } want[] = {{"⌘D", CMD_PIN},        {"⌘S", CMD_SIDEBAR},     {"⌘T", CMD_NEW_TAB},
                {"⌘L", CMD_LOCATION},   {"⇧⌘C", CMD_COPY_URL},   {"⌘1", CMD_TAB_1},
                {"⌘9", CMD_TAB_9},      {"⌃2", CMD_SPACE_1 + 1}, {"⌥⌘↓", CMD_NEXT_TAB},
                {"⌥⌘↑", CMD_PREV_TAB},  {"⌥⌘→", CMD_SPACE_NEXT}, {"⌥⌘←", CMD_SPACE_PREV},
                {"⇧⌘S", CMD_SAVE_PAGE}, {"⇧⌘T", CMD_REOPEN}};

    keys_choose(CMD_DOWNLOADS, combo("⌘J"));
    bool recent = app.prof.set.tab_recent;
    keys_use(KEYS_SIDEBAR);
    for (size_t i = 0; i < ARRAY_LEN(want); i++)
        CHECK(keys_owner(combo(want[i].keys)) == want[i].cmd);
    CHECK(app.prof.set.tab_recent && !*command_keys(CMD_BOOKMARK));
    CHECK(keys_owner(combo("⌘J")) == CMD_DOWNLOADS);
    keys_undo();
    CHECK(keys_owner(combo("⌘D")) == CMD_BOOKMARK && app.prof.set.tab_recent == recent);
    keys_reset_all();
}

/**
 * Check that no combination is given out twice, and that ids are there and differ.
 * @return (void)
 */
static void tables(void) {
    for (KeySet set = 0; set < KEYS__N; set++) {
        int n, clash = 0;
        keys_use(set);
        const KeyRow* r = keys_list(&n);
        CHECK(n > 60);
        for (int i = 0; i < n; i++) {
            clash += !r[i].id[0] || !r[i].title[0];
            for (int k = 0; k < i; k++) {
                clash += r[i].cmd == r[k].cmd || !strcmp(r[i].id, r[k].id);
                for (int a = 0; a < 4; a++) {
                    KeyCombo x = r[i].k[a / 2], y = r[k].k[a % 2];
                    clash += x.key && x.key == y.key && x.mods == y.mods;
                }
            }
            for (int a = 0; a < 2; a++)
                clash += r[i].k[a].key && keys_fixed(r[i].k[a]) != NULL;

            for (int c = 0; set == KEYS_OWN && command_row(c); c++)
                if (command_row(c)->cmd == r[i].cmd && *command_row(c)->keys)
                    CHECK_STR(str_c(r[i].keys), str_c(command_row(c)->keys));
        }
        CHECK(!clash);
    }
    keys_use(KEYS_OWN);
}

/**
 * Check that the items of the menu bar begin with the shortcuts of the table, and follow it.
 * @return (void)
 */
static void menus(void) {
    static const struct {
        const MI* mi;
        size_t n;
    } all[] = {{m_app, ARRAY_LEN(m_app)},      {m_file, ARRAY_LEN(m_file)},
               {m_edit, ARRAY_LEN(m_edit)},    {m_view, ARRAY_LEN(m_view)},
               {m_hist, ARRAY_LEN(m_hist)},    {m_mark, ARRAY_LEN(m_mark)},
               {m_window, ARRAY_LEN(m_window)}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        for (size_t k = 0; k < all[i].n; k++) {
            const MI* m     = &all[i].mi[k];
            const KeyRow* r = m->cmd && *m->key ? keys_row(m->cmd) : NULL;
            if (!r)
                continue;
            const char* p = m->key;
            KeyCombo c    = {utf8_next(&p, m->key + strlen(m->key)),
                             (u8)((m->mods & SH_ ? KEY_SHIFT : 0) | (m->mods & CT_ ? KEY_CTRL : 0) |
                               (m->mods & OP_ ? KEY_ALT : 0) | (m->mods & CM_ ? KEY_META : 0))};
            bool same     = (r->k[0].key == c.key && r->k[0].mods == c.mods) ||
                        (r->k[1].key == c.key && r->k[1].mods == c.mods);
            if (!same)
                printf("menu: %s is %s in the table\n", m->title, r->keys);
            CHECK(same);
        }
    id book =
        MSG(id, MSG(id, MSG(id, ns_app, "mainMenu"), "itemWithTitle:", ns("Bookmarks")), "submenu");
    id item = MSG(id, book, "itemWithTag:", (long)CMD_BOOKMARK);
    CHECK_STR(from_ns(MSG(id, item, "keyEquivalent")), S("d"));
    keys_choose(CMD_BOOKMARK, combo("⌃⇧B"));
    CHECK_STR(from_ns(MSG(id, item, "keyEquivalent")), S("b"));
    CHECK(MSG(unsigned long, item, "keyEquivalentModifierMask") == (SH_ | CT_));
    keys_choose(CMD_BOOKMARK, (KeyCombo){0});
    CHECK(!from_ns(MSG(id, item, "keyEquivalent")).n);
    keys_reset_all();
    CHECK_STR(from_ns(MSG(id, item, "keyEquivalent")), S("d"));
}

/**
 * Check that the settings are read again, and what is taken from a damaged file.
 * @return (void)
 */
static void saving(void) {
    char dir[] = "/tmp/cbkeysXXXXXX", file[60];
    bool busy;
    Profile p;
    if (!mkdtemp(dir))
        return;
    snprintf(file, sizeof file, "%s/settings", dir);
    FILE* f = fopen(file, "wb");
    CHECK(f);
    if (!f)
        return;
    fputs("shortcuts\tarc\n"
          "shortcut\tpin-tab\tcontrol+option+p\n"
          "shortcut\tpin-tab\tcommand+j\n"
          "shortcut\treopen-tab\tcontrol+option+p\n"
          "shortcut\tnew-tab\tnone\n"
          "shortcut\tfind\tk\n"
          "shortcut\tfind\tcommand+c\n"
          "shortcut\tno-such-command\tcommand+j\n"
          "shortcut\treload\n"
          "shortcut\treload\t\n"
          "shortcut\n"
          "shortcut\treload\tcommand+\xFF\xFE\n"
          "shortcut\t\tcommand+j\n"
          "shortcut\tback\tcommand+f7\tfrom a newer version\n",
          f);
    fclose(f);
    for (int pass = 0; pass < 2; pass++) {
        CHECK(profile_open(&p, dir, &busy));
        CHECK(p.set.keys == KEYS_SIDEBAR && p.set.key_choices.n == 3);
        CHECK(p.set.key_choices.n == 3 && p.set.key_choices.p[0].cmd == CMD_PIN &&
              p.set.key_choices.p[0].k.key == 'p' && p.set.key_choices.p[1].cmd == CMD_NEW_TAB &&
              !p.set.key_choices.p[1].k.key);
        profile_clear_history(&p);
        CHECK(p.set.key_choices.n == 3);
        profile_save_settings(&p);
        profile_close(&p);
    }
    CHECK(scratch_free(dir));
}

/**
 * Check the result of a script in the page in front.
 * @param w (Win*)
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(Win* w, const char* js, const char* want) {
    Buf b = {0};
    page_eval(win_tab(w)->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Click an element of the page in front.
 * @param w (Win*)
 * @param sel (const char*)
 * @return (void)
 */
static void click(Win* w, const char* sel) {
    Buf b = {0};
    buf_printf(&b, "void document.querySelector('%s').click()%c", sel, 0);
    eval(w, b.p, "undefined");
    buf_free(&b);
    hid_run(30);
}

/**
 * Search the page of shortcuts, and check which commands are left, by their ids.
 * @param w (Win*)
 * @param typed (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void seek(Win* w, const char* typed, const char* want) {
    Buf b = {0};
    buf_printf(&b,
               "{const i = document.querySelector('input'); i.value = '%s';"
               "i.dispatchEvent(new Event('input', {bubbles: true}));}"
               "[...document.querySelectorAll('.row')].map(r => r.dataset.path).join()%c",
               typed, 0);
    eval(w, b.p, want);
    buf_free(&b);
}

#define ROW "[data-path=duplicate-tab] "
#define SAID "document.querySelector('.here .where').textContent"

/**
 * Change shortcuts in about:shortcuts with keys that reach the window as real ones do.
 * @param w (Win*)
 * @return (void)
 */
static void page(Win* w) {
    size_t tabs = w->tabs.n;
    win_command(w, CMD_SHORTCUTS);
    hid_run(400);
    CHECK_STR(tab_url(win_tab(w)), S("about:shortcuts"));
    tabs = w->tabs.n;
    win_focus(w, FOCUS_PAGE);
    seek(w, "cmd shift t", "reopen-tab");
    seek(w, "⇧⌘T", "reopen-tab");
    seek(w, "command+d", "bookmark");
    seek(w, "duplicate", "duplicate-tab,close-duplicates");
    seek(w, "cmd+t nothing", "");
    eval(w,
         "{const i = document.querySelector('input'); i.value = '';"
         "i.dispatchEvent(new Event('input', {bubbles: true}));}"
         "document.querySelectorAll('.row').length > 60",
         "true");
    click(w, ROW ".keys");
    CHECK(keys_listening(w));
    hid_key(w, 40, "k", 0, false);
    hid_run(30);
    eval(w, SAID ".includes('while you type')", "true");
    hid_key(w, 8, "c", CM_, true);
    hid_run(30);
    eval(w, SAID ".includes('always')", "true");
    hid_key(w, 17, "t", CM_, true);
    hid_run(30);
    CHECK(w->tabs.n == tabs && keys_listening(w));
    eval(w, SAID ".includes('New Tab')", "true");
    click(w, "[data-do=cancel]");
    CHECK(keys_owner(combo("⌘T")) == CMD_NEW_TAB);
    click(w, ROW ".keys");
    hid_key(w, 17, "t", CM_, true);
    hid_key(w, 53, "\x1b", 0, false);
    hid_run(30);
    CHECK(keys_owner(combo("⌘T")) == CMD_NEW_TAB && !keys_listening(w));
    click(w, ROW ".keys");
    eval(w, "void document.querySelector('" ROW ".keys').focus()", "undefined");
    hid_key(w, 17, "t", CM_, true);
    hid_run(30);
    hid_key(w, 13, "w", CM_, true);
    hid_run(30);
    eval(w, SAID ".includes('Close Tab')", "true");
    CHECK(w->tabs.n == tabs);
    hid_key(w, 36, "\r", 0, false);
    hid_run(30);
    CHECK(keys_owner(combo("⌘W")) == CMD_DUP_TAB && !keys_listening(w));
    keys_reset_all();
    hid_run(30);
    click(w, ROW ".keys");
    hid_key(w, 38, "j", CM_ | OP_ | CT_, true);
    hid_run(30);
    CHECK(keys_owner(combo("⌃⌥⌘J")) == CMD_DUP_TAB && !keys_listening(w));
    eval(w, "document.querySelector('" ROW "kbd').textContent", "⌃⌥⌘J");
    hid_key(w, 38, "j", CM_ | OP_ | CT_, true);
    hid_run(200);
    CHECK(w->tabs.n == tabs + 1);
    win_close_tab(w, w->active);
    hid_run(100);
    CHECK_STR(tab_url(win_tab(w)), S("about:shortcuts"));
    win_focus(w, FOCUS_PAGE);
    click(w, "#toast [data-do=undo], [data-do=undo]");
    CHECK(!*command_keys(CMD_DUP_TAB));
    click(w, ROW ".keys");
    hid_key(w, 17, "t", CM_, true);
    hid_run(30);
    click(w, "[data-do=use]");
    CHECK(keys_owner(combo("⌘T")) == CMD_DUP_TAB && !*command_keys(CMD_NEW_TAB));
    click(w, "[data-do=all]");
    CHECK(keys_owner(combo("⌘T")) == CMD_NEW_TAB);
    click(w, ROW ".keys");
    hid_key(w, 53, "\x1b", 0, false);
    hid_run(30);
    CHECK(!keys_listening(w));
    click(w, "[data-do=arc]");
    CHECK(app.prof.set.keys == KEYS_SIDEBAR);
    click(w, "[data-do=standard]");
    CHECK(app.prof.set.keys == KEYS_OWN);
    click(w, ROW ".keys");
    win_command(w, CMD_LOCATION);
    CHECK(!keys_listening(w));
}

/**
 * Test the shortcuts.
 * @return (int)
 */
int main(void) {
    alarm(60);
    bool busy;
    writing();
    CHECK(app_init(NULL, false, &busy));
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(200);
    layouts();
    changes();
    any_changes();
    sidebar_keys();
    tables();
    menus();
    page(w);
    saving();
    running = false;
    app_free();
    TEST_DONE();
}
