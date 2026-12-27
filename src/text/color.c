#include "internal.h"
#include "image.h"
#include <math.h>

/**
 * List up to max COLRv0 layers of a glyph with palette 0 colours; 0 when it has none.
 * @param f (Font*)
 * @param gid (u32)
 * @param gids (u32*)
 * @param cols (Color*)
 * @param use_fg (bool*)
 * @param max (int)
 * @return (int)
 */
int font_color_layers(Font* f, u32 gid, u32* gids, Color* cols, bool* use_fg, int max) {
    Tab c = f->colr;
    if (!c.n || !f->cpal.n)
        return 0;
    Tab recs = tsub(c, t32(c, 4)), layers = tsub(c, t32(c, 8));
    int lo = 0, hi = t16(c, 2);
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        u32 g   = t16(recs, 6 * (u64)mid);
        if (gid < g) {
            hi = mid;
            continue;
        }
        if (gid > g) {
            lo = mid + 1;
            continue;
        }
        int first = t16(recs, 6 * (u64)mid + 2), n = t16(recs, 6 * (u64)mid + 4), out = 0;
        Tab pal  = tsub(f->cpal, t32(f->cpal, 8));
        u32 base = t16(f->cpal, 12), entries = t16(f->cpal, 2);
        for (int i = 0; i < n && out < max && first + i < t16(c, 12); i++) {
            u32 g2 = t16(layers, 4 * (u64)(first + i)), pi = t16(layers, 4 * (u64)(first + i) + 2);
            if (g2 >= (u32)f->nglyphs)
                continue;
            gids[out]   = g2;
            use_fg[out] = pi == 0xFFFF;
            u64 o       = 4 * (u64)(base + pi);
            cols[out]   = pi < entries ? (Color){t8(pal, o + 2) / 255.f, t8(pal, o + 1) / 255.f,
                                                 t8(pal, o) / 255.f, t8(pal, o + 3) / 255.f}
                                       : (Color){0, 0, 0, 1};
            out++;
        }
        return out;
    }
    return 0;
}

typedef struct Bitmap {
    Tab data;
    int strike, ppem;
    f32 x, y;
    bool top;
} Bitmap;

/**
 * Find a glyph's image in the best sbix strike for a size; false when absent.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @param b (Bitmap*)
 * @return (bool)
 */
static bool sbix_find(Font* f, u32 gid, f32 size, Bitmap* b) {
    u32 n = MIN(t32(f->sbix, 4), 64), best = 0;
    int bp = 0;
    for (u32 i = 0; i < n; i++) {
        int p = t16(f->sbix, t32(f->sbix, 8 + 4 * (u64)i));
        if (!bp || (bp < size ? p > bp : p >= size && p < bp))
            bp = p, best = i;
    }
    if (!bp)
        return false;
    Tab st = tsub(f->sbix, t32(f->sbix, 8 + 4 * (u64)best));
    for (int hops = 0; hops < 4; hops++) {
        if (gid >= (u32)f->nglyphs)
            return false;
        u32 a = t32(st, 4 + 4 * (u64)gid), e = t32(st, 8 + 4 * (u64)gid);
        if (e <= a || e - a <= 8)
            return false;
        Tab g    = tcut(st, a, e - a);
        u32 type = t32(g, 4);
        if (type == TAG('d', 'u', 'p', 'e')) {
            gid = t16(g, 8);
            continue;
        }
        if (!g.n || (type != TAG('p', 'n', 'g', ' ') && type != TAG('j', 'p', 'g', ' ')))
            return false;
        *b = (Bitmap){
            .data = tsub(g, 8), .strike = (int)best, .ppem = bp, .x = ti16(g, 0), .y = ti16(g, 2)};
        return true;
    }
    return false;
}

/**
 * Find the image data of a glyph in an index subtable that starts with glyph first; else 0, 0.
 * @param s (Tab)
 * @param gid (u32)
 * @param first (u32)
 * @param a (u32*)
 * @param e (u32*)
 * @return (void)
 */
static void cblc_range(Tab s, u32 gid, u32 first, u32* a, u32* e) {
    int ifmt = t16(s, 0);
    u32 k    = gid - first;
    *a = *e = 0;
    if (ifmt == 1)
        *a = t32(s, 8 + 4 * (u64)k), *e = t32(s, 12 + 4 * (u64)k);
    else if (ifmt == 2)
        *a = k * t32(s, 8), *e = *a + t32(s, 8);
    else if (ifmt == 3)
        *a = t16(s, 8 + 2 * (u64)k), *e = t16(s, 10 + 2 * (u64)k);
    else if (ifmt == 4) {
        for (u32 j = 0, m = t32(s, 8); j < m && 12 + 4 * (u64)j < s.n; j++)
            if (t16(s, 12 + 4 * (u64)j) == gid) {
                *a = t16(s, 14 + 4 * (u64)j), *e = t16(s, 18 + 4 * (u64)j);
                return;
            }
    } else if (ifmt == 5) {
        for (u32 j = 0, m = t32(s, 20); j < m && 24 + 2 * (u64)j < s.n; j++)
            if (t16(s, 24 + 2 * (u64)j) == gid) {
                *a = j * t32(s, 8), *e = *a + t32(s, 8);
                return;
            }
    }
}

/**
 * Find a glyph's image in the best CBLC/CBDT strike for a size; false when absent.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @param b (Bitmap*)
 * @return (bool)
 */
static bool cbdt_find(Font* f, u32 gid, f32 size, Bitmap* b) {
    Tab c = f->cblc;
    u32 n = MIN(t32(c, 4), 64), best = 0;
    int bp = 0;
    for (u32 i = 0; i < n; i++) {
        u64 o = 8 + 48 * (u64)i;
        int p = t8(c, o + 45);
        if (gid < t16(c, o + 40) || gid > t16(c, o + 42))
            continue;
        if (!bp || (bp < size ? p > bp : p >= size && p < bp))
            bp = p, best = i;
    }
    if (!bp)
        return false;
    u64 o    = 8 + 48 * (u64)best;
    Tab arr  = tsub(c, t32(c, o));
    u32 nsub = MIN(t32(c, o + 8), arr.n / 8);
    for (u32 i = 0; i < nsub; i++) {
        u32 first = t16(arr, 8 * (u64)i), last = t16(arr, 8 * (u64)i + 2);
        if (gid < first || gid > last)
            continue;
        Tab s   = tsub(arr, t32(arr, 8 * (u64)i + 4));
        int fmt = t16(s, 2);
        u32 a = 0, e = 0;
        cblc_range(s, gid, first, &a, &e);
        if (e <= a)
            return false;
        Tab g   = tcut(f->cbdt, (u64)t32(s, 4) + a, e - a);
        Tab m   = g;
        u32 hdr = fmt == 17 ? 5 : fmt == 18 ? 8 : fmt == 19 ? 0 : 99;
        if (hdr == 99)
            return false;
        if (fmt == 19)
            m = tsub(s, 12);
        *b = (Bitmap){.data   = tcut(g, hdr + 4, t32(g, hdr)),
                      .strike = (int)best,
                      .ppem   = bp,
                      .x      = (i8)t8(m, 2),
                      .y      = (i8)t8(m, 3),
                      .top    = true};
        return b->data.n > 0;
    }
    return false;
}

/**
 * Return the embedded bitmap of a glyph and its em box; owned by the font, NULL when none.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @param box (Rect*)
 * @return (Surface*)
 */
Surface* font_bitmap(Font* f, u32 gid, f32 size, Rect* box) {
    Bitmap b;
    if (!f->sbix.n && !f->cbdt.n)
        return NULL;
    if (!(f->sbix.n ? sbix_find(f, gid, size, &b) : cbdt_find(f, gid, size, &b)))
        return NULL;
    for (size_t i = 0; i < f->bitmaps.n; i++)
        if (f->bitmaps.p[i].gid == gid && f->bitmaps.p[i].strike == b.strike) {
            *box = f->bitmaps.p[i].box;
            return f->bitmaps.p[i].s;
        }
    Surface* s = NULL;
    int w, h;
    Str bytes = str_n((const char*)b.data.p, b.data.n);
    if (image_size(bytes, &w, &h) && w > 0 && h > 0 && w <= 2048 && h <= 2048) {
        Image* im =
            f->data->mapped ? image_decode(bytes) : image_decode_for(bytes, ~(u64)f->uid, false);
        if (im && im->nframes) {
            s               = im->frames[0].s;
            im->frames[0].s = NULL;
        }
        if (im)
            image_free(im);
    }
    Rect r = {0};
    if (s) {
        f32 k = 1.f / (f32)b.ppem;
        r = (Rect){b.x * k, (b.top ? -b.y : -(b.y + (f32)s->h)) * k, (f32)s->w * k, (f32)s->h * k};
        if (f->emoji_scale)
            r.y += 0.125f;
    }
    if (f->bitmaps.n >= 512) {
        for (size_t i = 0; i < 256; i++)
            if (f->bitmaps.p[i].s)
                surface_free(f->bitmaps.p[i].s);
        memmove(f->bitmaps.p, f->bitmaps.p + 256, (f->bitmaps.n - 256) * sizeof(BitmapEnt));
        f->bitmaps.n -= 256;
    }
    vec_push(&f->bitmaps, (BitmapEnt){gid, b.strike, s, r});
    *box = r;
    return s;
}
