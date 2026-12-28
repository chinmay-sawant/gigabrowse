#define FAKE_ENGINE_NO_MAIN
#include "rows.h"
#include "../scratch.h"
#include "../../src/shell/autofill.h"
#include "../../src/shell/filekind.h"
#include "../../src/shell/keys.h"
#include "os.h"
#include <unistd.h>

/**
 * Tell whether a control has this name for screen readers.
 * @param w (Win*)
 * @param kind (int) H_
 * @param want (const char*)
 * @return (bool)
 */
static bool named(Win* w, int kind, const char* want) {
    Buf b = {0};
    ax_name(w, (HitId){kind, 0}, &b);
    const bool ok = str_eq(buf_str(&b), str_c(want));
    if (!ok)
        printf("\"" STR_FMT "\", not \"%s\"\n", STR_ARG(buf_str(&b)), want);
    buf_free(&b);
    return ok;
}

/**
 * Choose each language in turn while the window is open, and see that all fits.
 * @param w (Win*)
 * @return (void)
 */
static void in_turn(Win* w) {
    static const char* const all[LANGUAGES] = {"New tab",   "नया टैब",           "Nueva pestaña",
                                               "Neuer Tab", "Nouvel onglet",    "Nova aba",
                                               "新規タブ",  "علامة تبويب جديدة"};
    for (int i = 0; i < LANGUAGES; i++) {
        language_choose(words_languages[i].tag);
        CHECK(!strcmp(words_language()->tag, words_languages[i].tag));
        win_resize(w, 800, 600, 2);
        settle(w);
        CHECK(named(w, H_NEW_TAB, all[i]) && sound(w));
        win_resize(w, 1200, 800, 2);
        settle(w);
    }
}

/**
 * A tab that a person has named like a command keeps that name in every language.
 * @param w (Win*)
 * @return (void)
 */
static void own_names(Win* w) {
    char name[] = "Settings";
    language_choose("de");
    tab_name_set(win_tab(w), str_c(name));
    settle(w);
    CHECK_STR(tab_label(win_tab(w)), S("Settings"));
    CHECK_STR(tr_text(tab_label(win_tab(w))), S("Settings"));
    CHECK_STR(tr_text(S("Settings")), S("Einstellungen"));
}

/**
 * The list of shortcuts, which is made once, follows the language.
 * @return (void)
 */
static void shortcuts(void) {
    language_choose("de");
    CHECK(!strcmp(keys_title(keys_row(CMD_NEW_TAB)), "Neuer Tab"));
    CHECK(!strcmp(keys_title(keys_row(CMD_TAB_1 + 2)), "Zu Tab 3"));
    CHECK(!strcmp(keys_title(keys_row(CMD_SPACE_1)), "Zu Bereich 1"));
    language_choose("en");
    CHECK(!strcmp(keys_title(keys_row(CMD_TAB_1 + 2)), "Go to Tab 3"));
    CHECK(!strcmp(keys_title(keys_row(CMD_TAB_9)), "Go to Last Tab"));
}

/**
 * What a file is called needs no article in English only, and Spanish starts with an e, too.
 * @return (void)
 */
static void kinds_of_files(void) {
    static const char* const all[][2] = {{"en", "Windows program"},
                                         {"es", "un programa de Windows"}};
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        Buf b = {0};
        language_choose(all[i][0]);
        file_words((FileVerdict){.kind = FK_WINDOWS}, &b);
        CHECK_STR(buf_str(&b), str_c(all[i][1]));
        buf_free(&b);
    }
}

/**
 * A card of no known brand is called one in the language of the window.
 * @return (void)
 */
static void unknown_card(void) {
    language_choose("ar");
    CHECK_STR(card_brand(S("1")), S("بطاقة"));
    language_choose("en");
    CHECK_STR(card_brand(S("1")), S("Card"));
}

/**
 * Another language keeps the region of the system: English in Germany has the day first.
 * @return (void)
 */
static void region_stays(void) {
    char here[64], own[64];
    os_locale(here, sizeof here);
    const Str tag = str_n(here, strcspn(here, "-"));
    language_choose(str_eq(tag, S("de")) ? "en" : "de");
    habits_tell();
    picker_habits.ask(own, sizeof own);
    CHECK(!strncmp(own, words_language()->tag, 2) && !strcmp(own + 2, here + tag.n));
}

/**
 * Drive a window, end the application and start it again.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cblangXXXXXX";
    bool busy;
    CHECK(mkdtemp(dir) && app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    in_turn(w);
    shortcuts();
    kinds_of_files();
    unknown_card();
    region_stays();
    own_names(w);
    profile_save_settings(&app.prof);
    app_free();
    CHECK(app_init(dir, false, &busy) && !strcmp(app.prof.set.language, "de"));
    CHECK(!strcmp(words_language()->tag, "de"));
    language_choose("en");
    CHECK_STR(tr_text(S("Settings")), S("Settings"));
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
