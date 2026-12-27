#include "mux.h"
#include <math.h>

/**
 * Append a number of n bytes, the highest first.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int)
 * @return (void)
 */
static void put_be(Buf* b, u64 v, int n) {
    while (n-- > 0)
        buf_putc(b, (char)(v >> 8 * n));
}

/**
 * Append the name and the size of an element.
 * @param b (Buf*)
 * @param id (u32)
 * @param n (u64)
 * @return (void)
 */
static void put_head(Buf* b, u32 id, u64 n) {
    put_be(b, id, id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1);
    put_be(b, n | 1ULL << 56, 8);
}

/**
 * Append an element with another buffer in it, which is freed.
 * @param b (Buf*)
 * @param id (u32)
 * @param in (Buf*)
 * @return (void)
 */
static void put_element(Buf* b, u32 id, Buf* in) {
    put_head(b, id, in->n);
    buf_puts(b, buf_str(in));
    buf_free(in);
}

/**
 * Append an element that holds text or bytes.
 * @param b (Buf*)
 * @param id (u32)
 * @param s (Str)
 * @return (void)
 */
static void put_text(Buf* b, u32 id, Str s) {
    put_head(b, id, s.n);
    buf_puts(b, s);
}

/**
 * Append an element that holds a number.
 * @param b (Buf*)
 * @param id (u32)
 * @param v (u64)
 * @return (void)
 */
static void put_number(Buf* b, u32 id, u64 v) {
    int n = 1;
    while (n < 8 && v >> 8 * n)
        n++;
    put_head(b, id, (u64)n);
    put_be(b, v, n);
}

/**
 * Append the description of a track.
 * @param out (Buf*)
 * @param f (const MediaFormat*)
 * @param number (int)
 * @return (void)
 */
static void webm_track(Buf* out, const MediaFormat* f, int number) {
    Buf t = {0}, in = {0};
    const bool video = f->kind == MEDIA_VIDEO;
    put_number(&t, 0xD7, (u64)number);
    put_number(&t, 0x73C5, (u64)number);
    put_number(&t, 0x83, video ? 1 : 2);
    put_text(&t, 0x86,
             video                    ? S("V_MPEG4/ISO/AVC")
             : f->codec == CODEC_OPUS ? S("A_OPUS")
                                      : S("A_AAC"));
    put_text(&t, 0x63A2, buf_str(&f->config));
    if (video) {
        put_number(&in, 0xB0, (u64)f->w);
        put_number(&in, 0xBA, (u64)f->h);
    } else {
        union {
            f64 d;
            u64 u;
        } rate = {.d = f->rate};

        put_head(&in, 0xB5, 8);
        put_be(&in, rate.u, 8);
        put_number(&in, 0x9F, (u64)f->channels);
    }
    put_element(&t, video ? 0xE0 : 0xE1, &in);
    put_element(out, 0xAE, &t);
}

/**
 * Append what a WebM file starts with. The segment has no size: it goes on until the file ends.
 * @param m (const Muxer*)
 * @param out (Buf*)
 * @return (void)
 */
static void webm_header(const Muxer* m, Buf* out) {
    Buf b = {0};
    put_number(&b, 0x4286, 1);
    put_number(&b, 0x42F7, 1);
    put_number(&b, 0x42F2, 4);
    put_number(&b, 0x42F3, 8);
    put_text(&b, 0x4282, S("webm"));
    put_number(&b, 0x4287, 4);
    put_number(&b, 0x4285, 2);
    put_element(out, 0x1A45DFA3, &b);
    put_be(out, 0x18538067, 4);
    put_be(out, 0x01ffffffffffffff, 8);
    put_number(&b, 0x2AD7B1, 1000000);
    put_text(&b, 0x4D80, S("GigaBrowse"));
    put_text(&b, 0x5741, S("GigaBrowse"));
    put_element(out, 0x1549A966, &b);
    for (int k = 0; k < MEDIA_KINDS; k++)
        if (m->fmt[k])
            webm_track(&b, m->fmt[k], k + 1);
    put_element(out, 0x1654AE6B, &b);
}

/**
 * Append a cluster with the samples of both tracks in the order of their times. A block says its
 * time in 16 bits: a new cluster starts when they do not suffice.
 * @param s (const Samples[MEDIA_KINDS]) one for each kind
 * @param out (Buf*)
 * @return (void)
 */
static void webm_samples(const Samples s[MEDIA_KINDS], Buf* out) {
    size_t at[MEDIA_KINDS] = {0};
    Buf cluster            = {0};
    i64 start              = 0;
    while (at[0] < s[0].n || at[1] < s[1].n) {
        const int k     = at[0] >= s[0].n                       ? 1
                          : at[1] >= s[1].n                     ? 0
                          : s[1].p[at[1]].at < s[0].p[at[0]].at ? 1
                                                                : 0;
        const Sample* x = &s[k].p[at[k]++];
        const i64 ms    = llround(x->at * 1000);
        if (cluster.n && (ms - start > 30000 || ms < start))
            put_element(out, 0x1F43B675, &cluster);
        if (!cluster.n) {
            start = MAX(ms, 0);
            put_number(&cluster, 0xE7, (u64)start);
        }
        put_head(&cluster, 0xA3, x->n + 4);
        buf_putc(&cluster, (char)(0x80 | (k + 1)));
        put_be(&cluster, (u64)(ms - start), 2);
        buf_putc(&cluster, (char)(x->key ? 0x80 : 0));
        buf_put(&cluster, x->data, x->n);
    }
    if (cluster.n)
        put_element(out, 0x1F43B675, &cluster);
}

/**
 * Append a box with another buffer in it, which is freed.
 * @param b (Buf*)
 * @param type (const char*)
 * @param in (Buf*)
 * @return (void)
 */
static void put_box(Buf* b, const char* type, Buf* in) {
    put_be(b, in->n + 8, 4);
    buf_put(b, type, 4);
    buf_puts(b, buf_str(in));
    buf_free(in);
}

/**
 * Append zeros.
 * @param b (Buf*)
 * @param n (int)
 * @return (void)
 */
static void put_zeros(Buf* b, int n) {
    while (n-- > 0)
        buf_putc(b, 0);
}

/**
 * Append the matrix that leaves pictures as they are.
 * @param b (Buf*)
 * @return (void)
 */
static void put_matrix(Buf* b) {
    static const u32 one[] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
    for (int i = 0; i < 9; i++)
        put_be(b, one[i], 4);
}

/**
 * Return how many units of time a second has in a track.
 * @param f (const MediaFormat*)
 * @return (int)
 */
static int scale_of(const MediaFormat* f) { return f->kind == MEDIA_VIDEO ? 90000 : f->rate; }

/**
 * Append a descriptor of MPEG-4 systems.
 * @param b (Buf*)
 * @param tag (u8)
 * @param in (Buf*) shorter than 128 bytes; freed
 * @return (void)
 */
static void put_descriptor(Buf* b, u8 tag, Buf* in) {
    buf_putc(b, (char)tag);
    buf_putc(b, (char)in->n);
    buf_puts(b, buf_str(in));
    buf_free(in);
}

/**
 * Append the box that has the setup of a codec.
 * @param b (Buf*)
 * @param f (const MediaFormat*)
 * @return (void)
 */
static void put_setup(Buf* b, const MediaFormat* f) {
    Buf in = {0}, low = {0}, mid = {0};
    if (f->codec == CODEC_H264) {
        buf_puts(&in, buf_str(&f->config));
        put_box(b, "avcC", &in);
        return;
    }
    if (f->codec == CODEC_OPUS) {
        const u8 head[] = {0, (u8)f->channels, 1, 0x38, 0, 0, 0xbb, 0x80, 0, 0, 0};
        buf_put(&in, head, sizeof head);
        put_box(b, "dOps", &in);
        return;
    }
    buf_puts(&low, buf_str(&f->config));
    put_be(&mid, 0x4015, 2);
    put_zeros(&mid, 11);
    put_descriptor(&mid, 5, &low);
    put_be(&low, 0, 3);
    put_descriptor(&low, 4, &mid);
    put_be(&mid, 2, 1);
    put_descriptor(&low, 6, &mid);
    put_be(&in, 0, 4);
    put_descriptor(&in, 3, &low);
    put_box(b, "esds", &in);
}

/**
 * Append the stbl of a track, whose tables are empty: the samples are in the fragments.
 * @param out (Buf*)
 * @param f (const MediaFormat*)
 * @return (void)
 */
static void put_stbl(Buf* out, const MediaFormat* f) {
    static const char* const tables[] = {"stts", "stsc", "stsz", "stco"};
    Buf stbl = {0}, stsd = {0}, entry = {0}, b = {0};
    put_zeros(&entry, 6);
    put_be(&entry, 1, 2);
    if (f->kind == MEDIA_VIDEO) {
        put_zeros(&entry, 16);
        put_be(&entry, (u64)f->w, 2);
        put_be(&entry, (u64)f->h, 2);
        put_be(&entry, 0x480000, 4);
        put_be(&entry, 0x480000, 4);
        put_zeros(&entry, 4);
        put_be(&entry, 1, 2);
        put_zeros(&entry, 32);
        put_be(&entry, 24, 2);
        put_be(&entry, 0xffff, 2);
    } else {
        put_zeros(&entry, 8);
        put_be(&entry, (u64)f->channels, 2);
        put_be(&entry, 16, 2);
        put_zeros(&entry, 4);
        put_be(&entry, (u64)f->rate << 16, 4);
    }
    put_setup(&entry, f);
    put_zeros(&stsd, 4);
    put_be(&stsd, 1, 4);
    put_box(&stsd,
            f->codec == CODEC_H264   ? "avc1"
            : f->codec == CODEC_OPUS ? "Opus"
                                     : "mp4a",
            &entry);
    put_box(&stbl, "stsd", &stsd);
    for (int i = 0; i < 4; i++) {
        put_zeros(&b, i == 2 ? 12 : 8);
        put_box(&stbl, tables[i], &b);
    }
    put_box(out, "stbl", &stbl);
}

/**
 * Append the trak of a track.
 * @param out (Buf*)
 * @param f (const MediaFormat*)
 * @param number (int)
 * @return (void)
 */
static void put_trak(Buf* out, const MediaFormat* f, int number) {
    const bool video = f->kind == MEDIA_VIDEO;
    Buf trak = {0}, mdia = {0}, minf = {0}, b = {0}, dref = {0};
    put_be(&b, 7, 4);
    put_zeros(&b, 8);
    put_be(&b, (u64)number, 4);
    put_zeros(&b, 20);
    put_be(&b, video ? 0 : 0x0100, 2);
    put_zeros(&b, 2);
    put_matrix(&b);
    put_be(&b, video ? (u64)f->w << 16 : 0, 4);
    put_be(&b, video ? (u64)f->h << 16 : 0, 4);
    put_box(&trak, "tkhd", &b);
    put_zeros(&b, 12);
    put_be(&b, (u64)scale_of(f), 4);
    put_zeros(&b, 4);
    put_be(&b, 0x55c4, 2);
    put_zeros(&b, 2);
    put_box(&mdia, "mdhd", &b);
    put_zeros(&b, 8);
    buf_puts(&b, video ? S("vide") : S("soun"));
    put_zeros(&b, 13);
    put_box(&mdia, "hdlr", &b);
    if (video)
        put_be(&b, 1, 4);
    put_zeros(&b, 8);
    put_box(&minf, video ? "vmhd" : "smhd", &b);
    put_be(&dref, 0, 4);
    put_be(&dref, 1, 4);
    put_be(&b, 1, 4);
    put_box(&dref, "url ", &b);
    put_box(&b, "dref", &dref);
    put_box(&minf, "dinf", &b);
    put_stbl(&minf, f);
    put_box(&mdia, "minf", &minf);
    put_box(&trak, "mdia", &mdia);
    put_box(out, "trak", &trak);
}

/**
 * Append what an MP4 file starts with.
 * @param m (const Muxer*)
 * @param out (Buf*)
 * @return (void)
 */
static void mp4_header(const Muxer* m, Buf* out) {
    Buf b = {0}, moov = {0}, mvex = {0};
    buf_puts(&b, S("iso5\0\0\2\0iso5iso6mp41"));
    put_box(out, "ftyp", &b);
    put_zeros(&b, 12);
    put_be(&b, 1000, 4);
    put_zeros(&b, 4);
    put_be(&b, 0x10000, 4);
    put_be(&b, 0x0100, 2);
    put_zeros(&b, 10);
    put_matrix(&b);
    put_zeros(&b, 24);
    put_be(&b, MEDIA_KINDS + 1, 4);
    put_box(&moov, "mvhd", &b);
    for (int k = 0; k < MEDIA_KINDS; k++) {
        if (!m->fmt[k])
            continue;
        put_trak(&moov, m->fmt[k], k + 1);
        put_be(&b, 0, 4);
        put_be(&b, (u64)k + 1, 4);
        put_be(&b, 1, 4);
        put_zeros(&b, 12);
        put_box(&mvex, "trex", &b);
    }
    put_box(&moov, "mvex", &mvex);
    put_box(out, "moov", &moov);
}

/**
 * Append the traf of a track.
 * @param out (Buf*)
 * @param f (const MediaFormat*)
 * @param k (int) MediaKind
 * @param s (const Samples*)
 * @param data (u64) where its bytes start, counted from the moof
 * @return (void)
 */
static void put_traf(Buf* out, const MediaFormat* f, int k, const Samples* s, u64 data) {
    Buf traf = {0}, b = {0};
    const int scale = scale_of(f);
    i64 at          = llround(s->p[0].at * scale);
    put_be(&b, 0x020000, 4);
    put_be(&b, (u64)k + 1, 4);
    put_box(&traf, "tfhd", &b);
    put_be(&b, 1u << 24, 4);
    put_be(&b, (u64)MAX(at, 0), 8);
    put_box(&traf, "tfdt", &b);
    put_be(&b, 0x701, 4);
    put_be(&b, s->n, 4);
    put_be(&b, data, 4);
    for (size_t i = 0; i < s->n; i++) {
        const Sample* x = &s->p[i];
        const f64 end   = i + 1 < s->n ? s->p[i + 1].at : x->at + x->dur;
        const i64 next  = llround(end * scale);
        put_be(&b, (u64)CLAMP(next - at, 1, 1 << 30), 4);
        put_be(&b, x->n, 4);
        put_be(&b, x->key ? 0x02000000 : 0x01010000, 4);
        at = MAX(next, at + 1);
    }
    put_box(&traf, "trun", &b);
    put_box(out, "traf", &traf);
}

/**
 * Append a fragment.
 * @param m (Muxer*)
 * @param s (const Samples[MEDIA_KINDS]) one for each kind
 * @param out (Buf*)
 * @return (void)
 */
static void mp4_samples(Muxer* m, const Samples s[MEDIA_KINDS], Buf* out) {
    u64 head = 8 + 16 + 8;
    Buf moof = {0}, b = {0};
    if (!s[0].n && !s[1].n)
        return;
    for (int k = 0; k < MEDIA_KINDS; k++)
        if (s[k].n)
            head += 8 + 16 + 20 + 20 + 12 * s[k].n;
    put_be(&b, 0, 4);
    put_be(&b, ++m->fragments, 4);
    put_box(&moof, "mfhd", &b);
    for (int k = 0; k < MEDIA_KINDS; k++) {
        if (!s[k].n)
            continue;
        put_traf(&moof, m->fmt[k], k, &s[k], head);
        for (size_t i = 0; i < s[k].n; i++)
            head += s[k].p[i].n;
    }
    put_box(out, "moof", &moof);
    for (int k = 0; k < MEDIA_KINDS; k++)
        for (size_t i = 0; i < s[k].n; i++)
            buf_put(&b, s[k].p[i].data, s[k].p[i].n);
    put_box(out, "mdat", &b);
}

/**
 * Append what a file starts with.
 * @param m (const Muxer*)
 * @param out (Buf*)
 * @return (void)
 */
void mux_header(const Muxer* m, Buf* out) {
    (m->type == RECORD_WEBM ? webm_header : mp4_header)(m, out);
}

/**
 * Append samples to a file.
 * @param m (Muxer*)
 * @param s (const Samples[MEDIA_KINDS]) one for each kind
 * @param out (Buf*)
 * @return (void)
 */
void mux_samples(Muxer* m, const Samples s[MEDIA_KINDS], Buf* out) {
    if (m->type == RECORD_WEBM)
        webm_samples(s, out);
    else
        mp4_samples(m, s, out);
}
