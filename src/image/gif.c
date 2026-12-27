#include "imgutil.h"

enum { MAX_CODES = 4096 };

typedef struct Rd {
    const u8 *p, *end;
} Rd;

/**
 * Return the number of bytes behind the cursor.
 * @param r (const Rd*)
 * @return (size_t)
 */
static size_t rd_left(const Rd* r) { return (size_t)(r->end - r->p); }

/**
 * Appends the data sub-blocks at the cursor to out (or skips them).
 * @param r (Rd*)
 * @param out (Buf*)
 * @return (void)
 */
static void sub_blocks(Rd* r, Buf* out) {
    while (r->p < r->end) {
        size_t n = *r->p++;
        if (!n)
            return;
        n = MIN(n, rd_left(r));
        if (out)
            buf_put(out, r->p, n);
        r->p += n;
    }
}

/**
 * Decodes up to max pixels; returns how many there are.
 * @param p (const u8*)
 * @param n (size_t)
 * @param min_bits (int)
 * @param out (u8*)
 * @param max (size_t)
 * @return (size_t)
 */
static size_t lzw(const u8* p, size_t n, int min_bits, u8* out, size_t max) {
    u16 prefix[MAX_CODES];
    u8 suffix[MAX_CODES], first[MAX_CODES];
    u16 length[MAX_CODES];
    u32 clear = 1u << min_bits, eoi = clear + 1, next = clear + 2, acc = 0;
    int bits = min_bits + 1, have = 0;
    i32 prev  = -1;
    size_t at = 0, i = 0;
    for (u32 c = 0; c < clear; c++) {
        suffix[c] = first[c] = (u8)c;
        prefix[c]            = 0;
        length[c]            = 1;
    }
    while (at < max) {
        while (have < bits) {
            if (i >= n)
                return at;
            acc |= (u32)p[i++] << have;
            have += 8;
        }
        u32 code = acc & ((1u << bits) - 1);
        acc >>= bits;
        have -= bits;
        if (code == clear) {
            next = clear + 2;
            bits = min_bits + 1;
            prev = -1;
            continue;
        }
        if (code == eoi)
            return at;
        if (prev < 0) {
            if (code >= clear)
                return at;
            out[at++] = (u8)code;
            prev      = (i32)code;
            continue;
        }
        if (code > next || (code == next && next >= MAX_CODES))
            return at;
        u8 lead = first[code == next ? (u32)prev : code];
        if (next < MAX_CODES) {
            prefix[next] = (u16)prev;
            suffix[next] = lead;
            first[next]  = first[prev];
            length[next] = (u16)(length[prev] + 1);
            next++;
            if (next == 1u << bits && bits < 12)
                bits++;
        }
        size_t len = length[code];
        u32 c      = code;
        for (size_t k = len; k--; c = prefix[c])
            if (at + k < max)
                out[at + k] = suffix[c];
        at   = MIN(at + len, max);
        prev = (i32)code;
    }
    return at;
}

typedef struct Gif {
    Rd r;
    u32 sw, sh;
    u32 global[256], local[256];
    int nglobal;
    int dispose, trans;
    f32 delay;
    int loops;
    Anim anim;
    Surface *canvas, *saved;
} Gif;

/**
 * Read n RGB entries into pal; false when the file ends before.
 * @param r (Rd*)
 * @param n (int)
 * @param pal (u32*)
 * @return (bool)
 */
static bool read_palette(Rd* r, int n, u32* pal) {
    if (rd_left(r) < 3 * (size_t)n)
        return false;
    for (int i = 0; i < n; i++, r->p += 3)
        pal[i] = pack_rgb(r->p[0], r->p[1], r->p[2]);
    return true;
}

/**
 * Read a graphic control or loop count extension and skip any other.
 * @param g (Gif*)
 * @return (void)
 */
static void extension(Gif* g) {
    if (!rd_left(&g->r))
        return;
    int kind    = *g->r.p++;
    const u8* p = g->r.p;
    size_t left = rd_left(&g->r);
    if (kind == 0xF9 && left >= 5 && p[0] >= 4) {
        int d      = p[1] >> 2 & 7;
        g->dispose = d == 2 ? 2 : d == 3 || d == 4 ? 3 : 0;
        g->delay   = 10.0f * (f32)rd16le(p + 2);
        g->trans   = p[1] & 1 ? p[4] : -1;
    } else if (kind == 0xFF && left >= 16 && p[0] == 11 &&
               (!memcmp(p + 1, "NETSCAPE2.0", 11) || !memcmp(p + 1, "ANIMEXTS1.0", 11))) {
        if (p[12] >= 3 && (p[13] & 7) == 1) {
            u32 n    = rd16le(p + 14);
            g->loops = n ? (int)n + 1 : 0;
        }
    }
    sub_blocks(&g->r, NULL);
}

/**
 * Copy a rectangle of s into d, or clear it to transparent when s is NULL.
 * @param d (Surface*)
 * @param s (const Surface*)
 * @param x0 (int)
 * @param y0 (int)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
static void save_or_clear(Surface* d, const Surface* s, int x0, int y0, int w, int h) {
    for (int y = y0; y < y0 + h; y++) {
        u32* o = d->px + (size_t)y * (size_t)d->stride + x0;
        if (s)
            memcpy(o, s->px + (size_t)y * (size_t)s->stride + x0, (size_t)w * 4);
        else
            memset(o, 0, (size_t)w * 4);
    }
}

typedef struct Rows {
    const u8* px;
    size_t n;
    u32 w, h;
    int cx, cy, cw, ch;
    bool interlaced;
} Rows;

/**
 * Draw the rows of a frame, in interlaced order when asked; a colour of 0 leaves the canvas.
 * @param canvas (Surface*)
 * @param r (const Rows*)
 * @param lut (const u32*)
 * @return (void)
 */
static void draw_rows(Surface* canvas, const Rows* r, const u32* lut) {
    static const u8 start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
    int pass = 0;
    u32 y    = 0;
    for (size_t row = 0; row * r->w < r->n; row++) {
        if (r->interlaced) {
            while (y >= r->h && pass < 3)
                y = start[++pass];
        }
        if ((int)y < r->ch) {
            const u8* s = r->px + row * r->w;
            u32* o      = canvas->px + (size_t)(r->cy + (int)y) * (size_t)canvas->stride + r->cx;
            size_t n    = MIN((size_t)r->cw, r->n - row * r->w);
            for (size_t x = 0; x < n; x++) {
                u32 c = lut[s[x]];
                if (c)
                    o[x] = c;
            }
        }
        y += r->interlaced ? step[pass] : 1;
    }
}

/**
 * Create the canvas; a first frame that sticks out enlarges it.
 * @param g (Gif*)
 * @param right (u32)
 * @param bottom (u32)
 * @param file_size (size_t)
 * @return (bool)
 */
static bool start_canvas(Gif* g, u32 right, u32 bottom, size_t file_size) {
    g->sw = MAX(g->sw, right);
    g->sh = MAX(g->sh, bottom);
    if (!image_plausible(g->sw, g->sh, file_size))
        return false;
    g->canvas = surface_new((int)g->sw, (int)g->sh);
    if (!g->canvas)
        return false;
    anim_init(&g->anim, (int)g->sw, (int)g->sh, file_size);
    return true;
}

/**
 * Decode one image block, composite it, store the frame and dispose; false to stop.
 * @param g (Gif*)
 * @param file_size (size_t)
 * @return (bool)
 */
static bool frame(Gif* g, size_t file_size) {
    Rd* r = &g->r;
    if (rd_left(r) < 9)
        return false;
    u32 x0 = rd16le(r->p), y0 = rd16le(r->p + 2), w = rd16le(r->p + 4), h = rd16le(r->p + 6);
    int flags = r->p[8];
    r->p += 9;
    if (!w)
        w = g->sw;
    if (!h)
        h = g->sh;
    const u32* pal = g->global;
    int npal       = g->nglobal;
    if (flags & 0x80) {
        npal = 2 << (flags & 7);
        if (!read_palette(r, npal, g->local))
            return false;
        pal = g->local;
    }
    if (!rd_left(r))
        return false;
    int min_bits = *r->p++;
    if (!g->canvas && !start_canvas(g, x0 + w, y0 + h, file_size))
        return false;
    Buf data = {0};
    sub_blocks(r, &data);
    bool ok = min_bits >= 1 && min_bits <= 8 && w && h && anim_work(&g->anim, (u64)w * h);

    size_t area = (size_t)w * h, most = MIN(area, data.n * 8 / 2 * (size_t)MAX_CODES), got = 0;
    u8* px = ok ? xmalloc(MAX(most, 1)) : NULL;
    if (ok)
        got = lzw((const u8*)data.p, data.n, min_bits, px, most);
    buf_free(&data);
    if (!got && !g->anim.im->nframes)
        ok = false;
    if (ok) {
        int cx = (int)MIN(x0, g->sw), cy = (int)MIN(y0, g->sh), cw = (int)MIN(w, g->sw - (u32)cx),
            ch = (int)MIN(h, g->sh - (u32)cy);
        if (g->dispose == 3 && g->anim.cap > 1) {
            if (!g->saved)
                g->saved = surface_new((int)g->sw, (int)g->sh);
            if (g->saved)
                save_or_clear(g->saved, g->canvas, cx, cy, cw, ch);
        }
        u32 lut[256] = {0};
        for (int i = 0; i < npal; i++)
            if (i != g->trans)
                lut[i] = pal[i];
        draw_rows(g->canvas, &(Rows){px, got, w, h, cx, cy, cw, ch, flags & 0x40}, lut);
        ok = anim_push(&g->anim, &g->canvas, g->delay);
        if (ok && g->dispose == 2)
            save_or_clear(g->canvas, NULL, cx, cy, cw, ch);
        if (ok && g->dispose == 3 && g->saved)
            save_or_clear(g->canvas, g->saved, cx, cy, cw, ch);
    }
    free(px);
    g->dispose = 0;
    g->trans   = -1;
    g->delay   = 0;
    return ok;
}

/**
 * Decode a GIF with all frames; NULL without a usable frame.
 * @param d (Str)
 * @return (Image*)
 */
Image* gif_decode(Str d) {
    if (d.n < 13)
        return NULL;
    Gif* g      = xcalloc(1, sizeof *g);
    const u8* p = (const u8*)d.p;
    g->r        = (Rd){p + 13, p + d.n};
    g->sw       = rd16le(p + 6);
    g->sh       = rd16le(p + 8);
    g->trans    = -1;
    g->loops    = 1;
    bool ok     = true;
    if (p[10] & 0x80) {
        g->nglobal = 2 << (p[10] & 7);
        ok         = read_palette(&g->r, g->nglobal, g->global);
    }
    while (ok && rd_left(&g->r)) {
        int b = *g->r.p++;
        if (b == 0x3B)
            break;
        if (b == 0x21)
            extension(g);
        else if (b == 0x2C)
            ok = frame(g, d.n);
    }
    Image* im = NULL;
    if (g->anim.im) {
        im = anim_done(&g->anim);
        if (im)
            im->loops = g->loops;
        surface_free(g->canvas);
        if (g->saved)
            surface_free(g->saved);
    }
    free(g);
    return im;
}
