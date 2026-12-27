#include "archive.h"
#include "os.h"

enum { BLOCKS_MAX = 100000, HEADER_MAX = 2 << 20, FIRST_READ = 512 };

/**
 * Read a piece of a file.
 * @param s (const Source*)
 * @param at (u64)
 * @param n (size_t)
 * @param out (Buf*) emptied first
 * @return (Str) as much of it as there is
 */
Str source_read(const Source* s, u64 at, size_t n, Buf* out) {
    if (s->mem.p)
        return at < s->mem.n ? str_sub(s->mem, (size_t)at, (size_t)at + MIN(n, s->mem.n - at))
                             : S("");
    out->n = 0;
    buf_reserve(out, n + 1);
    while (out->n < n && at <= INT64_MAX - n) {
        ptrdiff_t k = os_read_at(s->fd, out->p + out->n, n - out->n, at + out->n);
        if (k <= 0)
            break;
        out->n += (size_t)k;
    }
    return buf_str(out);
}

/**
 * Tell whether a file begins like a RAR archive.
 * @param head (Str)
 * @return (bool)
 */
bool is_rar(Str head) {
    return str_starts(head, str_n("Rar!\x1A\7\0", 7)) ||
           str_starts(head, str_n("Rar!\x1A\7\1\0", 8));
}

/**
 * Pass on the name of a file of an old archive, which may stand there twice: in the letters of some
 * old system, and after a zero packed as differences to that. The second one counts.
 * @param raw (Str)
 * @param wide (bool) it has a second one, or is UTF-8
 * @param out (Buf*)
 * @return (void)
 */
static void old_name(Str raw, bool wide, Buf* out) {
    size_t zero = wide ? strnlen(raw.p, raw.n) : raw.n;
    Str plain = str_sub(raw, 0, zero), in = str_sub(raw, zero + 1, raw.n);
    out->n = 0;
    if (!in.n) {
        buf_puts(out, plain);
        return;
    }
    u32 high = (u8)in.p[0], flags = 0;
    size_t i = 1, done = 0;
    for (int left = 0; i < in.n && done < raw.n; flags <<= 2, left -= 2) {
        if (!left) {
            flags = (u8)in.p[i++];
            left  = 8;
        }
        if (i >= in.n)
            break;
        u32 how = flags >> 6 & 3, c = (u8)in.p[i++];
        if (how < 3) {
            c |= how == 1 ? high << 8 : how == 2 && i < in.n ? (u32)(u8)in.p[i++] << 8 : 0;
            buf_put_cp(out, c);
            done++;
            continue;
        }
        u32 add = c & 0x80 && i < in.n ? (u8)in.p[i++] : 0, page = c & 0x80 ? high << 8 : 0;
        for (u32 n = (c & 0x7f) + 2; n > 0 && done < plain.n; n--, done++)
            buf_put_cp(out, (((u8)plain.p[done] + add) & 0xff) | page);
    }
}

/**
 * List an archive of the old format.
 * @param s (const Source*)
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (ArchiveEnd)
 */
static ArchiveEnd list_old(const Source* s, ArchiveName* add, void* ud) {
    Buf b = {0}, name = {0};
    ArchiveEnd end = ARCHIVE_PART;
    u64 at         = 7;
    for (int i = 0; i < BLOCKS_MAX && at < s->size; i++) {
        Str h = source_read(s, at, FIRST_READ, &b);
        if (h.n < 7)
            break;
        u8 type  = (u8)h.p[2];
        u32 bits = (u32)le(h.p + 3, 2);
        size_t n = (size_t)le(h.p + 5, 2);
        if (type == 0x7b) {
            end = ARCHIVE_ALL;
            break;
        }
        if (type == 0x73 && bits & 0x80) {
            end = ARCHIVE_HIDDEN;
            break;
        }
        h = n > h.n ? source_read(s, at, n, &b) : str_sub(h, 0, n);
        if (n < 7 || h.n < n || (bits & 0x8000 && n < 11))
            break;
        u64 body = bits & 0x8000 ? le(h.p + 7, 4) : 0;
        if (type == 0x74 && n >= 32) {
            size_t from = 32, len = (size_t)le(h.p + 26, 2);
            u32 mode = (u8)h.p[15] == 3 ? (u32)le(h.p + 28, 4) : 0;
            if (bits & 0x100 && n >= 40) {
                body |= le(h.p + 32, 4) << 32;
                from = 40;
            }
            old_name(str_sub(h, from, from + len), bits & 0x200, &name);
            if ((bits & 0xe0) == 0xe0)
                buf_putc(&name, '/');
            add(ud, buf_str(&name), (mode & 0170000) == 0100000 && mode & 0111);
        }
        if (body > s->size)
            break;
        at += n + body;
    }
    buf_free(&b);
    buf_free(&name);
    return at == s->size ? ARCHIVE_ALL : end;
}

/**
 * Take a number of seven bits a byte off a text.
 * @param s (Str*) emptied when it has none
 * @return (u64)
 */
static u64 take_number(Str* s) {
    u64 v = 0;
    for (size_t i = 0; i < 10 && i < s->n; i++) {
        v |= (u64)((u8)s->p[i] & 0x7f) << (7 * i);
        if (!((u8)s->p[i] & 0x80)) {
            *s = str_sub(*s, i + 1, s->n);
            return v;
        }
    }
    *s = S("");
    return 0;
}

/**
 * Pass on the file that a header of the new format is about.
 * @param h (Str) from its own fields on
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (void)
 */
static void new_file(Str h, ArchiveName* add, void* ud) {
    u64 bits = take_number(&h);
    take_number(&h);
    u64 mode = take_number(&h);
    h        = str_sub(h, (bits & 2 ? 4 : 0) + (bits & 4 ? 4 : 0), h.n);
    take_number(&h);
    bool other = take_number(&h) != 1;
    u64 n      = take_number(&h);
    Buf name   = {0};
    buf_puts(&name, str_sub(h, 0, (size_t)MIN(n, (u64)h.n)));
    if (bits & 1)
        buf_putc(&name, '/');
    add(ud, buf_str(&name), !other && (mode & 0170000) == 0100000 && mode & 0111);
    buf_free(&name);
}

/**
 * List an archive of the new format.
 * @param s (const Source*)
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (ArchiveEnd)
 */
static ArchiveEnd list_new(const Source* s, ArchiveName* add, void* ud) {
    Buf b          = {0};
    ArchiveEnd end = ARCHIVE_PART;
    u64 at         = 8;
    for (int i = 0; i < BLOCKS_MAX && at < s->size; i++) {
        Str h = source_read(s, at, FIRST_READ, &b), rest = str_sub(h, 4, h.n);
        size_t n = (size_t)take_number(&rest), before = h.n - rest.n;
        if (!n || n > HEADER_MAX || h.n < 7 || !rest.n)
            break;
        h = n > rest.n ? source_read(s, at, before + n, &b) : h;
        if (h.n < before + n)
            break;
        rest     = str_sub(h, before, before + n);
        u64 type = take_number(&rest), bits = take_number(&rest);
        if (type == 4 || type == 5) {
            end = type == 4 ? ARCHIVE_HIDDEN : ARCHIVE_ALL;
            break;
        }
        if (bits & 1)
            take_number(&rest);
        u64 body = bits & 2 ? take_number(&rest) : 0;
        if (type == 2)
            new_file(rest, add, ud);
        if (body > s->size)
            break;
        at += before + n + body;
    }
    buf_free(&b);
    return end;
}

/**
 * List the files of a RAR archive.
 * @param s (const Source*) for which is_rar is true
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (ArchiveEnd)
 */
ArchiveEnd rar_list(const Source* s, ArchiveName* add, void* ud) {
    Buf b    = {0};
    Str h    = source_read(s, 0, 7, &b);
    bool old = h.n == 7 && !h.p[6];
    buf_free(&b);
    return old ? list_old(s, add, ud) : list_new(s, add, ud);
}
