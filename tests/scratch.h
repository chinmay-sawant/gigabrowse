#ifndef TEST_SCRATCH_H
#define TEST_SCRATCH_H
#include "os.h"
#include <stdio.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#else
#define alarm(seconds) ((void)(seconds))
#endif

typedef char ScratchPath[600];

/**
 * Make an empty directory of our own.
 * @param dir (char*) a ScratchPath, gets its path
 * @param name (const char*) what its name starts with
 * @return (bool)
 */
__attribute__((unused)) static bool scratch_new(char* dir, const char* name) {
    Buf b   = {0};
    bool ok = os_temp_dir(name, &b) && b.n <= sizeof(ScratchPath);
    snprintf(dir, sizeof(ScratchPath), "%s", ok ? b.p : "");
    buf_free(&b);
    return ok;
}

/**
 * Remove a directory of scratch_new with all that is in it.
 * @param dir (const char*)
 * @return (bool)
 */
__attribute__((unused)) static bool scratch_free(const char* dir) {
    VEC(char*) names = {0};
    OsDir* d         = *dir ? os_dir_open(dir) : NULL;
    for (const char* n; (n = os_dir_next(d));)
        vec_push(&names, str_dupz(str_c(n)));
    os_dir_close(d);
    for (size_t i = 0; i < names.n; i++) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", dir, names.p[i]);
        if (!os_remove(path))
            scratch_free(path);
        free(names.p[i]);
    }
    vec_free(&names);
    return os_remove_dir(dir);
}

/**
 * Tell whether nobody but this user can read a file; Windows has other rules, not checked here.
 * @param path (const char*)
 * @return (bool)
 */
__attribute__((unused)) static bool scratch_private(const char* path) {
#ifdef _WIN32
    return os_exists(path);
#else
    struct stat st;
    return stat(path, &st) == 0 && !(st.st_mode & 0077) && (st.st_mode & 0600) == 0600;
#endif
}

/**
 * Take the right to read a file from everybody, or give it back.
 * @param path (const char*)
 * @param lock (bool)
 * @return (bool) false where that does not work: on Windows, and for the administrator
 */
__attribute__((unused)) static bool scratch_lock(const char* path, bool lock) {
#ifdef _WIN32
    return false;
#else
    return chmod(path, lock ? 0 : 0600) == 0 && !os_readable(path);
#endif
}

/**
 * Take the right to change a directory from everybody, or give it back.
 * @param dir (const char*)
 * @param shut (bool)
 * @return (bool) false where that does not work: on Windows, and for the administrator
 */
__attribute__((unused)) static bool scratch_shut(const char* dir, bool shut) {
#ifdef _WIN32
    return false;
#else
    return chmod(dir, shut ? 0500 : 0700) == 0 && access(dir, W_OK) != 0;
#endif
}
#endif
