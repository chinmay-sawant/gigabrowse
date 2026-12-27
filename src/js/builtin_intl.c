#include "builtin_intl.h"
#include <stdarg.h>

/**
 * Look up a key hash in one table of the locale data; false when it has no entry.
 * @param t (const IntlTab*)
 * @param h (u32)
 * @param out (Str*)
 * @return (bool)
 */
static bool ent_find(const IntlTab* t, u32 h, Str* out) {
    int lo = t->at, hi = t->at + t->n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (intl_ent[m][0] < h)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo == t->at + t->n || intl_ent[lo][0] != h)
        return false;
    *out = str_c(intl_pool + intl_ent[lo][1]);
    return true;
}

/**
 * Format a key and look it up in table `tab` and its parents; "" when absent.
 * @param tab (int)
 * @param fmt (const char*)
 * @param ap (va_list)
 * @return (Str)
 */
static Str find_key(int tab, const char* fmt, va_list ap) {
    char k[128];
    int n = vsnprintf(k, sizeof k, fmt, ap);
    if (n < 0 || n >= (int)sizeof k)
        return S("");
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++)
        h = (h ^ (u8)k[i]) * 16777619u;
    Str r = S("");
    for (; tab >= 0; tab = intl_tabs[tab].parent)
        if (ent_find(&intl_tabs[tab], h, &r))
            break;
    return r;
}

/**
 * Locale data under a printf-style key, inherited from parent locales; "" when absent.
 * @param tab (int)
 * @param fmt (const char*)
 * @return (Str)
 */
Str idata(int tab, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    Str r = find_key(tab, fmt, ap);
    va_end(ap);
    return r;
}

/**
 * Supplemental (locale-independent) data under a printf-style key; "" when absent.
 * @param fmt (const char*)
 * @return (Str)
 */
Str isup(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    Str r = find_key(intl_ntabs - 1, fmt, ap);
    va_end(ap);
    return r;
}

/**
 * Return field i of a value whose fields are separated by U+001F; "" past the end.
 * @param v (Str)
 * @param i (int)
 * @return (Str)
 */
Str ifield(Str v, int i) {
    const char *p = v.p, *e = v.p + v.n;
    for (; i > 0 && p < e; i--) {
        p = memchr(p, 0x1f, (size_t)(e - p));
        if (!p)
            return S("");
        p++;
    }
    if (p >= e)
        return S("");
    const char* q = memchr(p, 0x1f, (size_t)(e - p));
    return str_n(p, (size_t)((q ? q : e) - p));
}

/**
 * Count the U+001F separated fields of v; 0 for an empty string.
 * @param v (Str)
 * @return (int)
 */
int ifields(Str v) {
    int n = v.n > 0;
    for (size_t i = 0; i < v.n; i++)
        n += v.p[i] == 0x1f;
    return n;
}

/**
 * Whether s holds only ASCII letters.
 * @param s (Str)
 * @return (bool)
 */
static bool all_alpha(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]))
            return false;
    return true;
}

/**
 * Whether s holds only ASCII digits.
 * @param s (Str)
 * @return (bool)
 */
static bool all_digit(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_digit(s.p[i]))
            return false;
    return true;
}

/**
 * Whether s holds only ASCII letters and digits.
 * @param s (Str)
 * @return (bool)
 */
static bool all_alnum(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]))
            return false;
    return true;
}

/**
 * Whether s is a unicode_language_subtag (2, 3 or 5 to 8 letters).
 * @param s (Str)
 * @return (bool)
 */
static bool is_lang(Str s) { return s.n >= 2 && s.n <= 8 && s.n != 4 && all_alpha(s); }

/**
 * Whether s is a unicode_script_subtag (4 letters).
 * @param s (Str)
 * @return (bool)
 */
static bool is_script(Str s) { return s.n == 4 && all_alpha(s); }

/**
 * Whether s is a unicode_region_subtag (2 letters or 3 digits).
 * @param s (Str)
 * @return (bool)
 */
static bool is_region(Str s) { return (s.n == 2 && all_alpha(s)) || (s.n == 3 && all_digit(s)); }

/**
 * Whether s is a unicode_variant_subtag.
 * @param s (Str)
 * @return (bool)
 */
static bool is_variant(Str s) {
    return all_alnum(s) && ((s.n >= 5 && s.n <= 8) || (s.n == 4 && ch_digit(s.p[0])));
}

/**
 * Whether s is one subtag of a keyword's type: 3 to 8 letters and digits.
 * @param s (Str)
 * @return (bool)
 */
static bool is_type_part(Str s) { return s.n >= 3 && s.n <= 8 && all_alnum(s); }

/**
 * Whether s matches the `type` production: type subtags joined by hyphens.
 * @param s (Str)
 * @return (bool)
 */
bool ltag_is_type(Str s) {
    for (size_t i = 0;;) {
        size_t j = i;
        while (j < s.n && s.p[j] != '-')
            j++;
        if (!is_type_part(str_sub(s, i, j)))
            return false;
        if (j >= s.n)
            return true;
        i = j + 1;
    }
}

/**
 * Copy s into the arena in ASCII lower case.
 * @param a (Arena*)
 * @param s (Str)
 * @return (Str)
 */
static Str lower(Arena* a, Str s) {
    Str r = arena_str(a, s);
    for (size_t i = 0; i < r.n; i++)
        ((char*)r.p)[i] = (char)ch_lower(r.p[i]);
    return r;
}

/**
 * Copy s into the arena in ASCII upper case.
 * @param a (Arena*)
 * @param s (Str)
 * @return (Str)
 */
static Str upper(Arena* a, Str s) {
    Str r = arena_str(a, s);
    for (size_t i = 0; i < r.n; i++)
        if (r.p[i] >= 'a' && r.p[i] <= 'z')
            ((char*)r.p)[i] -= 32;
    return r;
}

/**
 * Copy s into the arena with the first letter in upper and the others in lower case.
 * @param a (Arena*)
 * @param s (Str)
 * @return (Str)
 */
static Str title(Arena* a, Str s) {
    Str r = lower(a, s);
    if (r.n)
        ((char*)r.p)[0] = upper(a, str_sub(s, 0, 1)).p[0];
    return r;
}

typedef struct Toks {
    Str* t;
    int n, i;
} Toks;

/**
 * Return the current subtag, or "" at the end.
 * @param t (const Toks*)
 * @return (Str)
 */
static inline Str peek(const Toks* t) { return t->i < t->n ? t->t[t->i] : S(""); }

/**
 * Parse a unicode_language_id, already in lower case, starting at the current token.
 * @param k (Toks*)
 * @param t (LTag*)
 * @return (bool)
 */
static bool parse_langid(Toks* k, LTag* t) {
    if (!is_lang(peek(k)))
        return false;
    t->lang = k->t[k->i++];
    if (is_script(peek(k)))
        t->script = title(t->a, k->t[k->i++]);
    if (is_region(peek(k)))
        t->region = upper(t->a, k->t[k->i++]);
    t->var = arena_array(t->a, Str, k->n - k->i + 2);
    while (is_variant(peek(k))) {
        for (int i = 0; i < t->nvar; i++)
            if (str_eq(t->var[i], peek(k)))
                return false;
        t->var[t->nvar++] = k->t[k->i++];
    }
    return true;
}

/**
 * Consume the subtags `more` accepts and return them as one slice with their hyphens.
 * @param a (Arena*)
 * @param k (Toks*)
 * @param more (bool (*)(Str))
 * @return (Str)
 */
static Str join_types(Arena* a, Toks* k, bool (*more)(Str)) {
    int from = k->i;
    while (k->i < k->n && more(k->t[k->i]))
        k->i++;
    if (k->i == from)
        return S("");
    const char *p = k->t[from].p, *e = k->t[k->i - 1].p + k->t[k->i - 1].n;
    return str_n(p, (size_t)(e - p));
}

/**
 * Whether s may be a subtag of an extension other than -t- and -u-.
 * @param s (Str)
 * @return (bool)
 */
static bool is_other(Str s) { return s.n >= 2 && s.n <= 8 && all_alnum(s); }

/**
 * Whether s may be a subtag of a private use sequence.
 * @param s (Str)
 * @return (bool)
 */
static bool is_priv(Str s) { return s.n >= 1 && s.n <= 8 && all_alnum(s); }

/**
 * Whether s is a key of the -u- extension.
 * @param s (Str)
 * @return (bool)
 */
static bool is_ukey(Str s) { return s.n == 2 && all_alnum(s) && ch_alpha(s.p[1]); }

/**
 * Whether s is a key of the -t- extension.
 * @param s (Str)
 * @return (bool)
 */
static bool is_tkey(Str s) { return s.n == 2 && ch_alpha(s.p[0]) && ch_digit(s.p[1]); }

/**
 * Append a key with its value unless the key is there already.
 * @param l (LKey*)
 * @param n (int*)
 * @param e (LKey)
 * @return (void)
 */
static void add_key(LKey* l, int* n, LKey e) {
    for (int i = 0; i < *n; i++)
        if (str_eq(l[i].k, e.k))
            return;
    l[(*n)++] = e;
}

/**
 * Parse what follows the singleton u: attributes and keywords; false when there is nothing.
 * @param k (Toks*)
 * @param t (LTag*)
 * @return (bool)
 */
static bool parse_unicode_ext(Toks* k, LTag* t) {
    int at   = k->i;
    t->has_u = true;
    while (is_type_part(peek(k)))
        t->attr[t->nattr++] = k->t[k->i++];
    while (is_ukey(peek(k))) {
        LKey e = {k->t[k->i++], S("")};
        e.v    = join_types(t->a, k, is_type_part);
        add_key(t->kw, &t->nkw, e);
    }
    return k->i != at;
}

/**
 * Parse what follows the singleton t: a language tag and fields; false when malformed.
 * @param k (Toks*)
 * @param t (LTag*)
 * @return (bool)
 */
static bool parse_transform_ext(Toks* k, LTag* t) {
    int at   = k->i;
    t->has_t = true;
    if (is_lang(peek(k))) {
        LTag l = {.a      = t->a,
                  .lang   = S(""),
                  .script = S(""),
                  .region = S(""),
                  .tlang  = S(""),
                  .priv   = S("")};
        if (!parse_langid(k, &l))
            return false;
        ltag_canon(&l);
        t->tlang = lower(t->a, ltag_base(&l));
    }
    while (is_tkey(peek(k))) {
        LKey e = {k->t[k->i++], S("")};
        e.v    = join_types(t->a, k, is_type_part);
        if (!e.v.n)
            return false;
        add_key(t->tf, &t->ntf, e);
    }
    return k->i != at;
}

/**
 * Parse a unicode_bcp47_locale_id into t, allocating in the arena; false when malformed.
 * @param a (Arena*)
 * @param src (Str)
 * @param t (LTag*)
 * @return (bool)
 */
bool ltag_parse(Arena* a, Str src, LTag* t) {
    *t = (LTag){
        .a = a, .lang = S(""), .script = S(""), .region = S(""), .tlang = S(""), .priv = S("")};
    if (!src.n || src.n > 4096)
        return false;
    Str s   = lower(a, src);
    int cap = 1;
    for (size_t i = 0; i < s.n; i++)
        cap += s.p[i] == '-';
    Toks k = {arena_array(a, Str, cap), 0, 0};
    for (size_t i = 0, j = 0; j <= s.n; j++)
        if (j == s.n || s.p[j] == '-') {
            k.t[k.n++] = str_sub(s, i, j);
            i          = j + 1;
        }
    if (!parse_langid(&k, t))
        return false;
    t->attr  = arena_array(a, Str, cap);
    t->ext   = arena_array(a, Str, cap);
    t->kw    = arena_array(a, LKey, cap + 12);
    t->tf    = arena_array(a, LKey, cap);
    u64 seen = 0;
    while (k.i < k.n) {
        Str x = k.t[k.i++];
        if (x.n != 1 || !all_alnum(x))
            return false;
        u64 bit = 1ull << (ch_digit(x.p[0]) ? x.p[0] - '0' : x.p[0] - 'a' + 10);
        if (seen & bit)
            return false;
        seen |= bit;
        if (x.p[0] == 'x') {
            t->priv = join_types(a, &k, is_priv);
            return t->priv.n && k.i == k.n;
        }
        if (x.p[0] == 'u' || x.p[0] == 't') {
            if (!(x.p[0] == 'u' ? parse_unicode_ext(&k, t) : parse_transform_ext(&k, t)))
                return false;
            continue;
        }
        Str v = join_types(a, &k, is_other);
        if (!v.n)
            return false;
        t->ext[t->next++] = str_n(x.p, (size_t)(v.p + v.n - x.p));
    }
    return true;
}

/**
 * Compare two Str for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_str(const void* a, const void* b) { return str_cmp(*(const Str*)a, *(const Str*)b); }

/**
 * Compare two LKey by their keys, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_key(const void* a, const void* b) {
    return str_cmp(((const LKey*)a)->k, ((const LKey*)b)->k);
}

/**
 * Remove variant i of a tag.
 * @param t (LTag*)
 * @param i (int)
 * @return (void)
 */
static void del_variant(LTag* t, int i) {
    memmove(t->var + i, t->var + i + 1, (size_t)(t->nvar - i - 1) * sizeof *t->var);
    t->nvar--;
}

/**
 * Apply the replacement of a language alias, which fills in only what the tag does not say.
 * @param t (LTag*)
 * @param rep (Str)
 * @return (void)
 */
static void apply_lang(LTag* t, Str rep) {
    LTag r = {0};
    if (!ltag_parse(t->a, rep, &r))
        return;
    if (!str_eq(r.lang, S("und")))
        t->lang = r.lang;
    if (!t->script.n)
        t->script = r.script;
    if (!t->region.n)
        t->region = r.region;
    for (int i = 0; i < r.nvar; i++) {
        bool dup = false;
        for (int j = 0; j < t->nvar; j++)
            dup |= str_eq(t->var[j], r.var[i]);
        if (!dup)
            t->var[t->nvar++] = r.var[i];
    }
}

/**
 * Replace the first deprecated subtag of a tag by CLDR's alias; false when none is left.
 * @param t (LTag*)
 * @return (bool)
 */
static bool alias_step(LTag* t) {
    Str r;
    for (int i = 0; i < t->nvar; i++)
        for (int j = i + 1; j < t->nvar; j++) {
            r = isup("al/und-" STR_FMT "-" STR_FMT, STR_ARG(t->var[i]), STR_ARG(t->var[j]));
            if (r.n) {
                del_variant(t, j);
                del_variant(t, i);
                apply_lang(t, r);
                return true;
            }
        }
    for (int i = 0; i < t->nvar; i++) {
        r = isup("al/" STR_FMT "-" STR_FMT, STR_ARG(t->lang), STR_ARG(t->var[i]));
        if (!r.n)
            r = isup("al/und-" STR_FMT, STR_ARG(t->var[i]));
        if (r.n) {
            del_variant(t, i);
            apply_lang(t, r);
            return true;
        }
        r = isup("av/" STR_FMT, STR_ARG(t->var[i]));
        if (r.n && !str_eq(r, t->var[i])) {
            t->var[i] = r;
            for (int j = 0; j < t->nvar; j++)
                if (j != i && str_eq(t->var[j], r)) {
                    del_variant(t, i);
                    break;
                }
            return true;
        }
    }
    if (t->region.n) {
        r = isup("al/" STR_FMT "-" STR_FMT, STR_ARG(t->lang), STR_ARG(lower(t->a, t->region)));
        if (r.n) {
            t->region = S("");
            apply_lang(t, r);
            return true;
        }
    }
    r = isup("al/" STR_FMT, STR_ARG(t->lang));
    if (r.n && !str_eq(r, t->lang)) {
        apply_lang(t, r);
        return true;
    }
    if (t->script.n && (r = isup("as/" STR_FMT, STR_ARG(lower(t->a, t->script)))).n) {
        t->script = r;
        return true;
    }
    if (t->region.n && (r = isup("at/" STR_FMT, STR_ARG(lower(t->a, t->region)))).n) {
        ptrdiff_t sp = str_find_ch(r, ' ');
        if (sp < 0) {
            t->region = r;
            return true;
        }
        LTag m    = {.a = t->a, .lang = t->lang, .script = t->script, .region = S("")};
        t->region = str_sub(r, 0, (size_t)sp);
        if (ltag_maximize(&m))
            for (size_t i = 0; i + 1 < r.n; i += 3)
                if (str_eq(str_sub(r, i, i + 2), m.region))
                    t->region = m.region;
        return true;
    }
    return false;
}

/**
 * Canonical form of a keyword's type: lower case, with CLDR's aliases replaced.
 * @param a (Arena*)
 * @param key (const char*)
 * @param v (Str)
 * @return (Str)
 */
Str ltag_canon_type(Arena* a, const char* key, Str v) {
    v = lower(a, v);
    if (!strcmp(key, "rg") || !strcmp(key, "sd")) {
        Str r = isup("ad/" STR_FMT, STR_ARG(v));
        if (r.n)
            return r;
    }
    Str r = isup("bk/%s/" STR_FMT, key, STR_ARG(v));
    return r.n ? r : v;
}

/**
 * Bring a parsed tag to canonical form (UTS 35): aliases replaced, extensions sorted.
 * @param t (LTag*)
 * @return (void)
 */
void ltag_canon(LTag* t) {
    qsort(t->var, (size_t)t->nvar, sizeof *t->var, cmp_str);
    for (int i = 0; i < 20 && alias_step(t); i++)
        qsort(t->var, (size_t)t->nvar, sizeof *t->var, cmp_str);
    qsort(t->attr, (size_t)t->nattr, sizeof *t->attr, cmp_str);
    int n = 0;
    for (int i = 0; i < t->nattr; i++)
        if (!i || !str_eq(t->attr[i], t->attr[n - 1]))
            t->attr[n++] = t->attr[i];
    t->nattr = n;
    qsort(t->kw, (size_t)t->nkw, sizeof *t->kw, cmp_key);
    for (int i = 0; i < t->nkw; i++) {
        char k[3]  = {t->kw[i].k.p[0], t->kw[i].k.p[1], 0};
        t->kw[i].v = ltag_canon_type(t->a, k, t->kw[i].v);
        if (str_eq(t->kw[i].v, S("true")))
            t->kw[i].v = S("");
    }
    qsort(t->tf, (size_t)t->ntf, sizeof *t->tf, cmp_key);
    for (int i = 0; i < t->ntf; i++) {
        char k[5]  = {'t', '/', t->tf[i].k.p[0], t->tf[i].k.p[1], 0};
        t->tf[i].v = ltag_canon_type(t->a, k, t->tf[i].v);
    }
    qsort(t->ext, (size_t)t->next, sizeof *t->ext, cmp_str);
}

/**
 * Move the text of b into the arena and free the buffer.
 * @param a (Arena*)
 * @param b (Buf*)
 * @return (Str)
 */
static Str done(Arena* a, Buf* b) {
    Str r = arena_str(a, buf_str(b));
    buf_free(b);
    return r;
}

/**
 * Append language, script, region and variants.
 * @param t (const LTag*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_base(const LTag* t, Buf* b) {
    buf_puts(b, t->lang);
    if (t->script.n)
        buf_printf(b, "-" STR_FMT, STR_ARG(t->script));
    if (t->region.n)
        buf_printf(b, "-" STR_FMT, STR_ARG(t->region));
    for (int i = 0; i < t->nvar; i++)
        buf_printf(b, "-" STR_FMT, STR_ARG(t->var[i]));
}

/**
 * Return the tag without extensions, in the tag's arena.
 * @param t (const LTag*)
 * @return (Str)
 */
Str ltag_base(const LTag* t) {
    Buf b = {0};
    put_base(t, &b);
    return done(t->a, &b);
}

/**
 * Append the keywords or fields of an extension, leaving out empty types.
 * @param b (Buf*)
 * @param k (const LKey*)
 * @param n (int)
 * @return (void)
 */
static void put_keys(Buf* b, const LKey* k, int n) {
    for (int i = 0; i < n; i++) {
        buf_printf(b, "-" STR_FMT, STR_ARG(k[i].k));
        if (k[i].v.n)
            buf_printf(b, "-" STR_FMT, STR_ARG(k[i].v));
    }
}

/**
 * Return the whole tag with its extensions in canonical order, in the tag's arena.
 * @param t (const LTag*)
 * @return (Str)
 */
Str ltag_str(const LTag* t) {
    Buf b = {0};
    put_base(t, &b);
    bool u = t->has_u && (t->nattr || t->nkw), tt = t->has_t;
    for (int i = 0; i <= t->next; i++) {
        char c = i < t->next ? t->ext[i].p[0] : 'z' + 1;
        if (tt && c > 't') {
            buf_puts(&b, S("-t"));
            if (t->tlang.n)
                buf_printf(&b, "-" STR_FMT, STR_ARG(t->tlang));
            put_keys(&b, t->tf, t->ntf);
            tt = false;
        }
        if (u && c > 'u') {
            buf_puts(&b, S("-u"));
            for (int j = 0; j < t->nattr; j++)
                buf_printf(&b, "-" STR_FMT, STR_ARG(t->attr[j]));
            put_keys(&b, t->kw, t->nkw);
            u = false;
        }
        if (i < t->next)
            buf_printf(&b, "-" STR_FMT, STR_ARG(t->ext[i]));
    }
    if (t->priv.n)
        buf_printf(&b, "-x-" STR_FMT, STR_ARG(t->priv));
    return done(t->a, &b);
}

/**
 * Type of a -u- keyword, "" when absent or "true"; *present tells the two apart.
 * @param t (const LTag*)
 * @param key (const char*)
 * @param present (bool*)
 * @return (Str)
 */
Str ltag_kw(const LTag* t, const char* key, bool* present) {
    if (present)
        *present = false;
    for (int i = 0; i < t->nkw; i++)
        if (str_eq(t->kw[i].k, str_c(key))) {
            if (present)
                *present = true;
            return t->kw[i].v;
        }
    return S("");
}

/**
 * Set or replace a -u- keyword; t->kw must have room for one more.
 * @param t (LTag*)
 * @param key (const char*)
 * @param v (Str)
 * @return (void)
 */
void ltag_set_kw(LTag* t, const char* key, Str v) {
    if (str_eq(v, S("true")))
        v = S("");
    t->has_u = true;
    for (int i = 0; i < t->nkw; i++)
        if (str_eq(t->kw[i].k, str_c(key))) {
            t->kw[i].v = v;
            return;
        }
    t->kw[t->nkw++] = (LKey){str_c(key), v};
    qsort(t->kw, (size_t)t->nkw, sizeof *t->kw, cmp_key);
}

/**
 * Look up likely subtags for a combination of subtags, of which s and r may be empty.
 * @param l (Str)
 * @param s (Str)
 * @param r (Str)
 * @return (Str)
 */
static Str likely(Str l, Str s, Str r) {
    char k[40];
    int n = snprintf(k, sizeof k, STR_FMT "%s" STR_FMT "%s" STR_FMT, STR_ARG(l), s.n ? "-" : "",
                     STR_ARG(s), r.n ? "-" : "", STR_ARG(r));
    for (int i = 0; i < n; i++)
        k[i] = (char)ch_lower(k[i]);
    return isup("lk/%s", k);
}

/**
 * Implement Add Likely Subtags in place; false when nothing is known about the tag.
 * @param t (LTag*)
 * @return (bool)
 */
bool ltag_maximize(LTag* t) {
    if (t->lang.n && t->script.n && t->region.n && !str_eq(t->lang, S("und")))
        return true;
    Str none = S(""), m = likely(t->lang, t->script, t->region);
    if (!m.n && t->script.n)
        m = likely(t->lang, t->script, none);
    if (!m.n && t->region.n)
        m = likely(t->lang, none, t->region);
    if (!m.n)
        m = likely(t->lang, none, none);
    if (!m.n)
        return false;
    LTag r;
    if (!ltag_parse(t->a, m, &r))
        return false;
    if (str_eq(t->lang, S("und")))
        t->lang = r.lang;
    if (!t->script.n)
        t->script = r.script;
    if (!t->region.n)
        t->region = r.region;
    return true;
}

/**
 * Implement Remove Likely Subtags in place.
 * @param t (LTag*)
 * @return (void)
 */
void ltag_minimize(LTag* t) {
    if (!ltag_maximize(t))
        return;
    for (int i = 0; i < 3; i++) {
        LTag m = {.a      = t->a,
                  .lang   = t->lang,
                  .script = i == 2 ? t->script : S(""),
                  .region = i == 1 ? t->region : S("")};
        Str s = m.script, r = m.region;
        if (ltag_maximize(&m) && str_eq(m.lang, t->lang) && str_eq(m.script, t->script) &&
            str_eq(m.region, t->region)) {
            t->script = s;
            t->region = r;
            return;
        }
    }
}

/**
 * Compare a Str with the name of an IntlName, for bsearch.
 * @param k (const void*)
 * @param e (const void*)
 * @return (int)
 */
static int cmp_name(const void* k, const void* e) {
    return str_cmp(*(const Str*)k, str_c(((const IntlName*)e)->name));
}

/**
 * Find the data table of the longest known prefix of a tag, and its name; -1 if none.
 * @param base (Str)
 * @param name (Str*)
 * @return (int)
 */
int intl_find_name(Str base, Str* name) {
    for (;;) {
        const IntlName* e =
            bsearch(&base, intl_names, (size_t)intl_nnames, sizeof *intl_names, cmp_name);
        if (e) {
            if (name)
                *name = str_c(e->name);
            return e->tab;
        }
        size_t i = base.n;
        while (i > 0 && base.p[i - 1] != '-')
            i--;
        if (!i)
            return -1;
        base.n = i - 1;
    }
}

/**
 * Data table of the longest known prefix of a tag, or -1.
 * @param base (Str)
 * @return (int)
 */
int intl_find_locale(Str base) { return intl_find_name(base, NULL); }

/**
 * Allocate the zeroed data of an Intl object, which starts with an IntlBase.
 * @param size (size_t)
 * @return (void*)
 */
void* intl_alloc(size_t size) { return xcalloc(1, size); }

/**
 * Free the data of an Intl object with its arena; NULL is allowed.
 * @param data (void*)
 * @return (void)
 */
void intl_free(void* data) {
    if (data) {
        Arena a = ((IntlBase*)data)->a;
        arena_free(&a);
        free(data);
    }
}

/**
 * Finalizer of Intl objects.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void intl_finalize(JSRuntime* rt, JSObject* o) { intl_free(((JSBoxObj*)o)->data); }

/**
 * Tracer of Intl objects: mark the bound function and the second slot.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void intl_trace(JSTracer* t, JSObject* o) {
    gc_mark_value(t, ((JSBoxObj*)o)->v);
    gc_mark_value(t, ((JSBoxObj*)o)->v2);
}

/**
 * Create the Intl object of kind k that takes over data.
 * @param cx (JSContext*)
 * @param k (IntlKind)
 * @param proto (JSValue)
 * @param data (void*)
 * @return (JSValue)
 */
JSValue intl_wrap(JSContext* cx, IntlKind k, JSValue proto, void* data) {
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_INTL, sizeof(JSBoxObj), proto);
    b->kind     = (u32)k;
    b->data     = data;
    b->v = b->v2 = JS_UNDEFINED;
    return vcell(b);
}

/**
 * Data of an Intl object of kind k, or NULL for any other value.
 * @param v (JSValue)
 * @param k (IntlKind)
 * @return (void*)
 */
void* intl_data(JSValue v, IntlKind k) {
    return v_class(v, C_INTL) && as_box(v)->kind == (u32)k ? as_box(v)->data : NULL;
}

/**
 * Data of `this` when it is of kind k, else NULL with a TypeError pending.
 * @param c (JSCall*)
 * @param k (IntlKind)
 * @param method (const char*)
 * @return (void*)
 */
void* intl_this(JSCall* c, IntlKind k, const char* method) {
    void* d = intl_data(c->this_val, k);
    if (!d)
        jb_incompatible(c->cx, method, c->this_val);
    return d;
}

/**
 * Create a constructor with its prototype as a property of the Intl object.
 * @param cx (JSContext*)
 * @param ns (JSValue)
 * @param name (const char*)
 * @param fn (JSNative)
 * @param length (int)
 * @param kind (int)
 * @param cs (Intrinsic)
 * @param ps (Intrinsic)
 * @return (JSValue)
 */
JSValue intl_class(JSContext* cx, JSValue ns, const char* name, JSNative fn, int length, int kind,
                   Intrinsic cs, Intrinsic ps) {
    JSValue proto      = js_object(cx),
            f          = js_constructor(cx, str_c(name), fn, length, 0, proto, JS_UNDEFINED);
    as_native(f)->kind = (u8)kind;
    if (cs != I_NONE)
        cx->in[cs] = f;
    if (ps != I_NONE)
        cx->in[ps] = proto;
    js_define(cx, ns, str_c(name), f, JS_WC);
    return f;
}

/**
 * Create a service constructor as intl_class() does, with supportedLocalesOf.
 * @param cx (JSContext*)
 * @param ns (JSValue)
 * @param name (const char*)
 * @param fn (JSNative)
 * @param kind (int)
 * @param cs (Intrinsic)
 * @param ps (Intrinsic)
 * @return (JSValue)
 */
JSValue intl_service(JSContext* cx, JSValue ns, const char* name, JSNative fn, int kind,
                     Intrinsic cs, Intrinsic ps) {
    JSValue f = intl_class(cx, ns, name, fn, 0, kind, cs, ps);
    jb_method(cx, f, "supportedLocalesOf", intl_supported_locales, 1, 0);
    return f;
}

/**
 * Implement ChainDateTimeFormat and ChainNumberFormat for calls without new.
 * @param c (JSCall*)
 * @param ctor (Intrinsic)
 * @param made (JSValue)
 * @return (JSValue)
 */
JSValue intl_chain(JSCall* c, Intrinsic ctor, JSValue made) {
    JSContext* cx = c->cx;
    if (made == JS_EXCEPTION || !js_is_undefined(c->new_target) || !v_obj(c->this_val))
        return made;
    int is = jv_ordinary_has_instance(cx, cx->in[ctor], c->this_val);
    if (is < 0)
        return JS_EXCEPTION;
    if (!is)
        return made;
    return jo_define_or_throw(cx, as_obj(c->this_val), cx->in[I_IntlFallbackSymbol],
                              &PD_DATA(made, 0))
               ? c->this_val
               : JS_EXCEPTION;
}

/**
 * Implement UnwrapDateTimeFormat and UnwrapNumberFormat; NULL with an error pending.
 * @param c (JSCall*)
 * @param k (IntlKind)
 * @param ctor (Intrinsic)
 * @param method (const char*)
 * @param obj (JSValue*)
 * @return (void*)
 */
void* intl_unwrap(JSCall* c, IntlKind k, Intrinsic ctor, const char* method, JSValue* obj) {
    JSContext* cx = c->cx;
    *obj          = c->this_val;
    if (v_obj(*obj) && !intl_data(*obj, k)) {
        int is = jv_ordinary_has_instance(cx, cx->in[ctor], *obj);
        if (is < 0)
            return NULL;
        if (is &&
            (*obj = jo_get(cx, as_obj(*obj), cx->in[I_IntlFallbackSymbol], *obj)) == JS_EXCEPTION)
            return NULL;
    }
    void* d = intl_data(*obj, k);
    if (!d)
        jb_incompatible(cx, method, c->this_val);
    return d;
}

#define NCACHE 8

/**
 * Return a service object made earlier for the same locale and no options, or undefined.
 * @param cx (JSContext*)
 * @param k (IntlKind)
 * @param l (JSValue)
 * @param o (JSValue)
 * @return (JSValue)
 */
JSValue intl_cached(JSContext* cx, IntlKind k, JSValue l, JSValue o) {
    if (!js_is_undefined(o) || (!js_is_undefined(l) && !v_str(l)) ||
        !v_is(cx->in[I_IntlCache], T_VALARRAY))
        return JS_UNDEFINED;
    ValArray* a = (ValArray*)vptr(cx->in[I_IntlCache]);
    for (int i = 0; i < NCACHE; i++)
        if (a->v[3 * i] == js_int((i32)k) &&
            (a->v[3 * i + 1] == l || (v_str(l) && v_str(a->v[3 * i + 1]) &&
                                      jstr_eq(cx->rt, as_str(l), as_str(a->v[3 * i + 1])))))
            return a->v[3 * i + 2];
    return JS_UNDEFINED;
}

/**
 * Remember a service object for intl_cached() if it was made without options.
 * @param cx (JSContext*)
 * @param k (IntlKind)
 * @param l (JSValue)
 * @param o (JSValue)
 * @param made (JSValue)
 * @return (void)
 */
void intl_cache(JSContext* cx, IntlKind k, JSValue l, JSValue o, JSValue made) {
    if (!js_is_undefined(o) || (!js_is_undefined(l) && !v_str(l)))
        return;
    if (!v_is(cx->in[I_IntlCache], T_VALARRAY))
        cx->in[I_IntlCache] = vcell(valarray_new(cx->rt, 3 * NCACHE + 1));
    ValArray* a      = (ValArray*)vptr(cx->in[I_IntlCache]);
    int at           = js_is_int(a->v[3 * NCACHE]) ? js_as_int(a->v[3 * NCACHE]) : 0;
    a->v[3 * at]     = js_int((i32)k);
    a->v[3 * at + 1] = l;
    a->v[3 * at + 2] = made;
    a->v[3 * NCACHE] = js_int((at + 1) % NCACHE);
}

/**
 * Return the function bound to obj that a `format` or `compare` getter hands out.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param fn (JSNative)
 * @param length (int)
 * @return (JSValue)
 */
JSValue intl_bound(JSContext* cx, JSValue obj, JSNative fn, int length) {
    JSBoxObj* b = as_box(obj);
    if (js_is_undefined(b->v))
        b->v = js_closure(cx, S(""), fn, length, 0, &obj, 1);
    return b->v;
}

/**
 * Throw the RangeError for a malformed language tag.
 * @param cx (JSContext*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue bad_tag(JSContext* cx, Str s) {
    return jerr_range(cx, "Incorrect locale information provided: " STR_FMT, STR_ARG(s));
}

/**
 * Convert a string or Intl.Locale to a canonical tag; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param a (Arena*)
 * @param out (Str*)
 * @return (bool)
 */
static bool locale_value(JSContext* cx, JSValue v, Arena* a, Str* out) {
    IntlBase* l = intl_data(v, IK_LOCALE);
    if (l) {
        *out = arena_str(a, l->locale);
        return true;
    }
    if (!v_str(v) && !v_obj(v)) {
        jerr_type(cx, "Incorrect locale information provided");
        return false;
    }
    Str s = js_to_str(cx, v, a);
    if (!s.p)
        return false;
    LTag t;
    if (!ltag_parse(a, s, &t)) {
        bad_tag(cx, s);
        return false;
    }
    ltag_canon(&t);
    *out = ltag_str(&t);
    return true;
}

/**
 * Implement CanonicalizeLocaleList into the arena; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param a (Arena*)
 * @param out (Str**)
 * @param n (int*)
 * @return (bool)
 */
bool intl_locale_list(JSContext* cx, JSValue v, Arena* a, Str** out, int* n) {
    *n   = 0;
    *out = NULL;
    if (js_is_undefined(v))
        return true;
    if (v_str(v) || intl_data(v, IK_LOCALE)) {
        *out = arena_new(a, Str);
        *n   = 1;
        return locale_value(cx, v, a, *out);
    }
    v = js_to_object(cx, v);
    i64 len;
    if (js_is_exception(v) || !jv_length(cx, as_obj(v), &len))
        return false;
    VEC(Str) r = {0};
    bool ok    = true;
    for (i64 i = 0; ok && i < len; i++) {
        PropKey k = i < 0xffffffffll ? KEY_INDEX(i)
                                     : atom_utf8(cx->rt, js_to_str(cx, js_number((f64)i), a));
        int h     = jo_has(cx, as_obj(v), k);
        if (h <= 0) {
            ok = h == 0;
            if (!(i & 0xfff) && !jerr_interrupt(cx))
                ok = false;
            continue;
        }
        JSValue e = jo_get(cx, as_obj(v), k, v);
        Str s;
        if (js_is_exception(e) || !locale_value(cx, e, a, &s)) {
            ok = false;
            break;
        }
        bool dup = false;
        for (size_t j = 0; j < r.n; j++)
            dup |= str_eq(r.p[j], s);
        if (!dup)
            vec_push(&r, s);
    }
    *out = arena_array(a, Str, r.n + 1);
    if (r.n)
        memcpy(*out, r.p, r.n * sizeof(Str));
    *n = (int)r.n;
    vec_free(&r);
    return ok;
}

/**
 * Canonicalize a locales argument into an array, so that user code runs only once.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue intl_canon(JSContext* cx, JSValue v) {
    if (js_is_undefined(v))
        return v;
    Arena a = {0};
    Str* l;
    int n;
    JSValue r = JS_EXCEPTION;
    if (intl_locale_list(cx, v, &a, &l, &n)) {
        r = js_array(cx, NULL, 0);
        for (int i = 0; i < n; i++)
            js_array_push(cx, r, js_string(cx, l[i]));
    }
    arena_free(&a);
    return r;
}

/**
 * Implement ResolveLocale: set b->locale, b->tab and the value of each key.
 * @param cx (JSContext*)
 * @param locales (JSValue)
 * @param b (IntlBase*)
 * @param keys (RKey*)
 * @param nkeys (int)
 * @return (bool)
 */
bool intl_resolve(JSContext* cx, JSValue locales, IntlBase* b, RKey* keys, int nkeys) {
    Arena tmp = {0};
    Str *list, name = cx->rt->acts.locale ? str_c(cx->rt->acts.locale) : S("en-US");
    int n;
    if (!intl_locale_list(cx, locales, &tmp, &list, &n)) {
        arena_free(&tmp);
        return false;
    }
    LTag req = {.a = &tmp}, out = {.a = &tmp};
    b->tab = -1;
    for (int i = 0; i < n && b->tab < 0; i++) {
        LTag t;
        if (!ltag_parse(&tmp, list[i], &t))
            continue;
        b->tab = intl_find_name(ltag_base(&t), &name);
        if (b->tab >= 0)
            req = t;
    }
    if (b->tab < 0)
        b->tab = intl_find_name(name, &name);
    ltag_parse(&tmp, name, &out);
    for (int i = 0; i < nkeys; i++) {
        RKey* k = &keys[i];
        bool present;
        Str v = ltag_kw(&req, k->k, &present);
        if (present && !v.n)
            v = S("true");
        if (present && k->ok(b->tab, v)) {
            k->val = arena_str(&b->a, v);
            ltag_set_kw(&out, k->k, v);
        }
        if (k->opt.p && k->ok(b->tab, k->opt) && !(k->val.p && str_eq(k->val, k->opt))) {
            k->val = arena_str(&b->a, k->opt);
            for (int j = 0; j < out.nkw; j++)
                if (str_eq(out.kw[j].k, str_c(k->k))) {
                    memmove(out.kw + j, out.kw + j + 1, (size_t)(out.nkw - j - 1) * sizeof *out.kw);
                    out.nkw--;
                    break;
                }
        }
    }
    b->locale = arena_str(&b->a, ltag_str(&out));
    arena_free(&tmp);
    return true;
}

/**
 * Implement supportedLocalesOf of every service.
 * @param c (JSCall*)
 * @return (JSValue)
 */
JSValue intl_supported_locales(JSCall* c) {
    JSContext* cx = c->cx;
    Arena a       = {0};
    Str* list;
    int n;
    JSValue r = JS_EXCEPTION, o = JS_UNDEFINED;
    if (!intl_locale_list(cx, js_argn(c, 0), &a, &list, &n))
        goto out;
    if (!js_is_undefined(js_argn(c, 1)) && (o = js_to_object(cx, js_argn(c, 1))) == JS_EXCEPTION)
        goto out;
    if (!iopt_matcher(cx, o, "Intl"))
        goto out;
    r = js_array(cx, NULL, 0);
    for (int i = 0; i < n; i++) {
        LTag t;
        if (ltag_parse(&a, list[i], &t) && intl_find_locale(ltag_base(&t)) >= 0)
            js_array_push(cx, r, js_string(cx, list[i]));
    }
out:
    arena_free(&a);
    return r;
}

/**
 * Implement GetOptionsObject: undefined or an object, else a TypeError.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue iopt_object(JSContext* cx, JSValue v) {
    if (js_is_undefined(v) || v_obj(v))
        return v;
    return jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", v);
}

/**
 * Return word i of a list separated by spaces, or "" past the end.
 * @param allowed (const char*)
 * @param i (int)
 * @return (Str)
 */
Str ienum(const char* allowed, int i) {
    while (i-- > 0) {
        allowed = strchr(allowed, ' ');
        if (!allowed)
            return S("");
        allowed++;
    }
    const char* e = strchr(allowed, ' ');
    return str_n(allowed, e ? (size_t)(e - allowed) : strlen(allowed));
}

/**
 * Read a string option; out->p is NULL when it is undefined. False with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @param a (Arena*)
 * @param out (Str*)
 * @return (bool)
 */
bool iopt_str(JSContext* cx, JSValue opts, const char* name, Arena* a, Str* out) {
    *out = (Str){0};
    if (js_is_undefined(opts))
        return true;
    JSValue v = js_get(cx, opts, str_c(name));
    if (js_is_exception(v))
        return false;
    if (js_is_undefined(v))
        return true;
    *out = js_to_str(cx, v, a);
    return !js_has_exception(cx);
}

/**
 * Read an option limited to `allowed`: its index, -1 when undefined, -2 on an error.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @param allowed (const char*)
 * @param where (const char*)
 * @return (int)
 */
int iopt_enum(JSContext* cx, JSValue opts, const char* name, const char* allowed,
              const char* where) {
    Arena a = {0};
    Str s;
    int r = -2;
    if (iopt_str(cx, opts, name, &a, &s)) {
        r = -1;
        if (s.p) {
            int n = 1;
            for (const char* p = allowed; *p; p++)
                n += *p == ' ';
            while (++r < n)
                if (str_eq(ienum(allowed, r), s))
                    break;
            if (r == n) {
                r = -2;
                jerr_range(cx, "Value " STR_FMT " out of range for %s options property %s",
                           STR_ARG(s), where, name);
            }
        }
    }
    arena_free(&a);
    return r;
}

/**
 * Read a boolean option: 0 or 1, -1 when undefined, -2 on an error.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @return (int)
 */
int iopt_bool(JSContext* cx, JSValue opts, const char* name) {
    if (js_is_undefined(opts))
        return -1;
    JSValue v = js_get(cx, opts, str_c(name));
    return js_is_exception(v) ? -2 : js_is_undefined(v) ? -1 : jv_truthy(v);
}

/**
 * Implement DefaultNumberOption: an integer between lo and hi, else a RangeError.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param name (const char*)
 * @param lo (int)
 * @param hi (int)
 * @param dflt (int)
 * @param out (int*)
 * @return (bool)
 */
bool iopt_int_value(JSContext* cx, JSValue v, const char* name, int lo, int hi, int dflt,
                    int* out) {
    *out = dflt;
    if (js_is_undefined(v))
        return true;
    f64 d;
    if (!jv_to_num(cx, v, &d))
        return false;
    if (!(d >= lo && d <= hi)) {
        jerr_range(cx, "%s value is out of range.", name);
        return false;
    }
    *out = (int)floor(d);
    return true;
}

/**
 * Implement GetNumberOption; false with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @param lo (int)
 * @param hi (int)
 * @param dflt (int)
 * @param out (int*)
 * @return (bool)
 */
bool iopt_int(JSContext* cx, JSValue opts, const char* name, int lo, int hi, int dflt, int* out) {
    JSValue v = js_is_undefined(opts) ? JS_UNDEFINED : js_get(cx, opts, str_c(name));
    return !js_is_exception(v) && iopt_int_value(cx, v, name, lo, hi, dflt, out);
}

/**
 * Read and check the localeMatcher option, which has no effect.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param where (const char*)
 * @return (bool)
 */
bool iopt_matcher(JSContext* cx, JSValue opts, const char* where) {
    Arena a = {0};
    Str s;
    bool ok = iopt_str(cx, opts, "localeMatcher", &a, &s);
    if (ok && s.p && !str_eq(s, S("lookup")) && !str_eq(s, S("best fit"))) {
        jerr_range(cx, "Value " STR_FMT " out of range for %s options property localeMatcher",
                   STR_ARG(s), where);
        ok = false;
    }
    arena_free(&a);
    return ok;
}

/**
 * Read an option that is a keyword type and canonicalize it; false with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @param key (const char*)
 * @param where (const char*)
 * @param a (Arena*)
 * @param out (Str*)
 * @return (bool)
 */
bool iopt_type(JSContext* cx, JSValue opts, const char* name, const char* key, const char* where,
               Arena* a, Str* out) {
    if (!iopt_str(cx, opts, name, a, out))
        return false;
    if (!out->p)
        return true;
    if (!ltag_is_type(*out)) {
        jerr_range(cx, "Invalid %s : " STR_FMT, name, STR_ARG(*out));
        return false;
    }
    *out = ltag_canon_type(a, key, *out);
    return true;
}

/**
 * Add a plain data property to a fresh object.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (JSValue)
 * @return (void)
 */
void iset(JSContext* cx, JSValue o, const char* name, JSValue v) {
    jo_create_data(cx, as_obj(o), atom_c(cx->rt, name), v);
}

/**
 * Add a string property to a fresh object.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (Str)
 * @return (void)
 */
void iset_str(JSContext* cx, JSValue o, const char* name, Str v) {
    iset(cx, o, name, js_string(cx, v));
}

/**
 * Append text of the given type; adjoining literals of one source and unit are merged.
 * @param p (Parts*)
 * @param type (const char*)
 * @param s (Str)
 * @return (void)
 */
void parts_add(Parts* p, const char* type, Str s) {
    if (!s.n)
        return;
    buf_puts(&p->b, s);
    if (p->v.n && !strcmp(type, "literal")) {
        Part* l = &vec_last(&p->v);
        if (!strcmp(l->type, type) && l->src == p->src && l->unit == p->unit) {
            l->end = (u32)p->b.n;
            return;
        }
    }
    vec_push(&p->v, (Part){type, (u32)p->b.n, p->src, p->unit});
}

/**
 * Append the parts of q; a source or unit that they lack is taken from p.
 * @param p (Parts*)
 * @param q (const Parts*)
 * @return (void)
 */
void parts_append(Parts* p, const Parts* q) {
    u32 at = 0;
    for (size_t i = 0; i < q->v.n; i++) {
        u8 src           = p->src;
        const char* unit = p->unit;
        if (q->v.p[i].src)
            p->src = q->v.p[i].src;
        if (q->v.p[i].unit)
            p->unit = q->v.p[i].unit;
        parts_add(p, q->v.p[i].type, str_n(q->b.p + at, q->v.p[i].end - at));
        at      = q->v.p[i].end;
        p->src  = src;
        p->unit = unit;
    }
}

/**
 * Free the memory of the parts and leave them empty.
 * @param p (Parts*)
 * @return (void)
 */
void parts_free(Parts* p) {
    buf_free(&p->b);
    vec_free(&p->v);
}

/**
 * Return the whole text as a string and free the parts.
 * @param cx (JSContext*)
 * @param p (Parts*)
 * @return (JSValue)
 */
JSValue parts_string(JSContext* cx, Parts* p) {
    JSValue r = js_string(cx, buf_str(&p->b));
    parts_free(p);
    return r;
}

/**
 * Return the array formatToParts gives, with `source` if asked, and free the parts.
 * @param cx (JSContext*)
 * @param p (Parts*)
 * @param with_source (bool)
 * @return (JSValue)
 */
JSValue parts_array(JSContext* cx, Parts* p, bool with_source) {
    static const char* const src[] = {"shared", "startRange", "endRange"};
    JSValue r                      = js_array(cx, NULL, 0);
    u32 at                         = 0;
    for (size_t i = 0; i < p->v.n; i++) {
        JSValue o = js_object(cx);
        iset(cx, o, "type", CSTR(p->v.p[i].type));
        iset_str(cx, o, "value", str_n(p->b.p + at, p->v.p[i].end - at));
        if (p->v.p[i].unit)
            iset(cx, o, "unit", CSTR(p->v.p[i].unit));
        if (with_source)
            iset(cx, o, "source", CSTR(src[p->v.p[i].src]));
        at = p->v.p[i].end;
        js_array_push(cx, r, o);
    }
    parts_free(p);
    return r;
}

/**
 * Create an Intl.Locale for a canonical tag.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @param tag (Str)
 * @return (JSValue)
 */
static JSValue locale_new(JSContext* cx, JSValue proto, Str tag) {
    IntlBase* b = intl_alloc(sizeof *b);
    b->locale   = arena_str(&b->a, tag);
    return intl_wrap(cx, IK_LOCALE, proto, b);
}

/**
 * Replace the subtags of t that the options name and make it canonical; false on an error.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param a (Arena*)
 * @param t (LTag*)
 * @return (bool)
 */
static bool apply_subtags(JSContext* cx, JSValue opts, Arena* a, LTag* t) {
    static const struct {
        const char* name;
        bool (*ok)(Str);
    } ids[] = {{"language", is_lang}, {"script", is_script}, {"region", is_region}};

    Str id[3], var;
    for (int i = 0; i < 3; i++) {
        if (!iopt_str(cx, opts, ids[i].name, a, &id[i]))
            return false;
        if (id[i].p && !ids[i].ok(id[i])) {
            jerr_range(cx, "Invalid %s : " STR_FMT, ids[i].name, STR_ARG(id[i]));
            return false;
        }
    }
    if (!iopt_str(cx, opts, "variants", a, &var))
        return false;
    if (id[0].p)
        t->lang = lower(a, id[0]);
    if (id[1].p)
        t->script = title(a, id[1]);
    if (id[2].p)
        t->region = upper(a, id[2]);
    if (var.p) {
        LTag v;
        if (!ltag_parse(a, arena_printf(a, "und-" STR_FMT, STR_ARG(var)), &v) || !v.nvar ||
            v.has_u || v.has_t || v.next || v.priv.n || v.script.n || v.region.n) {
            jerr_range(cx, "Invalid variants : " STR_FMT, STR_ARG(var));
            return false;
        }
        t->var  = v.var;
        t->nvar = v.nvar;
    }
    ltag_canon(t);
    return true;
}

/**
 * Read an option that takes any type subtag, as value of the -u- keyword k; false on an error.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param a (Arena*)
 * @param name (const char*)
 * @param k (const char*)
 * @param v (Str*)
 * @return (bool)
 */
static bool type_option(JSContext* cx, JSValue opts, Arena* a, const char* name, const char* k,
                        Str* v) {
    if (!iopt_str(cx, opts, name, a, v))
        return false;
    if (!v->p)
        return true;
    if (!strcmp(k, "fw") && v->n == 1 && v->p[0] >= '0' && v->p[0] <= '7')
        *v = ienum("sun mon tue wed thu fri sat sun", v->p[0] - '0');
    if (!ltag_is_type(*v)) {
        jerr_range(cx, "Invalid %s : " STR_FMT, name, STR_ARG(*v));
        return false;
    }
    *v = ltag_canon_type(a, k, *v);
    return true;
}

/**
 * Apply the options of the Intl.Locale constructor to t; false with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param a (Arena*)
 * @param t (LTag*)
 * @return (bool)
 */
static bool locale_apply(JSContext* cx, JSValue opts, Arena* a, LTag* t) {
    static const struct {
        const char *name, *key, *words;
    } kws[] = {{"calendar", "ca", NULL},
               {"collation", "co", NULL},
               {"firstDayOfWeek", "fw", NULL},
               {"hourCycle", "hc", "h11 h12 h23 h24"},
               {"caseFirst", "kf", "upper lower false"},
               {"numeric", "kn", NULL},
               {"numberingSystem", "nu", NULL}};

    if (!apply_subtags(cx, opts, a, t))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(kws); i++) {
        Str v         = {0};
        const char* k = kws[i].key;
        if (kws[i].words) {
            int e = iopt_enum(cx, opts, kws[i].name, kws[i].words, "Intl.Locale");
            if (e == -2)
                return false;
            if (e >= 0)
                v = ienum(kws[i].words, e);
        } else if (!strcmp(k, "kn")) {
            int e = iopt_bool(cx, opts, kws[i].name);
            if (e == -2)
                return false;
            if (e >= 0)
                v = e ? S("true") : S("false");
        } else if (!type_option(cx, opts, a, kws[i].name, k, &v))
            return false;
        if (v.p)
            ltag_set_kw(t, k, v);
    }
    return true;
}

/**
 * Implement the Intl.Locale constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue locale_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlLocalePrototype)),
            tag   = js_argn(c, 0);
    if (!v_str(tag) && !v_obj(tag))
        return jerr_type(cx, "First argument to Intl.Locale constructor can't be empty or missing");
    Arena a   = {0};
    JSValue r = JS_EXCEPTION, opts = js_argn(c, 1);
    IntlBase* l = intl_data(tag, IK_LOCALE);
    Str s       = l ? arena_str(&a, l->locale) : js_to_str(cx, tag, &a);
    LTag t;
    if (!s.p)
        goto out;
    if (!js_is_undefined(opts) && (opts = js_to_object(cx, opts)) == JS_EXCEPTION)
        goto out;
    if (!ltag_parse(&a, s, &t)) {
        bad_tag(cx, s);
        goto out;
    }
    ltag_canon(&t);
    if (!js_is_undefined(opts) && !locale_apply(cx, opts, &a, &t))
        goto out;
    r = locale_new(cx, proto, ltag_str(&t));
out:
    arena_free(&a);
    return r;
}

enum {
    LG_BASE,
    LG_CALENDAR,
    LG_CASEFIRST,
    LG_COLLATION,
    LG_FIRSTDAY,
    LG_HOURCYCLE,
    LG_LANGUAGE,
    LG_NUMBERING,
    LG_NUMERIC,
    LG_REGION,
    LG_SCRIPT,
    LG_VARIANTS,
    LG_TOSTRING,
    LG_MAXIMIZE,
    LG_MINIMIZE,
    LG_CALENDARS,
    LG_COLLATIONS,
    LG_HOURCYCLES,
    LG_NUMBERINGS,
    LG_TIMEZONES,
    LG_TEXTINFO,
    LG_WEEKINFO
};

static const char* const lg_names[] = {"get Intl.Locale.prototype.baseName",
                                       "get Intl.Locale.prototype.calendar",
                                       "get Intl.Locale.prototype.caseFirst",
                                       "get Intl.Locale.prototype.collation",
                                       "get Intl.Locale.prototype.firstDayOfWeek",
                                       "get Intl.Locale.prototype.hourCycle",
                                       "get Intl.Locale.prototype.language",
                                       "get Intl.Locale.prototype.numberingSystem",
                                       "get Intl.Locale.prototype.numeric",
                                       "get Intl.Locale.prototype.region",
                                       "get Intl.Locale.prototype.script",
                                       "get Intl.Locale.prototype.variants",
                                       "Intl.Locale.prototype.toString",
                                       "Intl.Locale.prototype.maximize",
                                       "Intl.Locale.prototype.minimize",
                                       "Intl.Locale.prototype.getCalendars",
                                       "Intl.Locale.prototype.getCollations",
                                       "Intl.Locale.prototype.getHourCycles",
                                       "Intl.Locale.prototype.getNumberingSystems",
                                       "Intl.Locale.prototype.getTimeZones",
                                       "Intl.Locale.prototype.getTextInfo",
                                       "Intl.Locale.prototype.getWeekInfo"};

/**
 * Find the region whose preferences apply: -u-rg, the region subtag, -u-sd, the likely one.
 * @param t (const LTag*)
 * @param table (const char*)
 * @return (Str)
 */
static Str region_of(const LTag* t, const char* table) {
    Str r = ltag_kw(t, "rg", NULL);
    if (r.n > 4 && str_ends(r, S("zzzz"))) {
        r = upper(t->a, str_sub(r, 0, r.n - 4));
        if (is_region(r) && isup("%s/" STR_FMT, table, STR_ARG(r)).n)
            return r;
    }
    if (t->region.n)
        return t->region;
    r = ltag_kw(t, "sd", NULL);
    if (r.n >= 3 && is_region(str_sub(r, 0, ch_digit(r.p[0]) ? 3 : 2)))
        return upper(t->a, str_sub(r, 0, ch_digit(r.p[0]) ? 3 : 2));
    LTag m = *t;
    return ltag_maximize(&m) && m.region.n ? m.region : S("001");
}

/**
 * Return an array of the U+001F separated fields of `list`.
 * @param cx (JSContext*)
 * @param list (Str)
 * @return (JSValue)
 */
static JSValue str_list(JSContext* cx, Str list) {
    JSValue r = js_array(cx, NULL, 0);
    for (int i = 0, n = ifields(list); i < n; i++)
        js_array_push(cx, r, js_string(cx, ifield(list, i)));
    return r;
}

/**
 * List the hour cycles in use where a locale is spoken, the preferred one first.
 * @param cx (JSContext*)
 * @param t (const LTag*)
 * @return (JSValue)
 */
static JSValue list_hour_cycles(JSContext* cx, const LTag* t) {
    Str r = region_of(t, "hc"), v = isup("hc/" STR_FMT "-" STR_FMT, STR_ARG(t->lang), STR_ARG(r));
    if (!v.n)
        v = isup("hc/" STR_FMT, STR_ARG(r));
    if (!v.n)
        v = isup("hc/001");
    static const char letters[]      = "HhKk";
    static const char* const names[] = {"h23", "h12", "h11", "h24"};
    JSValue out                      = js_array(cx, NULL, 0);
    Str al                           = ifield(v, 1);
    u32 seen                         = 0;
    for (size_t i = 0; i < al.n; i++) {
        const char* at = al.p[i] ? strchr(letters, al.p[i]) : NULL;
        if (!at || seen & 1u << (at - letters))
            continue;
        seen |= 1u << (at - letters);
        js_array_push(cx, out, CSTR(names[at - letters]));
    }
    return out;
}

/**
 * List the default and the native numbering system of a locale.
 * @param cx (JSContext*)
 * @param base (Str)
 * @return (JSValue)
 */
static JSValue list_numberings(JSContext* cx, Str base) {
    int tab     = intl_find_locale(base);
    JSValue out = js_array(cx, NULL, 0);
    Str d = tab < 0 ? S("latn") : idata(tab, "ns"), n = tab < 0 ? d : idata(tab, "nn");
    js_array_push(cx, out, js_string(cx, d));
    if (!str_eq(d, n) && isup("nd/" STR_FMT, STR_ARG(n)).n)
        js_array_push(cx, out, js_string(cx, n));
    return out;
}

/**
 * List the time zones of the locale's region in alphabetical order; undefined without a region.
 * @param cx (JSContext*)
 * @param t (const LTag*)
 * @return (JSValue)
 */
static JSValue list_time_zones(JSContext* cx, const LTag* t) {
    if (!t->region.n)
        return JS_UNDEFINED;
    Str v  = isup("zr/" STR_FMT, STR_ARG(t->region));
    int n  = ifields(v);
    Str* z = arena_array(t->a, Str, n + 1);
    for (int i = 0; i < n; i++)
        z[i] = ifield(v, i);
    qsort(z, (size_t)n, sizeof *z, cmp_str);
    JSValue out = js_array(cx, NULL, 0);
    for (int i = 0; i < n; i++)
        js_array_push(cx, out, js_string(cx, z[i]));
    return out;
}

/**
 * Create the object that getTextInfo returns, with the direction of the locale's script.
 * @param cx (JSContext*)
 * @param t (const LTag*)
 * @return (JSValue)
 */
static JSValue text_info(JSContext* cx, const LTag* t) {
    LTag m = *t;
    if (!m.script.n)
        ltag_maximize(&m);
    Str v     = m.script.n ? isup("sr/" STR_FMT, STR_ARG(m.script)) : S("");
    JSValue o = js_object(cx);
    iset(cx, o, "direction", !v.n ? JS_UNDEFINED : CSTR(v.p[0] == 'Y' ? "rtl" : "ltr"));
    return o;
}

/**
 * Get a digit from the week data of a region, or from that of the world when it has none.
 * @param key (const char*)
 * @param region (Str)
 * @return (int)
 */
static int week_digit(const char* key, Str region) {
    Str s = isup("%s/" STR_FMT, key, STR_ARG(region));
    if (!s.n)
        s = isup("%s/001", key);
    return s.p[0] - '0';
}

/**
 * Create the object that getWeekInfo returns: the first day of the week and the weekend.
 * @param cx (JSContext*)
 * @param t (const LTag*)
 * @return (JSValue)
 */
static JSValue week_info(JSContext* cx, const LTag* t) {
    Str r = region_of(t, "wf"), w = ltag_kw(t, "fw", NULL);
    int first = week_digit("wf", r), a = week_digit("ws", r), b = week_digit("we", r);
    for (int i = 0; i < 7; i++)
        if (str_eq(w, ienum("mon tue wed thu fri sat sun", i)))
            first = i + 1;
    JSValue o = js_object(cx), we = js_array(cx, NULL, 0);
    iset(cx, o, "firstDay", js_int(first));
    for (int d = 1; d <= 7; d++)
        if (a <= b ? d >= a && d <= b : d >= a || d <= b)
            js_array_push(cx, we, js_int(d));
    iset(cx, o, "weekend", we);
    return o;
}

/**
 * Implement the getX methods of Intl.Locale; `what` is LG_CALENDARS to LG_WEEKINFO.
 * @param cx (JSContext*)
 * @param t (const LTag*)
 * @param what (int)
 * @return (JSValue)
 */
static JSValue locale_list(JSContext* cx, const LTag* t, int what) {
    static const char* const keys[] = {"ca", "co", "hc", "nu"};
    if (what <= LG_NUMBERINGS) {
        bool has;
        Str v = ltag_kw(t, keys[what - LG_CALENDARS], &has);
        if (has) {
            JSValue s = js_string(cx, v);
            return js_array(cx, &s, 1);
        }
    }
    switch (what) {
    case LG_CALENDARS: {
        Str r = region_of(t, "cp"), v = isup("cp/" STR_FMT, STR_ARG(r));
        return str_list(cx, v.n ? v : isup("cp/001"));
    }
    case LG_COLLATIONS:
        return str_list(cx, intl_collations(intl_find_locale(ltag_base(t))));
    case LG_HOURCYCLES:
        return list_hour_cycles(cx, t);
    case LG_NUMBERINGS:
        return list_numberings(cx, ltag_base(t));
    case LG_TIMEZONES:
        return list_time_zones(cx, t);
    case LG_TEXTINFO:
        return text_info(cx, t);
    default:
        return week_info(cx, t);
    }
}

/**
 * Implement the accessors and methods of Intl.Locale; magic is LG_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue locale_get(JSCall* c) {
    JSContext* cx = c->cx;
    IntlBase* b   = intl_this(c, IK_LOCALE, lg_names[c->magic]);
    if (!b)
        return JS_EXCEPTION;
    if (c->magic == LG_TOSTRING)
        return js_string(cx, b->locale);
    Arena a = {0};
    LTag t;
    ltag_parse(&a, b->locale, &t);
    bool has = true;
    Str v    = S("");
    JSValue r;
    switch (c->magic) {
    case LG_BASE:
        v = ltag_base(&t);
        break;
    case LG_CALENDAR:
        v = ltag_kw(&t, "ca", &has);
        break;
    case LG_CASEFIRST:
        v = ltag_kw(&t, "kf", &has);
        break;
    case LG_COLLATION:
        v = ltag_kw(&t, "co", &has);
        break;
    case LG_FIRSTDAY:
        v = ltag_kw(&t, "fw", &has);
        break;
    case LG_HOURCYCLE:
        v = ltag_kw(&t, "hc", &has);
        break;
    case LG_NUMBERING:
        v = ltag_kw(&t, "nu", &has);
        break;
    case LG_LANGUAGE:
        v = t.lang;
        break;
    case LG_REGION:
        v   = t.region;
        has = v.n;
        break;
    case LG_SCRIPT:
        v   = t.script;
        has = v.n;
        break;
    case LG_VARIANTS: {
        Buf j = {0};
        for (int i = 0; i < t.nvar; i++)
            buf_printf(&j, "%s" STR_FMT, i ? "-" : "", STR_ARG(t.var[i]));
        v   = done(&a, &j);
        has = t.nvar;
        break;
    }
    case LG_NUMERIC:
        v = ltag_kw(&t, "kn", &has);
        r = js_bool(has && !v.n);
        goto out;
    case LG_MAXIMIZE:
    case LG_MINIMIZE:
        if (c->magic == LG_MAXIMIZE)
            ltag_maximize(&t);
        else
            ltag_minimize(&t);
        r = locale_new(cx, cx->in[I_IntlLocalePrototype], ltag_str(&t));
        goto out;
    default:
        r = locale_list(cx, &t, c->magic);
        goto out;
    }
    r = has ? js_string(cx, v) : JS_UNDEFINED;
out:
    arena_free(&a);
    return r;
}

/**
 * Implement Intl.getCanonicalLocales.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_canonical_locales(JSCall* c) {
    JSValue v = js_argn(c, 0);
    return js_is_undefined(v) ? js_array(c->cx, NULL, 0) : intl_canon(c->cx, v);
}

static const char units[] =
    "acre bit byte celsius centimeter day degree fahrenheit fluid-ounce foot gallon gigabit "
    "gigabyte gram hectare hour inch kilobit kilobyte kilogram kilometer liter megabit megabyte "
    "meter "
    "microsecond mile mile-scandinavian milliliter millimeter millisecond minute month nanosecond "
    "ounce percent petabyte pound second stone terabit terabyte week yard year";
static const char calendars[] =
    "buddhist chinese coptic dangi ethioaa ethiopic gregory hebrew indian islamic-civil "
    "islamic-tbla islamic-umalqura iso8601 japanese persian roc";

/**
 * Whether v is a supported calendar; the signature is that of RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
bool intl_calendar_ok(int tab, Str v) {
    for (int i = 0; i < 16; i++)
        if (str_eq(v, ienum(calendars, i)))
            return true;
    return false;
}

/**
 * Return an array of the words of a list separated by spaces.
 * @param cx (JSContext*)
 * @param w (const char*)
 * @return (JSValue)
 */
static JSValue word_list(JSContext* cx, const char* w) {
    JSValue r = js_array(cx, NULL, 0);
    for (int i = 0;; i++) {
        Str s = ienum(w, i);
        if (!s.n)
            return r;
        js_array_push(cx, r, js_string(cx, s));
    }
}

/**
 * Implement Intl.supportedValuesOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue supported_values_of(JSCall* c) {
    JSContext* cx = c->cx;
    Arena a       = {0};
    Str k         = js_to_str(cx, js_argn(c, 0), &a);
    JSValue r     = JS_EXCEPTION;
    if (!k.p)
        r = JS_EXCEPTION;
    else if (str_eq(k, S("calendar")))
        r = word_list(cx, calendars);
    else if (str_eq(k, S("collation")))
        r = str_list(cx, intl_collations(-2));
    else if (str_eq(k, S("currency")))
        r = str_list(cx, isup("cu"));
    else if (str_eq(k, S("numberingSystem")))
        r = str_list(cx, isup("nd"));
    else if (str_eq(k, S("timeZone")))
        r = str_list(cx, isup("zl"));
    else if (str_eq(k, S("unit")))
        r = word_list(cx, units);
    else
        jerr_range(cx, "Invalid key : " STR_FMT, STR_ARG(k));
    arena_free(&a);
    return r;
}

/**
 * Create the Intl object, Intl.Locale and all services.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_intl(JSContext* cx) {
    JSValue o = js_object(cx);
    jb_global(cx, "Intl", o);
    static const JSPropDef fns[] = {JS_STRC("@@toStringTag", "Intl"),
                                    JS_METHOD("getCanonicalLocales", get_canonical_locales, 1, 0),
                                    JS_METHOD("supportedValuesOf", supported_values_of, 1, 0)};
    JB_PROPS(cx, o, fns);
    cx->in[I_IntlFallbackSymbol] = js_symbol(cx, S("IntlLegacyConstructedSymbol"));
    static const JSPropDef lp[]  = {
#define G(n, m) JS_GETTER(n, locale_get, m)
#define M(n, m) JS_METHOD(n, locale_get, 0, m)
        JS_STRC("@@toStringTag", "Intl.Locale"),
        M("toString", LG_TOSTRING),
        M("maximize", LG_MAXIMIZE),
        M("minimize", LG_MINIMIZE),
        G("language", LG_LANGUAGE),
        G("script", LG_SCRIPT),
        G("region", LG_REGION),
        G("variants", LG_VARIANTS),
        G("baseName", LG_BASE),
        G("calendar", LG_CALENDAR),
        G("caseFirst", LG_CASEFIRST),
        G("collation", LG_COLLATION),
        G("firstDayOfWeek", LG_FIRSTDAY),
        G("hourCycle", LG_HOURCYCLE),
        G("numeric", LG_NUMERIC),
        G("numberingSystem", LG_NUMBERING),
        M("getCalendars", LG_CALENDARS),
        M("getCollations", LG_COLLATIONS),
        M("getHourCycles", LG_HOURCYCLES),
        M("getNumberingSystems", LG_NUMBERINGS),
        M("getTimeZones", LG_TIMEZONES),
        M("getTextInfo", LG_TEXTINFO),
        M("getWeekInfo", LG_WEEKINFO),
#undef G
#undef M
    };
    intl_class(cx, o, "Locale", locale_ctor, 1, JB_CTOR_ONLY, I_NONE, I_IntlLocalePrototype);
    JB_PROPS(cx, cx->in[I_IntlLocalePrototype], lp);
    intl_collator_init(cx, o);
    intl_number_init(cx, o);
    intl_date_init(cx, o);
    intl_text_init(cx, o);
    intl_duration_init(cx, o);
}

/**
 * Fill in the class table before any thread starts, as every runtime reads it.
 * @return (void)
 */
__attribute__((constructor)) static void set_intl_class(void) {
    js_classes[C_INTL].finalize = intl_finalize;
    js_classes[C_INTL].trace    = intl_trace;
}
