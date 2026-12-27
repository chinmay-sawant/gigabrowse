#include "server.h"

enum { FR_DATA, FR_HEADERS, FR_RST = 3, FR_SETTINGS, FR_PING = 6, FR_GOAWAY, FR_WINDOW, FR_CONT };

enum { END_STREAM = 1, END_HEADERS = 4 };

typedef struct Stream {
    u32 id;
    Buf block, body;
    i64 window;
} Stream;

typedef struct Session {
    Line* line;
    HpDecoder in;
    HpEncoder out;
    i64 window, first_window;
    VEC(Stream) streams;
    VEC(u32) due;
} Session;

/**
 * Send a frame.
 * @param s (Session*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (bool)
 */
static bool send_frame(Session* s, int type, int flags, u32 id, Str p) {
    char head[9] = {(char)(p.n >> 16), (char)(p.n >> 8), (char)p.n,       (char)type, (char)flags,
                    (char)(id >> 24),  (char)(id >> 16), (char)(id >> 8), (char)id};
    Buf o        = {0};
    buf_put(&o, head, 9);
    buf_puts(&o, p);
    bool ok = line_write(s->line, buf_str(&o));
    buf_free(&o);
    return ok;
}

/**
 * Read four bytes as a number without its highest bit.
 * @param p (const char*)
 * @return (u32)
 */
static u32 number(const char* p) {
    const u8* b = (const u8*)p;
    return ((u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]) & 0x7fffffff;
}

/**
 * Return a stream by its number, or NULL.
 * @param s (Session*)
 * @param id (u32)
 * @return (Stream*)
 */
static Stream* stream_of(Session* s, u32 id) {
    for (size_t i = 0; i < s->streams.n; i++)
        if (s->streams.p[i].id == id)
            return &s->streams.p[i];
    return NULL;
}

/**
 * Forget a stream.
 * @param s (Session*)
 * @param id (u32)
 * @return (void)
 */
static void end_stream(Session* s, u32 id) {
    Stream* t = stream_of(s, id);
    if (!t)
        return;
    buf_free(&t->block);
    buf_free(&t->body);
    vec_remove(&s->streams, (size_t)(t - s->streams.p));
}

static bool take_frame(Session* s, bool* ended, u32* id);

/**
 * Send the body of an answer as fast as the windows of the client allow.
 * @param s (Session*)
 * @param id (u32)
 * @param x (const Exchange*)
 * @return (bool)
 */
static bool send_body(Session* s, u32 id, const Exchange* x) {
    Str rest_of = buf_str(&x->out);
    bool whole  = x->cut < 0 && !x->hang;
    if (x->cut >= 0)
        rest_of = str_sub(rest_of, 0, (size_t)x->cut);
    while (rest_of.n) {
        Stream* t = stream_of(s, id);
        if (!t)
            return true;
        i64 n = MIN(MIN(t->window, s->window), x->slow ? 256 : 16384);
        if (n <= 0) {
            bool ended = false;
            u32 other;
            if (!take_frame(s, &ended, &other))
                return false;
            if (ended)
                vec_push(&s->due, other);
            continue;
        }
        n = MIN(n, (i64)rest_of.n);
        t->window -= n;
        s->window -= n;
        bool last = whole && (size_t)n == rest_of.n;
        if (!send_frame(s, FR_DATA, last ? END_STREAM : 0, id, str_sub(rest_of, 0, (size_t)n)))
            return false;
        rest_of = str_sub(rest_of, (size_t)n, rest_of.n);
        if (x->slow && rest_of.n)
            host_sleep(x->slow);
    }
    if (x->cut >= 0)
        return send_frame(s, FR_RST, 0, id, S("\0\0\0\2"));
    return true;
}

/**
 * Send the head of an answer.
 * @param s (Session*)
 * @param id (u32)
 * @param x (const Exchange*)
 * @param bare (bool) no body follows
 * @return (bool)
 */
static bool send_head(Session* s, u32 id, const Exchange* x, bool bare) {
    Buf b = {0};
    char n[24];
    snprintf(n, sizeof n, "%d", x->status);
    hpack_encode(&s->out, S(":status"), str_c(n), false, &b);
    if (x->claim >= 0) {
        snprintf(n, sizeof n, "%lld", (long long)x->claim);
        hpack_encode(&s->out, S("content-length"), str_c(n), false, &b);
    }
    Str lines = buf_str(&x->head);
    while (lines.n) {
        ptrdiff_t e = str_find(lines, S("\r\n")), colon = str_find_ch(lines, ':');
        if (e < 0)
            break;
        if (colon > 0 && colon < e) {
            Buf name = {0};
            for (ptrdiff_t i = 0; i < colon; i++)
                buf_putc(&name, (char)ch_lower(lines.p[i]));
            hpack_encode(&s->out, buf_str(&name),
                         str_trim(str_sub(lines, (size_t)colon + 1, (size_t)e)), false, &b);
            buf_free(&name);
        }
        lines = str_sub(lines, (size_t)e + 2, lines.n);
    }
    bool ok = send_frame(s, FR_HEADERS, END_HEADERS | (bare ? END_STREAM : 0), id, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Answer a request that has come in whole.
 * @param s (Session*)
 * @param id (u32)
 * @return (bool)
 */
static bool answer_stream(Session* s, u32 id) {
    Stream* t   = stream_of(s, id);
    Exchange x  = {.tls = true, .h2 = true};
    Headers all = {0};
    bool big;
    if (!t)
        return true;
    x.body  = t->body;
    t->body = (Buf){0};
    if (!hpack_decode(&s->in, buf_str(&t->block), &all, &big))
        return false;
    for (size_t i = 0; i < all.n; i++) {
        Str name = all.p[i].name, value = all.p[i].value;
        if (str_eq(name, S(":method")))
            snprintf(x.method, sizeof x.method, STR_FMT, STR_ARG(value));
        else if (str_eq(name, S(":authority")))
            snprintf(x.host, sizeof x.host, STR_FMT, STR_ARG(value));
        else if (str_eq(name, S(":path")))
            exchange_target(&x, value);
        else if (name.n && name.p[0] != ':')
            headers_add(&x.in, name, value);
    }
    exchange_answer(&x);
    host_sleep(x.delay);
    bool bare = !strcmp(x.method, "HEAD") || (!x.out.n && !x.hang && x.cut < 0);
    bool ok   = send_head(s, id, &x, bare) && (bare || send_body(s, id, &x));
    if (!x.hang)
        end_stream(s, id);
    headers_free(&all);
    exchange_free(&x);
    return ok;
}

/**
 * Take the settings of the client.
 * @param s (Session*)
 * @param d (Str)
 * @return (bool)
 */
static bool on_settings(Session* s, Str d) {
    for (size_t i = 0; i + 6 <= d.n; i += 6)
        if (d.p[i] == 0 && d.p[i + 1] == 4)
            s->first_window = number(d.p + i + 2);
    return send_frame(s, FR_SETTINGS, 1, 0, S(""));
}

/**
 * Note the headers or the body that a frame brings for a stream.
 * @param s (Session*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32) of the stream
 * @param d (Str)
 * @return (bool) false when the answer could not be sent
 */
static bool take_request(Session* s, int type, int flags, u32 id, Str d) {
    if (type != FR_DATA && !stream_of(s, id))
        vec_push(&s->streams, (Stream){.id = id, .window = s->first_window});
    Stream* t = stream_of(s, id);
    if (!t)
        return true;
    if (type != FR_DATA) {
        const size_t skip = type == FR_HEADERS && flags & 0x20 ? 5 : 0;
        buf_puts(&t->block, str_sub(d, MIN(skip, d.n), d.n));
        return true;
    }
    buf_puts(&t->body, d);
    const char w[4] = {(char)(d.n >> 24), (char)(d.n >> 16), (char)(d.n >> 8), (char)d.n};
    return !d.n || (send_frame(s, FR_WINDOW, 0, 0, str_n(w, 4)) &&
                    send_frame(s, FR_WINDOW, 0, id, str_n(w, 4)));
}

/**
 * Do what a frame says.
 * @param s (Session*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32) of the stream, 0 for the connection
 * @param d (Str)
 * @return (bool) false when an answer could not be sent
 */
static bool heed_frame(Session* s, int type, int flags, u32 id, Str d) {
    Stream* t = stream_of(s, id);
    switch (type) {
    case FR_HEADERS:
    case FR_CONT:
    case FR_DATA:
        return take_request(s, type, flags, id, d);
    case FR_SETTINGS:
        return flags & 1 || on_settings(s, d);
    case FR_PING:
        return flags & 1 || send_frame(s, FR_PING, 1, 0, d);
    case FR_WINDOW:
        if (d.n == 4 && (t || !id))
            *(t ? &t->window : &s->window) += number(d.p);
        return true;
    case FR_RST:
        end_stream(s, id);
        return true;
    default:
        return true;
    }
}

/**
 * Read a frame and do what it says.
 * @param s (Session*)
 * @param ended (bool*) set when a request is complete
 * @param id (u32*) of the stream
 * @return (bool) false at the end of the connection
 */
static bool take_frame(Session* s, bool* ended, u32* id) {
    char head[9];
    if (!line_exact(s->line, head, 9))
        return false;
    size_t n = (size_t)(u8)head[0] << 16 | (size_t)(u8)head[1] << 8 | (u8)head[2];
    int type = head[3], flags = head[4];
    char* d = xmalloc(n + 1);
    *id     = number(head + 5);
    bool ok = line_exact(s->line, d, n);
    if (ok && type != FR_GOAWAY)
        ok = heed_frame(s, type, flags, *id, str_n(d, n));
    *ended = (type == FR_HEADERS || type == FR_DATA) && flags & END_STREAM;
    free(d);
    return ok && type != FR_GOAWAY;
}

/**
 * Serve one connection.
 * @param l (Line*)
 * @return (void)
 */
void serve_h2(Line* l) {
    Session s = {.line = l, .window = 65535, .first_window = 65535};
    char hello[24];
    hpack_decoder_init(&s.in, 4096);
    hpack_encoder_init(&s.out);
    bool ok = line_exact(l, hello, 24) && !memcmp(hello, "PRI * HTTP/2.0", 14) &&
              send_frame(&s, FR_SETTINGS, 0, 0, S(""));
    while (ok) {
        bool ended = false;
        u32 id     = 0;
        ok         = take_frame(&s, &ended, &id);
        if (ended)
            vec_push(&s.due, id);
        while (ok && s.due.n) {
            id = s.due.p[0];
            vec_remove(&s.due, 0);
            ok = answer_stream(&s, id);
        }
    }
    while (s.streams.n)
        end_stream(&s, s.streams.p[0].id);
    vec_free(&s.streams);
    vec_free(&s.due);
    hp_table_free(&s.in.t);
    hp_table_free(&s.out.t);
}
