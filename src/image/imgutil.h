#ifndef IMGUTIL_H
#define IMGUTIL_H
#include "image.h"

/**
 * Read a 16-bit big-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static inline u32 rd16be(const u8* p) { return (u32)(p[0] << 8 | p[1]); }

/**
 * Read a 32-bit big-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static inline u32 rd32be(const u8* p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/**
 * Read a 16-bit little-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static inline u32 rd16le(const u8* p) { return (u32)(p[1] << 8 | p[0]); }

/**
 * Read a 24-bit little-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static inline u32 rd24le(const u8* p) { return (u32)(p[2] << 16 | p[1] << 8 | p[0]); }

/**
 * Read a 32-bit little-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static inline u32 rd32le(const u8* p) {
    return (u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0];
}

/**
 * Return a * b / 255, rounded, for a and b in 0..255.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 mul255(u32 a, u32 b) {
    u32 t = a * b + 128;
    return (t + (t >> 8)) >> 8;
}

/**
 * Pack an opaque pixel.
 * @param r (u32)
 * @param g (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 pack_rgb(u32 r, u32 g, u32 b) { return 0xFF000000u | r << 16 | g << 8 | b; }

extern _Thread_local bool image_straight;

/**
 * Pack a pixel, premultiplied by alpha unless the colors are to stay as they are.
 * @param r (u32)
 * @param g (u32)
 * @param b (u32)
 * @param a (u32)
 * @param straight (bool) image_straight, which loops read once
 * @return (u32)
 */
static inline u32 pack_rgba(u32 r, u32 g, u32 b, u32 a, bool straight) {
    if (a == 255)
        return pack_rgb(r, g, b);
    if (straight)
        return a << 24 | r << 16 | g << 8 | b;
    return a << 24 | mul255(r, a) << 16 | mul255(g, a) << 8 | mul255(b, a);
}

/**
 * Composite premultiplied pixel s over d.
 * @param d (u32)
 * @param s (u32)
 * @return (u32)
 */
static inline u32 blend_over(u32 d, u32 s) {
    u32 ia = 255 - (s >> 24);
    if (!ia)
        return s;
    u32 rb = (d & 0xFF00FF) * ia + 0x800080, ag = (d >> 8 & 0xFF00FF) * ia + 0x800080;
    rb = (rb + (rb >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF;
    ag = (ag + (ag >> 8 & 0xFF00FF)) & 0xFF00FF00;
    return s + (rb | ag);
}

typedef struct ColorXf {
    bool active, matrix;
    u8 curve[256];
    f32 lin[3][256], m[9];
} ColorXf;

void xf_gamma(ColorXf* x, f64 file_gamma);
void xf_icc(ColorXf* x, const u8* p, size_t n, bool gray);
void xf_cicp(ColorXf* x, int primaries, int transfer);
void xf_apply(const ColorXf* x, u8* r, u8* g, u8* b);
void xf_surface(const ColorXf* x, Surface* s);

int exif_orientation(const u8* p, size_t n);
Surface* surface_orient(Surface* s, int orientation);

Image* image_single(Surface* s);

bool image_plausible(u64 w, u64 h, size_t file_size);

enum { ANIM_BUDGET = 512 << 20 };

typedef struct Anim {
    Image* im;
    int cap, stride, phase;
    u64 work, work_max;
} Anim;

void anim_init(Anim* a, int w, int h, size_t file_size);
bool anim_push(Anim* a, Surface** canvas, f32 delay_ms);
bool anim_work(Anim* a, u64 pixels);
Image* anim_done(Anim* a);

Image* png_decode(Str d);
Image* jpeg_decode(Str d);
Image* gif_decode(Str d);
Image* webp_decode(Str d);
Image* bmp_decode(Str d);
Image* ico_decode(Str d);
Image* avif_decode(Str d);
bool png_size(Str d, int* w, int* h);
bool jpeg_size(Str d, int* w, int* h);
bool webp_size(Str d, int* w, int* h);
bool bmp_size(Str d, int* w, int* h);
bool ico_size(Str d, int* w, int* h);
bool avif_size(Str d, int* w, int* h);
int avif_kind(Str d);
Surface* dib_decode(const u8* p, size_t n, size_t pixels, bool ico);
bool dib_size(const u8* p, size_t n, bool ico, int* w, int* h);
#endif
