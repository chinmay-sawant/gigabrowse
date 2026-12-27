#include "internal.h"
#include <math.h>

/**
 * Read the head of a packet.
 * @param packet (Str)
 * @param x (const RtpExt*)
 * @param out (RtpHead*) borrows
 * @return (bool) false when it is damaged
 */
bool rtp_parse(Str packet, const RtpExt* x, RtpHead* out) {
    RtcReader r = rd_from(packet);
    const int a = (int)rd(&r, 1), b = (int)rd(&r, 1);
    *out      = (RtpHead){.marker = b >> 7, .payload = b & 127, .wide = -1};
    out->seq  = (u16)rd(&r, 2);
    out->time = (u32)rd(&r, 4);
    out->ssrc = (u32)rd(&r, 4);
    rd_bytes(&r, 4 * (size_t)(a & 15));
    if (a >> 6 != 2)
        return false;
    if (a & 16) {
        const int profile = (int)rd(&r, 2);
        const size_t n    = 4 * rd(&r, 2);
        RtcReader e       = rd_from(rd_bytes(&r, n));
        while (profile == 0xBEDE && e.at < e.n) {
            const int h = (int)rd(&e, 1), id = h >> 4;
            if (!h)
                continue;
            if (id == 15)
                break;
            const Str v = rd_bytes(&e, (size_t)(h & 15) + 1);
            RtcReader w = rd_from(v);
            if (id == x->wide && v.n >= 2)
                out->wide = (int)rd(&w, 2);
            else if (id == x->mid)
                out->mid = v;
        }
    }
    size_t pad = a & 32 && packet.n ? (u8)packet.p[packet.n - 1] : 0;
    if (r.bad || r.at + pad > r.n)
        return false;
    out->body = str_n((const char*)r.p + r.at, r.n - r.at - pad);
    return true;
}

/**
 * Write a packet.
 * @param b (Buf*) empty
 * @param h (const RtpHead*)
 * @param x (const RtpExt*)
 * @return (void)
 */
void rtp_write(Buf* b, const RtpHead* h, const RtpExt* x) {
    const bool wide = h->wide >= 0 && x->wide, mid = h->mid.n && h->mid.n <= 16 && x->mid;
    wr(b, wide || mid ? 0x90 : 0x80, 1);
    wr(b, (u64)(h->marker << 7 | h->payload), 1);
    wr(b, h->seq, 2);
    wr(b, h->time, 4);
    wr(b, h->ssrc, 4);
    if (wide || mid) {
        wr(b, 0xBEDE, 2);
        const size_t at = b->n;
        wr(b, 0, 2);
        if (wide) {
            wr(b, (u64)(x->wide << 4 | 1), 1);
            wr(b, (u64)h->wide, 2);
        }
        if (mid) {
            wr(b, (u64)x->mid << 4 | (h->mid.n - 1), 1);
            buf_puts(b, h->mid);
        }
        while ((b->n - at - 2) % 4)
            buf_putc(b, 0);
        wr_at(b, at, (b->n - at - 2) / 4, 2);
    }
    buf_puts(b, h->body);
}

/**
 * Put the parameter sets of an avcC into one packet (STAP-A).
 * @param setup (Str)
 * @param out (Buf*) empty when there are none
 * @return (void)
 */
static void put_sets(Str setup, Buf* out) {
    RtcReader r = rd_from(setup);
    rd(&r, 5);
    wr(out, 24 | 3 << 5, 1);
    for (int kind = 0; kind < 2; kind++)
        for (int n = (int)rd(&r, 1) & 31; n > 0 && !r.bad; n--) {
            const Str set = rd_bytes(&r, rd(&r, 2));
            wr(out, set.n, 2);
            buf_puts(out, set);
        }
    if (r.bad)
        out->n = 0;
}

/**
 * Cut a picture into packets.
 * @param avc (Str) NAL units behind lengths of 4 bytes
 * @param setup (Str) avcC of a key picture, or empty
 * @param max (size_t) bytes in a packet
 * @param fn (RtpPiece)
 * @param ud (void*)
 * @return (void)
 */
void h264_split(Str avc, Str setup, size_t max, RtpPiece fn, void* ud) {
    RtcReader r = rd_from(avc);
    Buf b       = {0};
    if (setup.n) {
        put_sets(setup, &b);
        if (b.n > 1)
            fn(ud, buf_str(&b), false);
    }
    while (r.n - r.at >= 5) {
        Str nal = rd_bytes(&r, rd(&r, 4));
        if (r.bad)
            break;
        const bool end = r.n - r.at < 5;
        if (nal.n <= max) {
            if (nal.n)
                fn(ud, nal, end);
            continue;
        }
        const u8 head = (u8)nal.p[0];
        nal           = str_sub(nal, 1, nal.n);
        for (bool first = true; nal.n; first = false) {
            const size_t n  = MIN(nal.n, max - 2);
            const bool last = n == nal.n;
            b.n             = 0;
            wr(&b, (head & 0xe0) | 28, 1);
            wr(&b, (u64)((first << 7) | (last << 6) | (head & 31)), 1);
            buf_put(&b, nal.p, n);
            fn(ud, buf_str(&b), end && last);
            nal = str_sub(nal, n, nal.n);
        }
    }
    buf_free(&b);
}

enum { SLOTS = 1024, MAX_ASKS = 8, MAX_PICTURE = 8 << 20 };

#define STUCK_MS 400.

typedef struct Slot {
    bool full;
    bool marker;
    u32 time;
    Buf body;
    f64 missed_at, asked_at;
    u8 asks;
} Slot;

struct RtpPictures {
    Slot slot[SLOTS];
    bool any;
    u16 next, top;
    bool begun;
    bool wait_key;
    bool lost;
    f64 lost_told;
};

/**
 * Make a store for the packets of pictures.
 * @return (RtpPictures*)
 */
RtpPictures* rtp_pictures_new(void) {
    RtpPictures* p = xcalloc(1, sizeof *p);
    p->wait_key    = true;
    return p;
}

/**
 * Free it.
 * @param p (RtpPictures*) NULL is allowed
 * @return (void)
 */
void rtp_pictures_free(RtpPictures* p) {
    for (int i = 0; p && i < SLOTS; i++)
        buf_free(&p->slot[i].body);
    free(p);
}

/**
 * Empty a slot.
 * @param s (Slot*)
 * @return (void)
 */
static void slot_clear(Slot* s) {
    s->body.n = 0;
    s->full = s->marker = false;
    s->missed_at = s->asked_at = 0;
    s->asks                    = 0;
}

/**
 * Forget everything up to the newest packet: a key picture is needed.
 * @param p (RtpPictures*)
 * @param next (u16) first packet that counts again
 * @return (void)
 */
static void start_over(RtpPictures* p, u16 next) {
    for (u16 at = p->next; (i16)(next - at) > 0; at++)
        slot_clear(&p->slot[at % SLOTS]);
    p->next     = next;
    p->wait_key = true;
    p->lost     = true;
}

/**
 * Take a packet.
 * @param p (RtpPictures*)
 * @param h (const RtpHead*)
 * @param now (f64)
 * @return (void)
 */
void rtp_pictures_put(RtpPictures* p, const RtpHead* h, f64 now) {
    if (!p->any) {
        p->any  = true;
        p->next = h->seq;
        p->top  = (u16)(h->seq - 1);
    }
    int ahead = (i16)(h->seq - p->next);
    if (ahead < 0 && ahead > -32 && !p->begun) {
        for (u16 at = (u16)(h->seq + 1); at != p->next; at++)
            p->slot[at % SLOTS].missed_at = now;
        p->next = h->seq;
        ahead   = 0;
    }
    if (ahead < 0)
        return;
    if (ahead >= SLOTS) {
        for (int i = 0; i < SLOTS; i++)
            slot_clear(&p->slot[i]);
        p->next     = h->seq;
        p->top      = (u16)(h->seq - 1);
        p->wait_key = p->lost = true;
    }
    for (u16 at = (u16)(p->top + 1); (i16)(h->seq - at) > 0; at++)
        p->slot[at % SLOTS].missed_at = now;
    if ((i16)(h->seq - p->top) > 0)
        p->top = h->seq;
    Slot* s = &p->slot[h->seq % SLOTS];
    if (s->full)
        return;
    s->full   = true;
    s->marker = h->marker;
    s->time   = h->time;
    s->body.n = 0;
    buf_puts(&s->body, h->body);
}

/**
 * Append a NAL unit to a picture, or keep it when it is a parameter set.
 * @param nal (Str)
 * @param out (RtpPicture*)
 * @return (void)
 */
static void add_nal(Str nal, RtpPicture* out) {
    const int type = nal.n ? nal.p[0] & 31 : 0;
    if (type == 7 || type == 8) {
        Buf* to = type == 7 ? &out->sps : &out->pps;
        to->n   = 0;
        buf_puts(to, nal);
        return;
    }
    if (type < 1 || type > 5)
        return;
    out->key |= type == 5;
    wr(&out->avc, nal.n, 4);
    buf_puts(&out->avc, nal);
}

/**
 * Put a packet into a picture.
 * @param body (Str)
 * @param out (RtpPicture*)
 * @param open (size_t*) where the length of a unit in pieces is, SIZE_MAX: none has begun
 * @return (void)
 */
static void add_packet(Str body, RtpPicture* out, size_t* open) {
    RtcReader r    = rd_from(body);
    const int head = (int)rd(&r, 1), type = head & 31;
    if (type == 24) {
        while (r.n - r.at > 2)
            add_nal(rd_bytes(&r, rd(&r, 2)), out);
    } else if (type == 28) {
        const int part = (int)rd(&r, 1);
        if (part & 128) {
            if (*open != SIZE_MAX)
                out->avc.n = *open;
            *open = out->avc.n;
            wr(&out->avc, 0, 4);
            wr(&out->avc, (u64)((head & 0xe0) | (part & 31)), 1);
            out->key |= (part & 31) == 5;
        }
        if (*open == SIZE_MAX)
            return;
        buf_put(&out->avc, r.p + r.at, r.n - r.at);
        if (part & 64) {
            wr_at(&out->avc, *open, out->avc.n - *open - 4, 4);
            *open = SIZE_MAX;
        }
    } else if (type >= 1 && type <= 23)
        add_nal(body, out);
}

/**
 * Take the next picture out if all of its packets are there.
 * @param p (RtpPictures*)
 * @param now (f64)
 * @param out (RtpPicture*)
 * @return (bool)
 */
bool rtp_pictures_next(RtpPictures* p, f64 now, RtpPicture* out) {
    while (p->any && (i16)(p->top - p->next) >= 0) {
        u16 end         = p->next;
        const Slot* s   = &p->slot[end % SLOTS];
        const u32 time  = s->time;
        bool complete   = false;
        const Slot* gap = NULL;
        size_t bytes    = 0;
        for (; (i16)(p->top - end) >= 0; end++) {
            s = &p->slot[end % SLOTS];
            if (!s->full) {
                gap = s;
                break;
            }
            if (s->time != time) {
                complete = true;
                end--;
                break;
            }
            bytes += s->body.n;
            if (s->marker) {
                complete = true;
                break;
            }
        }
        if (gap && now - gap->missed_at > STUCK_MS && gap->missed_at > 0) {
            start_over(p, (u16)(end + 1));
            continue;
        }
        if (!complete)
            return false;
        *out        = (RtpPicture){.time = time};
        size_t open = SIZE_MAX;
        for (u16 at = p->next; (i16)(end - at) >= 0; at++) {
            if (bytes <= MAX_PICTURE)
                add_packet(buf_str(&p->slot[at % SLOTS].body), out, &open);
            slot_clear(&p->slot[at % SLOTS]);
        }
        p->next  = (u16)(end + 1);
        p->begun = true;
        if (out->key)
            p->wait_key = p->lost = false;
        if (out->avc.n && !p->wait_key && open == SIZE_MAX)
            return true;
        p->lost |= p->wait_key;
        rtp_picture_free(out);
    }
    return false;
}

/**
 * Free the bytes of a picture.
 * @param p (RtpPicture*)
 * @return (void)
 */
void rtp_picture_free(RtpPicture* p) {
    buf_free(&p->avc);
    buf_free(&p->sps);
    buf_free(&p->pps);
}

/**
 * List the packets that should be asked for again now.
 * @param p (RtpPictures*)
 * @param now (f64)
 * @param rtt (f64) ms
 * @param out (u16*)
 * @param max (int)
 * @return (int)
 */
int rtp_pictures_missing(RtpPictures* p, f64 now, f64 rtt, u16* out, int max) {
    int n = 0;
    for (u16 at = p->next; p->any && (i16)(p->top - at) > 0 && n < max; at++) {
        Slot* s = &p->slot[at % SLOTS];
        if (s->full || s->asks >= MAX_ASKS || now - s->missed_at < 5 || !(s->missed_at > 0) ||
            (s->asks && now - s->asked_at < MAX(rtt * 1.2, 20)))
            continue;
        s->asks++;
        s->asked_at = now;
        out[n++]    = at;
    }
    return n;
}

/**
 * Tell whether a key picture has to be asked for: at most three times a second.
 * @param p (RtpPictures*)
 * @param now (f64)
 * @return (bool)
 */
bool rtp_pictures_lost(RtpPictures* p, f64 now) {
    if (!p->any || (!p->lost && !p->wait_key) || now - p->lost_told < 300)
        return false;
    p->lost_told = now;
    return true;
}

enum { SOUND_SLOTS = 64, MAX_DEEP = 25 };

#define STEP_MS 20.

struct RtpSound {
    struct {
        bool full;
        u16 seq;
        Buf body;
    } slot[SOUND_SLOTS];

    bool any, running;
    u16 next, top;
    f64 due;
    f64 jitter, last;
    u32 last_time;
    int want, late, calm;
    int empty;
};

/**
 * Make a store for the packets of sound.
 * @return (RtpSound*)
 */
RtpSound* rtp_sound_new(void) {
    RtpSound* p = xcalloc(1, sizeof *p);
    p->want     = 2;
    return p;
}

/**
 * Free it.
 * @param p (RtpSound*) NULL is allowed
 * @return (void)
 */
void rtp_sound_free(RtpSound* p) {
    for (int i = 0; p && i < SOUND_SLOTS; i++)
        buf_free(&p->slot[i].body);
    free(p);
}

/**
 * Take a packet.
 * @param p (RtpSound*)
 * @param h (const RtpHead*)
 * @param clock (int) ticks in a second
 * @param now (f64)
 * @return (void)
 */
void rtp_sound_put(RtpSound* p, const RtpHead* h, int clock, f64 now) {
    if (!p->any || abs((i16)(h->seq - p->next)) > 500) {
        p->any     = true;
        p->running = false;
        p->next    = h->seq;
        p->top     = (u16)(h->seq - 1);
        p->last    = 0;
    }
    if (p->last > 0) {
        const f64 off = fabs((now - p->last) - (f64)(i32)(h->time - p->last_time) * 1000 / clock);
        p->jitter += (MIN(off, 500) - p->jitter) / 16;
    }
    p->last      = now;
    p->last_time = h->time;
    if ((i16)(h->seq - p->next) < 0) {
        p->late++;
        return;
    }
    if ((i16)(h->seq - p->top) > 0)
        p->top = h->seq;
    const int i       = h->seq % SOUND_SLOTS;
    p->slot[i].full   = true;
    p->slot[i].seq    = h->seq;
    p->slot[i].body.n = 0;
    buf_puts(&p->slot[i].body, h->body);
}

/**
 * Return what is to be played next, if it is time.
 * @param p (RtpSound*)
 * @param now (f64)
 * @param out (Buf*) gets the packet
 * @param due (f64*) when to ask again
 * @return (RtpSoundStep)
 */
RtpSoundStep rtp_sound_next(RtpSound* p, f64 now, Buf* out, f64* due) {
    const int deep = p->any ? (i16)(p->top - p->next) + 1 : 0;
    p->want        = CLAMP((int)ceil(p->jitter * 2.5 / STEP_MS) + 1, 2, 10);
    *due           = now + STEP_MS;
    if (!p->running) {
        if (deep < p->want)
            return SOUND_NONE;
        p->running = true;
        p->due     = now;
        p->empty   = 0;
    }
    if (now < p->due) {
        *due = p->due;
        return SOUND_NONE;
    }
    if (now - p->due > 200)
        p->due = now;
    if (deep > p->want + 2 && ++p->calm > 50) {
        p->next++;
        p->calm = 0;
    }
    if (deep > MAX_DEEP)
        p->next = (u16)(p->top - (u16)p->want + 1);
    if (deep <= 0) {
        p->running = ++p->empty < 5;
        p->due += STEP_MS;
        *due = p->due;
        return SOUND_LOST;
    }
    p->empty        = 0;
    const int i     = p->next % SOUND_SLOTS;
    const bool have = p->slot[i].full && p->slot[i].seq == p->next;
    if (have)
        buf_puts(out, buf_str(&p->slot[i].body));
    p->slot[i].full = false;
    p->next++;
    p->due += STEP_MS;
    *due = p->due;
    return have ? SOUND_PACKET : SOUND_LOST;
}

/**
 * Count a packet for the next report.
 * @param c (RtpCount*)
 * @param h (const RtpHead*)
 * @param clock (int) ticks in a second
 * @param now (f64)
 * @return (void)
 */
void rtp_count(RtpCount* c, const RtpHead* h, int clock, f64 now) {
    if (!c->any) {
        c->any   = true;
        c->first = c->top = h->seq;
    } else if ((i16)(h->seq - c->top) > 0) {
        c->cycles += h->seq < c->top;
        c->top = h->seq;
    }
    c->got++;
    c->bytes += h->body.n;
    const f64 transit = now * clock / 1000 - (f64)h->time;
    if (c->got > 1) {
        const f64 d = fabs(transit - c->transit);
        if (d < clock)
            c->jitter += (d - c->jitter) / 16;
    }
    c->transit = transit;
}
