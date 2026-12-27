#include "demux.h"
#include <stdio.h>

#define UNKNOWN UINT64_MAX

enum {
    ID_EBML       = 0x1A45DFA3,
    ID_SEGMENT    = 0x18538067,
    ID_SEEKHEAD   = 0x114D9B74,
    ID_SEEK       = 0x4DBB,
    ID_SEEKID     = 0x53AB,
    ID_SEEKPOS    = 0x53AC,
    ID_INFO       = 0x1549A966,
    ID_SCALE      = 0x2AD7B1,
    ID_DURATION   = 0x4489,
    ID_TRACKS     = 0x1654AE6B,
    ID_ENTRY      = 0xAE,
    ID_NUMBER     = 0xD7,
    ID_TYPE       = 0x83,
    ID_CODEC      = 0x86,
    ID_PRIVATE    = 0x63A2,
    ID_DEFAULTDUR = 0x23E383,
    ID_VIDEO      = 0xE0,
    ID_WIDTH      = 0xB0,
    ID_HEIGHT     = 0xBA,
    ID_COLOUR     = 0x55B0,
    ID_MATRIX     = 0x55B1,
    ID_RANGE      = 0x55B9,
    ID_TRANSFER   = 0x55BA,
    ID_PRIMARIES  = 0x55BB,
    ID_AUDIO      = 0xE1,
    ID_RATE       = 0xB5,
    ID_CHANNELS   = 0x9F,
    ID_BITS       = 0x6264,
    ID_ENCODINGS  = 0x6D80,
    ID_ENCODING   = 0x6240,
    ID_COMPRESS   = 0x5034,
    ID_ALGO       = 0x4254,
    ID_SETTINGS   = 0x4255,
    ID_ENCRYPT    = 0x5035,
    ID_CLUSTER    = 0x1F43B675,
    ID_TIME       = 0xE7,
    ID_SIMPLE     = 0xA3,
    ID_GROUP      = 0xA0,
    ID_BLOCK      = 0xA1,
    ID_BLOCKDUR   = 0x9B,
    ID_REFERENCE  = 0xFB,
    ID_CUES       = 0x1C53BB6B,
    ID_CUEPOINT   = 0xBB,
    ID_CUETIME    = 0xB3,
    ID_CUETRACK   = 0xB7,
    ID_CUECLUSTER = 0xF1
};

typedef struct MkvTrack {
    u64 number;
    int index;
    f64 dur;
    f64 last;
    Buf prefix;
} MkvTrack;

typedef struct Cue {
    f64 t;
    u64 at;
} Cue;

typedef struct Mkv {
    u64 pos, segment, cues_at;
    f64 scale, cluster;
    bool tracks_known, cues_known;
    MkvTrack t[MAX_TRACKS];
    int n;
    VEC(MediaPacket) q;
    size_t qat;
    VEC(Cue) cues;
} Mkv;

typedef struct Elem {
    u32 id;
    u64 body, size;
} Elem;

/**
 * Drop packets that were not handed out.
 * @param m (Mkv*)
 * @return (void)
 */
static void drop_queue(Mkv* m) {
    for (; m->qat < m->q.n; m->qat++)
        media_packet_free(&m->q.p[m->qat]);
    m->q.n = m->qat = 0;
}

/**
 * Forget the tracks.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
static void drop_tracks(MediaDemuxer* d) {
    Mkv* m = d->my;
    for (int i = 0; i < m->n; i++)
        buf_free(&m->t[i].prefix);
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
static void mkv_free(MediaDemuxer* d) {
    Mkv* m = d->my;
    if (!m)
        return;
    drop_queue(m);
    vec_free(&m->q);
    vec_free(&m->cues);
    drop_tracks(d);
}

/**
 * Read a number of variable length from memory.
 * @param s (Str*) moves behind it
 * @param keep_mark (bool) for ids
 * @param out (u64*) UNKNOWN when all its bits are set
 * @return (bool)
 */
static bool vint(Str* s, bool keep_mark, u64* out) {
    if (!s->n || !s->p[0])
        return false;
    const int n = __builtin_clz((u8)s->p[0]) - 23;
    if (n > 8 || s->n < (size_t)n)
        return false;
    const u64 v = be(s->p, n), ones = ((u64)1 << 7 * n) - 1;
    *out = keep_mark ? v : (v & ones) == ones ? UNKNOWN : v & ones;
    *s   = str_n(s->p + n, s->n - (size_t)n);
    return true;
}

/**
 * Take the next element out of memory.
 * @param s (Str*)
 * @param id (u32*)
 * @param body (Str*)
 * @return (bool)
 */
static bool child(Str* s, u32* id, Str* body) {
    u64 i, n;
    if (!vint(s, true, &i) || i > UINT32_MAX || !vint(s, false, &n))
        return false;
    if (n > s->n)
        n = s->n;
    *id   = (u32)i;
    *body = str_n(s->p, (size_t)n);
    *s    = str_n(s->p + n, s->n - (size_t)n);
    return true;
}

/**
 * Return the unsigned number that an element holds.
 * @param s (Str)
 * @return (u64)
 */
static u64 number(Str s) { return s.n && s.n <= 8 ? be(s.p, (int)s.n) : 0; }

/**
 * Return the floating-point number that an element holds.
 * @param s (Str)
 * @return (f64)
 */
static f64 real(Str s) {
    union {
        u32 u;
        f32 f;
    } a;

    union {
        u64 u;
        f64 f;
    } b;

    if (s.n == 4) {
        a.u = (u32)be(s.p, 4);
        return a.f;
    }
    b.u = s.n == 8 ? be(s.p, 8) : 0;
    return b.f;
}

/**
 * Read the header of the element at m->pos of the file.
 * @param d (MediaDemuxer*)
 * @param out (Elem*)
 * @return (int)
 */
static int element(MediaDemuxer* d, Elem* out) {
    const Mkv* m = d->my;
    u8 b[8];
    u64 at = m->pos;
    int st = demux_read(d, at, b, 1);
    if (st != MEDIA_OK)
        return st;
    int n = b[0] ? __builtin_clz(b[0]) - 23 : 9;
    if (n > 4)
        return MEDIA_BAD;
    if ((st = demux_read(d, at, b, (size_t)n)) != MEDIA_OK)
        return st;
    out->id = (u32)be(b, n);
    at += (u64)n;
    if ((st = demux_read(d, at, b, 1)) != MEDIA_OK)
        return st;
    n = b[0] ? __builtin_clz(b[0]) - 23 : 9;
    if (n > 8)
        return MEDIA_BAD;
    if ((st = demux_read(d, at, b, (size_t)n)) != MEDIA_OK)
        return st;
    Str s = str_n((char*)b, (size_t)n);
    vint(&s, false, &out->size);
    out->body = at + (u64)n;
    return MEDIA_OK;
}

/**
 * Read the content of an element into memory; the caller frees it.
 * @param d (MediaDemuxer*)
 * @param e (const Elem*)
 * @param out (Buf*)
 * @return (int)
 */
static int load(MediaDemuxer* d, const Elem* e, Buf* out) {
    if (e->size > MAX_PACKET)
        return MEDIA_BAD;
    const u64 size = demux_size(d);
    if (size != UNKNOWN && e->body + e->size > size)
        return MEDIA_END;
    buf_reserve(out, (size_t)e->size + 1);
    const int st = demux_read(d, e->body, out->p, (size_t)e->size);
    out->n       = st == MEDIA_OK ? (size_t)e->size : 0;
    return st;
}

/**
 * Tell the codec by its name in the file, and set the format up from its private data.
 * @param f (MediaFormat*)
 * @param id (Str)
 * @param private (Str)
 * @return (void)
 */
static void set_codec(MediaFormat* f, Str id, Str private) {
    static const struct {
        const char* id;
        u8 codec;
    } known[] = {{"V_VP9", CODEC_VP9},
                 {"V_VP8", CODEC_VP8},
                 {"V_AV1", CODEC_AV1},
                 {"V_MPEG4/ISO/AVC", CODEC_H264},
                 {"V_MPEGH/ISO/HEVC", CODEC_HEVC},
                 {"A_OPUS", CODEC_OPUS},
                 {"A_VORBIS", CODEC_VORBIS},
                 {"A_AAC", CODEC_AAC},
                 {"A_FLAC", CODEC_FLAC},
                 {"A_MPEG/L3", CODEC_MP3},
                 {"A_PCM/INT/LIT", CODEC_PCM},
                 {"A_PCM/FLOAT/IEEE", CODEC_PCM}};

    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (str_starts(id, str_c(known[i].id)))
            f->codec = known[i].codec;
    f->floats = str_starts(id, S("A_PCM/FLOAT"));
    if (f->codec == CODEC_FLAC)
        private = private.n >= 42 ? str_sub(private, 8, 42) : S("");
    buf_puts(&f->config, private);
    if (f->codec == CODEC_AAC && !aac_config(private, &f->rate, &f->channels, &f->frames))
        f->codec = CODEC_NONE;
    if (f->codec == CODEC_OPUS)
        f->rate = 48000;
    if ((f->codec < CODEC_AAC) != (f->kind == MEDIA_VIDEO))
        f->codec = CODEC_NONE;
}

/**
 * Read what was done to the packets of a track: nothing, a prefix taken off, or encryption.
 * @param s (Str)
 * @param f (MediaFormat*)
 * @param t (MkvTrack*)
 * @return (void)
 */
static void read_encodings(Str s, MediaFormat* f, MkvTrack* t) {
    u32 id;
    Str one, part, leaf;
    while (child(&s, &id, &one))
        while (id == ID_ENCODING && child(&one, &id, &part)) {
            const u32 what = id;
            u64 algo       = 0;
            if (what == ID_ENCRYPT)
                f->encrypted = true;
            while (what == ID_COMPRESS && child(&part, &id, &leaf)) {
                if (id == ID_ALGO)
                    algo = number(leaf);
                if (id == ID_SETTINGS && !t->prefix.n)
                    buf_puts(&t->prefix, str_sub(leaf, 0, 256));
            }
            if (what == ID_COMPRESS && algo != 3)
                f->codec = CODEC_NONE;
            id = ID_ENCODING;
        }
}

/**
 * Note the colours of the pictures of a track.
 * @param s (Str) a Colour element
 * @param f (MediaFormat*)
 * @return (void)
 */
static void read_colours(Str s, MediaFormat* f) {
    u32 id;
    Str leaf;
    while (child(&s, &id, &leaf)) {
        const u8 v = (u8)MIN(number(leaf), 255);
        if (id == ID_MATRIX)
            f->matrix = v;
        else if (id == ID_TRANSFER)
            f->transfer = v;
        else if (id == ID_PRIMARIES)
            f->primaries = v;
        else if (id == ID_RANGE)
            f->full = v == 2;
    }
}

/**
 * Read the size of pictures or the shape of sound of a track.
 * @param s (Str) a Video or Audio element
 * @param f (MediaFormat*)
 * @return (void)
 */
static void read_details(Str s, MediaFormat* f) {
    u32 id;
    Str leaf;
    while (child(&s, &id, &leaf)) {
        if (id == ID_WIDTH)
            f->w = (int)MIN(number(leaf), 16384);
        else if (id == ID_HEIGHT)
            f->h = (int)MIN(number(leaf), 16384);
        else if (id == ID_COLOUR)
            read_colours(leaf, f);
        else if (id == ID_CHANNELS)
            f->channels = (int)CLAMP(number(leaf), 1, 32);
        else if (id == ID_BITS)
            f->bits = (int)MIN(number(leaf), 64);
        else if (id == ID_RATE)
            f->rate = (int)CLAMP(real(leaf), 1000, 768000);
    }
}

/**
 * Read a TrackEntry and add its track when it can be played.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (void)
 */
static void read_entry(MediaDemuxer* d, Str s) {
    Mkv* m         = d->my;
    MkvTrack t     = {0};
    MediaFormat* f = media_format_new(MEDIA_VIDEO, CODEC_NONE);
    f->rate        = 8000;
    f->channels    = 1;
    u32 id;
    u64 type = 0;
    Str body, codec = S(""), private = S(""), enc = S("");
    while (child(&s, &id, &body)) {
        if (id == ID_NUMBER)
            t.number = number(body);
        else if (id == ID_TYPE)
            type = number(body);
        else if (id == ID_CODEC)
            codec = body;
        else if (id == ID_PRIVATE)
            private = body;
        else if (id == ID_ENCODINGS)
            enc = body;
        else if (id == ID_DEFAULTDUR)
            t.dur = MIN((f64)number(body) / 1e9, 10);
        else if (id == ID_VIDEO || id == ID_AUDIO)
            read_details(body, f);
    }
    f->kind = type == 1 ? MEDIA_VIDEO : MEDIA_AUDIO;
    set_codec(f, codec, private);
    read_encodings(enc, f, &t);
    if (type < 1 || type > 2 || f->codec == CODEC_NONE || (type == 1 && (!f->w || !f->h)) ||
        (f->codec == CODEC_PCM && (f->bits < 8 || f->bits % 8)) || m->n == MAX_TRACKS) {
        media_format_unref(f);
        buf_free(&t.prefix);
        return;
    }
    t.index = demux_track_add(d, f);
    if (t.index < 0) {
        buf_free(&t.prefix);
        return;
    }
    m->t[m->n++] = t;
}

/**
 * Read the places of other parts of the file.
 * @param m (Mkv*)
 * @param s (Str)
 * @return (void)
 */
static void read_seekhead(Mkv* m, Str s) {
    u32 id;
    Str one, leaf;
    while (child(&s, &id, &one)) {
        u64 what = 0, at = 0;
        const bool seek = id == ID_SEEK;
        while (seek && child(&one, &id, &leaf)) {
            if (id == ID_SEEKID)
                what = number(leaf);
            if (id == ID_SEEKPOS)
                at = number(leaf);
        }
        if (what == ID_CUES && at < UINT64_MAX / 2)
            m->cues_at = m->segment + at;
    }
}

/**
 * Read the scale of times and the duration.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (void)
 */
static void read_info(MediaDemuxer* d, Str s) {
    Mkv* m = d->my;
    u32 id;
    Str body;
    f64 len  = NAN;
    m->scale = 1e-3;
    while (child(&s, &id, &body)) {
        if (id == ID_SCALE && number(body))
            m->scale = MIN((f64)number(body) / 1e9, 1);
        if (id == ID_DURATION)
            len = real(body);
    }
    if (len > 0 && len < 1e15)
        d->duration = len * m->scale;
}

/**
 * Read the index of times and clusters.
 * @param m (Mkv*)
 * @param s (Str)
 * @return (void)
 */
static void read_cues(Mkv* m, Str s) {
    u32 id;
    Str point, body, leaf;
    m->cues_known = true;
    m->cues.n     = 0;
    while (child(&s, &id, &point)) {
        if (id != ID_CUEPOINT)
            continue;
        Cue c = {0, 0};
        while (child(&point, &id, &body)) {
            if (id == ID_CUETIME)
                c.t = (f64)number(body) * m->scale;
            const bool places = id == ID_CUETRACK;
            while (places && child(&body, &id, &leaf))
                if (id == ID_CUECLUSTER && number(leaf) < UINT64_MAX / 2)
                    c.at = m->segment + number(leaf);
        }
        if (c.at && (!m->cues.n || c.t >= vec_last(&m->cues).t))
            vec_push(&m->cues, c);
    }
}

/**
 * Read the sizes of the frames in a block; 0 when it is damaged.
 * @param s (Str*) moves to the first frame
 * @param lacing (int) 1 Xiph, 2 fixed, 3 EBML
 * @param sizes (size_t*) 256 of them
 * @return (int) how many frames
 */
static int lace_sizes(Str* s, int lacing, size_t* sizes) {
    if (!s->n)
        return 0;
    const int n  = (u8)s->p[0] + 1;
    size_t total = 0;
    *s           = str_sub(*s, 1, s->n);
    if (lacing == 2) {
        for (int i = 0; i < n; i++)
            sizes[i] = s->n / (size_t)n;
        return n;
    }
    i64 last = 0;
    for (int i = 0; i + 1 < n; i++) {
        if (lacing == 1) {
            size_t v = 0;
            u8 c;
            do {
                if (!s->n)
                    return 0;
                c = (u8)s->p[0];
                v += c;
                *s = str_sub(*s, 1, s->n);
            } while (c == 255);
            sizes[i] = v;
        } else {
            const size_t before = s->n;
            u64 v;
            if (!vint(s, false, &v) || v == UNKNOWN)
                return 0;
            const int bits = (int)(before - s->n) * 7 - 1;
            last           = i ? last + (i64)v - (((i64)1 << bits) - 1) : (i64)v;
            if (last < 0)
                return 0;
            sizes[i] = (size_t)last;
        }
        total += sizes[i];
        if (total > s->n)
            return 0;
    }
    sizes[n - 1] = s->n - total;
    return n;
}

/**
 * Return how long the frame of a packet lasts, 0 when nothing says so.
 * @param f (const MediaFormat*)
 * @param t (const MkvTrack*)
 * @param s (Str)
 * @return (f64)
 */
static f64 frame_time(const MediaFormat* f, const MkvTrack* t, Str s) {
    if (f->codec == CODEC_OPUS)
        return opus_packet_samples(s) / 48000.0;
    if (f->codec == CODEC_AAC)
        return (f64)f->frames / f->rate;
    if (f->codec == CODEC_PCM)
        return (f64)(s.n / (size_t)(f->bits / 8 * f->channels)) / f->rate;
    return t->dur;
}

/**
 * Queue the frames of a block.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @param dur (f64) of the block, 0 when it does not say
 * @param key (int) -1: as its flag says
 * @return (void)
 */
static void read_block(MediaDemuxer* d, Str s, f64 dur, int key) {
    Mkv* m = d->my;
    u64 number_;
    size_t sizes[256];
    if (!vint(&s, false, &number_) || s.n < 3)
        return;
    MkvTrack* t = NULL;
    for (int i = 0; i < m->n && !t; i++)
        if (m->t[i].number == number_)
            t = &m->t[i];
    if (!t)
        return;
    MediaFormat* f  = d->tracks[t->index];
    const i16 delta = (i16)(u16)be(s.p, 2);
    const u8 flags  = (u8)s.p[2];
    f64 at          = (m->cluster + delta) * m->scale;
    s               = str_sub(s, 3, s.n);
    int n           = 1;
    sizes[0]        = s.n;
    if (flags >> 1 & 3)
        n = lace_sizes(&s, flags >> 1 & 3, sizes);
    for (int i = 0; i < n; i++) {
        Str one       = str_sub(s, 0, sizes[i]);
        s             = str_sub(s, sizes[i], s.n);
        MediaPacket p = {.fmt   = media_format_ref(f),
                         .pts   = at,
                         .dts   = at,
                         .dur   = dur > 0 ? dur / n : frame_time(f, t, one),
                         .key   = f->kind == MEDIA_AUDIO || (key < 0 ? flags >> 7 : key),
                         .track = t->index,
                         .n     = t->prefix.n + one.n};
        if (!p.key && at <= t->last)
            p.dts = t->last + 1e-6;
        t->last = p.dts;
        p.data  = xmalloc(p.n + 1);
        if (t->prefix.n)
            memcpy(p.data, t->prefix.p, t->prefix.n);
        if (one.n)
            memcpy(p.data + t->prefix.n, one.p, one.n);
        at += p.dur;
        vec_push(&m->q, p);
    }
}

/**
 * Read a BlockGroup: a block with what is known about it.
 * @param d (MediaDemuxer*)
 * @param s (Str)
 * @return (void)
 */
static void read_group(MediaDemuxer* d, Str s) {
    const Mkv* m = d->my;
    u32 id;
    Str body, block = {0};
    f64 dur  = 0;
    bool key = true;
    while (child(&s, &id, &body)) {
        if (id == ID_BLOCK)
            block = body;
        else if (id == ID_BLOCKDUR)
            dur = (f64)number(body) * m->scale;
        else if (id == ID_REFERENCE)
            key = false;
    }
    if (block.n)
        read_block(d, block, MIN(dur, 3600), key);
}

/**
 * Use the content of an element that was read into memory.
 * @param d (MediaDemuxer*)
 * @param id (u32)
 * @param s (Str)
 * @return (void)
 */
static void use(MediaDemuxer* d, u32 id, Str s) {
    Mkv* m = d->my;
    u32 k;
    Str body;
    switch (id) {
    case ID_SEEKHEAD:
        read_seekhead(m, s);
        break;
    case ID_INFO:
        read_info(d, s);
        break;
    case ID_TRACKS:
        drop_tracks(d);
        while (child(&s, &k, &body))
            if (k == ID_ENTRY)
                read_entry(d, body);
        m->tracks_known = true;
        d->headers += d->ready;
        break;
    case ID_CUES:
        read_cues(m, s);
        break;
    case ID_TIME:
        m->cluster = (f64)number(s);
        break;
    case ID_SIMPLE:
        read_block(d, s, 0, -1);
        break;
    default:
        read_group(d, s);
        break;
    }
}

/**
 * Take the element at the current place, going into segments and clusters.
 * @param d (MediaDemuxer*)
 * @param id (u32*) gets what it was
 * @return (int)
 */
static int step(MediaDemuxer* d, u32* id) {
    Mkv* m = d->my;
    Elem e;
    int st = element(d, &e);
    if (st != MEDIA_OK)
        return st;
    *id = e.id;
    if (e.id == ID_SEGMENT || e.id == ID_CLUSTER) {
        if (e.id == ID_SEGMENT) {
            m->segment    = e.body;
            m->cues.n     = 0;
            m->cues_at    = 0;
            m->cues_known = false;
        }
        m->pos = e.body;
        return MEDIA_OK;
    }
    if (e.size == UNKNOWN || e.size > UINT64_MAX / 2 - e.body)
        return MEDIA_BAD;
    if (e.id == ID_SEEKHEAD || e.id == ID_INFO || e.id == ID_TRACKS || e.id == ID_CUES ||
        e.id == ID_TIME || e.id == ID_SIMPLE || e.id == ID_GROUP) {
        Buf b = {0};
        st    = load(d, &e, &b);
        if (st == MEDIA_OK)
            use(d, e.id, buf_str(&b));
        buf_free(&b);
        if (st != MEDIA_OK)
            return st;
    }
    m->pos = e.body + e.size;
    return MEDIA_OK;
}

/**
 * Read elements until the tracks are known.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int mkv_header(MediaDemuxer* d) {
    Mkv* m = d->my;
    if (!m->pos) {
        m->pos   = d->base;
        m->scale = 1e-3;
    }
    u32 id;
    while (!m->tracks_known) {
        const int st = step(d, &id);
        if (st != MEDIA_OK)
            return st;
        if (id == ID_CLUSTER)
            return MEDIA_BAD;
    }
    return d->ntracks ? MEDIA_OK : MEDIA_BAD;
}

/**
 * Read the next frame.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int mkv_next(MediaDemuxer* d, MediaPacket* out) {
    Mkv* m = d->my;
    u32 id;
    while (m->qat == m->q.n) {
        m->qat = m->q.n = 0;
        d->done         = m->pos;
        const int st    = step(d, &id);
        if (st != MEDIA_OK)
            return st;
    }
    *out = m->q.p[m->qat++];
    return MEDIA_OK;
}

/**
 * Look for the last cluster that starts at or before a time, from the one at m->pos on.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int find_cluster(MediaDemuxer* d, f64 t) {
    Mkv* m   = d->my;
    u64 good = m->pos;
    for (;;) {
        const u64 at = m->pos;
        Elem e;
        int st = element(d, &e);
        if (st == MEDIA_WAIT || st == MEDIA_BAD)
            return st;
        if (st == MEDIA_END)
            break;
        if (e.id == ID_CLUSTER) {
            u32 id;
            m->pos = e.body;
            st     = step(d, &id);
            if (st == MEDIA_WAIT || st == MEDIA_BAD)
                return st;
            if (st == MEDIA_END || (id == ID_TIME && m->cluster * m->scale > t))
                break;
            good = at;
        }
        if (e.size == UNKNOWN)
            m->pos = e.body;
        else
            m->pos = e.body + e.size;
    }
    m->pos = good;
    return MEDIA_OK;
}

/**
 * Go to the cluster that holds a time.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
static int mkv_seek(MediaDemuxer* d, f64 t) {
    Mkv* m         = d->my;
    const u64 back = m->pos;
    int st         = MEDIA_OK;
    u32 id;
    if (!m->cues_known && m->cues_at && demux_far(d) && m->cues_at < demux_size(d)) {
        m->pos = m->cues_at;
        st     = step(d, &id);
        m->pos = back;
        if (st == MEDIA_WAIT)
            return st;
        if (st != MEDIA_OK || id != ID_CUES)
            m->cues_at = 0;
    }
    drop_queue(m);
    if (m->cues.n) {
        size_t i = m->cues.n;
        while (i > 1 && m->cues.p[i - 1].t > t)
            i--;
        m->pos = m->cues.p[i - 1].at;
        return MEDIA_OK;
    }
    m->pos = m->segment;
    st     = find_cluster(d, t);
    drop_queue(m);
    if (st != MEDIA_OK)
        m->pos = back;
    return st;
}

/**
 * Go on at another byte, where a new segment starts.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
static void mkv_jump(MediaDemuxer* d, u64 at) {
    Mkv* m = d->my;
    m->pos = at;
    drop_queue(m);
}

const DemuxOps mkv_ops = {"video/webm", sizeof(Mkv), mkv_header, mkv_next,
                          mkv_seek,     mkv_jump,    mkv_free};
