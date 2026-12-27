#include "demux.h"

#define MAX_FRAME (4u << 20)

typedef struct Flac {
    u64 start, pos;
    int rate, max_frame;
    u64 total;
} Flac;

typedef struct FlacHead {
    u64 number;
    int samples;
} FlacHead;

/**
 * Read the header of a frame, with its checksum.
 * @param p (const u8*)
 * @param n (size_t) bytes there
 * @param block (int) samples in a block of a file where all have the same
 * @param out (FlacHead*)
 * @return (bool)
 */
static bool parse(const u8* p, size_t n, int block, FlacHead* out) {
    if (n < 16 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8 || (p[3] & 1) || p[2] >> 4 == 0 ||
        (p[2] & 15) == 15 || p[3] >> 4 > 10)
        return false;
    size_t k     = 5;
    const int zs = __builtin_clz((u32)(u8)~p[4] << 24 | 1);
    u64 v        = p[4];
    if (zs == 1 || zs > 7)
        return false;
    if (zs) {
        v = zs == 7 ? 0 : p[4] & ((1u << (7 - zs)) - 1);
        for (int i = 1; i < zs; i++) {
            if ((p[k] & 0xC0) != 0x80)
                return false;
            v = v << 6 | (p[k++] & 63);
        }
    }
    const int code = p[2] >> 4;
    out->samples   = code == 1 ? 192 : code < 6 ? 576 << (code - 2) : 256 << (code & 7);
    if (code == 6)
        out->samples = p[k++] + 1;
    if (code == 7) {
        out->samples = (int)be(p + k, 2) + 1;
        k += 2;
    }
    k += (p[2] & 15) == 12 ? 1 : (p[2] & 15) > 12 ? 2 : 0;
    u8 crc = 0;
    for (size_t i = 0; i < k; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (u8)(crc << 1 ^ (crc & 128 ? 7 : 0));
    }
    out->number = p[1] & 1 ? v : v * (u64)block;
    return crc == p[k];
}

/**
 * Read the metadata blocks.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int flac_header(MediaDemuxer* d) {
    Flac* m = d->my;
    u8 b[42];
    int st = demux_read(d, d->base, b, sizeof b);
    if (st != MEDIA_OK)
        return st;
    if ((b[4] & 127) != 0 || be(b + 5, 3) != 34)
        return MEDIA_BAD;
    u64 at    = d->base + 42;
    bool last = b[4] & 128;
    while (!last) {
        u8 h[4];
        st = demux_read(d, at, h, 4);
        if (st != MEDIA_OK)
            return st;
        last = h[0] & 128;
        at += 4 + be(h + 1, 3);
    }
    m->start = m->pos = at;
    m->max_frame      = (int)be(b + 15, 3);
    m->rate           = (int)(be(b + 18, 3) >> 4);
    m->total          = be(b + 21, 5) & 0xFFFFFFFFFull;
    MediaFormat* f    = media_format_new(MEDIA_AUDIO, CODEC_FLAC);
    f->rate           = m->rate;
    f->channels       = (b[20] >> 1 & 7) + 1;
    f->frames         = (int)be(b + 10, 2);
    buf_put(&f->config, b + 8, 34);
    if (m->rate < 1000 || f->frames < 16) {
        media_format_unref(f);
        return MEDIA_BAD;
    }
    demux_track_add(d, f);
    d->duration = m->total ? (f64)m->total / m->rate : NAN;
    return MEDIA_OK;
}

/**
 * Read a window of the file, shorter at its end.
 * @param d (const MediaDemuxer*)
 * @param at (u64)
 * @param b (Buf*)
 * @param n (size_t)
 * @return (int) MEDIA_END when nothing is there
 */
static int window(const MediaDemuxer* d, u64 at, Buf* b, size_t n) {
    const u64 size = demux_size(d);
    if (size != UINT64_MAX)
        n = at >= size ? 0 : (size_t)MIN(n, size - at);
    b->n = 0;
    if (!n)
        return MEDIA_END;
    buf_reserve(b, n);
    const int st = demux_read(d, at, b->p, n);
    b->n         = st == MEDIA_OK ? n : 0;
    return st;
}

/**
 * Read the next frame, which ends where a header follows that goes on from it.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int flac_next(MediaDemuxer* d, MediaPacket* out) {
    Flac* m         = d->my;
    const int block = d->tracks[0]->frames;
    Buf b           = {0};
    FlacHead h, next;
    size_t want = m->max_frame ? (size_t)m->max_frame + 16 : 32768, end = 0;
    int st;
    for (;; want *= 4) {
        st = window(d, m->pos, &b, want);
        if (st != MEDIA_OK)
            break;
        const u8* p = (const u8*)b.p;
        if (!parse(p, b.n, block, &h)) {
            st = b.n < 16 ? MEDIA_END : MEDIA_BAD;
            break;
        }
        for (size_t i = 10; i + 16 <= b.n && !end; i++)
            if (p[i] == 0xFF && parse(p + i, b.n - i, block, &next) &&
                next.number == h.number + (u64)h.samples)
                end = i;
        if (!end && b.n < want)
            end = b.n;
        if (end || want > MAX_FRAME) {
            st = end ? MEDIA_OK : MEDIA_BAD;
            break;
        }
    }
    buf_free(&b);
    if (st != MEDIA_OK)
        return st;
    out->pts = out->dts = (f64)h.number / m->rate;
    out->dur            = (f64)h.samples / m->rate;
    out->key            = true;
    st                  = demux_take(d, m->pos, end, out);
    if (st == MEDIA_OK)
        m->pos += end;
    return st;
}

/**
 * Halve the file until the frame of a time is found.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int flac_seek(MediaDemuxer* d, f64 t) {
    Flac* m        = d->my;
    const u64 want = (u64)(MIN(t, 1e9) * m->rate), size = demux_size(d);
    u64 lo = m->start, hi = size;
    Buf b  = {0};
    int st = MEDIA_OK;
    if (size == UINT64_MAX || !demux_far(d))
        hi = lo;
    while (hi > lo + 4096 && st == MEDIA_OK) {
        const u64 mid = lo + (hi - lo) / 2;
        st            = window(d, mid, &b, MIN((size_t)65536 * 4, (size_t)(hi - mid) + 16));
        FlacHead h;
        size_t i = 0;
        while (i + 16 <= b.n && !parse((u8*)b.p + i, b.n - i, d->tracks[0]->frames, &h))
            i++;
        if (i + 16 <= b.n && h.number <= want)
            lo = mid + i;
        else
            hi = mid;
    }
    buf_free(&b);
    if (st == MEDIA_WAIT)
        return st;
    m->pos = lo;
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void flac_jump(MediaDemuxer* d, u64 at) { ((Flac*)d->my)->pos = at; }

const DemuxOps flac_ops = {"audio/flac", sizeof(Flac), flac_header, flac_next,
                           flac_seek,    flac_jump,    NULL};
