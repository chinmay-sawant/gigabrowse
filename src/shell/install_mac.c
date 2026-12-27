#include "objc.h"
#include "release.h"
#include "os.h"
#include "window_priv.h"
#include <Security/Security.h>
#include <copyfile.h>
#include <dlfcn.h>
#include <fts.h>
#include <math.h>
#include <removefile.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#define NAME_OF(function) #function
#define SETTLED_MS 700

const char* install_from;

/**
 * Find out where an application is that macOS shows to itself at another place, as it does with
 * one that came from the network and was not moved yet.
 * @param bundle (const char*)
 * @param out (char*) 1024 bytes
 * @return (void)
 */
static void true_place(const char* bundle, char* out) {
    typedef CFURLRef (*Original)(CFURLRef, CFErrorRef*);
    Original original =
        strstr(bundle, "/AppTranslocation/")
            ? (Original)dlsym(RTLD_DEFAULT, NAME_OF(SecTranslocateCreateOriginalPathForURL))
            : NULL;
    CFURLRef u    = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)bundle,
                                                            (CFIndex)strlen(bundle), true);
    CFURLRef from = u && original ? original(u, NULL) : NULL;
    if (!from || !CFURLGetFileSystemRepresentation(from, true, (UInt8*)out, 1024))
        snprintf(out, 1024, "%s", bundle);
    if (from)
        CFRelease(from);
    if (u)
        CFRelease(u);
}

/**
 * Tell whether a file is on a disk that cannot be written to and is not that of the system.
 * @param path (const char*)
 * @param root (char*) gets where the disk is; MAXPATHLEN bytes, or NULL
 * @return (bool)
 */
static bool on_image(const char* path, char* root) {
    struct statfs fs;
    if (statfs(path, &fs) || !(fs.f_flags & MNT_RDONLY) || (fs.f_flags & MNT_ROOTFS) ||
        strstr(path, "/AppTranslocation/") || str_starts(str_c(path), S("/System/")))
        return false;
    if (root)
        snprintf(root, MAXPATHLEN, "%s", fs.f_mntonname);
    return true;
}

/**
 * Tell whether an application is at a place where it was only put down.
 * @param bundle (const char*)
 * @param home (const char*)
 * @return (InstallPlace)
 */
InstallPlace install_place(const char* bundle, const char* home) {
    char at[1024], downloads[1100];
    true_place(bundle, at);
    snprintf(downloads, sizeof downloads, "%s/Downloads/", home);
    if (str_starts(str_c(at), str_c(downloads)))
        return PLACE_DOWNLOADS;
    return on_image(at, NULL) ? PLACE_IMAGE : PLACE_FINE;
}

/**
 * Take the mark of a download off a copy. macOS has asked the user about this very application
 * before it started, and would ask again and show it to itself at a made-up place.
 * @param path (const char*)
 * @return (void)
 */
static void take_mark_off(const char* path) {
    FTS* f = fts_open((char*[]){(char*)path, NULL}, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    for (FTSENT* e; f && (e = fts_read(f));)
        if (e->fts_info != FTS_DP)
            removexattr(e->fts_accpath, "com.apple.quarantine", XATTR_NOFOLLOW);
    if (f)
        fts_close(f);
}

/**
 * Read the identifier and the version of an application.
 * @param path (const char*)
 * @param id (char*) 128 bytes, empty when it has none
 * @param version (char*) 32 bytes, the same
 * @return (void)
 */
static void read_app(const char* path, char* id, char* version) {
    CFURLRef u        = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path,
                                                                (CFIndex)strlen(path), true);
    CFDictionaryRef d = u ? CFBundleCopyInfoDictionaryInDirectory(u) : NULL;
    CFStringRef s     = d ? CFDictionaryGetValue(d, kCFBundleIdentifierKey) : NULL;
    CFStringRef v     = d ? CFDictionaryGetValue(d, CFSTR("CFBundleShortVersionString")) : NULL;
    id[0] = version[0] = 0;
    if (s && !CFStringGetCString(s, id, 128, kCFStringEncodingUTF8))
        id[0] = 0;
    if (v && !CFStringGetCString(v, version, 32, kCFStringEncodingUTF8))
        version[0] = 0;
    if (d)
        CFRelease(d);
    if (u)
        CFRelease(u);
}

/**
 * Choose the first folder that can be written, and make it if it is not there.
 * @param folders (const char* const*) ends with NULL
 * @return (const char*) NULL when there is none
 */
static const char* choose(const char* const* folders) {
    for (; *folders; folders++) {
        struct stat st;
        if (stat(*folders, &st) && mkdir(*folders, 0755))
            continue;
        if (!access(*folders, W_OK | X_OK))
            return *folders;
    }
    return NULL;
}

/**
 * Put a finished copy at its place, where an older one may be.
 * @param copy (const char*) in the same folder; deleted, or what was there before is
 * @param to (const char*)
 * @return (bool)
 */
static bool put_in_place(const char* copy, const char* to) {
    struct stat st;
    const bool ok = lstat(to, &st) ? !rename(copy, to) : release_swap(copy, to);
    removefile(copy, NULL, REMOVEFILE_RECURSIVE);
    return ok;
}

/**
 * Copy the application into the first folder that can be written.
 * @param bundle (const char*)
 * @param folders (const char* const*) ends with NULL
 * @param to (char[1200]) gets where it is then
 * @param why (const char**) what went wrong
 * @return (bool)
 */
bool install_copy(const char* bundle, const char* const* folders, char to[1200], const char** why) {
    char copy[1300], id[128], version[32];
    struct stat st;
    const char *folder = choose(folders), *name = strrchr(bundle, '/');
    *why = "No Applications folder can be written to.";
    if (!folder || !name)
        return false;
    snprintf(to, 1200, "%s%s", folder, name);
    if (!lstat(to, &st)) {
        read_app(to, id, version);
        *why = "Something else with this name is in the Applications folder.";
        if (!S_ISDIR(st.st_mode) || strcmp(id, APP_ID))
            return false;
        if (version_ok(str_c(version)) &&
            version_order(str_c(version), str_c(release_info.version)) > 0)
            return true;
    }
    snprintf(copy, sizeof copy, "%s/.%s.%d", folder, name + 1, (int)getpid());
    removefile(copy, NULL, REMOVEFILE_RECURSIVE);
    *why = "The application could not be copied. There may be too little room.";
    if (copyfile(bundle, copy, NULL,
                 COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_NOFOLLOW | COPYFILE_CLONE)) {
        removefile(copy, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }
    take_mark_off(copy);
    if (!release_good(copy, release_info.version)) {
        *why = "The copy is not whole. Nothing was changed.";
        removefile(copy, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }
    *why = "The application could not take its place in the Applications folder.";
    return put_in_place(copy, to);
}

/**
 * Start the application at its new place.
 * @param bundle (const char*)
 * @param from (const char*) where it was
 * @param args (char* const*) for it; ends with NULL
 * @return (bool)
 */
bool install_start(const char* bundle, const char* from, char* const* args) {
    char program[1300], was[1100], place[1024];
    VEC(char*) v = {0};
    true_place(from, place);
    snprintf(program, sizeof program, "%s/Contents/MacOS/" APP_PROGRAM, bundle);
    snprintf(was, sizeof was, "--moved-from=%s", place);
    vec_push(&v, program);
    vec_push(&v, was);
    for (; *args; args++)
        vec_push(&v, *args);
    vec_push(&v, NULL);
    const bool ok = release_spawn(program, v.p) >= 0;
    vec_free(&v);
    return ok;
}

/**
 * Offer to move, and do it when the user wants that.
 * @param w (Win*)
 * @return (void)
 */
static void offer(Win* w) {
    char own[1100], to[1200];
    const char* why;
    snprintf(own, sizeof own, "%s/Applications", os_folder(OS_HOME));
    const char* const folders[] = {drive_file ? own : "/Applications", drive_file ? NULL : own,
                                   NULL};
    const int yes = plat_dialog(
        w, DIALOG_MOVE, "Move " APP_NAME " to Applications?",
        S("It was opened from where it was downloaded to, and cannot be updated there. It closes "
          "for a moment and opens again from Applications. This is asked only once."),
        S(""), NULL, NULL);
    app.prof.set.stays = true;
    profile_save_settings(&app.prof);
    if (yes != 1)
        return;
    if (install_copy(release_info.bundle, folders, to, &why))
        update_restart_at(to);
    else if (app_front())
        win_toast(app_front(), why, 0);
}

/**
 * Say that the move is done, and put the disk image away that is no longer needed.
 * @param w (Win*)
 * @return (void)
 */
static void arrived(Win* w) {
    char root[MAXPATHLEN], text[200];
    const bool image = on_image(install_from, root);
    if (image) {
        CFStringRef at = CFStringCreateWithFileSystemRepresentation(NULL, root);
        MSG(BOOL, MSG(id, CLS("NSWorkspace"), "sharedWorkspace"),
            "unmountAndEjectDeviceAtPath:", (id)at);
        CFRelease(at);
    }
    snprintf(text, sizeof text,
             image ? tr("%s is in Applications now")
                   : tr("%s is in Applications now. You can delete the copy in Downloads"),
             APP_NAME);
    win_toast(w, text, 0);
    install_from = NULL;
}

/**
 * Do what is due after a start: the question, once, or what is left to do after a move.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 install_pump(f64 now) {
    static bool done;
    if (done || app.prof.incognito || !release_info.bundle[0] || !app.prof.dir)
        return INFINITY;
    Win* w = app_front();
    if (!w || !(frame_log.first > 0) || app.in_page)
        return now + 200;
    if (now < frame_log.first + SETTLED_MS)
        return frame_log.first + SETTLED_MS;
    done = true;
    if (install_from)
        arrived(w);
    else if (!app.prof.set.stays && install_place(release_info.bundle, os_folder(OS_HOME)))
        offer(w);
    return INFINITY;
}
