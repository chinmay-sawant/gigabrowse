#include "demux.h"

#define PACKET 188
#define MAX_PES (16u << 20)

typedef struct Stream {
    int pid, type, index;
    Buf pes;
    bool open;
    f64 pts, dts;
    i64 last;
    bool timed;
} Stream;

typedef struct Ts {
    u64 pos, start;
    int pmt;
    Stream s[8];
    int n;
    bool mapped, flushed;
    VEC(MediaPacket) q;
    size_t qat;
} Ts;

enum { TS_H264 = 0x1B, TS_AAC = 0x0F };

/**
 * Drop packets that were not handed out, and what was being collected.
 * @param m (Ts*)
 * @return (void)
 */
static void drop_queue(Ts* m) {
    for (; m->qat < m->q.n; m->qat++)
        media_packet_free(&m->q.p[m->qat]);
    m->q.n = m->qat = 0;
    for (int i = 0; i < m->n; i++) {
        m->s[i].pes.n = 0;
        m->s[i].open  = false;
    }
}

/**
 * Free the state of the format.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
static void ts_free(MediaDemuxer* d) {
    Ts* m = d->my;
    if (!m)
        return;
    drop_queue(m);
    vec_free(&m->q);
    for (int i = 0; i < m->n; i++)
        buf_free(&m->s[i].pes);
}

/**
 * Queue a packet of a stream.
 * @param d (MediaDemuxer*)
 * @param s (const Stream*)
 * @param data (Str)
 * @param p (MediaPacket) with its times
 * @return (void)
 */
static void queue(MediaDemuxer* d, const Stream* s, Str data, MediaPacket p) {
    Ts* m   = d->my;
    p.track = s->index;
    p.fmt   = media_format_ref(d->tracks[s->index]);
    p.n     = data.n;
    p.data  = xmalloc(data.n + 1);
    memcpy(p.data, data.p, data.n);
    vec_push(&m->q, p);
}

/**
 * Give a stream a format, or a new one when it changed.
 * @param d (MediaDemuxer*)
 * @param s (Stream*)
 * @param f (MediaFormat*) taken
 * @return (void)
 */
static void set_format(MediaDemuxer* d, Stream* s, MediaFormat* f) {
    if (s->index < 0) {
        s->index = demux_track_add(d, f);
        return;
    }
    if (media_format_same(d->tracks[s->index], f)) {
        media_format_unref(f);
        return;
    }
    media_format_unref(d->tracks[s->index]);
    d->tracks[s->index] = f;
}

/**
 * Queue a picture.
 * @param d (MediaDemuxer*)
 * @param s (Stream*)
 * @return (void)
 */
static void end_picture(MediaDemuxer* d, Stream* s) {
    const Str in = buf_str(&s->pes);
    Buf conf = {0}, out = {0};
    int w, h;
    const bool key = h264_config(in, &conf, &w, &h);
    if (key) {
        MediaFormat* f = media_format_new(MEDIA_VIDEO, CODEC_H264);
        f->w           = w;
        f->h           = h;
        f->config      = conf;
        set_format(d, s, f);
    } else
        buf_free(&conf);
    if (s->index < 0)
        return;
    annexb_to_lengths(in, &out);
    if (out.n)
        queue(d, s, buf_str(&out), (MediaPacket){.pts = s->pts, .dts = s->dts, .key = key});
    buf_free(&out);
}

/**
 * Queue the frames of sound that are complete; a cut one waits for the next packet.
 * @param d (MediaDemuxer*)
 * @param s (Stream*)
 * @return (void)
 */
static void end_sound(MediaDemuxer* d, Stream* s) {
    size_t at      = 0;
    f64 t          = s->pts;
    const u8* p    = (const u8*)s->pes.p;
    const size_t n = s->pes.n;
    while (at + 7 <= n) {
        AdtsHead a     = {0};
        Mp3Head m      = {0};
        const bool aac = s->type == TS_AAC;
        if (aac ? !adts_parse(p + at, &a) : !mp3_parse(p + at, &m)) {
            at++;
            continue;
        }
        const size_t size = (size_t)(aac ? a.size : m.size);
        if (at + size > n)
            break;
        MediaFormat* f = media_format_new(MEDIA_AUDIO, aac ? CODEC_AAC : CODEC_MP3);
        f->rate        = aac ? a.rate : m.rate;
        f->channels    = aac ? a.channels : m.channels;
        f->frames      = aac ? a.samples : m.samples;
        if (aac)
            buf_put(&f->config, a.asc, 2);
        const f64 dur = (f64)f->frames / f->rate;
        set_format(d, s, f);
        if (s->index < 0)
            return;
        const size_t head = aac ? (size_t)a.header : 0;
        queue(d, s, str_n(s->pes.p + at + head, size - head),
              (MediaPacket){.pts = t, .dts = t, .dur = dur, .key = true});
        t += dur;
        at += size;
    }
}

/**
 * Use what was collected of a stream: a picture, or some frames of sound.
 * @param d (MediaDemuxer*)
 * @param s (Stream*)
 * @return (void)
 */
static void end_pes(MediaDemuxer* d, Stream* s) {
    if (s->open && s->pes.n) {
        if (s->type == TS_H264)
            end_picture(d, s);
        else
            end_sound(d, s);
    }
    s->pes.n = 0;
    s->open  = false;
}

/**
 * Read a time of 33 bits and carry on where it wraps.
 * @param s (Stream*)
 * @param p (const u8*)
 * @return (f64) seconds
 */
static f64 read_time(Stream* s, const u8* p) {
    i64 v = (i64)(p[0] >> 1 & 7) << 30 | (i64)p[1] << 22 | (i64)(p[2] >> 1) << 15 | (i64)p[3] << 7 |
            p[4] >> 1;
    const i64 wrap = (i64)1 << 33;
    if (s->timed) {
        while (v < s->last - wrap / 2)
            v += wrap;
        while (v > s->last + wrap / 2 && v >= wrap)
            v -= wrap;
    }
    s->timed = true;
    s->last  = v;
    return (f64)v / 90000;
}

/**
 * Begin to collect a packetized elementary stream packet.
 * @param d (MediaDemuxer*)
 * @param s (Stream*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (void)
 */
static void start_pes(MediaDemuxer* d, Stream* s, const u8* p, size_t n) {
    end_pes(d, s);
    if (n < 9 || p[0] || p[1] || p[2] != 1 || n < 9u + p[8])
        return;
    if (p[7] & 128 && p[8] >= 5) {
        s->pts = read_time(s, p + 9);
        s->dts = s->pts;
        if ((p[7] & 192) == 192 && p[8] >= 10)
            s->dts = read_time(s, p + 14);
    } else if (!s->timed)
        return;
    s->open = true;
    buf_put(&s->pes, p + 9 + p[8], n - 9 - p[8]);
}

/**
 * Read the table of programs or that of the streams in the first one.
 * @param m (Ts*)
 * @param p (const u8*) from the pointer field on
 * @param n (size_t)
 * @param map (bool)
 * @return (void)
 */
static void read_table(Ts* m, const u8* p, size_t n, bool map) {
    if (n < 1 || n < (size_t)p[0] + 13)
        return;
    n -= (size_t)p[0] + 1;
    p += p[0] + 1;
    const size_t len = (size_t)be(p + 1, 2) & 0xFFF, end = MIN(len + 3, n);
    if (end < 16)
        return;
    if (!map) {
        for (size_t i = 8; i + 8 <= end; i += 4)
            if (be(p + i, 2) && !m->pmt)
                m->pmt = (int)be(p + i + 2, 2) & 0x1FFF;
        return;
    }
    if (p[0] != 2 || m->mapped)
        return;
    m->mapped = true;
    for (size_t i = 12 + (be(p + 10, 2) & 0xFFF); i + 9 <= end;) {
        const int type = p[i];
        if (m->n < (int)ARRAY_LEN(m->s) &&
            (type == TS_H264 || type == TS_AAC || type == 3 || type == 4))
            m->s[m->n++] =
                (Stream){.pid = (int)be(p + i + 1, 2) & 0x1FFF, .type = type, .index = -1};
        i += 5 + (be(p + i + 3, 2) & 0xFFF);
    }
}

/**
 * Read one packet of the transport stream.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int step(MediaDemuxer* d) {
    Ts* m = d->my;
    u8 b[PACKET];
    const int st = demux_read(d, m->pos, b, PACKET);
    if (st != MEDIA_OK)
        return st;
    if (b[0] != 0x47) {
        m->pos++;
        return m->pos - d->done > 4096 ? MEDIA_BAD : MEDIA_OK;
    }
    m->pos += PACKET;
    d->done       = m->pos;
    const int pid = (int)be(b + 1, 2) & 0x1FFF;
    size_t at     = 4 + (b[3] & 32 ? 1u + b[4] : 0);
    if (!(b[3] & 16) || at >= PACKET || b[1] & 128)
        return MEDIA_OK;
    const bool start = b[1] & 64;
    if (start && (!pid || (m->pmt && pid == m->pmt))) {
        read_table(m, b + at, PACKET - at, pid != 0);
        return MEDIA_OK;
    }
    for (int i = 0; i < m->n; i++) {
        Stream* s = &m->s[i];
        if (s->pid != pid)
            continue;
        if (b[3] & 192)
            d->protected = true;
        if (start)
            start_pes(d, s, b + at, PACKET - at);
        else if (s->open && s->pes.n < MAX_PES)
            buf_put(&s->pes, b + at, PACKET - at);
    }
    return MEDIA_OK;
}

/**
 * Tell whether the format of every stream is known.
 * @param m (const Ts*)
 * @return (bool)
 */
static bool all_known(const Ts* m) {
    for (int i = 0; i < m->n; i++)
        if (m->s[i].index < 0)
            return false;
    return m->mapped && m->n > 0;
}

/**
 * Read until the formats are known, or for a while.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int ts_header(MediaDemuxer* d) {
    Ts* m = d->my;
    if (!m->pos)
        m->pos = m->start = d->done = d->base;
    while (!all_known(m) && m->pos < m->start + (4u << 20)) {
        const int st = step(d);
        if (st == MEDIA_END) {
            for (int i = 0; i < m->n; i++)
                end_pes(d, &m->s[i]);
            break;
        }
        if (st != MEDIA_OK)
            return st;
    }
    d->duration = INFINITY;
    return d->ntracks ? MEDIA_OK : MEDIA_BAD;
}

/**
 * Read the next picture or frame of sound.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int ts_next(MediaDemuxer* d, MediaPacket* out) {
    Ts* m = d->my;
    while (m->qat == m->q.n) {
        m->q.n = m->qat = 0;
        const int st    = step(d);
        if (st == MEDIA_END) {
            for (int i = 0; i < m->n; i++)
                end_pes(d, &m->s[i]);
            if (!m->q.n)
                return st;
        } else if (st != MEDIA_OK)
            return st;
    }
    *out = m->q.p[m->qat++];
    return MEDIA_OK;
}

/**
 * Go to the start: these files have no index, and are short in the streams that they come from.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int ts_seek(MediaDemuxer* d, f64 t) {
    Ts* m = d->my;
    UNUSED(t);
    drop_queue(m);
    m->pos = m->start;
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void ts_jump(MediaDemuxer* d, u64 at) {
    Ts* m  = d->my;
    m->pos = at;
    drop_queue(m);
}

const DemuxOps ts_ops = {"video/mp2t", sizeof(Ts), ts_header, ts_next, ts_seek, ts_jump, ts_free};
