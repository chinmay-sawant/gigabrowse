#include "apart.h"
#include "http_server.h"

enum { DATA, HEADERS, PRIORITY, RST, SETTINGS, PUSH, PING, GOAWAY, WINDOW, CONT };

typedef struct Str2 {
    u32 id;
    bool open;
    size_t body;
    i64 win;
    char path[256], method[16];
    Buf hb;
} Str2;

typedef struct H2Srv {
    Peer* p;
    HpDecoder d;
    HpEncoder e;
    i64 win;
    u32 init_win;
    Str2 s[64];
    int n, pings, rst, held, big_left;
} H2Srv;

static atomic_int g_max_open, g_refused, g_goaway, g_misdirected, g_window_stalls;

/**
 * Close a connection without a farewell, so that the other side gets an error.
 * @param fd (int)
 * @return (void)
 */
static void sock_reset(int fd) {
    struct linger off = {.l_onoff = 1};
    setsockopt(fd, SOL_SOCKET, SO_LINGER, (const void*)&off, sizeof off);
    os_sock_close(fd);
}

/**
 * Send one HTTP/2 frame; false when the peer is gone.
 * @param h (H2Srv*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32)
 * @param p (Str)
 * @return (bool)
 */
static bool frame(H2Srv* h, int type, int flags, u32 id, Str p) {
    u8 b[9] = {(u8)(p.n >> 16), (u8)(p.n >> 8), (u8)p.n,       (u8)type, (u8)flags,
               (u8)(id >> 24),  (u8)(id >> 16), (u8)(id >> 8), (u8)id};
    Buf o   = {0};
    buf_put(&o, b, 9);
    buf_puts(&o, p);
    bool ok = peer_write(h->p, buf_str(&o));
    buf_free(&o);
    return ok;
}

/**
 * Send a HEADERS frame with name and value pairs, ended by NULL.
 * @param h (H2Srv*)
 * @param id (u32)
 * @param flags (int)
 * @param kv (const char* const*)
 * @return (void)
 */
static void headers(H2Srv* h, u32 id, int flags, const char* const* kv) {
    Buf b = {0};
    for (; kv[0]; kv += 2)
        hpack_encode(&h->e, str_c(kv[0]), str_c(kv[1]), false, &b);
    frame(h, HEADERS, flags, id, buf_str(&b));
    buf_free(&b);
}

#define HDRS(h, id, flags, ...) headers(h, id, flags, (const char* const[]){__VA_ARGS__, NULL})

/**
 * Read a frame head and its payload into p; false at the end of the connection.
 * @param h (H2Srv*)
 * @param head (u8[9])
 * @param p (Buf*)
 * @return (bool)
 */
static bool read_frame(H2Srv* h, u8 head[9], Buf* p) {
    size_t n = 0;
    ssize_t r;
    while (n < 9) {
        if ((r = peer_read(h->p, head + n, 9 - n)) <= 0)
            return false;
        n += (size_t)r;
    }
    size_t len = (size_t)head[0] << 16 | (size_t)head[1] << 8 | head[2];
    p->n       = 0;
    buf_reserve(p, len + 1);
    while (p->n < len) {
        if ((r = peer_read(h->p, p->p + p->n, len - p->n)) <= 0)
            return false;
        p->n += (size_t)r;
    }
    return true;
}

/**
 * Return the open stream with an id, or NULL.
 * @param h (H2Srv*)
 * @param id (u32)
 * @return (Str2*)
 */
static Str2* stream(H2Srv* h, u32 id) {
    for (int i = 0; i < h->n; i++)
        if (h->s[i].id == id)
            return &h->s[i];
    return NULL;
}

/**
 * Forget a stream; the last one takes its place.
 * @param h (H2Srv*)
 * @param s (Str2*)
 * @return (void)
 */
static void drop(H2Srv* h, Str2* s) {
    buf_free(&s->hb);
    *s         = h->s[--h->n];
    h->s[h->n] = (Str2){0};
}

/**
 * Send as much of each /big body as both flow control windows allow.
 * @param h (H2Srv*)
 * @return (bool)
 */
static bool pump_big(H2Srv* h) {
    static char block[16384];
    for (int i = 0; i < h->n; i++) {
        Str2* s = &h->s[i];
        if (strcmp(s->path, "/big") || !s->open)
            continue;
        while (s->body < 8u << 20) {
            size_t n = (size_t)MIN(MIN((i64)sizeof block, s->win), h->win);
            if (!n) {
                atomic_fetch_add(&g_window_stalls, 1);
                break;
            }
            n = MIN(n, (8u << 20) - s->body);
            s->body += n;
            s->win -= (i64)n;
            h->win -= (i64)n;
            if (!frame(h, DATA, s->body == 8u << 20, s->id, str_n(block, n)))
                return false;
        }
        if (s->body == 8u << 20) {
            drop(h, s);
            i--;
        }
    }
    return true;
}

static atomic_bool g_half_seen;

/**
 * Send a DATA frame in two pieces, the second one when the client has seen the first.
 * @param h (H2Srv*)
 * @param id (u32)
 * @return (void)
 */
static void send_halves(H2Srv* h, u32 id) {
    char head[13] = {0, 0, 8, DATA, 1, 0, 0, (char)(id >> 8), (char)id, 'h', 'a', 'l', 'f'};
    HDRS(h, id, 4, ":status", "200");
    peer_write(h->p, str_n(head, sizeof head));
    for (int i = 0; i < 2000 && !atomic_load(&g_half_seen); i++)
        os_sleep(1);
    peer_write(h->p, atomic_load(&g_half_seen) ? S("rest") : S("late"));
}

/**
 * Answer the paths that ask for one frame no client may accept; false for all others.
 * @param h (H2Srv*)
 * @param id (u32)
 * @param path (const char*)
 * @return (bool)
 */
static bool one_bad_frame(H2Srv* h, u32 id, const char* path) {
    if (!strcmp(path, "/badhpack"))
        return frame(h, HEADERS, 5, id, S("\xff\xff\xff\xff\xff\xff")), true;
    if (!strcmp(path, "/push"))
        return frame(h, PUSH, 4, id, S("\0\0\0\2")), true;
    return !strcmp(path, "/zerowin") && (frame(h, WINDOW, 0, id, S("\0\0\0\0")), true);
}

/**
 * Answer a finished request as its path asks; false ends the connection.
 * @param h (H2Srv*)
 * @param s (Str2*)
 * @return (bool)
 */
static bool respond(H2Srv* h, Str2* s) {
    u32 id        = s->id;
    const char* p = s->path;
#define IS(x) (!strcmp(p, x))
    srv_note(h->p->s, str_c(p), &(SReq){.line = (char*)""});
    if (IS("/echo")) {
        char n[32];
        snprintf(n, sizeof n, "%zu", s->body);
        HDRS(h, id, 4, ":status", "200", "x-method", s->method, "x-body", n);
        frame(h, DATA, 1, id, str_c(n));
    } else if (IS("/big")) {
        HDRS(h, id, 4, ":status", "200", "content-length", "8388608");
        s->open = true;
        s->body = 0;
        return pump_big(h);
    } else if (IS("/hold")) {
        h->held++;
        if (h->held < 10)
            return true;
        for (int i = h->n; i-- > 0;)
            if (!strcmp(h->s[i].path, "/hold")) {
                HDRS(h, h->s[i].id, 4, ":status", "200");
                frame(h, DATA, 1, h->s[i].id, S("held"));
                drop(h, &h->s[i]);
            }
        h->held = 0;
        return true;
    } else if (IS("/empty"))
        HDRS(h, id, 5, ":status", "200");
    else if (IS("/trailers")) {
        HDRS(h, id, 4, ":status", "103", "link", "x");
        HDRS(h, id, 4, ":status", "200");
        frame(h, DATA, 0, id, S("body"));
        HDRS(h, id, 5, "x-trailer", "1");
    } else if (IS("/padded")) {
        HDRS(h, id, 4, ":status", "200");
        frame(h, DATA, 8 | 1, id, S("\x05hello\0\0\0\0\0"));
    } else if (IS("/cont")) {
        Buf b = {0};
        hpack_encode(&h->e, S(":status"), S("200"), false, &b);
        hpack_encode(&h->e, S("x-a"), S("continued"), false, &b);
        frame(h, HEADERS, 1, id, str_sub(buf_str(&b), 0, 3));
        for (size_t i = 3; i < b.n; i++)
            frame(h, CONT, i + 1 == b.n ? 4 : 0, id, str_sub(buf_str(&b), i, i + 1));
        buf_free(&b);
    } else if (IS("/refused")) {
        if (atomic_fetch_add(&g_refused, 1) == 0)
            frame(h, RST, 0, id, S("\0\0\0\7"));
        else {
            HDRS(h, id, 4, ":status", "200");
            frame(h, DATA, 1, id, S("second try"));
        }
    } else if (IS("/goaway")) {
        if (atomic_fetch_add(&g_goaway, 1) == 0) {
            frame(h, GOAWAY, 0, 0, S("\0\0\0\0\0\0\0\0"));
            return false;
        }
        HDRS(h, id, 4, ":status", "200");
        frame(h, DATA, 1, id, S("new connection"));
    } else if (IS("/misdirected")) {
        char st[8];
        snprintf(st, sizeof st, "%d", atomic_fetch_add(&g_misdirected, 1) ? 200 : 421);
        HDRS(h, id, 4, ":status", st);
        frame(h, DATA, 1, id, str_c(st));
    } else if (IS("/rst")) {
        HDRS(h, id, 4, ":status", "200");
        frame(h, DATA, 0, id, S("part"));
        frame(h, RST, 0, id, S("\0\0\0\2"));
    } else if (IS("/drop")) {
        HDRS(h, id, 4, ":status", "200");
        frame(h, DATA, 0, id, S("part"));
        return false;
    } else if (IS("/short")) {
        HDRS(h, id, 4, ":status", "200", "content-length", "9");
        frame(h, DATA, 1, id, S("part"));
    } else if (IS("/upper"))
        HDRS(h, id, 5, ":status", "200", "X-Upper", "1");
    else if (IS("/crlf"))
        HDRS(h, id, 5, ":status", "200", "x-a", "1\r\nSet-Cookie: a=b");
    else if (IS("/nostatus"))
        HDRS(h, id, 5, "x-a", "1");
    else if (IS("/te"))
        HDRS(h, id, 5, ":status", "200", "transfer-encoding", "chunked");
    else if (IS("/halves"))
        send_halves(h, id);
    else if (one_bad_frame(h, id, p))
        return true;
    else if (IS("/hugeframe")) {
        static char b[20000];
        frame(h, DATA, 0, id, str_n(b, sizeof b));
        return true;
    } else if (IS("/contflood")) {
        static char b[16000];
        frame(h, HEADERS, 0, id, S("\x88"));
        while (frame(h, CONT, 0, id, str_n(b, sizeof b))) {
        }
        return false;
    } else if (IS("/pingflood")) {
        while (frame(h, PING, 0, 0, S("12345678"))) {
        }
        return false;
    } else if (IS("/overflow")) {
        static char b[16384];
        HDRS(h, id, 4, ":status", "200");
        for (int i = 0; i < 1200; i++)
            if (!frame(h, DATA, 0, id, str_n(b, sizeof b)))
                break;
        return false;
    } else {
        char n[32];
        snprintf(n, sizeof n, "%d", h->p->served);
        HDRS(h, id, 4, ":status", "200", "content-type", "text/plain", "x-conn", n);
        frame(h, DATA, 1, id, str_c(p));
    }
    if ((s = stream(h, id)))
        drop(h, s);
    return true;
}

/**
 * Return the stream number in a frame head.
 * @param f (const u8*)
 * @return (u32)
 */
static u32 frame_stream(const u8* f) {
    return ((u32)f[5] << 24 | (u32)f[6] << 16 | (u32)f[7] << 8 | f[8]) & 0x7fffffff;
}

/**
 * Add a header block fragment to a stream, new or not; decode, check and answer a complete one.
 * @param h (H2Srv*)
 * @param f (const u8*) the frame head
 * @param d (Str) the fragment
 * @return (bool) false when the connection has to end
 */
static bool on_headers(H2Srv* h, const u8* f, Str d) {
    int type = f[3], flags = f[4];
    u32 id  = frame_stream(f);
    Str2* s = stream(h, id);
    bool ok = true;
    if (!s) {
        s  = &h->s[h->n++];
        *s = (Str2){.id = id, .win = h->init_win};
        if (h->n > atomic_load(&g_max_open))
            atomic_store(&g_max_open, h->n);
        s->open = false;
    }
    if (type == HEADERS) {
        SCHECK((flags & 0x20) && d.n > 5 && (d.p[0] & 0x80));
        d = str_sub(d, 5, d.n);
    }
    buf_puts(&s->hb, d);
    if (type == HEADERS && (flags & 1))
        s->body = SIZE_MAX;
    if (flags & 4) {
        Headers hs = {0};
        bool big;
        SCHECK(hpack_decode(&h->d, buf_str(&s->hb), &hs, &big));
        for (size_t i = 0; i < hs.n; i++) {
            if (str_eq(hs.p[i].name, S(":path")))
                snprintf(s->path, sizeof s->path, STR_FMT, STR_ARG(hs.p[i].value));
            if (str_eq(hs.p[i].name, S(":method")))
                snprintf(s->method, sizeof s->method, STR_FMT, STR_ARG(hs.p[i].value));
        }
        SCHECK(hs.n > 6 && hs.p[0].name.p[0] == ':' && hs.p[3].name.p[0] == ':' &&
               hs.p[4].name.p[0] != ':' && !headers_get(&hs, S("host")).p &&
               !headers_get(&hs, S("connection")).p);
        headers_free(&hs);
        if (s->body == SIZE_MAX) {
            s->body = 0;
            ok      = respond(h, s);
        }
    }
    return ok;
}

/**
 * Serve one HTTP/2 connection with small limits, checking the form of its requests.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_h2(Peer* p) {
    H2Srv h = {.p = p, .win = 65535, .init_win = 65535};
    char pre[24];
    u8 f[9];
    Buf b    = {0};
    size_t n = 0;
    ssize_t r;
    bool ok = true;
    static atomic_int conn_no;
    p->served = atomic_fetch_add(&conn_no, 1);
    hpack_decoder_init(&h.d, 4096);
    hpack_encoder_init(&h.e);
    while (n < 24) {
        if ((r = peer_read(p, pre + n, 24 - n)) <= 0)
            return;
        n += (size_t)r;
    }
    ok = !memcmp(pre, "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n", 24) && frame(&h, SETTINGS, 0, 0,
                                                                       S("\0\1\0\0\1\0"
                                                                         "\0\3\0\0\0\24"
                                                                         "\0\4\0\0\x20\0"));
    hp_table_resize(&h.d.t, 4096);
    while (ok && read_frame(&h, f, &b)) {
        int type = f[3], flags = f[4];
        u32 id  = frame_stream(f);
        Str d   = buf_str(&b);
        Str2* s = stream(&h, id);
        if (type == SETTINGS && !(flags & 1)) {
            for (size_t i = 0; i + 6 <= d.n; i += 6)
                if (d.p[i + 1] == 4)
                    h.init_win = (u32)(u8)d.p[i + 2] << 24 | (u32)(u8)d.p[i + 3] << 16 |
                                 (u32)(u8)d.p[i + 4] << 8 | (u8)d.p[i + 5];
            frame(&h, SETTINGS, 1, 0, (Str){0});
        } else if (type == WINDOW) {
            u32 inc =
                (u32)(u8)d.p[0] << 24 | (u32)(u8)d.p[1] << 16 | (u32)(u8)d.p[2] << 8 | (u8)d.p[3];
            if (!id)
                h.win += inc;
            else if (s)
                s->win += inc;
            ok = pump_big(&h);
        } else if (type == HEADERS || type == CONT) {
            ok = on_headers(&h, f, d);
        } else if (type == DATA && s) {
            s->body += d.n;
            if (flags & 1)
                ok = respond(&h, s);
            else if (d.n) {
                u8 w[4] = {0, 0, (u8)(d.n >> 8), (u8)d.n};
                frame(&h, WINDOW, 0, 0, str_n((char*)w, 4));
                frame(&h, WINDOW, 0, id, str_n((char*)w, 4));
            }
        } else if (type == RST && s)
            drop(&h, s);
        else if (type == GOAWAY)
            break;
    }
    while (h.n)
        drop(&h, &h.s[0]);
    hp_table_free(&h.d.t);
    hp_table_free(&h.e.t);
    buf_free(&b);
}

/**
 * Describe a navigation with cookies that bypasses the cache.
 * @param url (Str)
 * @return (NetFetch)
 */
static NetFetch nav(Str url) {
    return (NetFetch){.url   = url,
                      .mode  = MODE_NAVIGATE,
                      .cred  = CRED_INCLUDE,
                      .dest  = S("document"),
                      .cache = CACHE_NO_STORE};
}

#define ERR(r, s)                                                                                  \
    do {                                                                                           \
        if (!str_starts(str_c((r).err), S(s))) {                                                   \
            fprintf(stderr, "%s:%d error is \"%s\"\n", __FILE__, __LINE__, (r).err);               \
            CHECK(!"error " s);                                                                    \
        } else                                                                                     \
            CHECK(true);                                                                           \
    } while (0)
#define OK(r)                                                                                      \
    do {                                                                                           \
        if ((r).err[0]) {                                                                          \
            fprintf(stderr, "%s:%d unexpected error \"%s\"\n", __FILE__, __LINE__, (r).err);       \
            CHECK(!"no error");                                                                    \
        } else                                                                                     \
            CHECK(true);                                                                           \
    } while (0)

#define URL(p) U("https://web-platform.test:%d" p, port)

/**
 * Check that one connection carries 60 requests, more than the peer allows streams at once.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void h2_multiplexing(Srv* s, Net* n) {
    int port   = s->port;
    int c0     = atomic_load(&s->conns);
    Res rs[60] = {0};
    for (int i = 0; i < 60; i++)
        res_start(n, nav(U("https://web-platform.test:%d%s?%d", port, i % 10 ? "/p" : "/q", i)),
                  &rs[i]);
    for (int i = 0; i < 60; i++) {
        CHECK(res_spin(n, &rs[i].done, 10000));
        OK(rs[i]);
        CHECK_STR(buf_str(&rs[i].body), U("%s?%d", i % 10 ? "/p" : "/q", i));
        res_free(&rs[i]);
        rs[i] = (Res){0};
    }
    CHECK(atomic_load(&s->conns) == c0);
    CHECK(atomic_load(&g_max_open) <= 20);
    for (int i = 0; i < 10; i++)
        res_start(n, nav(URL("/hold")), &rs[i]);
    for (int i = 0; i < 10; i++) {
        CHECK(res_spin(n, &rs[i].done, 10000));
        OK(rs[i]);
        CHECK_STR(buf_str(&rs[i].body), S("held"));
        res_free(&rs[i]);
        rs[i] = (Res){0};
    }
}

/**
 * Download through flow control, beside a small response and with a consumer that does not read.
 * @param n (Net*)
 * @param port (int)
 * @return (void)
 */
static void h2_downloads(Net* n, int port) {
    Res rs[3] = {0};
    res_start(n, nav(URL("/big")), &rs[0]);
    res_start(n, nav(URL("/side")), &rs[1]);
    res_start(n, nav(URL("/big")), &rs[2]);
    for (int i = 0; i < 3; i++) {
        CHECK(res_spin(n, &rs[i].done, 15000));
        OK(rs[i]);
        CHECK(rs[i].body.n == (i == 1 ? 5u : 8u << 20));
        res_free(&rs[i]);
        rs[i] = (Res){0};
    }
    CHECK(atomic_load(&g_window_stalls) > 0);
    res_start(n, nav(URL("/big")), &rs[0]);
    res_start(n, nav(URL("/big")), &rs[1]);
    os_sleep(300);
    CHECK(rs[0].r->net && atomic_load(&rs[0].r->queued) <= PAUSE_HIGH + (6 << 20));
    for (int i = 0; i < 2; i++) {
        CHECK(res_spin(n, &rs[i].done, 15000));
        OK(rs[i]);
        CHECK(rs[i].body.n == 8u << 20);
        res_free(&rs[i]);
        rs[i] = (Res){0};
    }
}

/**
 * Check that requests which ask for connections of their own get them beside one that is busy, that
 * others go on sharing.
 * @param s (Srv*)
 * @return (void)
 */
static void h2_apart(Srv* s) {
    enum { MANY = 9 };

    Net* n       = net_new(&(NetConfig){.insecure_test_mode = true});
    int port     = s->port;
    Res rs[MANY] = {0};
    int c0       = atomic_load(&s->conns);
    for (int i = 0; i < MANY; i++) {
        NetFetch f = nav(URL("/big"));
        f.apart    = i > 0;
        res_start(n, f, &rs[i]);
    }
    for (int i = 0; i < MANY; i++) {
        CHECK(res_spin(n, &rs[i].done, 20000));
        OK(rs[i]);
        CHECK(rs[i].body.n == 8u << 20);
        res_free(&rs[i]);
    }
    int made = atomic_load(&s->conns) - c0;
    CHECK(made >= 4 && made <= MANY);
    Res r = get(n, nav(URL("/x")));
    OK(r);
    CHECK(atomic_load(&s->conns) == c0 + made);
    res_free(&r);
    net_free(n);
}

/**
 * Upload 1 MiB through an 8 KiB window, then send a HEAD request.
 * @param n (Net*)
 * @param port (int)
 * @return (void)
 */
static void h2_upload(Net* n, int port) {
    Buf up = {0};
    buf_reserve(&up, 1 << 20);
    memset(up.p, 'u', 1 << 20);
    up.n       = 1 << 20;
    NetFetch f = nav(URL("/echo"));
    f.method   = S("POST");
    f.body     = buf_str(&up);
    Res r      = get(n, f);
    OK(r);
    CHECK_STR(buf_str(&r.body), S("1048576"));
    CHECK(r.sent == up.n);
    res_free(&r);
    buf_free(&up);
    f.method = S("HEAD");
    f.body   = (Str){0};
    f.url    = URL("/empty");
    r        = get(n, f);
    OK(r);
    res_free(&r);
}

/**
 * Check the body and the error of every special answer, broken frames included.
 * @param n (Net*)
 * @param port (int)
 * @return (void)
 */
static void h2_special_answers(Net* n, int port) {
    static const struct {
        const char *path, *body, *err;
    } t[] = {{"/empty", "", ""},
             {"/trailers", "body", ""},
             {"/padded", "hello", ""},
             {"/cont", "", ""},
             {"/refused", "second try", ""},
             {"/goaway", "new connection", ""},
             {"/misdirected", "200", ""},
             {"/rst", "part", "http: stream reset"},
             {"/drop", "part", "http: "},
             {"/short", "part", "http: body length"},
             {"/upper", "", "http: malformed response"},
             {"/crlf", "", "http: malformed response"},
             {"/nostatus", "", "http: malformed response"},
             {"/te", "", "http: malformed response"},
             {"/badhpack", "", "http: header compression"},
             {"/push", "", "http: push"},
             {"/hugeframe", "", "http: oversized"},
             {"/contflood", "", "http: response headers too large"},
             {"/pingflood", "", "http: "},
             {"/overflow", NULL, "http: "},
             {"/zerowin", "", "http: flow control"},
             {"/after", "/after", ""}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Res r = get(n, nav(U("https://web-platform.test:%d%s", port, t[i].path)));
        if (t[i].err[0] ? !str_starts(str_c(r.err), str_c(t[i].err)) : r.err[0] != 0) {
            fprintf(stderr, "%s: \"%s\"\n", t[i].path, r.err);
            CHECK(!"h2 case");
        }
        if (t[i].body)
            CHECK_STR(buf_str(&r.body), str_c(t[i].body));
        res_free(&r);
    }
}

/**
 * Check that the beginning of a DATA frame is handed on while the rest is still under way.
 * @param n (Net*)
 * @param port (int)
 * @return (void)
 */
static void h2_partial_frame(Net* n, int port) {
    Res r = {0};
    res_start(n, nav(URL("/halves")), &r);
    for (int i = 0; i < 100 && r.body.n < 4; i++)
        res_spin(n, &r.done, 10);
    CHECK_STR(buf_str(&r.body), S("half"));
    atomic_store(&g_half_seen, true);
    CHECK(res_spin(n, &r.done, 5000));
    OK(r);
    CHECK_STR(buf_str(&r.body), S("halfrest"));
    res_free(&r);
}

/**
 * Check that a connection opened ahead of time is the one that the request uses.
 * @param s (Srv*)
 * @return (void)
 */
static void h2_preconnect(Srv* s) {
    Net* n   = net_new(&(NetConfig){.insecure_test_mode = true});
    int port = s->port, before = atomic_load(&s->conns);
    NetFetch f = nav(URL("/x"));
    net_preconnect(n, &f);
    net_preconnect(n, &f);
    for (int i = 0; i < 2000 && atomic_load(&s->conns) == before; i++)
        os_sleep(1);
    CHECK(atomic_load(&s->conns) == before + 1);
    Res r = get(n, f);
    OK(r);
    res_free(&r);
    CHECK(atomic_load(&s->conns) == before + 1);
    net_free(n);
}

/**
 * Check multiplexing, flow control, uploads, trailers, resets and broken frames.
 * @param s (Srv*)
 * @return (void)
 */
static void test_h2(Srv* s) {
    Net* n   = net_new(&(NetConfig){.insecure_test_mode = true});
    int port = s->port;
    Res r;
    r = get(n, nav(URL("/x")));
    OK(r);
    CHECK_STR(buf_str(&r.body), S("/x"));
    CHECK(r.status == 200);
    res_free(&r);
    h2_multiplexing(s, n);
    h2_downloads(n, port);
    h2_apart(s);
    h2_upload(n, port);
    h2_partial_frame(n, port);
    h2_preconnect(s);
    h2_special_answers(n, port);
    for (int i = 0; i < 40; i++) {
        Res c = {.cancel_at = 1 + i % 2};
        res_start(n, nav(URL("/big")), &c);
        CHECK(res_spin(n, &c.done, 5000));
        res_free(&c);
    }
    r = get(n, nav(URL("/alive")));
    OK(r);
    CHECK_STR(buf_str(&r.body), S("/alive"));
    res_free(&r);
    net_free(n);
}

static atomic_int g_resumed;

/**
 * Serve HTTP/1.1 over TLS, counting resumed sessions.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_tls(Peer* p) {
    if (SSL_session_reused(p->ssl))
        atomic_fetch_add(&g_resumed, 1);
    serve_http(p);
}

static SSL_CTX* g_picky_ctx;
static atomic_int g_hello_resets;
static atomic_bool g_deaf;

/**
 * Refuse a ClientHello of more than one packet, and when g_deaf is set any at all.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_picky(Peer* p) {
    char hello[4096];
    ptrdiff_t n = recv(p->fd, hello, sizeof hello, MSG_PEEK);
    if (n <= 0)
        return;
    if (n > 1200 || atomic_load(&g_deaf)) {
        if (atomic_fetch_add(&g_hello_resets, 1) % 2)
            return;
        sock_reset(p->fd);
        p->fd = -1;
        return;
    }
    p->ssl = SSL_new(g_picky_ctx);
    SSL_set_fd(p->ssl, p->fd);
    if (SSL_accept(p->ssl) == 1)
        serve_http(p);
}

/**
 * Check that a refused large ClientHello is retried smaller, and learnt for the host.
 * @param self (const Cert*)
 * @return (void)
 */
static void test_picky(const Cert* self) {
    g_picky_ctx = srv_ctx(self, "http/1.1");
    Srv s;
    srv_start(&s, serve_picky, NULL);
    for (int i = 0; i < 2; i++) {
        Net* n    = net_new(&(NetConfig){.insecure_test_mode = true});
        Res rs[8] = {0};
        for (int k = 0; k < 8; k++)
            res_start(n, nav(U("https://web-platform.test:%d/resp?body=ok&%d", s.port, k)), &rs[k]);
        for (int k = 0; k < 8; k++) {
            CHECK(res_spin(n, &rs[k].done, 5000));
            OK(rs[k]);
            CHECK_STR(buf_str(&rs[k].body), S("ok"));
            res_free(&rs[k]);
        }
        CHECK(atomic_load(&g_hello_resets) == i + 1);
        net_free(n);
    }
    atomic_store(&g_deaf, true);
    Net* n     = net_new(&(NetConfig){.insecure_test_mode = true});
    int before = atomic_load(&s.conns);
    Res r      = get(n, nav(U("https://web-platform.test:%d/", s.port)));
    ERR(r, "tls: connection closed during the handshake");
    res_free(&r);
    CHECK(atomic_load(&s.conns) == before + 2);
    net_free(n);
    srv_stop(&s);
    SSL_CTX_free(g_picky_ctx);
}

/**
 * Check that a host insists on https until its site is forgotten, and that no file names it then.
 * @param n (Net*)
 * @param srv (Srv*) of a host that does
 * @param dir (const char*) the profile
 * @return (void)
 */
static void forgotten(Net* n, Srv* srv, const char* dir) {
    for (int i = 0; i < 2; i++) {
        net_forget_site(n, i ? S("web-platform.test") : S("platform.test"));
        Res r = get(n, nav(U("http://www.web-platform.test:%d/resp?body=y", srv->port)));
        CHECK(!r.err[0] == !i);
        res_free(&r);
    }
    char list[1024];
    snprintf(list, sizeof list, "%s/hsts", dir);
    Buf left = {0};
    CHECK(file_read(list, &left) && !left.n);
    buf_free(&left);
}

/**
 * Check trust, expiry, host names, session resumption and HSTS.
 * @return (void)
 */
static void test_tls(void) {
    Cert ca    = make_cert("Test CA", NULL, NULL, -1000, 100000),
         good  = make_cert("x", "DNS:localhost,DNS:*.w.localhost,IP:127.0.0.1", &ca, -1000, 100000),
         old   = make_cert("localhost", "DNS:localhost", &ca, -100000, -1000),
         other = make_cert("localhost", "DNS:other.localhost", &ca, -1000, 100000),
         self  = make_cert("localhost", NULL, NULL, -1000, 100000);
    char path[300];
    snprintf(path, sizeof path, "%s/ca.pem", temp_dir());
    FILE* fp = fopen(path, "w");
    PEM_write_X509(fp, ca.x);
    fclose(fp);
    const Cert* certs[] = {&good, &old, &other, &self};
    Srv s[4];
    Res r;
    for (int i = 0; i < 4; i++)
        srv_start(&s[i], serve_tls, srv_ctx(certs[i], "http/1.1"));
    Net* n = net_new(&(NetConfig){0});
    r      = get(n, nav(U("https://localhost:%d/resp?body=x", s[0].port)));
    ERR(r, "tls: certificate not trusted");
    CHECK(!r.got);
    res_free(&r);
    net_free(n);
    setenv("SSL_CERT_FILE", path, 1);
    n = net_new(&(NetConfig){0});
    NetCert cert;
    CHECK(!net_certificate(n, S("localhost"), &cert));
    r = get(n, nav(U("https://localhost:%d/resp?body=x", s[0].port)));
    OK(r);
    res_free(&r);
    CHECK(net_certificate(n, S("localhost"), &cert) && cert.until > wall_ms());
    CHECK_STR(str_c(cert.issuer), S("Test CA"));
    r = get(n, nav(U("https://127.0.0.1:%d/resp?body=x", s[0].port)));
    OK(r);
    res_free(&r);
    r = get(n, nav(U("https://a.w.localhost:%d/resp?body=x", s[0].port)));
    OK(r);
    res_free(&r);
    r = get(n, nav(U("https://a.b.w.localhost:%d/resp?body=x", s[0].port)));
    ERR(r, "tls: certificate not trusted");
    res_free(&r);
    r = get(n, nav(U("https://localhost:%d/", s[1].port)));
    ERR(r, "tls: certificate not trusted: certificate has expired");
    res_free(&r);
    r = get(n, nav(U("https://localhost:%d/", s[2].port)));
    ERR(r, "tls: certificate not trusted: hostname mismatch");
    res_free(&r);
    r = get(n, nav(U("https://localhost:%d/", s[3].port)));
    ERR(r, "tls: certificate not trusted");
    res_free(&r);
    for (int i = 0; i < 3; i++) {
        r = get(n, nav(U("https://localhost:%d/resp?body=x&h=Connection:close", s[0].port)));
        OK(r);
        res_free(&r);
    }
    CHECK(atomic_load(&g_resumed) >= 1);
    net_free(n);
    unsetenv("SSL_CERT_FILE");
    char* dir = str_dupz(str_c(temp_dir()));
    n         = net_new(&(NetConfig){.insecure_test_mode = true, .profile_dir = dir});
    r         = get(n, nav(U("https://www.web-platform.test:%d/"
                                     "resp?h=Strict-Transport-Security:max-age%%3D1000;includeSubDomains&body=x",
                             s[0].port)));
    OK(r);
    res_free(&r);
    r = get(n, nav(U("http://a.www.web-platform.test:%d/resp?body=y", s[0].port)));
    OK(r);
    CHECK_STR(str_sub(buf_str(&r.url), 0, 6), S("https:"));
    res_free(&r);
    r = get(n, nav(U("http://web-platform.test:%d/resp?body=y", s[0].port)));
    CHECK(r.err[0]);
    res_free(&r);
    net_free(n);
    n = net_new(&(NetConfig){.insecure_test_mode = true, .profile_dir = dir});
    r = get(n, nav(U("http://www.web-platform.test:%d/resp?body=y&id=hs", s[0].port)));
    OK(r);
    CHECK_STR(srv_last(&s[0], "hs", "Sec-Fetch-Mode"), S("navigate"));
    CHECK_STR(srv_last(&s[0], "hs", "Accept-Encoding"), S("gzip, deflate, br, zstd"));
    res_free(&r);
    forgotten(n, &s[0], dir);
    NetFetch f =
        nav(U("https://localhost:%d/resp?status=302&h=Location:http%%3A//web-platform.test:1/",
              s[0].port));
    f.referrer = S("https://localhost/x");
    r          = get(n, f);
    CHECK(r.err[0]);
    res_free(&r);
    net_free(n);
    for (int i = 0; i < 4; i++) {
        srv_stop(&s[i]);
        SSL_CTX_free(s[i].ctx);
    }
    os_remove(path);
    *strrchr(path, '/') = 0;
    os_remove_dir(path);
    static const char* const files[] = {"hsts", "cookies"};
    for (size_t i = 0; i < ARRAY_LEN(files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, files[i]);
        os_remove(path);
    }
    CHECK(scratch_free(dir));
    free(dir);
    Srv h2;
    srv_start(&h2, serve_h2, srv_ctx(&self, "h2"));
    test_h2(&h2);
    srv_stop(&h2);
    SSL_CTX_free(h2.ctx);
    test_picky(&self);
    cert_free(&ca);
    cert_free(&good);
    cert_free(&old);
    cert_free(&other);
    cert_free(&self);
}

/**
 * Test TLS and HTTP/2 against local servers.
 * @return (int)
 */
int main(void) {
    apart_begin();
    test_tls();
    TEST_DONE();
}
