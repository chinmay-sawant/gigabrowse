#include "internal.h"
#include <math.h>

enum {
    CH_DATA          = 0,
    CH_INIT          = 1,
    CH_INIT_ACK      = 2,
    CH_SACK          = 3,
    CH_HEARTBEAT     = 4,
    CH_HEARTBEAT_ACK = 5,
    CH_ABORT         = 6,
    CH_SHUTDOWN      = 7,
    CH_SHUTDOWN_ACK  = 8,
    CH_ERROR         = 9,
    CH_COOKIE        = 10,
    CH_COOKIE_ACK    = 11,
    CH_SHUTDOWN_DONE = 14,
    CH_RECONFIG      = 130,
    CH_FORWARD       = 192,
    PAR_COOKIE       = 7,
    PAR_OUT_RESET    = 13,
    PAR_RESET_ANSWER = 16,
    PAR_CHUNKS       = 0x8008,
    PAR_FORWARD      = 0xC000,
    F_END            = 1,
    F_BEGIN          = 2,
    F_LOOSE          = 4,
    PACKET           = 1180,
    PIECE            = PACKET - 12 - 16,
    WINDOW           = 2 << 20,
    MAX_PIECES       = 16384,
    OVERHEAD         = 64,
    MAX_HOLES        = 128,
    MAX_RETRIES      = 12
};

#define RTO_MIN 300.
#define RTO_MAX 10000.
#define ACK_MS 20.

typedef enum { SCTP_IDLE, SCTP_ASKED, SCTP_COOKIE, SCTP_OPEN, SCTP_FAILED } SctpState;

typedef struct Piece {
    u32 tsn, kind;
    u32 next;
    u16 stream, seq;
    u8 flags;
    u8 sent, missed;
    bool acked, again, given_up;
    f64 at, first;
    int retransmits;
    f64 lifetime;
    char* data;
    u32 n;
} Piece;

typedef struct Message {
    SctpSend how;
    char* data;
    size_t n, at;
    u32 number;
    f64 since;
} Message;

struct Sctp {
    SctpHost h;
    int port, peer_port;
    SctpState state;
    u32 tag, peer_tag;
    u8 cookie[16];
    Buf peer_cookie;
    f64 timer;
    int tries;
    VEC(Message) queue;
    size_t queue_at;
    int turn;
    VEC(Piece) flight;
    u32 next_tsn, acked;
    u32 forward;
    u32 messages;
    u16 seq[SCTP_STREAMS];
    f64 window, limit, room;
    size_t flying, partial;
    f64 rto, srtt, var, t3;
    f64 probe_at;
    bool recovering;
    u32 recover_until;
    u32 top;
    VEC(Piece) in;
    size_t held, waiting;
    size_t told;
    u16 expected[SCTP_STREAMS];
    int unacked;
    f64 ack_at;
    VEC(u16) resets;
    VEC(u16) asking;
    u32 reset_number, peer_reset;
    f64 reset_at;
    bool peer_reset_any;
};

/**
 * Compare two numbers that go round.
 * @param a (u32)
 * @param b (u32)
 * @return (bool) a comes after b
 */
static bool after(u32 a, u32 b) { return (i32)(a - b) > 0; }

/**
 * Compute the CRC-32c of a packet.
 * @param p (const char*)
 * @param n (size_t)
 * @return (u32)
 */
static u32 crc32c(const char* p, size_t n) {
    static _Atomic bool ready;
    static u32 table[256];
    if (!ready) {
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++)
                c = c >> 1 ^ (c & 1 ? 0x82F63B78 : 0);
            table[i] = c;
        }
        ready = true;
    }
    u32 c = ~0u;
    for (size_t i = 0; i < n; i++)
        c = table[(c ^ (u8)p[i]) & 255] ^ c >> 8;
    return ~c;
}

/**
 * Begin a packet.
 * @param s (const Sctp*)
 * @param b (Buf*)
 * @param tag (u32)
 * @return (void)
 */
static void packet_begin(const Sctp* s, Buf* b, u32 tag) {
    b->n = 0;
    wr(b, (u64)s->port, 2);
    wr(b, (u64)s->peer_port, 2);
    wr(b, tag, 4);
    wr(b, 0, 4);
}

/**
 * Write the sum of a packet into it.
 * @param b (Buf*) at least 12 bytes
 * @return (void)
 */
void sctp_seal(Buf* b) {
    memset(b->p + 8, 0, 4);
    const u32 c = crc32c(b->p, b->n);
    for (int i = 0; i < 4; i++)
        b->p[8 + i] = (char)(c >> 8 * i);
}

/**
 * Send a packet.
 * @param s (Sctp*)
 * @param b (Buf*)
 * @return (void)
 */
static void packet_send(Sctp* s, Buf* b) {
    sctp_seal(b);
    s->h.send(s->h.ud, buf_str(b));
}

/**
 * Append the head of a chunk.
 * @param b (Buf*)
 * @param type (int)
 * @param flags (int)
 * @return (size_t) for chunk_end
 */
static size_t chunk_begin(Buf* b, int type, int flags) {
    const size_t at = b->n;
    wr(b, (u64)type, 1);
    wr(b, (u64)flags, 1);
    wr(b, 0, 2);
    return at;
}

/**
 * Write the length of a chunk or a parameter, and fill it up.
 * @param b (Buf*)
 * @param at (size_t)
 * @return (void)
 */
static void chunk_end(Buf* b, size_t at) {
    wr_at(b, at + 2, b->n - at, 2);
    while (b->n % 4)
        buf_putc(b, 0);
}

/**
 * Send one chunk alone.
 * @param s (Sctp*)
 * @param type (int)
 * @param body (Str)
 * @return (void)
 */
static void send_chunk(Sctp* s, int type, Str body) {
    Buf b = {0};
    packet_begin(s, &b, s->peer_tag);
    const size_t at = chunk_begin(&b, type, 0);
    buf_puts(&b, body);
    chunk_end(&b, at);
    packet_send(s, &b);
    buf_free(&b);
}

/**
 * Make one end.
 * @param h (const SctpHost*) copied
 * @param port (int)
 * @param peer_port (int)
 * @return (Sctp*)
 */
Sctp* sctp_new(const SctpHost* h, int port, int peer_port) {
    Sctp* s         = xcalloc(1, sizeof *s);
    s->h            = *h;
    s->port         = port;
    s->peer_port    = peer_port;
    s->tag          = rtc_random() | 1;
    s->next_tsn     = rtc_random();
    s->acked        = s->next_tsn - 1;
    s->forward      = s->acked;
    s->reset_number = s->next_tsn;
    s->window       = 10 * PACKET;
    s->limit        = 1 << 20;
    s->room         = 64 << 10;
    s->told         = WINDOW;
    s->rto          = 1000;
    s->t3 = s->timer = s->ack_at = s->reset_at = INFINITY;
    for (int i = 0; i < 4; i++) {
        const u32 v = rtc_random();
        memcpy(s->cookie + 4 * i, &v, 4);
    }
    return s;
}

/**
 * Free one end; the other learns of it by DTLS.
 * @param s (Sctp*) NULL is allowed
 * @return (void)
 */
void sctp_free(Sctp* s) {
    if (!s)
        return;
    for (size_t i = s->queue_at; i < s->queue.n; i++)
        free(s->queue.p[i].data);
    for (size_t i = 0; i < s->flight.n; i++)
        free(s->flight.p[i].data);
    for (size_t i = 0; i < s->in.n; i++)
        free(s->in.p[i].data);
    vec_free(&s->queue);
    vec_free(&s->flight);
    vec_free(&s->in);
    vec_free(&s->resets);
    vec_free(&s->asking);
    buf_free(&s->peer_cookie);
    free(s);
}

/**
 * Send INIT, or the answer to one.
 * @param s (Sctp*)
 * @param answer (bool)
 * @param tag (u32) of the other end, 0 for INIT
 * @return (void)
 */
static void send_init(Sctp* s, bool answer, u32 tag) {
    Buf b = {0};
    packet_begin(s, &b, tag);
    const size_t at = chunk_begin(&b, answer ? CH_INIT_ACK : CH_INIT, 0);
    wr(&b, s->tag, 4);
    wr(&b, WINDOW, 4);
    wr(&b, SCTP_STREAMS, 2);
    wr(&b, SCTP_STREAMS, 2);
    wr(&b, s->next_tsn, 4);
    wr(&b, PAR_FORWARD, 2);
    wr(&b, 4, 2);
    wr(&b, PAR_CHUNKS, 2);
    wr(&b, 6, 2);
    wr(&b, CH_RECONFIG, 1);
    wr(&b, CH_FORWARD, 1);
    wr(&b, 0, 2);
    if (answer) {
        wr(&b, PAR_COOKIE, 2);
        wr(&b, 4 + sizeof s->cookie, 2);
        buf_put(&b, s->cookie, sizeof s->cookie);
    }
    chunk_end(&b, at);
    packet_send(s, &b);
    buf_free(&b);
}

/**
 * Begin.
 * @param s (Sctp*)
 * @param now (f64)
 * @return (void)
 */
void sctp_start(Sctp* s, f64 now) {
    if (s->state != SCTP_IDLE)
        return;
    s->state = SCTP_ASKED;
    s->tries = 0;
    s->timer = now + s->rto;
    send_init(s, false, 0);
}

/**
 * Tell whether messages can go out.
 * @param s (const Sctp*)
 * @return (bool)
 */
bool sctp_ready(const Sctp* s) { return s->state == SCTP_OPEN; }

/**
 * It is over.
 * @param s (Sctp*)
 * @return (void)
 */
static void fail(Sctp* s) {
    if (s->state == SCTP_FAILED)
        return;
    s->state = SCTP_FAILED;
    s->h.failed(s->h.ud);
}

/**
 * Both ends agree now.
 * @param s (Sctp*)
 * @return (void)
 */
static void opened(Sctp* s) {
    s->timer = INFINITY;
    if (s->state == SCTP_OPEN)
        return;
    s->state = SCTP_OPEN;
    s->h.open(s->h.ud);
}

/**
 * Take INIT or its answer.
 * @param s (Sctp*)
 * @param r (RtcReader) of the chunk
 * @param answer (bool)
 * @param now (f64)
 * @return (void)
 */
static void on_init(Sctp* s, RtcReader r, bool answer, f64 now) {
    const u32 tag    = (u32)rd(&r, 4);
    const f64 window = (f64)rd(&r, 4);
    rd(&r, 4);
    const u32 tsn = (u32)rd(&r, 4);
    Str cookie    = S("");
    if (r.bad || !tag)
        return;
    while (r.n - r.at >= 4) {
        const int type  = (int)rd(&r, 2);
        const size_t n  = rd(&r, 2);
        const Str value = n >= 4 ? rd_bytes(&r, n - 4) : S("");
        if (n < 4 || r.bad)
            return;
        r.at = MIN(r.n, r.at + (4 - n % 4) % 4);
        if (type == PAR_COOKIE)
            cookie = value;
    }
    if (s->state == SCTP_OPEN || s->state == SCTP_COOKIE) {
        if (!answer && tag == s->peer_tag)
            send_init(s, true, tag);
        return;
    }
    if (answer && (s->state != SCTP_ASKED || !cookie.n || cookie.n > 4096))
        return;
    s->peer_tag   = tag;
    s->room       = window;
    s->top        = tsn - 1;
    s->peer_reset = tsn - 1;
    if (!answer) {
        send_init(s, true, tag);
        return;
    }
    s->peer_cookie.n = 0;
    buf_puts(&s->peer_cookie, cookie);
    s->state = SCTP_COOKIE;
    s->tries = 0;
    s->timer = now + s->rto;
    send_chunk(s, CH_COOKIE, cookie);
}

/**
 * Take our own cookie back.
 * @param s (Sctp*)
 * @param cookie (Str)
 * @return (void)
 */
static void on_cookie(Sctp* s, Str cookie) {
    if (cookie.n != sizeof s->cookie || memcmp(cookie.p, s->cookie, cookie.n) || !s->peer_tag)
        return;
    send_chunk(s, CH_COOKIE_ACK, S(""));
    opened(s);
}

/**
 * Return what is kept for the page.
 * @param s (const Sctp*)
 * @return (size_t) bytes
 */
static size_t in_store(const Sctp* s) { return s->held + s->waiting + s->in.n * OVERHEAD; }

/**
 * Take note of how much was handed over that nobody has taken yet.
 * @param s (Sctp*)
 * @param bytes (size_t)
 * @return (bool) there is room again, which the next sctp_tick tells the other end
 */
bool sctp_waiting(Sctp* s, size_t bytes) {
    s->waiting = bytes;
    if (s->state != SCTP_OPEN || s->told >= WINDOW / 4 || in_store(s) > WINDOW / 2)
        return false;
    s->ack_at = 0;
    return true;
}

/**
 * Send what we have and what is missing.
 * @param s (Sctp*)
 * @return (void)
 */
static void send_sack(Sctp* s) {
    Buf b           = {0};
    const size_t in = in_store(s);
    int holes       = 0;
    s->told         = in < WINDOW ? WINDOW - in : 0;
    packet_begin(s, &b, s->peer_tag);
    const size_t at = chunk_begin(&b, CH_SACK, 0);
    wr(&b, s->top, 4);
    wr(&b, s->told, 4);
    const size_t count = b.n;
    wr(&b, 0, 4);
    for (size_t i = 0; i < s->in.n && holes < MAX_HOLES;) {
        if (!after(s->in.p[i].tsn, s->top)) {
            i++;
            continue;
        }
        const u32 from = s->in.p[i].tsn;
        u32 to         = from;
        while (++i < s->in.n && s->in.p[i].tsn == to + 1)
            to++;
        if (to - s->top > 65535)
            break;
        wr(&b, from - s->top, 2);
        wr(&b, to - s->top, 2);
        holes++;
    }
    wr_at(&b, count, (u64)holes, 2);
    chunk_end(&b, at);
    packet_send(s, &b);
    buf_free(&b);
    s->unacked = 0;
    s->ack_at  = INFINITY;
}

/**
 * Move the end of what came without a hole on over what is there already.
 * @param s (Sctp*)
 * @return (void)
 */
static void advance(Sctp* s) {
    for (size_t i = 0; i < s->in.n; i++)
        if (s->in.p[i].tsn == s->top + 1)
            s->top++;
        else if (after(s->in.p[i].tsn, s->top))
            break;
}

/**
 * Drop pieces of a message.
 * @param s (Sctp*)
 * @param from (size_t)
 * @param to (size_t) the one behind them
 * @return (void)
 */
static void drop(Sctp* s, size_t from, size_t to) {
    for (size_t i = from; i < to; i++) {
        s->held -= s->in.p[i].n;
        free(s->in.p[i].data);
    }
    memmove(s->in.p + from, s->in.p + to, (s->in.n - to) * sizeof *s->in.p);
    s->in.n -= to - from;
}

/**
 * Find the end of the message that begins with a piece.
 * @param s (const Sctp*)
 * @param i (size_t)
 * @param bytes (size_t*) in all of its pieces
 * @return (size_t) its last piece, or i when it is not complete and has more than one
 */
static size_t whole(const Sctp* s, size_t i, size_t* bytes) {
    size_t end = i;
    *bytes     = s->in.p[i].n;
    while (!(s->in.p[end].flags & F_END)) {
        const Piece* next = end + 1 < s->in.n ? &s->in.p[end + 1] : NULL;
        if (!next || next->tsn != s->in.p[end].tsn + 1 || next->stream != s->in.p[i].stream ||
            next->flags & F_BEGIN)
            return i;
        *bytes += next->n;
        end++;
    }
    return end;
}

/**
 * Hand over messages that are complete and whose turn it is. The numbers of those that lie beyond
 * a hole stay until it is filled: reports need them.
 * @param s (Sctp*)
 * @return (void)
 */
static void deliver(Sctp* s) {
    bool any = true;
    while (any) {
        any = false;
        for (size_t i = 0; i < s->in.n; i++) {
            const Piece p = s->in.p[i];
            size_t bytes;
            if (p.acked || !(p.flags & F_BEGIN) ||
                (!(p.flags & F_LOOSE) && s->expected[p.stream] != p.seq))
                continue;
            const size_t end = whole(s, i, &bytes);
            if (!(s->in.p[end].flags & F_END))
                continue;
            Buf b = {0};
            for (size_t k = i; k <= end; k++) {
                Piece* q = &s->in.p[k];
                if (bytes <= SCTP_MESSAGE)
                    buf_put(&b, q->data, q->n);
                s->held -= q->n;
                free(q->data);
                q->data  = NULL;
                q->n     = 0;
                q->acked = true;
            }
            if (!(p.flags & F_LOOSE))
                s->expected[p.stream]++;
            any = true;
            if (bytes <= SCTP_MESSAGE)
                s->h.message(s->h.ud, p.stream, p.kind, buf_str(&b));
            buf_free(&b);
            i = end;
        }
    }
    size_t left = 0;
    for (size_t i = 0; i < s->in.n; i++)
        if (!s->in.p[i].acked || after(s->in.p[i].tsn, s->top))
            s->in.p[left++] = s->in.p[i];
    s->in.n = left;
}

/**
 * Take a piece of a message.
 * @param s (Sctp*)
 * @param r (RtcReader)
 * @param flags (int)
 * @param now (f64)
 * @return (void)
 */
static void on_data(Sctp* s, RtcReader r, int flags, f64 now) {
    Piece p  = {.flags = (u8)flags, .tsn = (u32)rd(&r, 4)};
    p.stream = (u16)rd(&r, 2);
    p.seq    = (u16)rd(&r, 2);
    p.kind   = (u32)rd(&r, 4);
    p.n      = (u32)(r.n - r.at);
    if (r.bad || !p.n || p.stream >= SCTP_STREAMS)
        return;
    s->unacked++;
    s->ack_at = MIN(s->ack_at, now + ACK_MS);

    const size_t most = p.tsn == s->top + 1 ? 2 * WINDOW : WINDOW + (64 << 10);
    if (!after(p.tsn, s->top) || p.tsn - s->top > MAX_PIECES || s->in.n > MAX_PIECES ||
        in_store(s) > most) {
        s->unacked = 2;
        return;
    }
    size_t at = s->in.n;
    while (at > 0 && after(s->in.p[at - 1].tsn, p.tsn))
        at--;
    if (at > 0 && s->in.p[at - 1].tsn == p.tsn)
        return;
    if (p.tsn != s->top + 1)
        s->unacked = 2;
    p.data = xmalloc(p.n);
    memcpy(p.data, r.p + r.at, p.n);
    s->held += p.n;
    vec_insert(&s->in, at, p);
}

/**
 * The other end has given up what lies before a number.
 * @param s (Sctp*)
 * @param r (RtcReader)
 * @return (void)
 */
static void on_forward(Sctp* s, RtcReader r) {
    const u32 to = (u32)rd(&r, 4);
    s->unacked   = 2;
    if (r.bad || !after(to, s->top) || to - s->top > 1 << 20)
        return;
    s->top = to;
    while (r.n - r.at >= 4) {
        const u16 stream = (u16)rd(&r, 2), seq = (u16)rd(&r, 2);
        if (stream < SCTP_STREAMS && (i16)(seq + 1 - s->expected[stream]) > 0)
            s->expected[stream] = (u16)(seq + 1);
    }
    advance(s);
    deliver(s);
    for (size_t i = s->in.n; i-- > 0;) {
        const Piece* p  = &s->in.p[i];
        const bool past = !(p->flags & F_LOOSE) && (i16)(p->seq - s->expected[p->stream]) < 0;
        if (!after(p->tsn, to) && (past || p->flags & F_LOOSE))
            drop(s, i, i + 1);
    }
}

/**
 * Ask the other end to forget the numbers of the streams that we close.
 * @param s (Sctp*)
 * @param now (f64)
 * @return (void)
 */
static void send_reset(Sctp* s, f64 now) {
    Buf b = {0};
    if (!s->asking.n) {
        for (size_t i = s->resets.n; i-- > 0 && s->asking.n < 200;) {
            bool busy = false;
            for (size_t k = s->queue_at; k < s->queue.n; k++)
                busy |= s->queue.p[k].how.stream == s->resets.p[i];
            for (size_t k = 0; k < s->flight.n; k++)
                busy |= s->flight.p[k].stream == s->resets.p[i] && !s->flight.p[k].acked;
            if (busy)
                continue;
            vec_push(&s->asking, s->resets.p[i]);
            vec_remove(&s->resets, i);
        }
    }
    if (!s->asking.n)
        return;
    packet_begin(s, &b, s->peer_tag);
    const size_t at = chunk_begin(&b, CH_RECONFIG, 0), par = b.n;
    wr(&b, PAR_OUT_RESET, 2);
    wr(&b, 0, 2);
    wr(&b, s->reset_number, 4);
    wr(&b, s->peer_reset, 4);
    wr(&b, s->next_tsn - 1, 4);
    for (size_t i = 0; i < s->asking.n; i++)
        wr(&b, s->asking.p[i], 2);
    wr_at(&b, par + 2, b.n - par, 2);
    chunk_end(&b, at);
    packet_send(s, &b);
    buf_free(&b);
    s->reset_at = now + s->rto;
}

/**
 * Answer a request to forget the numbers of streams.
 * @param s (Sctp*)
 * @param number (u32) of the request
 * @param result (u32) 1: done, 6: later
 * @return (void)
 */
static void answer_reset(Sctp* s, u32 number, u32 result) {
    Buf b = {0};
    wr(&b, PAR_RESET_ANSWER, 2);
    wr(&b, 12, 2);
    wr(&b, number, 4);
    wr(&b, result, 4);
    send_chunk(s, CH_RECONFIG, buf_str(&b));
    buf_free(&b);
}

/**
 * Take a request or an answer about closing streams.
 * @param s (Sctp*)
 * @param r (RtcReader)
 * @return (void)
 */
static void on_reconfig(Sctp* s, RtcReader r) {
    while (r.n - r.at >= 4) {
        const int type = (int)rd(&r, 2);
        const size_t n = rd(&r, 2);
        RtcReader v    = rd_from(n >= 4 ? rd_bytes(&r, n - 4) : S(""));
        r.at           = MIN(r.n, r.at + (4 - n % 4) % 4);
        if (n < 4 || r.bad)
            return;
        const u32 number = (u32)rd(&v, 4);
        if (type == PAR_RESET_ANSWER) {
            const u64 result = rd(&v, 4);
            if (number == s->reset_number && s->asking.n && result != 6) {
                for (size_t i = 0; i < s->asking.n; i++)
                    s->seq[s->asking.p[i]] = 0;
                s->asking.n = 0;
                s->reset_number++;
                s->reset_at = s->resets.n ? 0 : INFINITY;
            }
        } else if (type == PAR_OUT_RESET) {
            rd(&v, 4);
            const u32 last = (u32)rd(&v, 4);
            if (v.bad)
                return;
            if (s->peer_reset_any && number == s->peer_reset) {
                answer_reset(s, number, 1);
                continue;
            }
            if (after(last, s->top)) {
                answer_reset(s, number, 6);
                continue;
            }
            s->peer_reset     = number;
            s->peer_reset_any = true;
            answer_reset(s, number, 1);
            while (v.n - v.at >= 2) {
                const int stream = (int)rd(&v, 2);
                if (stream >= SCTP_STREAMS)
                    continue;
                s->expected[stream] = 0;
                s->h.reset(s->h.ud, stream);
            }
        }
    }
}

/**
 * Close a stream in our direction once its messages are out.
 * @param s (Sctp*)
 * @param stream (int)
 * @return (void)
 */
void sctp_reset(Sctp* s, int stream) {
    vec_push(&s->resets, (u16)stream);
    s->reset_at = MIN(s->reset_at, 0);
}

/**
 * Queue a message.
 * @param s (Sctp*)
 * @param how (const SctpSend*)
 * @param bytes (Str) not empty
 * @param now (f64)
 * @return (void)
 */
void sctp_message(Sctp* s, const SctpSend* how, Str bytes, f64 now) {
    if (s->state == SCTP_FAILED || !bytes.n)
        return;
    Message m = {.how = *how, .n = bytes.n, .number = ++s->messages, .since = now};
    m.data    = xmalloc(bytes.n);
    memcpy(m.data, bytes.p, bytes.n);
    vec_push(&s->queue, m);
}

/**
 * Append a piece to a packet.
 * @param s (const Sctp*)
 * @param b (Buf*)
 * @param p (Piece*)
 * @param now (f64)
 * @return (void)
 */
static void put_piece(const Sctp* s, Buf* b, Piece* p, f64 now) {
    const size_t at = chunk_begin(b, CH_DATA, p->flags);
    wr(b, p->tsn, 4);
    wr(b, p->stream, 2);
    wr(b, p->seq, 2);
    wr(b, p->kind, 4);
    buf_put(b, p->data, p->n);
    chunk_end(b, at);
    p->sent   = (u8)MIN(p->sent + 1, 255);
    p->at     = now;
    p->missed = 0;
    p->next   = s->next_tsn;
    p->again  = false;
}

/**
 * Tell whether a piece need not be sent again.
 * @param p (const Piece*)
 * @param now (f64)
 * @return (bool)
 */
static bool expired(const Piece* p, f64 now) {
    return (p->retransmits >= 0 && p->sent > p->retransmits) ||
           (p->lifetime > 0 && now - p->first > p->lifetime);
}

/**
 * Forget a message that waits. It is near the front, so those before it move up, not the many
 * behind it.
 * @param s (Sctp*)
 * @param i (size_t)
 * @return (void)
 */
static void queue_drop(Sctp* s, size_t i) {
    free(s->queue.p[i].data);
    memmove(s->queue.p + s->queue_at + 1, s->queue.p + s->queue_at,
            (i - s->queue_at) * sizeof *s->queue.p);
    if (++s->queue_at < 1024 || s->queue_at * 2 < s->queue.n) {
        if (s->queue_at == s->queue.n)
            s->queue_at = s->queue.n = 0;
        return;
    }
    s->queue.n -= s->queue_at;
    memmove(s->queue.p, s->queue.p + s->queue_at, s->queue.n * sizeof *s->queue.p);
    s->queue_at = 0;
}

/**
 * Give up all pieces of the message that a piece is of.
 * @param s (Sctp*)
 * @param i (size_t)
 * @return (void)
 */
static void give_up(Sctp* s, size_t i) {
    size_t from = i, to = i;
    while (!(s->flight.p[from].flags & F_BEGIN) && from > 0)
        from--;
    while (!(s->flight.p[to].flags & F_END) && to + 1 < s->flight.n)
        to++;
    if (!(s->flight.p[to].flags & F_END))
        for (size_t k = s->queue_at; k < s->queue.n; k++)
            if (s->queue.p[k].at && s->queue.p[k].how.stream == s->flight.p[to].stream) {
                const SctpSend* how = &s->queue.p[k].how;
                s->h.sent(s->h.ud, how->stream, s->queue.p[k].n - s->queue.p[k].at);
                s->seq[how->stream] = (u16)(s->seq[how->stream] + how->ordered);
                queue_drop(s, k);
                break;
            }
    for (size_t k = from; k <= to; k++) {
        Piece* p = &s->flight.p[k];
        if (!p->acked && !p->again && !p->given_up)
            s->flying -= MIN(s->flying, p->n);
        p->given_up = true;
        p->again    = false;
    }
}

/**
 * Tell the other end up to where it need not wait any more.
 * @param s (Sctp*)
 * @return (void)
 */
static void send_forward(Sctp* s) {
    u32 to = s->acked;
    Buf b = {0}, list = {0};
    i64 told = -1;
    for (size_t i = 0; i < s->flight.n; i++) {
        const Piece* p = &s->flight.p[i];
        if (p->tsn != to + 1 || !(p->given_up || p->acked))
            break;
        to                = p->tsn;
        const i64 message = (i64)p->stream << 16 | p->seq;
        if (p->given_up && !(p->flags & F_LOOSE) && message != told && list.n < 1000) {
            told = message;
            wr(&list, p->stream, 2);
            wr(&list, p->seq, 2);
        }
    }
    if (to != s->acked) {
        wr(&b, to, 4);
        buf_puts(&b, buf_str(&list));
        send_chunk(s, CH_FORWARD, buf_str(&b));
        s->forward = to;
    }
    buf_free(&list);
    buf_free(&b);
}

/**
 * Choose the message whose next piece goes out: streams take turns, and one that has begun is
 * finished first, as the pieces of a message have numbers in a row.
 * @param s (const Sctp*)
 * @return (int) -1 when there is none
 */
static int next_message(const Sctp* s) {
    int best = -1, wait = SCTP_STREAMS + 1;
    for (size_t i = s->queue_at; i < s->queue.n; i++) {
        if (s->queue.p[i].at)
            return (int)i;
        const int d = (s->queue.p[i].how.stream - s->turn + SCTP_STREAMS) % SCTP_STREAMS;
        if (d < wait) {
            wait = d;
            best = (int)i;
        }
        if (i > s->queue_at + 256 && best >= 0)
            break;
    }
    return best;
}

/**
 * Cut the next piece off a message.
 * @param s (Sctp*)
 * @param i (int)
 * @param now (f64)
 * @return (Piece*) in flight
 */
static Piece* cut(Sctp* s, int i, f64 now) {
    Message* m     = &s->queue.p[i];
    const int from = m->how.stream;
    const u32 n    = (u32)MIN(m->n - m->at, PIECE);
    Piece p        = {.tsn         = s->next_tsn++,
                      .kind        = m->how.kind,
                      .stream      = (u16)from,
                      .seq         = m->how.ordered ? s->seq[from] : 0,
                      .first       = m->since,
                      .retransmits = m->how.retransmits,
                      .lifetime    = m->how.lifetime,
                      .n           = n};
    p.flags        = (u8)((m->at ? 0 : F_BEGIN) | (m->at + n == m->n ? F_END : 0) |
                   (m->how.ordered ? 0 : F_LOOSE));
    p.data         = xmalloc(n);
    memcpy(p.data, m->data + m->at, n);
    m->at += n;
    s->h.sent(s->h.ud, from, n);
    if (m->at == m->n) {
        s->seq[from] = (u16)(s->seq[from] + m->how.ordered);
        s->turn      = (from + 1) % SCTP_STREAMS;
        queue_drop(s, (size_t)i);
    }
    vec_push(&s->flight, p);
    return &vec_last(&s->flight);
}

/**
 * Send what the window lets through: what was lost first.
 * @param s (Sctp*)
 * @param now (f64)
 * @return (void)
 */
static void flush(Sctp* s, f64 now) {
    Buf b       = {0};
    int packets = 0;
    if (s->state != SCTP_OPEN)
        return;
    packet_begin(s, &b, s->peer_tag);
    for (size_t i = 0; i < s->flight.n && packets < 64; i++) {
        Piece* p = &s->flight.p[i];
        if (!p->again || (f64)s->flying >= s->window)
            continue;
        if (b.n + p->n + 20 > PACKET) {
            packet_send(s, &b);
            packet_begin(s, &b, s->peer_tag);
            packets++;
        }
        put_piece(s, &b, p, now);
        s->flying += p->n;
    }
    while (packets < 64 && s->queue_at < s->queue.n && s->flight.n < 4 * MAX_PIECES / 5) {
        const f64 room = MIN(s->window, s->room);
        const int i    = next_message(s);
        if ((f64)s->flying >= room) {
            if (s->flying || now < s->probe_at)
                break;
            s->probe_at = now + s->rto;
        }
        const size_t n = MIN(s->queue.p[i].n - s->queue.p[i].at, PIECE);
        if (b.n + n + 20 > PACKET && b.n > 12) {
            packet_send(s, &b);
            packet_begin(s, &b, s->peer_tag);
            packets++;
        }
        Piece* p = cut(s, i, now);
        put_piece(s, &b, p, now);
        s->flying += p->n;
    }
    if (b.n > 12)
        packet_send(s, &b);
    if ((s->flying || after(s->forward, s->acked)) && s->t3 == INFINITY)
        s->t3 = now + s->rto;
    buf_free(&b);
}

/**
 * Learn from how long an answer took.
 * @param s (Sctp*)
 * @param ms (f64)
 * @return (void)
 */
static void measure(Sctp* s, f64 ms) {
    s->var  = s->srtt > 0 ? s->var * .75 + fabs(s->srtt - ms) * .25 : ms / 2;
    s->srtt = s->srtt > 0 ? s->srtt * .875 + ms * .125 : ms;
    s->rto  = CLAMP(s->srtt + 4 * s->var, RTO_MIN, RTO_MAX);
}

/**
 * Mark a piece as arrived.
 * @param s (Sctp*)
 * @param p (Piece*)
 * @param now (f64)
 * @return (u32) bytes that are news
 */
static u32 arrive(Sctp* s, Piece* p, f64 now) {
    if (p->acked)
        return 0;
    p->acked = true;
    if (p->given_up)
        return 0;
    if (!p->again)
        s->flying -= MIN(s->flying, p->n);
    p->again = false;
    if (p->sent == 1)
        measure(s, now - p->at);
    return p->n;
}

/**
 * Count the reports that a piece is missing in; it is sent again after the third.
 * @param s (Sctp*)
 * @param highest (u32) TSN that has arrived for the first time
 * @param now (f64)
 * @return (void)
 */
static void look_for_lost(Sctp* s, u32 highest, f64 now) {
    bool lost = false, given_up = false;
    for (size_t i = 0; i < s->flight.n; i++) {
        Piece* p = &s->flight.p[i];
        if (!after(highest, p->tsn))
            break;
        if (p->acked || p->again || p->given_up || after(p->next, highest) || ++p->missed < 3)
            continue;
        if (expired(p, now)) {
            give_up(s, i);
            given_up = true;
            continue;
        }
        p->again = lost = true;
        s->flying -= MIN(s->flying, p->n);
    }
    if (lost && !s->recovering) {
        s->limit         = MAX(s->window / 2, 4 * PACKET);
        s->window        = s->limit;
        s->partial       = 0;
        s->recovering    = true;
        s->recover_until = s->next_tsn - 1;
    }
    if (given_up)
        send_forward(s);
}

/**
 * Take the part of a report that says what has arrived beyond a hole.
 * @param s (Sctp*)
 * @param r (RtcReader*)
 * @param holes (int)
 * @param now (f64)
 * @param highest (u32*) TSN that has arrived for the first time
 * @return (u32) bytes that are news
 */
static u32 on_holes(Sctp* s, RtcReader* r, int holes, f64 now, u32* highest) {
    u32 fresh = 0;
    for (int i = 0; i < MIN(holes, 1024) && s->flight.n; i++) {
        const u32 from = s->acked + (u32)rd(r, 2), to = s->acked + (u32)rd(r, 2);
        if (r->bad)
            break;
        const u32 first = s->flight.p[0].tsn;
        for (u32 t = after(from, first) ? from : first; !after(t, to) && t - first < s->flight.n;
             t++) {
            Piece* p    = &s->flight.p[t - first];
            const u32 n = arrive(s, p, now);
            fresh += n;
            *highest = n && after(p->tsn, *highest) ? p->tsn : *highest;
        }
    }
    return fresh;
}

/**
 * Let more go out at once, as what went out has arrived: fast at first, then slowly.
 * @param s (Sctp*)
 * @param fresh (u32) bytes that arrived
 * @return (void)
 */
static void grow(Sctp* s, u32 fresh) {
    if (s->window <= s->limit)
        s->window += MIN(fresh, 4 * PACKET);
    else if ((s->partial += fresh) >= (size_t)s->window) {
        s->partial = 0;
        s->window += PACKET;
    }
    s->window = MIN(s->window, 8 << 20);
}

/**
 * Take a report about what has arrived.
 * @param s (Sctp*)
 * @param r (RtcReader)
 * @param now (f64)
 * @return (void)
 */
static void on_sack(Sctp* s, RtcReader r, f64 now) {
    const u32 top   = (u32)rd(&r, 4);
    const f64 room  = (f64)rd(&r, 4);
    const int holes = (int)rd(&r, 2);
    rd(&r, 2);
    if (r.bad || after(s->acked, top) || after(top, s->next_tsn - 1))
        return;
    const size_t before = s->flying;
    u32 fresh = 0, highest = s->acked;
    size_t done = 0;
    for (; done < s->flight.n && !after(s->flight.p[done].tsn, top); done++) {
        const u32 n = arrive(s, &s->flight.p[done], now);
        fresh += n;
        highest = n ? s->flight.p[done].tsn : highest;
        free(s->flight.p[done].data);
    }
    const bool moved = top != s->acked;
    memmove(s->flight.p, s->flight.p + done, (s->flight.n - done) * sizeof *s->flight.p);
    s->flight.n -= done;
    s->acked = top;
    fresh += on_holes(s, &r, holes, now, &highest);
    s->room = room;
    if (s->recovering && !after(s->recover_until, top))
        s->recovering = false;
    if (fresh && moved && !s->recovering && (f64)before + PACKET >= s->window)
        grow(s, fresh);
    if (fresh)
        s->tries = 0;
    look_for_lost(s, highest, now);
    if (after(s->forward, s->acked))
        send_forward(s);
    if (moved || !s->flying)
        s->t3 = s->flying ? now + s->rto : INFINITY;
}

/**
 * Nothing was heard for too long: all that is out counts as lost.
 * @param s (Sctp*)
 * @param now (f64)
 * @return (void)
 */
static void timed_out(Sctp* s, f64 now) {
    bool given_up = false;
    if (++s->tries > MAX_RETRIES) {
        fail(s);
        return;
    }
    s->limit      = MAX(s->window / 2, 4 * PACKET);
    s->window     = PACKET;
    s->recovering = false;
    s->rto        = MIN(s->rto * 2, RTO_MAX);
    s->t3         = INFINITY;
    for (size_t i = 0; i < s->flight.n; i++) {
        Piece* p = &s->flight.p[i];
        if (p->acked || p->given_up)
            continue;
        if (expired(p, now)) {
            give_up(s, i);
            given_up = true;
        } else
            p->again = true;
    }
    s->flying = 0;
    if (given_up || after(s->forward, s->acked))
        send_forward(s);
}

/**
 * Take one chunk.
 * @param s (Sctp*)
 * @param type (int)
 * @param flags (int)
 * @param r (RtcReader) what is in it
 * @param now (f64)
 * @return (void)
 */
static void on_chunk(Sctp* s, int type, int flags, RtcReader r, f64 now) {
    const bool open = s->state == SCTP_OPEN;
    switch (type) {
    case CH_INIT:
    case CH_INIT_ACK:
        on_init(s, r, type == CH_INIT_ACK, now);
        return;
    case CH_COOKIE:
        on_cookie(s, str_n((const char*)r.p, r.n));
        return;
    case CH_COOKIE_ACK:
        if (s->state == SCTP_COOKIE)
            opened(s);
        return;
    case CH_ABORT:
    case CH_SHUTDOWN:
        fail(s);
        return;
    case CH_HEARTBEAT:
        send_chunk(s, CH_HEARTBEAT_ACK, str_n((const char*)r.p, r.n));
        return;
    case CH_DATA:
        if (open)
            on_data(s, r, flags, now);
        return;
    case CH_SACK:
        if (open)
            on_sack(s, r, now);
        return;
    case CH_FORWARD:
        if (open)
            on_forward(s, r);
        return;
    case CH_RECONFIG:
        if (open)
            on_reconfig(s, r);
        return;
    default:
        return;
    }
}

/**
 * Take a packet.
 * @param s (Sctp*)
 * @param packet (Str)
 * @param now (f64)
 * @return (void)
 */
void sctp_packet(Sctp* s, Str packet, f64 now) {
    RtcReader r = rd_from(packet);
    rd(&r, 4);
    const u32 tag  = (u32)rd(&r, 4);
    const Str sum  = rd_bytes(&r, 4);
    const int type = packet.n > 12 ? (u8)packet.p[12] : -1;
    if (r.bad || s->state == SCTP_FAILED || packet.n > 65535)
        return;
    Buf copy = {0};
    buf_puts(&copy, packet);
    memset(copy.p + 8, 0, 4);
    const u32 c = crc32c(copy.p, copy.n);
    buf_free(&copy);
    for (int i = 0; i < 4; i++)
        if ((u8)sum.p[i] != (u8)(c >> 8 * i))
            return;
    if (type == CH_INIT ? tag != 0 : tag != s->tag)
        return;
    while (r.n - r.at >= 4) {
        const int kind = (int)rd(&r, 1), flags = (int)rd(&r, 1);
        const size_t n = rd(&r, 2);
        if (n < 4)
            break;
        const Str body = rd_bytes(&r, n - 4);
        if (r.bad)
            break;
        r.at = MIN(r.n, r.at + (4 - n % 4) % 4);
        on_chunk(s, kind, flags, rd_from(body), now);
        if (s->state == SCTP_FAILED)
            return;
    }
    advance(s);
    deliver(s);
    if (s->unacked >= 2)
        send_sack(s);
    flush(s, now);
}

/**
 * Do what is due.
 * @param s (Sctp*)
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 sctp_tick(Sctp* s, f64 now) {
    if (s->state == SCTP_FAILED || s->state == SCTP_IDLE)
        return INFINITY;
    if (now >= s->timer) {
        if (++s->tries > MAX_RETRIES) {
            fail(s);
            return INFINITY;
        }
        s->timer = now + s->rto * (1 << MIN(s->tries, 3));
        if (s->state == SCTP_ASKED)
            send_init(s, false, 0);
        else
            send_chunk(s, CH_COOKIE, buf_str(&s->peer_cookie));
    }
    if (now >= s->ack_at)
        send_sack(s);
    if (now >= s->t3)
        timed_out(s, now);
    if (s->state == SCTP_FAILED)
        return INFINITY;
    flush(s, now);
    if (s->state == SCTP_OPEN && now >= s->reset_at) {
        s->reset_at = INFINITY;
        send_reset(s, now);
        if (s->resets.n)
            s->reset_at = MIN(s->reset_at, now + 50);
    }
    const bool full = s->room <= 0 && !s->flying && s->queue_at < s->queue.n;
    return MIN(MIN(MIN(s->timer, s->ack_at), MIN(s->t3, s->reset_at)),
               full ? MAX(s->probe_at, now + 1) : INFINITY);
}
