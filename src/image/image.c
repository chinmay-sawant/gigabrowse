#include "imgutil.h"

typedef enum {
    FMT_NONE,
    FMT_PNG,
    FMT_JPEG,
    FMT_GIF,
    FMT_WEBP,
    FMT_BMP,
    FMT_ICO,
    FMT_CUR,
    FMT_AVIF
} Format;

/**
 * Recognize the file format by its first bytes; FMT_NONE when unknown.
 * @param d (Str)
 * @return (Format)
 */
static Format sniff(Str d) {
    const char* p = d.p;
    if (d.n >= 8 && !memcmp(p, "\x89PNG\r\n\x1A\n", 8))
        return FMT_PNG;
    if (d.n >= 3 && !memcmp(p, "\xFF\xD8\xFF", 3))
        return FMT_JPEG;
    if (d.n >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6)))
        return FMT_GIF;
    if (d.n >= 14 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBPVP", 6))
        return FMT_WEBP;
    if (d.n >= 2 && !memcmp(p, "BM", 2))
        return FMT_BMP;
    if (d.n >= 4 && !memcmp(p, "\0\0\1\0", 4))
        return FMT_ICO;
    if (d.n >= 4 && !memcmp(p, "\0\0\2\0", 4))
        return FMT_CUR;
    if (avif_kind(d))
        return FMT_AVIF;
    return FMT_NONE;
}

/**
 * Return the MIME type of the data (static), or NULL when it is no known image.
 * @param d (Str)
 * @return (const char*)
 */
const char* image_sniff(Str d) {
    static const char* const mime[] = {NULL,           "image/png",    "image/jpeg",
                                       "image/gif",    "image/webp",   "image/bmp",
                                       "image/x-icon", "image/x-icon", "image/avif"};
    return mime[sniff(d)];
}

/**
 * Decode an image of any supported format; NULL on failure, else free with image_free.
 * @param d (Str)
 * @return (Image*)
 */
Image* image_decode(Str d) {
    switch (sniff(d)) {
    case FMT_PNG:
        return png_decode(d);
    case FMT_JPEG:
        return jpeg_decode(d);
    case FMT_GIF:
        return gif_decode(d);
    case FMT_WEBP:
        return webp_decode(d);
    case FMT_BMP:
        return bmp_decode(d);
    case FMT_ICO:
    case FMT_CUR:
        return ico_decode(d);
    case FMT_AVIF:
        return avif_decode(d);
    case FMT_NONE:
        break;
    }
    return NULL;
}

_Thread_local bool image_straight;

/**
 * Decode an image without premultiplying its colors. Animations are composited and so come out
 * premultiplied all the same: straight tells which it is.
 * @param d (Str)
 * @return (Image*)
 */
Image* image_decode_straight(Str d) {
    image_straight = true;
    Image* im      = image_decode(d);
    if (im)
        im->straight = image_straight;
    image_straight = false;
    return im;
}

Image* (*image_decode_elsewhere)(Str data, u64 owner, bool straight);

/**
 * Decode an image from the web, outside of this process when that is set up.
 * @param d (Str)
 * @param owner (u64)
 * @param straight (bool)
 * @return (Image*)
 */
Image* image_decode_for(Str d, u64 owner, bool straight) {
    if (sniff(d) == FMT_NONE)
        return NULL;
    return image_decode_elsewhere ? image_decode_elsewhere(d, owner, straight)
           : straight             ? image_decode_straight(d)
                                  : image_decode(d);
}

/**
 * Read the logical screen size of a GIF.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
static bool gif_size(Str d, int* w, int* h) {
    if (d.n < 13)
        return false;
    *w = (int)rd16le((const u8*)d.p + 6);
    *h = (int)rd16le((const u8*)d.p + 8);
    return *w && *h;
}

/**
 * Read the size from the header without decoding; false when it cannot be told.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool image_size(Str d, int* w, int* h) {
    switch (sniff(d)) {
    case FMT_PNG:
        return png_size(d, w, h);
    case FMT_JPEG:
        return jpeg_size(d, w, h);
    case FMT_GIF:
        return gif_size(d, w, h);
    case FMT_WEBP:
        return webp_size(d, w, h);
    case FMT_BMP:
        return bmp_size(d, w, h);
    case FMT_ICO:
    case FMT_CUR:
        return ico_size(d, w, h);
    case FMT_AVIF:
        return avif_size(d, w, h);
    case FMT_NONE:
        break;
    }
    return false;
}
