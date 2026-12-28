#include "appinfo.h"
#include "internal.h"
#include "os.h"
#include <copyfile.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PROGRAMS_MOST = 8 };

static bool g_copied[PROGRAMS_MOST];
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
 * Copy a program out of its open file, without the marks that files have besides what is in them.
 * @param file (int)
 * @param to (const char*)
 * @return (bool)
 */
static bool copy(int file, const char* to) {
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (out < 0)
        return false;
    bool ok = lseek(file, 0, SEEK_SET) == 0 && !fcopyfile(file, out, NULL, COPYFILE_DATA) &&
              !fchmod(out, 0700);
    ok      = !close(out) && ok;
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
 * Change path to that of a copy of a program. Under the lock of process.c.
 * @param which (size_t)
 * @param file (int) the program, open; -1: delete the copies of earlier ones
 * @param path (char*) stays as it is when there can be no copy
 * @param cap (size_t)
 * @return (void)
 */
void sb_sys_again(size_t which, int file, char* path, size_t cap) {
    char mine[1100];
    if (file < 0) {
        drop_copies();
        return;
    }
    if (which >= PROGRAMS_MOST || (!g_dir[0] && !make_dir()))
        return;
    snprintf(mine, sizeof mine, "%s%s", g_dir, strrchr(path, '/'));
    if (g_copied[which] || copy(file, mine)) {
        g_copied[which] = true;
        snprintf(path, cap, "%s", mine);
    }
}
