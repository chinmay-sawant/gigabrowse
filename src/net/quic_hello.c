#include "quic.h"
#include <openssl/rand.h>

enum { HELLO_PIECES = 6, HELLO_PINGS = 4, PIECE_HEAD = 5 };

/**
 * Draw a number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 below(u32 n) {
    u32 v;
    RAND_bytes((u8*)&v, sizeof v);
    return n ? v % n : 0;
}

/**
 * Append one parameter that is a number.
 * @param out (Buf*)
 * @param id (u64)
 * @param v (u64)
 * @return (void)
 */
static void put_param(Buf* out, u64 id, u64 v) {
    put_varint(out, id);
    put_varint(out, varint_len(v));
    put_varint(out, v);
}

/**
 * Append the version we speak and those we could; one is made up (RFC 9368 and RFC 9000, 15).
 * @param out (Buf*)
 * @return (void)
 */
static void put_versions(Buf* out) {
    u8 v[12] = {0, 0, 0, 1};
    RAND_bytes(v + 4, 8);
    size_t real = 4 + 4 * below(2), made_up = 12 - real;
    memcpy(v + real, "\0\0\0\1", 4);
    for (size_t i = 0; i < 4; i++)
        v[made_up + i] = (u8)(v[made_up + i] | 0x0a) & 0xfa;
    put_varint(out, 0x11);
    put_varint(out, sizeof v);
    buf_put(out, v, sizeof v);
}

/**
 * Append a parameter that nobody knows, so that servers stay used to such.
 * @param out (Buf*)
 * @return (void)
 */
static void put_unknown(Buf* out) {
    u64 n;
    u8 junk[16];
    size_t len = below(sizeof junk);
    RAND_bytes((u8*)&n, sizeof n);
    RAND_bytes(junk, sizeof junk);
    put_varint(out, 31 * (n % ((VARINT_MAX - 27) / 31)) + 27);
    put_varint(out, len);
    buf_put(out, junk, len);
}

/**
 * Append our transport parameters, in an order drawn anew.
 * @param out (Buf*)
 * @return (void)
 */
void quic_params(Buf* out) {
    static const struct {
        u64 id, v;
    } numbers[] = {{0x01, 30000},
                   {0x03, 1472},
                   {0x04, QUIC_CONN_WIN},
                   {0x05, QUIC_STREAM_WIN},
                   {0x06, QUIC_STREAM_WIN},
                   {0x07, QUIC_STREAM_WIN},
                   {0x08, 100},
                   {0x09, 103},
                   {0x20, 65536}};

    enum { NUMBERS = ARRAY_LEN(numbers), OUR_ID = NUMBERS, VERSIONS, OPTIONS, UNKNOWN, ALL };

    u8 order[ALL];
    for (u32 i = 0; i < ALL; i++) {
        u32 j    = below(i + 1);
        order[i] = order[j];
        order[j] = (u8)i;
    }
    for (u32 i = 0; i < ALL; i++) {
        if (order[i] < NUMBERS)
            put_param(out, numbers[order[i]].id, numbers[order[i]].v);
        else if (order[i] == OUR_ID)
            buf_put(out, "\x0f\0", 2);
        else if (order[i] == VERSIONS)
            put_versions(out);
        else if (order[i] == OPTIONS)
            buf_put(out, "\x71\x28\x04ORIG", 7);
        else
            put_unknown(out);
    }
}

/**
 * Tell whether a part of the first ClientHello was never sent.
 * @param q (const Quic*)
 * @return (bool)
 */
bool quic_hello_pending(const Quic* q) {
    const QuicSpace* sp = &q->space[QS_INITIAL];
    return !sp->got.n && !sp->out.base &&
           (sp->out.next < sp->out.b.n || (sp->out.lost.n && sp->next_pn <= 2));
}

/**
 * Append a frame with a piece of the hello.
 * @param o (const QOut*)
 * @param r (QRange)
 * @param out (Buf*)
 * @param rec (SentFrame*)
 * @return (void)
 */
static void put_piece(const QOut* o, QRange r, Buf* out, SentFrame* rec) {
    size_t n = (size_t)(r.hi - r.lo);
    put_varint(out, 6);
    put_varint(out, r.lo);
    put_varint(out, n);
    buf_put(out, o->b.p + r.lo, n);
    *rec = (SentFrame){.kind = SF_CRYPTO, .off = r.lo, .n = (u32)n};
}

/**
 * Choose what part of the hello the next packet has. With two of them the first one has the
 * beginning and the end, the second one what is between.
 * @param o (QOut*)
 * @param room (size_t)
 * @param part (QRange[2]) the second may be empty
 * @return (void)
 */
static void next_part(QOut* o, size_t room, QRange part[2]) {
    u64 all = o->b.n, most = room - 2 * HELLO_PIECES * PIECE_HEAD;
    if (!o->next && all > most && all <= 2 * most - 128) {
        u64 a = 32 + below(64), middle = CLAMP(all / 2, all - most, most);
        part[0] = (QRange){0, a};
        part[1] = (QRange){a + middle, all};
        ranges_add(&o->lost, a, a + middle);
        o->next = all;
        return;
    }
    part[0] = o->lost.n ? o->lost.p[0] : (QRange){o->next, all};
    part[1] = (QRange){0};
    if (part[0].hi - part[0].lo > most)
        part[0].hi = part[0].lo + most;
    ranges_cut(&o->lost, part[0].lo, part[0].hi);
    o->next = MAX(o->next, part[0].hi);
}

/**
 * Fill a packet with a part of the first ClientHello in small pieces, out of order, with pings and
 * padding in between.
 * @param q (Quic*)
 * @param room (size_t) bytes for frames, all of which are used
 * @param out (Buf*)
 * @param rec (SentFrame*) what to send again if it is lost
 * @param max (int) room in rec, for eight at least
 * @return (int) how many of these
 */
int quic_hello_frames(Quic* q, size_t room, Buf* out, SentFrame* rec, int max) {
    QOut* o = &q->space[QS_INITIAL].out;
    QRange part[2], piece[HELLO_PIECES + 2];
    int n = 0;
    next_part(o, room, part);
    for (int i = 0; i < 2; i++)
        if (part[i].hi > part[i].lo)
            piece[n++] = part[i];
    while (n < MIN(HELLO_PIECES + 2, max)) {
        QRange* p = &piece[below((u32)n)];
        u32 len   = (u32)(p->hi - p->lo);
        if (len < 2)
            break;
        u64 at     = p->lo + 1 + below(len - 1);
        piece[n++] = (QRange){at, p->hi};
        p->hi      = at;
    }
    size_t end = out->n + room, used = HELLO_PINGS;
    for (int i = 0; i < n; i++)
        used += 1 + varint_len(piece[i].lo) + varint_len(piece[i].hi - piece[i].lo) +
                (size_t)(piece[i].hi - piece[i].lo);
    u32 spare = (u32)(room - used);
    int pings = HELLO_PINGS;
    for (int i = 0; i < n; i++) {
        u32 j     = (u32)i + below((u32)(n - i));
        QRange t  = piece[j];
        piece[j]  = piece[i];
        u32 blank = below(3) ? 0 : below(spare / 2 + 1);
        for (spare -= blank; blank; blank--)
            buf_putc(out, 0);
        if (pings && below(2)) {
            buf_putc(out, 1);
            pings--;
        }
        put_piece(o, t, out, &rec[i]);
    }
    while (pings--)
        buf_putc(out, 1);
    while (out->n < end)
        buf_putc(out, 0);
    return n;
}
