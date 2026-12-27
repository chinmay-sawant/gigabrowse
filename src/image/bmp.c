#include "imgutil.h"

typedef struct Dib {
    i64 w, h;
    bool topdown;
    u32 bpp, comp, ncolors, head, mask[4];
    size_t pal_at;
    int pal_size;
} Dib;

enum { BI_RGB, BI_RLE8, BI_RLE4, BI_BITFIELDS, BI_JPEG, BI_PNG, BI_ALPHABITFIELDS };

/**
 * Set the channel masks, read or implied; false when compression and depth do not match.
 * @param p (const u8*)
 * @param n (size_t)
 * @param d (Dib*)
 * @return (bool)
 */
static bool read_masks(const u8* p, size_t n, Dib* d) {
    if (d->comp == BI_BITFIELDS || d->comp == BI_ALPHABITFIELDS) {
        int k = d->comp == BI_ALPHABITFIELDS || d->head >= 56 ? 4 : 3;
        if (n < 40 + 4 * (size_t)k)
            return false;
        for (int i = 0; i < k; i++)
            d->mask[i] = rd32le(p + 40 + 4 * i);
        if (d->head == 40)
            d->pal_at += 4 * (size_t)k;
    } else if (d->comp == BI_RLE8 || d->comp == BI_RLE4) {
        if (d->bpp != (d->comp == BI_RLE8 ? 8 : 4) || d->topdown)
            return false;
    } else if (d->comp)
        return false;
    else if (d->bpp == 16) {
        d->mask[0] = 0x7C00;
        d->mask[1] = 0x3E0;
        d->mask[2] = 0x1F;
    } else if (d->bpp == 32) {
        d->mask[0] = 0xFF0000;
        d->mask[1] = 0xFF00;
        d->mask[2] = 0xFF;
    }
    return true;
}

/**
 * Parse and validate a bitmap header into *d; false when the format is not supported.
 * @param p (const u8*)
 * @param n (size_t)
 * @param d (Dib*)
 * @return (bool)
 */
static bool read_dib(const u8* p, size_t n, Dib* d) {
    *d = (Dib){0};
    if (n < 12)
        return false;
    d->head     = rd32le(p);
    d->pal_at   = d->head;
    d->pal_size = 4;
    if (d->head == 12) {
        d->w        = rd16le(p + 4);
        d->h        = rd16le(p + 6);
        d->bpp      = rd16le(p + 10);
        d->pal_size = 3;
    } else {
        if (d->head < 16 || d->head > n || d->head > 4096)
            return false;
        d->w   = (i32)rd32le(p + 4);
        d->h   = (i32)rd32le(p + 8);
        d->bpp = rd16le(p + 14);
        if (d->h < 0) {
            d->topdown = true;
            d->h       = -d->h;
        }
        if (d->head >= 20)
            d->comp = rd32le(p + 16);
        if (d->head >= 36)
            d->ncolors = rd32le(p + 32);
    }
    if (d->w < 1 || d->h < 1 || d->w > 65535 || d->h > 131070)
        return false;
    switch (d->bpp) {
    case 1:
    case 2:
    case 4:
    case 8:
    case 24:
        if (d->comp == BI_BITFIELDS)
            return false;
        break;
    case 16:
    case 32:
        break;
    default:
        return false;
    }
    if (!read_masks(p, n, d))
        return false;
    if (d->bpp <= 8 && (!d->ncolors || d->ncolors > 1u << d->bpp))
        d->ncolors = 1u << d->bpp;
    return true;
}

/**
 * Read the size from a DIB header; for icons the height without the AND mask.
 * @param p (const u8*)
 * @param n (size_t)
 * @param ico (bool)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool dib_size(const u8* p, size_t n, bool ico, int* w, int* h) {
    Dib d;
    if (!read_dib(p, n, &d))
        return false;
    if (ico)
        d.h /= 2;
    *w = (int)d.w;
    *h = (int)d.h;
    return d.h > 0;
}

typedef struct Field {
    int shift, bits;
} Field;

/**
 * Return the position and width of a colour mask; zero width for an empty mask.
 * @param m (u32)
 * @return (Field)
 */
static Field field_of(u32 m) {
    if (!m)
        return (Field){0, 0};
    int s = __builtin_ctz(m);
    return (Field){s, 32 - __builtin_clz(m >> s)};
}

/**
 * Extract a colour field and scale it to 0..255.
 * @param v (u32)
 * @param mask (u32)
 * @param f (Field)
 * @return (u32)
 */
static u32 get_field(u32 v, u32 mask, Field f) {
    if (!f.bits)
        return 0;
    u32 x = (v & mask) >> f.shift;
    return f.bits > 8    ? x >> (f.bits - 8)
           : f.bits == 8 ? x
                         : (x * 255 + ((1u << f.bits) - 1) / 2) / ((1u << f.bits) - 1);
}

/**
 * Decode RLE4 or RLE8 data into s; stops at damage and skips pixels outside.
 * @param p (const u8*)
 * @param end (const u8*)
 * @param d (const Dib*)
 * @param pal (const u32*)
 * @param s (Surface*)
 * @return (void)
 */
static void rle(const u8* p, const u8* end, const Dib* d, const u32* pal, Surface* s) {
    i64 x = 0, y = 0;
    int bits = (int)d->bpp;
#define PUT(idx)                                                                                   \
    do {                                                                                           \
        if (x < s->w && y < s->h)                                                                  \
            s->px[(size_t)(s->h - 1 - y) * (size_t)s->stride + (size_t)x] = pal[idx];              \
        x++;                                                                                       \
    } while (0)
    while (end - p >= 2 && y < s->h) {
        int n = *p++, v = *p++;
        if (n) {
            for (int i = 0; i < n; i++)
                PUT(bits == 8 ? v : i & 1 ? v & 15 : v >> 4);
        } else if (v == 0) {
            x = 0;
            y++;
        } else if (v == 1)
            return;
        else if (v == 2) {
            if (end - p < 2)
                return;
            x += p[0];
            y += p[1];
            p += 2;
        } else {
            size_t bytes = bits == 8 ? (size_t)v : (size_t)(v + 1) / 2;
            if ((size_t)(end - p) < bytes)
                return;
            for (int i = 0; i < v; i++)
                PUT(bits == 8 ? p[i] : i & 1 ? p[i / 2] & 15 : p[i / 2] >> 4);
            p += MIN(bytes + (bytes & 1), (size_t)(end - p));
        }
    }
#undef PUT
}

/**
 * Convert a row of n uncompressed pixels.
 * @param d (const Dib*)
 * @param f (const Field*)
 * @param pal (const u32*)
 * @param alpha (bool)
 * @param q (const u8*)
 * @param o (u32*)
 * @param n (int)
 * @return (void)
 */
static void dib_row(const Dib* d, const Field* f, const u32* pal, bool alpha, const u8* q, u32* o,
                    int n) {
    for (int x = 0; x < n; x++)
        switch (d->bpp) {
        case 24:
            o[x] = pack_rgb(q[3 * x + 2], q[3 * x + 1], q[3 * x]);
            break;
        case 16:
        case 32: {
            u32 v = d->bpp == 16 ? rd16le(q + 2 * x) : rd32le(q + 4 * x);
            o[x]  = pack_rgba(get_field(v, d->mask[0], f[0]), get_field(v, d->mask[1], f[1]),
                              get_field(v, d->mask[2], f[2]),
                             alpha ? get_field(v, d->mask[3], f[3]) : 255, image_straight);
            break;
        }
        default: {
            size_t bit = (size_t)x * d->bpp;
            o[x]       = pal[q[bit >> 3] >> (8 - d->bpp - (bit & 7)) & ((1u << d->bpp) - 1)];
        }
        }
}

/**
 * Clear the pixels whose bit is set in the AND mask at offset m0, behind the colours.
 * @param s (Surface*)
 * @param p (const u8*)
 * @param have (size_t)
 * @param m0 (size_t)
 * @param topdown (bool)
 * @return (void)
 */
static void and_mask(Surface* s, const u8* p, size_t have, size_t m0, bool topdown) {
    size_t mrow = ((size_t)s->w + 31) / 32 * 4;
    for (int i = 0; i < s->h; i++) {
        size_t off = m0 + (size_t)i * mrow;
        if (off >= have || have - off < ((size_t)s->w + 7) / 8)
            break;
        const u8* q = p + off;
        u32* o      = s->px + (size_t)(topdown ? i : s->h - 1 - i) * (size_t)s->stride;
        for (int x = 0; x < s->w; x++)
            if (q[x >> 3] >> (7 - (x & 7)) & 1)
                o[x] = 0;
    }
}

/**
 * Tell whether any fourth byte is set, which icons then use as alpha.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool any_alpha(const u8* p, size_t n) {
    for (size_t i = 3; i < n; i += 4)
        if (p[i])
            return true;
    return false;
}

/**
 * Decode a DIB into a new surface; missing rows stay transparent, NULL on failure.
 * @param p (const u8*)
 * @param n (size_t)
 * @param pixels (size_t)
 * @param ico (bool)
 * @return (Surface*)
 */
Surface* dib_decode(const u8* p, size_t n, size_t pixels, bool ico) {
    Dib d;
    if (!read_dib(p, n, &d))
        return NULL;
    if (ico)
        d.h /= 2;
    if (d.h < 1 || !image_plausible((u64)d.w, (u64)d.h, n))
        return NULL;
    u32 pal[256];
    for (int i = 0; i < 256; i++)
        pal[i] = 0xFF000000u;
    size_t at = d.pal_at;
    if (d.bpp <= 8)
        for (u32 i = 0; i < d.ncolors && at + 3 <= n; i++, at += (size_t)d.pal_size)
            pal[i] = pack_rgb(p[at + 2], p[at + 1], p[at]);
    else if (ico || !pixels)
        at += (size_t)MIN(d.ncolors, 256) * 4;
    if (pixels)
        at = pixels;
    if (at >= n)
        return NULL;
    size_t row = ((size_t)d.w * d.bpp + 31) / 32 * 4, have = n - at;
    if (d.comp != BI_RLE8 && d.comp != BI_RLE4 && have < ((size_t)d.w * d.bpp + 7) / 8)
        return NULL;
    Surface* s = surface_new((int)d.w, (int)d.h);
    if (!s)
        return NULL;
    if (d.comp == BI_RLE8 || d.comp == BI_RLE4) {
        rle(p + at, p + n, &d, pal, s);
        return s;
    }

    Field f[4];
    for (int i = 0; i < 4; i++)
        f[i] = field_of(d.mask[i]);
    bool alpha = d.mask[3] != 0;
    if (ico && d.bpp == 32 && !alpha && any_alpha(p + at, MIN(have, row * (size_t)d.h))) {
        alpha     = true;
        d.mask[3] = 0xFF000000u;
        f[3]      = (Field){24, 8};
    }
    for (int i = 0; i < s->h; i++) {
        size_t off = (size_t)i * row;
        if (off >= have || have - off < ((size_t)d.w * d.bpp + 7) / 8)
            break;
        const u8* q = p + at + off;
        u32* o      = s->px + (size_t)(d.topdown ? i : s->h - 1 - i) * (size_t)s->stride;
        dib_row(&d, f, pal, alpha, q, o, s->w);
    }
    if (ico && !alpha)
        and_mask(s, p + at, have, row * (size_t)d.h, d.topdown);
    return s;
}

/**
 * Read the size of a BMP file from its header.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool bmp_size(Str d, int* w, int* h) {
    return d.n > 26 && dib_size((const u8*)d.p + 14, d.n - 14, false, w, h);
}

/**
 * Decode a BMP file; NULL on failure.
 * @param d (Str)
 * @return (Image*)
 */
Image* bmp_decode(Str d) {
    if (d.n < 26)
        return NULL;
    const u8* p = (const u8*)d.p;
    size_t off  = rd32le(p + 10);
    return image_single(dib_decode(p + 14, d.n - 14, off > 14 ? off - 14 : 0, false));
}

/**
 * Entries from best to worst: larger first, then deeper colour.
 * @param d (Str)
 * @param below (u64)
 * @param rank (u64*)
 * @return (int)
 */
static int pick_entry(Str d, u64 below, u64* rank) {
    const u8* p = (const u8*)d.p;
    int n = (int)rd16le(p + 4), best = -1;
    bool cur = rd16le(p + 2) == 2;
    for (int i = 0; i < n && 6 + 16 * (size_t)(i + 1) <= d.n; i++) {
        const u8* e = p + 6 + 16 * i;
        u32 w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256;
        size_t off = rd32le(e + 12), len = rd32le(e + 8);
        if (off >= d.n || !len)
            continue;
        u32 bpp = cur ? 0 : rd16le(e + 6);
        if (!bpp && d.n - off >= 16)
            bpp = p[off] == 0x89 ? 32 : rd16le(p + off + 14);
        u64 r = ((u64)w * h << 32 | MIN(bpp, 255) << 16 | (u32)(0xFFFF - i)) + 1;
        if (r < below && (best < 0 || r > *rank)) {
            best  = i;
            *rank = r;
        }
    }
    return best;
}

/**
 * Return the bytes of the i-th icon directory entry, cut at the end of the file.
 * @param d (Str)
 * @param i (int)
 * @return (Str)
 */
static Str entry_data(Str d, int i) {
    const u8* e = (const u8*)d.p + 6 + 16 * i;
    size_t off = rd32le(e + 12), len = rd32le(e + 8);
    return str_n(d.p + off, MIN(len, d.n - off));
}

/**
 * Tell whether an icon entry holds a PNG file instead of a DIB.
 * @param s (Str)
 * @return (bool)
 */
static bool is_png(Str s) { return s.n > 8 && !memcmp(s.p, "\x89PNG", 4); }

/**
 * Decode the best icon or cursor that is not damaged; NULL when none of 16 tries works.
 * @param d (Str)
 * @return (Image*)
 */
Image* ico_decode(Str d) {
    u64 rank = UINT64_MAX;
    if (d.n < 22)
        return NULL;
    for (int tries = 0; tries < 16; tries++) {
        u64 r = 0;
        int i = pick_entry(d, rank, &r);
        if (i < 0)
            return NULL;
        rank  = r;
        Str s = entry_data(d, i);
        Image* im =
            is_png(s) ? png_decode(s) : image_single(dib_decode((const u8*)s.p, s.n, 0, true));
        if (im)
            return im;
    }
    return NULL;
}

/**
 * Read the size of the best icon in the file.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool ico_size(Str d, int* w, int* h) {
    u64 r = 0;
    if (d.n < 22)
        return false;
    int i = pick_entry(d, UINT64_MAX, &r);
    if (i < 0)
        return false;
    Str s = entry_data(d, i);
    return is_png(s) ? png_size(s, w, h) : dib_size((const u8*)s.p, s.n, true, w, h);
}
