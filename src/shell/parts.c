#include "os.h"
#include "shell.h"

#define AWAY ".private-"

/**
 * Write the path of the folder, NUL-terminated.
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
 * Write the path of the list of unfinished files that are outside the folder, NUL-terminated.
 * @param dir (Str) the folder
 * @param out (Buf*)
 * @return (void)
 */
static void away_list(Str dir, Buf* out) {
    buf_printf(out, STR_FMT "/away", STR_ARG(dir));
    buf_putc(out, 0);
}

/**
 * Add a file to that list.
 * @param dir (Str) the folder
 * @param path (Str)
 * @return (bool)
 */
static bool away_note(Str dir, Str path) {
    Buf at = {0}, list = {0};
    away_list(dir, &at);
    file_read(at.p, &list);
    buf_puts(&list, path);
    buf_putc(&list, 0);
    bool ok = file_replace(at.p, buf_str(&list), true);
    buf_free(&at);
    buf_free(&list);
    return ok;
}

/**
 * Return the path for the unfinished file of a private download. It is in the folder, or, when it
 * could not move from there to its place at one stroke, as on another disk, beside that place and
 * on the list.
 * @param to (const char*) the file that it will be
 * @return (char*) of a file that is not there yet; NULL when neither can be had
 */
char* parts_new(const char* to) {
    Buf b = {0}, p = {0};
    const char* slash = strrchr(to, '/');
    char* dir         = str_dupz(slash ? str_n(to, (size_t)(slash - to) + 1) : S("./"));
    char* path        = NULL;
    if (folder(&b) && os_make_dir(b.p) && os_dir_mine(b.p)) {
        u64 name;
        os_random(&name, sizeof name);
        b.n--;
        const bool here = os_can_move(b.p, dir);
        if (here)
            buf_printf(&p, STR_FMT "/%016llx", STR_ARG(buf_str(&b)), (unsigned long long)name);
        else
            buf_printf(&p, "%s" AWAY "%016llx.download", dir, (unsigned long long)name);
        if (here || away_note(buf_str(&b), buf_str(&p)))
            path = str_dupz(buf_str(&p));
    }
    free(dir);
    buf_free(&b);
    buf_free(&p);
    return path;
}

/**
 * Delete the unfinished files that the list names. Those whose disk is not there stay on it.
 * @param dir (Str) the folder
 * @param left (Buf*) the list of what stays
 * @return (void)
 */
static void away_clear(Str dir, Buf* left) {
    Buf at = {0}, list = {0};
    away_list(dir, &at);
    file_read(at.p, &list);
    for (size_t i = 0; i < list.n; i += strlen(list.p + i) + 1) {
        const char* path  = list.p + i;
        const char* slash = strrchr(path, '/');
        if (!slash || !str_starts(str_c(slash + 1), S(AWAY)))
            continue;
        char* parent = str_dupz(str_n(path, (size_t)(slash - path) + 1));
        if (os_exists(parent))
            os_remove(path);
        else {
            buf_puts(left, str_c(path));
            buf_putc(left, 0);
        }
        free(parent);
    }
    buf_free(&at);
    buf_free(&list);
}

/**
 * Delete the folder and all files in it, and those on the list: before the first download, and
 * after the last private window.
 * @return (void)
 */
void parts_clear(void) {
    Buf b = {0}, at = {0}, left = {0};
    if (folder(&b) && os_dir_mine(b.p)) {
        away_clear(str_c(b.p), &left);
        file_remove_all(b.p);
        if (left.n && os_make_dir(b.p)) {
            away_list(str_c(b.p), &at);
            file_replace(at.p, buf_str(&left), true);
        }
    }
    buf_free(&b);
    buf_free(&at);
    buf_free(&left);
}
