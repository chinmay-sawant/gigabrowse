#include "remove.h"
#include "objc.h"
#include "os.h"
#include "release.h"
#include "vault.h"
#include <math.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static struct {
    enum { NOT_ASKED, ASKED, SURE } state;

    bool data;
    char profile[1024];
} g_remove;

/**
 * Return the folder that something is in.
 * @param path (const char*)
 * @param out (char*) 1024 bytes
 * @return (bool) false when it is in none
 */
static bool parent_of(const char* path, char* out) {
    const char* slash = strrchr(path, '/');
    if (!slash || slash == path)
        return false;
    snprintf(out, 1024, "%.*s", (int)(slash - path), path);
    return true;
}

/**
 * Tell whether the application that runs can be moved away by this user.
 * @return (RemoveCan)
 */
RemoveCan remove_can(void) {
    char folder[1024];
    if (!release_info.bundle[0])
        return REMOVE_NOT_HERE;
    const bool ours = install_place(release_info.bundle, os_folder(OS_HOME)) != PLACE_IMAGE &&
                      !strstr(release_info.bundle, "/AppTranslocation/") &&
                      parent_of(release_info.bundle, folder) && !access(folder, W_OK | X_OK) &&
                      !access(release_info.bundle, W_OK);
    return ours ? REMOVE_YES : REMOVE_BY_HAND;
}

/**
 * Add something to a list, if it is there.
 * @param out (RemoveList*)
 * @param home (const char*)
 * @param rest (const char*) below home
 * @return (void)
 */
static void list_add(RemoveList* out, const char* home, const char* rest) {
    char path[1300];
    struct stat st;
    snprintf(path, sizeof path, "%s%s", home, rest);
    if (!lstat(path, &st))
        vec_push(out, str_dupz(str_c(path)));
}

/**
 * List what goes, the application last.
 * @param bundle (const char*)
 * @param home (const char*)
 * @param data (bool)
 * @param out (RemoveList*) empty
 * @return (void)
 */
void remove_list(const char* bundle, const char* home, bool data, RemoveList* out) {
    static const char* const kept[] = {
        "/Library/Application Support/" APP_FOLDER,
        "/Library/Caches/" APP_FOLDER,
        "/Library/Caches/" APP_ID,
        "/Library/HTTPStorages/" APP_ID,
        "/Library/Preferences/" APP_ID ".plist",
        "/Library/Saved Application State/" APP_ID ".savedState",
    };
    for (size_t i = 0; data && i < ARRAY_LEN(kept); i++)
        list_add(out, home, kept[i]);
    list_add(out, bundle, "");
}

/**
 * Move something into the folder that stands for the Trash in a scripted run. That has a home
 * folder of its own; nothing outside of it is touched.
 * @param path (const char*)
 * @return (bool)
 */
static bool to_own_trash(const char* path) {
    char to[1400], trash[1100];
    const char* home        = os_folder(OS_HOME);
    const struct passwd* pw = getpwuid(getuid());
    const Str below         = str_c(home);
    struct stat st;
    if (!pw || !strcmp(pw->pw_dir, home) || !str_starts(str_c(path), below) ||
        path[below.n] != '/' || strstr(path, "/../"))
        return false;
    snprintf(trash, sizeof trash, "%s/.Trash", home);
    if (mkdir(trash, 0700) && errno != EEXIST)
        return false;
    for (int i = 0; i < 100; i++) {
        snprintf(to, sizeof to, "%s%s %d", trash, strrchr(path, '/'), i);
        if (lstat(to, &st))
            return !rename(path, to);
    }
    return false;
}

/**
 * Move something to the Trash.
 * @param path (const char*)
 * @return (bool)
 */
bool remove_to_trash(const char* path) {
    if (drive_file)
        return to_own_trash(path);
    CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path,
                                                         (CFIndex)strlen(path), false);
    if (!u)
        return false;
    const bool ok = MSG(BOOL, MSG(id, CLS("NSFileManager"), "defaultManager"),
                        "trashItemAtURL:resultingItemURL:error:", (id)u, (id*)NULL, (id*)NULL);
    CFRelease(u);
    return ok;
}

/**
 * Note what the user has pressed; the question comes when no page is at work.
 * @param data (bool)
 * @return (void)
 */
void remove_ask(bool data) {
    if (remove_can() != REMOVE_YES)
        return;
    g_remove.state = ASKED;
    g_remove.data  = data;
    plat_wake();
}

/**
 * Ask once more, and quit when the user is sure.
 * @return (f64) when to call again
 */
f64 remove_pump(void) {
    if (g_remove.state != ASKED || app.in_page || app.prof.incognito || !app_front())
        return INFINITY;
    g_remove.state = NOT_ASKED;
    const int yes  = plat_dialog(
        app_front(), DIALOG_REMOVE,
        g_remove.data ? "Remove " APP_NAME " and delete your data?" : "Remove " APP_NAME "?",
        g_remove.data
             ? S("It closes and moves to the Trash with bookmarks, history, cookies and settings. "
                  "Saved passwords, cards and passkeys are deleted for good.")
             : S("It closes and moves to the Trash. Your data stays on this Mac."),
        S(""), NULL, NULL);
    if (yes != 1)
        return INFINITY;
    snprintf(g_remove.profile, sizeof g_remove.profile, "%s", app.prof.dir ? app.prof.dir : "");
    g_remove.state = SURE;
    plat_quit();
    g_remove.state = NOT_ASKED;
    return INFINITY;
}

/**
 * Do what the user was sure about, now that all files are closed. What cannot be moved is shown.
 * @return (void)
 */
void remove_finish(void) {
    if (g_remove.state != SURE)
        return;
    RemoveList l     = {0};
    const char* left = NULL;
    char name[1200], usual[1300];
    snprintf(usual, sizeof usual, "%s", os_folder(OS_DATA));
    const bool data = g_remove.data && !strcmp(usual, g_remove.profile);
    stage_drop();
    for (int k = 0; data && k < SECRET__N; k++)
        secret_drop(secret_named((SecretKind)k, g_remove.profile, name, sizeof name));
    remove_list(release_info.bundle, os_folder(OS_HOME), data, &l);
    for (size_t i = 0; i < l.n; i++)
        if (!remove_to_trash(l.p[i]) && !left)
            left = l.p[i];
    if (left && !drive_file)
        plat_reveal(left);
    if (left)
        LOGE("shell", "could not be moved to the Trash: %s", left);
    remove_list_free(&l);
}
