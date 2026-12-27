#include "release.h"
#include "os.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/**
 * Tell whether a browser is using a folder now.
 * @param dir (const char*)
 * @return (bool)
 */
static bool in_use(const char* dir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/lock", dir);
    int fd    = open(path, O_RDWR | O_CLOEXEC);
    bool busy = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK;
    if (fd >= 0)
        close(fd);
    return busy;
}

/**
 * Give a folder a new name, unless there is something at it already. A link is left at the old
 * name: an older version that is started again finds the same profile, and the same lock.
 * @param from (const char*)
 * @param to (const char*)
 * @return (bool) `to` is the one to use; false: `from` still is, as it is in use or cannot be moved
 */
bool folder_adopt(const char* from, const char* to) {
    struct stat st;
    char link[1100];
    ssize_t n = readlink(from, link, sizeof link);
    if (lstat(from, &st) || (n > 0 && str_eq(str_n(link, (size_t)n), str_c(to))))
        return true;
    if (!lstat(to, &st) && rmdir(to))
        return true;
    if (in_use(from) || rename(from, to))
        return false;
    if (symlink(to, from))
        LOGW("shell", "no link at %s", from);
    return true;
}

/**
 * Return the folder of the usual profile, after moving it from where an older version had it.
 * @return (char*) for the caller to free
 */
char* profile_find_dir(void) {
    char from[1024], to[1024];
    char* dir = profile_default_dir();
    if (!APP_FOLDER_WAS[0])
        return dir;
    snprintf(from, sizeof from, "%s/Library/Caches/" APP_FOLDER_WAS, os_folder(OS_HOME));
    snprintf(to, sizeof to, "%s/Library/Caches/" APP_FOLDER, os_folder(OS_HOME));
    folder_adopt(from, to);
    snprintf(from, sizeof from, "%s/Library/Application Support/" APP_FOLDER_WAS,
             os_folder(OS_HOME));
    if (!folder_adopt(from, dir)) {
        free(dir);
        dir = str_dupz(str_c(from));
    }
    return dir;
}
