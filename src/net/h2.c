#include "http.h"
#include <stdio.h>

enum {
    F_DATA,
    F_HEADERS,
    F_PRIORITY,
    F_RST,
    F_SETTINGS,
    F_PUSH,
    F_PING,
    F_GOAWAY,
    F_WINDOW,
    F_CONT
};

enum { FL_END_STREAM = 1, FL_ACK = 1, FL_END_HEADERS = 4, FL_PADDED = 8, FL_PRIORITY = 32 };

enum {
    E_NONE,
    E_PROTOCOL,
    E_INTERNAL,
    E_FLOW,
    E_SETTINGS_TIMEOUT,
    E_CLOSED,
    E_FRAME_SIZE,
    E_REFUSED,
    E_CANCEL,
    E_COMPRESSION,
    E_CONNECT,
    E_CALM,
    E_SECURITY,
    E_H1_REQUIRED
};

enum {
    STREAM_WIN      = 6 << 20,
    CONN_WIN        = 15 << 20,
    OUR_FRAME       = 16384,
    OUR_TABLE       = 65536,
    MAX_STREAMS     = 100,
    MAX_PENDING_OUT = 1 << 20
};

#define PING_AFTER_MS 45000.0
#define PING_WAIT_MS 15000.0

typedef struct Stream {
    u32 id;
    int urgency;
    Xfer* x;
    i64 send_win, recv_win;
    u32 credit;
    bool local_done;
    int interim;
} Stream;

struct H2 {
    HpDecoder dec;
    HpEncoder enc;
    VEC(Stream*) s;
    u32 next_id, last_seen;
    i64 send_win, recv_win;
    u32 credit;
    u32 peer_streams, peer_window, peer_frame;
    bool goaway, got_settings, ping_out;
    f64 ping_at;
    size_t turn;
    Buf hb;
    u32 hb_id;
    bool hb_end;
    int hb_frames;
    int noise;
    u32 part_id;
    int part_flags;
    size_t part_left;
};

/**
 * Append a frame header; the caller appends len bytes of payload.
 * @param o (Buf*)
 * @param len (size_t)
 * @param type (int)
 * @param flags (int)
 * @param id (u32)
 * @return (void)
 */
static void frame(Buf* o, size_t len, int type, int flags, u32 id) {
    u8 h[9] = {(u8)(len >> 16), (u8)(len >> 8), (u8)len,       (u8)type, (u8)flags,
               (u8)(id >> 24),  (u8)(id >> 16), (u8)(id >> 8), (u8)id};
    buf_put(o, h, 9);
}

/**
 * Append a 32-bit integer in network byte order.
 * @param o (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void put32(Buf* o, u32 v) {
    u8 b[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    buf_put(o, b, 4);
}

/**
 * Append one SETTINGS parameter.
 * @param o (Buf*)
 * @param id (int)
 * @param v (u32)
 * @return (void)
 */
static void setting(Buf* o, int id, u32 v) {
    u8 b[2] = {(u8)(id >> 8), (u8)id};
    buf_put(o, b, 2);
    put32(o, v);
}

/**
 * Queue RST_STREAM for a stream.
 * @param c (Conn*)
 * @param id (u32)
 * @param code (u32)
 * @return (void)
 */
static void send_rst(Conn* c, u32 id, u32 code) {
    frame(&c->out, 4, F_RST, 0, id);
    put32(&c->out, code);
}

/**
 * Return the open stream with this id, or NULL.
 * @param h (H2*)
 * @param id (u32)
 * @return (Stream*)
 */
static Stream* find(H2* h, u32 id) {
    for (size_t i = 0; i < h->s.n; i++)
        if (h->s.p[i]->id == id)
            return h->s.p[i];
    return NULL;
}

/**
 * Forget the stream and return its exchange, detached.
 * @param c (Conn*)
 * @param s (Stream*)
 * @return (Xfer*)
 */
static Xfer* drop(Conn* c, Stream* s) {
    H2* h   = c->h2;
    Xfer* x = s->x;
    for (size_t i = 0; i < h->s.n; i++)
        if (h->s.p[i] == s) {
            vec_remove(&h->s, i);
            break;
        }
    free(s);
    x->c   = NULL;
    x->sid = 0;
    if (!h->s.n) {
        c->idle_since = now_ms();
        if (h->goaway)
            c->dead = true;
    }
    c->net->pump = true;
    return x;
}

/**
 * Reset one stream and finish its exchange with the error why.
 * @param c (Conn*)
 * @param s (Stream*)
 * @param code (u32)
 * @param why (const char*)
 * @return (void)
 */
static void stream_error(Conn* c, Stream* s, u32 code, const char* why) {
    send_rst(c, s->id, code);
    xfer_finish(drop(c, s), why);
}

/**
 * Send GOAWAY and fail the connection with all its streams.
 * @param c (Conn*)
 * @param code (u32)
 * @param why (const char*)
 * @return (void)
 */
static void fatal(Conn* c, u32 code, const char* why) {
    if (c->dead)
        return;
    frame(&c->out, 8, F_GOAWAY, 0, 0);
    put32(&c->out, 0);
    put32(&c->out, code);
    c->h2->goaway = true;
    conn_flush(c);
    conn_fail(c, why);
}

/**
 * Set up HTTP/2 on a new connection and queue the preface, SETTINGS and window update.
 * @param c (Conn*)
 * @return (void)
 */
void h2_open(Conn* c) {
    H2* h = c->h2 = xcalloc(1, sizeof *h);
    hpack_decoder_init(&h->dec, OUR_TABLE);
    hpack_encoder_init(&h->enc);
    h->next_id      = 1;
    h->send_win     = 65535;
    h->recv_win     = CONN_WIN;
    h->peer_streams = MAX_STREAMS;
    h->peer_window  = 65535;
    h->peer_frame   = 16384;
    buf_puts(&c->out, S("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"));
    frame(&c->out, 24, F_SETTINGS, 0, 0);
    setting(&c->out, 1, OUR_TABLE);
    setting(&c->out, 2, 0);
    setting(&c->out, 4, STREAM_WIN);
    setting(&c->out, 6, MAX_HEAD_BYTES);
    frame(&c->out, 4, F_WINDOW, 0, 0);
    put32(&c->out, CONN_WIN - 65535);
}

/**
 * Free the protocol state; the exchanges must be detached already. NULL is allowed.
 * @param h (H2*)
 * @return (void)
 */
void h2_free(H2* h) {
    if (!h)
        return;
    for (size_t i = 0; i < h->s.n; i++)
        free(h->s.p[i]);
    vec_free(&h->s);
    buf_free(&h->hb);
    hp_table_free(&h->dec.t);
    hp_table_free(&h->enc.t);
    free(h);
}

/**
 * Tell whether the connection speaks HTTP/2 and has no open stream.
 * @param c (const Conn*)
 * @return (bool)
 */
bool h2_idle(const Conn* c) { return c->h2 && !c->h2->s.n; }

/**
 * Tell whether the connection will never take another stream.
 * @param c (const Conn*)
 * @return (bool)
 */
bool h2_draining(const Conn* c) {
    return c->h2->goaway || c->h2->next_id >= 0x7ffffff0u || !c->h2->peer_streams;
}

/**
 * Tell whether a stream may be opened now, within the peer's limit and ours.
 * @param c (Conn*)
 * @return (bool)
 */
bool h2_can_start(Conn* c) {
    H2* h = c->h2;
    return !h->goaway && h->s.n < MIN(h->peer_streams, (u32)MAX_STREAMS) &&
           h->next_id < 0x7ffffff0u;
}

/**
 * Encode a header with its name lower-cased; credentials are marked never-indexed.
 * @param h (H2*)
 * @param hb (Buf*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
static void put_header(H2* h, Buf* hb, Str name, Str value) {
    char low[128];
    Buf big = {0};
    Str l   = {low, name.n};
    if (name.n > sizeof low) {
        buf_reserve(&big, name.n);
        l.p = big.p;
    }
    for (size_t i = 0; i < name.n; i++)
        ((char*)l.p)[i] = (char)ch_lower(name.p[i]);
    hpack_encode(&h->enc, l, value,
                 str_eq(l, S("authorization")) || (str_eq(l, S("cookie")) && value.n < 20), hb);
    buf_free(&big);
}

/**
 * Append the priority of a new stream in the old form of RFC 7540, which browsers still send beside
 * the header: below the last open stream that is no less urgent, as the only one there.
 * @param h (H2*)
 * @param o (Buf*)
 * @param urgency (int)
 * @return (void)
 */
static void put_priority(H2* h, Buf* o, int urgency) {
    static const u8 weights[] = {255, 219, 182, 146, 109, 73, 36, 0};
    const Stream* parent      = NULL;
    for (size_t i = 0; i < h->s.n; i++) {
        const Stream* s = h->s.p[i];
        if (s->urgency <= urgency && (!parent || s->urgency >= parent->urgency))
            parent = s;
    }
    put32(o, 0x80000000u | (parent ? parent->id : 0));
    buf_putc(o, (char)weights[urgency & 7]);
}

/**
 * Append the header that tells the priority (RFC 9218), if it is not the usual one.
 * @param h (H2*)
 * @param hb (Buf*)
 * @param x (const Xfer*)
 * @return (void)
 */
static void put_urgency(H2* h, Buf* hb, const Xfer* x) {
    char v[8] = "i";
    if (x->urgency != 3)
        snprintf(v, sizeof v, "u=%d%s", x->urgency, x->incremental ? ", i" : "");
    else if (!x->incremental)
        return;
    put_header(h, hb, S("priority"), str_c(v));
}

/**
 * Open a stream for an exchange and queue its request headers; h2_fill sends the body.
 * @param c (Conn*)
 * @param x (Xfer*)
 * @return (void)
 */
void h2_start(Conn* c, Xfer* x) {
    H2* h = c->h2;
    if (h->next_id > 1)
        c->reused = true;
    Stream* s = xcalloc(1, sizeof *s);
    *s        = (Stream){.id         = h->next_id,
                         .urgency    = x->urgency,
                         .x          = x,
                         .send_win   = h->peer_window,
                         .recv_win   = STREAM_WIN,
                         .local_done = !x->body.n};
    h->next_id += 2;
    x->sid       = s->id;
    x->expect    = LEN_NONE;
    x->received  = 0;
    x->head_only = str_eq(x->method, S("HEAD"));
    Buf hb       = {0};
    put_priority(h, &hb, x->urgency);
    vec_push(&h->s, s);
    put_header(h, &hb, S(":method"), x->method);
    put_header(h, &hb, S(":authority"), x->authority);
    put_header(h, &hb, S(":scheme"), x->scheme);
    put_header(h, &hb, S(":path"), x->target);
    for (size_t i = 0; i < x->h.n; i++) {
        Str n = x->h.p[i].name, v = x->h.p[i].value;
        if (!str_ieq(n, S("cookie"))) {
            put_header(h, &hb, n, v);
            continue;
        }
        while (v.n) {
            ptrdiff_t semi = str_find(v, S("; "));
            put_header(h, &hb, n, semi < 0 ? v : str_sub(v, 0, (size_t)semi));
            v = semi < 0 ? (Str){0} : str_sub(v, (size_t)semi + 2, v.n);
        }
    }
    put_urgency(h, &hb, x);
    size_t off = 0;
    do {
        size_t n = MIN(hb.n - off, (size_t)h->peer_frame);
        frame(&c->out, n, off ? F_CONT : F_HEADERS,
              (off + n == hb.n ? FL_END_HEADERS : 0) | (off ? 0 : FL_PRIORITY) |
                  (!off && s->local_done ? FL_END_STREAM : 0),
              s->id);
        buf_put(&c->out, hb.p + off, n);
        off += n;
    } while (off < hb.n);
    buf_free(&hb);
}

/**
 * Round robin over streams that still have body to send.
 * @param c (Conn*)
 * @return (void)
 */
void h2_fill(Conn* c) {
    H2* h = c->h2;
    for (size_t idle = 0;
         h->s.n && idle < h->s.n && h->send_win > 0 && c->out.n - c->out_off < 2 * RBUF;) {
        Stream* s   = h->s.p[h->turn++ % h->s.n];
        size_t left = s->x->body.n - s->x->body_off;
        if (s->local_done || s->send_win <= 0) {
            idle++;
            continue;
        }
        idle     = 0;
        h->noise = 0;
        size_t n = MIN(MIN(left, (size_t)h->peer_frame), (size_t)MIN(h->send_win, s->send_win));
        s->local_done = n == left;
        frame(&c->out, n, F_DATA, s->local_done ? FL_END_STREAM : 0, s->id);
        buf_put(&c->out, s->x->body.p + s->x->body_off, n);
        s->x->body_off += n;
        s->send_win -= (i64)n;
        h->send_win -= (i64)n;
        if (s->x->ops->sent)
            s->x->ops->sent(s->x);
    }
}

/**
 * Reset the stream of an exchange and forget it, without callbacks.
 * @param c (Conn*)
 * @param x (Xfer*)
 * @return (void)
 */
void h2_cancel(Conn* c, Xfer* x) {
    Stream* s = find(c->h2, x->sid);
    if (!s)
        return;
    if (!c->dead)
        send_rst(c, s->id, E_CANCEL);
    drop(c, s);
    if (!c->dead)
        c->rd_ready = true;
}

/**
 * Return received bytes to the peer's stream window, unless the exchange is paused.
 * @param c (Conn*)
 * @param s (Stream*)
 * @return (void)
 */
static void credit_stream(Conn* c, Stream* s) {
    if (s->x->paused || s->credit < STREAM_WIN / 4)
        return;
    frame(&c->out, 4, F_WINDOW, 0, s->id);
    put32(&c->out, s->credit);
    s->recv_win += s->credit;
    s->credit = 0;
}

/**
 * Reopen the receive window of an exchange that is no longer paused.
 * @param c (Conn*)
 * @param x (Xfer*)
 * @return (void)
 */
void h2_resume(Conn* c, Xfer* x) {
    Stream* s = find(c->h2, x->sid);
    if (s)
        credit_stream(c, s);
}

/**
 * Fail every stream of a lost connection, or requeue those that are safe to repeat.
 * @param c (Conn*)
 * @param err (const char*)
 * @return (void)
 */
void h2_close(Conn* c, const char* err) {
    H2* h      = c->h2;
    bool clean = h->goaway;
    while (h->s.n) {
        Xfer* x = drop(c, h->s.p[h->s.n - 1]);
        if (c->reused && !clean && !x->got_head && !x->retried && !x->no_retry)
            xfer_requeue(x);
        else
            xfer_finish(x, err);
    }
}

/**
 * Tell whether n is a valid header name without upper-case letters, as HTTP/2 requires.
 * @param n (Str)
 * @return (bool)
 */
static bool lower_token(Str n) {
    for (size_t i = 0; i < n.n; i++)
        if (n.p[i] >= 'A' && n.p[i] <= 'Z')
            return false;
    return header_name_ok(n);
}

/**
 * Tell whether v holds no NUL, CR or LF.
 * @param v (Str)
 * @return (bool)
 */
static bool value_clean(Str v) {
    return !memchr(v.p, 0, v.n) && !memchr(v.p, '\r', v.n) && !memchr(v.p, '\n', v.n);
}

/**
 * Split off :status; false when the response is malformed (RFC 9113 8.1.1, 8.2).
 * @param in (Headers*)
 * @param status (int*)
 * @param out (Headers*)
 * @return (bool)
 */
bool response_split(Headers* in, int* status, Headers* out) {
    *status      = -1;
    bool regular = false;
    for (size_t i = 0; i < in->n; i++) {
        Str n = in->p[i].name, v = in->p[i].value;
        if (v.n && !value_clean(v))
            return false;
        if (n.n && n.p[0] == ':') {
            if (regular || *status >= 0 || !str_eq(n, S(":status")) || v.n != 3 ||
                !ch_digit(v.p[0]) || !ch_digit(v.p[1]) || !ch_digit(v.p[2]))
                return false;
            *status = (v.p[0] - '0') * 100 + (v.p[1] - '0') * 10 + v.p[2] - '0';
            continue;
        }
        regular = true;
        if (!lower_token(n) || str_eq(n, S("connection")) || str_eq(n, S("transfer-encoding")) ||
            str_eq(n, S("upgrade")) || str_eq(n, S("keep-alive")) ||
            str_eq(n, S("proxy-connection")))
            return false;
        headers_add(out, n, http_trim(v));
    }
    return *status >= 0;
}

/**
 * Finish an exchange at the end of its stream, checking the body length first.
 * @param c (Conn*)
 * @param s (Stream*)
 * @return (void)
 */
static void end_stream(Conn* c, Stream* s) {
    Xfer* x = s->x;
    if (x->expect >= 0 && x->received != x->expect) {
        stream_error(c, s, E_PROTOCOL, "http: body length does not match Content-Length");
        return;
    }
    if (!s->local_done)
        send_rst(c, s->id, E_NONE);
    xfer_finish(drop(c, s), NULL);
}

/**
 * Decode the assembled header block and pass it on as response head, interim or trailers.
 * @param c (Conn*)
 * @return (void)
 */
static void on_headers(Conn* c) {
    H2* h       = c->h2;
    u32 id      = h->hb_id;
    Headers raw = {0}, hs = {0};
    bool big;
    int status;
    h->hb_id = 0;
    bool ok  = hpack_decode(&h->dec, buf_str(&h->hb), &raw, &big);
    h->hb.n  = 0;
    if (h->hb.cap > RBUF)
        buf_free(&h->hb);
    Stream* s = find(h, id);
    if (!ok)
        fatal(c, E_COMPRESSION, "http: header compression error");
    else if (s && big)
        stream_error(c, s, E_CALM, "http: response headers too large");
    else if (s && s->x->got_head) {
        if (!h->hb_end)
            stream_error(c, s, E_PROTOCOL, "http: malformed trailers");
        else
            end_stream(c, s);
    } else if (s) {
        Xfer* x = s->x;
        if (!response_split(&raw, &status, &hs) || status == 101)
            stream_error(c, s, E_PROTOCOL, "http: malformed response headers");
        else if (status >= 100 && status < 200) {
            if (h->hb_end || ++s->interim > 32)
                stream_error(c, s, E_PROTOCOL, "http: malformed interim response");
        } else {
            i64 len      = h1_content_length(&hs);
            bool no_body = x->head_only || status == 204 || status == 205 || status == 304;
            if (len == LEN_BAD && !no_body)
                stream_error(c, s, E_PROTOCOL, "http: conflicting Content-Length");
            else {
                x->expect   = no_body ? LEN_NONE : len;
                x->got_head = true;
                alt_learn(c, &hs);
                x->ops->headers(x, status, (Str){0}, &hs);
                if (!c->dead && h->hb_end && (s = find(h, id)))
                    end_stream(c, s);
            }
        }
    }
    headers_free(&raw);
    headers_free(&hs);
}

/**
 * Account for a DATA frame in both windows and deliver its bytes; wire includes the padding.
 * @param c (Conn*)
 * @param id (u32)
 * @param flags (int)
 * @param d (Str)
 * @param wire (size_t)
 * @return (void)
 */
static void on_data(Conn* c, u32 id, int flags, Str d, size_t wire) {
    H2* h     = c->h2;
    Stream* s = find(h, id);
    h->recv_win -= (i64)wire;
    h->credit += (u32)wire;
    if (h->recv_win < 0) {
        fatal(c, E_FLOW, "http: flow control violated");
        return;
    }
    if (h->credit >= CONN_WIN / 4) {
        frame(&c->out, 4, F_WINDOW, 0, 0);
        put32(&c->out, h->credit);
        h->recv_win += h->credit;
        h->credit = 0;
    }
    if (!s) {
        if (id >= h->next_id || !(id & 1))
            fatal(c, E_PROTOCOL, "http: data on an idle stream");
        return;
    }
    Xfer* x = s->x;
    s->recv_win -= (i64)wire;
    s->credit += (u32)wire;
    if (s->recv_win < 0) {
        stream_error(c, s, E_FLOW, "http: flow control violated");
        return;
    }
    if (!x->got_head) {
        stream_error(c, s, E_PROTOCOL, "http: body before headers");
        return;
    }
    x->received += (i64)d.n;
    if (x->expect >= 0 && x->received > x->expect) {
        stream_error(c, s, E_PROTOCOL, "http: body length does not match Content-Length");
        return;
    }
    if (d.n) {
        h->noise = 0;
        x->ops->data(x, d);
        if (c->dead || !(s = find(h, id)))
            return;
    }
    if (flags & FL_END_STREAM)
        end_stream(c, s);
    else
        credit_stream(c, s);
}

/**
 * Apply the peer's SETTINGS and acknowledge them; bad values close the connection.
 * @param c (Conn*)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_settings(Conn* c, int flags, u32 id, Str p) {
    H2* h    = c->h2;
    bool ack = flags & FL_ACK;
    if (id || (ack ? p.n : p.n % 6)) {
        fatal(c, id ? E_PROTOCOL : E_FRAME_SIZE, "http: bad settings");
        return;
    }
    if (ack)
        return;
    for (size_t i = 0; i + 6 <= p.n; i += 6) {
        const u8* b = (const u8*)p.p + i;
        int key     = b[0] << 8 | b[1];
        u32 v       = load_be32(b + 2);
        if (key == 1)
            hpack_encoder_limit(&h->enc, v);
        else if (key == 3)
            h->peer_streams = v;
        else if (key == 4) {
            if (v > 0x7fffffff) {
                fatal(c, E_FLOW, "http: bad settings");
                return;
            }
            i64 delta = (i64)v - h->peer_window;
            for (size_t k = 0; k < h->s.n; k++)
                if ((h->s.p[k]->send_win += delta) > 0x7fffffff) {
                    fatal(c, E_FLOW, "http: bad settings");
                    return;
                }
            h->peer_window = v;
        } else if (key == 5) {
            if (v < 16384 || v > 16777215) {
                fatal(c, E_PROTOCOL, "http: bad settings");
                return;
            }
            h->peer_frame = MIN(v, (u32)65536);
        }
    }
    h->got_settings = true;
    c->net->pump    = true;
    frame(&c->out, 0, F_SETTINGS, FL_ACK, 0);
}

/**
 * Stop opening streams and requeue those that the server says it did not process.
 * @param c (Conn*)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_goaway(Conn* c, u32 id, Str p) {
    if (id || p.n < 8) {
        fatal(c, E_FRAME_SIZE, "http: bad GOAWAY");
        return;
    }
    H2* h       = c->h2;
    const u8* b = (const u8*)p.p;
    u32 last    = load_be32(b) & 0x7fffffff;
    h->goaway   = true;
    LOGI("net", STR_FMT ": GOAWAY %u code %u", STR_ARG(c->g->host), last, load_be32(b + 4));
    for (size_t i = h->s.n; i-- > 0 && !c->dead;) {
        if (i >= h->s.n || h->s.p[i]->id <= last)
            continue;
        Xfer* x = drop(c, h->s.p[i]);
        if (x->retried)
            xfer_finish(x, "http: refused by the server");
        else
            xfer_requeue(x);
    }
    if (!h->s.n)
        c->dead = true;
}

/**
 * Start assembling the header block of a HEADERS frame, without its priority fields.
 * @param c (Conn*)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_headers_frame(Conn* c, int flags, u32 id, Str p) {
    H2* h = c->h2;
    if (!(id & 1) || id >= h->next_id) {
        fatal(c, E_PROTOCOL, "http: headers on an idle stream");
        return;
    }
    if (flags & FL_PRIORITY) {
        if (p.n < 5) {
            fatal(c, E_FRAME_SIZE, "http: bad frame size");
            return;
        }
        p = str_sub(p, 5, p.n);
    }
    h->hb.n      = 0;
    h->hb_id     = id;
    h->hb_end    = flags & FL_END_STREAM;
    h->hb_frames = 0;
    buf_puts(&h->hb, p);
    if (flags & FL_END_HEADERS)
        on_headers(c);
}

/**
 * Append a CONTINUATION frame to the header block, within the limits of size and count.
 * @param c (Conn*)
 * @param flags (int)
 * @param p (Str)
 * @return (void)
 */
static void on_continuation(Conn* c, int flags, Str p) {
    H2* h = c->h2;
    if (!h->hb_id)
        fatal(c, E_PROTOCOL, "http: stray CONTINUATION");
    else if (h->hb.n + p.n > MAX_HEAD_BYTES || ++h->hb_frames > 64)
        fatal(c, E_CALM, "http: response headers too large");
    else {
        buf_puts(&h->hb, p);
        if (flags & FL_END_HEADERS)
            on_headers(c);
    }
}

/**
 * End the stream the server reset; one it refused before doing any work is tried again.
 * @param c (Conn*)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_reset(Conn* c, u32 id, Str p) {
    if (p.n != 4) {
        fatal(c, E_FRAME_SIZE, "http: bad frame size");
        return;
    }
    if (!id || id >= c->h2->next_id) {
        fatal(c, E_PROTOCOL, "http: reset of an idle stream");
        return;
    }
    Stream* s = find(c->h2, id);
    if (!s)
        return;
    u32 code = load_be32((const u8*)p.p);
    Xfer* x  = drop(c, s);
    if (code == E_REFUSED && !x->retried && !x->got_head)
        xfer_requeue(x);
    else
        xfer_finish(x, "http: stream reset by the server");
}

/**
 * Answer a PING; the answer to one of ours needs no more than its arrival.
 * @param c (Conn*)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_ping(Conn* c, int flags, u32 id, Str p) {
    if (id || p.n != 8)
        fatal(c, E_FRAME_SIZE, "http: bad ping");
    else if (!(flags & FL_ACK)) {
        frame(&c->out, 8, F_PING, FL_ACK, 0);
        buf_puts(&c->out, p);
    }
}

/**
 * Raise the send window of a stream, or of the connection for stream 0.
 * @param c (Conn*)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_window_update(Conn* c, u32 id, Str p) {
    if (p.n != 4) {
        fatal(c, E_FRAME_SIZE, "http: bad frame size");
        return;
    }
    u32 inc = load_be32((const u8*)p.p) & 0x7fffffff;
    if (!id) {
        if (!inc || (c->h2->send_win += inc) > 0x7fffffff)
            fatal(c, E_FLOW, "http: flow control violated");
        return;
    }
    Stream* s = find(c->h2, id);
    if (s && (!inc || (s->send_win += inc) > 0x7fffffff))
        stream_error(c, s, E_FLOW, "http: flow control violated");
}

/**
 * Tell whether a frame of this type may come now; otherwise the connection has been failed.
 * @param c (Conn*)
 * @param type (int)
 * @param id (u32)
 * @return (bool)
 */
static bool frame_expected(Conn* c, int type, u32 id) {
    H2* h = c->h2;
    if (!h->got_settings && type != F_SETTINGS)
        fatal(c, E_PROTOCOL, "http: server did not start with SETTINGS");
    else if (h->hb_id && (type != F_CONT || id != h->hb_id))
        fatal(c, E_PROTOCOL, "http: interleaved header block");
    else if (type != F_DATA && type != F_HEADERS && ++h->noise > 10000)
        fatal(c, E_CALM, "http: too many control frames");
    else
        return true;
    return false;
}

/**
 * Handle a DATA frame without its padding; too many empty ones end the connection.
 * @param c (Conn*)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @param wire (size_t)
 * @return (void)
 */
static void on_data_frame(Conn* c, int flags, u32 id, Str p, size_t wire) {
    if (!id)
        fatal(c, E_PROTOCOL, "http: bad stream");
    else if (!p.n && !(flags & FL_END_STREAM) && ++c->h2->noise > 10000)
        fatal(c, E_CALM, "http: too many empty frames");
    else
        on_data(c, id, flags, p, wire);
}

/**
 * Validate one frame and act on it; protocol errors close the stream or the connection.
 * @param c (Conn*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (void)
 */
static void on_frame(Conn* c, int type, int flags, u32 id, Str p) {
    size_t wire = p.n;
    if (!frame_expected(c, type, id))
        return;
    if ((type == F_DATA || type == F_HEADERS) && (flags & FL_PADDED)) {
        u8 pad = p.n ? (u8)p.p[0] : 0;
        if (pad >= p.n) {
            fatal(c, E_PROTOCOL, "http: bad padding");
            return;
        }
        p = str_sub(p, 1, p.n - pad);
    }
    switch (type) {
    case F_DATA:
        on_data_frame(c, flags, id, p, wire);
        break;
    case F_HEADERS:
        on_headers_frame(c, flags, id, p);
        break;
    case F_CONT:
        on_continuation(c, flags, p);
        break;
    case F_PRIORITY:
        if (p.n != 5)
            fatal(c, E_FRAME_SIZE, "http: bad frame size");
        break;
    case F_RST:
        on_reset(c, id, p);
        break;
    case F_SETTINGS:
        on_settings(c, flags, id, p);
        break;
    case F_PUSH:
        fatal(c, E_PROTOCOL, "http: push was disabled");
        break;
    case F_PING:
        on_ping(c, flags, id, p);
        break;
    case F_GOAWAY:
        on_goaway(c, id, p);
        break;
    case F_WINDOW:
        on_window_update(c, id, p);
        break;
    default:
        break;
    }
    if (!c->dead && c->out.n - c->out_off > MAX_PENDING_OUT && type != F_DATA && type != F_HEADERS)
        fatal(c, E_CALM, "http: peer floods without reading");
}

/**
 * Deliver what is there of an unfinished DATA frame; its flags count with the last byte.
 * @param c (Conn*)
 * @return (bool) false when more input is needed
 */
static bool more_data(Conn* c) {
    H2* h    = c->h2;
    size_t n = MIN(h->part_left, c->in.n - c->in_off);
    if (!n)
        return false;
    Str piece = str_n(c->in.p + c->in_off, n);
    c->in_off += n;
    h->part_left -= n;
    on_data(c, h->part_id, h->part_left ? 0 : h->part_flags, piece, n);
    return true;
}

/**
 * Begin with a DATA frame that is not whole yet. The first flight of a server is often shorter than
 * its first frame, so waiting for the rest would cost the page a round trip.
 * @param c (Conn*)
 * @param p (const u8*) the frame header
 * @param len (size_t)
 * @return (bool) false when the frame has to be complete
 */
static bool begin_data(Conn* c, const u8* p, size_t len) {
    H2* h  = c->h2;
    u32 id = load_be32(p + 5) & 0x7fffffff;
    if (p[3] != F_DATA || (p[4] & FL_PADDED) || !id || !frame_expected(c, F_DATA, id))
        return false;
    h->part_id    = id;
    h->part_flags = p[4];
    h->part_left  = len;
    c->in_off += 9;
    return true;
}

/**
 * Handle every complete frame in the input buffer, and the beginning of a DATA frame.
 * @param c (Conn*)
 * @return (void)
 */
void h2_input(Conn* c) {
    c->h2->ping_out = false;
    while (!c->dead) {
        if (c->h2->part_left) {
            if (!more_data(c))
                return;
            continue;
        }
        if (c->in.n - c->in_off < 9)
            return;
        const u8* p = (const u8*)c->in.p + c->in_off;
        size_t len  = (size_t)p[0] << 16 | (size_t)p[1] << 8 | p[2];
        if (len > OUR_FRAME) {
            fatal(c, E_FRAME_SIZE,
                  c->h2->got_settings ? "http: oversized frame" : "http: not an HTTP/2 server");
            return;
        }
        if (c->in.n - c->in_off < 9 + len) {
            if (!begin_data(c, p, len))
                return;
            continue;
        }
        c->in_off += 9 + len;
        on_frame(c, p[3], p[4], load_be32(p + 5) & 0x7fffffff, str_n((const char*)p + 9, len));
    }
}

/**
 * Send a PING on a silent connection and fail it when no answer comes in time.
 * @param c (Conn*)
 * @param now (f64)
 * @param wake (f64*)
 * @return (void)
 */
void h2_timers(Conn* c, f64 now, f64* wake) {
    H2* h = c->h2;
    if (!h->s.n)
        return;
    if (h->ping_out) {
        if (now >= h->ping_at + PING_WAIT_MS)
            conn_fail(c, "timeout: the connection went silent");
        else
            *wake = MIN(*wake, h->ping_at + PING_WAIT_MS);
    } else if (now >= c->last_rx + PING_AFTER_MS) {
        frame(&c->out, 8, F_PING, 0, 0);
        buf_put(&c->out, "stillup?", 8);
        h->ping_out = true;
        h->ping_at  = now;
        *wake       = MIN(*wake, now + PING_WAIT_MS);
        conn_flush(c);
    } else
        *wake = MIN(*wake, c->last_rx + PING_AFTER_MS);
}
