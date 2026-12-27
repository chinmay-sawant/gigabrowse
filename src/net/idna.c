#include "internal.h"
#include "idna_data.h"
#include "unicode.h"

#define MAX_LABEL 1024
#define MAX_DOMAIN 65536

typedef VEC(u32) Cps;

/**
 * Return the IDNA properties of a code point; never NULL.
 * @param cp (u32)
 * @return (const IdnaProp*)
 */
static const IdnaProp* prop(u32 cp) {
    size_t b = cp >> 7;
    if (b >= idna_stage1_n)
        b = idna_stage1_n - 1;
    return &idna_props[idna_stage2[idna_stage1[b]][cp & 127]];
}

enum { P_BASE = 36, P_TMIN = 1, P_TMAX = 26, P_SKEW = 38, P_DAMP = 700, P_BIAS = 72, P_N = 128 };

/**
 * Adapt the Punycode bias (RFC 3492 section 6.1).
 * @param delta (u32)
 * @param points (u32)
 * @param first (bool)
 * @return (u32)
 */
static u32 adapt(u32 delta, u32 points, bool first) {
    delta = first ? delta / P_DAMP : delta / 2;
    delta += delta / points;
    u32 k = 0;
    for (; delta > ((P_BASE - P_TMIN) * P_TMAX) / 2; k += P_BASE)
        delta /= P_BASE - P_TMIN;
    return k + (P_BASE - P_TMIN + 1) * delta / (delta + P_SKEW);
}

/**
 * Return the digit threshold t(k) for the current bias (RFC 3492 section 6.2).
 * @param k (u32)
 * @param bias (u32)
 * @return (u32)
 */
static u32 threshold(u32 k, u32 bias) {
    return k <= bias ? P_TMIN : k >= bias + P_TMAX ? P_TMAX : k - bias;
}

/**
 * Append the Punycode of a label without "xn--"; false when it is too long.
 * @param in (const u32*)
 * @param n (size_t)
 * @param out (Buf*)
 * @return (bool)
 */
static bool puny_encode(const u32* in, size_t n, Buf* out) {
    if (n > MAX_LABEL)
        return false;
    u32 basic = 0;
    for (size_t i = 0; i < n; i++)
        if (in[i] < 0x80) {
            buf_putc(out, (char)in[i]);
            basic++;
        }
    if (basic)
        buf_putc(out, '-');
    u32 h = basic, cur = P_N, bias = P_BIAS;
    u64 delta = 0;
    while (h < n) {
        u32 m = UINT32_MAX;
        for (size_t i = 0; i < n; i++)
            if (in[i] >= cur && in[i] < m)
                m = in[i];
        delta += (u64)(m - cur) * (h + 1);
        if (delta > INT32_MAX)
            return false;
        cur = m;
        for (size_t i = 0; i < n; i++) {
            if (in[i] < cur)
                delta++;
            if (in[i] != cur)
                continue;
            u32 q = (u32)delta;
            for (u32 k = P_BASE;; k += P_BASE) {
                u32 t = threshold(k, bias), d;
                if (q < t)
                    break;
                d = t + (q - t) % (P_BASE - t);
                buf_putc(out, (char)(d < 26 ? 'a' + d : '0' + d - 26));
                q = (q - t) / (P_BASE - t);
            }
            buf_putc(out, (char)(q < 26 ? 'a' + q : '0' + q - 26));
            bias  = adapt((u32)delta, h + 1, h == basic);
            delta = 0;
            h++;
        }
        delta++;
        cur++;
    }
    return true;
}

/**
 * Append the code points of a Punycode label without its "xn--"; false when malformed.
 * @param in (const u32*)
 * @param n (size_t)
 * @param out (Cps*)
 * @return (bool)
 */
static bool puny_decode(const u32* in, size_t n, Cps* out) {
    if (n > MAX_LABEL)
        return false;
    size_t b = 0, i = 0;
    for (size_t j = n; j-- > 0;)
        if (in[j] == '-') {
            b = j;
            break;
        }
    for (size_t j = 0; j < b; j++) {
        if (in[j] >= 0x80)
            return false;
        vec_push(out, in[j]);
    }
    if (b)
        i = b + 1;
    u32 cur = P_N, bias = P_BIAS;
    u64 pos = 0;
    while (i < n) {
        u64 old = pos, w = 1;
        for (u32 k = P_BASE;; k += P_BASE) {
            if (i >= n)
                return false;
            u32 c = in[i++], d;
            if (c < 0x80 && ch_digit((int)c))
                d = c - '0' + 26;
            else if (c < 0x80 && ch_alpha((int)c))
                d = (u32)ch_lower((int)c) - 'a';
            else
                return false;
            pos += d * w;
            if (pos > INT32_MAX)
                return false;
            u32 t = threshold(k, bias);
            if (d < t)
                break;
            w *= P_BASE - t;
            if (w > INT32_MAX)
                return false;
        }
        u32 len = (u32)out->n + 1;
        bias    = adapt((u32)(pos - old), len, old == 0);
        cur += (u32)(pos / len);
        pos %= len;
        if (cur > 0x10FFFF || (cur >= 0xD800 && cur <= 0xDFFF))
            return false;
        vec_insert(out, (size_t)pos, cur);
        pos++;
    }
    return true;
}

/**
 * Append the UTS #46 mapping of a code point whose status is mapped.
 * @param cp (u32)
 * @param out (Cps*)
 * @return (void)
 */
static void map_cp(u32 cp, Cps* out) {
    size_t lo = 0, hi = idna_runs_n;
    while (hi - lo > 1) {
        size_t mid = (lo + hi) / 2;
        if (idna_runs[mid].first <= cp)
            lo = mid;
        else
            hi = mid;
    }
    const IdnaRun* r = &idna_runs[lo];
    if (!r->len) {
        vec_push(out, (u32)((i32)cp + r->val));
        return;
    }
    const char *p = (const char*)idna_pool + r->val, *e = p + r->len;
    while (p < e)
        vec_push(out, utf8_next(&p, e));
}

/**
 * Normalize a code point list to NFC in place.
 * @param v (Cps*)
 * @return (void)
 */
static void to_nfc(Cps* v) {
    bool need = false;
    for (size_t i = 0; i < v->n && !need; i++)
        need = v->p[i] >= 0x300;
    if (!need)
        return;
    u16* u   = xreallocarray(NULL, v->n * 2 + 1, sizeof *u);
    size_t n = 0, m = 0;
    for (size_t i = 0; i < v->n; i++) {
        u32 c = v->p[i];
        if (c >= 0x10000) {
            u[n++] = (u16)(0xD7C0 + (c >> 10));
            u[n++] = (u16)(0xDC00 + (c & 0x3FF));
        } else
            u[n++] = (u16)c;
    }
    u16* r = uc_normalize(u, n, UC_NFC, &m);
    free(u);
    v->n = 0;
    for (size_t i = 0; i < m; i++) {
        u32 c = r[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < m)
            c = ((c - 0xD7C0) << 10) + (r[++i] - 0xDC00u);
        vec_push(v, c);
    }
    free(r);
}

/**
 * Tell whether every ZWJ and ZWNJ has a context RFC 5892 allows (CheckJoiners).
 * @param p (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool joiners_ok(const u32* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0x200C && p[i] != 0x200D)
            continue;
        if (i && (prop(p[i - 1])->flags & IDNA_VIRAMA))
            continue;
        if (p[i] == 0x200D)
            return false;
        size_t a = i, b = i + 1;
        while (a > 0 && prop(p[a - 1])->joining == JT_T)
            a--;
        while (b < n && prop(p[b])->joining == JT_T)
            b++;
        int l = a ? prop(p[a - 1])->joining : 0, r = b < n ? prop(p[b])->joining : 0;
        if ((l != JT_L && l != JT_D) || (r != JT_R && r != JT_D))
            return false;
    }
    return true;
}

#define B(x) (1u << (x))

/**
 * Tell whether a label meets the six conditions of RFC 5893 section 2.
 * @param p (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool bidi_ok(const u32* p, size_t n) {
    u32 seen  = 0;
    int first = prop(p[0])->bidi, last = BC_NSM;
    for (size_t i = 0; i < n; i++)
        seen |= B(prop(p[i])->bidi);
    for (size_t i = n; i-- > 0 && last == BC_NSM;)
        last = prop(p[i])->bidi;
    if (first == BC_R || first == BC_AL) {
        if (seen & ~(B(BC_R) | B(BC_AL) | B(BC_AN) | B(BC_EN) | B(BC_ES) | B(BC_CS) | B(BC_ET) |
                     B(BC_ON) | B(BC_BN) | B(BC_NSM)))
            return false;
        if (!(B(last) & (B(BC_R) | B(BC_AL) | B(BC_EN) | B(BC_AN))))
            return false;
        return (seen & (B(BC_EN) | B(BC_AN))) != (B(BC_EN) | B(BC_AN));
    }
    if (first != BC_L)
        return false;
    if (seen &
        ~(B(BC_L) | B(BC_EN) | B(BC_ES) | B(BC_CS) | B(BC_ET) | B(BC_ON) | B(BC_BN) | B(BC_NSM)))
        return false;
    return last == BC_L || last == BC_EN;
}

/**
 * Tell whether a label begins with "xn--" in any case.
 * @param p (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool is_xn(const u32* p, size_t n) {
    return n >= 4 && (p[0] | 32) == 'x' && (p[1] | 32) == 'n' && p[2] == '-' && p[3] == '-';
}

/**
 * Check a label by section 4.1 except NFC (guaranteed by the caller) and bidi (needs the whole
 * domain).
 * @param p (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool label_ok(const u32* p, size_t n) {
    if (!n)
        return true;
    if (is_xn(p, n) || (prop(p[0])->flags & IDNA_MARK))
        return false;
    for (size_t i = 0; i < n; i++)
        if (p[i] == '.' || prop(p[i])->status != IDNA_VALID)
            return false;
    return joiners_ok(p, n);
}

/**
 * Tell whether all code points are below U+0080.
 * @param p (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool ascii_only(const u32* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i] >= 0x80)
            return false;
    return true;
}

/**
 * Decode and validate the "xn--" label p[0..n) into *u.
 * @param p (const u32*)
 * @param n (size_t)
 * @param u (Cps*)
 * @return (bool)
 */
static bool decode_label(const u32* p, size_t n, Cps* u) {
    u->n = 0;
    if (!ascii_only(p, n) || !puny_decode(p + 4, n - 4, u) || !u->n || ascii_only(u->p, u->n))
        return false;
    Cps nfc = {0};
    vec_reserve(&nfc, u->n);
    memcpy(nfc.p, u->p, u->n * sizeof *u->p);
    nfc.n = u->n;
    to_nfc(&nfc);
    bool same = nfc.n == u->n && !memcmp(nfc.p, u->p, u->n * sizeof *u->p);
    vec_free(&nfc);
    return same && label_ok(u->p, u->n);
}

typedef struct {
    size_t from, to;
} Span;

typedef VEC(Span) Spans;

/**
 * Map, normalize, break, convert/validate. On success `all` holds the Unicode labels and `labels`
 * their spans.
 * @param domain (Str)
 * @param all (Cps*)
 * @param labels (Spans*)
 * @return (bool)
 */
static bool process(Str domain, Cps* all, Spans* labels) {
    Cps s = {0}, u = {0};
    bool ok = true, rtl = false;
    for (const char *p = domain.p, *e = p + domain.n; p < e;) {
        u32 cp = utf8_next(&p, e);
        int st = prop(cp)->status;
        if (st == IDNA_MAPPED)
            map_cp(cp, &s);
        else if (st != IDNA_IGNORED)
            vec_push(&s, cp);
    }
    to_nfc(&s);
    for (size_t i = 0; ok; i++) {
        size_t j = i;
        while (j < s.n && s.p[j] != '.')
            j++;
        const u32* p = s.p + i;
        size_t n = j - i, from = all->n;
        if (n && is_xn(p, n)) {
            ok = decode_label(p, n, &u);
            p  = u.p;
            n  = u.n;
        } else if (n)
            ok = label_ok(p, n);
        for (size_t k = 0; ok && k < n; k++) {
            int b = prop(p[k])->bidi;
            rtl |= b == BC_R || b == BC_AL || b == BC_AN;
            vec_push(all, p[k]);
        }
        vec_push(labels, ((Span){from, all->n}));
        i = j;
        if (j >= s.n)
            break;
    }
    for (size_t i = 0; ok && rtl && i < labels->n; i++) {
        Span l = labels->p[i];
        if (l.to > l.from)
            ok = bidi_ok(all->p + l.from, l.to - l.from);
    }
    vec_free(&s);
    vec_free(&u);
    return ok;
}

/**
 * Run UTS #46 ToASCII without length checks; false when invalid, out may then hold a part.
 * @param domain (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool idna_to_ascii(Str domain, Buf* out) {
    if (domain.n > MAX_DOMAIN)
        return false;
    Cps all      = {0};
    Spans labels = {0};
    bool ok      = process(domain, &all, &labels);
    for (size_t i = 0; ok && i < labels.n; i++) {
        const u32* p = all.p + labels.p[i].from;
        size_t n     = labels.p[i].to - labels.p[i].from;
        if (i)
            buf_putc(out, '.');
        if (!n)
            continue;
        if (ascii_only(p, n))
            for (size_t k = 0; k < n; k++)
                buf_putc(out, (char)p[k]);
        else {
            buf_puts(out, S("xn--"));
            ok = puny_encode(p, n, out);
        }
    }
    vec_free(&all);
    vec_free(&labels);
    return ok;
}

/**
 * Append the display form of a domain, or the input itself when it is invalid.
 * @param domain (Str)
 * @param out (Buf*)
 * @return (void)
 */
void idna_to_unicode(Str domain, Buf* out) {
    Cps all      = {0};
    Spans labels = {0};
    if (domain.n > MAX_DOMAIN || !process(domain, &all, &labels))
        buf_puts(out, domain);
    else
        for (size_t i = 0; i < labels.n; i++) {
            if (i)
                buf_putc(out, '.');
            for (size_t k = labels.p[i].from; k < labels.p[i].to; k++)
                buf_put_cp(out, all.p[k]);
        }
    vec_free(&all);
    vec_free(&labels);
}
