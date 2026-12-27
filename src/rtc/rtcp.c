#include "internal.h"
#include <math.h>

enum {
    PT_SR    = 200,
    PT_RR    = 201,
    PT_NAME  = 202,
    PT_BYE   = 203,
    PT_RTPFB = 205,
    PT_PSFB  = 206,
    FB_NACK  = 1,
    FB_WIDE  = 15,
    FB_PLI   = 1,
    FB_FIR   = 4,
    FB_REMB  = 15,
    MAX_WIDE = 4096
};

/**
 * Read the feedback about packets with transport-wide numbers.
 * @param r (RtcReader) behind the two SSRCs
 * @param h (const RtcpHost*)
 * @return (void)
 */
static void read_wide(RtcReader r, const RtcpHost* h) {
    const u16 base  = (u16)rd(&r, 2);
    const int count = (int)rd(&r, 2);
    i32 clock       = (i32)rd(&r, 3);
    u8 what[MAX_WIDE];
    int n = 0;
    if (count > MAX_WIDE)
        return;
    clock -= clock >> 23 << 24;
    rd(&r, 1);
    while (n < count && !r.bad) {
        const int word = (int)rd(&r, 2);
        if (!(word >> 15)) {
            for (int k = word & 0x1fff; k > 0 && n < count; k--)
                what[n++] = (u8)(word >> 13 & 3);
        } else if (word >> 14 & 1) {
            for (int k = 6; k >= 0 && n < count; k--)
                what[n++] = (u8)(word >> 2 * k & 3);
        } else
            for (int k = 13; k >= 0 && n < count; k--)
                what[n++] = (u8)(word >> k & 1);
    }
    f64 at = clock * 64.;
    for (int i = 0; i < n; i++) {
        if (!what[i] || what[i] == 3) {
            h->arrived(h->ud, (u16)(base + i), NAN);
            continue;
        }
        const i32 step = what[i] == 1 ? (i32)rd(&r, 1) : (i16)rd(&r, 2);
        if (r.bad)
            return;
        at += step * .25;
        h->arrived(h->ud, (u16)(base + i), at);
    }
    h->arrived_end(h->ud);
}

/**
 * Read feedback about pictures.
 * @param r (RtcReader) behind the two SSRCs
 * @param kind (int)
 * @param of (u32) the stream it is about
 * @param h (const RtcpHost*)
 * @return (void)
 */
static void read_pictures(RtcReader r, int kind, u32 of, const RtcpHost* h) {
    if (kind == FB_PLI)
        h->key(h->ud, of);
    if (kind == FB_FIR)
        while (r.n - r.at >= 8) {
            h->key(h->ud, (u32)rd(&r, 4));
            rd(&r, 4);
        }
    if (kind == FB_REMB && str_eq(rd_bytes(&r, 4), S("REMB"))) {
        rd(&r, 1);
        const u32 v    = (u32)rd(&r, 3);
        const f64 bits = (f64)(v & 0x3ffff) * (f64)(1ull << (v >> 18));
        if (!r.bad)
            h->limit(h->ud, bits);
    }
}

/**
 * Read the blocks of a report.
 * @param r (RtcReader)
 * @param n (int)
 * @param h (const RtcpHost*)
 * @return (void)
 */
static void read_blocks(RtcReader r, int n, const RtcpHost* h) {
    while (n-- > 0 && r.n - r.at >= 24) {
        const u32 of   = (u32)rd(&r, 4);
        const f64 lost = (f64)rd(&r, 1) / 256;
        rd(&r, 7);
        const u32 jitter = (u32)rd(&r, 4), last = (u32)rd(&r, 4), delay = (u32)rd(&r, 4);
        h->report(h->ud, of, lost, last, delay, jitter);
    }
}

/**
 * Read a packet of reports and tell what is in it.
 * @param packet (Str)
 * @param h (const RtcpHost*)
 * @return (void)
 */
void rtcp_read(Str packet, const RtcpHost* h) {
    RtcReader all = rd_from(packet);
    while (all.n - all.at >= 8) {
        const int a = (int)rd(&all, 1), type = (int)rd(&all, 1), count = a & 31;
        RtcReader r   = rd_from(rd_bytes(&all, 4 * rd(&all, 2)));
        const u32 who = (u32)rd(&r, 4);
        if (a >> 6 != 2 || all.bad || r.bad)
            return;
        if (type == PT_SR) {
            rd(&r, 2);
            h->sender(h->ud, who, (u32)rd(&r, 4));
            rd(&r, 6);
            rd(&r, 8);
            if (!r.bad)
                read_blocks(r, count, h);
        } else if (type == PT_RR)
            read_blocks(r, count, h);
        else if (type == PT_BYE)
            h->bye(h->ud, who);
        else if (type == PT_RTPFB || type == PT_PSFB) {
            const u32 of = (u32)rd(&r, 4);
            if (r.bad)
                return;
            if (type == PT_PSFB)
                read_pictures(r, count, of, h);
            else if (count == FB_WIDE)
                read_wide(r, h);
            else if (count == FB_NACK)
                while (r.n - r.at >= 4) {
                    const u16 seq  = (u16)rd(&r, 2);
                    const int more = (int)rd(&r, 2);
                    h->nack(h->ud, of, seq);
                    for (int i = 0; i < 16; i++)
                        if (more >> i & 1)
                            h->nack(h->ud, of, (u16)(seq + i + 1));
                }
        }
    }
}

/**
 * Begin a packet.
 * @param b (Buf*)
 * @param count (int)
 * @param type (int)
 * @param ssrc (u32)
 * @return (size_t) for end()
 */
static size_t begin(Buf* b, int count, int type, u32 ssrc) {
    const size_t at = b->n;
    wr(b, (u64)(0x80 | count), 1);
    wr(b, (u64)type, 1);
    wr(b, 0, 2);
    wr(b, ssrc, 4);
    return at;
}

/**
 * Write the length of a packet.
 * @param b (Buf*)
 * @param at (size_t)
 * @return (void)
 */
static void end(Buf* b, size_t at) { wr_at(b, at + 2, (b->n - at) / 4 - 1, 2); }

/**
 * Append a report about what we send and get.
 * @param b (Buf*)
 * @param ssrc (u32) ours
 * @param s (const RtcpSender*) what we send, or NULL
 * @param of (const u32*) the streams that we get
 * @param c (RtpCount* const*)
 * @param n (int) at most 31
 * @param now (f64)
 * @return (void)
 */
void rtcp_put_report(Buf* b, u32 ssrc, const RtcpSender* s, const u32* of, RtpCount* const* c,
                     int n, f64 now) {
    const size_t at = begin(b, n, s ? PT_SR : PT_RR, ssrc);
    if (s) {
        wr(b, s->ntp, 8);
        wr(b, s->time, 4);
        wr(b, s->packets, 4);
        wr(b, s->bytes, 4);
    }
    for (int i = 0; i < n; i++) {
        RtpCount* x       = c[i];
        const u32 highest = x->cycles << 16 | x->top;
        const u32 wanted  = highest - x->first + 1;
        const i32 more = (i32)(wanted - x->wanted_before), got = (i32)(x->got - x->got_before);
        const int share  = more > 0 && more > got ? MIN((more - got) * 256 / more, 255) : 0;
        x->lost          = (i32)(wanted - x->got);
        x->wanted_before = wanted;
        x->got_before    = x->got;
        wr(b, of[i], 4);
        wr(b, (u64)share, 1);
        wr(b, (u64)(CLAMP(x->lost, -0x800000, 0x7fffff) & 0xffffff), 3);
        wr(b, highest, 4);
        wr(b, (u64)x->jitter, 4);
        wr(b, x->sr_time, 4);
        wr(b, x->sr_time ? (u64)(MAX(now - x->sr_at, 0) * 65.536) : 0, 4);
    }
    end(b, at);
}

/**
 * Append the name that every report has to have; ours says nothing.
 * @param b (Buf*)
 * @param ssrc (u32)
 * @param cname (Str)
 * @return (void)
 */
void rtcp_put_name(Buf* b, u32 ssrc, Str cname) {
    const size_t at = begin(b, 1, PT_NAME, ssrc);
    wr(b, 1, 1);
    wr(b, cname.n, 1);
    buf_puts(b, cname);
    do
        buf_putc(b, 0);
    while ((b->n - at) % 4);
    end(b, at);
}

/**
 * Append the wish for a key picture.
 * @param b (Buf*)
 * @param ssrc (u32)
 * @param of (u32)
 * @return (void)
 */
void rtcp_put_key(Buf* b, u32 ssrc, u32 of) {
    const size_t at = begin(b, FB_PLI, PT_PSFB, ssrc);
    wr(b, of, 4);
    end(b, at);
}

/**
 * Append the wish for packets that are missing.
 * @param b (Buf*)
 * @param ssrc (u32)
 * @param of (u32)
 * @param seq (const u16*) in order
 * @param n (int)
 * @return (void)
 */
void rtcp_put_nack(Buf* b, u32 ssrc, u32 of, const u16* seq, int n) {
    const size_t at = begin(b, FB_NACK, PT_RTPFB, ssrc);
    wr(b, of, 4);
    for (int i = 0; i < n;) {
        const u16 first = seq[i++];
        u32 more        = 0;
        for (; i < n && (u16)(seq[i] - first) <= 16; i++)
            more |= 1u << ((u16)(seq[i] - first) - 1);
        wr(b, first, 2);
        wr(b, more, 2);
    }
    end(b, at);
}

/**
 * Append what came since the last time, with when it came.
 * @param b (Buf*)
 * @param ssrc (u32)
 * @param of (u32)
 * @param w (WideLog*) empty afterwards
 * @return (void)
 */
void rtcp_put_wide(Buf* b, u32 ssrc, u32 of, WideLog* w) {
    if (!w->list.n)
        return;
    u16 base = w->list.p[0].seq, top = base;
    for (size_t i = 0; i < w->list.n; i++) {
        base = (i16)(w->list.p[i].seq - base) < 0 ? w->list.p[i].seq : base;
        top  = (i16)(w->list.p[i].seq - top) > 0 ? w->list.p[i].seq : top;
    }
    const int n = MIN((u16)(top - base) + 1, 1000);
    f64* at     = xcalloc((size_t)n, sizeof *at);
    for (size_t i = 0; i < w->list.n; i++) {
        const u16 k = (u16)(w->list.p[i].seq - base);
        if (k < n && !(at[k] > 0))
            at[k] = w->list.p[i].at;
    }
    int first = 0;
    while (first < n - 1 && !(at[first] > 0))
        first++;
    const i64 clock = (i64)(at[first] / 64);
    const size_t s  = begin(b, FB_WIDE, PT_RTPFB, ssrc);
    Buf steps       = {0};
    wr(b, of, 4);
    wr(b, base, 2);
    wr(b, (u64)n, 2);
    wr(b, (u64)(clock & 0xffffff), 3);
    wr(b, w->count++, 1);
    i64 last = clock * 256;
    for (int i = 0; i < n; i += 7) {
        u32 word = 3;
        for (int k = i; k < i + 7; k++) {
            int kind = 0;
            if (k < n && at[k] > 0) {
                const i64 q = llround(at[k] * 4), step = CLAMP(q - last, -32768, 32767);
                kind = step >= 0 && step < 256 ? 1 : 2;
                wr(&steps, (u64)step, kind);
                last += step;
            }
            word = word << 2 | (u32)kind;
        }
        wr(b, word, 2);
    }
    buf_puts(b, buf_str(&steps));
    if ((b->n - s) % 4) {
        const int pad = 4 - (int)((b->n - s) % 4);
        b->p[s] |= 32;
        for (int i = 1; i < pad; i++)
            buf_putc(b, 0);
        buf_putc(b, (char)pad);
    }
    end(b, s);
    buf_free(&steps);
    free(at);
    w->list.n = 0;
}
