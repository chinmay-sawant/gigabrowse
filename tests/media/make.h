#ifndef MAKE_H
#define MAKE_H
#include "media.h"
#include <math.h>

enum {
    MAKE_MP4,
    MAKE_FRAG,
    MAKE_MKV,
    MAKE_OGG,
    MAKE_MP3,
    MAKE_ADTS,
    MAKE_WAV,
    MAKE_TS,
    MAKE_COUNT
};

/**
 * Append a number of n bytes, the highest first.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int)
 * @return (void)
 */
static inline void mk_be(Buf* b, u64 v, int n) {
    while (n-- > 0)
        buf_putc(b, (char)(n < 8 ? v >> (n * 8) : 0));
}

/**
 * Append a number of n bytes, the lowest first.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int)
 * @return (void)
 */
static inline void mk_le(Buf* b, u64 v, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(v >> (i * 8)));
}

/**
 * Append n bytes that count up from a number.
 * @param b (Buf*)
 * @param from (int)
 * @param n (int)
 * @return (void)
 */
static inline void mk_fill(Buf* b, int from, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(from + i));
}

/**
 * Append a box of MP4.
 * @param b (Buf*)
 * @param type (const char*)
 * @param in (Buf*) what it holds; freed
 * @return (void)
 */
static inline void mk_box(Buf* b, const char* type, Buf* in) {
    mk_be(b, in->n + 8, 4);
    buf_put(b, type, 4);
    buf_put(b, in->p, in->n);
    buf_free(in);
}

/**
 * Append a sample description of H.264, 320x240, with the colours of HDR (PQ).
 * @param out (Buf*)
 * @return (void)
 */
static inline void mk_stsd(Buf* out) {
    Buf e = {0}, c = {0}, s = {0};
    mk_be(&e, 1, 8);
    mk_be(&e, 0, 8);
    mk_be(&e, 0, 8);
    mk_be(&e, 320, 2);
    mk_be(&e, 240, 2);
    mk_fill(&e, 0, 50);
    buf_puts(&c, S("\1\x64\0\x1e\xff\xe1\0\4\x67\x64\0\x1e\1\0\2\x68\xee"));
    mk_box(&e, "avcC", &c);
    buf_puts(&c, S("nclx\0\x09\0\x10\0\x09\x80"));
    mk_box(&e, "colr", &c);
    mk_be(&s, 0, 4);
    mk_be(&s, 1, 4);
    mk_box(&s, "avc1", &e);
    mk_box(out, "stsd", &s);
}

/**
 * Append the moov of one picture track, 25 a second, every 5th a key picture.
 * @param out (Buf*)
 * @param n (int) samples, each 40 bytes; 0: they come in fragments
 * @param data (u32) where the first sample is
 * @return (void)
 */
static inline void mk_moov(Buf* out, int n, u32 data) {
    Buf moov = {0}, trak = {0}, mdia = {0}, minf = {0}, stbl = {0}, t = {0};
    mk_be(&t, 0, 4 + 8);
    mk_be(&t, 1000, 4);
    mk_be(&t, (u64)n * 40, 4);
    mk_fill(&t, 0, 80);
    mk_box(&moov, "mvhd", &t);
    mk_be(&t, 7, 4);
    mk_be(&t, 0, 8);
    mk_be(&t, 1, 4);
    mk_be(&t, 0, 4);
    mk_be(&t, (u64)n * 40, 4);
    mk_be(&t, 0, 16);
    const u32 m[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
    for (int i = 0; i < 9; i++)
        mk_be(&t, m[i], 4);
    mk_be(&t, 320 << 16, 4);
    mk_be(&t, 240 << 16, 4);
    mk_box(&trak, "tkhd", &t);
    mk_be(&t, 0, 12);
    mk_be(&t, 25, 4);
    mk_be(&t, (u64)n, 4);
    mk_be(&t, 0, 4);
    mk_box(&mdia, "mdhd", &t);
    mk_be(&t, 0, 8);
    buf_puts(&t, S("vide"));
    mk_be(&t, 0, 8);
    mk_be(&t, 0, 5);
    mk_box(&mdia, "hdlr", &t);
    mk_stsd(&stbl);
    mk_be(&t, 0, 4);
    mk_be(&t, n ? 1 : 0, 4);
    if (n) {
        mk_be(&t, (u64)n, 4);
        mk_be(&t, 1, 4);
    }
    mk_box(&stbl, "stts", &t);
    mk_be(&t, 0, 4);
    mk_be(&t, (u64)(n + 4) / 5, 4);
    for (int i = 0; i < n; i += 5)
        mk_be(&t, (u64)i + 1, 4);
    mk_box(&stbl, "stss", &t);
    mk_be(&t, 0, 4);
    mk_be(&t, n ? 1 : 0, 4);
    if (n) {
        mk_be(&t, 1, 4);
        mk_be(&t, 4, 4);
        mk_be(&t, 1, 4);
    }
    mk_box(&stbl, "stsc", &t);
    mk_be(&t, 0, 4);
    mk_be(&t, 40, 4);
    mk_be(&t, (u64)n, 4);
    mk_box(&stbl, "stsz", &t);
    mk_be(&t, 0, 4);
    mk_be(&t, (u64)(n + 3) / 4, 4);
    for (int i = 0; i < n; i += 4)
        mk_be(&t, data + (u32)i * 40, 4);
    mk_box(&stbl, "stco", &t);
    mk_box(&minf, "stbl", &stbl);
    mk_box(&mdia, "minf", &minf);
    mk_box(&trak, "mdia", &mdia);
    mk_box(&moov, "trak", &trak);
    if (!n) {
        Buf ex = {0};
        mk_be(&t, 0, 4);
        mk_be(&t, 1, 4);
        mk_be(&t, 1, 4);
        mk_be(&t, 1, 4);
        mk_be(&t, 40, 4);
        mk_be(&t, 0x1010000, 4);
        mk_box(&ex, "trex", &t);
        mk_box(&moov, "mvex", &ex);
    }
    mk_box(out, "moov", &moov);
}

static int mk_late;

/**
 * Append a fragment of 5 pictures, the first of them a key picture.
 * @param out (Buf*)
 * @param at (int) number of the first
 * @return (void)
 */
static inline void mk_fragment(Buf* out, int at) {
    Buf moof = {0}, traf = {0}, t = {0};
    mk_be(&t, 0, 4);
    mk_be(&t, (u64)at / 5 + 1, 4);
    mk_box(&moof, "mfhd", &t);
    mk_be(&t, 0x020000, 4);
    mk_be(&t, 1, 4);
    mk_box(&traf, "tfhd", &t);
    mk_be(&t, 0, 4);
    mk_be(&t, (u64)at, 4);
    mk_box(&traf, "tfdt", &t);
    mk_be(&t, mk_late ? 0x805 : 5, 4);
    mk_be(&t, 5, 4);
    mk_be(&t, 16 + 24 + 16 + 20 + 8 + 8 + (mk_late ? 20 : 0), 4);
    mk_be(&t, 0x2000000, 4);
    for (int i = 0; mk_late && i < 5; i++)
        mk_be(&t, (u64)mk_late, 4);
    mk_box(&traf, "trun", &t);
    mk_box(&moof, "traf", &traf);
    mk_box(out, "moof", &moof);
    mk_fill(&t, at, 200);
    mk_box(out, "mdat", &t);
}

/**
 * Append an element of Matroska.
 * @param b (Buf*)
 * @param id (u32)
 * @param in (Buf*) what it holds; freed
 * @return (void)
 */
static inline void mk_el(Buf* b, u32 id, Buf* in) {
    mk_be(b, id, id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1);
    mk_be(b, 0x10000000 | in->n, 4);
    buf_put(b, in->p, in->n);
    buf_free(in);
}

/**
 * Append an element that holds a number.
 * @param b (Buf*)
 * @param id (u32)
 * @param v (u64)
 * @return (void)
 */
static inline void mk_num(Buf* b, u32 id, u64 v) {
    Buf t = {0};
    mk_be(&t, v, 4);
    mk_el(b, id, &t);
}

/**
 * Append an element that holds text.
 * @param b (Buf*)
 * @param id (u32)
 * @param s (Str)
 * @return (void)
 */
static inline void mk_text(Buf* b, u32 id, Str s) {
    Buf t = {0};
    buf_puts(&t, s);
    mk_el(b, id, &t);
}

/**
 * Append WebM with a VP9 track in the colours of HDR (HLG), n pictures of 40 ms, a cluster and a
 * cue for each 5.
 * @param out (Buf*)
 * @param n (int)
 * @return (void)
 */
static inline void mk_webm(Buf* out, int n) {
    Buf head = {0}, seg = {0}, t = {0}, e = {0}, v = {0}, cues = {0}, c = {0};
    mk_text(&head, 0x4282, S("webm"));
    mk_el(out, 0x1A45DFA3, &head);
    mk_num(&t, 0x2AD7B1, 1000000);
    Buf dur      = {0};
    const f32 ms = (f32)n * 40;
    u32 bits;
    memcpy(&bits, &ms, 4);
    mk_be(&dur, bits, 4);
    mk_el(&t, 0x4489, &dur);
    mk_el(&seg, 0x1549A966, &t);
    mk_num(&e, 0xD7, 1);
    mk_num(&e, 0x83, 1);
    mk_text(&e, 0x86, S("V_VP9"));
    mk_num(&v, 0xB0, 320);
    mk_num(&v, 0xBA, 240);
    mk_num(&c, 0x55B1, 9);
    mk_num(&c, 0x55B9, 1);
    mk_num(&c, 0x55BA, 18);
    mk_num(&c, 0x55BB, 9);
    mk_el(&v, 0x55B0, &c);
    mk_el(&e, 0xE0, &v);
    mk_el(&t, 0xAE, &e);
    mk_el(&seg, 0x1654AE6B, &t);
    for (int i = 0; i < n; i += 5) {
        Buf point = {0}, pos = {0};
        mk_num(&point, 0xB3, (u64)i * 40);
        mk_num(&pos, 0xF7, 1);
        mk_num(&pos, 0xF1, seg.n);
        mk_el(&point, 0xB7, &pos);
        mk_el(&cues, 0xBB, &point);
        mk_num(&t, 0xE7, (u64)i * 40);
        for (int k = i; k < i + 5 && k < n; k++) {
            buf_putc(&e, (char)0x81);
            mk_be(&e, (u64)(k - i) * 40, 2);
            buf_putc(&e, (char)(k == i ? 0x80 : 0));
            mk_fill(&e, k * 40, 40);
            mk_el(&t, 0xA3, &e);
        }
        mk_el(&seg, 0x1F43B675, &t);
    }
    mk_el(&seg, 0x1C53BB6B, &cues);
    mk_el(out, 0x18538067, &seg);
}

/**
 * Append a page of Ogg.
 * @param out (Buf*)
 * @param flags (int)
 * @param granule (u64)
 * @param seq (int)
 * @param packet (Str) shorter than 255 bytes
 * @return (void)
 */
static inline void mk_page(Buf* out, int flags, u64 granule, int seq, Str packet) {
    const size_t at = out->n;
    buf_puts(out, S("OggS"));
    buf_putc(out, 0);
    buf_putc(out, (char)flags);
    mk_le(out, granule, 8);
    mk_le(out, 7, 4);
    mk_le(out, (u64)seq, 4);
    mk_le(out, 0, 4);
    buf_putc(out, 1);
    buf_putc(out, (char)packet.n);
    buf_puts(out, packet);
    u32 crc = 0;
    for (size_t i = at; i < out->n; i++) {
        crc ^= (u32)(u8)out->p[i] << 24;
        for (int k = 0; k < 8; k++)
            crc = crc << 1 ^ (crc >> 31 ? 0x04c11db7 : 0);
    }
    for (int i = 0; i < 4; i++)
        out->p[at + 22 + (size_t)i] = (char)(crc >> (i * 8));
}

/**
 * Append Ogg with n packets of Opus, 20 ms each.
 * @param out (Buf*)
 * @param n (int)
 * @return (void)
 */
static inline void mk_opus(Buf* out, int n) {
    mk_page(out, 2, 0, 0, S("OpusHead\1\2\x38\1\x80\xbb\0\0\0\0\0"));
    mk_page(out, 0, 0, 1, S("OpusTags\0\0\0\0\0\0\0\0"));
    for (int i = 0; i < n; i++) {
        Buf t = {0};
        buf_putc(&t, (char)0xfc);
        mk_fill(&t, i, 60);
        mk_page(out, i == n - 1 ? 4 : 0, (u64)(i + 1) * 960, i + 2, buf_str(&t));
        buf_free(&t);
    }
}

/**
 * Append a packet of a transport stream.
 * @param out (Buf*)
 * @param pid (int)
 * @param start (bool)
 * @param counter (int)
 * @param body (Str) at most 184 bytes
 * @return (void)
 */
static inline void mk_tspacket(Buf* out, int pid, bool start, int counter, Str body) {
    const int fill = 184 - (int)body.n;
    buf_putc(out, 0x47);
    mk_be(out, (u64)((start ? 0x4000 : 0) | pid), 2);
    buf_putc(out, (char)((fill ? 0x30 : 0x10) | (counter & 15)));
    if (fill) {
        buf_putc(out, (char)(fill - 1));
        if (fill > 1)
            buf_putc(out, 0);
        for (int i = 2; i < fill; i++)
            buf_putc(out, (char)0xff);
    }
    buf_puts(out, body);
}

/**
 * Append a transport stream with n packets of AAC.
 * @param out (Buf*)
 * @param n (int)
 * @return (void)
 */
static inline void mk_ts(Buf* out, int n) {
    mk_tspacket(out, 0, true, 0, S("\0\0\xb0\x0d\0\1\xc1\0\0\0\1\xf0\0\x2a\xb1\x04\xb2"));
    mk_tspacket(out, 0x1000, true, 0,
                S("\0\2\xb0\x12\0\1\xc1\0\0\xe1\0\xf0\0\x0f\xe1\0\xf0\0\x15\xbd\x4d\x56"));
    for (int i = 0; i < n; i++) {
        Buf t         = {0};
        const u64 pts = 90000 + (u64)i * 1920;
        buf_puts(&t, S("\0\0\1\xc0\0\0\x80\x80\5"));
        buf_putc(&t, (char)(0x21 | (pts >> 29 & 14)));
        mk_be(&t, (pts >> 14 & 0xfffe) | 1, 2);
        mk_be(&t, (pts << 1 & 0xfffe) | 1, 2);
        buf_puts(&t, S("\xff\xf1\x4c\x80\x0d\x7f\xfc"));
        mk_fill(&t, i, 100);
        mk_tspacket(out, 0x100, true, i, buf_str(&t));
        buf_free(&t);
    }
}

/**
 * Append a file with n packets (WAV: n * 1024 samples).
 * @param out (Buf*)
 * @param what (int) MAKE_*
 * @param n (int)
 * @return (void)
 */
static inline void make_file(Buf* out, int what, int n) {
    Buf t = {0};
    switch (what) {
    case MAKE_MP4:
        buf_puts(&t, S("isom\0\0\2\0isomavc1"));
        mk_box(out, "ftyp", &t);
        const size_t head = out->n;
        mk_moov(out, n, 0);
        const u32 data = (u32)out->n + 8;
        out->n         = head;
        mk_moov(out, n, data);
        mk_fill(&t, 0, n * 40);
        mk_box(out, "mdat", &t);
        break;
    case MAKE_FRAG:
        buf_puts(&t, S("iso5\0\0\2\0iso5dash"));
        mk_box(out, "ftyp", &t);
        mk_moov(out, 0, 0);
        for (int i = 0; i < n; i += 5)
            mk_fragment(out, i);
        break;
    case MAKE_MKV:
        mk_webm(out, n);
        break;
    case MAKE_OGG:
        mk_opus(out, n);
        break;
    case MAKE_MP3:
        for (int i = 0; i < n; i++) {
            mk_be(out, 0xfffb9400, 4);
            mk_fill(out, i, 380);
        }
        break;
    case MAKE_ADTS:
        for (int i = 0; i < n; i++) {
            buf_puts(out, S("\xff\xf1\x4c\x80\x0d\x7f\xfc"));
            mk_fill(out, i, 100);
        }
        break;
    case MAKE_WAV:
        buf_puts(out, S("RIFF"));
        mk_le(out, (u64)n * 4096 + 36, 4);
        buf_puts(out, S("WAVEfmt \x10\0\0\0\1\0\2\0"));
        mk_le(out, 48000, 4);
        mk_le(out, 192000, 4);
        buf_puts(out, S("\4\0\x10\0data"));
        mk_le(out, (u64)n * 4096, 4);
        for (int i = 0; i < n * 1024; i++) {
            const int v = (int)lround(sin(i * 0.05) * 12000);
            mk_le(out, (u64)v, 2);
            mk_le(out, (u64)v, 2);
        }
        break;
    default:
        mk_ts(out, n);
    }
}
#endif
