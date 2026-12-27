#include "os.h"
#include "shell.h"
#include <stdio.h>

/**
 * Say how the user writes dates and times: with the region and the habits of his system, in the
 * language that he chose for the interface. English in Germany has the day first, too.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
static void habits_locale(char* out, size_t cap) {
    char here[64];
    os_locale(here, sizeof here);
    const char *own = app.prof.set.language, *rest = strstr(here, "-u-");
    const int end = rest ? (int)(rest - here) : (int)strlen(here);
    int region    = end;
    while (region > 0 && here[region - 1] != '-')
        region--;
    const bool has = region && end - region <= 3;
    if (*own && strncmp(here, own, strlen(own)))
        snprintf(out, cap, "%s%.*s%s", own, has ? end - region + 1 : 0, here + region - has,
                 rest ? rest : "");
    else
        snprintf(out, cap, "%s", here);
}

/**
 * Speak the language of the settings, or that of the system when they name none.
 * @return (void)
 */
void habits_language(void) {
    Buf tags = {0};
    buf_puts(&tags, str_c(app.prof.set.language));
    if (!tags.n && !drive_file)
        os_languages(&tags);
    words_here("en");
    words_use(buf_str(&tags));
    buf_free(&tags);
    picker_habits.locale[0] = 0;
    plat_language_changed();
}

/**
 * Choose the language of the interface and show it everywhere.
 * @param tag (const char*) empty: that of the system
 * @return (void)
 */
void language_choose(const char* tag) {
    snprintf(app.prof.set.language, sizeof app.prof.set.language, "%s", tag);
    habits_language();
    plat_marks_changed();
}

/**
 * Tell the pickers which color the user likes, and whom to ask how he writes dates: the system
 * takes several milliseconds to answer, and the first window waits for this.
 * @return (void)
 */
void habits_tell(void) {
    const Theme t           = ui_theme(false, true, app.accent);
    picker_habits.accent    = t.fill;
    picker_habits.on_accent = t.on_accent;
    picker_habits.link[0]   = t.link;
    picker_habits.link[1]   = ui_theme(true, true, app.accent).link;
    picker_habits.locale[0] = 0;
    picker_habits.ask       = habits_locale;
}
