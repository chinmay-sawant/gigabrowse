#include "appinfo.h"
#include "internal.h"
#include "os.h"
#include <copyfile.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static const char* const suffixes[] = {"", "-jit", "-gpu", "-net"};

static char g_base[1000];
static int g_file[ARRAY_LEN(suffixes)];
static bool g_copied[ARRAY_LEN(suffixes)];
static char g_dir[1024];

/**
 * Delete the copies.
 * @return (void)
 */
static void drop_copies(void) {
    if (g_dir[0])
        file_remove_all(g_dir);
    g_dir[0] = 0;
    memset(g_copied, 0, sizeof g_copied);
}

/**
 * Open the programs that are there now.
 * @param base (const char*)
 * @return (void)
 */
static void open_all(const char* base) {
    char path[1024];
    drop_copies();
    for (size_t i = 0; i < ARRAY_LEN(suffixes); i++) {
        if (g_base[0] && g_file[i] >= 0)
            close(g_file[i]);
        snprintf(path, sizeof path, "%s%s", base, suffixes[i]);
        g_file[i] = open(path, O_RDONLY | O_CLOEXEC);
    }
    snprintf(g_base, sizeof g_base, "%s", base);
}

/**
 * Copy a program out of its open file, without the marks that files have besides what is in them.
 * @param i (size_t)
 * @param to (const char*)
 * @return (bool)
 */
static bool copy(size_t i, const char* to) {
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (out < 0)
        return false;
    bool ok = lseek(g_file[i], 0, SEEK_SET) == 0 &&
              !fcopyfile(g_file[i], out, NULL, COPYFILE_DATA) && !fchmod(out, 0700);
    ok = !close(out) && ok;
    if (!ok)
        unlink(to);
    return ok;
}

/**
 * Make a directory for copies that goes when the browser ends.
 * @return (bool)
 */
static bool make_dir(void) {
    static bool will_go;
    Buf b         = {0};
    const bool ok = os_temp_dir(APP_PROGRAM "-helpers.", &b) && b.n <= sizeof g_dir;
    snprintf(g_dir, sizeof g_dir, "%s", ok ? b.p : "");
    buf_free(&b);
    if (!ok)
        return false;
    if (!will_go)
        atexit(drop_copies);
    will_go = true;
    return true;
}

/**
 * Change the path of a program to that of our copy, if another file lies there than when the first
 * one was asked for, or none. Under the lock of process.c.
 * @param base (const char*) path of the programs without the end that tells them apart
 * @param path (char*) one of them
 * @param cap (size_t)
 * @return (void)
 */
void sb_sys_kept(const char* base, char* path, size_t cap) {
    struct stat now, ours;
    size_t i = 0;
    if (strcmp(base, g_base))
        open_all(base);
    while (i < ARRAY_LEN(suffixes) && strcmp(path + strlen(base), suffixes[i]))
        i++;
    if (i == ARRAY_LEN(suffixes) || g_file[i] < 0 || fstat(g_file[i], &ours) ||
        (!stat(path, &now) && now.st_ino == ours.st_ino && now.st_dev == ours.st_dev))
        return;
    if (!g_dir[0] && !make_dir())
        return;
    char mine[1100];
    snprintf(mine, sizeof mine, "%s/browser-child%s", g_dir, suffixes[i]);
    if (!g_copied[i])
        LOGI("sandbox", "%s was replaced: going on with a copy of ours", path);
    if (g_copied[i] || copy(i, mine)) {
        g_copied[i] = true;
        snprintf(path, cap, "%s", mine);
    }
}
