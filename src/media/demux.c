#include "demux.h"

#define LATEST 1e9

/**
 * Make a format with one reference and nothing known but its kind and codec.
 * @param kind (MediaKind)
 * @param codec (MediaCodec)
 * @return (MediaFormat*)
 */
MediaFormat* media_format_new(MediaKind kind, MediaCodec codec) {
    MediaFormat* f = xcalloc(1, sizeof *f);
    f->refs        = 1;
    f->kind        = (u8)kind;
    f->codec       = (u8)codec;
    return f;
}

/**
 * Add a reference to a format and return it.
 * @param f (MediaFormat*)
 * @return (MediaFormat*)
 */
MediaFormat* media_format_ref(MediaFormat* f) {
    if (f)
        __atomic_add_fetch(&f->refs, 1, __ATOMIC_RELAXED);
    return f;
}

/**
 * Drop a reference to a format; NULL is allowed.
 * @param f (MediaFormat*)
 * @return (void)
 */
void media_format_unref(MediaFormat* f) {
    if (!f || __atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL))
        return;
    buf_free(&f->config);
    free(f);
}

/**
 * Tell whether one decoder can go on from packets of a to packets of b.
 * @param a (const MediaFormat*)
 * @param b (const MediaFormat*)
 * @return (bool)
 */
bool media_format_same(const MediaFormat* a, const MediaFormat* b) {
    return a == b ||
           (a && b && a->kind == b->kind && a->codec == b->codec && a->encrypted == b->encrypted &&
            a->w == b->w && a->h == b->h && a->turn == b->turn && a->primaries == b->primaries &&
            a->transfer == b->transfer && a->matrix == b->matrix && a->full == b->full &&
            a->rate == b->rate && a->channels == b->channels && a->bits == b->bits &&
            a->floats == b->floats && a->big == b->big && a->law == b->law &&
            str_eq(buf_str(&a->config), buf_str(&b->config)));
}

/**
 * Free what a packet holds and zero it.
 * @param p (MediaPacket*)
 * @return (void)
 */
void media_packet_free(MediaPacket* p) {
    media_format_unref(p->fmt);
    free(p->data);
    *p = (MediaPacket){0};
}

/**
 * Add a stretch of time to a sorted set, joining those that are at most gap apart.
 * @param s (MediaSpans*)
 * @param from (f64)
 * @param to (f64)
 * @param gap (f64)
 * @return (void)
 */
void media_spans_add(MediaSpans* s, f64 from, f64 to, f64 gap) {
    if (!(to > from))
        return;
    size_t i = s->n;
    while (i > 0 && s->p[i - 1].to + gap >= from)
        i--;
    size_t end = i;
    while (end < s->n && s->p[end].from <= to + gap) {
        from = MIN(from, s->p[end].from);
        to   = MAX(to, s->p[end].to);
        end++;
    }
    if (end == i) {
        vec_insert(s, i, (MediaSpan){from, to});
        return;
    }
    s->p[i] = (MediaSpan){from, to};
    memmove(s->p + i + 1, s->p + end, (s->n - end) * sizeof *s->p);
    s->n -= end - i - 1;
}

/**
 * Keep of s only what is in `with` too.
 * @param s (MediaSpans*)
 * @param with (const MediaSpans*)
 * @return (void)
 */
void media_spans_cut(MediaSpans* s, const MediaSpans* with) {
    MediaSpans out = {0};
    for (size_t i = 0, k = 0; i < s->n && k < with->n;) {
        f64 a = MAX(s->p[i].from, with->p[k].from), b = MIN(s->p[i].to, with->p[k].to);
        if (b > a)
            vec_push(&out, (MediaSpan){a, b});
        if (s->p[i].to < with->p[k].to)
            i++;
        else
            k++;
    }
    vec_free(s);
    *s = out;
}

/**
 * Return the stretch that holds t, borrowed, or NULL.
 * @param s (const MediaSpans*)
 * @param t (f64)
 * @return (const MediaSpan*)
 */
const MediaSpan* media_spans_at(const MediaSpans* s, f64 t) {
    for (size_t i = 0; i < s->n; i++)
        if (t >= s->p[i].from && t < s->p[i].to)
            return &s->p[i];
    return NULL;
}

static const MediaElsewhere* g_elsewhere;

/**
 * Read files and decode Vorbis elsewhere from now on; NULL: here.
 * @param e (const MediaElsewhere*)
 * @return (void)
 */
void media_set_elsewhere(const MediaElsewhere* e) { g_elsewhere = e; }

/**
 * Return who reads files in place of this process, or NULL.
 * @return (const MediaElsewhere*)
 */
const MediaElsewhere* media_elsewhere(void) { return g_elsewhere; }

/**
 * Return our own copy of the name of a container, NULL for one that is not among them.
 * @param type (Str)
 * @return (const char*)
 */
static const char* known_type(Str type) {
    static const DemuxOps* const all[] = {&mp4_ops, &mkv_ops,  &ts_ops,   &ogg_ops,
                                          &mp3_ops, &adts_ops, &flac_ops, &wav_ops};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (str_eq(type, str_c(all[i]->type)))
            return all[i]->type;
    return NULL;
}

/**
 * Have a step done elsewhere and note what is known of the file then.
 * @param d (MediaDemuxer*)
 * @param step (DemuxStep)
 * @param t (f64)
 * @param at (u64)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int ask_away(MediaDemuxer* d, DemuxStep step, f64 t, u64 at, MediaPacket* out) {
    MediaFacts f = {.duration = NAN};
    int st       = d->away->demux(d->there, step, t, at, out, &f);
    for (int i = 0; i < d->ntracks; i++)
        media_format_unref(d->tracks[i]);
    d->ntracks = MIN(f.ntracks, MAX_TRACKS);
    for (int i = 0; i < d->ntracks; i++)
        d->tracks[i] = media_format_ref(f.tracks[i]);
    d->duration  = f.duration;
    d->protected = f.protected;
    d->done      = f.done;
    d->headers   = f.headers;
    d->ready     = f.headers > 0;
    d->type      = known_type(f.type);
    if (out && st == MEDIA_OK)
        out->fmt = media_format_ref(d->tracks[out->track]);
    return st;
}

/**
 * Make a demuxer; what the container is shows when there are bytes.
 * @param r (MediaReader)
 * @return (MediaDemuxer*)
 */
MediaDemuxer* media_demux_new(MediaReader r) {
    MediaDemuxer* d = xcalloc(1, sizeof *d);
    d->r            = r;
    d->duration     = NAN;
    d->away         = g_elsewhere;
    d->there        = d->away ? d->away->demux_open(r) : NULL;
    return d;
}

/**
 * Free a demuxer; NULL is allowed.
 * @param d (MediaDemuxer*)
 * @return (void)
 */
void media_demux_free(MediaDemuxer* d) {
    if (!d)
        return;
    if (d->away)
        d->away->demux_close(d->there);
    if (d->ops && d->ops->free)
        d->ops->free(d);
    for (int i = 0; i < d->ntracks; i++)
        media_format_unref(d->tracks[i]);
    free(d->my);
    free(d);
}

/**
 * Add a track; the demuxer takes the format.
 * @param d (MediaDemuxer*)
 * @param f (MediaFormat*)
 * @return (int) its index, -1 when there are too many
 */
int demux_track_add(MediaDemuxer* d, MediaFormat* f) {
    if (d->ntracks == MAX_TRACKS) {
        media_format_unref(f);
        return -1;
    }
    d->protected |= f->encrypted;
    d->tracks[d->ntracks] = f;
    return d->ntracks++;
}

/**
 * Read the data of a packet whose track and times are filled in already.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @param n (size_t)
 * @param out (MediaPacket*)
 * @return (int)
 */
int demux_take(MediaDemuxer* d, u64 at, size_t n, MediaPacket* out) {
    if (n > MAX_PACKET)
        return MEDIA_BAD;
    char* data = xmalloc(n ? n : 1);
    int st     = demux_read(d, at, data, n);
    if (st != MEDIA_OK) {
        free(data);
        return st;
    }
    out->data = data;
    out->n    = n;
    out->fmt  = media_format_ref(d->tracks[out->track]);
    return MEDIA_OK;
}

/**
 * Return the size of the file, UINT64_MAX when it is not known.
 * @param d (const MediaDemuxer*)
 * @return (u64)
 */
u64 demux_size(const MediaDemuxer* d) { return d->r.size ? d->r.size(d->r.ud) : UINT64_MAX; }

/**
 * Tell whether the end of the file can be read without waiting for all before it.
 * @param d (const MediaDemuxer*)
 * @return (bool)
 */
bool demux_far(const MediaDemuxer* d) {
    return d->r.far && d->r.far(d->r.ud) && demux_size(d) != UINT64_MAX;
}

/**
 * Tell the container by its first bytes; NULL when none fits.
 * @param p (const u8*) 12 bytes
 * @return (const DemuxOps*)
 */
static const DemuxOps* sniff(const u8* p) {
    static const char* const boxes[] = {"ftyp", "styp", "moov", "moof", "mdat", "free",
                                        "skip", "wide", "sidx", "emsg", "prft", "pnot"};
    for (size_t i = 0; i < ARRAY_LEN(boxes); i++)
        if (!memcmp(p + 4, boxes[i], 4))
            return &mp4_ops;
    if (be(p, 4) == 0x1A45DFA3 || be(p, 4) == 0x1F43B675)
        return &mkv_ops;
    if (!memcmp(p, "OggS", 4))
        return &ogg_ops;
    if (!memcmp(p, "fLaC", 4))
        return &flac_ops;
    if ((!memcmp(p, "RIFF", 4) || !memcmp(p, "RF64", 4)) && !memcmp(p + 8, "WAVE", 4))
        return &wav_ops;
    if (p[0] == 0x47)
        return &ts_ops;
    if (p[0] == 0xFF && (p[1] & 0xF6) == 0xF0)
        return &adts_ops;
    if (p[0] == 0xFF && (p[1] & 0xE0) == 0xE0)
        return &mp3_ops;
    return NULL;
}

/**
 * Find the first frame of an MP3 that starts with something else, as some do.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int hunt(MediaDemuxer* d) {
    u8 b[4096];
    size_t n = sizeof b;
    u64 size = demux_size(d);
    if (size != UINT64_MAX && size < d->base + n)
        n = size > d->base ? (size_t)(size - d->base) : 0;
    int st = n < 12 ? MEDIA_BAD : demux_read(d, d->base, b, n);
    if (st != MEDIA_OK)
        return st == MEDIA_WAIT ? st : MEDIA_BAD;
    for (size_t i = 0; i + 4 <= n; i++) {
        Mp3Head h, h2;
        if (!mp3_parse(b + i, &h) || i + (size_t)h.size + 4 > n)
            continue;
        if (mp3_parse(b + i + h.size, &h2) && h2.rate == h.rate) {
            d->base += i;
            d->ops = &mp3_ops;
            return MEDIA_OK;
        }
    }
    return MEDIA_BAD;
}

/**
 * Find out what container the bytes are, past the ID3 tag that sound may start with.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
static int identify(MediaDemuxer* d) {
    u8 b[12];
    int st = demux_read(d, d->base, b, sizeof b);
    if (st != MEDIA_OK)
        return st == MEDIA_END ? MEDIA_BAD : st;
    if (!memcmp(b, "ID3", 3)) {
        const u64 n =
            (u64)(b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127);
        d->base += n + 10 + (b[5] & 16 ? 10 : 0);
        return identify(d);
    }
    d->ops = sniff(b);
    if (!d->ops) {
        st = hunt(d);
        if (st != MEDIA_OK)
            return st;
    }
    d->type = d->ops->type;
    d->my   = xcalloc(1, d->ops->size);
    return MEDIA_OK;
}

/**
 * Read what comes before the first packet; there are no tracks until it answers MEDIA_OK.
 * @param d (MediaDemuxer*)
 * @return (int)
 */
int media_demux_header(MediaDemuxer* d) {
    if (d->ready)
        return MEDIA_OK;
    if (d->away)
        return ask_away(d, DEMUX_HEADER, 0, d->whole, NULL);
    int st = d->ops ? MEDIA_OK : identify(d);
    if (st == MEDIA_OK)
        st = d->ops->header(d);
    if (st != MEDIA_OK)
        return st == MEDIA_END ? MEDIA_BAD : st;
    d->ready = true;
    d->headers++;
    return MEDIA_OK;
}

/**
 * Read the next packet of any track, which the caller frees.
 * @param d (MediaDemuxer*)
 * @param out (MediaPacket*)
 * @return (int)
 */
int media_demux_next(MediaDemuxer* d, MediaPacket* out) {
    *out = (MediaPacket){0};
    if (d->away)
        return ask_away(d, DEMUX_NEXT, 0, 0, out);
    int st = media_demux_header(d);
    return st == MEDIA_OK ? d->ops->next(d, out) : st;
}

/**
 * Go to a time, or as near before it as the file allows.
 * @param d (MediaDemuxer*)
 * @param t (f64)
 * @return (int)
 */
int media_demux_seek(MediaDemuxer* d, f64 t) {
    if (d->away)
        return ask_away(d, DEMUX_SEEK, t, 0, NULL);
    int st = media_demux_header(d);
    return st == MEDIA_OK ? d->ops->seek(d, MIN(MAX(t, 0), LATEST)) : st;
}

/**
 * Go on at another byte, where a new segment starts, with the tracks as they are.
 * @param d (MediaDemuxer*)
 * @param at (u64)
 * @return (void)
 */
void media_demux_jump(MediaDemuxer* d, u64 at) {
    if (d->away) {
        ask_away(d, DEMUX_JUMP, 0, at, NULL);
        return;
    }
    d->done = at;
    if (d->ready)
        d->ops->jump(d, at);
    else
        d->base = at;
}

/**
 * Return the number of tracks.
 * @param d (const MediaDemuxer*)
 * @return (int)
 */
int media_demux_tracks(const MediaDemuxer* d) { return d->ntracks; }

/**
 * Return the format of track i, borrowed.
 * @param d (const MediaDemuxer*)
 * @param i (int)
 * @return (MediaFormat*)
 */
MediaFormat* media_demux_track(const MediaDemuxer* d, int i) { return d->tracks[i]; }

/**
 * Find out how long a file is that is all there and did not say so in its header.
 * @param f (MediaFile*)
 * @return (f64) seconds, NAN when it cannot be told
 */
f64 media_file_duration(MediaFile* f) {
    MediaDemuxer* d = media_demux_new(media_file_reader(f));
    d->whole        = true;
    const f64 t = media_demux_header(d) == MEDIA_OK && isfinite(d->duration) ? d->duration : NAN;
    media_demux_free(d);
    return t;
}

/**
 * Return the duration in seconds, NAN when it is not known.
 * @param d (const MediaDemuxer*)
 * @return (f64)
 */
f64 media_demux_duration(const MediaDemuxer* d) { return d->duration; }

/**
 * Tell whether some track is encrypted for a DRM system.
 * @param d (const MediaDemuxer*)
 * @return (bool)
 */
bool media_demux_protected(const MediaDemuxer* d) { return d->protected; }

/**
 * Return where the bytes start that may still be read, for a stream that is not kept.
 * @param d (const MediaDemuxer*)
 * @return (u64)
 */
u64 media_demux_done(const MediaDemuxer* d) { return d->done; }

/**
 * Return the MIME type of the container, NULL while it is not known.
 * @param d (const MediaDemuxer*)
 * @return (const char*)
 */
const char* media_demux_type(const MediaDemuxer* d) { return d->type; }

/**
 * Return how many headers were met; new formats come with each.
 * @param d (const MediaDemuxer*)
 * @return (u32)
 */
u32 media_demux_headers(const MediaDemuxer* d) { return d->headers; }

/**
 * Read n bits, at most 32; zeros past the end.
 * @param b (Bits*)
 * @param n (int)
 * @return (u32)
 */
u32 bits_get(Bits* b, int n) {
    u32 v = 0;
    for (; n > 0; n--, b->at++)
        v = v << 1 | (b->at / 8 < b->n ? b->p[b->at / 8] >> (7 - b->at % 8) & 1 : 0);
    return v;
}

/**
 * Read an unsigned Exp-Golomb number.
 * @param b (Bits*)
 * @return (u32)
 */
u32 bits_ue(Bits* b) {
    int zeros = 0;
    while (zeros < 32 && b->at / 8 < b->n && !bits_get(b, 1))
        zeros++;
    return zeros >= 32 ? 0 : (1u << zeros) - 1 + bits_get(b, zeros);
}

/**
 * Read a signed Exp-Golomb number.
 * @param b (Bits*)
 * @return (i32)
 */
i32 bits_se(Bits* b) {
    const u32 v = bits_ue(b);
    return v & 1 ? (i32)(v / 2 + 1) : -(i32)(v / 2);
}
