#include "imgutil.h"
#include "huffenc.h"
#include <math.h>

static const u8 zz[64]       = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const u8 luma_q[64]   = {16,  11,  10,  16,  24, 40, 51,  61,  12,  12,  14,  19,  26,
                                58,  60,  55,  14,  13, 16, 24,  40,  57,  69,  56,  14,  17,
                                22,  29,  51,  87,  80, 62, 18,  22,  37,  56,  68,  109, 103,
                                77,  24,  35,  55,  64, 81, 104, 113, 92,  49,  64,  78,  87,
                                103, 121, 120, 101, 72, 92, 95,  98,  112, 100, 103, 99};
static const u8 chroma_q[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
                                24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
                                99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};

typedef struct Enc {
    u8 q[2][64];
    f32 cosm[8][8];
    VEC(i16) coef;
    VEC(u8) comp;
    u32 freq[4][257];
    u8 len[4][257];
    u16 code[4][257];
    Buf* out;
    u32 acc;
    int nbits;
} Enc;

/**
 * Transform and quantize an 8 x 8 block into zigzag order.
 * @param e (const Enc*)
 * @param in (const f32[64])
 * @param q (const u8*)
 * @param o (i16*)
 * @return (void)
 */
static void fdct(const Enc* e, const f32 in[64], const u8* q, i16* o) {
    f32 t[64], v;
    for (int y = 0; y < 8; y++)
        for (int u = 0; u < 8; u++) {
            v = 0;
            for (int x = 0; x < 8; x++)
                v += in[y * 8 + x] * e->cosm[u][x];
            t[y * 8 + u] = v;
        }
    for (int k = 0; k < 64; k++) {
        int r = zz[k] >> 3, c = zz[k] & 7;
        v = 0;
        for (int y = 0; y < 8; y++)
            v += t[y * 8 + c] * e->cosm[r][y];
        o[k] = (i16)lrintf(v / q[zz[k]]);
    }
}

/**
 * Write n bits, most significant first, stuffing a zero byte after 0xFF.
 * @param e (Enc*)
 * @param v (u32)
 * @param n (int)
 * @return (void)
 */
static void emit(Enc* e, u32 v, int n) {
    e->acc = e->acc << n | v;
    e->nbits += n;
    while (e->nbits >= 8) {
        u8 b = (u8)(e->acc >> (e->nbits - 8));
        buf_putc(e->out, (char)b);
        if (b == 0xFF)
            buf_putc(e->out, 0);
        e->nbits -= 8;
    }
}

/**
 * One pass counts symbols (out NULL), the next writes them.
 * @param e (Enc*)
 * @param table (int)
 * @param sym (int)
 * @return (void)
 */
static void put_sym(Enc* e, int table, int sym) {
    if (e->out)
        emit(e, e->code[table][sym], e->len[table][sym]);
    else
        e->freq[table][sym] += 2;
}

/**
 * Write the s magnitude bits of v; nothing while symbols are only counted.
 * @param e (Enc*)
 * @param v (int)
 * @param s (int)
 * @return (void)
 */
static void put_val(Enc* e, int v, int s) {
    if (e->out && s)
        emit(e, (u32)(v < 0 ? v + (1 << s) - 1 : v), s);
}

/**
 * Return the number of magnitude bits of v.
 * @param v (int)
 * @return (int)
 */
static int size_of(int v) {
    v = abs(v);
    return v ? 32 - __builtin_clz((u32)v) : 0;
}

/**
 * Entropy-code all quantized blocks, or count their symbols in the first pass.
 * @param e (Enc*)
 * @return (void)
 */
static void code_blocks(Enc* e) {
    int pred[3] = {0};
    for (size_t b = 0; b < e->comp.n; b++) {
        const i16* k = e->coef.p + b * 64;
        int c = e->comp.p[b], t = c ? 2 : 0, d = k[0] - pred[c], run = 0;
        pred[c] = k[0];
        put_sym(e, t, size_of(d));
        put_val(e, d, size_of(d));
        for (int i = 1; i < 64; i++) {
            if (!k[i]) {
                run++;
                continue;
            }
            for (; run > 15; run -= 16)
                put_sym(e, t + 1, 0xF0);
            int s = size_of(k[i]);
            put_sym(e, t + 1, run << 4 | s);
            put_val(e, k[i], s);
            run = 0;
        }
        if (run)
            put_sym(e, t + 1, 0);
    }
}

/**
 * Append a marker segment with its length field.
 * @param out (Buf*)
 * @param marker (int)
 * @param p (const void*)
 * @param n (size_t)
 * @return (void)
 */
static void segment(Buf* out, int marker, const void* p, size_t n) {
    buf_put(out, (u8[]){0xFF, (u8)marker, (u8)((n + 2) >> 8), (u8)(n + 2)}, 4);
    buf_put(out, p, n);
}

/**
 * Transform the MCU at a pixel; its chroma is halved both ways when sub is 2.
 * @param e (Enc*)
 * @param s (const Surface*)
 * @param mx (int)
 * @param my (int)
 * @param sub (int)
 * @return (void)
 */
static void encode_mcu(Enc* e, const Surface* s, int mx, int my, int sub) {
    int mcu = 8 * sub;
    f32 yy[256], cb[256], cr[256], blk[64];
    for (int y = 0; y < mcu; y++) {
        const u32* row = s->px + (size_t)MIN(my + y, s->h - 1) * (size_t)s->stride;
        for (int x = 0; x < mcu; x++) {
            u32 p = row[MIN(mx + x, s->w - 1)];
            f32 r = (f32)(p >> 16 & 255), g = (f32)(p >> 8 & 255), b = (f32)(p & 255);
            yy[y * mcu + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128;
            cb[y * mcu + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
            cr[y * mcu + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
        }
    }
    vec_reserve(&e->coef, e->coef.n + 6 * 64);
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < (c ? 1 : sub * sub); i++) {
            const f32* src = c == 0 ? yy : c == 1 ? cb : cr;
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++) {
                    if (!c)
                        blk[y * 8 + x] = src[((i >> 1) * 8 + y) * mcu + (i & 1) * 8 + x];
                    else if (sub == 1)
                        blk[y * 8 + x] = src[y * 8 + x];
                    else {
                        const f32* q   = src + 2 * y * mcu + 2 * x;
                        blk[y * 8 + x] = (q[0] + q[1] + q[mcu] + q[mcu + 1]) * 0.25f;
                    }
                }
            fdct(e, blk, e->q[c > 0], e->coef.p + e->coef.n);
            e->coef.n += 64;
            vec_push(&e->comp, (u8)c);
        }
}

/**
 * Fit table t to the symbol counts and write its DHT segment.
 * @param e (Enc*)
 * @param t (int)
 * @param out (Buf*)
 * @return (void)
 */
static void put_huffman_table(Enc* e, int t, Buf* out) {
    e->freq[t][256] = 1;
    huff_lengths(e->freq[t], 257, 16, e->len[t]);
    huff_codes(e->len[t], 257, e->code[t], false);
    u8 dht[1 + 16 + 256] = {(u8)((t & 1) << 4 | t >> 1)};
    int n                = 17;
    for (int l = 1; l <= 16; l++)
        for (int i = 0; i < 256; i++)
            if (e->len[t][i] == l) {
                dht[l]++;
                dht[n++] = (u8)i;
            }
    segment(out, 0xC4, dht, (size_t)n);
}

/**
 * Append s, composited over black, as a baseline JPEG; false for an unusable size.
 * @param s (const Surface*)
 * @param quality (int)
 * @param out (Buf*)
 * @return (bool)
 */
bool jpeg_encode(const Surface* s, int quality, Buf* out) {
    if (!s || s->w < 1 || s->h < 1 || s->w > 65535 || s->h > 65535)
        return false;
    quality   = CLAMP(quality, 1, 100);
    Enc* e    = xcalloc(1, sizeof *e);
    int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
    for (int i = 0; i < 64; i++) {
        e->q[0][i] = (u8)CLAMP((luma_q[i] * scale + 50) / 100, 1, 255);
        e->q[1][i] = (u8)CLAMP((chroma_q[i] * scale + 50) / 100, 1, 255);
    }
    for (int u = 0; u < 8; u++)
        for (int x = 0; x < 8; x++)
            e->cosm[u][x] = (f32)(cos((2 * x + 1) * u * M_PI / 16) * (u ? 0.5 : sqrt(0.125)));
    int sub = quality <= 90 ? 2 : 1, mcu = 8 * sub;

    for (int my = 0; my < s->h; my += mcu)
        for (int mx = 0; mx < s->w; mx += mcu)
            encode_mcu(e, s, mx, my, sub);
    code_blocks(e);

    buf_put(out, "\xFF\xD8", 2);
    segment(out, 0xE0, "JFIF\0\1\1\0\0\1\0\1\0\0", 14);
    for (int t = 0; t < 2; t++) {
        u8 q[65] = {(u8)t};
        for (int i = 0; i < 64; i++)
            q[1 + i] = e->q[t][zz[i]];
        segment(out, 0xDB, q, 65);
    }
    u8 sof[15] = {8,        (u8)(s->h >> 8),
                  (u8)s->h, (u8)(s->w >> 8),
                  (u8)s->w, 3,
                  1,        (u8)(sub << 4 | sub),
                  0,        2,
                  0x11,     1,
                  3,        0x11,
                  1};
    segment(out, 0xC0, sof, 15);
    for (int t = 0; t < 4; t++)
        put_huffman_table(e, t, out);
    segment(out, 0xDA, "\3\1\0\2\x11\3\x11\0\x3F\0", 10);
    e->out = out;
    code_blocks(e);
    if (e->nbits)
        emit(e, (1u << (8 - e->nbits)) - 1, 8 - e->nbits);
    buf_put(out, "\xFF\xD9", 2);
    vec_free(&e->coef);
    vec_free(&e->comp);
    free(e);
    return true;
}
