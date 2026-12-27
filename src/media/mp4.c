#include "mp4.h"

#define MAX_SAMPLES (8u << 20)

typedef struct Sample {
    u64 at;
    i64 dts;
    i32 cto;
    u32 size, dur;
    bool key;
} Sample;

typedef struct Mp4Track {
    u32 id, scale;
    int index;
    bool video, pcm;
    f64 shift;
    u32 dur, size, flags;
    i64 end;
    VEC(Sample) s;
    size_t next;
} Mp4Track;

typedef struct Fragment {
    u64 at;
    f64 t;
} Fragment;

typedef struct Mp4 {
    Mp4Track t[MAX_TRACKS];
    int n;
    u64 pos;
    bool fragmented;
    f64 scale, length;
    VEC(Fragment) index;
} Mp4;

/**
 * Drop the samples of a track.
 * @param t (Mp4Track*)
 * @return (void)
 */
static void drop_samples(Mp4Track* t) {
    vec_free(&t->s);
    t->next = 0;
}

/**
 * Forget the tracks, for a new header or for good.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
static void drop_tracks(MediaDemuxer* d) {
    Mp4* m = d->my;
    for (int i = 0; i < m->n; i++)
        drop_samples(&m->t[i]);
    memset(m->t, 0, sizeof m->t);
    m->n = 0;
    for (int i = 0; i < d->ntracks; i++)
        media_format_unref(d->tracks[i]);
    d->ntracks = 0;
}

/**
 * Free the state of the format.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
static void mp4_free(MediaDemuxer* d) {
    Mp4* m = d->my;
    if (!m)
        return;
    for (int i = 0; i < m->n; i++)
        drop_samples(&m->t[i]);
    vec_free(&m->index);
}

typedef struct Tables {
    Str stts, ctts, stsc, stsz, stco, stss;
    bool wide;
} Tables;

/**
 * Return entry i of a table after its header; zero past the end.
 * @param t (Str)
 * @param head (size_t)
 * @param size (size_t) of an entry
 * @param i (size_t)
 * @param field (size_t) offset in the entry
 * @param n (int) bytes of the field
 * @return (u64)
 */
static u64 cell(Str t, size_t head, size_t size, size_t i, size_t field, int n) {
    const size_t at = head + i * size + field;
    return at + (size_t)n <= t.n ? be(t.p + at, n) : 0;
}

/**
 * Return how many entries of a table are really there.
 * @param t (Str)
 * @param head (size_t) of the table, whose last four bytes are the count
 * @param size (size_t) of an entry
 * @return (size_t)
 */
static size_t rows(Str t, size_t head, size_t size) {
    if (t.n < head)
        return 0;
    const u64 n = be(t.p + head - 4, 4), fit = (t.n - head) / size;
    return (size_t)MIN(n, fit);
}

/**
 * Work out the places and sizes of all samples from chunks.
 * @param t (Mp4Track*)
 * @param x (const Tables*)
 * @param frame (u32) bytes of a PCM frame: a chunk of those is one sample. 0: not PCM
 * @return (bool)
 */
static bool place_samples(Mp4Track* t, const Tables* x, u32 frame) {
    if (x->stsz.n < 12)
        return false;
    const u64 fixed = be(x->stsz.p + 4, 4), said = be(x->stsz.p + 8, 4);
    const size_t count  = fixed ? (size_t)said : rows(x->stsz, 12, 4);
    const size_t chunks = rows(x->stco, 8, x->wide ? 8 : 4), runs = rows(x->stsc, 8, 12);
    size_t made = 0, run = 0;
    for (size_t c = 0; c < chunks && made < count; c++) {
        while (run + 1 < runs && cell(x->stsc, 8, 12, run + 1, 0, 4) <= c + 1)
            run++;
        u64 at  = cell(x->stco, 8, x->wide ? 8 : 4, c, 0, x->wide ? 8 : 4);
        u64 per = MIN(cell(x->stsc, 8, 12, run, 4, 4), count - made);
        if (frame) {
            if (per * frame > MAX_PACKET || t->s.n >= MAX_SAMPLES)
                return false;
            if (per)
                vec_push(&t->s, (Sample){.at   = at,
                                         .dts  = (i64)made,
                                         .size = (u32)(per * frame),
                                         .dur  = (u32)per,
                                         .key  = true});
            made += per;
            continue;
        }
        if (t->s.n + per > MAX_SAMPLES)
            return false;
        for (u64 i = 0; i < per; i++, made++) {
            const u32 size = fixed ? (u32)fixed : (u32)cell(x->stsz, 12, 4, made, 0, 4);
            vec_push(&t->s, (Sample){.at = at, .size = size});
            at += size;
        }
    }
    return true;
}

/**
 * Give the samples of a track their times and key marks.
 * @param t (Mp4Track*)
 * @param x (const Tables*)
 * @return (void)
 */
static void time_samples(Mp4Track* t, const Tables* x) {
    size_t at = 0;
    i64 dts   = 0;
    for (size_t r = 0, n = rows(x->stts, 8, 8); r < n && at < t->s.n; r++) {
        const u64 count = cell(x->stts, 8, 8, r, 0, 4), dur = cell(x->stts, 8, 8, r, 4, 4);
        for (u64 i = 0; i < count && at < t->s.n; i++, at++) {
            t->s.p[at].dts = dts;
            t->s.p[at].dur = (u32)dur;
            dts += (i64)dur;
        }
    }
    for (; at < t->s.n; at++)
        t->s.p[at].dts = dts;
    at = 0;
    for (size_t r = 0, n = rows(x->ctts, 8, 8); r < n && at < t->s.n; r++) {
        const u64 count = cell(x->ctts, 8, 8, r, 0, 4);
        for (u64 i = 0; i < count && at < t->s.n; i++, at++)
            t->s.p[at].cto = (i32)(u32)cell(x->ctts, 8, 8, r, 4, 4);
    }
    if (!x->stss.p || !t->video) {
        for (at = 0; at < t->s.n; at++)
            t->s.p[at].key = true;
        return;
    }
    for (size_t r = 0, n = rows(x->stss, 8, 4); r < n; r++) {
        const u64 i = cell(x->stss, 8, 4, r, 0, 4);
        if (i && i <= t->s.n)
            t->s.p[i - 1].key = true;
    }
}

/**
 * Read the sample table of a track.
 * @param t (Mp4Track*)
 * @param stbl (Str)
 * @param f (const MediaFormat*)
 * @return (bool)
 */
static bool read_index(Mp4Track* t, Str stbl, const MediaFormat* f) {
    Tables x = {0};
    Mp4Box b;
    while (mp4_box(&stbl, &b))
        switch (b.type) {
        case BOX('s', 't', 't', 's'):
            x.stts = b.b;
            break;
        case BOX('c', 't', 't', 's'):
            x.ctts = b.b;
            break;
        case BOX('s', 't', 's', 'c'):
            x.stsc = b.b;
            break;
        case BOX('s', 't', 's', 'z'):
            x.stsz = b.b;
            break;
        case BOX('c', 'o', '6', '4'):
            x.wide = true;
        case BOX('s', 't', 'c', 'o'):
            x.stco = b.b;
            break;
        case BOX('s', 't', 's', 's'):
            x.stss = b.b;
            break;
        default:
            break;
        }
    if (!x.stsz.p)
        return true;
    const u32 frame = t->pcm ? (u32)(f->bits / 8 * f->channels) : 0;
    if (!place_samples(t, &x, frame))
        return false;
    if (!frame)
        time_samples(t, &x);
    return true;
}

/**
 * Read an edit list: how much earlier or later the track starts, in seconds.
 * @param elst (Str)
 * @param movie (f64) time scale of the movie
 * @param media (f64) of the track
 * @return (f64)
 */
static f64 read_edits(Str elst, f64 movie, f64 media) {
    if (elst.n < 8)
        return 0;
    const bool wide = elst.p[0] == 1;
    f64 shift       = 0;
    for (size_t i = 0, n = rows(elst, 8, wide ? 20 : 12); i < n && i < 2; i++) {
        const u64 dur = cell(elst, 8, wide ? 20 : 12, i, 0, wide ? 8 : 4);
        const u64 raw = cell(elst, 8, wide ? 20 : 12, i, wide ? 8 : 4, wide ? 8 : 4);
        const i64 at  = wide ? (i64)raw : (i64)(i32)(u32)raw;
        if (at != -1)
            return shift - (f64)at / media;
        shift += (f64)dur / movie;
    }
    return shift;
}

/**
 * Tell by how many quarter turns the matrix of a tkhd box turns the picture.
 * @param tkhd (Str)
 * @return (int)
 */
static int read_turn(Str tkhd) {
    const size_t at = tkhd.n && tkhd.p[0] == 1 ? 52 : 40;
    if (tkhd.n < at + 36)
        return 0;
    const i32 a = (i32)be(tkhd.p + at, 4), b = (i32)be(tkhd.p + at + 4, 4);
    return a > 0 ? 0 : b > 0 ? 1 : a < 0 ? 2 : b < 0 ? 3 : 0;
}

/**
 * Return by how much the edit list of a track moves it; 0 without one.
 * @param s (Str) the trak box
 * @param movie (u32) units a second of the file
 * @param track (u32) units a second of the track
 * @return (f64)
 */
static f64 shift_of(Str s, u32 movie, u32 track) {
    Str edts, elst;
    return mp4_find(s, BOX('e', 'd', 't', 's'), &edts) &&
                   mp4_find(edts, BOX('e', 'l', 's', 't'), &elst)
               ? read_edits(elst, movie, track)
               : 0;
}

/**
 * Read a trak box and add its track when it can be played.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (bool) false when it is damaged
 */
static bool read_track(MediaDemuxer* d, Str s) {
    Mp4* m   = d->my;
    Str tkhd = {0}, mdia, mdhd, hdlr, minf, stbl, stsd;
    if (m->n == MAX_TRACKS || !mp4_find(s, BOX('t', 'k', 'h', 'd'), &tkhd) || tkhd.n < 24 ||
        !mp4_find(s, BOX('m', 'd', 'i', 'a'), &mdia) ||
        !mp4_find(mdia, BOX('m', 'd', 'h', 'd'), &mdhd) || mdhd.n < 24 ||
        !mp4_find(mdia, BOX('h', 'd', 'l', 'r'), &hdlr) || hdlr.n < 12 ||
        !mp4_find(mdia, BOX('m', 'i', 'n', 'f'), &minf) ||
        !mp4_find(minf, BOX('s', 't', 'b', 'l'), &stbl) ||
        !mp4_find(stbl, BOX('s', 't', 's', 'd'), &stsd))
        return true;
    const u32 kind   = (u32)be(hdlr.p + 8, 4);
    const bool video = kind == BOX('v', 'i', 'd', 'e');
    if (!video && kind != BOX('s', 'o', 'u', 'n'))
        return true;
    MediaFormat* f = mp4_format(stsd, video);
    if (!f)
        return true;
    if (video)
        f->turn = read_turn(tkhd);
    Mp4Track* t = &m->t[m->n];
    *t          = (Mp4Track){.id    = (u32)be(tkhd.p + (tkhd.p[0] == 1 ? 20 : 12), 4),
                             .scale = (u32)be(mdhd.p + (mdhd.p[0] == 1 ? 20 : 12), 4),
                             .video = video,
                             .pcm   = f->codec == CODEC_PCM};
    if (!t->scale || (t->pcm && (f->bits < 8 || f->bits > 64))) {
        media_format_unref(f);
        return true;
    }
    t->shift      = shift_of(s, m->scale, t->scale);
    const bool ok = read_index(t, stbl, f);
    t->index      = demux_track_add(d, f);
    if (!ok || t->index < 0) {
        drop_samples(t);
        return false;
    }
    m->n++;
    return true;
}

/**
 * Read the defaults that fragments refer to.
 * @param m (Mp4*)
 * @param s (Str) the mvex box
 * @return (void)
 */
static void read_defaults(Mp4* m, Str s) {
    Mp4Box b;
    m->fragmented = true;
    while (mp4_box(&s, &b)) {
        if (b.type == BOX('m', 'e', 'h', 'd') && b.b.n >= 8 && !(m->length > 0))
            m->length = (f64)be(b.b.p + 4, b.b.p[0] == 1 && b.b.n >= 12 ? 8 : 4) / m->scale;
        if (b.type != BOX('t', 'r', 'e', 'x') || b.b.n < 24)
            continue;
        for (int i = 0; i < m->n; i++)
            if (m->t[i].id == (u32)be(b.b.p + 4, 4)) {
                m->t[i].dur   = (u32)be(b.b.p + 12, 4);
                m->t[i].size  = (u32)be(b.b.p + 16, 4);
                m->t[i].flags = (u32)be(b.b.p + 20, 4);
            }
    }
}

/**
 * Read the moov box: tracks, their indexes, the duration.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (bool)
 */
static bool read_movie(MediaDemuxer* d, Str s) {
    Mp4* m = d->my;
    Str mvhd, mvex;
    drop_tracks(d);
    m->scale  = 1000;
    m->length = 0;
    if (mp4_find(s, BOX('m', 'v', 'h', 'd'), &mvhd) && mvhd.n >= 32) {
        const bool wide = mvhd.p[0] == 1;
        const u64 scale = be(mvhd.p + (wide ? 20 : 12), 4),
                  len   = be(mvhd.p + (wide ? 24 : 16), wide ? 8 : 4);
        m->scale        = scale ? (f64)scale : 1000;
        m->length       = len == UINT32_MAX || len == UINT64_MAX ? 0 : (f64)len / m->scale;
    }
    Mp4Box b;
    for (Str c = s; mp4_box(&c, &b);) {
        if (b.type == BOX('t', 'r', 'a', 'k') && !read_track(d, b.b))
            return false;
        if (b.type == BOX('p', 's', 's', 'h'))
            d->protected = true;
    }
    if (mp4_find(s, BOX('m', 'v', 'e', 'x'), &mvex))
        read_defaults(m, mvex);
    for (int i = 0; i < m->n && !m->fragmented; i++)
        if (m->t[i].s.n) {
            const Sample* z = &vec_last(&m->t[i].s);
            const f64 end   = (f64)(z->dts + z->dur) / m->t[i].scale + m->t[i].shift;
            m->length       = MAX(m->length, MIN(end, m->length > 0 ? m->length + 1 : end));
        }
    d->duration = m->length > 0 ? m->length : m->fragmented ? INFINITY : NAN;
    return m->n > 0 || d->protected;
}

typedef struct Top {
    u32 type;
    u64 at, body, end;
} Top;

/**
 * Read the header of the box at `at` of the file.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @param out (Top*)
 * @return (int)
 */
static int top_box(MediaDemuxer* d, u64 at, Top* out) {
    u8 b[16];
    int st = demux_read(d, at, b, 8);
    if (st != MEDIA_OK)
        return st;
    u64 size  = be(b, 4);
    out->type = (u32)be(b + 4, 4);
    out->at   = at;
    out->body = at + 8;
    if (size == 1) {
        st = demux_read(d, at + 8, b + 8, 8);
        if (st != MEDIA_OK)
            return st;
        size      = be(b + 8, 8);
        out->body = at + 16;
    }
    if (size && (size < out->body - at || size > UINT64_MAX - at))
        return MEDIA_BAD;
    out->end = size ? at + size : UINT64_MAX;
    return MEDIA_OK;
}

/**
 * Read a whole box of the file into memory; the caller frees out.
 * @param d (MediaDemuxer*)
 * @param t (const Top*)
 * @param out (Buf*)
 * @return (int)
 */
static int load(MediaDemuxer* d, const Top* t, Buf* out) {
    u64 end = t->end == UINT64_MAX ? demux_size(d) : t->end;
    if (end == UINT64_MAX || end < t->body || end - t->body > MAX_HEADER)
        return MEDIA_BAD;
    const u64 size = demux_size(d);
    if (size != UINT64_MAX && end > size)
        return MEDIA_END;
    const size_t n = (size_t)(end - t->body);
    buf_reserve(out, n + 1);
    const int st = demux_read(d, t->body, out->p, n);
    out->n       = st == MEDIA_OK ? n : 0;
    return st;
}

/**
 * Read the index of segments that DASH files start with, and how long they are together.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @param end (u64) of the box in the file
 * @return (void)
 */
static void read_sidx(MediaDemuxer* d, Str s, u64 end) {
    Mp4* m = d->my;
    if (s.n < 12 || m->index.n)
        return;
    const bool wide = s.p[0] == 1;
    const size_t at = wide ? 28 : 20;
    const u64 scale = be(s.p + 8, 4);
    if (s.n < at + 4 || !scale)
        return;
    f64 t     = (f64)be(s.p + 12, wide ? 8 : 4) / (f64)scale;
    u64 place = end + be(s.p + (wide ? 20 : 16), wide ? 8 : 4);
    for (size_t i = 0, n = (size_t)be(s.p + at + 2, 2); i < n && at + 4 + i * 12 + 12 <= s.n; i++) {
        const u8* r = (const u8*)s.p + at + 4 + i * 12;
        if (r[0] & 128)
            break;
        vec_push(&m->index, (Fragment){place, t});
        place += be(r, 4) & 0x7FFFFFFF;
        t += (f64)be(r + 4, 4) / (f64)scale;
        if (i + 1 == n && place == demux_size(d) && !(m->length > 0))
            d->duration = t;
    }
}

/**
 * Read a trun box: samples of a track.
 * @param t (Mp4Track*)
 * @param s (Str)
 * @param base (u64)
 * @param at (u64*) where the data goes on, moves behind what is read
 * @param dts (i64*)
 * @param d (const u32*) duration, size and flags unless the box has its own
 * @return (bool)
 */
static bool read_run(Mp4Track* t, Str s, u64 base, u64* at, i64* dts, const u32* d) {
    if (s.n < 8)
        return false;
    const u32 flags = (u32)be(s.p, 4) & 0xFFFFFF, n = (u32)be(s.p + 4, 4);
    size_t k = 8;
    if (flags & 1) {
        if (s.n < k + 4)
            return false;
        *at = base + (u64)(i64)(i32)(u32)be(s.p + k, 4);
        k += 4;
    }
    const bool first = flags & 4;
    u32 first_flags  = 0;
    if (first) {
        if (s.n < k + 4)
            return false;
        first_flags = (u32)be(s.p + k, 4);
        k += 4;
    }
    const size_t row = 4 * (size_t)__builtin_popcount(flags & 0xF00);
    if ((row && n > (s.n - k) / row) || n > MAX_SAMPLES || t->s.n + n > MAX_SAMPLES ||
        (!row && n > 65536))
        return false;
    for (u32 i = 0; i < n; i++) {
        u32 v[4] = {d[0], d[1], first && !i ? first_flags : d[2], 0};
        for (int f = 0; f < 4; f++)
            if (flags & (0x100u << f)) {
                v[f] = (u32)be(s.p + k, 4);
                k += 4;
            }
        vec_push(&t->s, (Sample){.at   = *at,
                                 .dts  = *dts,
                                 .cto  = (i32)v[3],
                                 .size = v[1],
                                 .dur  = v[0],
                                 .key  = !t->video || !(v[2] & 0x10000)});
        *at += v[1];
        *dts += v[0];
    }
    return true;
}

/**
 * Read a traf box: what a fragment holds of one track.
 * @param m (Mp4*)
 * @param s (Str)
 * @param moof (u64)
 * @param at (u64*) where the data of the track before ended
 * @return (bool)
 */
static bool read_part(Mp4* m, Str s, u64 moof, u64* at) {
    Str tfhd, tfdt;
    if (!mp4_find(s, BOX('t', 'f', 'h', 'd'), &tfhd) || tfhd.n < 8)
        return false;
    const u32 flags = (u32)be(tfhd.p, 4) & 0xFFFFFF, id = (u32)be(tfhd.p + 4, 4);
    Mp4Track* t = NULL;
    for (int i = 0; i < m->n && !t; i++)
        if (m->t[i].id == id)
            t = &m->t[i];
    if (!t)
        return true;
    size_t k = 8;
    u32 v[3] = {t->dur, t->size, t->flags};
    u64 base = flags & 0x20000 ? moof : *at;
    if (flags & 1) {
        base = tfhd.n >= k + 8 ? be(tfhd.p + k, 8) : 0;
        k += 8;
    }
    k += flags & 2 ? 4 : 0;
    for (int i = 0; i < 3; i++)
        if (flags & (8u << i)) {
            v[i] = tfhd.n >= k + 4 ? (u32)be(tfhd.p + k, 4) : 0;
            k += 4;
        }
    i64 dts = t->end;
    if (mp4_find(s, BOX('t', 'f', 'd', 't'), &tfdt) && tfdt.n >= (tfdt.p[0] == 1 ? 12u : 8u))
        dts = (i64)be(tfdt.p + 4, tfdt.p[0] == 1 ? 8 : 4);
    if (dts < 0 || dts > INT64_MAX / 4)
        return false;
    *at = base;
    Mp4Box b;
    while (mp4_box(&s, &b)) {
        if (b.type == BOX('t', 'r', 'u', 'n') && !read_run(t, b.b, base, at, &dts, v))
            return false;
    }
    t->end = dts;
    return true;
}

/**
 * Return the time of a sample in seconds.
 * @param t (const Mp4Track*)
 * @param v (i64)
 * @return (f64)
 */
static f64 seconds(const Mp4Track* t, i64 v) { return (f64)v / t->scale + t->shift; }

/**
 * Note where a fragment is, so that seeking finds it again.
 * @param m (Mp4*)
 * @param at (u64)
 * @param t (f64)
 * @return (void)
 */
static void note_fragment(Mp4* m, u64 at, f64 t) {
    size_t i = m->index.n;
    while (i > 0 && m->index.p[i - 1].at > at)
        i--;
    if ((i > 0 && m->index.p[i - 1].at == at) || m->index.n >= MAX_SAMPLES)
        return;
    vec_insert(&m->index, i, (Fragment){at, t});
}

/**
 * Read a moof box: the samples of all tracks in it.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @param at (u64) of the box in the file
 * @return (bool)
 */
static bool read_fragment(MediaDemuxer* d, Str s, u64 at) {
    Mp4* m   = d->my;
    u64 data = at;
    Mp4Box b;
    for (int i = 0; i < m->n; i++)
        drop_samples(&m->t[i]);
    while (mp4_box(&s, &b))
        if (b.type == BOX('t', 'r', 'a', 'f') && !read_part(m, b.b, at, &data))
            return false;
    f64 first = INFINITY;
    for (int i = 0; i < m->n; i++)
        if (m->t[i].s.n)
            first = MIN(first, seconds(&m->t[i], m->t[i].s.p[0].dts));
    if (first < INFINITY)
        note_fragment(m, at, first);
    return true;
}

/**
 * Take the next box of the file, whatever it is; MEDIA_OK also when it says nothing.
 * @param d (MediaDemuxer*)
 * @param type (u32*) gets what it was
 * @return (int)
 */
static int step(MediaDemuxer* d, u32* type) {
    Mp4* m = d->my;
    Top t;
    int st = top_box(d, m->pos, &t);
    if (st != MEDIA_OK)
        return st;
    Buf b   = {0};
    bool ok = true;
    *type   = t.type;
    if (t.type == BOX('m', 'o', 'o', 'v') || t.type == BOX('m', 'o', 'o', 'f') ||
        t.type == BOX('s', 'i', 'd', 'x')) {
        st = load(d, &t, &b);
        if (st != MEDIA_OK) {
            buf_free(&b);
            return st;
        }
        if (t.type == BOX('m', 'o', 'o', 'v')) {
            ok = read_movie(d, buf_str(&b));
            d->headers += d->ready;
        } else if (t.type == BOX('s', 'i', 'd', 'x'))
            read_sidx(d, buf_str(&b), t.end);
        else
            ok = !d->ready || read_fragment(d, buf_str(&b), t.at);
        buf_free(&b);
    }
    if (!ok)
        return MEDIA_BAD;
    if (t.end == UINT64_MAX)
        return MEDIA_END;
    m->pos = t.end;
    return MEDIA_OK;
}

/**
 * Return where the fragments read last end, -INFINITY when they are empty.
 * @param m (const Mp4*)
 * @return (f64)
 */
static f64 fragment_end(const Mp4* m) {
    f64 end = -INFINITY;
    for (int i = 0; i < m->n; i++)
        if (m->t[i].s.n && (m->t[i].video || end == -INFINITY))
            end = seconds(&m->t[i], m->t[i].end);
    return end;
}

/**
 * Read the list of fragments that a file can end with: where they are and when they start.
 * @param m (Mp4*)
 * @param s (Str) the mfra box
 * @return (void)
 */
static void read_places(Mp4* m, Str s) {
    Str list;
    if (!mp4_find(s, BOX('t', 'f', 'r', 'a'), &list) || list.n < 16)
        return;
    const u32 id = (u32)be(list.p + 4, 4), sizes = (u32)be(list.p + 8, 4);
    const size_t each = list.p[0] == 1 ? 8 : 4, n = (size_t)be(list.p + 12, 4),
                 step = 2 * each + 3 + (sizes & 3) + (sizes >> 2 & 3) + (sizes >> 4 & 3);
    for (int k = 0; k < m->n; k++)
        for (size_t i = 0; m->t[k].id == id && i < n && 16 + (i + 1) * step <= list.n; i++) {
            const char* r = list.p + 16 + i * step;
            const u64 at  = be(r + each, (int)each);
            if (!m->index.n || at > vec_last(&m->index).at)
                note_fragment(m, at, seconds(&m->t[k], (i64)be(r, (int)each)));
        }
}

/**
 * Find out where the last fragment ends by the list at the end of the file, which not all have.
 * @param d (MediaDemuxer*)
 * @return (int) MEDIA_WAIT, or whatever: it may still not be known
 */
static int last_end(MediaDemuxer* d) {
    Mp4* m         = d->my;
    const u64 size = demux_size(d);
    u8 b[16];
    Top t;
    Buf in = {0};
    int st = size < 32 ? MEDIA_END : demux_read(d, size - 16, b, 16);
    if (st != MEDIA_OK || be(b + 4, 4) != BOX('m', 'f', 'r', 'o') || be(b + 12, 4) > size)
        return st;
    st = top_box(d, size - be(b + 12, 4), &t);
    if (st == MEDIA_OK && t.type == BOX('m', 'f', 'r', 'a'))
        st = load(d, &t, &in);
    if (st == MEDIA_OK)
        read_places(m, buf_str(&in));
    in.n = 0;
    if (st == MEDIA_OK && m->index.n)
        st = top_box(d, vec_last(&m->index).at, &t);
    if (st == MEDIA_OK && m->index.n && t.type == BOX('m', 'o', 'o', 'f'))
        st = load(d, &t, &in);
    if (st == MEDIA_OK && in.n && read_fragment(d, buf_str(&in), t.at) && fragment_end(m) > 0)
        d->duration = fragment_end(m);
    for (int i = 0; i < m->n; i++)
        drop_samples(&m->t[i]);
    buf_free(&in);
    return st;
}

/**
 * Find out how long a file of fragments is that does not say so itself: by the index behind its
 * header, by the list at its end, or by going through all of it when it is here.
 * @param d (MediaDemuxer*)
 * @return (int) MEDIA_WAIT, else MEDIA_OK, known or not
 */
static int find_length(MediaDemuxer* d) {
    enum { MOST_BOXES = 200000 };

    Mp4* m         = d->my;
    const u64 from = m->pos;
    Top t;
    u32 type;
    if (demux_size(d) == UINT64_MAX)
        return MEDIA_OK;
    int st = top_box(d, from, &t);
    if (st == MEDIA_OK && t.type == BOX('s', 'i', 'd', 'x')) {
        st = step(d, &type);
        if (st == MEDIA_WAIT)
            return st;
    }
    if (st == MEDIA_OK && d->duration == INFINITY && (d->whole || demux_far(d)))
        st = last_end(d);
    if (d->whole && d->duration == INFINITY) {
        f64 end  = 0;
        d->ready = true;
        for (size_t i = 0, seen = 0;
             i < MOST_BOXES && seen < MAX_SAMPLES && step(d, &type) == MEDIA_OK; i++) {
            if (type != BOX('m', 'o', 'o', 'f'))
                continue;
            end = MAX(end, fragment_end(m));
            for (int k = 0; k < m->n; k++)
                seen += m->t[k].s.n;
        }
        d->ready = false;
        if (end > 0)
            d->duration = end;
    }
    m->pos = from;
    return st == MEDIA_WAIT ? st : MEDIA_OK;
}

/**
 * Read boxes until the tracks are known, and the duration if there is a way.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int mp4_header(MediaDemuxer* d) {
    Mp4* m   = d->my;
    u32 type = m->fragmented ? BOX('m', 'o', 'o', 'v') : 0;
    if (m->pos < d->base)
        m->pos = d->base;
    while (type != BOX('m', 'o', 'o', 'v')) {
        const int st = step(d, &type);
        if (st != MEDIA_OK)
            return st;
    }
    return m->fragmented && d->duration == INFINITY ? find_length(d) : MEDIA_OK;
}

/**
 * Return the track whose next sample comes first, NULL when all were read.
 * @param m (Mp4*)
 * @return (Mp4Track*)
 */
static Mp4Track* first_due(Mp4* m) {
    Mp4Track* best = NULL;
    f64 at         = INFINITY;
    for (int i = 0; i < m->n; i++) {
        Mp4Track* t = &m->t[i];
        if (t->next < t->s.n && seconds(t, t->s.p[t->next].dts) < at) {
            at   = seconds(t, t->s.p[t->next].dts);
            best = t;
        }
    }
    return best;
}

/**
 * Read the sample that comes next in time.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int mp4_next(MediaDemuxer* d, MediaPacket* out) {
    Mp4* m = d->my;
    for (;;) {
        Mp4Track* t = first_due(m);
        if (t) {
            const Sample* s = &t->s.p[t->next];
            out->track      = t->index;
            out->dts        = seconds(t, s->dts);
            out->pts        = seconds(t, s->dts + s->cto);
            out->dur        = (f64)s->dur / t->scale;
            out->key        = s->key;
            const int st    = demux_take(d, s->at, s->size, out);
            if (st == MEDIA_OK)
                t->next++;
            return st;
        }
        if (!m->fragmented)
            return MEDIA_END;
        d->done = m->pos;
        u32 type;
        const int st = step(d, &type);
        if (st != MEDIA_OK)
            return st;
    }
}

/**
 * Return the last key sample shown at or before a time, or the first one; -1 without samples.
 * @param t (const Mp4Track*)
 * @param at (f64)
 * @return (ptrdiff_t)
 */
static ptrdiff_t key_before(const Mp4Track* t, f64 at) {
    size_t lo = 0, hi = t->s.n;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (seconds(t, t->s.p[mid].dts) <= at)
            lo = mid + 1;
        else
            hi = mid;
    }
    ptrdiff_t i = (ptrdiff_t)MIN(lo + 4, t->s.n) - 1;
    for (; i >= 0; i--)
        if (t->s.p[i].key && seconds(t, t->s.p[i].dts + t->s.p[i].cto) <= at + 1e-6)
            return i;
    return -1;
}

/**
 * Put all tracks where a time needs them, within the samples that are known.
 * @param m (Mp4*)
 * @param at (f64)
 * @return (bool) false when the pictures at that time start before what is known
 */
static bool place(Mp4* m, f64 at) {
    bool found = true;
    for (int i = 0; i < m->n; i++) {
        Mp4Track* t       = &m->t[i];
        const ptrdiff_t k = key_before(t, at);
        t->next           = k < 0 ? 0 : (size_t)k;
        if (t->video && k < 0)
            found = false;
    }
    return found;
}

/**
 * Seek in a file of fragments: from the last one known to start before, look for the right one.
 * @param d (MediaDemuxer*)
 * @param at (f64)
 * @return (int)
 */
static int seek_fragments(MediaDemuxer* d, f64 at) {
    Mp4* m         = d->my;
    const u64 back = m->pos;
    size_t i       = m->index.n;
    if (!i)
        return MEDIA_OK;
    while (i > 1 && m->index.p[i - 1].t > at)
        i--;
    u64 good = m->index.p[i - 1].at, last;
    int st   = MEDIA_OK;
    u32 type;
    m->pos = good;
    do {
        last = m->pos;
        st   = step(d, &type);
        if (st == MEDIA_OK && type == BOX('m', 'o', 'o', 'f') && place(m, at))
            good = last;
    } while (st == MEDIA_OK && !(fragment_end(m) > at));
    if (st == MEDIA_WAIT || st == MEDIA_BAD) {
        m->pos = back;
        return st;
    }
    m->pos = good;
    do
        st = step(d, &type);
    while (st == MEDIA_OK && type != BOX('m', 'o', 'o', 'f'));
    place(m, at);
    return st == MEDIA_END ? MEDIA_OK : st;
}

/**
 * Go to a time.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int mp4_seek(MediaDemuxer* d, f64 t) {
    Mp4* m = d->my;
    if (m->fragmented)
        return seek_fragments(d, t);
    place(m, t);
    return MEDIA_OK;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void mp4_jump(MediaDemuxer* d, u64 at) {
    Mp4* m = d->my;
    m->pos = at;
    for (int i = 0; i < m->n; i++)
        drop_samples(&m->t[i]);
}

const DemuxOps mp4_ops = {"video/mp4", sizeof(Mp4), mp4_header, mp4_next,
                          mp4_seek,    mp4_jump,    mp4_free};
