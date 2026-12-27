#include "demux.h"

typedef struct Frame {
    int size, skip, samples, rate, channels;
    u8 asc[2];
} Frame;

typedef struct Frames {
    u64 start, pos;
    f64 t, mean;
    bool toc;
    u8 table[100];
    u64 bytes;
} Frames;

/**
 * Read the header of a frame of either kind.
 * @param d (const MediaDemuxer*)
 * @param p (const u8*) 7 bytes
 * @param out (Frame*)
 * @return (bool)
 */
static bool parse(const MediaDemuxer* d, const u8* p, Frame* out) {
    if (d->ops == &adts_ops) {
        AdtsHead h;
        if (!adts_parse(p, &h))
            return false;
        *out = (Frame){h.size, h.header, h.samples, h.rate, h.channels, {h.asc[0], h.asc[1]}};
        return true;
    }
    Mp3Head h;
    if (!mp3_parse(p, &h))
        return false;
    *out = (Frame){h.size, 0, h.samples, h.rate, h.channels, {0}};
    return true;
}

/**
 * Find the next frame at or after *at; what does not look like one is skipped, up to a limit.
 * @param d (const MediaDemuxer*)
 * @param at (u64*) moves to it
 * @param out (Frame*)
 * @return (int)
 */
static int find_frame(const MediaDemuxer* d, u64* at, Frame* out) {
    u8 b[7];
    for (u64 i = *at; i < *at + 65536; i++) {
        const int st = demux_read(d, i, b, sizeof b);
        if (st != MEDIA_OK)
            return st;
        if (parse(d, b, out)) {
            Frame next;
            const u64 after = i + (u64)out->size;
            const int st2   = i == *at ? MEDIA_END : demux_read(d, after, b, sizeof b);
            if (st2 == MEDIA_WAIT)
                return st2;
            if (st2 == MEDIA_OK && !parse(d, b, &next))
                continue;
            *at = i;
            return MEDIA_OK;
        }
    }
    return MEDIA_END;
}

/**
 * Read what the first MP3 frame may say about the whole file instead of sound.
 * @param d (MediaDemuxer*)
 * @param f (const Frame*)
 * @return (int)
 */
static int read_xing(MediaDemuxer* d, const Frame* f) {
    Frames* m    = d->my;
    u8 b[180]    = {0};
    const int st = demux_read(d, m->pos, b, (size_t)MIN(f->size, (int)sizeof b));
    if (st != MEDIA_OK)
        return st;
    const bool v1 = f->samples == 1152;
    const u8* x   = b + 4 + (v1 ? (f->channels == 1 ? 17 : 32) : f->channels == 1 ? 9 : 17);
    if (!memcmp(b + 36, "VBRI", 4)) {
        d->duration = (f64)be(b + 50, 4) * f->samples / f->rate;
        m->start    = m->pos + (u64)f->size;
        return MEDIA_OK;
    }
    if (memcmp(x, "Xing", 4) && memcmp(x, "Info", 4))
        return MEDIA_OK;
    const u32 flags = (u32)be(x + 4, 4);
    const u8* p     = x + 8;
    if (flags & 1) {
        d->duration = (f64)be(p, 4) * f->samples / f->rate;
        p += 4;
    }
    if (flags & 2) {
        m->bytes = be(p, 4);
        p += 4;
    }
    if (flags & 4 && p + 100 <= b + sizeof b && m->bytes && d->duration > 0) {
        memcpy(m->table, p, 100);
        m->toc = true;
    }
    m->start = m->pos + (u64)f->size;
    return MEDIA_OK;
}

/**
 * Read the first frames: the format, and how long the file will be.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int frames_header(MediaDemuxer* d) {
    Frames* m = d->my;
    Frame f;
    m->pos = d->base;
    int st = find_frame(d, &m->pos, &f);
    if (st != MEDIA_OK)
        return st;
    m->start = m->pos;
    if (d->ops == &mp3_ops && (st = read_xing(d, &f)) != MEDIA_OK)
        return st;
    u64 at = m->pos, sum = 0;
    f64 time = 0;
    Frame one;
    for (int i = 0; i < 32 && (st = find_frame(d, &at, &one)) != MEDIA_END; i++) {
        if (st == MEDIA_WAIT)
            return st;
        sum += (u64)one.size;
        at += (u64)one.size;
        time += (f64)one.samples / one.rate;
    }
    m->mean        = time > 0 ? (f64)sum / time : 1;
    const u64 size = demux_size(d);
    if (!(d->duration > 0))
        d->duration = size == UINT64_MAX ? INFINITY : (f64)(size - MIN(size, m->start)) / m->mean;
    MediaFormat* fmt = media_format_new(MEDIA_AUDIO, d->ops == &mp3_ops ? CODEC_MP3 : CODEC_AAC);
    fmt->rate        = f.rate;
    fmt->channels    = f.channels;
    fmt->frames      = f.samples;
    if (fmt->codec == CODEC_AAC)
        buf_put(&fmt->config, f.asc, 2);
    demux_track_add(d, fmt);
    m->pos = m->start;
    return MEDIA_OK;
}

/**
 * Read the next frame.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int frames_next(MediaDemuxer* d, MediaPacket* out) {
    Frames* m = d->my;
    Frame f;
    u64 at = m->pos;
    int st = find_frame(d, &at, &f);
    if (st != MEDIA_OK)
        return st;
    out->pts = out->dts = m->t;
    out->dur            = (f64)f.samples / f.rate;
    out->key            = true;
    st                  = demux_take(d, at + (u64)f.skip, (size_t)(f.size - f.skip), out);
    if (st == MEDIA_OK) {
        m->pos = at + (u64)f.size;
        m->t += out->dur;
        d->done = m->pos;
    }
    return st;
}

/**
 * Go to where a time must be, by the table of the file or its mean rate.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int frames_seek(MediaDemuxer* d, f64 t) {
    Frames* m = d->my;
    if (t > 0 && isfinite(d->duration))
        t = MIN(t, d->duration);
    u64 off = (u64)(t * m->mean);
    if (m->toc) {
        const f64 at = CLAMP(t / d->duration * 100, 0, 99.999);
        const int i  = (int)at;
        const f64 a = m->table[i], b = i < 99 ? m->table[i + 1] : 256;
        off = (u64)((a + (b - a) * (at - i)) / 256 * (f64)m->bytes);
    }
    m->pos = m->start + (t > 0 ? off : 0);
    m->t   = t;
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void frames_jump(MediaDemuxer* d, u64 at) { ((Frames*)d->my)->pos = at; }

const DemuxOps mp3_ops  = {"audio/mpeg", sizeof(Frames), frames_header, frames_next,
                           frames_seek,  frames_jump,    NULL};
const DemuxOps adts_ops = {"audio/aac", sizeof(Frames), frames_header, frames_next,
                           frames_seek, frames_jump,    NULL};

enum { WAV_PACKET = 2048 };

typedef struct Wav {
    u64 start, end, pos;
    int frame;
} Wav;

/**
 * Read a fmt chunk; NULL when it is not PCM.
 * @param b (const u8*) 40 bytes, zeros after its end
 * @return (MediaFormat*)
 */
static MediaFormat* wav_format(const u8* b) {
    u64 tag = le(b, 2);
    if (tag == 0xFFFE)
        tag = le(b + 24, 2);
    MediaFormat* f = media_format_new(MEDIA_AUDIO, CODEC_PCM);
    f->channels    = (int)le(b + 2, 2);
    f->rate        = (int)MIN(le(b + 4, 4), 1000000);
    f->bits        = (int)le(b + 14, 2);
    f->floats      = tag == 3;
    f->law         = tag == 6 ? 1 : tag == 7 ? 2 : 0;
    const bool ok  = (tag == 1 || tag == 3 || tag == 6 || tag == 7) && f->channels >= 1 &&
                    f->channels <= 32 && f->rate >= 1000 && f->rate <= 768000 && f->bits >= 8 &&
                    f->bits <= 64 && f->bits % 8 == 0 && (!f->floats || f->bits >= 32) &&
                    (!f->law || f->bits == 8);
    if (!ok) {
        media_format_unref(f);
        return NULL;
    }
    return f;
}

/**
 * Read chunks up to the samples.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int wav_header(MediaDemuxer* d) {
    Wav* m         = d->my;
    MediaFormat* f = NULL;
    u64 at         = d->base + 12;
    int st         = MEDIA_BAD;
    for (int i = 0; i < 256; i++) {
        u8 h[8], b[40] = {0};
        st = demux_read(d, at, h, 8);
        if (st != MEDIA_OK)
            break;
        const u64 n = le(h + 4, 4);
        if (!memcmp(h, "fmt ", 4) && n >= 14 && !f) {
            st = demux_read(d, at + 8, b, (size_t)MIN(n, sizeof b));
            f  = st == MEDIA_OK ? wav_format(b) : NULL;
            if (!f) {
                st = st == MEDIA_OK ? MEDIA_BAD : st;
                break;
            }
        }
        if (!memcmp(h, "data", 4)) {
            if (!f)
                return MEDIA_BAD;
            const u64 size = demux_size(d);
            m->frame       = f->bits / 8 * f->channels;
            m->start = m->pos = at + 8;
            m->end            = !n || n == UINT32_MAX ? size : MIN(at + 8 + n, size);
            if (m->end != UINT64_MAX)
                d->duration = (f64)(m->end - MIN(m->end, m->start)) / m->frame / f->rate;
            else
                d->duration = INFINITY;
            demux_track_add(d, f);
            return MEDIA_OK;
        }
        at += 8 + n + (n & 1);
    }
    media_format_unref(f);
    return st == MEDIA_OK ? MEDIA_BAD : st;
}

/**
 * Read the next samples.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int wav_next(MediaDemuxer* d, MediaPacket* out) {
    Wav* m         = d->my;
    const int rate = d->tracks[0]->rate;
    const u64 size = demux_size(d), end = MIN(m->end, size);
    const u64 left = end > m->pos ? (end - m->pos) / (u64)m->frame : 0;
    const u64 n    = MIN(left, WAV_PACKET);
    if (!n)
        return MEDIA_END;
    out->pts = out->dts = (f64)((m->pos - m->start) / (u64)m->frame) / rate;
    out->dur            = (f64)n / rate;
    out->key            = true;
    const int st        = demux_take(d, m->pos, (size_t)(n * (u64)m->frame), out);
    if (st == MEDIA_OK)
        m->pos += n * (u64)m->frame;
    return st;
}

/**
 * Go to the sample at a time.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int wav_seek(MediaDemuxer* d, f64 t) {
    Wav* m = d->my;
    t      = MIN(t, 1e9);
    m->pos = m->start + (u64)(t * d->tracks[0]->rate) * (u64)m->frame;
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void wav_jump(MediaDemuxer* d, u64 at) { ((Wav*)d->my)->pos = at; }

const DemuxOps wav_ops = {"audio/wav", sizeof(Wav), wav_header, wav_next, wav_seek, wav_jump, NULL};
