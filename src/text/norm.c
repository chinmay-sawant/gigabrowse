#include "complex.h"
#include "unicode.h"
#include <stdlib.h>
#include <string.h>

/**
 * Combining classes rearranged so that marks come in the order fonts expect: shadda before the
 * vowel signs, dagesh before the points.
 * @param cp (u32)
 * @return (u8)
 */
static u8 order_class(u32 cp) {
    static const u8 hebr[17] = {22, 15, 16, 17, 23, 18, 19, 20, 21, 14, 24, 12, 25, 13, 10, 11, 26};
    static const u8 arab[7]  = {28, 29, 30, 31, 32, 33, 27};
    u8 c                     = (u8)uc_combining_class(cp);
    if (cp == 0x1A60 || cp == 0x0FC6)
        return 254;
    if (cp == 0x0F39)
        return 127;
    if (c >= 10 && c <= 26)
        return hebr[c - 10];
    if (c >= 27 && c <= 33)
        return arab[c - 27];
    if (c == 84 || c == 91)
        return 0;
    if (c == 103)
        return 3;
    if (c == 130)
        return 132;
    if (c == 132)
        return 131;
    return c;
}

/**
 * Only the pairs that stay a letter in reading; hiriq, qamats and rafe are left to mark
 * positioning.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static u32 hebrew_form(u32 a, u32 b) {
    if (a < 0x5D0 || (a > 0x5F2 && a != 0xFB2A && a != 0xFB2B && a != 0xFB49))
        return 0;
    switch (b) {
    case 0x5B7:
        return a == 0x5F2 ? 0xFB1F : 0;
    case 0x5B9:
        return a == 0x5D5 ? 0xFB4B : 0;
    case 0x5BC:
        if (a == 0xFB2A || a == 0xFB2B)
            return a + 2;
        return a <= 0x5EA && a != 0x5D7 && a != 0x5DD && a != 0x5DF && a != 0x5E2 && a != 0x5E5
                   ? 0xFB30 + a - 0x5D0
                   : 0;
    case 0x5C1:
        return a == 0x5E9 ? 0xFB2A : a == 0xFB49 ? 0xFB2C : 0;
    case 0x5C2:
        return a == 0x5E9 ? 0xFB2B : a == 0xFB49 ? 0xFB2D : 0;
    }
    return 0;
}

/**
 * Return the composition of a and b that suits the flags, or 0.
 * @param a (u32)
 * @param b (u32)
 * @param flags (int)
 * @return (u32)
 */
static u32 compose(u32 a, u32 b, int flags) {
    if (flags & NORM_SPLIT) {
        if (a == 0x9AF && b == 0x9BC)
            return 0x9DF;
        if (uc_is_combining(a))
            return 0;
    }
    u32 c = uc_compose(a, b);
    return c ? c : flags & NORM_HEBREW ? hebrew_form(a, b) : 0;
}

typedef struct Out {
    u32* p;
    int n, cap;
} Out;

/**
 * Append a character; dropped when the buffer is full.
 * @param o (Out*)
 * @param c (u32)
 * @return (void)
 */
static void put(Out* o, u32 c) {
    if (o->n < o->cap)
        o->p[o->n++] = c;
}

/**
 * Splits c into parts the font can draw; brief keeps as much of it composed as possible.
 * @param f (Font*)
 * @param c (u32)
 * @param brief (bool)
 * @param o (Out*)
 * @return (bool)
 */
static bool decompose(Font* f, u32 c, bool brief, Out* o) {
    u32 d[4];
    int n = c < 0xC0 ? 0 : uc_decompose(c, d);
    if (n < 1 || (n == 1 && d[0] == c))
        return false;
    for (int i = 0; i < n; i++) {
        int k = brief ? n - i : i + 1;
        u32 a = d[0];
        for (int j = 1; j < k && a; j++)
            a = uc_compose(a, d[j]);
        bool ok = a && a != c && font_glyph(f, a);
        for (int j = k; j < n && ok; j++)
            ok = font_glyph(f, d[j]) != 0;
        if (!ok)
            continue;
        put(o, a);
        for (int j = k; j < n; j++)
            put(o, d[j]);
        return true;
    }
    return false;
}

/**
 * Tell whether the font has glyphs for a decomposition of cp.
 * @param f (Font*)
 * @param cp (u32)
 * @return (bool)
 */
bool font_draws_decomposed(Font* f, u32 cp) {
    u32 buf[16];
    Out o = {buf, 0, 16};
    return decompose(f, cp, true, &o);
}

/**
 * Tell whether c is a modifier mark that UTR 53 moves next to the base.
 * @param c (u32)
 * @return (bool)
 */
static bool arabic_modifier(u32 c) {
    static const u16 m[] = {0x654, 0x655, 0x658, 0x6DC, 0x6E3, 0x6E7, 0x6E8,
                            0x8CA, 0x8CB, 0x8CD, 0x8CE, 0x8CF, 0x8D3, 0x8F3};
    for (size_t i = 0; i < ARRAY_LEN(m); i++)
        if (m[i] == c)
            return true;
    return false;
}

typedef struct Mk {
    u32 cp;
    u8 cls;
} Mk;

/**
 * Sort up to 32 marks by order_class, then apply the Arabic or Hebrew exceptions.
 * @param u (u32*)
 * @param n (int)
 * @param flags (int)
 * @return (void)
 */
static void order_marks(u32* u, int n, int flags) {
    Mk m[32];
    for (int i = 0; i < n; i++)
        m[i] = (Mk){u[i], order_class(u[i])};
    for (int i = 1; i < n; i++) {
        Mk t  = m[i];
        int j = i;
        for (; j > 0 && m[j - 1].cls > t.cls; j--)
            m[j] = m[j - 1];
        m[j] = t;
    }
    if (flags & NORM_ARABIC) {
        int s = 0;
        for (int cls = 220; cls <= 230; cls += 10) {
            int i = s, j;
            while (i < n && m[i].cls < cls)
                i++;
            for (j = i; j < n && m[j].cls == cls && arabic_modifier(m[j].cp); j++) {
                Mk t = m[j];
                memmove(m + s + 1, m + s, (size_t)(j - s) * sizeof *m);
                m[s++] = t;
            }
        }
    }
    if (flags & NORM_HEBREW)
        for (int i = 2; i < n; i++)
            if ((m[i - 2].cls == 20 || m[i - 2].cls == 21) &&
                (m[i - 1].cls == 22 || m[i - 1].cls == 18) && (m[i].cls == 25 || m[i].cls == 220)) {
                Mk t = m[i];
                m[i] = m[i - 1], m[i - 1] = t;
                break;
            }
    for (int i = 0; i < n; i++)
        u[i] = m[i].cp;
}

/**
 * Tell whether c is a Hangul vowel or trailing consonant.
 * @param c (u32)
 * @return (bool)
 */
static bool jamo(u32 c) { return c >= 0x1161 && c < 0x11C3; }

/**
 * Tell whether c is a variation selector.
 * @param c (u32)
 * @return (bool)
 */
static bool is_vs(u32 c) { return (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF); }

/**
 * Tell whether any character may change; plain text is left alone.
 * @param b (const GBuf*)
 * @param flags (int)
 * @return (bool)
 */
static bool needs_normalizing(const GBuf* b, int flags) {
    Font* f = b->f;
    for (int i = 0; i < b->n; i++) {
        u32 c = b->g[i].cp;
        if (c >= 0xC0 && (c >= 0x300 || !font_glyph(f, c)) &&
            (uc_is_combining(c) || jamo(c) || !font_glyph(f, c) || flags & NORM_SPLIT))
            return true;
    }
    return false;
}

/**
 * Append character k, decomposed when the font or the script needs that.
 * @param b (const GBuf*)
 * @param k (int)
 * @param brief (bool)
 * @param flags (int)
 * @param o (Out*)
 * @return (void)
 */
static void split_char(const GBuf* b, int k, bool brief, int flags, Out* o) {
    u32 c = b->g[k].cp;
    if (o->n + 16 > o->cap || (b->g[k].flags & GF_IGNORABLE)) {
        put(o, c);
        return;
    }
    Font* f = b->f;
    if (flags & NORM_SPLIT && (c == 0x931 || c == 0x9DC || c == 0x9DD || c == 0xB94))
        put(o, c);
    else if (!decompose(f, c, brief, o))
        put(o, c);
}

/**
 * Sort every run of combining marks into the order that fonts expect.
 * @param o (Out*)
 * @param flags (int)
 * @return (void)
 */
static void order_mark_runs(Out* o, int flags) {
    for (int k = 0; k < o->n;) {
        if (!order_class(o->p[k])) {
            k++;
            continue;
        }
        int j = k;
        while (j < o->n && order_class(o->p[j]))
            j++;
        if (j - k > 1 && j - k <= 32)
            order_marks(o->p + k, j - k, flags);
        k = j;
    }
}

/**
 * Compose characters where the font has the result; returns the new length.
 * @param f (Font*)
 * @param o (Out*)
 * @param flags (int)
 * @return (int)
 */
static int recompose(Font* f, Out* o, int flags) {
    int w = o->n > 0, starter = 0;
    for (int k = 1; k < o->n; k++) {
        u32 c = o->p[k], m;
        if ((uc_is_combining(c) || jamo(c)) &&
            (starter == w - 1 || order_class(o->p[w - 1]) < order_class(c)) &&
            (m = compose(o->p[starter], c, flags)) && font_glyph(f, m)) {
            o->p[starter] = m;
            continue;
        }
        o->p[w++] = c;
        if (!order_class(c))
            starter = w - 1;
    }
    return w;
}

/**
 * Decompose, order and recompose the characters of b to suit the glyphs of its font.
 * @param b (GBuf*)
 * @param flags (int)
 * @return (void)
 */
void text_normalize(GBuf* b, int flags) {
    Font* f = b->f;
    if (!needs_normalizing(b, flags))
        return;
    u32 stackbuf[96];
    for (int i = 0; i < b->n;) {
        int e   = i + 1;
        bool vs = false;
        for (; e < b->n && (uc_is_combining(b->g[e].cp) || jamo(b->g[e].cp)); e++)
            vs |= is_vs(b->g[e].cp);
        if (vs || (e == i + 1 && !(flags & NORM_SPLIT) &&
                   (font_glyph(f, b->g[i].cp) || b->g[i].flags & GF_IGNORABLE))) {
            i = e;
            continue;
        }
        int len = e - i, cap = len * 8 + 16;
        Out o = {cap <= (int)ARRAY_LEN(stackbuf) ? stackbuf : xmalloc((size_t)cap * sizeof(u32)), 0,
                 cap};
        bool brief = len == 1 && !(flags & NORM_SPLIT);
        for (int k = i; k < e; k++)
            split_char(b, k, brief, flags, &o);
        order_mark_runs(&o, flags);
        int w = recompose(f, &o, flags);
        if (w > len) {
            gbuf_insert(b, e, w - len);
            for (int k = e; k < i + w; k++)
                b->g[k] = b->g[e - 1];
        } else if (w < len) {
            gbuf_merge(b, i, e);
            gbuf_delete(b, i + w, len - w);
        } else if (len > 1)
            gbuf_merge(b, i, e);
        for (int k = 0; k < w; k++) {
            b->g[i + k].cp    = o.p[k];
            b->g[i + k].flags = cp_flags(o.p[k]);
        }
        if (o.p != stackbuf)
            free(o.p);
        i += w;
    }
}
