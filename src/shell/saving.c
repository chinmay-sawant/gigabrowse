#include "keeps.h"
#include "window_priv.h"
#include <errno.h>
#include <math.h>

#define AGAIN_MS 2e4

/**
 * Write the tabs again.
 * @param p (Profile*) that of the ordinary windows
 * @return (void)
 */
static void save_tabs(Profile* p) { app_save_session(); }

static const struct {
    const char* name;
    void (*save)(Profile*);
} g_files[] = {{"settings", profile_save_settings},
               {"bookmarks", profile_save_marks},
               {"keeps", keeps_save},
               {"downloads", profile_save_downloads},
               {"history", profile_save_history},
               {"session", save_tabs}};

static struct {
    unsigned missing;
    int why;
    bool tell, unread;
    f64 next;
} g_saving;

/**
 * Forget what happened to the files of the profile before this one.
 * @return (void)
 */
void saving_begin(void) { memset(&g_saving, 0, sizeof g_saving); }

/**
 * Note that a file of the profile was there and could not be read.
 * @return (void)
 */
void saving_unread(void) { g_saving.unread = true; }

/**
 * Note how writing a file of the profile went.
 * @param name (const char*)
 * @param why (int) errno, or 0 when it is written
 * @return (void)
 */
void saving_done(const char* name, int why) {
    for (size_t i = 0; i < ARRAY_LEN(g_files); i++) {
        const unsigned bit = 1u << i;
        if (strcmp(name, g_files[i].name))
            continue;
        if (why) {
            g_saving.tell |= !(g_saving.missing & bit);
            g_saving.why = why;
            g_saving.missing |= bit;
        } else
            g_saving.missing &= ~bit;
    }
}

/**
 * Write again what is missing on the disk.
 * @return (bool) nothing is missing any more
 */
bool saving_again(void) {
    const unsigned missing = g_saving.missing;
    for (size_t i = 0; i < ARRAY_LEN(g_files); i++)
        if (missing & 1u << i)
            g_files[i].save(&app_home()->prof);
    return !g_saving.missing;
}

/**
 * Show the folder of the profile in the Finder.
 * @param w (Win*)
 * @return (void)
 */
static void show_folder(Win* w) { plat_reveal(app_home()->prof.dir); }

/**
 * Say once what went wrong.
 * @param w (Win*)
 * @return (void)
 */
static void say(Win* w) {
    if (g_saving.tell)
        win_toast(w,
                  g_saving.why == ENOSPC || g_saving.why == EDQUOT
                      ? "The disk is full. Changes cannot be saved"
                      : "Changes cannot be saved: the profile folder is not writable",
                  0);
    else if (g_saving.unread)
        win_toast_call(w, "A part of your profile could not be read. It was put aside", "Show",
                       show_folder);
    g_saving.tell = g_saving.unread = false;
}

/**
 * Say once what went wrong, and try again after a while.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 saving_pump(f64 now) {
    if (app.prof.incognito)
        return INFINITY;
    if (app_front())
        say(app_front());
    if (!g_saving.missing) {
        g_saving.next = 0;
        return INFINITY;
    }
    if (g_saving.next && now >= g_saving.next)
        g_saving.next = saving_again() ? 0 : now + AGAIN_MS;
    else if (!g_saving.next)
        g_saving.next = now + AGAIN_MS;
    return g_saving.missing ? g_saving.next : INFINITY;
}
