#include "demux.h"

#define MAX_JOINED (16u << 20)

typedef struct Ogg {
    u64 pos;
    u32 serial;
    bool chosen, timed;
    int codec, skip;
    int heads;
    int rate;
    i64 t;
    Buf part;
    VEC(MediaPacket) q;
    size_t qat;
    Buf setup;
    Vorbis* v;
} Ogg;

typedef struct Page {
    u8 flags, count;
    i64 granule;
    u32 serial;
    u64 body;
    size_t size;
    u8 lace[255];
} Page;

/**
 * Drop packets that were not handed out.
 * @param m (Ogg*)
 * @return (void)
 */
static void drop_queue(Ogg* m) {
    for (; m->qat < m->q.n; m->qat++)
        media_packet_free(&m->q.p[m->qat]);
    m->q.n = m->qat = 0;
    m->part.n       = 0;
}

/**
 * Free the state of the format.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
static void ogg_free(MediaDemuxer* d) {
    Ogg* m = d->my;
    if (!m)
        return;
    drop_queue(m);
    vec_free(&m->q);
    buf_free(&m->part);
    buf_free(&m->setup);
    vorbis_free(m->v);
}

/**
 * Read the header of the page at `at`.
 * @param d (const MediaDemuxer*)
 * @param at (u64)
 * @param out (Page*)
 * @return (int)
 */
static int page_at(const MediaDemuxer* d, u64 at, Page* out) {
    u8 b[27];
    int st = demux_read(d, at, b, sizeof b);
    if (st != MEDIA_OK)
        return st;
    if (memcmp(b, "OggS", 4))
        return MEDIA_BAD;
    *out = (Page){.flags   = b[5],
                  .count   = b[26],
                  .granule = (i64)le(b + 6, 8),
                  .serial  = (u32)le(b + 14, 4),
                  .body    = at + 27 + b[26]};
    st   = b[26] ? demux_read(d, at + 27, out->lace, b[26]) : MEDIA_OK;
    for (int i = 0; i < b[26]; i++)
        out->size += out->lace[i];
    return st;
}

/**
 * Find the first page at or after *at.
 * @param d (const MediaDemuxer*)
 * @param at (u64*) moves to it
 * @param out (Page*)
 * @return (int)
 */
static int find_page(const MediaDemuxer* d, u64* at, Page* out) {
    u8 b[4096];
    u64 i          = *at;
    const u64 size = demux_size(d), stop = i + 262144;
    int st = page_at(d, i, out);
    if (st != MEDIA_BAD)
        return st;
    while (i < stop) {
        const size_t n = size == UINT64_MAX ? sizeof b : (size_t)MIN(sizeof b, size - MIN(i, size));
        if (n < 27)
            return MEDIA_END;
        st = demux_read(d, i, b, n);
        if (st != MEDIA_OK)
            return st;
        for (size_t k = 0; k + 4 <= n; k++)
            if (!memcmp(b + k, "OggS", 4) && (st = page_at(d, i + k, out)) != MEDIA_BAD) {
                *at = i + k;
                return st;
            }
        i += n - 3;
    }
    return MEDIA_END;
}

/**
 * Return how many samples a packet holds, 0 when that cannot be told.
 * @param m (const Ogg*)
 * @param s (Str)
 * @return (int)
 */
static int samples_of(const Ogg* m, Str s) {
    if (m->codec == CODEC_OPUS)
        return opus_packet_samples(s);
    return m->v ? vorbis_samples(m->v, s) : 0;
}

/**
 * Look at the first packet of a stream: something that can be played becomes the track.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (bool)
 */
static bool choose(MediaDemuxer* d, Str s) {
    Ogg* m         = d->my;
    MediaFormat* f = NULL;
    if (str_starts(s, S("OpusHead")) && s.n >= 19) {
        f           = media_format_new(MEDIA_AUDIO, CODEC_OPUS);
        f->rate     = 48000;
        f->channels = (u8)s.p[9];
        m->skip     = (int)le(s.p + 10, 2);
        m->heads    = 1;
        buf_puts(&f->config, s);
    } else if (str_starts(s, S("\1vorbis")) && s.n >= 30) {
        f           = media_format_new(MEDIA_AUDIO, CODEC_VORBIS);
        f->channels = (u8)s.p[11];
        f->rate     = (int)MIN(le(s.p + 12, 4), 1000000);
        m->heads    = 2;
    } else if (str_starts(s, S("\177FLAC")) && s.n >= 51) {
        f           = media_format_new(MEDIA_AUDIO, CODEC_FLAC);
        f->rate     = (int)(be(s.p + 27, 3) >> 4);
        f->channels = ((u8)s.p[29] >> 1 & 7) + 1;
        f->frames   = (int)be(s.p + 19, 2);
        m->heads    = (int)be(s.p + 7, 2);
        buf_puts(&f->config, str_sub(s, 17, 51));
    }
    if (!f)
        return false;
    if (f->rate < 1000 || f->channels < 1 || f->channels > 32) {
        media_format_unref(f);
        return false;
    }
    m->codec = f->codec;
    m->rate  = f->rate;
    demux_track_add(d, f);
    return true;
}

/**
 * Keep a header packet of Vorbis, with its length before it; the last one completes the setup.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (void)
 */
static void keep_setup(MediaDemuxer* d, Str s) {
    Ogg* m        = d->my;
    const u8 n[4] = {(u8)(s.n >> 24), (u8)(s.n >> 16), (u8)(s.n >> 8), (u8)s.n};
    buf_put(&m->setup, n, 4);
    buf_puts(&m->setup, s);
    if (!m->heads && d->ntracks) {
        d->tracks[0]->config.n = 0;
        buf_puts(&d->tracks[0]->config, buf_str(&m->setup));
        m->v = vorbis_new(buf_str(&m->setup));
    }
}

/**
 * Take one whole packet of the stream: a header, or sound for the queue.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (void)
 */
static void take(MediaDemuxer* d, Str s) {
    Ogg* m = d->my;
    if (m->heads > 0) {
        m->heads--;
        if (m->codec == CODEC_VORBIS)
            keep_setup(d, s);
        return;
    }
    if (!s.n || (m->codec == CODEC_FLAC && (u8)s.p[0] != 0xFF) ||
        (m->codec == CODEC_VORBIS && s.p[0] & 1) || str_starts(s, S("Opus")))
        return;
    MediaPacket p = {.fmt = media_format_ref(d->tracks[0]), .key = true, .n = s.n};
    p.data        = xmalloc(s.n);
    memcpy(p.data, s.p, s.n);
    vec_push(&m->q, p);
}

/**
 * Give the packets that a page completed their times, from the time at its end.
 * @param m (Ogg*)
 * @param from (size_t) the first of them in the queue
 * @param p (const Page*)
 * @return (void)
 */
static void time_page(Ogg* m, size_t from, const Page* p) {
    i64 sum = 0;
    if (from == m->q.n)
        return;
    const int fixed = m->q.p[from].fmt->frames;
    for (size_t i = from; i < m->q.n; i++) {
        const int n   = samples_of(m, str_n(m->q.p[i].data, m->q.p[i].n));
        m->q.p[i].dur = m->codec == CODEC_FLAC ? fixed : n;
        sum += (i64)m->q.p[i].dur;
    }
    if (!m->timed && p->granule >= 0) {
        m->t     = p->flags & 4 ? m->t : MAX(p->granule - sum, 0);
        m->timed = true;
    }
    for (size_t i = from; i < m->q.n; i++) {
        MediaPacket* k = &m->q.p[i];
        k->pts = k->dts = (f64)(m->t - m->skip) / m->rate;
        m->t += (i64)k->dur;
        k->dur /= m->rate;
    }
    if (p->granule > 0 && !(p->flags & 4) && p->granule < INT64_MAX / 2)
        m->t = p->granule;
}

/**
 * Read a page and split it into packets.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int read_page(MediaDemuxer* d) {
    Ogg* m = d->my;
    Page p;
    u64 at = m->pos;
    int st = find_page(d, &at, &p);
    if (st != MEDIA_OK)
        return st;
    if (m->chosen && p.serial != m->serial) {
        m->pos = p.body + p.size;
        return MEDIA_OK;
    }
    char* b = xmalloc(p.size + 1);
    st      = p.size ? demux_read(d, p.body, b, p.size) : MEDIA_OK;
    if (st != MEDIA_OK) {
        free(b);
        return st;
    }
    m->pos = p.body + p.size;
    if (!m->chosen) {
        m->chosen =
            p.flags & 2 && choose(d, str_n(b, p.count ? p.lace[0] == 255 ? p.size : p.lace[0] : 0));
        m->serial = p.serial;
        if (m->chosen && m->codec == CODEC_VORBIS)
            keep_setup(d, str_n(b, p.size));
        free(b);
        return p.flags & 2 ? MEDIA_OK : MEDIA_BAD;
    }
    if (!(p.flags & 1))
        m->part.n = 0;
    const size_t from = m->q.n;
    size_t start = 0, end = 0;
    for (int i = 0; i < p.count; i++) {
        end += p.lace[i];
        if (p.lace[i] == 255)
            continue;
        buf_put(&m->part, b + start, end - start);
        take(d, buf_str(&m->part));
        m->part.n = 0;
        start     = end;
    }
    if (end > start && m->part.n < MAX_JOINED)
        buf_put(&m->part, b + start, end - start);
    free(b);
    time_page(m, from, &p);
    return MEDIA_OK;
}

/**
 * Find how long the file is from the last page of the stream.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int read_length(MediaDemuxer* d) {
    Ogg* m         = d->my;
    const u64 size = demux_size(d);
    if (!demux_far(d)) {
        d->duration = INFINITY;
        return MEDIA_OK;
    }
    u64 at = size > 65536 + m->pos ? size - 65536 : m->pos;
    Page p;
    i64 last = -1;
    int st;
    while ((st = find_page(d, &at, &p)) == MEDIA_OK) {
        if (p.serial == m->serial && p.granule > last)
            last = p.granule;
        at = p.body + p.size;
    }
    if (st == MEDIA_WAIT)
        return st;
    d->duration = last > m->skip ? (f64)(last - m->skip) / m->rate : NAN;
    return MEDIA_OK;
}

/**
 * Read pages up to the first sound.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int ogg_header(MediaDemuxer* d) {
    Ogg* m = d->my;
    if (!m->pos)
        m->pos = d->base;
    while (!m->chosen || m->heads > 0) {
        const int st = read_page(d);
        if (st != MEDIA_OK)
            return st;
    }
    return read_length(d);
}

/**
 * Read the next packet.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int ogg_next(MediaDemuxer* d, MediaPacket* out) {
    Ogg* m = d->my;
    while (m->qat == m->q.n) {
        m->q.n = m->qat = 0;
        const int st    = read_page(d);
        if (st != MEDIA_OK)
            return st;
    }
    *out = m->q.p[m->qat++];
    return MEDIA_OK;
}

/**
 * Halve the file until the page before a time is found.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int ogg_seek(MediaDemuxer* d, f64 t) {
    Ogg* m         = d->my;
    const i64 want = (i64)(MIN(t, 1e9) * m->rate) + m->skip;
    u64 lo = d->base, hi = demux_far(d) ? demux_size(d) : lo;
    while (hi > lo + 8192) {
        const u64 mid = lo + (hi - lo) / 2;
        u64 at        = mid;
        Page p;
        int st;
        while ((st = find_page(d, &at, &p)) == MEDIA_OK && at < hi &&
               (p.serial != m->serial || p.granule < 0))
            at = p.body + p.size;
        if (st == MEDIA_WAIT)
            return st;
        if (st == MEDIA_OK && at < hi && p.granule < want)
            lo = at;
        else
            hi = mid;
    }
    drop_queue(m);
    m->pos   = lo;
    m->timed = false;
    m->t     = 0;
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void ogg_jump(MediaDemuxer* d, u64 at) {
    Ogg* m   = d->my;
    m->pos   = at;
    m->timed = false;
    drop_queue(m);
}

const DemuxOps ogg_ops = {"audio/ogg", sizeof(Ogg), ogg_header, ogg_next,
                          ogg_seek,    ogg_jump,    ogg_free};
