typedef struct Ws {
    Rq* q;
    const struct WsRow* row;
    bool deflate, sent_close, got_close;
    int code;
    Str reason;
    Str proto;
    bool offered;
    Str extra;
} Ws;

typedef struct WsRow {
    const char* name;
    void (*hello)(Ws* w), (*run)(Ws* w), (*closing)(Ws* w);
    bool plain;
} WsRow;

enum { WS_CONT, WS_TEXT, WS_BIN, WS_CLOSE = 8, WS_PING, WS_PONG };

/**
 * End the connection with no more bytes.
 * @param w (Ws*)
 * @return (void)
 */
static _Noreturn void ws_drop(Ws* w) {
    w->q->close = true;
    longjmp(w->q->err, 1);
}

/**
 * Send one final frame; drops the connection when that fails.
 * @param w (Ws*)
 * @param op (int)
 * @param rsv1 (bool)
 * @param d (Str)
 * @return (void)
 */
static void ws_frame(Ws* w, int op, bool rsv1, Str d) {
    u8 h[10];
    size_t n = 2;
    h[0]     = (u8)(0x80 | (rsv1 ? 0x40 : 0) | op);
    if (d.n < 126)
        h[1] = (u8)d.n;
    else if (d.n < 65536) {
        h[1] = 126;
        h[2] = (u8)(d.n >> 8);
        h[3] = (u8)d.n;
        n    = 4;
    } else {
        h[1] = 127;
        for (int i = 0; i < 8; i++)
            h[2 + i] = (u8)((u64)d.n >> (56 - 8 * i));
        n = 10;
    }
    bool ok = d.n < 4096 ? wr(w->q, CAT(w->q, str_n((char*)h, n), d))
                         : wr(w->q, str_n((char*)h, n)) && wr(w->q, d);
    if (!ok)
        ws_drop(w);
}

/**
 * Send a message, compressed if that was agreed on.
 * @param w (Ws*)
 * @param op (int)
 * @param d (Str)
 * @return (void)
 */
static void ws_msg(Ws* w, int op, Str d) {
    if (!w->deflate) {
        ws_frame(w, op, false, d);
        return;
    }
    Buf z = {0};
    deflate_raw(d, &z);
    buf_putc(&z, 0);
    ws_frame(w, op, true, take_buf(w->q, &z));
}

#define ws_text(w, s) ws_msg(w, WS_TEXT, s)

/**
 * Send a close frame, once. code 0: without a code.
 * @param w (Ws*)
 * @param code (int)
 * @param reason (Str)
 * @return (void)
 */
static void ws_send_close(Ws* w, int code, Str reason) {
    if (w->sent_close)
        return;
    char c[2]     = {(char)(code >> 8), (char)code};
    w->sent_close = true;
    ws_frame(w, WS_CLOSE, false,
             code ? CAT(w->q, str_n(c, 2), str_sub(reason, 0, MIN(reason.n, 123))) : S(""));
}

/**
 * Return true for well-formed UTF-8.
 * @param s (Str)
 * @return (bool)
 */
static bool ws_utf8(Str s) {
    for (size_t i = 0; i < s.n;) {
        u8 c     = (u8)s.p[i];
        size_t k = c < 0x80                ? 1
                   : c >= 0xC2 && c < 0xE0 ? 2
                   : (c & 0xF0) == 0xE0    ? 3
                   : c >= 0xF0 && c < 0xF5 ? 4
                                           : 0;
        if (!k || i + k > s.n)
            return false;
        for (size_t j = 1; j < k; j++)
            if (((u8)s.p[i + j] & 0xC0) != 0x80)
                return false;
        u8 d = k > 1 ? (u8)s.p[i + 1] : 0;
        if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) ||
            (c == 0xF4 && d > 0x8F))
            return false;
        i += k;
    }
    return true;
}

/**
 * Fail the connection: send a close frame with this code, then drop it.
 * @param w (Ws*)
 * @param code (int)
 * @param why (const char*)
 * @return (void)
 */
static _Noreturn void ws_violation(Ws* w, int code, const char* why) {
    ws_send_close(w, code, str_c(why));
    ws_drop(w);
}

/**
 * Answer a close frame with its own code and reason.
 * @param w (Ws*)
 * @return (void)
 */
static void ws_echo_close(Ws* w) { ws_send_close(w, w->code, w->reason); }

/**
 * Read the next message and return its op, 0 once the peer has closed, by which time its close
 * frame has been answered.
 * @param w (Ws*)
 * @param out (Str*)
 * @return (int)
 */
static int ws_recv(Ws* w, Str* out) {
    Buf* m   = &w->q->scratch;
    Conn* c  = w->q->c;
    int kind = 0;
    bool z   = false;
    Str d;
    *out = ABSENT;
    m->n = 0;
    if (w->got_close)
        return 0;
    for (;;) {
        char h[14];
        int first = conn_byte(c, -1);
        if (first < 0 || !conn_exact(c, h + 1, 1))
            ws_drop(w);
        h[0]     = (char)first;
        int op   = h[0] & 15;
        bool fin = h[0] & 0x80, rsv1 = h[0] & 0x40, ctl = op & 8;
        u64 n           = h[1] & 127;
        const char* bad = NULL;
        size_t ext      = n == 126 ? 2 : n == 127 ? 8 : 0;
        if (!(h[1] & 0x80))
            bad = "unmasked frame";
        else if ((h[0] & 0x30) || (rsv1 && (!w->deflate || ctl || op == WS_CONT)))
            bad = "reserved bits";
        else if (ctl ? (op > WS_PONG || !fin || n > 125)
                     : (op > WS_BIN || (op == WS_CONT) != (kind != 0)))
            bad = "bad opcode or fragment";
        if (bad)
            ws_violation(w, 1002, bad);
        if (!conn_exact(c, h + 2, ext + 4))
            ws_drop(w);
        if (ext) {
            n = 0;
            for (size_t i = 0; i < ext; i++)
                n = n << 8 | (u8)h[2 + i];
        }
        if (n > WPT_MAX_BODY || m->n + n > WPT_MAX_BODY)
            ws_violation(w, 1009, "message too big");
        char small[125], *p = small;
        if (!ctl) {
            buf_reserve(m, n);
            p = m->p + m->n;
        }
        if (!conn_exact(c, p, n))
            ws_drop(w);
        for (size_t i = 0; i < n; i++)
            p[i] ^= h[2 + ext + (i & 3)];
        d = str_n(p, n);
        if (op == WS_PING) {
            ws_frame(w, WS_PONG, false, d);
            continue;
        }
        if (op == WS_PONG)
            continue;
        if (op == WS_CLOSE) {
            w->got_close = true;
            w->code      = n >= 2 ? (u8)d.p[0] << 8 | (u8)d.p[1] : 0;
            w->reason    = n > 2 ? arena_str(&w->q->a, str_sub(d, 2, n)) : S("");
            if (n == 1 || !ws_utf8(w->reason))
                ws_violation(w, 1002, "bad close frame");
            if (!w->sent_close) {
                if (w->row->closing)
                    w->row->closing(w);
                ws_send_close(w, 1000, S(""));
            }
            return 0;
        }
        m->n += n;
        if (op) {
            kind = op;
            z    = rsv1;
        }
        if (fin)
            break;
    }
    if (z) {
        Buf o = {0};
        buf_put(m, "\0\0\xFF\xFF\x01\0\0\xFF\xFF", 9);
        bool ok = inflate_raw(buf_str(m), &o, WPT_MAX_BODY);
        buf_free(m);
        *m = o;
        if (!ok)
            ws_violation(w, 1007, "corrupt compressed message");
    }
    *out = take_buf(w->q, m);
    if (kind == WS_TEXT && !ws_utf8(*out))
        ws_violation(w, 1007, "invalid UTF-8");
    return kind;
}

#define WQ Rq* q = w->q

/**
 * Return the Origin header, empty when there is none.
 * @param w (Ws*)
 * @return (Str)
 */
static Str ws_origin(Ws* w) { return or_(hdrz(w->q, S("Origin")), S("")); }

/**
 * Add a header to the handshake response.
 * @param w (Ws*)
 * @param n (Str)
 * @param v (Str)
 * @return (void)
 */
static void ws_extra(Ws* w, Str n, Str v) {
    w->extra = CAT(w->q, w->extra, n, S(": "), v, S("\r\n"));
}

/**
 * Return true at the end of the connection or for the message "Goodbye".
 * @param k (int)
 * @param m (Str)
 * @return (bool)
 */
static bool ws_goodbye(int k, Str m) { return !k || (k == WS_TEXT && str_eq(m, S("Goodbye"))); }

/**
 * Before the handshake: choose the subprotocol "echo" if the client offers it.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_echo_hello(Ws* w) {
    WQ;
    Str r = or_(HDR("Sec-WebSocket-Protocol"), S("")), p;
    while (r.n) {
        cut(r, S(","), &p, &r);
        if (str_eq(str_trim(p), S("echo")))
            w->proto = S("echo");
    }
}

/**
 * Echo messages up to and including "Goodbye".
 * @param w (Ws*)
 * @return (void)
 */
static void w_echo(Ws* w) {
    Str m;
    for (int k; (k = ws_recv(w, &m));) {
        ws_msg(w, k, m);
        if (ws_goodbye(k, m))
            return;
    }
}

/**
 * Read messages until "Goodbye".
 * @param w (Ws*)
 * @return (void)
 */
static void w_until_goodbye(Ws* w) {
    Str m;
    for (int k; !ws_goodbye(k = ws_recv(w, &m), m);) {
    }
}

/**
 * Write each message's bytes to the socket as they are, until a binary "exit".
 * @param w (Ws*)
 * @return (void)
 */
static void w_echo_raw(Ws* w) {
    WQ;
    Str m;
    for (int k; (k = ws_recv(w, &m));) {
        if (k == WS_BIN && str_eq(m, S("exit")))
            return;
        if (!wr(q, m))
            return;
    }
}

/**
 * Read one message.
 * @param w (Ws*)
 * @return (void)
 */
static void w_one(Ws* w) {
    Str m;
    ws_recv(w, &m);
}

/**
 * Read messages until the client closes.
 * @param w (Ws*)
 * @return (void)
 */
static void w_all(Ws* w) {
    Str m;
    while (ws_recv(w, &m)) {
    }
}

/**
 * Before the handshake: demand Basic authorization as foo:bar.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_auth(Ws* w) {
    WQ;
    if (str_eq(or_(HDR("Authorization"), S("")), S("Basic Zm9vOmJhcg==")))
        return;
    wr(q, S("HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\nWWW-Authenticate: Basic "
            "realm=\"camelot\"\r\n\r\n"));
    ws_drop(w);
}

/**
 * On the client's close: answer it after a second.
 * @param w (Ws*)
 * @return (void)
 */
static void wc_delayed(Ws* w) {
    nap(w->q, 1);
    ws_echo_close(w);
}

/**
 * On the client's close: drop the connection without an answer.
 * @param w (Ws*)
 * @return (void)
 */
static void wc_abort(Ws* w) { ws_drop(w); }

/**
 * Send the Cookie header of the handshake.
 * @param w (Ws*)
 * @return (void)
 */
static void w_cookie(Ws* w) {
    WQ;
    ws_text(w, or_(HDR("Cookie"), S("(none)")));
}

/**
 * Send the query string of the handshake's URL.
 * @param w (Ws*)
 * @return (void)
 */
static void w_query(Ws* w) {
    WQ;
    if (str_find_ch(q->target, '?') < 0)
        ws_violation(w, 1011, "no query");
    ws_text(w, q->query);
}

/**
 * Send "pass" if the first message is an empty text, else "fail".
 * @param w (Ws*)
 * @return (void)
 */
static void w_empty(Ws* w) {
    Str m;
    int k = ws_recv(w, &m);
    ws_text(w, k == WS_TEXT && !m.n ? S("pass") : S("fail"));
}

/**
 * Before the handshake: accept the client although no subprotocol is chosen.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_no_protocol(Ws* w) { w->offered = false; }

/**
 * Before the handshake: choose the subprotocol "foobar", offered or not.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_foobar(Ws* w) { w->proto = S("foobar"); }

/**
 * Before the handshake: wait 2 seconds.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_sleep2(Ws* w) { nap(w->q, 2); }

/**
 * Before the handshake: wait 10 seconds.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_sleep10(Ws* w) { nap(w->q, 10); }

/**
 * Echo text messages until "Goodbye", which is not echoed.
 * @param w (Ws*)
 * @return (void)
 */
static void w_echo_text(Ws* w) {
    Str m;
    while (!ws_goodbye(ws_recv(w, &m), m))
        ws_text(w, m);
}

/**
 * Before the handshake: write something that is no HTTP response.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_invalid(Ws* w) { wr(w->q, S("FOO BAR BAZ\r\n\r\n")); }

/**
 * Send the Origin header of the handshake.
 * @param w (Ws*)
 * @return (void)
 */
static void w_origin(Ws* w) { ws_text(w, ws_origin(w)); }

/**
 * Before the handshake: choose the first subprotocol offered.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_first_protocol(Ws* w) {
    WQ;
    Str a, b, l = or_(HDR("Sec-WebSocket-Protocol"), S(""));
    if (l.n) {
        cut(l, S(","), &a, &b);
        w->proto = a;
    }
}

/**
 * Before the handshake: answer with the whole list of subprotocols, which is wrong.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_all_protocols(Ws* w) {
    WQ;
    w->proto = HDR("Sec-WebSocket-Protocol");
}

/**
 * Send the subprotocol that was chosen.
 * @param w (Ws*)
 * @return (void)
 */
static void w_protocol(Ws* w) { ws_text(w, or_(w->proto, S(""))); }

/**
 * Read one message, but only after 2 seconds.
 * @param w (Ws*)
 * @return (void)
 */
static void w_slow_one(Ws* w) {
    nap(w->q, 2);
    w_one(w);
}

/**
 * Read a message every tenth of a second and answer with its length.
 * @param w (Ws*)
 * @return (void)
 */
static void w_slow_lengths(Ws* w) {
    Str m;
    for (;;) {
        nap(w->q, 0.1);
        if (!ws_recv(w, &m))
            return;
        ws_text(w, num(w->q, (i64)m.n));
    }
}

/**
 * Send the Referer header of the handshake.
 * @param w (Ws*)
 * @return (void)
 */
static void w_referrer(Ws* w) {
    WQ;
    ws_text(w, or_(HDR("Referer"), S("MISSING AS PER FETCH")));
}

/**
 * Close from the server's side as the query asks: abruptly, or with a code and reason.
 * @param w (Ws*)
 * @return (void)
 */
static void w_remote_close(Ws* w) {
    WQ;
    if (or_(ARG("abrupt"), S("")).n) {
        ws_frame(w, WS_PING, false, S("ping"));
        ws_drop(w);
    }
    Str c = ARG("code");
    if (c.n)
        ws_send_close(w, to_int(q, c), or_(ARG("reason"), S("")));
    else
        ws_send_close(w, 0, S(""));
}

/**
 * Send 16 MB and then the seconds that this took.
 * @param w (Ws*)
 * @return (void)
 */
static void w_send_backpressure(Ws* w) {
    WQ;
    ws_msg(w, WS_BIN, S(""));
    f64 t   = now_ms();
    char* b = arena_alloc(&q->a, 1 << 20);
    memset(b, ' ', 1 << 20);
    for (int i = 0; i < 16; i++)
        ws_msg(w, WS_BIN, str_n(b, 1 << 20));
    ws_text(w, arena_printf(&q->a, "%.6f", (now_ms() - t) / 1000));
}

/**
 * Set the cookie ws_test_QUERY with these attributes.
 * @param w (Ws*)
 * @param attrs (const char*)
 * @return (void)
 */
static void ws_test_cookie(Ws* w, const char* attrs) {
    ws_extra(w, S("Set-Cookie"), CAT(w->q, S("ws_test_"), w->q->query, S("=test; "), str_c(attrs)));
}

/**
 * Before the handshake: set a plain cookie.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_cookie(Ws* w) { ws_test_cookie(w, "Path=/"); }

/**
 * Before the handshake: set a Secure cookie.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_cookie_secure(Ws* w) { ws_test_cookie(w, "Secure; Path=/"); }

/**
 * Before the handshake: set an HttpOnly cookie.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_cookie_http(Ws* w) {
    ws_test_cookie(w, "Path=/; HttpOnly");
    ws_extra(w, S("Sec-WebSocket-Origin"), ws_origin(w));
}

/**
 * Before the handshake: set, or with "clear" expire, a cookie of each SameSite kind.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_cookie_samesite(Ws* w) {
    static const char* const c[][2] = {{"samesite-unspecified=", "; Path=/"},
                                       {"samesite-lax=", "; Path=/; SameSite=Lax"},
                                       {"samesite-strict=", "; Path=/; SameSite=Strict"},
                                       {"samesite-none=", "; Path=/; SameSite=None; Secure"}};
    WQ;
    Str v   = or_(ARG("value"), S("1")),
        age = str_find(q->query, S("clear")) >= 0 ? S("; Max-Age=0") : S("");
    for (size_t i = 0; i < 4; i++)
        ws_extra(w, S("Set-Cookie"), CAT(q, str_c(c[i][0]), v, str_c(c[i][1]), age));
}

/**
 * Send the handshake and a close frame in one packet, then wait for the client's close.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_simple(Ws* w) {
    WQ;
    char ack[12];
    wr(q, CAT(q,
              S("HTTP/1.1 101 Switching Protocols:\r\nConnection: Upgrade\r\nUpgrade: "
                "WebSocket\r\nSet-Cookie: ws_test=test\r\nSec-WebSocket-Origin: "),
              ws_origin(w), S("\r\nSec-WebSocket-Accept: "), ws_accept(q, HDR("Sec-WebSocket-Key")),
              S("\r\n\r\n\x88\x06\x03\xE9PASS")));
    conn_exact(q->c, ack, sizeof ack);
    ws_drop(w);
}

/**
 * Before the handshake: send one with a wrong Sec-WebSocket-Accept.
 * @param w (Ws*)
 * @return (void)
 */
static void wh_wrong_key(Ws* w) {
    WQ;
    wr(q, CAT(q,
              S("HTTP/1.1 101 Switching Protocols:\r\nConnection: Upgrade\r\nUpgrade: "
                "WebSocket\r\nSec-WebSocket-Origin: "),
              ws_origin(w), S("\r\nSec-WebSocket-Accept: thisisawrongacceptkey\r\n\r\n")));
}

/**
 * Send "test".
 * @param w (Ws*)
 * @return (void)
 */
static void w_test(Ws* w) { ws_text(w, S("test")); }

/**
 * After the message "echo", act on the stash as the query says and send the outcome as JSON.
 * @param w (Ws*)
 * @return (void)
 */
static void w_stash(Ws* w) {
    WQ;
    Str m, key, act, path, v;
    J* o = j_new(q, J_OBJ, ABSENT);
    int k;
    while ((k = ws_recv(w, &m)) && !(k == WS_TEXT && str_eq(m, S("echo")))) {
    }
    if (!k)
        return;
    key        = NEED("key");
    act        = NEED("action");
    path       = or_(ARG("path"), q->path);
    Str status = S("success");
    v          = key;
    if (str_eq(act, S("put")))
        put_over(q, key, NEED("value"), path);
    else if (str_eq(act, S("purge")))
        v = stash_take_at(q, key, path);
    else if (str_eq(act, S("check-scheme"))) {
        stash_take_at(q, key, path);
        if (q->c->ssl)
            stash_put_at(q, key, S("upgraded"), path);
    } else if (str_eq(act, S("take"))) {
        v      = stash_take_at(q, key, path);
        status = v.p ? S("blocked") : S("allowed");
    } else
        ws_violation(w, 1011, "unknown action");
    j_add(j_add(o, S("status"), j_utf8(q, status)), S("result"), j_utf8(q, v));
    ws_text(w, j_dump(q, o));
}

/**
 * Do one {action, key, value} request on the stash; "get" waits until there is a value.
 * @param w (Ws*)
 * @return (void)
 */
static void w_stash_blocking(Ws* w) {
    WQ;
    Str m, at = S("/stash_responder_blocking"), v;
    if (!ws_recv(w, &m))
        return;
    J *r = j_try(q, m), *val = j_get(r, S("value"));
    Str act = j_text(j_get(r, S("action")), S("")), key = j_text(j_get(r, S("key")), S(""));
    if (!r)
        ws_violation(w, 1011, "bad JSON");
    if (str_eq(act, S("set")) && val) {
        stash_put_at(q, key, j_dump(q, val), at);
        ws_text(w, S("{}"));
    } else if (str_eq(act, S("get"))) {
        while (!(v = stash_take_at(q, key, at)).p)
            if (!nap(q, 0.005))
                ws_drop(w);
        ws_text(w, CAT(q, S("{\"value\": "), v, S("}")));
    } else
        ws_text(w, S("{}"));
}

typedef struct Chan {
    bool there;
    u8 reader;
    u32 writers;
    Str queue;
} Chan;

static const Str ch_path = {"msg_channel", 11};

/**
 * Take a channel out of the stash; hold the stash lock until ch_put.
 * @param q (Rq*)
 * @param id (Str)
 * @return (Chan)
 */
static Chan ch_get(Rq* q, Str id) {
    Chan c = {.queue = S("")};
    Str v  = stash_take_at(q, id, ch_path);
    if (v.n >= 5) {
        c.there  = true;
        c.reader = (u8)v.p[0];
        memcpy(&c.writers, v.p + 1, 4);
        c.queue = str_sub(v, 5, v.n);
    }
    return c;
}

/**
 * Put a channel back into the stash.
 * @param q (Rq*)
 * @param id (Str)
 * @param c (Chan)
 * @return (void)
 */
static void ch_put(Rq* q, Str id, Chan c) {
    char h[5] = {(char)c.reader};
    memcpy(h + 1, &c.writers, 4);
    stash_put_at(q, id, CAT(q, str_n(h, 5), c.queue), ch_path);
}

/**
 * Queue a message in a channel. Those for a deleted channel are lost, as in the original.
 * @param q (Rq*)
 * @param id (Str)
 * @param type (char)
 * @param d (Str)
 * @return (void)
 */
static void ch_push(Rq* q, Str id, char type, Str d) {
    char h[5] = {type};
    u32 n     = (u32)d.n;
    memcpy(h + 1, &n, 4);
    stash_lock(q);
    Chan c = ch_get(q, id);
    if (c.there) {
        c.queue = CAT(q, c.queue, str_n(h, 5), d);
        ch_put(q, id, c);
    }
    stash_unlock(q);
}

/**
 * On the client's close: tell a waiting reader to stop, and answer.
 * @param w (Ws*)
 * @return (void)
 */
static void w_channel_close(Ws* w) {
    WQ;
    if (str_eq(NEED("direction"), S("read")))
        ch_push(q, NEED("uuid"), 'c', S(""));
    ws_echo_close(w);
}

/**
 * Send a channel's messages to its reader until either side closes.
 * @param w (Ws*)
 * @param id (Str)
 * @return (void)
 */
static void ch_read(Ws* w, Str id) {
    WQ;
    Str m;
    for (;;) {
        stash_lock(q);
        Chan c    = ch_get(q, id);
        u32 n     = 0;
        char type = 0;
        Str d     = S("");
        if (c.queue.n >= 5) {
            type = c.queue.p[0];
            memcpy(&n, c.queue.p + 1, 4);
            d       = str_sub(c.queue, 5, 5 + (size_t)n);
            c.queue = str_sub(c.queue, 5 + (size_t)n, c.queue.n);
        }
        if (c.there)
            ch_put(q, id, c);
        stash_unlock(q);
        if (type == 'c')
            return;
        if (type) {
            if (!w->sent_close)
                ws_text(w, d);
            continue;
        }
        if (w->got_close)
            return;
        if (q->c->pos == q->c->n && !(q->c->ssl && SSL_pending(q->c->ssl))) {
            int r = conn_poll(q->c, POLLIN, 0.005);
            if (r < 0)
                ws_drop(w);
            if (!r)
                continue;
        }
        if (ws_recv(w, &m)) {
            J* j = j_try(q, m);
            if (j && j->kid && str_eq(j_text(j->kid, S("")), S("close")))
                ch_push(q, id, 'c', S(""));
        }
    }
}

/**
 * Join a channel as its reader or as a writer, and leave it when the connection ends.
 * @param w (Ws*)
 * @return (void)
 */
static void w_channel(Ws* w) {
    WQ;
    Str id = NEED("uuid"), dir = NEED("direction"), m;
    bool rd = str_eq(dir, S("read")), dup;
    stash_lock(q);
    Chan c  = ch_get(q, id);
    dup     = rd && c.reader;
    c.there = true;
    if (rd)
        c.reader = 1;
    else
        c.writers++;
    if (dup) {
        ch_put(q, id, c);
        stash_unlock(q);
        ws_violation(w, 1011, "the channel already has a reader");
    }
    ch_put(q, id, c);
    stash_unlock(q);
    jmp_buf outer;
    volatile bool lost = false;
    memcpy(outer, q->err, sizeof outer);
    if (setjmp(q->err))
        lost = true;
    if (!lost) {
        if (rd)
            ch_read(w, id);
        else
            while (ws_recv(w, &m)) {
                J* j    = j_parse(q, m);
                Str cmd = j_text(j->kid, S(""));
                if (str_eq(cmd, S("disconnectReader")))
                    ch_push(q, id, 'c', S(""));
                else if (str_eq(cmd, S("message")) && j->kid->next)
                    ch_push(q, id, 'm', j_dump(q, j->kid->next));
                else if (str_eq(cmd, S("delete")))
                    stash_take_at(q, id, ch_path);
            }
    }
    while (q->locks)
        stash_unlock(q);
    memcpy(q->err, outer, sizeof outer);
    stash_lock(q);
    c = ch_get(q, id);
    if (c.there) {
        if (rd)
            c.reader = 0;
        else if (c.writers)
            c.writers--;
        if (c.reader || c.writers || c.queue.n)
            ch_put(q, id, c);
    }
    stash_unlock(q);
    if (lost)
        ws_drop(w);
}

static const WsRow ws_rows[] = {
    {"basic_auth", wh_auth, NULL, NULL, false},
    {"delayed-passive-close", NULL, w_one, wc_delayed, false},
    {"echo_close_data", NULL, w_until_goodbye, NULL, false},
    {"echo_exit", NULL, w_until_goodbye, NULL, false},
    {"echo_raw", NULL, w_echo_raw, NULL, false},
    {"echo", wh_echo_hello, w_echo, ws_echo_close, false},
    {"echo-cookie", NULL, w_cookie, NULL, false},
    {"echo-query_v13", NULL, w_query, NULL, false},
    {"echo-query", NULL, w_query, NULL, false},
    {"empty-message", NULL, w_empty, NULL, false},
    {"handshake_no_extensions", NULL, NULL, NULL, true},
    {"handshake_no_protocol", wh_no_protocol, NULL, NULL, false},
    {"handshake_protocol", wh_foobar, NULL, NULL, false},
    {"handshake_sleep_2", wh_sleep2, NULL, NULL, false},
    {"invalid", wh_invalid, NULL, NULL, false},
    {"msg_channel", NULL, w_channel, w_channel_close, false},
    {"origin", NULL, w_origin, NULL, false},
    {"passive-close-abort", NULL, w_all, wc_abort, false},
    {"protocol_array", wh_first_protocol, w_protocol, NULL, false},
    {"protocol", wh_all_protocols, w_protocol, NULL, false},
    {"receive-backpressure", NULL, w_slow_one, NULL, true},
    {"receive-many-with-backpressure", NULL, w_slow_lengths, NULL, true},
    {"referrer", NULL, w_referrer, NULL, false},
    {"remote-close", NULL, w_remote_close, NULL, false},
    {"send-backpressure", NULL, w_send_backpressure, NULL, true},
    {"set-cookie_http", wh_cookie_http, w_one, NULL, false},
    {"set-cookie", wh_cookie, w_one, NULL, false},
    {"set-cookie-secure", wh_cookie_secure, w_one, NULL, false},
    {"set-cookies-samesite", wh_cookie_samesite, w_one, NULL, false},
    {"simple_handshake", wh_simple, NULL, NULL, false},
    {"sleep_10_v13", wh_sleep10, w_echo_text, NULL, false},
    {"stash_responder_blocking", NULL, w_stash_blocking, NULL, false},
    {"stash_responder", NULL, w_stash, NULL, false},
    {"wrong_accept_key", wh_wrong_key, w_test, NULL, false},
};

/**
 * Return the handler of a path, NULL if there is none.
 * @param path (Str)
 * @return (const WsRow*)
 */
static const WsRow* ws_find(Str path) {
    for (size_t i = 0; i < ARRAY_LEN(ws_rows); i++)
        if (path.n && str_eq(str_sub(path, 1, path.n), str_c(ws_rows[i].name)))
            return &ws_rows[i];
    return NULL;
}

/**
 * Return true if a comma-separated list has this token, in any case.
 * @param list (Str)
 * @param want (Str)
 * @return (bool)
 */
static bool has_token(Str list, Str want) {
    while (list.n) {
        Str t;
        cut(list, S(","), &t, &list);
        if (str_ieq(str_trim(t), want))
            return true;
    }
    return false;
}

/**
 * Answer a WebSocket handshake, run its handler and close the connection properly.
 * @param q (Rq*)
 * @return (void)
 */
static void ws_serve(Rq* q) {
    Str key          = HDR("Sec-WebSocket-Key");
    q->scheme        = q->c->ssl ? S("wss") : S("ws");
    const WsRow* row = ws_find(q->dpath);
    if (!row)
        fail(q, 404, "");
    Ws* w  = arena_new(&q->a, Ws);
    w->q   = q;
    w->row = row;
    if (!is_method(q, "GET") || !str_ieq(or_(HDR("Upgrade"), S("")), S("websocket")) ||
        !has_token(or_(HDR("Connection"), S("")), S("upgrade")) || !key.p ||
        b64_decode(q, key).n != 16)
        fail(q, 400, "not a WebSocket handshake");
    if (!str_eq(or_(HDR("Sec-WebSocket-Version"), S("")), S("13"))) {
        json_error(q, 400, S("unsupported WebSocket version"));
        SETL("Sec-WebSocket-Version", "13");
        return;
    }
    w->offered = HDR("Sec-WebSocket-Protocol").p;
    bool ask   = false;
    for (Str list = or_(HDR("Sec-WebSocket-Extensions"), S("")), e, a, b; list.n;) {
        cut(list, S(","), &e, &list);
        cut(e, S(";"), &a, &b);
        ask |= str_ieq(str_trim(a), S("permessage-deflate"));
    }
    w->deflate = ask && !row->plain;
    q->close   = true;
    if (row->hello)
        row->hello(w);
    if (w->offered && !w->proto.p)
        fail(q, 400, "the handler accepts none of the requested subprotocols");
    if (!wr(q, CAT(q,
                   S("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: "
                     "Upgrade\r\nSec-WebSocket-Accept: "),
                   ws_accept(q, key), S("\r\n"),
                   w->proto.p ? CAT(q, S("Sec-WebSocket-Protocol: "), w->proto, S("\r\n")) : S(""),
                   w->deflate ? S("Sec-WebSocket-Extensions: permessage-deflate; "
                                  "server_no_context_takeover; client_no_context_takeover\r\n")
                              : S(""),
                   w->extra, S("\r\n"))))
        return;
    q->status = 101;
    if (row->run)
        row->run(w);
    Str m;
    ws_send_close(w, 1000, S(""));
    while (ws_recv(w, &m)) {
    }
}
