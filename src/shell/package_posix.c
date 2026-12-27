#include "package.h"
#include "image.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define DEPTH_MAX 32
#define PATH_BYTES 1024

/**
 * Append a number as 8 bytes, the lowest first.
 * @param b (Buf*)
 * @param v (u64)
 * @return (void)
 */
static void put_number(Buf* b, u64 v) {
    for (int i = 0; i < 8; i++)
        buf_putc(b, (char)(v >> 8 * i));
}

/**
 * Append one file or folder to a package: kind, length of the path, length of the file, both.
 * @param out (Buf*)
 * @param kind (char) d folder, f file, x program, e end
 * @param path (Str)
 * @param data (Str)
 * @return (void)
 */
static void put_entry(Buf* out, char kind, Str path, Str data) {
    buf_putc(out, kind);
    put_number(out, path.n);
    put_number(out, data.n);
    buf_puts(out, path);
    buf_puts(out, data);
}

/**
 * Order directory entries by name, so that the same files always make the same package.
 * @param a (const void*) char* const*
 * @param b (const void*) char* const*
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

typedef struct Packing {
    const char* root;
    Buf* out;
    const char* why;
} Packing;

/**
 * Append what is in a folder of the application, the folders in it included.
 * @param p (Packing*)
 * @param rel (const char*) from the root; empty for the root
 * @param depth (int)
 * @return (bool)
 */
static bool pack_folder(Packing* p, const char* rel, int depth) {
    char full[2 * PATH_BYTES], sub[PATH_BYTES];
    VEC(char*) names = {0};
    snprintf(full, sizeof full, "%s/%s", p->root, rel);
    DIR* d = depth < DEPTH_MAX ? opendir(full) : NULL;
    p->why = d ? NULL : "A folder of the application cannot be read.";
    for (struct dirent* e; d && (e = readdir(d));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            vec_push(&names, str_dupz(str_c(e->d_name)));
    if (d)
        closedir(d);
    if (names.n)
        qsort(names.p, names.n, sizeof *names.p, by_name);
    for (size_t i = 0; i < names.n && !p->why; i++) {
        struct stat st;
        Buf data = {0};
        int n    = snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", names.p[i]);
        snprintf(full, sizeof full, "%s/%s", p->root, sub);
        if (n >= (int)sizeof sub || lstat(full, &st))
            p->why = "A file of the application cannot be read.";
        else if (S_ISDIR(st.st_mode)) {
            put_entry(p->out, 'd', str_c(sub), S(""));
            pack_folder(p, sub, depth + 1);
        } else if (!S_ISREG(st.st_mode))
            p->why = "The application holds something that is neither a file nor a folder.";
        else if (!file_read(full, &data))
            p->why = "A file of the application cannot be read.";
        else
            put_entry(p->out, st.st_mode & 0111 ? 'x' : 'f', str_c(sub), buf_str(&data));
        buf_free(&data);
    }
    for (size_t i = 0; i < names.n; i++)
        free(names.p[i]);
    vec_free(&names);
    return !p->why;
}

/**
 * Pack an application.
 * @param dir (const char*)
 * @param out (Buf*)
 * @param unpacked (i64*) its size, for the notice
 * @param why (const char**)
 * @return (bool)
 */
bool package_make(const char* dir, Buf* out, i64* unpacked, const char** why) {
    Buf plain = {0};
    Packing p = {.root = dir, .out = &plain};
    bool ok   = pack_folder(&p, "", 0);
    put_entry(&plain, 'e', S(""), S(""));
    *unpacked = (i64)plain.n;
    if (ok && plain.n > PACKAGE_MAX) {
        ok    = false;
        p.why = "The application is too large.";
    }
    if (ok) {
        buf_puts(out, S(PACKAGE_HEAD));
        deflate_raw(buf_str(&plain), out);
    }
    buf_free(&plain);
    *why = p.why;
    return ok;
}

/**
 * Tell whether a path from a package stays inside the folder it is unpacked to.
 * @param s (Str)
 * @return (bool)
 */
static bool path_ok(Str s) {
    int depth = 0;
    if (!s.n || s.n >= PATH_BYTES || memchr(s.p, 0, s.n))
        return false;
    for (size_t at = 0; at <= s.n; depth++) {
        Str rest      = str_sub(s, at, s.n);
        ptrdiff_t end = str_find_ch(rest, '/');
        Str part      = end < 0 ? rest : str_sub(rest, 0, (size_t)end);
        if (!part.n || str_eq(part, S(".")) || str_eq(part, S("..")))
            return false;
        at += part.n + 1;
    }
    return depth <= DEPTH_MAX;
}

/**
 * Write a new file and have it on the disk before it is used.
 * @param path (const char*)
 * @param data (Str)
 * @param program (bool)
 * @return (bool)
 */
static bool write_new(const char* path, Str data, bool program) {
    int fd =
        open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, program ? 0755 : 0644);
    bool ok = fd >= 0;
    for (size_t i = 0; ok && i < data.n;) {
        ssize_t k = write(fd, data.p + i, data.n - i);
        if (k < 0 && errno == EINTR)
            continue;
        ok = k > 0;
        i += ok ? (size_t)k : 0;
    }
    ok = ok && fsync(fd) == 0;
    if (fd >= 0 && close(fd))
        ok = false;
    return ok;
}

/**
 * Read a number of 8 bytes.
 * @param p (const char*)
 * @return (u64)
 */
static u64 get_number(const char* p) {
    u64 v = 0;
    for (int i = 0; i < 8; i++)
        v |= (u64)(u8)p[i] << 8 * i;
    return v;
}

/**
 * Write the files of a list into a folder.
 * @param list (Str)
 * @param dir (const char*)
 * @return (const char*) what went wrong, or NULL
 */
static const char* unpack(Str list, const char* dir) {
    static const char damaged[] = "The package is damaged.";
    char full[3 * PATH_BYTES];
    for (size_t at = 0;;) {
        if (list.n - at < 17)
            return damaged;
        char kind = list.p[at];
        u64 name = get_number(list.p + at + 1), size = get_number(list.p + at + 9);
        at += 17;
        if (kind == 'e')
            return at == list.n ? NULL : damaged;
        if (name > list.n - at || size > list.n - at - name)
            return damaged;
        Str path = str_sub(list, at, at + name), data = str_sub(list, at + name, at + name + size);
        at += name + size;
        if (!path_ok(path) || (kind != 'd' && kind != 'f' && kind != 'x') || (kind == 'd' && size))
            return damaged;
        if (snprintf(full, sizeof full, "%s/" STR_FMT, dir, STR_ARG(path)) >= (int)sizeof full)
            return damaged;
        if (kind == 'd' ? mkdir(full, 0755) != 0 : !write_new(full, data, kind == 'x'))
            return errno == ENOSPC ? "The disk is full." : "The new version cannot be written.";
    }
}

/**
 * Unpack an application whose package_matches() was true.
 * @param package (Str)
 * @param dir (const char*)
 * @param unpacked (i64) from the notice
 * @param why (const char**)
 * @return (bool)
 */
bool package_open(Str package, const char* dir, i64 unpacked, const char** why) {
    Buf plain = {0};
    *why      = "The package is damaged.";
    if (unpacked <= 0 || unpacked > PACKAGE_MAX ||
        !package_plain(package, (size_t)unpacked, &plain) || (i64)plain.n != unpacked) {
        buf_free(&plain);
        return false;
    }
    if (mkdir(dir, 0755))
        *why = errno == ENOSPC ? "The disk is full." : "The new version cannot be written.";
    else
        *why = unpack(buf_str(&plain), dir);
    buf_free(&plain);
    return !*why;
}
