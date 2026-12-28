#include "apart.h"
#include "http_server.h"
#include <openssl/evp.h>

static atomic_int g_codes[1024];

/**
 * Return the slot for the close code seen on a path.
 * @param path (const char*)
 * @return (atomic_int*)
 */
static atomic_int* close_code(const char* path) {
    unsigned h = 0;
    while (*path)
        h = h * 31 + (u8)*path++;
    return &g_codes[h % 1024];
}

static atomic_int g_pongs, g_bytes;
static atomic_bool g_flood_stop;

/**
 * Write n bytes; false when the peer is gone.
 * @param p (Peer*)
 * @param b (const void*)
 * @param n (size_t)
 * @return (bool)
 */
static bool send_all(Peer* p, const void* b, size_t n) { return peer_write(p, str_n(b, n)); }

#define SEND(lit) send_all(p, lit, sizeof(lit) - 1)
#define IS(x) (!strcmp(path, x))

typedef struct FrameIn {
    bool fin, rsv1;
    int op;
    Buf d;
} FrameIn;

/**
 * Read exactly n bytes, those in carry first; false at the end.
 * @param p (Peer*)
 * @param carry (Buf*)
 * @param out (void*)
 * @param n (size_t)
 * @return (bool)
 */
static bool read_n(Peer* p, Buf* carry, void* out, size_t n) {
    size_t k = MIN(n, carry->n);
    if (k) {
        memcpy(out, carry->p, k);
        memmove(carry->p, carry->p + k, carry->n - k);
        carry->n -= k;
    }
    while (k < n) {
        ssize_t r = peer_read(p, (char*)out + k, n - k);
        if (r <= 0)
            return false;
        k += (size_t)r;
    }
    return true;
}

/**
 * Read and unmask one client frame; false at the end of the connection.
 * @param p (Peer*)
 * @param carry (Buf*)
 * @param f (FrameIn*)
 * @return (bool)
 */
static bool read_frame(Peer* p, Buf* carry, FrameIn* f) {
    u8 h[2], e[8], m[4];
    u64 n;
    f->d.n = 0;
    if (!read_n(p, carry, h, 2))
        return false;
    f->fin  = h[0] >> 7;
    f->rsv1 = h[0] >> 6 & 1;
    f->op   = h[0] & 15;
    n       = h[1] & 127;
    SCHECK(h[1] & 0x80);
    if (n == 126) {
        if (!read_n(p, carry, e, 2))
            return false;
        n = (u64)e[0] << 8 | e[1];
        SCHECK(n >= 126);
    } else if (n == 127) {
        if (!read_n(p, carry, e, 8))
            return false;
        n = 0;
        for (int i = 0; i < 8; i++)
            n = n << 8 | e[i];
        SCHECK(n >= 65536);
    }
    if (!read_n(p, carry, m, 4))
        return false;
    buf_reserve(&f->d, (size_t)n + 1);
    if (!read_n(p, carry, f->d.p, (size_t)n))
        return false;
    f->d.n = (size_t)n;
    for (size_t i = 0; i < f->d.n; i++)
        f->d.p[i] ^= (char)m[i & 3];
    return true;
}

/**
 * Send an unmasked frame whose first byte is b0.
 * @param p (Peer*)
 * @param b0 (int)
 * @param d (Str)
 * @return (bool)
 */
static bool send_frame(Peer* p, int b0, Str d) {
    Buf o = {0};
    buf_putc(&o, (char)b0);
    if (d.n < 126)
        buf_putc(&o, (char)d.n);
    else if (d.n < 65536) {
        buf_putc(&o, 126);
        buf_putc(&o, (char)(d.n >> 8));
        buf_putc(&o, (char)d.n);
    } else {
        buf_putc(&o, 127);
        for (int i = 0; i < 8; i++)
            buf_putc(&o, (char)((u64)d.n >> (56 - 8 * i)));
    }
    buf_puts(&o, d);
    bool ok = peer_write(p, buf_str(&o));
    buf_free(&o);
    return ok;
}

/**
 * Write the handshake answer that a path asks for into b; the plain ones accept the connection.
 * @param r (SReq*)
 * @param path (const char*)
 * @param b (Buf*)
 * @return (void)
 */
static void handshake_answer(SReq* r, const char* path, Buf* b) {
    char acc[64];
    u8 md[64];
    unsigned mn;
    buf_puts(b, headers_get(&r->h.h, S("Sec-WebSocket-Key")));
    buf_puts(b, S("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    EVP_Digest(b->p, b->n, md, &mn, EVP_sha1(), NULL);
    EVP_EncodeBlock((u8*)acc, md, (int)mn);
    b->n = 0;
    if (IS("/404"))
        buf_puts(b, S("HTTP/1.1 404 No\r\nContent-Length: 0\r\n\r\n"));
    else {
        buf_printf(b,
                   "HTTP/1.1 101 Switching Protocols\r\nUpgrade: WebSocket\r\nConnection: "
                   "keep-alive, Upgrade\r\nSec-WebSocket-Accept: %s\r\n",
                   IS("/badaccept") ? "x" : acc);
        if (IS("/proto"))
            buf_puts(b, S("Sec-WebSocket-Protocol: chat\r\n"));
        if (IS("/badproto"))
            buf_puts(b, S("Sec-WebSocket-Protocol: other\r\n"));
        if (str_starts(r->path, S("/deflate")))
            buf_puts(b, S("Sec-WebSocket-Extensions: permessage-deflate\r\n"));
        if (IS("/badext"))
            buf_puts(b, S("Sec-WebSocket-Extensions: x-foo\r\n"));
        buf_puts(b, S("Set-Cookie: ws=1\r\n\r\n"));
    }
    if (IS("/hello"))
        buf_puts(b, S("\x81\x05hello"));
}

/**
 * Send the frames that a path asks for; false when the connection ends right there.
 * @param p (Peer*)
 * @param path (const char*)
 * @return (bool)
 */
static bool scripted_frames(Peer* p, const char* path) {
    if (IS("/frag"))
        SEND("\x01\x03"
             "Hel\x89\x02zz\x80\x02lo\x82\x00");
    else if (IS("/slowutf8")) {
        const char* s = "\x01\x01\xe2\x00\x02\x98\x83\x80\x00";
        for (int i = 0; i < 9; i++) {
            send_all(p, s + i, 1);
            os_sleep(2);
        }
    } else if (IS("/deflate")) {
        SEND("\xc1\x07\xf2\x48\xcd\xc9\xc9\x07\x00");
        SEND("\xc1\x05\xf2\x00\x11\x00\x00");
        SEND("\x41\x03\xf2\x48\xcd\x80\x04\xc9\xc9\x07\x00");
        SEND("\xc1\x0b\x00\x05\x00\xfa\xff\x48\x65\x6c\x6c\x6f\x00");
        SEND("\xc1\x08\xf3\x48\xcd\xc9\xc9\x07\x00\x00");
        SEND("\xc1\x0d\xf2\x48\x05\x00\x00\x00\xff\xff\xca\xc9\xc9\x07\x00");
        SEND("\x81\x05plain");
    } else if (IS("/deflatebad"))
        SEND("\xc1\x03\xff\xff\xff");
    else if (IS("/masked"))
        SEND("\x81\x81\x00\x00\x00\x00"
             "a");
    else if (IS("/rsv"))
        SEND("\xc1\x01"
             "a");
    else if (IS("/badop"))
        SEND("\x83\x01"
             "a");
    else if (IS("/longping"))
        SEND("\x89\x7e\x00\x7e");
    else if (IS("/badcont"))
        SEND("\x80\x01"
             "a");
    else if (IS("/interleave"))
        SEND("\x01\x01"
             "a\x81\x01"
             "b");
    else if (IS("/badutf8"))
        SEND("\x81\x02\xc3\x28");
    else if (IS("/huge"))
        SEND("\x82\x7f\x7f\xff\xff\xff\xff\xff\xff\xff");
    else if (IS("/close1"))
        SEND("\x88\x01x");
    else if (IS("/closebad"))
        SEND("\x88\x02\x03\xed");
    else if (IS("/close"))
        SEND("\x88\x08\x0f\xa0reason");
    else if (IS("/closeempty"))
        SEND("\x88\x00");
    else if (IS("/drop") || IS("/404"))
        return false;
    else if (IS("/flood")) {
        static char big[65536];
        memset(big, 'f', sizeof big);
        for (int i = 0; i < 1600 && !atomic_load(&g_flood_stop); i++) {
            if (!send_frame(p, 0x82, str_n(big, sizeof big)))
                break;
            atomic_fetch_add(&g_bytes, 65536);
        }
    }
    return true;
}

/**
 * Accept a WebSocket and act as its path says.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_ws(Peer* p) {
    Buf carry = {0}, b = {0};
    SReq r;
    FrameIn f = {0};
    if (!peer_request(p, &r, &carry))
        return;
    srv_note(p->s, r.path, &r);
    char path[64];
    snprintf(path, sizeof path, STR_FMT, STR_ARG(r.path));
    handshake_answer(&r, path, &b);
    peer_write(p, buf_str(&b));
    sreq_free(&r);
    bool open = scripted_frames(p, path);
    while (open && read_frame(p, &carry, &f)) {
        if (f.op == 8) {
            atomic_store(close_code(path), f.d.n >= 2 ? (u8)f.d.p[0] << 8 | (u8)f.d.p[1] : 1005);
            if (!IS("/noreply") && !IS("/close"))
                send_frame(p, 0x88, buf_str(&f.d));
            if (!IS("/noreply"))
                break;
        } else if (f.op == 10)
            atomic_fetch_add(&g_pongs, 1);
        else if (IS("/echo") || IS("/proto") || IS("/deflate2"))
            send_frame(p, 0x80 | f.op, buf_str(&f.d));
    }
    buf_free(&f.d);
    buf_free(&b);
    buf_free(&carry);
}

typedef struct Got {
    int open, error, closed, code;
    bool clean, free_on_open, free_on_msg;
    Buf log, reason, proto, ext;
    int msgs;
    bool over, first;
    WsConn* w;
    size_t total;
} Got;

/**
 * Record the protocol and extensions, and free the socket if asked (WsCallbacks).
 * @param ud (void*)
 * @param p (Str)
 * @param e (Str)
 * @return (void)
 */
static void on_open(void* ud, Str p, Str e) {
    Got* g = ud;
    g->open++;
    g->first = true;
    buf_puts(&g->proto, p);
    buf_puts(&g->ext, e);
    if (g->free_on_open) {
        ws_free(g->w);
        g->w    = NULL;
        g->over = true;
    }
}

/**
 * Log a message, only counting long ones, and free the socket if asked (WsCallbacks).
 * @param ud (void*)
 * @param d (Str)
 * @param bin (bool)
 * @return (void)
 */
static void on_msg(void* ud, Str d, bool bin) {
    Got* g = ud;
    g->msgs++;
    g->first = true;
    g->total += d.n;
    if (d.n < 100) {
        buf_putc(&g->log, bin ? 'b' : 't');
        buf_puts(&g->log, d);
        buf_putc(&g->log, '|');
    }
    if (g->free_on_msg) {
        ws_free(g->w);
        g->w    = NULL;
        g->over = true;
    }
}

/**
 * Record how the socket closed (WsCallbacks).
 * @param ud (void*)
 * @param code (int)
 * @param r (Str)
 * @param clean (bool)
 * @return (void)
 */
static void on_closed(void* ud, int code, Str r, bool clean) {
    Got* g = ud;
    CHECK(!g->over);
    g->closed++;
    g->code  = code;
    g->clean = clean;
    buf_puts(&g->reason, r);
    g->over = true;
}

/**
 * Count an error, which must come before the close (WsCallbacks).
 * @param ud (void*)
 * @return (void)
 */
static void on_error(void* ud) {
    Got* g = ud;
    CHECK(!g->closed);
    g->error++;
}

/**
 * Connect a WebSocket; end it with finish().
 * @param n (Net*)
 * @param url (Str)
 * @param protos (const Str*)
 * @param k (int)
 * @param origin (Str)
 * @return (Got*)
 */
static Got* start(Net* n, Str url, const Str* protos, int k, Str origin) {
    Got* g = xcalloc(1, sizeof *g);
    g->w   = ws_connect(n, url, protos, k, origin,
                        &(WsCallbacks){g, on_open, on_msg, on_closed, on_error});
    return g;
}

/**
 * Free a socket and its records.
 * @param g (Got*)
 * @return (void)
 */
static void finish(Got* g) {
    if (g->w)
        ws_free(g->w);
    buf_free(&g->log);
    buf_free(&g->reason);
    buf_free(&g->proto);
    buf_free(&g->ext);
    free(g);
}

/**
 * Wait up to 5 s for k messages; false when they did not come.
 * @param n (Net*)
 * @param g (Got*)
 * @param k (int)
 * @return (bool)
 */
static bool wait_msgs(Net* n, Got* g, int k) {
    f64 until = now_ms() + 5000;
    while (g->msgs < k && !g->over && now_ms() < until) {
        os_bell_wait(net_fd(n), 50);
        net_poll(n);
    }
    return g->msgs >= k;
}

#define WS(p) U("ws://web-platform.test:%d" p, s->port)
#define RUN(p)                                                                                     \
    do {                                                                                           \
        g = start(n, WS(p), NULL, 0, S("http://web-platform.test"));                               \
        CHECK(res_spin(n, &g->over, 8000));                                                        \
    } while (0)

/**
 * Echo text, binary and empty messages of every length encoding, then close with a code.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void echo_and_sizes(Srv* s, Net* n) {
    Got* g;
    g = start(n, WS("/echo"), NULL, 0, S("http://web-platform.test"));
    ws_send(g->w, S("early"), false);
    CHECK(res_spin(n, &g->first, 5000));
    CHECK(g->open == 1 && !g->proto.n);
    CHECK_STR(srv_last(s, "/echo", "Origin"), S("http://web-platform.test"));
    CHECK_STR(srv_last(s, "/echo", "Sec-WebSocket-Version"), S("13"));
    CHECK_STR(srv_last(s, "/echo", "Host"), U("web-platform.test:%d", s->port));
    ws_send(g->w, S("h\xc3\xa9llo"), false);
    ws_send(g->w, S("\0\xff\x01"), true);
    ws_send(g->w, (Str){0}, false);
    CHECK(wait_msgs(n, g, 3));
    CHECK_STR(buf_str(&g->log), S("th\xc3\xa9llo|b\0\xff\x01|t|"));
    static const size_t sizes[] = {125, 126, 65535, 65536, 5000000};
    Buf big                     = {0};
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
        while (big.n < sizes[i])
            buf_putc(&big, (char)('a' + big.n % 26));
        g->total = 0;
        int m    = g->msgs;
        ws_send(g->w, buf_str(&big), i & 1);
        CHECK(ws_buffered(g->w) <= big.n + 5);
        CHECK(wait_msgs(n, g, m + 1));
        CHECK(g->total == sizes[i]);
    }
    buf_free(&big);
    ws_close(g->w, 3001, S("done"));
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->clean && g->code == 3001 && !g->error && atomic_load(close_code("/echo")) == 3001);
    CHECK_STR(buf_str(&g->reason), S("done"));
    ws_send(g->w, S("late"), false);
    ws_close(g->w, 0, (Str){0});
    net_poll(n);
    finish(g);
}

/**
 * Check that a cookie set by the handshake is stored and sent with the next one.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void handshake_cookies(Srv* s, Net* n) {
    Got* g;
    Url u;
    Buf ck = {0};
    url_parse(S("http://web-platform.test/"), NULL, &u);
    cookies_get(n, &u, true, &ck);
    CHECK_STR(buf_str(&ck), S("ws=1"));
    buf_free(&ck);
    url_free(&u);
    g = start(n, WS("/noreply"), NULL, 0, S("http://web-platform.test"));
    CHECK(res_spin(n, &g->first, 5000));
    CHECK_STR(srv_last(s, "/noreply", "Cookie"), S("ws=1"));
    ws_free(g->w);
    g->w = NULL;
    finish(g);
    Got below = {0};
    below.w   = ws_connect_below(n, WS("/noreply"), NULL, 0, S("http://web-platform.test"),
                                 S("http://other.test"), &(WsCallbacks){0});
    res_spin(n, &below.first, 300);
    CHECK_STR(srv_last(s, "/noreply", "Cookie"), S(""));
    ws_free(below.w);
}

/**
 * Check the choice of a subprotocol, and that a server ignoring ours fails the connection.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void subprotocols(Srv* s, Net* n) {
    Got* g;
    Str protos[] = {S("soap"), S("chat")};
    g            = start(n, WS("/proto"), protos, 2, S("null"));
    CHECK(res_spin(n, &g->first, 5000));
    CHECK_STR(buf_str(&g->proto), S("chat"));
    CHECK_STR(srv_last(s, "/proto", "Sec-WebSocket-Protocol"), S("soap, chat"));
    CHECK_STR(srv_last(s, "/proto", "Origin"), S("null"));
    ws_close(g->w, 0, (Str){0});
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->code == 1005 && g->clean);
    finish(g);
    g = start(n, WS("/echo"), protos, 2, S("null"));
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->error == 1 && !g->open && g->code == 1006);
    finish(g);
}

/**
 * Receive whole, fragmented, slowly sent and compressed messages, and answer a ping.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void server_messages(Srv* s, Net* n) {
    Got* g;
    g = start(n, WS("/hello"), NULL, 0, (Str){0});
    CHECK(wait_msgs(n, g, 1));
    CHECK_STR(buf_str(&g->log), S("thello|"));
    finish(g);
    g = start(n, WS("/frag"), NULL, 0, (Str){0});
    CHECK(wait_msgs(n, g, 2));
    CHECK_STR(buf_str(&g->log), S("tHello|b|"));
    for (int i = 0; i < 100 && !atomic_load(&g_pongs); i++)
        os_sleep(5);
    CHECK(atomic_load(&g_pongs) == 1);
    finish(g);
    g = start(n, WS("/slowutf8"), NULL, 0, (Str){0});
    CHECK(wait_msgs(n, g, 1));
    CHECK_STR(buf_str(&g->log), S("t\xe2\x98\x83|"));
    finish(g);
    g = start(n, WS("/deflate"), NULL, 0, (Str){0});
    CHECK(wait_msgs(n, g, 7));
    CHECK_STR(buf_str(&g->log), S("tHello|tHello|tHello|tHello|tHello|tHello|tplain|"));
    CHECK_STR(buf_str(&g->ext), S("permessage-deflate"));
    finish(g);
}

/**
 * Check that broken handshakes and frames fail, the latter with the right close code.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void broken_servers(Srv* s, Net* n) {
    Got* g;

    static const struct {
        const char* path;
        int sent;
    } bad[] = {{"/404", 0},           {"/badaccept", 0},   {"/badproto", 0},
               {"/badext", 0},        {"/masked", 1002},   {"/rsv", 1002},
               {"/badop", 1002},      {"/longping", 1002}, {"/badcont", 1002},
               {"/interleave", 1002}, {"/badutf8", 1007},  {"/huge", 1009},
               {"/deflatebad", 1007}, {"/close1", 1002},   {"/closebad", 1002}};

    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        atomic_int* seen = close_code(bad[i].path);
        CHECK(!atomic_load(seen));
        g = start(n, U("ws://web-platform.test:%d%s", s->port, bad[i].path), NULL, 0, (Str){0});
        CHECK(res_spin(n, &g->over, 5000));
        if (g->error != 1 || g->code != 1006 || g->clean) {
            fprintf(stderr, "%s: error %d code %d\n", bad[i].path, g->error, g->code);
            CHECK(!"must fail");
        }
        CHECK(g->open == (bad[i].sent != 0));
        for (int k = 0; bad[i].sent && k < 200 && !atomic_load(seen); k++)
            os_sleep(5);
        if (bad[i].sent && atomic_load(seen) != bad[i].sent) {
            fprintf(stderr, "%s: server saw close code %d\n", bad[i].path, atomic_load(seen));
            CHECK(!"wrong close code");
        }
        finish(g);
    }
}

/**
 * Check closing by the server, dropped connections, bad addresses and mixed content.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void closes_and_refusals(Srv* s, Net* n) {
    Got* g;
    RUN("/close");
    CHECK(g->clean && g->code == 4000 && !g->error);
    CHECK_STR(buf_str(&g->reason), S("reason"));
    finish(g);
    RUN("/closeempty");
    CHECK(g->clean && g->code == 1005);
    finish(g);
    RUN("/drop");
    CHECK(!g->clean && g->code == 1006 && !g->error && g->open);
    finish(g);
    static const char* const urls[] = {"ftp://x/", "nonsense", "ws://localhost:25/",
                                       "ws://localhost:1/"};
    for (size_t i = 0; i < ARRAY_LEN(urls); i++) {
        g = start(n, str_c(urls[i]), NULL, 0, (Str){0});
        CHECK(res_spin(n, &g->over, 5000));
        CHECK(g->error == 1 && g->code == 1006);
        finish(g);
    }
    g = start(n, WS("/echo"), NULL, 0, S("https://secure.test"));
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->error);
    finish(g);
    static const char* const around[] = {"https://secure.test", "null https://secure.test"};
    for (size_t i = 0; i < ARRAY_LEN(around); i++) {
        g    = xcalloc(1, sizeof *g);
        g->w = ws_connect_below(
            n, WS("/echo"), NULL, 0, S("null"), str_c(around[i]),
            &(WsCallbacks){.ud = g, .open = on_open, .closed = on_closed, .error = on_error});
        CHECK(res_spin(n, &g->over, 5000));
        CHECK(g->error && !g->open);
        finish(g);
    }
    g = start(n, WS("/echo"), NULL, 0, (Str){0});
    ws_close(g->w, 0, (Str){0});
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->error == 1 && !g->open);
    finish(g);
}

/**
 * Take the first ClientHello and refuse the others (SSL_CTX_set_client_hello_cb).
 * @param s (SSL*)
 * @param alert (int*)
 * @param hellos (void*) atomic_int
 * @return (int)
 */
static int first_only(SSL* s, int* alert, void* hellos) {
    return atomic_fetch_add((atomic_int*)hellos, 1) ? SSL_CLIENT_HELLO_ERROR
                                                    : SSL_CLIENT_HELLO_SUCCESS;
}

/**
 * Check that signing out of a site closes its socket, and signing out of another does not.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void signed_out(Srv* s, Net* n) {
    Got* g = start(n, WS("/echo"), NULL, 0, S("http://web-platform.test"));
    CHECK(res_spin(n, &g->first, 5000) && g->open);
    net_forget_site(n, S("example.org"));
    ws_send(g->w, S("kept"), false);
    CHECK(wait_msgs(n, g, 1) && !g->over);
    net_forget_site(n, S("web-platform.test"));
    CHECK(res_spin(n, &g->over, 5000));
    CHECK(g->code == 1006 && !g->clean);
    finish(g);
}

/**
 * Check that a socket whose connection fails says so while another one to the same server is open.
 * @param n (Net*)
 * @return (void)
 */
static void second_fails(Net* n) {
    atomic_int hellos = 0;
    Cert cert         = make_cert("web-platform.test", NULL, NULL, -3600, 3600);
    SSL_CTX* ctx      = srv_ctx(&cert, NULL);
    SSL_CTX_set_client_hello_cb(ctx, first_only, &hellos);
    Srv s;
    srv_start(&s, serve_ws, ctx);
    Str url = U("wss://web-platform.test:%d/echo", s.port);
    Got* a  = start(n, url, NULL, 0, S("https://web-platform.test"));
    CHECK(res_spin(n, &a->first, 5000) && a->open);
    Got* b = start(n, url, NULL, 0, S("https://web-platform.test"));
    CHECK(res_spin(n, &b->over, 3000));
    CHECK(b->error == 1 && b->code == 1006 && !a->over);
    CHECK(atomic_load(&hellos) == 2);
    finish(a);
    finish(b);
    srv_stop(&s);
    SSL_CTX_free(ctx);
    cert_free(&cert);
}

/**
 * Check that a slow consumer holds the sender back and loses nothing.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void slow_consumer(Srv* s, Net* n) {
    Got* g;
    g = start(n, WS("/flood"), NULL, 0, (Str){0});
    CHECK(res_spin(n, &g->first, 5000));
    os_sleep(400);
    CHECK(atomic_load(&g_bytes) < 60 << 20);
    CHECK(wait_msgs(n, g, 1600));
    CHECK(g->total == (size_t)1600 * 65536);
    finish(g);
}

/**
 * Free sockets inside their callbacks and at any moment of the handshake.
 * @param s (Srv*)
 * @param n (Net*)
 * @return (void)
 */
static void freeing(Srv* s, Net* n) {
    Got* g;
    g               = start(n, WS("/hello"), NULL, 0, (Str){0});
    g->free_on_open = true;
    CHECK(res_spin(n, &g->over, 5000));
    finish(g);
    g              = start(n, WS("/hello"), NULL, 0, (Str){0});
    g->free_on_msg = true;
    CHECK(res_spin(n, &g->over, 5000));
    finish(g);
    for (int i = 0; i < 30; i++) {
        g = start(n, WS("/hello"), NULL, 0, (Str){0});
        os_sleep((i * 50) / 1000.);
        if (i % 2)
            net_poll(n);
        finish(g);
    }
}

/**
 * Test the WebSocket client against a scripted server.
 * @return (int)
 */
int main(void) {
    apart_begin();
    Srv s;
    srv_start(&s, serve_ws, NULL);
    Net* n = net_new(&(NetConfig){.insecure_test_mode = true});
    echo_and_sizes(&s, n);
    handshake_cookies(&s, n);
    subprotocols(&s, n);
    server_messages(&s, n);
    broken_servers(&s, n);
    closes_and_refusals(&s, n);
    signed_out(&s, n);
    second_fails(n);
    slow_consumer(&s, n);
    freeing(&s, n);
    CHECK(utf8_valid(S("a\xc3\xa9\xe2\x98\x83\xf0\x9f\x98\x80")) &&
          !utf8_valid(S("\xed\xa0\x80")) && !utf8_valid(S("\xc0\x80")) &&
          !utf8_valid(S("\xf4\x90\x80\x80")) && !utf8_valid(S("\xe2\x98")) &&
          !utf8_valid(S("\x80")));
    Got* g = start(n, U("ws://web-platform.test:%d/noreply", s.port), NULL, 0, (Str){0});
    CHECK(res_spin(n, &g->first, 5000));
    ws_send(g->w, S("x"), false);
    net_free(n);
    g->w = NULL;
    finish(g);
    atomic_store(&g_flood_stop, true);
    srv_stop(&s);
    SRV_CHECKS();
    TEST_DONE();
}
