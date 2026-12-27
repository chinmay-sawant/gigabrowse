#ifndef WPTMANIFEST_H
#define WPTMANIFEST_H
#include "base.h"
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef enum {
    WPT_TESTHARNESS,
    WPT_REFTEST,
    WPT_PRINT_REFTEST,
    WPT_CRASHTEST,
    WPT_MANUAL,
    WPT_VISUAL,
    WPT_SUPPORT,
    WPT_NKINDS
} WptKind;

typedef struct WptRef {
    const char* url;
    bool mismatch;
} WptRef;

typedef struct WptFuzzy {
    const char* ref;
    int diff_min, diff_max, px_min, px_max;
} WptFuzzy;

typedef struct WptTest {
    WptKind kind;
    const char *path, *url;
    WptRef* refs;
    WptFuzzy* fuzzy;
    int nrefs, nfuzzy;
    bool timeout_long, https, h2, testdriver, tentative;
} WptTest;

typedef struct WptManifest {
    WptTest* v;
    size_t n;
    size_t files;
    Arena arenas[4];
} WptManifest;

static const char* const wpt_kind_names[WPT_NKINDS] = {
    "testharness", "reftest", "print-reftest", "crashtest", "manual", "visual", "support"};
static inline bool wpt_manifest_scan(const char* root, const char* prefix, WptManifest* out);
static inline void wpt_manifest_free(WptManifest* m);

typedef VEC(WptTest) MfList;

typedef struct MfAttr {
    Str name, value;
} MfAttr;

typedef struct MfFile {
    Arena* a;
    const char* path;
    Str dir, name, ext, type;
    bool markup;
    MfList* out;
} MfFile;

typedef struct MfInfo {
    WptTest t;
    VEC(Str) variants;
    VEC(WptRef) refs;
    VEC(WptFuzzy) fuzzy;
    Str global;
    bool harness, css_manual, css_visual;
} MfInfo;

/**
 * Terminate a buffer with NUL and return its text.
 * @param b (Buf*)
 * @return (const char*)
 */
static const char* mf_z(Buf* b) {
    buf_reserve(b, 1);
    b->p[b->n] = 0;
    return b->p;
}

/**
 * Return true if s is one of the space-separated words.
 * @param s (Str)
 * @param words (const char*)
 * @return (bool)
 */
static bool mf_in(Str s, const char* words) {
    for (const char* p = words; *p;) {
        size_t n = strcspn(p, " ");
        if (s.n == n && !memcmp(s.p, p, n))
            return true;
        p += n;
        while (*p == ' ')
            p++;
    }
    return false;
}

/**
 * Return true if want is a whole sep-separated part of s.
 * @param s (Str)
 * @param sep (char)
 * @param want (const char*)
 * @return (bool)
 */
static bool mf_part(Str s, char sep, const char* want) {
    size_t n = strlen(want);
    for (size_t i = 0, b = 0; i <= s.n; i++)
        if (i == s.n || s.p[i] == sep) {
            if (i - b == n && !memcmp(s.p + b, want, n))
                return true;
            b = i + 1;
        }
    return false;
}

/**
 * Return the ASCII lower case of a character.
 * @param c (int)
 * @return (int)
 */
static int mf_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/**
 * Return true for HTML white space.
 * @param c (int)
 * @return (bool)
 */
static bool mf_space(int c) { return c == ' ' || (c >= 9 && c <= 13 && c != 11); }

/**
 * Find lower-case text in p..e, ignoring ASCII case. NULL: not there.
 * @param p (const char*)
 * @param e (const char*)
 * @param what (const char*)
 * @return (const char*)
 */
static const char* mf_find(const char* p, const char* e, const char* what) {
    size_t n = strlen(what);
    for (; (size_t)(e - p) >= n; p++) {
        size_t i = 0;
        while (i < n && mf_lower((u8)p[i]) == what[i])
            i++;
        if (i == n)
            return p;
    }
    return NULL;
}

/**
 * Return a tag or attribute name in lower case, without its namespace prefix.
 * @param a (Arena*)
 * @param b (const char*)
 * @param e (const char*)
 * @return (Str)
 */
static Str mf_name(Arena* a, const char* b, const char* e) {
    for (const char* c = b; c < e; c++)
        if (*c == ':')
            b = c + 1;
    char* z = arena_alloc(a, (size_t)(e - b) + 1);
    for (const char* c = b; c < e; c++)
        z[c - b] = (char)mf_lower((u8)*c);
    return str_n(z, (size_t)(e - b));
}

/**
 * Return an attribute value trimmed, with the character references that tests use decoded.
 * @param a (Arena*)
 * @param b (const char*)
 * @param e (const char*)
 * @return (Str)
 */
static Str mf_text(Arena* a, const char* b, const char* e) {
    static const struct {
        const char* z;
        char c;
    } ref[] = {{"&amp;", '&'}, {"&quot;", '"'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&apos;", '\''}};

    char* z  = arena_alloc(a, (size_t)(e - b) + 1);
    size_t n = 0;
    while (b < e && mf_space((u8)*b))
        b++;
    while (e > b && mf_space((u8)e[-1]))
        e--;
    while (b < e) {
        size_t used = 0;
        if (*b == '&') {
            for (size_t i = 0; i < ARRAY_LEN(ref) && !used; i++) {
                size_t k = strlen(ref[i].z);
                if ((size_t)(e - b) >= k && !memcmp(b, ref[i].z, k)) {
                    z[n++] = ref[i].c;
                    used   = k;
                }
            }
            if (!used && e - b > 3 && b[1] == '#') {
                bool hex      = (b[2] | 32) == 'x';
                const char* p = b + 2 + hex;
                u32 v         = 0;
                int d;
                while (p < e && (d = ch_hex((u8)*p)) >= 0 && (hex || d < 10) && v < 0x110000) {
                    v = v * (hex ? 16 : 10) + (u32)d;
                    p++;
                }
                if (p < e && *p == ';' && v && v < 0x110000) {
                    int k = v < 0x80 ? 1 : v < 0x800 ? 2 : v < 0x10000 ? 3 : 4;
                    if (p + 1 - b >= k) {
                        n += (size_t)utf8_put(z + n, v);
                        used = (size_t)(p + 1 - b);
                    }
                }
            }
        }
        if (used)
            b += used;
        else
            z[n++] = *b++;
    }
    return str_n(z, n);
}

/**
 * Find the next start tag of interest after *pp: its name is "script", "link" or "meta". Comments,
 * CDATA and script or style text are stepped over.
 * @param a (Arena*)
 * @param pp (const char**)
 * @param e (const char*)
 * @param name (Str*)
 * @param at (MfAttr[16])
 * @param nat (int*)
 * @return (bool)
 */
static bool mf_tag(Arena* a, const char** pp, const char* e, Str* name, MfAttr at[16], int* nat) {
    const char* p = *pp;
    while (p < e && (p = memchr(p, '<', (size_t)(e - p)))) {
        if (e - p >= 4 && !memcmp(p, "<!--", 4)) {
            p = mf_find(p + 4, e, "-->");
            if (!p)
                break;
            p += 3;
            continue;
        }
        if (e - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            p = mf_find(p + 9, e, "]]>");
            if (!p)
                break;
            p += 3;
            continue;
        }
        const char* b = ++p;
        while (p < e && !mf_space((u8)*p) && *p != '/' && *p != '>' && *p != '<')
            p++;
        size_t len = (size_t)(p - b);
        if (!len || len > 32 || !ch_alpha((u8)*b))
            continue;
        Str n     = mf_name(a, b, p);
        bool want = mf_in(n, "script link meta"), closed = false;
        *nat = 0;
        while (p < e && *p != '>') {
            while (p < e && (mf_space((u8)*p) || *p == '/'))
                closed = *p++ == '/';
            if (p >= e || *p == '>')
                break;
            const char* k = p++;
            closed        = false;
            while (p < e && !mf_space((u8)*p) && *p != '=' && *p != '/' && *p != '>')
                p++;
            const char *ke = p, *v = p, *ve = p;
            while (p < e && mf_space((u8)*p))
                p++;
            if (p < e && *p == '=') {
                p++;
                while (p < e && mf_space((u8)*p))
                    p++;
                if (p < e && (*p == '"' || *p == '\'')) {
                    char c = *p++;
                    v      = p;
                    ve     = memchr(p, c, (size_t)(e - p));
                    if (!ve)
                        return false;
                    p = ve + 1;
                } else {
                    v = p;
                    while (p < e && !mf_space((u8)*p) && *p != '>')
                        p++;
                    ve = p;
                }
            }
            if (want && *nat < 16)
                at[(*nat)++] = (MfAttr){mf_name(a, k, ke), mf_text(a, v, ve)};
        }
        if (p < e)
            p++;
        if (mf_in(n, "script style") && !closed) {
            const char* c = mf_find(p, e, n.p[1] == 'c' ? "</script" : "</style");
            if (c)
                p = c;
            else if (!want)
                break;
            else {
                p = e;
            }
        }
        if (want) {
            *pp   = p;
            *name = n;
            return true;
        }
    }
    return false;
}

/**
 * Return the value of an attribute, absent when the tag has none of that name.
 * @param at (const MfAttr*)
 * @param n (int)
 * @param name (const char*)
 * @return (Str)
 */
static Str mf_attr(const MfAttr* at, int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (str_eq(at[i].name, str_c(name)))
            return at[i].value;
    return (Str){NULL, 0};
}

/**
 * Resolve an href against the test's own URL.
 * @param f (const MfFile*)
 * @param href (Str)
 * @return (const char*)
 */
static const char* mf_url(const MfFile* f, Str href) {
    if (href.n && href.p[0] == '/')
        return arena_str(f->a, href).p;
    for (size_t i = 0; i < href.n && href.p[i] != '/' && href.p[i] != '?' && href.p[i] != '#'; i++)
        if (href.p[i] == ':')
            return arena_str(f->a, href).p;
    size_t q = 0;
    while (q < href.n && href.p[q] != '?' && href.p[q] != '#')
        q++;
    Buf b = {0};
    buf_putc(&b, '/');
    buf_puts(&b, f->dir);
    if (!q)
        buf_put(&b, f->path + f->dir.n, strlen(f->path) - f->dir.n);
    for (size_t i = 0; i < q;) {
        size_t s = i;
        while (i < q && href.p[i] != '/')
            i++;
        Str seg    = str_sub(href, s, i);
        bool slash = i < q;
        if (slash)
            i++;
        if (str_eq(seg, S(".")))
            continue;
        if (str_eq(seg, S(".."))) {
            if (b.n > 1)
                do
                    b.n--;
                while (b.p[b.n - 1] != '/');
            continue;
        }
        buf_puts(&b, seg);
        if (slash)
            buf_putc(&b, '/');
    }
    buf_puts(&b, str_sub(href, q, href.n));
    const char* r = arena_str(f->a, buf_str(&b)).p;
    buf_free(&b);
    return r;
}

/**
 * Parse "a" or "a-b". false: it is neither.
 * @param s (Str)
 * @param lo (int*)
 * @param hi (int*)
 * @return (bool)
 */
static bool mf_range(Str s, int* lo, int* hi) {
    long v[2]  = {0, 0};
    int k      = 0;
    bool digit = false;
    s          = str_trim(s);
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '-' && !k && digit) {
            k     = 1;
            digit = false;
            continue;
        }
        if (!ch_digit((u8)s.p[i]) || v[k] > INT_MAX / 10 - 1)
            return false;
        v[k]  = v[k] * 10 + (s.p[i] - '0');
        digit = true;
    }
    *lo = (int)v[0];
    *hi = (int)v[k];
    return digit;
}

/**
 * Parse [ref:]maxDifference=a-b;totalPixels=c-d, where the names may be left out. false: malformed.
 * @param f (const MfFile*)
 * @param s (Str)
 * @param z (WptFuzzy*)
 * @return (bool)
 */
static bool mf_fuzzy(const MfFile* f, Str s, WptFuzzy* z) {
    ptrdiff_t semi = str_find_ch(s, ';');
    if (semi < 0)
        return false;
    Str part[2] = {str_sub(s, 0, (size_t)semi), str_sub(s, (size_t)semi + 1, s.n)};
    z->ref      = NULL;
    int pos     = 0;
    size_t c    = part[0].n;
    while (c && part[0].p[c - 1] != ':')
        c--;
    if (c) {
        z->ref  = mf_url(f, str_trim(str_sub(part[0], 0, c - 1)));
        part[0] = str_sub(part[0], c, part[0].n);
    }
    for (int i = 0; i < 2; i++) {
        ptrdiff_t eq = str_find_ch(part[i], '=');
        int slot     = pos++, lo, hi;
        if (eq >= 0) {
            Str k = str_trim(str_sub(part[i], 0, (size_t)eq));
            slot  = str_eq(k, S("totalPixels"));
            if (!slot && !str_eq(k, S("maxDifference")))
                return false;
        }
        if (!mf_range(eq < 0 ? part[i] : str_sub(part[i], (size_t)eq + 1, part[i].n), &lo, &hi))
            return false;
        if (slot) {
            z->px_min = lo;
            z->px_max = hi;
        } else {
            z->diff_min = lo;
            z->diff_max = hi;
        }
    }
    return true;
}

/**
 * Collect what the script, link and meta elements of a test say about it.
 * @param f (const MfFile*)
 * @param src (Str)
 * @param in (MfInfo*)
 * @return (void)
 */
static void mf_scan_markup(const MfFile* f, Str src, MfInfo* in) {
    const char *p = src.p, *e = src.p + src.n;
    Str name;
    MfAttr at[16];
    int n;
    while (mf_tag(f->a, &p, e, &name, at, &n)) {
        if (name.p[0] == 's') {
            Str s = mf_attr(at, n, "src");
            if (!s.p)
                continue;
            in->harness |= str_eq(s, S("/resources/testharness.js"));
            in->t.testdriver |= str_eq(s, S("/resources/testdriver.js"));
        } else if (name.p[0] == 'l') {
            Str rel = mf_attr(at, n, "rel"), href = mf_attr(at, n, "href");
            bool mis = rel.p && str_ieq(rel, S("mismatch"));
            if (href.p && rel.p && (mis || str_ieq(rel, S("match"))))
                vec_push(&in->refs, (WptRef){mf_url(f, href), mis});
        } else {
            Str k = mf_attr(at, n, "name"), v = mf_attr(at, n, "content");
            WptFuzzy z = {0};
            if (!k.p || !v.p)
                continue;
            if (str_eq(k, S("timeout")))
                in->t.timeout_long |= str_eq(v, S("long"));
            else if (str_eq(k, S("variant")))
                vec_push(&in->variants, v);
            else if (str_eq(k, S("fuzzy"))) {
                if (mf_fuzzy(f, v, &z))
                    vec_push(&in->fuzzy, z);
            } else if (str_eq(k, S("flags"))) {
                for (Str r = v; r.n;) {
                    size_t i = 0;
                    while (i < r.n && !mf_space((u8)r.p[i]))
                        i++;
                    Str w = str_sub(r, 0, i);
                    in->css_manual |=
                        mf_in(w, "animated font history interact paged speech userstyle");
                    r = str_trim(str_sub(r, i, r.n));
                }
            }
        }
    }
}

/**
 * Collect what the "// META: key=value" lines at the top of a script say.
 * @param f (const MfFile*)
 * @param src (Str)
 * @param in (MfInfo*)
 * @return (void)
 */
static void mf_scan_script(const MfFile* f, Str src, MfInfo* in) {
    while (src.n) {
        size_t i = 0;
        while (i < src.n && src.p[i] != '\n')
            i++;
        Str l = str_sub(src, 0, i);
        src   = str_sub(src, MIN(i + 1, src.n), src.n);
        if (!str_starts(l, S("//")))
            break;
        l = str_trim(str_sub(l, 2, l.n));
        if (!str_starts(l, S("META:")))
            break;
        l            = str_trim(str_sub(l, 5, l.n));
        ptrdiff_t eq = str_find_ch(l, '=');
        if (eq < 0)
            continue;
        Str k = str_sub(l, 0, (size_t)eq), v = str_sub(l, (size_t)eq + 1, l.n);
        if (str_eq(k, S("timeout")))
            in->t.timeout_long |= str_eq(v, S("long"));
        else if (str_eq(k, S("variant")))
            vec_push(&in->variants, arena_str(f->a, v));
        else if (str_eq(k, S("global")))
            in->global = arena_str(f->a, v);
        else if (str_eq(k, S("script")))
            in->t.testdriver |= str_eq(v, S("/resources/testdriver.js"));
    }
}

/**
 * Add a test, once per variant. suffix replaces the last cut bytes of the file name.
 * @param f (const MfFile*)
 * @param in (MfInfo*)
 * @param kind (WptKind)
 * @param suffix (const char*)
 * @param cut (size_t)
 * @return (void)
 */
static void mf_emit(const MfFile* f, MfInfo* in, WptKind kind, const char* suffix, size_t cut) {
    WptTest t = in->t;
    t.kind    = kind;
    Buf b     = {0};
    Str p     = str_c(f->path);
    p.n -= cut;
    buf_putc(&b, '/');
    for (size_t i = 0; i < p.n; i++)
        if (p.p[i] == '%' || p.p[i] == '?' || p.p[i] == '#')
            buf_printf(&b, "%%%02X", p.p[i]);
        else
            buf_putc(&b, p.p[i]);
    buf_puts(&b, str_c(suffix));
    size_t base = b.n;
    if (kind == WPT_REFTEST || kind == WPT_PRINT_REFTEST) {
        t.nrefs = (int)in->refs.n;
        t.refs  = arena_array(f->a, WptRef, in->refs.n + 1);
        if (in->refs.n)
            memcpy(t.refs, in->refs.p, in->refs.n * sizeof *t.refs);
        t.nfuzzy = (int)in->fuzzy.n;
        t.fuzzy  = arena_array(f->a, WptFuzzy, in->fuzzy.n + 1);
        if (in->fuzzy.n)
            memcpy(t.fuzzy, in->fuzzy.p, in->fuzzy.n * sizeof *t.fuzzy);
    }
    for (size_t i = 0; i < MAX(in->variants.n, 1); i++) {
        b.n = base;
        if (in->variants.n)
            buf_puts(&b, in->variants.p[i]);
        t.url     = arena_str(f->a, buf_str(&b)).p;
        WptTest v = t;
        v.https |= strstr(t.url, "wpt_flags=https") != NULL;
        v.h2 |= strstr(t.url, "wpt_flags=h2") || strstr(t.url, "wpt_flags=websocket-h3");
        vec_push(f->out, v);
    }
    buf_free(&b);
}

/**
 * Add one test for each scope that a .any.js file names.
 * @param f (const MfFile*)
 * @param in (MfInfo*)
 * @return (void)
 */
static void mf_any(const MfFile* f, MfInfo* in) {
    static const struct {
        const char *scope, *suffix;
        bool classic;
    } g[] = {{"window", ".any.html", false},
             {"window-module", ".any.window-module.html", false},
             {"dedicatedworker", ".any.worker.html", true},
             {"dedicatedworker-module", ".any.worker-module.html", false},
             {"sharedworker", ".any.sharedworker.html", true},
             {"sharedworker-module", ".any.sharedworker-module.html", false},
             {"serviceworker", ".any.serviceworker.html", true},
             {"serviceworker-module", ".any.serviceworker-module.html", false}};

    Str list    = in->global.n ? in->global : S("window,dedicatedworker");
    Buf spaced  = {0};
    bool secure = in->t.https;
    for (size_t i = 0; i < list.n; i++)
        if (list.p[i] == ',')
            buf_putc(&spaced, ' ');
        else if (!mf_space((u8)list.p[i]))
            buf_putc(&spaced, list.p[i]);
    const char* words = mf_z(&spaced);
    bool worker       = mf_in(S("worker"), words);
    size_t cut = 7, dot = strlen(f->path);
    for (size_t i = dot; i-- > f->dir.n;)
        if (!strncmp(f->path + i, ".any.", 5)) {
            cut = dot - i;
            break;
        }
    for (size_t i = 0; i < ARRAY_LEN(g); i++)
        if (mf_in(str_c(g[i].scope), words) || (worker && g[i].classic)) {
            in->t.https = secure || i >= 6;
            mf_emit(f, in, WPT_TESTHARNESS, g[i].suffix, cut);
        }
    buf_free(&spaced);
}

/**
 * Add the tests of a file and return its kind.
 * @param f (MfFile*)
 * @param full (const char*)
 * @param in (MfInfo*)
 * @return (WptKind)
 */
static WptKind mf_classify(MfFile* f, const char* full, MfInfo* in) {
    Str n = f->name, d = f->dir, stem = n;
    bool js = str_eq(f->ext, S("js"));
    if (!d.n || n.p[0] == '.' || str_starts(n, S("MANIFEST")) || str_eq(n, S("META.yml")) ||
        mf_in(f->ext, "headers ini md py"))
        return WPT_SUPPORT;
    if (str_starts(d, S("common/")) || str_starts(d, S("conformance-checkers/")) ||
        str_starts(d, S("css/CSS2/archive/")) || str_starts(d, S("css/common/")) ||
        mf_part(d, '/', "resources") || mf_part(d, '/', "support") || mf_part(d, '/', "tools") ||
        str_starts(n, S("stub-")))
        return WPT_SUPPORT;
    ptrdiff_t dot = str_find_ch(n, '.');
    Str flags     = S("");
    if (dot >= 0) {
        stem  = str_sub(n, 0, (size_t)dot);
        flags = str_sub(n, (size_t)dot + 1, n.n - MIN(n.n - (size_t)dot - 1, f->ext.n + 1));
    }
    for (size_t i = stem.n; i-- > 0;)
        if (stem.p[i] == '-') {
            f->type = str_sub(stem, i + 1, stem.n);
            break;
        }
    f->markup = mf_in(f->ext, "html htm xht xhtml svg xml");
    if (!f->markup && !js)
        return str_eq(f->type, S("manual")) ? WPT_MANUAL : WPT_SUPPORT;
    in->t.https     = mf_part(flags, '.', "https");
    in->t.h2        = mf_part(flags, '.', "h2");
    in->t.tentative = mf_part(flags, '.', "tentative") || mf_part(d, '/', "tentative");
    bool any = js && mf_part(flags, '.', "any"), win = js && mf_part(flags, '.', "window"),
         wrk = js && mf_part(flags, '.', "worker");
    if (js && !any && !win && !wrk)
        return WPT_SUPPORT;
    Buf b = {0};
    if (!file_read(full, &b)) {
        buf_free(&b);
        return WPT_SUPPORT;
    }
    if (b.n >= 2 && ((u8)b.p[0] ^ (u8)b.p[1]) == 1 && (u8)b.p[0] >= 0xFE) {
        size_t k = b.n / 2 - 1;
        u16* u   = xmalloc(k * 2 + 2);
        bool be  = (u8)b.p[0] == 0xFE;
        Buf o    = {0};
        for (size_t i = 0; i < k; i++) {
            u8 x = (u8)b.p[2 + 2 * i], y = (u8)b.p[3 + 2 * i];
            u[i] = (u16)(be ? x << 8 | y : y << 8 | x);
        }
        utf16_to_utf8(u, k, &o);
        free(u);
        buf_free(&b);
        b = o;
    }
    if (js)
        mf_scan_script(f, buf_str(&b), in);
    else
        mf_scan_markup(f, buf_str(&b), in);
    buf_free(&b);
    WptKind k;
    const char* suffix = "";
    size_t cut         = 0;
    if (str_eq(f->type, S("manual")))
        k = WPT_MANUAL;
    else if (any) {
        mf_any(f, in);
        return WPT_TESTHARNESS;
    } else if (win || wrk) {
        k             = WPT_TESTHARNESS;
        suffix        = win ? ".window.html" : ".worker.html";
        const char* m = win ? ".window." : ".worker.";
        size_t len    = strlen(f->path);
        for (size_t i = len; i-- > d.n;)
            if (!strncmp(f->path + i, m, 8)) {
                cut = len - i;
                break;
            }
    } else if (str_eq(f->type, S("visual")))
        k = WPT_VISUAL;
    else if (str_eq(f->type, S("crash")) || mf_part(d, '/', "crashtests"))
        k = WPT_CRASHTEST;
    else if (str_eq(f->type, S("print")) || mf_part(d, '/', "print")) {
        if (!in->refs.n)
            return WPT_SUPPORT;
        k = WPT_PRINT_REFTEST;
    } else if (in->harness)
        k = WPT_TESTHARNESS;
    else if (in->refs.n)
        k = WPT_REFTEST;
    else if (in->css_manual)
        k = WPT_MANUAL;
    else
        return WPT_SUPPORT;
    mf_emit(f, in, k, suffix, cut);
    return k;
}

typedef struct MfJob {
    const char* root;
    char** paths;
    size_t n;
    atomic_size_t next;
} MfJob;

typedef struct MfWorker {
    MfJob* job;
    Arena* a;
    MfList out;
    pthread_t t;
    bool started;
} MfWorker;

/**
 * Collect the files below a directory.
 * @param root (const char*)
 * @param rel (Buf*)
 * @param depth (int)
 * @param j (MfJob*)
 * @param cap (size_t*)
 * @return (void)
 */
static void mf_walk(const char* root, Buf* rel, int depth, MfJob* j, size_t* cap) {
    char full[PATH_MAX];
    size_t base = rel->n;
    if (depth > 40 || snprintf(full, sizeof full, "%s/%s", root, mf_z(rel)) >= (int)sizeof full)
        return;
    DIR* d = opendir(full);
    if (!d)
        return;
    for (struct dirent* e; (e = readdir(d));) {
        if (e->d_name[0] == '.')
            continue;
        rel->n = base;
        buf_puts(rel, str_c(e->d_name));
        int type = e->d_type;
        if (type == DT_UNKNOWN) {
            struct stat st;
            if (snprintf(full, sizeof full, "%s/%s", root, mf_z(rel)) >= (int)sizeof full ||
                lstat(full, &st))
                continue;
            type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_LNK;
        }
        if (type == DT_DIR) {
            buf_putc(rel, '/');
            mf_walk(root, rel, depth + 1, j, cap);
        } else if (type == DT_REG) {
            if (j->n == *cap) {
                *cap     = *cap * 2 + 256;
                j->paths = xrealloc(j->paths, *cap * sizeof *j->paths);
            }
            j->paths[j->n++] = str_dupz(buf_str(rel));
        }
    }
    rel->n = base;
    closedir(d);
}

/**
 * Thread that classifies files until none is left.
 * @param ud (void*)
 * @return (void*)
 */
static void* mf_run(void* ud) {
    MfWorker* w = ud;
    MfJob* j    = w->job;
    char full[PATH_MAX];
    for (size_t i; (i = atomic_fetch_add(&j->next, 1)) < j->n;) {
        Str p    = arena_str(w->a, str_c(j->paths[i]));
        size_t s = p.n;
        while (s && p.p[s - 1] != '/')
            s--;
        MfFile f  = {.a    = w->a,
                     .path = p.p,
                     .dir  = str_sub(p, 0, s),
                     .name = str_sub(p, s, p.n),
                     .ext  = S(""),
                     .type = S(""),
                     .out  = &w->out};
        MfInfo in = {.t.path = p.p, .global = S("")};
        for (size_t k = f.name.n; k-- > 0;)
            if (f.name.p[k] == '.') {
                f.ext = str_sub(f.name, k + 1, f.name.n);
                break;
            }
        if (snprintf(full, sizeof full, "%s/%s", j->root, p.p) < (int)sizeof full)
            mf_classify(&f, full, &in);
        vec_free(&in.variants);
        vec_free(&in.refs);
        vec_free(&in.fuzzy);
    }
    return NULL;
}

/**
 * Order tests by URL, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int mf_cmp(const void* a, const void* b) {
    const WptTest *x = a, *y = b;
    int c = strcmp(x->path, y->path);
    return c ? c : strcmp(x->url, y->url);
}

/**
 * List the tests under a path prefix. false: there is no such path. Free with wpt_manifest_free.
 * @param root (const char*)
 * @param prefix (const char*)
 * @param out (WptManifest*)
 * @return (bool)
 */
static inline bool wpt_manifest_scan(const char* root, const char* prefix, WptManifest* out) {
    struct stat st;
    char full[PATH_MAX];
    Buf rel    = {0};
    MfJob j    = {.root = root};
    size_t cap = 0;
    MfWorker w[4];
    memset(out, 0, sizeof *out);
    memset(w, 0, sizeof w);
    while (*prefix == '/')
        prefix++;
    if (stat(root, &st) || !S_ISDIR(st.st_mode) || strstr(prefix, "..") ||
        snprintf(full, sizeof full, "%s/%s", root, prefix) >= (int)sizeof full || stat(full, &st))
        return false;
    buf_puts(&rel, str_c(prefix));
    if (S_ISDIR(st.st_mode)) {
        if (rel.n && rel.p[rel.n - 1] != '/')
            buf_putc(&rel, '/');
        mf_walk(root, &rel, 0, &j, &cap);
    } else {
        j.paths        = xmalloc(sizeof *j.paths);
        j.paths[j.n++] = str_dupz(buf_str(&rel));
    }
    buf_free(&rel);
    out->files = j.n;
    for (int i = 0; i < 4; i++) {
        w[i].job = &j;
        w[i].a   = &out->arenas[i];
    }
    for (int i = 1; i < 4; i++)
        w[i].started = !pthread_create(&w[i].t, NULL, mf_run, &w[i]);
    mf_run(&w[0]);
    for (int i = 0; i < 4; i++) {
        if (w[i].started)
            pthread_join(w[i].t, NULL);
        out->n += w[i].out.n;
    }
    out->v   = xmalloc((out->n + 1) * sizeof *out->v);
    size_t n = 0;
    for (int i = 0; i < 4; i++) {
        if (w[i].out.n)
            memcpy(out->v + n, w[i].out.p, w[i].out.n * sizeof *out->v);
        n += w[i].out.n;
        vec_free(&w[i].out);
    }
    for (size_t i = 0; i < j.n; i++)
        free(j.paths[i]);
    free(j.paths);
    qsort(out->v, out->n, sizeof *out->v, mf_cmp);
    return true;
}

/**
 * Free a manifest and every string in it.
 * @param m (WptManifest*)
 * @return (void)
 */
static inline void wpt_manifest_free(WptManifest* m) {
    free(m->v);
    for (int i = 0; i < 4; i++)
        arena_free(&m->arenas[i]);
    memset(m, 0, sizeof *m);
}
#endif
