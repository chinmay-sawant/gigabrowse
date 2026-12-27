#include "av1.h"

enum { GRAIN_W = 82, GRAIN_H = 73, STRIPE_H = 34 };

typedef struct Noise {
    const Av1Grain* g;
    u32 random;
    int depth, low, high;
    int ss_x, ss_y;
    i16 grain[3][GRAIN_H][GRAIN_W];
    u8 lut[3][257];
} Noise;

/**
 * Return the next random number of n bits.
 * @param k (Noise*)
 * @param n (int)
 * @return (int)
 */
static int next_random(Noise* k, int n) {
    const u32 r   = k->random;
    const u32 bit = (r ^ r >> 1 ^ r >> 3 ^ r >> 12) & 1;
    k->random     = r >> 1 | bit << 15;
    return (int)(k->random >> (16 - n) & ((1u << n) - 1));
}

/**
 * Divide by a power of two, rounded up from the middle.
 * @param x (int)
 * @param n (int)
 * @return (int)
 */
static int round_down(int x, int n) { return n ? (x + (1 << (n - 1))) >> n : x; }

/**
 * Make the grain of a plane from which all of it is cut.
 * @param k (Noise*)
 * @param plane (int)
 * @return (void)
 */
static void make_grain(Noise* k, int plane) {
    static const u16 seeds[3] = {0, 0xb524, 0x49d8};
    const Av1Grain* g         = k->g;
    const int w = plane && k->ss_x ? 44 : GRAIN_W, h = plane && k->ss_y ? 38 : GRAIN_H;
    const bool used = g->n[plane] || (plane && g->chroma_from_luma);
    const int shift = 12 - k->depth + g->scale_shift;
    if (!used)
        return;
    k->random = g->seed ^ seeds[plane];
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            k->grain[plane][y][x] = (i16)round_down(av1_gauss[next_random(k, 11)], shift);
    for (int y = 3; y < h; y++)
        for (int x = 3; x < w - 3; x++) {
            int sum = 0, at = 0;
            for (int dy = -g->lag; dy <= 0; dy++)
                for (int dx = -g->lag; dx <= g->lag && (dy || dx); dx++)
                    sum += k->grain[plane][y + dy][x + dx] * g->ar[plane][at++];
            if (plane && g->n[0]) {
                int luma = 0;
                for (int i = 0; i <= k->ss_y; i++)
                    for (int j = 0; j <= k->ss_x; j++)
                        luma +=
                            k->grain[0][((y - 3) << k->ss_y) + 3 + i][((x - 3) << k->ss_x) + 3 + j];
                sum += round_down(luma, k->ss_x + k->ss_y) * g->ar[plane][at];
            }
            const int v           = k->grain[plane][y][x] + round_down(sum, g->shift);
            k->grain[plane][y][x] = (i16)CLAMP(v, k->low, k->high);
        }
}

/**
 * Fill the table that says how strong the grain is for a value.
 * @param k (Noise*)
 * @param plane (int)
 * @return (void)
 */
static void make_lut(Noise* k, int plane) {
    const int from = plane && k->g->chroma_from_luma ? 0 : plane, n = k->g->n[from];
    const u8 *x = k->g->x[from], *y = k->g->y[from];
    u8* o = k->lut[plane];
    if (!n)
        return;
    memset(o, y[0], x[0]);
    for (int i = 0; i + 1 < n; i++) {
        const int dx = x[i + 1] - x[i], delta = (y[i + 1] - y[i]) * ((65536 + (dx >> 1)) / dx);
        for (int j = 0; j < dx; j++)
            o[x[i] + j] = (u8)(y[i] + ((j * delta + 32768) >> 16));
    }
    memset(o + x[n - 1], y[n - 1], (size_t)(257 - x[n - 1]));
}

/**
 * Return how strong the grain is for a sample.
 * @param k (const Noise*)
 * @param plane (int)
 * @param v (int)
 * @return (int)
 */
static inline int strength(const Noise* k, int plane, int v) {
    const int up = k->depth - 8, x = v >> up, rest = v - (x << up);
    const u8* l = k->lut[plane];
    return up && x < 255 ? l[x] + round_down((l[x + 1] - l[x]) * rest, up) : l[x];
}

/**
 * Mix the grain of two patches where they overlap; i: how far into the second.
 * @param k (const Noise*)
 * @param old (int)
 * @param new (int)
 * @param i (int)
 * @param ss (int)
 * @return (int)
 */
static int mix(const Noise* k, int old, int new, int i, int ss) {
    const int v = ss ? old * 23 + new * 22 : i ? old * 17 + new * 27 : old * 27 + new * 17;
    const int r = round_down(v, 5);
    return CLAMP(r, k->low, k->high);
}

/**
 * Lay the patches of 32 rows of luma side by side; w: of the plane.
 * @param k (Noise*)
 * @param plane (int)
 * @param number (int)
 * @param w (int)
 * @param luma_w (int)
 * @param o (i16*)
 * @return (void)
 */
static void lay_stripe(Noise* k, int plane, int number, int w, int luma_w, i16* o) {
    const int ss_x = plane ? k->ss_x : 0, ss_y = plane ? k->ss_y : 0;
    k->random = k->g->seed;
    k->random ^= (u32)((number * 37 + 178) & 255) << 8;
    k->random ^= (u32)((number * 173 + 105) & 255);
    for (int x = 0; x < (luma_w + 1) / 2; x += 16) {
        const int r = next_random(k, 8), dx = r >> 4, dy = r & 15;
        const int from_x = ss_x ? 6 + dx : 9 + dx * 2, from_y = ss_y ? 6 + dy : 9 + dy * 2;
        const int at = ss_x ? x : x * 2;
        for (int i = 0; i < STRIPE_H >> ss_y; i++)
            for (int j = 0; j < STRIPE_H >> ss_x && at + j < w; j++) {
                int v   = k->grain[plane][from_y + i][from_x + j];
                i16* to = o + i * w + at + j;
                if (j < 2 >> ss_x && k->g->overlap && x > 0)
                    v = mix(k, *to, v, j, ss_x);
                *to = (i16)v;
            }
    }
}

/**
 * Put grain on a plane; luma: a copy of the first plane without grain, for the others.
 * @param k (Noise*)
 * @param f (Av1Frame*)
 * @param plane (int)
 * @param luma (const u16*)
 * @param identity (bool)
 * @return (void)
 */
static void add_plane(Noise* k, Av1Frame* f, int plane, const u16* luma, bool identity) {
    const Av1Grain* g = k->g;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0, up = f->depth - 8;
    const int w = (f->width + ss_x) >> ss_x, h = (f->height + ss_y) >> ss_y, step = 32 >> ss_y;
    const int low = g->clip ? 16 << up : 0, all = (1 << f->depth) - 1;
    const int high = !g->clip ? all : (plane && !identity ? 240 : 235) << up;
    if (!g->n[plane] && !(plane && g->chroma_from_luma))
        return;
    const size_t size = (size_t)w * (size_t)(STRIPE_H >> ss_y);
    i16 *now = xcalloc(size, sizeof *now), *old = xcalloc(size, sizeof *old);
    for (int y = 0; y < h; y++) {
        const int i = y % step, number = y / step;
        if (!i) {
            i16* swap = old;
            old       = now;
            now       = swap;
            lay_stripe(k, plane, number, w, f->width, now);
        }
        u16* o         = f->plane[plane] + y * f->stride[plane];
        const u16* row = luma ? luma + (y << ss_y) * f->stride[0] : NULL;
        for (int x = 0; x < w; x++) {
            int noise = now[i * w + x], v = o[x];
            if (i < 2 >> ss_y && number > 0 && g->overlap)
                noise = mix(k, old[(i + step) * w + x], noise, i, ss_y);
            if (plane) {
                const int lx = x << ss_x;
                const int l  = ss_x ? (row[lx] + row[MIN(lx + 1, f->width - 1)] + 1) >> 1 : row[lx];
                v            = l;
                if (!g->chroma_from_luma) {
                    v = ((l * g->luma_mult[plane] + o[x] * g->mult[plane]) >> 6) +
                        g->offset[plane] * (1 << up);
                    v = CLAMP(v, 0, all);
                }
            }
            const int r = o[x] + round_down(strength(k, plane, v) * noise, g->scaling);
            o[x]        = (u16)CLAMP(r, low, high);
        }
    }
    free(now);
    free(old);
}

/**
 * Put film grain on a frame.
 * @param f (Av1Frame*)
 * @param g (const Av1Grain*)
 * @param identity (bool)
 * @return (void)
 */
void av1_grain(Av1Frame* f, const Av1Grain* g, bool identity) {
    Noise* k         = xcalloc(1, sizeof *k);
    const int center = 128 << (f->depth - 8);
    *k               = (Noise){.g     = g,
                               .depth = f->depth,
                               .low   = -center,
                               .high  = (256 << (f->depth - 8)) - 1 - center,
                               .ss_x  = f->ss_x,
                               .ss_y  = f->ss_y};
    for (int p = 0; p < f->planes; p++) {
        make_grain(k, p);
        make_lut(k, p);
    }
    for (int p = f->planes - 1; p >= 0; p--)
        add_plane(k, f, p, p ? f->plane[0] : NULL, identity);
    free(k);
}
