#ifndef GENLIB_H
#define GENLIB_H
#include "base.h"
#include <dirent.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

typedef VEC(Str) StrVec;

/**
 * Return the whole file; panics when it cannot be read.
 * @param path (const char*)
 * @return (Str)
 */
static inline Str gen_read(const char* path) {
    Buf b = {0};
    if (!file_read(path, &b))
        panic("cannot read %s", path);
    return buf_str(&b);
}

typedef struct Split {
    const char *p, *end;
    bool done;
} Split;

/**
 * Start splitting a text for gen_next or gen_line.
 * @param s (Str)
 * @return (Split)
 */
static inline Split gen_split(Str s) { return (Split){s.p, s.p + s.n, false}; }

/**
 * Take the text up to the next sep, which is consumed; false at the end.
 * @param s (Split*)
 * @param sep (char)
 * @param out (Str*)
 * @return (bool)
 */
static inline bool gen_next(Split* s, char sep, Str* out) {
    if (s->done)
        return false;
    const char* e = s->p == s->end ? NULL : memchr(s->p, sep, (size_t)(s->end - s->p));
    s->done       = !e;
    if (!e)
        e = s->end;
    *out = str_n(s->p, (size_t)(e - s->p));
    s->p = s->done ? e : e + 1;
    return true;
}

/**
 * Take the next line without its \n; there is no empty line after a final \n.
 * @param s (Split*)
 * @param out (Str*)
 * @return (bool)
 */
static inline bool gen_line(Split* s, Str* out) {
    return !(s->p == s->end) && gen_next(s, '\n', out);
}

/**
 * Tell whether c is an ASCII letter, digit or underscore.
 * @param c (int)
 * @return (bool)
 */
static inline bool gen_word_ch(int c) { return ch_alpha(c) || ch_digit(c) || c == '_'; }

/**
 * Parse a hexadecimal number; panics on any other character.
 * @param s (Str)
 * @return (u32)
 */
static inline u32 gen_hex(Str s) {
    u32 v = 0;
    for (size_t i = 0; i < s.n; i++) {
        int d = ch_hex((u8)s.p[i]);
        if (d < 0)
            panic("bad hex number %.*s", STR_ARG(s));
        v = v << 4 | (u32)d;
    }
    return v;
}

/**
 * Parse a decimal integer with an optional minus; panics on any other character.
 * @param s (Str)
 * @return (i64)
 */
static inline i64 gen_int(Str s) {
    bool neg = s.n && s.p[0] == '-';
    i64 v    = 0;
    for (size_t i = neg; i < s.n; i++) {
        if (!ch_digit(s.p[i]))
            panic("bad number %.*s", STR_ARG(s));
        v = v * 10 + (s.p[i] - '0');
    }
    return neg ? -v : v;
}

/**
 * Return the index of the first needle at or after from, or -1.
 * @param s (Str)
 * @param needle (Str)
 * @param from (size_t)
 * @return (ptrdiff_t)
 */
static inline ptrdiff_t gen_find_from(Str s, Str needle, size_t from) {
    if (from > s.n)
        return -1;
    ptrdiff_t i = str_find(str_n(s.p + from, s.n - from), needle);
    return i < 0 ? -1 : i + (ptrdiff_t)from;
}

/**
 * Return the index of the last needle, or -1.
 * @param s (Str)
 * @param needle (Str)
 * @return (ptrdiff_t)
 */
static inline ptrdiff_t gen_rfind(Str s, Str needle) {
    ptrdiff_t at = -1;
    for (ptrdiff_t i = 0; (i = gen_find_from(s, needle, (size_t)i)) >= 0; i++)
        at = i;
    return at;
}

/**
 * Return the CRC-32 (IEEE, as in zlib) of n bytes.
 * @param p (const void*)
 * @param n (size_t)
 * @return (u32)
 */
static inline u32 gen_crc32(const void* p, size_t n) {
    u32 c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= ((const u8*)p)[i];
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

/**
 * Return the text of an RFC without form feeds and without the page header and footer lines, which
 * start with these two strings.
 * @param path (const char*)
 * @param footer (Str)
 * @param header (Str)
 * @return (Str)
 */
static inline Str gen_read_rfc(const char* path, Str footer, Str header) {
    Buf b = {0};
    Str line, text = gen_read(path);
    for (Split sp = gen_split(text); gen_line(&sp, &line);) {
        while (line.n && line.p[0] == '\f')
            line = str_sub(line, 1, line.n);
        if (str_starts(line, footer) || str_starts(line, header))
            continue;
        buf_puts(&b, line);
        buf_putc(&b, '\n');
    }
    return buf_str(&b);
}

/**
 * Return the text after the first needle at or after from.
 * @param s (Str)
 * @param needle (const char*)
 * @param from (size_t)
 * @return (Str)
 */
static inline Str gen_after(Str s, const char* needle, size_t from) {
    ptrdiff_t i = gen_find_from(s, str_c(needle), from);
    if (i < 0)
        panic("not found: %s", needle);
    return str_sub(s, (size_t)i + strlen(needle), s.n);
}

/**
 * Return the text before the first needle; panics when there is none.
 * @param s (Str)
 * @param needle (const char*)
 * @return (Str)
 */
static inline Str gen_before(Str s, const char* needle) {
    ptrdiff_t i = str_find(s, str_c(needle));
    if (i < 0)
        panic("not found: %s", needle);
    return str_sub(s, 0, (size_t)i);
}

/**
 * Find the integers in a text, whatever stands between them; signs count when minus is set. Returns
 * how many (at most max are stored).
 * @param s (Str)
 * @param minus (bool)
 * @param max (int)
 * @param out (i64*)
 * @return (int)
 */
static inline int gen_find_ints(Str s, bool minus, int max, i64* out) {
    int n = 0;
    for (size_t i = 0; i < s.n && n < max;) {
        if (!ch_digit(s.p[i])) {
            i++;
            continue;
        }
        size_t from = i;
        while (i < s.n && ch_digit(s.p[i]))
            i++;
        i64 v    = gen_int(str_sub(s, from, i));
        out[n++] = minus && from && s.p[from - 1] == '-' ? -v : v;
    }
    return n;
}

/**
 * Order Str values bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static inline int gen_cmp_str(const void* a, const void* b) {
    return str_cmp(*(const Str*)a, *(const Str*)b);
}

/**
 * Sort a list of strings bytewise.
 * @param v (StrVec*)
 * @return (void)
 */
static inline void gen_sort(StrVec* v) {
    if (v->n)
        qsort(v->p, v->n, sizeof(Str), gen_cmp_str);
}

/**
 * Sort a list of strings and remove duplicates.
 * @param v (StrVec*)
 * @return (void)
 */
static inline void gen_sort_uniq(StrVec* v) {
    gen_sort(v);
    size_t n = 0;
    for (size_t i = 0; i < v->n; i++)
        if (!n || !str_eq(v->p[n - 1], v->p[i]))
            v->p[n++] = v->p[i];
    v->n = n;
}

/**
 * Return the sorted names (not paths) of the files in dir that end in suffix.
 * @param dir (const char*)
 * @param suffix (const char*)
 * @return (StrVec)
 */
static inline StrVec gen_list(const char* dir, const char* suffix) {
    StrVec v = {0};
    DIR* d   = opendir(dir);
    if (!d)
        panic("cannot open %s (run this from the project's root)", dir);
    for (struct dirent* e; (e = readdir(d));)
        if (e->d_name[0] != '.' && str_ends(str_c(e->d_name), str_c(suffix)))
            vec_push(&v, str_c(strdup(e->d_name)));
    closedir(d);
    gen_sort(&v);
    return v;
}

#define gen_put_ints(b, v, count, per, nl)                                                         \
    do {                                                                                           \
        size_t n__ = (size_t)(count);                                                              \
        for (size_t i__ = 0; i__ < n__; i__++)                                                     \
            buf_printf((b), "%lld,%s", (long long)(v)[i__],                                        \
                       i__ + 1 == n__              ? (nl) ? "\n" : ""                              \
                       : (i__ + 1) % (size_t)(per) ? ""                                            \
                                                   : "\n");                                        \
    } while (0)

/**
 * Append s as a C string literal.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static inline void gen_put_cstr(Buf* b, Str s) {
    buf_putc(b, '"');
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '"' || s.p[i] == '\\')
            buf_putc(b, '\\');
        buf_putc(b, s.p[i]);
    }
    buf_putc(b, '"');
}

/**
 * Replace path in one step, and only when the text differs: others may be compiling it.
 * @param path (const char*)
 * @param text (Str)
 * @return (bool)
 */
static inline bool gen_write(const char* path, Str text) {
    Buf old = {0};
    if (file_read(path, &old) && str_eq(buf_str(&old), text))
        return false;
    char tmp[1024];
    if (snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid()) >= (int)sizeof tmp)
        panic("path too long: %s", path);
    if (!file_write(tmp, text) || rename(tmp, path))
        panic("cannot write %s", path);
    return true;
}

typedef struct GenWrap {
    Buf* out;
    size_t width;
    const char* indent;
    size_t line;
    bool open;
} GenWrap;

/**
 * End the current line, cutting its trailing spaces.
 * @param w (GenWrap*)
 * @return (void)
 */
static inline void gen_wrap_end(GenWrap* w) {
    while (w->open && w->out->n > w->line && w->out->p[w->out->n - 1] == ' ')
        w->out->n--;
    buf_putc(w->out, '\n');
    w->open = false;
}

/**
 * Append an item, on a new line when it does not fit.
 * @param w (GenWrap*)
 * @param item (Str)
 * @return (void)
 */
static inline void gen_wrap(GenWrap* w, Str item) {
    if (w->open && w->out->n - w->line + item.n > w->width)
        gen_wrap_end(w);
    if (!w->open) {
        w->line = w->out->n;
        w->open = true;
        if (w->indent)
            buf_puts(w->out, str_c(w->indent));
    }
    buf_puts(w->out, item);
}

/**
 * Append a formatted item of at most 511 bytes through gen_wrap.
 * @param w (GenWrap*)
 * @param fmt (const char*)
 * @return (void)
 */
PRINTF_LIKE(2, 3) static inline void gen_wrapf(GenWrap* w, const char* fmt, ...) {
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof t)
        panic("item too long");
    gen_wrap(w, str_n(t, (size_t)n));
}

typedef struct UcdRow {
    Str f[24];
    int n;
} UcdRow;

/**
 * Read the next data line of a UCD file, split at ';' and trimmed; false at the end.
 * @param lines (Split*)
 * @param r (UcdRow*)
 * @return (bool)
 */
static inline bool ucd_next(Split* lines, UcdRow* r) {
    for (Str line; gen_line(lines, &line);) {
        ptrdiff_t hash = str_find_ch(line, '#');
        if (hash >= 0)
            line.n = (size_t)hash;
        if (!(line = str_trim(line)).n)
            continue;
        *r      = (UcdRow){0};
        Split s = gen_split(line);
        for (Str f; gen_next(&s, ';', &f);) {
            if (r->n == ARRAY_LEN(r->f))
                panic("too many fields: %.*s", STR_ARG(line));
            r->f[r->n++] = str_trim(f);
        }
        return true;
    }
    return false;
}

/**
 * Parse "lo" or "lo..hi"; panics when it is no range of code points.
 * @param s (Str)
 * @param lo (u32*)
 * @param hi (u32*)
 * @return (void)
 */
static inline void ucd_range(Str s, u32* lo, u32* hi) {
    ptrdiff_t dots = str_find(s, S(".."));
    *lo            = gen_hex(dots < 0 ? s : str_sub(s, 0, (size_t)dots));
    *hi            = dots < 0 ? *lo : gen_hex(str_sub(s, (size_t)dots + 2, s.n));
    if (*hi > 0x10FFFF || *lo > *hi)
        panic("bad range %.*s", STR_ARG(s));
}

/**
 * Read "0041 030A" as code points into out and return how many.
 * @param s (Str)
 * @param out (u32*)
 * @param max (int)
 * @return (int)
 */
static inline int ucd_seq(Str s, u32* out, int max) {
    int n    = 0;
    Split sp = gen_split(s);
    for (Str w; gen_next(&sp, ' ', &w);) {
        if (!w.n)
            continue;
        if (n == max)
            panic("sequence too long: %.*s", STR_ARG(s));
        out[n++] = gen_hex(w);
    }
    return n;
}

typedef enum { GJ_NULL, GJ_FALSE, GJ_TRUE, GJ_NUM, GJ_STR, GJ_ARR, GJ_OBJ } GJsonType;
typedef struct GJson GJson;

struct GJson {
    GJsonType type;
    f64 num;
    Str str;

    struct {
        GJson* p;
        size_t n, cap;
    } kids;

    Str key;
};

/**
 * Skip JSON whitespace.
 * @param s (Split*)
 * @return (void)
 */
static inline void gj_ws(Split* s) {
    while (s->p < s->end && ch_ws(*s->p))
        s->p++;
}

/**
 * Skip whitespace and return the next character; panics at the end of the text.
 * @param s (Split*)
 * @return (char)
 */
static inline char gj_peek(Split* s) {
    gj_ws(s);
    if (s->p == s->end)
        panic("JSON ends early");
    return *s->p;
}

/**
 * Skip whitespace and consume a literal; panics when the text differs.
 * @param s (Split*)
 * @param lit (Str)
 * @return (void)
 */
static inline void gj_expect(Split* s, Str lit) {
    gj_ws(s);
    if (!str_starts(str_n(s->p, (size_t)(s->end - s->p)), lit))
        panic("JSON: expected %.*s", STR_ARG(lit));
    s->p += lit.n;
}

/**
 * Parse a JSON string into a malloc'd, unescaped UTF-8 text.
 * @param s (Split*)
 * @return (Str)
 */
static inline Str gj_string(Split* s) {
    gj_expect(s, S("\""));
    Buf b = {0};
    while (s->p < s->end && *s->p != '"') {
        char c = *s->p++;
        if (c != '\\') {
            buf_putc(&b, c);
            continue;
        }
        if (s->p == s->end)
            break;
        c = *s->p++;
        if (c == 'u') {
            u32 u[2] = {0};
            for (int k = 0; k < 2; k++) {
                if (s->end - s->p < 4)
                    panic("JSON: bad escape");
                u[k] = gen_hex(str_n(s->p, 4));
                s->p += 4;
                if (k || u[0] >> 10 != 0xD800 >> 10 || s->end - s->p < 6 || s->p[0] != '\\' ||
                    s->p[1] != 'u')
                    break;
                s->p += 2;
            }
            if (u[1] >> 10 == 0xDC00 >> 10)
                buf_put_cp(&b, 0x10000 + ((u[0] & 0x3FF) << 10 | (u[1] & 0x3FF)));
            else {
                buf_put_cp(&b, u[0]);
                if (u[1])
                    buf_put_cp(&b, u[1]);
            }
        } else {
            const char *from = "bfnrt", *at = strchr(from, c);
            buf_putc(&b, at ? "\b\f\n\r\t"[at - from] : c);
        }
    }
    gj_expect(s, S("\""));
    return buf_str(&b);
}

/**
 * Parse one JSON value with everything in it; panics on malformed input.
 * @param s (Split*)
 * @return (GJson)
 */
static inline GJson gj_value(Split* s) {
    GJson v = {0};
    char c  = gj_peek(s);
    if (c == '"') {
        v.type = GJ_STR;
        v.str  = gj_string(s);
    } else if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        v.type     = c == '{' ? GJ_OBJ : GJ_ARR;
        s->p++;
        while (gj_peek(s) != close) {
            if (v.kids.n)
                gj_expect(s, S(","));
            Str key = {0};
            if (v.type == GJ_OBJ) {
                key = gj_string(s);
                gj_expect(s, S(":"));
            }
            GJson kid = gj_value(s);
            kid.key   = key;
            vec_push(&v.kids, kid);
        }
        s->p++;
    } else if (c == 'n')
        gj_expect(s, S("null"));
    else if (c == 't') {
        gj_expect(s, S("true"));
        v.type = GJ_TRUE;
    } else if (c == 'f') {
        gj_expect(s, S("false"));
        v.type = GJ_FALSE;
    } else {
        char t[64], *end;
        size_t n = MIN((size_t)(s->end - s->p), sizeof t - 1);
        memcpy(t, s->p, n);
        t[n]   = 0;
        v.type = GJ_NUM;
        v.num  = strtod(t, &end);
        if (end == t)
            panic("JSON: unexpected '%c'", c);
        s->p += end - t;
    }
    return v;
}

/**
 * Parse a JSON file; panics when it is unreadable or malformed.
 * @param path (const char*)
 * @return (GJson)
 */
static inline GJson gen_json(const char* path) {
    Split s = gen_split(gen_read(path));
    GJson v = gj_value(&s);
    gj_ws(&s);
    if (s.p != s.end)
        panic("%s: text after the JSON value", path);
    return v;
}

/**
 * Return a member of an object; panics when it is missing.
 * @param obj (const GJson*)
 * @param key (const char*)
 * @return (const GJson*)
 */
static inline const GJson* gj_get(const GJson* obj, const char* key) {
    for (size_t i = 0; i < obj->kids.n; i++)
        if (str_eq(obj->kids.p[i].key, str_c(key)))
            return &obj->kids.p[i];
    panic("JSON: no member %s", key);
}

/**
 * Return a member that may be missing: NULL when obj is NULL or has none.
 * @param obj (const GJson*)
 * @param key (Str)
 * @return (const GJson*)
 */
static inline const GJson* gj_opt(const GJson* obj, Str key) {
    for (size_t i = 0; obj && i < obj->kids.n; i++)
        if (str_eq(obj->kids.p[i].key, key))
            return &obj->kids.p[i];
    return NULL;
}

/**
 * Free a JSON value with all its members.
 * @param v (GJson*)
 * @return (void)
 */
static inline void gj_free(GJson* v) {
    for (size_t i = 0; i < v->kids.n; i++)
        gj_free(&v->kids.p[i]);
    free(v->kids.p);
    free((char*)v->str.p);
    free((char*)v->key.p);
}

/**
 * Run a program found in PATH and wait for it; panics unless it exits with 0.
 * @param argv (char* const[])
 * @return (void)
 */
static inline void gen_run(char* const argv[]) {
    pid_t pid;
    int st, e = posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ);
    if (e)
        panic("%s: %s", argv[0], strerror(e));
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st))
        panic("%s failed", argv[0]);
}

/**
 * Get url into the file `path` unless it is there already. The file appears only when it is
 * complete.
 * @param url (const char*)
 * @param path (const char*)
 * @return (void)
 */
static inline void gen_fetch(const char* url, const char* path) {
    if (!access(path, F_OK))
        return;
    char part[1024];
    if (snprintf(part, sizeof part, "%s.part", path) >= (int)sizeof part)
        panic("path too long: %s", path);
    gen_run((char*[]){"curl", "-fsSL", "--create-dirs", "-A", "table-generator", "-o", part,
                      (char*)url, NULL});
    if (rename(part, path))
        panic("cannot write %s", path);
}
#endif
