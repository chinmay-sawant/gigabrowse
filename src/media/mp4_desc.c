#include "mp4.h"

/**
 * Take the next box out of the bytes at c; false at the end or when it does not fit.
 * @param c (Str*)
 * @param out (Mp4Box*)
 * @return (bool)
 */
bool mp4_box(Str* c, Mp4Box* out) {
    if (c->n < 8)
        return false;
    u64 size    = be(c->p, 4);
    size_t head = 8;
    if (size == 1) {
        if (c->n < 16)
            return false;
        size = be(c->p + 8, 8);
        head = 16;
    } else if (!size)
        size = c->n;
    if (size < head || size > c->n)
        return false;
    out->type = (u32)be(c->p + 4, 4);
    out->b    = str_n(c->p + head, (size_t)size - head);
    *c        = str_n(c->p + size, c->n - (size_t)size);
    return true;
}

/**
 * Find the first box of a type among those in s; false when there is none.
 * @param s (Str)
 * @param type (u32)
 * @param out (Str*)
 * @return (bool)
 */
bool mp4_find(Str s, u32 type, Str* out) {
    Mp4Box b;
    while (mp4_box(&s, &b))
        if (b.type == type) {
            *out = b.b;
            return true;
        }
    return false;
}

/**
 * Take a descriptor of an esds box: its tag and content.
 * @param s (Str*)
 * @param body (Str*)
 * @return (int) the tag, 0 at the end
 */
static int descriptor(Str* s, Str* body) {
    if (s->n < 2)
        return 0;
    const int tag = (u8)s->p[0];
    size_t n = 0, at = 1;
    for (int i = 0; i < 4 && at < s->n; i++) {
        const u8 c = (u8)s->p[at++];
        n          = n << 7 | (c & 127);
        if (!(c & 128))
            break;
    }
    *body = str_sub(*s, at, at + n);
    *s    = str_sub(*s, at + n, s->n);
    return tag;
}

/**
 * Read an esds box: which codec, and its setup.
 * @param s (Str)
 * @param f (MediaFormat*)
 * @return (void)
 */
static void read_esds(Str s, MediaFormat* f) {
    Str es, dec, setup;
    s = str_sub(s, 4, s.n);
    if (descriptor(&s, &es) != 3 || es.n < 3)
        return;
    const u8 flags = (u8)es.p[2];
    size_t skip    = 3 + (flags & 128 ? 2 : 0);
    if (flags & 64 && skip < es.n)
        skip += 1 + (size_t)(u8)es.p[skip];
    skip += flags & 32 ? 2 : 0;
    es = str_sub(es, skip, es.n);
    if (descriptor(&es, &dec) != 4 || dec.n < 13)
        return;
    const u8 type = (u8)dec.p[0];
    f->codec      = type == 0x69 || type == 0x6B                     ? CODEC_MP3
                    : type == 0x40 || (type >= 0x66 && type <= 0x68) ? CODEC_AAC
                                                                     : CODEC_NONE;
    dec           = str_sub(dec, 13, dec.n);
    if (f->codec == CODEC_AAC && descriptor(&dec, &setup) == 5) {
        buf_puts(&f->config, setup);
        if (!aac_config(setup, &f->rate, &f->channels, &f->frames))
            f->codec = CODEC_NONE;
    }
}

/**
 * Turn a dOps box into the OpusHead that decoders know.
 * @param s (Str)
 * @param f (MediaFormat*)
 * @return (void)
 */
static void read_dops(Str s, MediaFormat* f) {
    if (s.n < 11)
        return;
    const u8* p = (const u8*)s.p;
    buf_puts(&f->config, S("OpusHead\1"));
    const u8 head[] = {p[1], p[3], p[2], p[7], p[6], p[5], p[4], p[9], p[8], p[10]};
    buf_put(&f->config, head, sizeof head);
    buf_puts(&f->config, str_sub(s, 11, s.n));
    f->rate     = 48000;
    f->channels = p[1];
}

/**
 * Note the colours that a colr box names. A profile (ICC) is not looked at.
 * @param s (Str)
 * @param f (MediaFormat*)
 * @return (void)
 */
static void read_colours(Str s, MediaFormat* f) {
    if (!str_starts(s, S("nclx")) && !str_starts(s, S("nclc")))
        return;
    if (s.n < 10)
        return;
    f->primaries = (u8)MIN(be(s.p + 4, 2), 255);
    f->transfer  = (u8)MIN(be(s.p + 6, 2), 255);
    f->matrix    = (u8)MIN(be(s.p + 8, 2), 255);
    f->full      = s.p[3] == 'x' && s.n > 10 && s.p[10] & 0x80;
}

/**
 * Read the boxes inside a sample entry.
 * @param s (Str)
 * @param f (MediaFormat*)
 * @param depth (int)
 * @return (void)
 */
static void read_setup(Str s, MediaFormat* f, int depth) {
    Mp4Box b;
    while (mp4_box(&s, &b))
        switch (b.type) {
        case BOX('a', 'v', 'c', 'C'):
        case BOX('h', 'v', 'c', 'C'):
        case BOX('a', 'v', '1', 'C'):
        case BOX('v', 'p', 'c', 'C'):
            if (!f->config.n)
                buf_puts(&f->config, b.b);
            break;
        case BOX('c', 'o', 'l', 'r'):
            read_colours(b.b, f);
            break;
        case BOX('d', 'f', 'L', 'a'):
            if (b.b.n >= 42)
                buf_puts(&f->config, str_sub(b.b, 8, 42));
            break;
        case BOX('e', 's', 'd', 's'):
            read_esds(b.b, f);
            break;
        case BOX('d', 'O', 'p', 's'):
            read_dops(b.b, f);
            break;
        case BOX('w', 'a', 'v', 'e'):
            if (!depth)
                read_setup(b.b, f, 1);
            break;
        case BOX('p', 'c', 'm', 'C'):
            if (b.b.n >= 6) {
                f->big  = !(b.b.p[4] & 1);
                f->bits = (u8)b.b.p[5];
            }
            break;
        case BOX('e', 'n', 'd', 'a'):
            f->big = b.b.n >= 2 && !b.b.p[1];
            break;
        case BOX('s', 'i', 'n', 'f'):
            f->encrypted = true;
            break;
        default:
            break;
        }
}

/**
 * Return CODEC_PCM and note its shape when a sample entry names such sound, else CODEC_NONE.
 * @param type (u32)
 * @param f (MediaFormat*)
 * @return (MediaCodec)
 */
static MediaCodec named_pcm(u32 type, MediaFormat* f) {
    switch (type) {
    case BOX('f', 'l', '3', '2'):
    case BOX('f', 'l', '6', '4'):
    case BOX('f', 'p', 'c', 'm'):
        f->floats = true;
        f->bits   = type == BOX('f', 'l', '6', '4') ? 64 : 32;
        f->big    = true;
        return CODEC_PCM;
    case BOX('t', 'w', 'o', 's'):
    case BOX('i', 'n', '2', '4'):
    case BOX('i', 'n', '3', '2'):
        f->big = true;
    case BOX('s', 'o', 'w', 't'):
    case BOX('i', 'p', 'c', 'm'):
        f->bits = type == BOX('i', 'n', '2', '4') ? 24 : type == BOX('i', 'n', '3', '2') ? 32 : 16;
        return CODEC_PCM;
    case BOX('a', 'l', 'a', 'w'):
    case BOX('u', 'l', 'a', 'w'):
        f->law  = type == BOX('a', 'l', 'a', 'w') ? 1 : 2;
        f->bits = 8;
        return CODEC_PCM;
    default:
        return CODEC_NONE;
    }
}

/**
 * Return the codec that a sample entry names, CODEC_NONE when it is not known.
 * @param type (u32)
 * @param f (MediaFormat*) gets what the name says about PCM
 * @return (MediaCodec)
 */
static MediaCodec named(u32 type, MediaFormat* f) {
    switch (type) {
    case BOX('a', 'v', 'c', '1'):
    case BOX('a', 'v', 'c', '3'):
        return CODEC_H264;
    case BOX('h', 'v', 'c', '1'):
    case BOX('h', 'e', 'v', '1'):
        return CODEC_HEVC;
    case BOX('v', 'p', '0', '9'):
        return CODEC_VP9;
    case BOX('v', 'p', '0', '8'):
        return CODEC_VP8;
    case BOX('a', 'v', '0', '1'):
        return CODEC_AV1;
    case BOX('.', 'm', 'p', '3'):
        return CODEC_MP3;
    case BOX('O', 'p', 'u', 's'):
        return CODEC_OPUS;
    case BOX('f', 'L', 'a', 'C'):
        return CODEC_FLAC;
    case BOX('m', 'p', '4', 'a'):
        return CODEC_AAC;
    default:
        return named_pcm(type, f);
    }
}

/**
 * Read the first sample entry of an stsd box; NULL when it is nothing that can be played.
 * @param stsd (Str)
 * @param video (bool)
 * @return (MediaFormat*)
 */
MediaFormat* mp4_format(Str stsd, bool video) {
    Str list = str_sub(stsd, 8, stsd.n);
    Mp4Box b;
    if (!mp4_box(&list, &b) || b.b.n < (video ? 78u : 28u))
        return NULL;
    MediaFormat* f = media_format_new(video ? MEDIA_VIDEO : MEDIA_AUDIO, CODEC_NONE);
    const u8* p    = (const u8*)b.b.p;
    u32 type       = b.type;
    size_t skip    = 78;
    if (video) {
        f->w = (int)be(p + 24, 2);
        f->h = (int)be(p + 26, 2);
    } else {
        const u64 version = be(p + 8, 2);
        f->channels       = (int)be(p + 16, 2);
        f->rate           = (int)be(p + 24, 2);
        skip              = version == 1 ? 44 : version == 2 ? 64 : 28;
    }
    const Str inner = str_sub(b.b, skip, b.b.n);
    Str sinf, frma;
    if (type == BOX('e', 'n', 'c', 'v') || type == BOX('e', 'n', 'c', 'a')) {
        f->encrypted = true;
        if (mp4_find(inner, BOX('s', 'i', 'n', 'f'), &sinf) &&
            mp4_find(sinf, BOX('f', 'r', 'm', 'a'), &frma) && frma.n >= 4)
            type = (u32)be(frma.p, 4);
    }
    f->codec = (u8)named(type, f);
    read_setup(inner, f, 0);
    const bool fits = f->codec != CODEC_NONE && (f->codec < CODEC_AAC) == video;
    if (!fits ||
        (!video && (f->rate < 1000 || f->rate > 768000 || f->channels < 1 || f->channels > 32))) {
        media_format_unref(f);
        return NULL;
    }
    return f;
}
