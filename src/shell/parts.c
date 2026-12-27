#include "os.h"
#include "shell.h"

/**
 * Write the path of the folder, NUL-terminated. The number of the profile's own folder names it, so
 * that nobody else with another profile takes it for his.
 * @param out (Buf*)
 * @return (bool) false: there is no profile on the disk
 */
static bool folder(Buf* out) {
    const char* dir = app_home()->prof.dir;
    OsStat st;
    if (!dir || !os_stat(dir, &st) || !os_user_temp(out))
        return false;
    out->n--;
    buf_printf(out, "/parts-%016llx", (unsigned long long)st.id);
    buf_putc(out, 0);
    return true;
}

/**
 * Return the path for the unfinished file of a private download.
 * @param to (const char*) the file that it will be
 * @return (char*) of a file that is not there yet; NULL when it cannot move from the folder to its
 * place at one stroke, as on another disk
 */
char* parts_new(const char* to) {
    Buf b             = {0};
    const char* slash = strrchr(to, '/');
    char* dir         = str_dupz(slash ? str_n(to, (size_t)(slash - to) + 1) : S("."));
    char* path        = NULL;
    if (folder(&b) && os_make_dir(b.p) && os_dir_mine(b.p) && os_can_move(b.p, dir)) {
        u64 name;
        os_random(&name, sizeof name);
        b.n--;
        buf_printf(&b, "/%016llx", (unsigned long long)name);
        path = str_dupz(buf_str(&b));
    }
    free(dir);
    buf_free(&b);
    return path;
}

/**
 * Delete the folder and all files in it: before the first download, and after the last private
 * window.
 * @return (void)
 */
void parts_clear(void) {
    Buf b = {0};
    if (folder(&b) && os_dir_mine(b.p))
        file_remove_all(b.p);
    buf_free(&b);
}
