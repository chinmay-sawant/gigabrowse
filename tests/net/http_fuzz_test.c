#include "apart.h"
#include "http_server.h"
#include <openssl/evp.h>

/**
 * Return the next pseudo-random number of the state s (xorshift).
 * @param s (u32*)
 * @return (u32)
 */
static u32 rnd(u32* s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static atomic_uint g_seed;

/**
 * Return a new nonzero seed for a server connection; safe on any thread.
 * @return (u32)
 */
static u32 seed_next(void) {
    u32 v = atomic_fetch_add(&g_seed, 1) * 2654435761u;
    return v ? v : 1;
}

/**
 * Change, cut off or append bytes at up to three random places.
 * @param b (Buf*)
 * @param s (u32*)
 * @return (void)
 */
static void damage(Buf* b, u32* s) {
    if (!b->n)
        return;
    for (u32 k = rnd(s) % 4; k--;)
        switch (rnd(s) % 4) {
        case 0:
            b->p[rnd(s) % b->n] = (char)rnd(s);
            break;
        case 1:
            b->p[rnd(s) % b->n] ^= (char)(1 << rnd(s) % 8);
            break;
        case 2:
            b->n -= rnd(s) % MIN(b->n, 8);
            break;
        default:
            buf_putc(b, (char)rnd(s));
            break;
        }
}

/**
 * Write d in two pieces, sometimes with a pause between; false when the peer is gone.
 * @param p (Peer*)
 * @param d (Str)
 * @param s (u32*)
 * @return (bool)
 */
static bool send_split(Peer* p, Str d, u32* s) {
    size_t cut = d.n ? rnd(s) % d.n : 0;
    if (!peer_write(p, str_sub(d, 0, cut)))
        return false;
    if (rnd(s) % 4 == 0)
        os_sleep(rnd(s) % 500 / 1000.);
    return peer_write(p, str_sub(d, cut, d.n));
}

/**
 * Answer up to six HTTP/1.1 requests with damaged answers.
 * @param p (Peer*)
 * @return (void)
 */
static void fuzz_h1(Peer* p) {
    static const char* const answers[] = {
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nCache-Control: max-age=60\r\nVary: x\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTrailer: "
        "a\r\n\r\n3;x=\"y\"\r\nabc\r\n0a\r\n0123456789\r\n0\r\na: b\r\n\r\n",
        "HTTP/1.1 103 Hint\r\nLink: x\r\n\r\nHTTP/1.1 200\r\nContent-Encoding: "
        "gzip\r\n\r\n\x1f\x8b\x08",
        "HTTP/1.1 302 Found\r\nLocation: /again?x\r\nSet-Cookie: a=b; Path=/; "
        "Max-Age=5\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 206 Partial\r\nContent-Range: bytes 0-4/10\r\nContent-Length: 5\r\nETag: "
        "\"q\"\r\n\r\nhello",
        "HTTP/1.1 304 Not Modified\r\nETag: \"q\"\r\n\r\n",
        "HTTP/1.1 200 OK\r\nStrict-Transport-Security: max-age=1; "
        "includeSubDomains\r\nContent-Type: text/html;charset=x\r\nAccess-Control-Allow-Origin: "
        "*\r\nConnection: close\r\n\r\n<p>",
    };
    Buf carry = {0}, b = {0};
    SReq r;
    u32 s       = seed_next();
    p->patience = 30;
    for (int left = 1 + (int)(rnd(&s) % 6); left-- && peer_request(p, &r, &carry);) {
        sreq_free(&r);
        b.n = 0;
        buf_puts(&b, str_c(answers[rnd(&s) % ARRAY_LEN(answers)]));
        damage(&b, &s);
        if (!send_split(p, buf_str(&b), &s))
            break;
    }
    buf_free(&b);
    buf_free(&carry);
}

/**
 * Append an HTTP/2 frame.
 * @param o (Buf*)
 * @param type (int)
 * @param flags (int)
 * @param id (u32)
 * @param d (Str)
 * @return (void)
 */
static void put_frame(Buf* o, int type, int flags, u32 id, Str d) {
    u8 h[9] = {(u8)(d.n >> 16), (u8)(d.n >> 8), (u8)d.n,       (u8)type, (u8)flags,
               (u8)(id >> 24),  (u8)(id >> 16), (u8)(id >> 8), (u8)id};
    buf_put(o, h, 9);
    buf_puts(o, d);
}

/**
 * Send random HTTP/2 frames, mostly on streams that a client may have opened.
 * @param p (Peer*)
 * @return (void)
 */
static void fuzz_h2(Peer* p) {
    char in[16384];
    Buf b = {0}, d = {0};
    HpEncoder enc;
    u32 s = seed_next();
    hpack_encoder_init(&enc);
    put_frame(&b, 4, 0, 0, (Str){0});
    peer_write(p, buf_str(&b));
    if (peer_read(p, in, sizeof in) <= 0)
        goto out;
    for (int k = 0; k < 60; k++) {
        u32 id   = rnd(&s) % 8 ? 2 * (rnd(&s) % 6) + 1 : rnd(&s) % 20;
        int type = (int)(rnd(&s) % 11), flags = (int)(rnd(&s) & 0x2d);
        b.n = d.n = 0;
        if (rnd(&s) % 2)
            type = rnd(&s) % 2;
        if (type == 1 || type == 9) {
            hpack_encode(&enc, S(":status"), rnd(&s) % 8 ? S("200") : S("20x"), false, &d);
            for (u32 i = rnd(&s) % 4; i--;) {
                char v[16];
                snprintf(v, sizeof v, "%u", rnd(&s) % 99);
                hpack_encode(&enc, rnd(&s) % 6 ? S("x-a") : S("content-length"), str_c(v), false,
                             &d);
            }
            if (rnd(&s) % 4)
                flags = 4 | (flags & 1);
        } else if (type == 4) {
            u8 e[6] = {0, (u8)(rnd(&s) % 8), 0, (u8)rnd(&s), (u8)rnd(&s), (u8)rnd(&s)};
            buf_put(&d, e, 6);
            id = rnd(&s) % 9 ? 0 : id;
            flags &= rnd(&s) % 2;
            if (flags)
                d.n = 0;
        } else
            for (u32 i = type == 8 || type == 3   ? 4
                         : type == 6 || type == 7 ? 8
                         : type == 2              ? 5
                                                  : rnd(&s) % 300;
                 i--;)
                buf_putc(&d, (char)rnd(&s));
        if (type == 6 || type == 7)
            id = rnd(&s) % 9 ? 0 : id;
        if (rnd(&s) % 6 == 0)
            damage(&d, &s);
        put_frame(&b, type, flags, id, buf_str(&d));
        if (rnd(&s) % 40 == 0)
            damage(&b, &s);
        if (!send_split(p, buf_str(&b), &s))
            break;
    }
out:
    hp_table_free(&enc.t);
    buf_free(&b);
    buf_free(&d);
}

/**
 * Accept a WebSocket and send random frames, some of them damaged.
 * @param p (Peer*)
 * @return (void)
 */
static void fuzz_ws(Peer* p) {
    Buf carry = {0}, b = {0};
    SReq r;
    char acc[64];
    u8 md[64];
    unsigned mn;
    u32 s = seed_next();
    if (!peer_request(p, &r, &carry))
        return;
    buf_puts(&b, headers_get(&r.h.h, S("Sec-WebSocket-Key")));
    buf_puts(&b, S("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    EVP_Digest(b.p, b.n, md, &mn, EVP_sha1(), NULL);
    EVP_EncodeBlock((u8*)acc, md, (int)mn);
    sreq_free(&r);
    b.n = 0;
    buf_printf(&b,
               "HTTP/1.1 101 x\r\nUpgrade: websocket\r\nConnection: "
               "Upgrade\r\nSec-WebSocket-Accept: %s\r\n%s\r\n",
               acc, rnd(&s) % 2 ? "Sec-WebSocket-Extensions: permessage-deflate\r\n" : "");
    if (rnd(&s) % 10 == 0)
        damage(&b, &s);
    bool ok = peer_write(p, buf_str(&b));
    for (int k = 0; ok && k < 40; k++) {
        static const int ops[] = {0x81, 0x82, 0x01, 0x00, 0x80, 0x89, 0x8a, 0xc1, 0x41, 0x88};
        u32 n                  = rnd(&s) % 9 ? rnd(&s) % 126 : 126;
        int op                 = ops[rnd(&s) % (rnd(&s) % 4 ? 9 : 10)];
        b.n                    = 0;
        buf_putc(&b, (char)op);
        buf_putc(&b, (char)n);
        if (n == 126) {
            n = rnd(&s) % 3000;
            buf_putc(&b, (char)(n >> 8));
            buf_putc(&b, (char)n);
        }
        while (n--)
            buf_putc(&b, (char)(rnd(&s) % 8 ? 'a' + rnd(&s) % 9 : rnd(&s)));
        if (rnd(&s) % 20 == 0)
            damage(&b, &s);
        ok = send_split(p, buf_str(&b), &s);
    }
    buf_free(&b);
    buf_free(&carry);
}

typedef struct Sock {
    WsConn* w;
    bool over;
    int errors;
} Sock;

/**
 * Check that the socket is not closed yet (WsCallbacks).
 * @param ud (void*)
 * @param a (Str)
 * @param b (Str)
 * @return (void)
 */
static void ws_open(void* ud, Str a, Str b) {
    CHECK(!((Sock*)ud)->over);
    UNUSED(a);
    UNUSED(b);
}

/**
 * Check that the socket is not closed yet and that text is valid UTF-8 (WsCallbacks).
 * @param ud (void*)
 * @param d (Str)
 * @param bin (bool)
 * @return (void)
 */
static void ws_msg(void* ud, Str d, bool bin) {
    CHECK(!((Sock*)ud)->over);
    CHECK(bin || utf8_valid(d));
}

/**
 * Check that a close comes once, with a valid code and reason (WsCallbacks).
 * @param ud (void*)
 * @param code (int)
 * @param why (Str)
 * @param clean (bool)
 * @return (void)
 */
static void ws_over(void* ud, int code, Str why, bool clean) {
    Sock* s = ud;
    CHECK(!s->over);
    CHECK(code >= 1000 && code < 5000);
    CHECK(utf8_valid(why));
    UNUSED(clean);
    s->over = true;
}

/**
 * Check that an error is reported at most once (WsCallbacks).
 * @param ud (void*)
 * @return (void)
 */
static void ws_err(void* ud) { CHECK(!((Sock*)ud)->errors++); }

/**
 * Fetch from hostile servers and cancel at random; arguments are rounds and seed.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    apart_begin();
    int rounds = argc > 1 ? atoi(argv[1]) : 40;
    u32 s      = argc > 2 ? (u32)atoi(argv[2]) | 1 : 77;
    atomic_store(&g_seed, s);
    Cert self = make_cert("Test", NULL, NULL, -1000, 100000);
    Srv h1, h2, ws;
    srv_start(&h1, fuzz_h1, NULL);
    srv_start(&h2, fuzz_h2, srv_ctx(&self, "h2"));
    srv_start(&ws, fuzz_ws, NULL);
    char* dir = str_dupz(str_c(temp_dir()));
    Net* n    = net_new(&(NetConfig){.insecure_test_mode = true, .profile_dir = dir});
    for (int i = 0; i < rounds; i++) {
        enum { K = 12 };

        Res r[K]  = {0};
        Sock w[4] = {0};
        for (int k = 0; k < K; k++) {
            bool two       = k % 2;
            NetFetch f     = {.url    = U("%s://web-platform.test:%d/%u", two ? "https" : "http",
                                   two ? h2.port : h1.port, rnd(&s) % 8),
                              .mode   = rnd(&s) % 3 ? MODE_NAVIGATE : MODE_CORS,
                              .cred   = CRED_SAME_ORIGIN,
                              .origin = S("https://web-platform.test"),
                              .dest   = S(""),
                              .cache  = (CacheMode)(rnd(&s) % 4)};
            r[k].cancel_at = rnd(&s) % 5 == 0 ? 1 + (int)(rnd(&s) % 2) : 0;
            res_start(n, f, &r[k]);
        }
        for (int k = 0; k < 4; k++)
            w[k].w = ws_connect(n, U("ws://web-platform.test:%d/", ws.port), NULL, 0,
                                S("http://web-platform.test"),
                                &(WsCallbacks){&w[k], ws_open, ws_msg, ws_over, ws_err});
        for (int k = 0; k < K; k++) {
            if (rnd(&s) % 8 == 0) {
                os_sleep(rnd(&s) % 900 / 1000.);
                if (!r[k].done) {
                    net_cancel(r[k].r);
                    r[k].done = true;
                }
            } else if (!res_spin(n, &r[k].done, 10000)) {
                fprintf(stderr, "round %d: request %d never ended\n", i, k);
                CHECK(!"ends");
                net_cancel(r[k].r);
            } else
                CHECK(true);
        }
        for (int k = 0; k < 4; k++) {
            if (rnd(&s) % 4)
                CHECK(res_spin(n, &w[k].over, 10000));
            ws_free(w[k].w);
        }
        for (int k = 0; k < K; k++)
            res_free(&r[k]);
    }
    Res d = get(n, (NetFetch){.url = S("data:,ok"), .mode = MODE_NAVIGATE});
    CHECK_STR(buf_str(&d.body), S("ok"));
    res_free(&d);
    net_free(n);
    srv_stop(&h1);
    srv_stop(&h2);
    srv_stop(&ws);
    SSL_CTX_free(h2.ctx);
    cert_free(&self);
    CHECK(scratch_free(dir));
    free(dir);
    TEST_DONE();
}
