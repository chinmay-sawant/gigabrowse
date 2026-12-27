#include "imgutil.h"
#include "checksum.h"
#include "simd.h"

typedef struct Png {
    u32 w, h;
    int depth, type, chans;
    bool interlaced;
    u8 pal[256][4];
    int npal;
    bool has_key;
    u32 key[3];
    ColorXf xf;
    bool have_icc, have_srgb, have_cicp;
    u32 lut[256];
} Png;

typedef struct Chunk {
    const u8* p;
    u32 n, type;
    bool crc_ok;
} Chunk;

typedef struct FrameCtl {
    u32 w, h, x, y;
    f32 delay;
    u8 dispose, blend;
} FrameCtl;

#define TYPE(a, b, c, d) ((u32)(a) << 24 | (b) << 16 | (c) << 8 | (d))
static const u8 png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

/**
 * A chunk cut short by the end of the file is returned with the bytes that are there.
 * @param p (const u8**)
 * @param end (const u8*)
 * @param c (Chunk*)
 * @return (bool)
 */
static bool next_chunk(const u8** p, const u8* end, Chunk* c) {
    if (end - *p < 8)
        return false;
    const u8* q = *p;
    size_t left = (size_t)(end - q) - 8;
    c->n        = rd32be(q);
    c->type     = rd32be(q + 4);
    c->p        = q + 8;
    if (c->n > left) {
        c->n      = (u32)left;
        c->crc_ok = false;
        *p        = end;
        return true;
    }
    c->crc_ok = left - c->n >= 4 && rd32be(c->p + c->n) == crc32_ieee(0, q + 4, (size_t)c->n + 4);
    *p        = left - c->n >= 4 ? c->p + c->n + 4 : end;
    return true;
}

/**
 * Check the signature and IHDR chunk; false when invalid.
 * @param d (Str)
 * @param g (Png*)
 * @return (bool)
 */
static bool read_header(Str d, Png* g) {
    const u8* p = (const u8*)d.p;
    if (d.n < 33 || memcmp(p, png_sig, 8) || rd32be(p + 8) != 13 ||
        rd32be(p + 12) != TYPE('I', 'H', 'D', 'R'))
        return false;
    if (rd32be(p + 29) != crc32_ieee(0, p + 12, 17))
        return false;
    static const u8 chans[7]   = {1, 0, 3, 1, 2, 0, 4};
    static const u32 depths[7] = {0x10116, 0, 0x10100, 0x116, 0x10100, 0, 0x10100};
    memset(g, 0, sizeof *g);
    g->w          = rd32be(p + 16);
    g->h          = rd32be(p + 20);
    g->depth      = p[24];
    g->type       = p[25];
    g->interlaced = p[28];
    if (!g->w || !g->h || g->w > INT32_MAX || g->h > INT32_MAX || g->type > 6 || g->depth > 16)
        return false;
    if (!(depths[g->type] >> g->depth & 1) || p[26] || p[27] || p[28] > 1)
        return false;
    g->chans = chans[g->type];
    return true;
}

/**
 * Read the size from the IHDR chunk.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool png_size(Str d, int* w, int* h) {
    Png g;
    if (!read_header(d, &g))
        return false;
    *w = (int)g.w;
    *h = (int)g.h;
    return true;
}

/**
 * Return the bytes of a row of w pixels, without its filter byte.
 * @param g (const Png*)
 * @param w (u32)
 * @return (size_t)
 */
static size_t row_bytes(const Png* g, u32 w) {
    return ((size_t)w * (size_t)(g->chans * g->depth) + 7) / 8;
}

/**
 * Precompute the pixels of palette and gray images of up to 8 bits.
 * @param g (Png*)
 * @return (void)
 */
static void build_lut(Png* g) {
    if (g->chans != 1 || g->depth > 8)
        return;
    for (int i = 0; i < 1 << g->depth; i++) {
        u8 c[4] = {0, 0, 0, 255};
        if (g->type == 3)
            memcpy(c, i < g->npal ? g->pal[i] : c, 4);
        else {
            c[0] = c[1] = c[2] = (u8)(i * 255 / ((1 << g->depth) - 1));
            if (g->has_key && g->key[0] == (u32)i)
                c[3] = 0;
        }
        xf_apply(&g->xf, &c[0], &c[1], &c[2]);
        g->lut[i] = pack_rgba(c[0], c[1], c[2], c[3], image_straight);
    }
}

/**
 * Scale a 16-bit sample to 0..255, rounded.
 * @param p (const u8*)
 * @return (u32)
 */
static u32 scale16(const u8* p) { return (rd16be(p) * 255 + 32895) >> 16; }

/**
 * Pack a row of RGB or RGBA with 8 bits a part, without a key colour or a profile: most pictures.
 * Nothing here depends on the pixel, so that several are done at a time.
 * @param s (const u8* restrict)
 * @param w (u32)
 * @param alpha (bool)
 * @param straight (bool)
 * @param o (u32* restrict)
 * @return (void)
 */
static void plain_row(const u8* restrict s, u32 w, bool alpha, bool straight, u32* restrict o) {
    if (!alpha)
        for (u32 i = 0; i < w; i++)
            o[i] = pack_rgb(s[3 * i], s[3 * i + 1], s[3 * i + 2]);
    else if (straight)
        for (u32 i = 0; i < w; i++)
            o[i] = (u32)s[4 * i + 3] << 24 | (u32)s[4 * i] << 16 | (u32)s[4 * i + 1] << 8 |
                   s[4 * i + 2];
    else
        for (u32 i = 0; i < w; i++) {
            const u32 a = s[4 * i + 3];
            o[i]        = a << 24 | mul255(s[4 * i], a) << 16 | mul255(s[4 * i + 1], a) << 8 |
                   mul255(s[4 * i + 2], a);
        }
}

/**
 * Look up the pixels of a row that has up to 8 bits for each.
 * @param g (const Png*)
 * @param s (const u8*)
 * @param w (u32)
 * @param o (u32*)
 * @param step (u32)
 * @return (void)
 */
static void lut_row(const Png* g, const u8* s, u32 w, u32* o, u32 step) {
    const int d = g->depth, mask = (1 << d) - 1;
    if (d == 8)
        for (u32 i = 0; i < w; i++, o += step)
            *o = g->lut[s[i]];
    else
        for (u32 i = 0; i < w; i++, o += step) {
            const size_t bit = (size_t)i * (size_t)d;
            *o               = g->lut[s[bit >> 3] >> (8 - d - (int)(bit & 7)) & mask];
        }
}

/**
 * Expands one filtered row to premultiplied BGRA, writing every step-th pixel.
 * @param g (const Png*)
 * @param s (const u8*)
 * @param w (u32)
 * @param o (u32*)
 * @param step (u32)
 * @return (void)
 */
static void expand_row(const Png* g, const u8* s, u32 w, u32* o, u32 step) {
    if (g->chans == 1 && g->depth <= 8) {
        lut_row(g, s, w, o, step);
        return;
    }
    const bool wide = g->depth == 16, key = g->has_key, straight = image_straight;
    if (g->chans >= 3 && !wide && !key && !g->xf.active && step == 1) {
        plain_row(s, w, g->chans == 4, straight, o);
        return;
    }
    for (u32 i = 0; i < w; i++, o += step) {
        u32 v[4], a = 255;
        const u8* raw = s;
        if (wide) {
            for (int k = 0; k < g->chans; k++, s += 2)
                v[k] = scale16(s);
        } else
            for (int k = 0; k < g->chans; k++)
                v[k] = *s++;
        if (key) {
            bool hit = true;
            for (int k = 0; k < g->chans; k++)
                hit = hit && (wide ? rd16be(raw + 2 * k) : raw[k]) == g->key[k];
            if (hit && !straight) {
                *o = 0;
                continue;
            }
            a = hit ? 0 : 255;
        }
        u8 r = (u8)v[0], gr = r, b = r;
        if (g->chans == 2)
            a = v[1];
        if (g->chans >= 3) {
            gr = (u8)v[1];
            b  = (u8)v[2];
        }
        if (g->chans == 4)
            a = v[3];
        if (g->xf.active)
            xf_apply(&g->xf, &r, &gr, &b);
        *o = pack_rgba(r, gr, b, a, straight);
    }
}

typedef i16 Parts __attribute__((vector_size(8)));

/**
 * Read the parts of a pixel.
 * @param p (const u8*)
 * @param bpp (size_t) 3 or 4
 * @return (Parts)
 */
static inline Parts parts(const u8* p, size_t bpp) {
    typedef u8 Bytes __attribute__((vector_size(4)));
    Bytes b = {0};
    memcpy(&b, p, bpp);
    return __builtin_convertvector(b, Parts);
}

/**
 * Return a - b without its sign, part by part.
 * @param d (Parts) a - b
 * @return (Parts)
 */
static inline Parts size_of(Parts d) { return (d ^ (d >> 15)) - (d >> 15); }

/**
 * Undo the Paeth filter of a row, a pixel at a time, as each needs the one before: that adds the
 * neighbour that is nearest to left + above - corner. The first pixel is done.
 * @param cur (u8*)
 * @param up (const u8*)
 * @param n (size_t)
 * @param bpp (size_t) 3 or 4
 * @return (void)
 */
static inline void __attribute__((always_inline)) paeth_pixels(u8* cur, const u8* up, size_t n,
                                                               size_t bpp) {
    Parts a = parts(cur, bpp), c = parts(up, bpp);
    for (size_t i = bpp; i + bpp <= n; i += bpp) {
        const Parts b = parts(up + i, bpp), dc = b - c, dl = a - c;
        const Parts pa = size_of(dc), pb = size_of(dl), pc = size_of(dc + dl);
        const Parts left = (pa <= pb) & (pa <= pc), above = pb <= pc;
        const Parts best = (a & left) | (~left & ((b & above) | (c & ~above)));
        a                = (parts(cur + i, bpp) + best) & 255;
        const U8x8 out   = __builtin_shufflevector((U8x8)a, (U8x8)a, 0, 2, 4, 6, 0, 2, 4, 6);
        memcpy(cur + i, &out, bpp);
        c = b;
    }
}

/**
 * Undo a row filter in place; up is NULL in the first row, false for an unknown type.
 * @param type (int)
 * @param cur (u8*)
 * @param up (const u8*)
 * @param n (size_t)
 * @param bpp (size_t)
 * @return (bool)
 */
static bool unfilter(int type, u8* cur, const u8* up, size_t n, size_t bpp) {
    switch (type) {
    case 0:
        return true;
    case 1:
        for (size_t i = bpp; i < n; i++)
            cur[i] = (u8)(cur[i] + cur[i - bpp]);
        return true;
    case 2:
        if (up)
            for (size_t i = 0; i < n; i++)
                cur[i] = (u8)(cur[i] + up[i]);
        return true;
    case 3:
        for (size_t i = 0; i < n; i++)
            cur[i] = (u8)(cur[i] + (((i >= bpp ? cur[i - bpp] : 0) + (up ? up[i] : 0)) >> 1));
        return true;
    case 4:
        if (!up)
            return unfilter(1, cur, up, n, bpp);
        for (size_t i = 0; i < MIN(bpp, n); i++)
            cur[i] = (u8)(cur[i] + up[i]);
        if (bpp == 3 || bpp == 4) {
            if (bpp == 3)
                paeth_pixels(cur, up, n, 3);
            else
                paeth_pixels(cur, up, n, 4);
            return true;
        }
        for (size_t i = bpp; i < n; i++) {
            int a = cur[i - bpp], b = up[i], c = up[i - bpp];
            int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
            cur[i] = (u8)(cur[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
        }
        return true;
    }
    return false;
}

static const u8 pass_x0[7] = {0, 4, 0, 2, 0, 1, 0}, pass_y0[7] = {0, 0, 4, 0, 2, 0, 1},
                pass_dx[7] = {8, 8, 4, 4, 2, 2, 1}, pass_dy[7] = {8, 8, 8, 4, 4, 2, 2};

/**
 * Decodes one zlib stream to a new w x h surface. Damaged data keeps the rows before the damage;
 * NULL when there are none.
 * @param g (const Png*)
 * @param z (Str)
 * @param w (u32)
 * @param h (u32)
 * @return (Surface*)
 */
static Surface* decode_pixels(const Png* g, Str z, u32 w, u32 h) {
    size_t total = 0;
    int npass    = g->interlaced ? 7 : 1;
    if (w > 32767 || h > 32767)
        return NULL;
    for (int i = 0; i < npass; i++) {
        u32 pw = g->interlaced ? (w + pass_dx[i] - 1 - pass_x0[i]) / pass_dx[i] : w;
        u32 ph = g->interlaced ? (h + pass_dy[i] - 1 - pass_y0[i]) / pass_dy[i] : h;
        if (pw && ph)
            total += (row_bytes(g, pw) + 1) * ph;
    }
    if (z.n < 2)
        return NULL;
    Buf raw = {0};
    if (((u8)z.p[0] & 15) == 8)
        inflate_raw(str_sub(z, 2, z.n), &raw, total);
    Surface* s  = raw.n ? surface_new((int)w, (int)h) : NULL;
    u8* p       = (u8*)raw.p;
    size_t left = raw.n, bpp = (size_t)MAX(1, g->chans * g->depth / 8);
    u32 rows = 0;
    bool ok  = s != NULL;
    for (int i = 0; ok && i < npass; i++) {
        u32 dx = 1, dy = 1, x0 = 0, y0 = 0;
        if (g->interlaced) {
            dx = pass_dx[i];
            dy = pass_dy[i];
            x0 = pass_x0[i];
            y0 = pass_y0[i];
        }
        if (x0 >= w || y0 >= h)
            continue;
        u32 pw       = (w + dx - 1 - x0) / dx;
        size_t rb    = row_bytes(g, pw);
        const u8* up = NULL;
        for (u32 y = y0; y < h; y += dy) {
            if (left < rb + 1 || !unfilter(p[0], p + 1, up, rb, bpp)) {
                ok = false;
                break;
            }
            expand_row(g, p + 1, pw, s->px + (size_t)y * (size_t)s->stride + x0, dx);
            up = p + 1;
            p += rb + 1;
            left -= rb + 1;
            rows++;
        }
    }
    buf_free(&raw);
    if (s && !rows) {
        surface_free(s);
        s = NULL;
    }
    return s;
}

/**
 * Decompress an iCCP chunk and set up the colour transform.
 * @param g (Png*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void read_icc(Png* g, const Chunk* c) {
    const u8* z = memchr(c->p, 0, MIN(c->n, 80));
    if (!z || (size_t)(z + 2 - c->p) > c->n)
        return;
    Buf prof    = {0};
    g->have_icc = true;
    inflate_zlib(str_n((const char*)z + 2, c->n - (size_t)(z + 2 - c->p)), &prof, 4 << 20);
    if (prof.n)
        xf_icc(&g->xf, (const u8*)prof.p, prof.n, g->type == 0 || g->type == 4);
    buf_free(&prof);
}

/**
 * ImageMagick's way of carrying EXIF: a compressed text chunk with a hex dump "\nexif\n
 * LEN\nHEX...".
 * @param c (const Chunk*)
 * @return (int)
 */
static int read_raw_profile(const Chunk* c) {
    static const char key[] = "Raw profile type exif";
    int res                 = 1;
    if (c->n < sizeof key + 2 || memcmp(c->p, key, sizeof key))
        return 1;
    Buf t = {0}, bin = {0};
    if (inflate_zlib(str_n((const char*)c->p + sizeof key + 1, c->n - sizeof key - 1), &t,
                     1 << 20)) {
        size_t i = 0;
        for (int nl = 0; i < t.n && nl < 3; i++)
            nl += t.p[i] == '\n';
        int hi = -1;
        for (; i < t.n; i++) {
            int v = ch_hex(t.p[i]);
            if (v < 0)
                continue;
            if (hi < 0)
                hi = v;
            else {
                buf_putc(&bin, (char)(hi << 4 | v));
                hi = -1;
            }
        }
        size_t skip = bin.n > 6 && !memcmp(bin.p, "Exif\0\0", 6) ? 6 : 0;
        if (bin.n)
            res = exif_orientation((const u8*)bin.p + skip, bin.n - skip);
    }
    buf_free(&t);
    buf_free(&bin);
    return res;
}

/**
 * Copy or blend a frame onto the canvas, as its blend operation says.
 * @param canvas (Surface*)
 * @param f (const Surface*)
 * @param c (const FrameCtl*)
 * @return (void)
 */
static void draw_frame(Surface* canvas, const Surface* f, const FrameCtl* c) {
    for (u32 y = 0; y < c->h; y++) {
        u32* d       = canvas->px + (size_t)(c->y + y) * (size_t)canvas->stride + c->x;
        const u32* s = f->px + (size_t)y * (size_t)f->stride;
        if (!c->blend)
            memcpy(d, s, (size_t)c->w * 4);
        else
            for (u32 x = 0; x < c->w; x++)
                d[x] = blend_over(d[x], s[x]);
    }
}

/**
 * Copy the frame's rectangle from s to d, or clear it when s is NULL.
 * @param d (Surface*)
 * @param s (const Surface*)
 * @param c (const FrameCtl*)
 * @return (void)
 */
static void copy_rect(Surface* d, const Surface* s, const FrameCtl* c) {
    for (u32 y = c->y; y < c->y + c->h; y++) {
        u32* o = d->px + (size_t)y * (size_t)d->stride + c->x;
        if (s)
            memcpy(o, s->px + (size_t)y * (size_t)s->stride + c->x, (size_t)c->w * 4);
        else
            memset(o, 0, (size_t)c->w * 4);
    }
}

typedef struct Player {
    Anim anim;
    Surface *canvas, *saved;
    bool on;
} Player;

/**
 * Composites the frame gathered in z. Returns false when the animation has to stop here.
 * @param pl (Player*)
 * @param g (const Png*)
 * @param c (const FrameCtl*)
 * @param z (Str)
 * @return (bool)
 */
static bool finish_frame(Player* pl, const Png* g, const FrameCtl* c, Str z) {
    if (!anim_work(&pl->anim, (u64)c->w * c->h))
        return false;
    Surface* f = decode_pixels(g, z, c->w, c->h);
    if (!f)
        return false;
    bool first  = pl->anim.im->nframes == 0, ok;
    int dispose = first && c->dispose == 2 ? 1 : c->dispose;
    if (dispose == 2) {
        if (!pl->saved)
            pl->saved = surface_new(pl->canvas->w, pl->canvas->h);
        if (!pl->saved) {
            surface_free(f);
            return false;
        }
        copy_rect(pl->saved, pl->canvas, c);
    }
    draw_frame(pl->canvas, f, c);
    surface_free(f);
    ok = anim_push(&pl->anim, &pl->canvas, c->delay);
    if (dispose)
        copy_rect(pl->canvas, dispose == 2 ? pl->saved : NULL, c);
    return ok;
}

/**
 * Parse an fcTL chunk; false when damaged or outside of the image.
 * @param g (const Png*)
 * @param c (const Chunk*)
 * @param f (FrameCtl*)
 * @return (bool)
 */
static bool read_fctl(const Png* g, const Chunk* c, FrameCtl* f) {
    if (c->n < 26 || !c->crc_ok)
        return false;
    const u8* p = c->p;
    f->w        = rd32be(p + 4);
    f->h        = rd32be(p + 8);
    f->x        = rd32be(p + 12);
    f->y        = rd32be(p + 16);
    u32 num = rd16be(p + 20), den = rd16be(p + 22);
    f->delay   = 1000.0f * (f32)num / (f32)(den ? den : 100);
    f->dispose = p[24];
    f->blend   = p[25];
    return f->w && f->h && f->w <= g->w && f->h <= g->h && f->x <= g->w - f->w &&
           f->y <= g->h - f->h && f->dispose < 3 && f->blend < 2;
}

typedef struct Load {
    Png g;
    size_t size;
    Buf z;
    Str still;
    Player pl;
    FrameCtl fc;
    Surface* base;
    bool have_fc, seen_idat, idat_done, bad;
    int orient, plays;
    f64 gamma;
    u32 seq;
} Load;

/**
 * Collect an IDAT chunk; false when the palette it needs is missing.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (bool)
 */
static bool take_idat(Load* l, const Chunk* c) {
    Png* g = &l->g;
    if (l->seen_idat) {
        if (l->still.n) {
            buf_puts(&l->z, l->still);
            l->still.n = 0;
        }
        buf_put(&l->z, c->p, c->n);
        return true;
    }
    if (g->type == 3 && !g->npal)
        return false;
    if (!g->have_icc && !g->have_srgb && !g->have_cicp && l->gamma > 0)
        xf_gamma(&g->xf, l->gamma);
    build_lut(g);
    l->seen_idat = true;
    l->still     = str_n((const char*)c->p, c->n);
    return true;
}

/**
 * Decode the collected IDAT data; false when the rest of the file is not needed.
 * @param l (Load*)
 * @return (bool)
 */
static bool end_idat(Load* l) {
    l->idat_done = true;
    Str px       = l->still.n ? l->still : buf_str(&l->z);
    if (!l->pl.on || !l->have_fc || !finish_frame(&l->pl, &l->g, &l->fc, px)) {
        l->base = decode_pixels(&l->g, px, l->g.w, l->g.h);
        if (!l->pl.on || l->have_fc)
            return false;
    }
    l->z.n     = 0;
    l->have_fc = false;
    return true;
}

/**
 * Read a PLTE chunk, which is an error when it does not fit the bit depth.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void read_palette(Load* l, const Chunk* c) {
    Png* g = &l->g;
    if (l->seen_idat || g->type != 3)
        return;
    if (!c->crc_ok || c->n % 3 || !c->n || c->n / 3 > 1u << g->depth) {
        l->bad = true;
        return;
    }
    g->npal = (int)c->n / 3;
    for (int i = 0; i < g->npal; i++) {
        memcpy(g->pal[i], c->p + 3 * i, 3);
        g->pal[i][3] = 255;
    }
}

/**
 * Read a tRNS chunk: alpha for palette entries, or the colour that is transparent.
 * @param g (Png*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void read_transparency(Png* g, const Chunk* c) {
    if (g->type == 3)
        for (u32 i = 0; i < c->n && i < 256; i++)
            g->pal[i][3] = c->p[i];
    else if (g->type != 4 && g->type != 6 && c->n >= 2 * (u32)g->chans) {
        g->has_key = true;
        for (int i = 0; i < g->chans; i++)
            g->key[i] = rd16be(c->p + 2 * i) & ((1u << g->depth) - 1);
    }
}

/**
 * Read a chunk that says how to interpret the pixels; these count only before the first IDAT.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void metadata_chunk(Load* l, const Chunk* c) {
    Png* g = &l->g;
    switch (c->type) {
    case TYPE('t', 'R', 'N', 'S'):
        read_transparency(g, c);
        break;
    case TYPE('g', 'A', 'M', 'A'):
        if (c->n == 4)
            l->gamma = rd32be(c->p) / 100000.0;
        break;
    case TYPE('s', 'R', 'G', 'B'):
        if (!g->have_icc)
            g->have_srgb = true;
        break;
    case TYPE('i', 'C', 'C', 'P'):
        if (!g->have_icc && !g->have_srgb && !g->have_cicp)
            read_icc(g, c);
        break;
    case TYPE('c', 'I', 'C', 'P'):
        if (c->n == 4 && c->p[2] == 0 && c->p[3] == 1) {
            g->have_cicp = true;
            xf_cicp(&g->xf, c->p[0], c->p[1]);
        }
        break;
    case TYPE('e', 'X', 'I', 'f'):
        if (l->orient == 1)
            l->orient = exif_orientation(c->p, c->n);
        break;
    case TYPE('z', 'T', 'X', 't'):
        if (l->orient == 1)
            l->orient = read_raw_profile(c);
        break;
    }
}

/**
 * Start an animation at its acTL chunk, unless there is no room for two frames.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void start_animation(Load* l, const Chunk* c) {
    const Png* g = &l->g;
    if (l->seen_idat || l->pl.on || c->n != 8 || !rd32be(c->p) ||
        (u64)g->w * g->h * 8 > ANIM_BUDGET)
        return;
    l->pl.canvas = surface_new((int)g->w, (int)g->h);
    if (!l->pl.canvas) {
        l->bad = true;
        return;
    }
    anim_init(&l->pl.anim, (int)g->w, (int)g->h, l->size);
    l->pl.on = true;
    l->plays = (int)MIN(rd32be(c->p + 4), INT32_MAX);
}

/**
 * Finish the frame before an fcTL chunk and read the control data of the next one.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void next_frame(Load* l, const Chunk* c) {
    const Png* g = &l->g;
    FrameCtl* fc = &l->fc;
    if (l->idat_done && l->have_fc && !finish_frame(&l->pl, g, fc, buf_str(&l->z))) {
        l->have_fc = false;
        l->bad     = true;
        return;
    }
    l->z.n     = 0;
    l->have_fc = c->n == 26 && rd32be(c->p) == l->seq++ && read_fctl(g, c, fc);
    if (l->have_fc && !l->seen_idat)
        l->have_fc = !fc->x && !fc->y && fc->w == g->w && fc->h == g->h;
    if (!l->have_fc)
        l->bad = l->seen_idat;
}

/**
 * Collect the data of an fdAT chunk; a wrong sequence number ends the animation.
 * @param l (Load*)
 * @param c (const Chunk*)
 * @return (void)
 */
static void take_fdat(Load* l, const Chunk* c) {
    if (!l->have_fc || !l->idat_done || c->n < 4)
        return;
    if (rd32be(c->p) != l->seq++) {
        l->have_fc = false;
        l->bad     = true;
        return;
    }
    buf_put(&l->z, c->p + 4, c->n - 4);
}

/**
 * Read chunks until the end, an error, or until nothing more is needed.
 * @param l (Load*)
 * @param p (const u8*)
 * @param end (const u8*)
 * @return (void)
 */
static void read_chunks(Load* l, const u8* p, const u8* end) {
    for (Chunk c; !l->bad && next_chunk(&p, end, &c);) {
        bool idat = c.type == TYPE('I', 'D', 'A', 'T');
        if (l->seen_idat && !l->idat_done && !idat && !end_idat(l))
            return;
        if (idat) {
            if (!l->idat_done && !take_idat(l, &c))
                return;
        } else if (c.type == TYPE('I', 'E', 'N', 'D')) {
            return;
        } else if (c.type == TYPE('P', 'L', 'T', 'E')) {
            read_palette(l, &c);
        } else if (c.type == TYPE('f', 'd', 'A', 'T')) {
            if (l->pl.on)
                take_fdat(l, &c);
        } else if (!c.crc_ok) {
            continue;
        } else if (c.type == TYPE('a', 'c', 'T', 'L')) {
            start_animation(l, &c);
        } else if (c.type == TYPE('f', 'c', 'T', 'L')) {
            if (l->pl.on)
                next_frame(l, &c);
        } else if (!l->seen_idat) {
            metadata_chunk(l, &c);
        }
    }
}

/**
 * Decode what was gathered when the chunks ended, which may be inside the image data.
 * @param l (Load*)
 * @return (void)
 */
static void finish_pending(Load* l) {
    if (l->seen_idat && !l->idat_done) {
        Str px = l->still.n ? l->still : buf_str(&l->z);
        if (l->pl.on && l->have_fc)
            finish_frame(&l->pl, &l->g, &l->fc, px);
        else
            l->base = decode_pixels(&l->g, px, l->g.w, l->g.h);
    } else if (l->pl.on && l->have_fc && l->idat_done && l->z.n) {
        finish_frame(&l->pl, &l->g, &l->fc, buf_str(&l->z));
    }
}

/**
 * Turn all frames of an image upright; frees it and returns NULL when memory runs out.
 * @param im (Image*)
 * @param orient (int)
 * @return (Image*)
 */
static Image* orient_frames(Image* im, int orient) {
    for (int i = 0; i < im->nframes; i++) {
        Surface* s      = surface_orient(im->frames[i].s, orient);
        im->frames[i].s = s;
        if (!s) {
            image_free(im);
            return NULL;
        }
        im->w = s->w;
        im->h = s->h;
    }
    im->orientation = orient;
    return im;
}

/**
 * Decode a PNG or APNG; damaged files give what is good, NULL when that is nothing.
 * @param d (Str)
 * @return (Image*)
 */
Image* png_decode(Str d) {
    Load* l    = xcalloc(1, sizeof *l);
    Image* res = NULL;
    l->size    = d.n;
    l->orient  = 1;
    if (!read_header(d, &l->g) || !image_plausible(l->g.w, l->g.h, d.n)) {
        free(l);
        return NULL;
    }
    read_chunks(l, (const u8*)d.p + 33, (const u8*)d.p + d.n);
    finish_pending(l);
    if (l->pl.on) {
        res = anim_done(&l->pl.anim);
        if (res)
            res->loops = l->plays;
        surface_free(l->pl.canvas);
        if (l->pl.saved)
            surface_free(l->pl.saved);
    }
    if (res && l->base)
        surface_free(l->base);
    else if (l->base)
        res = image_single(l->base);
    if (res && l->orient > 1)
        res = orient_frames(res, l->orient);
    buf_free(&l->z);
    free(l);
    return res;
}

/**
 * Append a chunk with its length and CRC.
 * @param out (Buf*)
 * @param type (const char*)
 * @param data (Str)
 * @return (void)
 */
static void put_chunk(Buf* out, const char* type, Str data) {
    u8 n[4] = {(u8)(data.n >> 24), (u8)(data.n >> 16), (u8)(data.n >> 8), (u8)data.n};
    buf_put(out, n, 4);
    size_t at = out->n;
    buf_put(out, type, 4);
    buf_puts(out, data);
    u32 c = crc32_ieee(0, out->p + at, data.n + 4);
    buf_put(out, (u8[]){(u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), (u8)c}, 4);
}

/**
 * Applies filter f of row cur into o; returns the sum of absolute residuals, the usual guess at
 * compressibility.
 * @param f (int)
 * @param cur (const u8*)
 * @param up (const u8*)
 * @param n (size_t)
 * @param bpp (size_t)
 * @param o (u8*)
 * @return (u32)
 */
static u32 filter_row(int f, const u8* cur, const u8* up, size_t n, size_t bpp, u8* o) {
    u32 sum = 0;
    for (size_t i = 0; i < n; i++) {
        int a = i >= bpp ? cur[i - bpp] : 0, b = up[i], c = i >= bpp ? up[i - bpp] : 0, pred = 0;
        switch (f) {
        case 1:
            pred = a;
            break;
        case 2:
            pred = b;
            break;
        case 3:
            pred = (a + b) >> 1;
            break;
        case 4: {
            int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
            pred = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
        }
        o[i] = (u8)(cur[i] - pred);
        sum += (u32)abs((i8)o[i]);
    }
    return sum;
}

struct PngWriter {
    int w, h, y;
    bool alpha;
    u32 sum;
    size_t row;
    u8 *cur, *up, *trial, *best;
    Buf raw, z;
};

/**
 * Unpack a row of premultiplied pixels.
 * @param p (const u32*)
 * @param w (int)
 * @param alpha (bool) also write how opaque they are
 * @param o (u8*)
 * @return (void)
 */
static void unpack_row(const u32* p, int w, bool alpha, u8* o) {
    for (int x = 0; x < w; x++) {
        u32 v = p[x], a = v >> 24, r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
        if (a != 255) {
            if (!a)
                r = g = b = 0;
            else {
                r = MIN(255, (r * 255 + a / 2) / a);
                g = MIN(255, (g * 255 + a / 2) / a);
                b = MIN(255, (b * 255 + a / 2) / a);
            }
        }
        *o++ = (u8)r;
        *o++ = (u8)g;
        *o++ = (u8)b;
        if (alpha)
            *o++ = (u8)a;
    }
}

/**
 * Append the row in p->cur, with the filter that suits it best, to the bytes to compress.
 * @param p (PngWriter*)
 * @return (void)
 */
static void put_row(PngWriter* p) {
    u32 low  = UINT32_MAX;
    int pick = 0;
    for (int f = 0; f < 5 && low; f++) {
        u32 sum = filter_row(f, p->cur, p->up, p->row, p->alpha ? 4 : 3, p->trial);
        if (sum < low) {
            low      = sum;
            pick     = f;
            u8* t    = p->best;
            p->best  = p->trial;
            p->trial = t;
        }
    }
    buf_putc(&p->raw, (char)pick);
    buf_put(&p->raw, p->best, p->row);
    u8* t  = p->cur;
    p->cur = p->up;
    p->up  = t;
}

/**
 * Begin a PNG of RGB or RGBA pixels and append its header.
 * @param w (int) from 1
 * @param h (int) from 1
 * @param alpha (bool)
 * @param out (Buf*)
 * @return (PngWriter*) for png_writer_free
 */
PngWriter* png_writer_new(int w, int h, bool alpha, Buf* out) {
    PngWriter* p = xcalloc(1, sizeof *p);
    p->w         = w;
    p->h         = h;
    p->alpha     = alpha;
    p->sum       = 1;
    p->row       = (size_t)w * (alpha ? 4 : 3);
    p->cur       = xcalloc(1, p->row);
    p->up        = xcalloc(1, p->row);
    p->trial     = xmalloc(p->row);
    p->best      = xmalloc(p->row);
    u8 head[13]  = {(u8)(w >> 24),
                    (u8)(w >> 16),
                    (u8)(w >> 8),
                    (u8)w,
                    (u8)(h >> 24),
                    (u8)(h >> 16),
                    (u8)(h >> 8),
                    (u8)h,
                    8,
                   alpha ? 6 : 2,
                    0,
                    0,
                    0};
    buf_put(out, png_sig, 8);
    put_chunk(out, "IHDR", str_n((char*)head, 13));
    put_chunk(out, "sRGB", S("\0"));
    return p;
}

/**
 * Append the next rows, and the end of the file after the last one.
 * @param p (PngWriter*)
 * @param s (const Surface*) as wide as the picture
 * @param n (int) how many of its rows, from the top
 * @param out (Buf*)
 * @return (void)
 */
void png_writer_rows(PngWriter* p, const Surface* s, int n, Buf* out) {
    n = MIN(MIN(n, s->h), p->h - p->y);
    if (n <= 0 || s->w < p->w)
        return;
    p->raw.n = p->z.n = 0;
    buf_reserve(&p->raw, (p->row + 1) * (size_t)n);
    for (int y = 0; y < n; y++) {
        unpack_row(s->px + (size_t)y * (size_t)s->stride, p->w, p->alpha, p->cur);
        put_row(p);
    }
    if (!p->y)
        buf_put(&p->z, "\x78\x9C", 2);
    p->y += n;
    p->sum = adler32_more(p->sum, p->raw.p, p->raw.n);
    deflate_piece(buf_str(&p->raw), p->y == p->h, &p->z);
    if (p->y == p->h)
        buf_put(&p->z,
                (u8[]){(u8)(p->sum >> 24), (u8)(p->sum >> 16), (u8)(p->sum >> 8), (u8)p->sum}, 4);
    put_chunk(out, "IDAT", buf_str(&p->z));
    if (p->y == p->h)
        put_chunk(out, "IEND", (Str){0});
}

/**
 * Free a writer, whether its picture is complete or not.
 * @param p (PngWriter*) or NULL
 * @return (void)
 */
void png_writer_free(PngWriter* p) {
    if (!p)
        return;
    free(p->cur);
    free(p->up);
    free(p->trial);
    free(p->best);
    buf_free(&p->raw);
    buf_free(&p->z);
    free(p);
}

/**
 * Append s as an RGB or RGBA PNG; false when it is empty or too large.
 * @param s (const Surface*)
 * @param out (Buf*)
 * @return (bool)
 */
bool png_encode(const Surface* s, Buf* out) {
    if (!s || s->w < 1 || s->h < 1)
        return false;
    bool alpha = false;
    for (int y = 0; y < s->h && !alpha; y++)
        for (int x = 0; x < s->w; x++)
            if (s->px[(size_t)y * (size_t)s->stride + (size_t)x] >> 24 != 255) {
                alpha = true;
                break;
            }
    if ((size_t)s->w * (alpha ? 4 : 3) * (size_t)s->h > (size_t)3 << 30)
        return false;
    PngWriter* p = png_writer_new(s->w, s->h, alpha, out);
    png_writer_rows(p, s, s->h, out);
    png_writer_free(p);
    return true;
}
