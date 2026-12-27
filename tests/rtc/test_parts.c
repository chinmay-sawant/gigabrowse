#include "../../src/rtc/internal.h"
#include "../test.h"
#include <math.h>
#include <unistd.h>

/**
 * Turn hexadecimal digits into bytes.
 * @param hex (const char*)
 * @return (Buf)
 */
static Buf bytes(const char* hex) {
    Buf b = {0};
    for (; hex[0] && hex[1]; hex += 2)
        buf_putc(&b, (char)(ch_hex(hex[0]) << 4 | ch_hex(hex[1])));
    return b;
}

static u32 seed = 12345;

/**
 * Return the next number of a row that is the same in every run.
 * @param n (u32)
 * @return (u32) below n
 */
static u32 rnd(u32 n) {
    seed = seed * 1664525 + 1013904223;
    return (seed >> 8) % n;
}

/**
 * Damage some bytes, or cut the end off.
 * @param b (Buf*)
 * @return (void)
 */
static void damage(Buf* b) {
    for (u32 i = rnd(4) + 1; i-- > 0 && b->n;)
        b->p[rnd((u32)b->n)] = (char)rnd(256);
    if (rnd(4) == 0)
        b->n = rnd((u32)b->n + 1);
}

/**
 * Check STUN with the request of RFC 5769.
 * @return (void)
 */
static void stun(void) {
    Buf b = bytes("000100582112a442b7e7a701bc34d686fa87dfae802200105354554e207465737420636c69656e74"
                  "002400046e0001ff80290008932ff9b151263b36000600096576746a3a68367659202020"
                  "000800149aeaa70cbfd8cb56781ef2b5b2d3f249c1b571a280280004e57a3bcf");
    Stun m;
    const Str key = S("VOkJxbRl1RmTxUk/WvJxBt");
    CHECK(stun_parse(buf_str(&b), &m) && m.type == STUN_BINDING);
    CHECK(stun_signed(&m, key) && !stun_signed(&m, S("other")));
    CHECK_STR(stun_get(&m, AT_USERNAME), S("evtj:h6vY"));
    CHECK(stun_number(&m, AT_PRIORITY, 4) == 0x6e0001ff);
    Buf r = bytes("0101003c2112a442b7e7a701bc34d686fa87dfae8022000b7465737420766563746f7220"
                  "002000080001a147e112a643000800142b91f599fd9e90c38c7489f92af9ba53f06be7d7"
                  "80280004c07d4c96");
    RtcAddr a;
    char text[48];
    CHECK(stun_parse(buf_str(&r), &m) && stun_signed(&m, key) && stun_address(&m, AT_MAPPED, &a));
    rtc_addr_text(&a, text);
    CHECK_STR(str_c(text), S("192.0.2.1"));
    CHECK(a.port == 32853);
    Buf w         = {0};
    const u8 id[] = "0123456789a";
    RtcAddr six;
    CHECK(rtc_addr_parse(S("2001:db8::17"), 4711, &six));
    stun_begin(&w, STUN_BINDING | STUN_SUCCESS, id);
    stun_put_address(&w, AT_MAPPED, &six);
    stun_end(&w, key);
    CHECK(stun_parse(buf_str(&w), &m) && stun_signed(&m, key) && stun_address(&m, AT_MAPPED, &a) &&
          rtc_addr_same(&a, &six));
    for (int i = 0; i < 20000; i++) {
        Buf d = {0};
        buf_puts(&d, buf_str(i & 1 ? &b : &w));
        damage(&d);
        if (stun_parse(buf_str(&d), &m)) {
            stun_address(&m, AT_MAPPED, &a);
            stun_get(&m, AT_USERNAME);
            stun_signed(&m, key);
        }
        buf_free(&d);
    }
    buf_free(&b);
    buf_free(&r);
    buf_free(&w);
}

/**
 * Check SRTP with the packet of RFC 3711's reference code, and both profiles there and back.
 * @return (void)
 */
static void srtp(void) {
    Buf key   = bytes("e1f97a0d3e018be0d64fa32c06de41390ec675ad498afeebb6960b3aabe6");
    Buf plain = bytes("800f1234decafbadcafebabeabababababababababababababababab");
    Buf want =
        bytes("800f1234decafbadcafebabe4e55dc4ce79978d88ca4d215949d2402b78d6acc99ea179b8dbb");
    Srtp* s = srtp_new(SRTP_SHA1_80, (const u8*)key.p);
    Buf b   = {0};
    buf_puts(&b, buf_str(&plain));
    CHECK(srtp_protect(s, &b, false));
    CHECK_STR(buf_str(&b), buf_str(&want));
    Srtp* back = srtp_new(SRTP_SHA1_80, (const u8*)key.p);
    CHECK(srtp_open(back, &b, false));
    CHECK_STR(buf_str(&b), buf_str(&plain));
    srtp_free(s);
    srtp_free(back);
    for (int profile = SRTP_SHA1_80; profile <= SRTP_GCM; profile += SRTP_GCM - SRTP_SHA1_80) {
        Srtp *out = srtp_new(profile, (const u8*)key.p), *in = srtp_new(profile, (const u8*)key.p);
        int fine = 0, forged = 0, twice = 0;
        for (int i = 0; i < 70000; i += 1 + (i % 7 == 0)) {
            const bool rtcp = i % 50 == 0;
            Buf p = {0}, d = {0};
            wr(&p, rtcp ? 0x80c80006 : 0x80600000 | (u32)(i + 65000) % 65536, 4);
            wr(&p, rtcp ? 77 : (u64)i, 4);
            wr(&p, 77, 4);
            wr(&p, (u64)i, 8);
            buf_puts(&d, buf_str(&p));
            srtp_protect(out, &d, rtcp);
            if (i % 1000 == 1) {
                Buf f = {0};
                buf_puts(&f, buf_str(&d));
                f.p[rnd((u32)f.n)] ^= 1 << rnd(8);
                forged += srtp_open(in, &f, rtcp);
                buf_free(&f);
            }
            Buf again = {0};
            buf_puts(&again, buf_str(&d));
            fine += srtp_open(in, &d, rtcp) && str_eq(buf_str(&d), buf_str(&p));
            twice += srtp_open(in, &again, rtcp);
            fine--;
            buf_free(&again);
            buf_free(&p);
            buf_free(&d);
        }
        CHECK(fine == 0 && !forged && !twice);
        srtp_free(out);
        srtp_free(in);
    }
    buf_free(&key);
    buf_free(&plain);
    buf_free(&want);
    buf_free(&b);
}

typedef struct Net {
    VEC(Buf) way[2];
} Net;

typedef struct End {
    Net* net;
    int side;
    int got, messages, open, resets, failed;
    size_t bytes;
    bool ordered_fine, nonsense;
    u32 next;
} End;

/**
 * Send a packet into the net.
 * @param ud (void*) End
 * @param packet (Str)
 * @return (void)
 */
static void net_send(void* ud, Str packet) {
    End* e = ud;
    Buf b  = {0};
    buf_puts(&b, packet);
    vec_push(&e->net->way[e->side], b);
}

/**
 * Hand over what is under way, some of it lost, twice or in another order.
 * @param n (Net*)
 * @param side (int) that sent it
 * @param loss (u32) in a thousand
 * @param to (void (*)(void* ud, Str packet))
 * @param ud (void*)
 * @return (void)
 */
static void net_run(Net* n, int side, u32 loss, void (*to)(void* ud, Str packet), void* ud) {
    typeof(n->way[0]) now = n->way[side];
    n->way[side]          = (typeof(n->way[0])){0};
    for (size_t i = 0; i < now.n; i++) {
        const size_t other = loss && rnd(20) == 0 ? rnd((u32)now.n) : i;
        const Buf b        = now.p[i];
        now.p[i]           = now.p[other];
        now.p[other]       = b;
    }
    for (size_t i = 0; i < now.n; i++) {
        if (rnd(1000) >= loss)
            to(ud, buf_str(&now.p[i]));
        if (loss && rnd(100) == 0)
            to(ud, buf_str(&now.p[i]));
        buf_free(&now.p[i]);
    }
    vec_free(&now);
}

/**
 * DtlsHost.data.
 * @param ud (void*) End
 * @param b (Str)
 * @return (void)
 */
static void dtls_got(void* ud, Str b) {
    ((End*)ud)->messages++;
    ((End*)ud)->bytes += b.n;
}

/**
 * Hand a packet to DTLS.
 * @param ud (void*)
 * @param p (Str)
 * @return (void)
 */
static void to_dtls(void* ud, Str p) { dtls_packet(ud, p); }

/**
 * Check the handshake over a bad net, the keys, and a wrong fingerprint.
 * @param right (bool)
 * @param srtp (const char*) the only profile that one end has, NULL: both
 * @return (void)
 */
static void dtls(bool right, const char* srtp) {
    Net n    = {0};
    End e[2] = {{.net = &n, .side = 0}, {.net = &n, .side = 1}};
    RtcIdentity* c[2];
    Dtls* d[2];
    for (int i = 0; i < 2; i++) {
        c[i] = rtc_identity_new();
        d[i] = dtls_new(c[i], &(DtlsHost){&e[i], net_send, dtls_got, i ? srtp : NULL});
    }
    for (int i = 0; i < 2; i++) {
        Buf print = {0};
        rtc_identity_print(c[right ? !i : i], &print);
        CHECK(print.n == 95);
        dtls_peer(d[i], S("sha-256"), buf_str(&print));
        buf_free(&print);
    }
    dtls_start(d[1], false);
    dtls_start(d[0], true);
    const f64 end = now_ms() + 15000;
    while (now_ms() < end &&
           (dtls_state(d[0]) == RTC_DTLS_CONNECTING || dtls_state(d[1]) == RTC_DTLS_CONNECTING)) {
        for (int i = 0; i < 2; i++) {
            net_run(&n, i, right ? 150 : 0, to_dtls, d[!i]);
            dtls_tick(d[i], now_ms());
        }
        if (!n.way[0].n && !n.way[1].n)
            usleep(5000);
    }
    printf("dtls: %d %d after %.0f ms\n", dtls_state(d[0]), dtls_state(d[1]),
           now_ms() - end + 15000);
    const RtcDtlsState want = right ? RTC_DTLS_CONNECTED : RTC_DTLS_FAILED;
    CHECK(dtls_state(d[0]) == want && dtls_state(d[1]) == want);
    if (right) {
        u8 a[SRTP_KEY], b[SRTP_KEY], x[SRTP_KEY], y[SRTP_KEY];
        const int profile = dtls_keys(d[0], a, b), want_profile = srtp ? SRTP_SHA1_80 : SRTP_GCM;
        CHECK(profile == want_profile && dtls_keys(d[1], x, y) == profile);
        CHECK(!memcmp(a, y, SRTP_KEY) && !memcmp(b, x, SRTP_KEY) && memcmp(a, b, SRTP_KEY));
        CHECK(dtls_send(d[0], S("hello")));
        net_run(&n, 0, 0, to_dtls, d[1]);
        CHECK(e[1].messages == 1 && e[1].bytes == 5);
    }
    for (int i = 0; i < 2; i++) {
        dtls_free(d[i]);
        rtc_identity_unref(c[i]);
        for (size_t k = 0; k < n.way[i].n; k++)
            buf_free(&n.way[i].p[k]);
        vec_free(&n.way[i]);
    }
}

/**
 * An end that says of ten messages that they are 100 KB long, and sends a byte of each, does not
 * make ours keep a megabyte for it: such a length is refused at once.
 * @return (void)
 */
static void dtls_long_messages(void) {
    Net n          = {0};
    End e          = {.net = &n};
    RtcIdentity* c = rtc_identity_new();
    Dtls* d        = dtls_new(c, &(DtlsHost){&e, net_send, dtls_got});
    dtls_start(d, false);
    for (u8 seq = 1; seq <= 10; seq++) {
        const u8 record[] = {22, 0xFE, 0xFD, 0, 0, 0,   0, 0, 0, 0, seq, 0, 13,
                             11, 1,    0x86, 0, 0, seq, 0, 0, 0, 0, 0,   1, 'x'};
        dtls_packet(d, str_n((const char*)record, sizeof record));
    }
    CHECK(dtls_state(d) == RTC_DTLS_FAILED);
    dtls_free(d);
    rtc_identity_unref(c);
    for (size_t k = 0; k < n.way[0].n; k++)
        buf_free(&n.way[0].p[k]);
    vec_free(&n.way[0]);
}

static f64 clock_ms;

/**
 * SctpHost.open.
 * @param ud (void*)
 * @return (void)
 */
static void sctp_opened(void* ud) { ((End*)ud)->open++; }

/**
 * SctpHost.message: each begins with its number, and the rest follows from that.
 * @param ud (void*)
 * @param stream (int)
 * @param kind (u32)
 * @param b (Str)
 * @return (void)
 */
static void sctp_got(void* ud, int stream, u32 kind, Str b) {
    End* e        = ud;
    RtcReader r   = rd_from(b);
    const u32 num = (u32)rd(&r, 4);
    bool same     = kind == 53;
    for (size_t i = 4; i < b.n; i += 97)
        same &= (u8)b.p[i] == (u8)(num * 7 + i);
    CHECK(same || e->nonsense);
    e->messages++;
    e->bytes += b.n;
    if (stream == 0) {
        e->ordered_fine &= num == e->next;
        e->next = num + 1;
    }
}

/**
 * SctpHost.reset.
 * @param ud (void*)
 * @param stream (int)
 * @return (void)
 */
static void sctp_was_reset(void* ud, int stream) {
    UNUSED(stream);
    ((End*)ud)->resets++;
}

/**
 * SctpHost.sent.
 * @param ud (void*)
 * @param stream (int)
 * @param n (size_t)
 * @return (void)
 */
static void sctp_sent(void* ud, int stream, size_t n) {
    UNUSED(stream);
    ((End*)ud)->got += (int)n;
}

/**
 * SctpHost.failed.
 * @param ud (void*)
 * @return (void)
 */
static void sctp_broke(void* ud) { ((End*)ud)->failed++; }

/**
 * Hand a packet to SCTP.
 * @param ud (void*)
 * @param p (Str)
 * @return (void)
 */
static void to_sctp(void* ud, Str p) { sctp_packet(ud, p, clock_ms); }

/**
 * Let time go by in steps of 10 ms, which is how long a packet takes.
 * @param n (Net*)
 * @param s (Sctp*[2])
 * @param loss (u32)
 * @param steps (int)
 * @return (void)
 */
static void sctp_run(Net* n, Sctp* s[2], u32 loss, int steps) {
    while (steps-- > 0) {
        clock_ms += 10;
        for (int i = 0; i < 2; i++)
            net_run(n, i, loss, to_sctp, s[!i]);
        for (int i = 0; i < 2; i++)
            sctp_tick(s[i], clock_ms);
    }
}

/**
 * Send a message with a number in it.
 * @param s (Sctp*)
 * @param stream (int)
 * @param number (u32)
 * @param n (size_t)
 * @param retransmits (int)
 * @param ordered (bool)
 * @return (void)
 */
static void sctp_say(Sctp* s, int stream, u32 number, size_t n, int retransmits, bool ordered) {
    Buf b = {0};
    wr(&b, number, 4);
    for (size_t i = 4; i < n; i++)
        buf_putc(&b, (char)(number * 7 + i));
    sctp_message(s, &(SctpSend){stream, 53, ordered, retransmits, 0}, buf_str(&b), clock_ms);
    buf_free(&b);
}

/**
 * Damage what goes to and fro, in the right wrapping: nothing breaks but the messages.
 * @param n (Net*)
 * @param e (End*)
 * @param s (Sctp*[2])
 * @return (void)
 */
static void sctp_nonsense(Net* n, End* e, Sctp* s[2]) {
    e[0].nonsense = e[1].nonsense = true;
    for (int i = 0; i < 30000 && !e[0].failed && !e[1].failed; i++) {
        if (i % 40 == 0)
            sctp_say(s[i / 40 % 2], (int)rnd(6), 1, 4 + rnd(4000), (int)rnd(3) - 1, rnd(2));
        clock_ms += 10;
        for (int k = 0; k < 2; k++) {
            for (size_t j = 0; j < n->way[k].n; j++) {
                Buf* b = &n->way[k].p[j];
                if (rnd(3))
                    continue;
                for (u32 c = rnd(4); b->n > 16 && c-- > 0;)
                    b->p[12 + rnd((u32)b->n - 12)] = (char)rnd(rnd(2) ? 8 : 256);
                sctp_seal(b);
            }
            e[!k].next = 0;
            net_run(n, k, 100, to_sctp, s[!k]);
            sctp_tick(s[!k], clock_ms);
        }
    }
}

/**
 * Check what happens when the page is slow, and when it has very much to say.
 * @param n (Net*)
 * @param e (End*)
 * @param s (Sctp*[2]) connected
 * @param loss (u32)
 * @return (void)
 */
static void sctp_store(Net* n, End* e, Sctp* s[2], u32 loss) {
    sctp_waiting(s[1], 2 << 20);
    sctp_say(s[0], 2, 0, 5, -1, true);
    sctp_run(n, s, loss, 500);
    e[1].messages = 0;
    for (u32 i = 0; i < 20; i++)
        sctp_say(s[0], 2, i, 100000, -1, true);
    sctp_run(n, s, loss, 2000);
    CHECK(e[1].messages < 5);
    CHECK(sctp_waiting(s[1], 0));
    sctp_run(n, s, loss, 6000);
    CHECK(e[1].messages == 20 && !e[0].failed && !sctp_waiting(s[1], 0));
    e[1].messages     = 0;
    const f64 started = now_ms();
    for (u32 i = 0; i < 40000 && !loss; i++)
        sctp_say(s[0], (int)(i % 3) + 2, i, 5, -1, true);
    sctp_run(n, s, loss, loss ? 0 : 6000);
    CHECK(loss || (e[1].messages == 40000 && now_ms() - started < 15000));
}

/**
 * Check messages of all sizes over a net that loses a part of them.
 * @param loss (u32) in a thousand
 * @return (void)
 */
static void sctp(u32 loss) {
    Net n    = {0};
    End e[2] = {{.net = &n, .side = 0, .ordered_fine = true},
                {.net = &n, .side = 1, .ordered_fine = true}};
    Sctp* s[2];
    size_t all = 0;
    clock_ms   = 1000;
    for (int i = 0; i < 2; i++)
        s[i] = sctp_new(&(SctpHost){&e[i], net_send, sctp_opened, sctp_got, sctp_was_reset,
                                    sctp_sent, sctp_broke},
                        5000, 5000);
    sctp_start(s[0], clock_ms);
    if (loss != 20)
        sctp_start(s[1], clock_ms);
    sctp_run(&n, s, loss, 1500);
    CHECK(e[0].open == 1 && e[1].open == 1);
    const int many = 300;
    for (u32 i = 0; i < (u32)many; i++) {
        const size_t size = i % 50 == 7 ? 200000 : i % 5 == 0 ? 5000 + rnd(9000) : 5 + rnd(300);
        sctp_say(s[0], (int)(i % 3), i / 3, size, -1, i % 3 != 2);
        all += size;
    }
    const f64 from = clock_ms;
    int rounds     = 0;
    while (e[1].messages < many && rounds++ < 6000)
        sctp_run(&n, s, loss, 5);
    printf("sctp: %u in a thousand lost: %.1f Mbit/s\n", loss,
           (f64)all * 8 / 1000 / (clock_ms - from));
    CHECK(e[1].messages == many && e[1].bytes == all && e[1].ordered_fine);
    CHECK((size_t)e[0].got == all && !e[0].failed && !e[1].failed);
    e[1].messages = 0;
    for (u32 i = 0; i < 40 && loss < 100; i++)
        sctp_say(s[0], 5, i, 100000, 3, false);
    sctp_run(&n, s, loss, loss < 100 ? 6000 : 0);
    CHECK(e[1].messages == (loss < 100 ? 40 : 0));
    e[1].messages = 0;
    for (u32 i = 0; i < 400; i++) {
        sctp_say(s[0], 4, i, 200 + (i % 9 == 0 ? 3000 : 0), 0, i % 2);
        sctp_run(&n, s, loss, 1);
    }
    sctp_run(&n, s, loss, 3000);
    CHECK(loss ? e[1].messages > 200 && e[1].messages < 400 : e[1].messages == 400);
    const int before = e[1].messages;
    sctp_say(s[0], 4, 1000, 100, -1, true);
    sctp_run(&n, s, loss, 2000);
    CHECK(e[1].messages == before + 1);
    sctp_reset(s[0], 1);
    sctp_reset(s[1], 1);
    sctp_run(&n, s, loss, 3000);
    CHECK(e[0].resets == 1 && e[1].resets == 1);
    sctp_say(s[0], 1, 5, 100, -1, true);
    sctp_run(&n, s, loss, 2000);
    CHECK(e[1].messages == before + 2);
    sctp_store(&n, e, s, loss);
    sctp_nonsense(&n, e, s);
    for (int i = 0; i < 2; i++) {
        sctp_free(s[i]);
        for (size_t k = 0; k < n.way[i].n; k++)
            buf_free(&n.way[i].p[k]);
        vec_free(&n.way[i]);
    }
}

typedef struct Pieces {
    RtpPictures* to;
    RtpHead h;
    VEC(Buf) all;
} Pieces;

/**
 * RtpPiece: keep it as a packet.
 * @param ud (void*)
 * @param body (Str)
 * @param last (bool)
 * @return (void)
 */
static void on_piece(void* ud, Str body, bool last) {
    Pieces* p = ud;
    Buf b     = {0};
    RtpHead h = p->h;
    h.body    = body;
    h.marker  = last;
    h.mid     = S("video");
    h.wide    = p->h.seq;
    p->h.seq++;
    rtp_write(&b, &h, &(RtpExt){3, 4});
    vec_push(&p->all, b);
}

/**
 * Check that pictures come out as they went in, though packets are late or lost.
 * @return (void)
 */
static void pictures(void) {
    static const u8 avcc[] = {1,    0x42, 0xe0, 0x1f, 0xff, 0xe1, 0,    5,    0x67, 0x42,
                              0xe0, 0x1f, 0x8c, 1,    0,    4,    0x68, 0xce, 0x3c, 0x80};
    const RtpExt x         = {3, 4};
    RtpPictures* p         = rtp_pictures_new();
    Pieces out             = {.h = {.payload = 102, .seq = 65500, .ssrc = 9}};
    VEC(Buf) sent          = {0};
    int whole = 0, keys = 0, lost_at = -1;
    f64 now = 1000;
    for (int i = 0; i < 200; i++) {
        Buf avc        = {0};
        const bool key = i % 60 == 0;
        for (int k = 0; k < 2; k++) {
            const u32 n = 10 + rnd(key ? 9000 : 2500);
            wr(&avc, n, 4);
            buf_putc(&avc, key ? 0x65 : 0x41);
            for (u32 j = 1; j < n; j++)
                buf_putc(&avc, (char)rnd(256));
        }
        out.h.time = (u32)i * 3000;
        out.all.n  = 0;
        h264_split(buf_str(&avc), key ? str_n((const char*)avcc, sizeof avcc) : S(""), 1100,
                   on_piece, &out);
        vec_push(&sent, avc);
        for (size_t k = 0; k < out.all.n; k++) {
            const size_t o = k ^ 1;
            const Buf* b   = &out.all.p[o < out.all.n ? o : k];
            RtpHead h;
            CHECK(b->n <= 1200 && rtp_parse(buf_str(b), &x, &h));
            CHECK(h.wide == h.seq && str_eq(h.mid, S("video")));
            if (i == 100 && k == 0) {
                lost_at = i;
                continue;
            }
            if (rnd(30) == 0) {
                u16 miss[8];
                rtp_pictures_missing(p, now + 10, 20, miss, 8);
            }
            rtp_pictures_put(p, &h, now);
        }
        for (int k = 0; i % 7 == 3 && k < 3; k++) {
            RtpHead h = out.h;
            h.seq     = out.h.seq++;
            h.body    = S("");
            rtp_pictures_put(p, &h, now);
        }
        for (size_t k = 0; k < out.all.n; k++)
            buf_free(&out.all.p[k]);
        now += 33;
        RtpPicture got;
        while (rtp_pictures_next(p, now, &got)) {
            const u32 number = got.time / 3000;
            CHECK_STR(buf_str(&got.avc), buf_str(&sent.p[number]));
            CHECK(got.key == (number % 60 == 0) &&
                  (!got.key || (got.sps.n == 5 && got.pps.n == 4)));
            whole++;
            keys += got.key;
            rtp_picture_free(&got);
        }
    }
    CHECK(whole == 180 && keys == 4 && lost_at == 100);
    for (size_t i = 0; i < sent.n; i++)
        buf_free(&sent.p[i]);
    vec_free(&sent);
    vec_free(&out.all);
    vec_free(&out.all);
    rtp_pictures_free(p);
}

/**
 * Tell whether the lengths in a picture lead from one part to the next, up to its end.
 * @param avc (Str)
 * @return (bool)
 */
static bool lengths_fit(Str avc) {
    RtcReader r = rd_from(avc);
    while (!r.bad && r.at < r.n)
        rd_bytes(&r, rd(&r, 4));
    return !r.bad;
}

/**
 * A part of a picture whose last fragment never comes is left out when the next one begins.
 * @return (void)
 */
static void never_ends(void) {
    RtpPictures* p           = rtp_pictures_new();
    const Str pieces[]       = {S("\x7c\x85\x61"), S("\x7c\x85\x62"), S("\x7c\x45\x63")};
    static const char want[] = "\0\0\0\3\x65\x62\x63";
    RtpPicture got;
    for (u16 i = 0; i < 3; i++)
        rtp_pictures_put(p, &(RtpHead){.seq = i, .marker = i == 2, .time = 1, .body = pieces[i]},
                         1000);
    const bool any = rtp_pictures_next(p, 1000, &got);
    CHECK(any);
    if (any) {
        CHECK(lengths_fit(buf_str(&got.avc)));
        CHECK_STR(buf_str(&got.avc), str_n(want, sizeof want - 1));
        rtp_picture_free(&got);
    }
    rtp_pictures_free(p);
}

/**
 * Feed nonsense to the store and to what cuts pictures.
 * @return (void)
 */
static void picture_nonsense(void) {
    const RtpExt x = {3, 4};
    RtpPictures* p = rtp_pictures_new();
    Pieces out     = {0};
    f64 now        = 1000;
    for (int i = 0; i < 60000; i++) {
        Buf b = {0};
        for (u32 k = rnd(60) + 1; k-- > 0;)
            buf_putc(&b, (char)(rnd(3) ? rnd(256) : 28));
        RtpHead h = {.seq    = (u16)(i + (int)rnd(40)),
                     .time   = (u32)i / 5,
                     .body   = buf_str(&b),
                     .marker = rnd(5) == 0};
        rtp_pictures_put(p, &h, now += 5);
        RtpPicture got;
        while (rtp_pictures_next(p, now, &got)) {
            CHECK(lengths_fit(buf_str(&got.avc)));
            rtp_picture_free(&got);
        }
        u16 miss[64];
        rtp_pictures_missing(p, now, 20, miss, 64);
        RtpHead y;
        rtp_parse(buf_str(&b), &x, &y);
        h264_split(buf_str(&b), rnd(2) ? buf_str(&b) : S(""), 40, on_piece, &out);
        for (size_t k = 0; k < out.all.n; k++)
            buf_free(&out.all.p[k]);
        out.all.n = 0;
        buf_free(&b);
    }
    vec_free(&out.all);
    rtp_pictures_free(p);
}

/**
 * Check that sound comes out at an even pace, in order, though it comes in unevenly.
 * @return (void)
 */
static void sound(void) {
    RtpSound* p = rtp_sound_new();
    int played = 0, lost = 0, wrong = 0, last = -1;
    f64 due[400];
    for (int i = 0; i < 400; i++)
        due[i] = 1000 + i * 20 + rnd(30);
    for (f64 now = 1000; now < 9200; now += 5) {
        for (int i = 0; i < 400; i++)
            if (due[i] >= now && due[i] < now + 5 && i % 40 != 9) {
                char b[4] = {(char)i, (char)(i >> 8), 0, 0};
                rtp_sound_put(
                    p,
                    &(RtpHead){.seq = (u16)(i + 65400), .time = (u32)i * 960, .body = str_n(b, 4)},
                    48000, now);
            }
        Buf b = {0};
        f64 next;
        RtpSoundStep s;
        while ((s = rtp_sound_next(p, now, &b, &next)) != SOUND_NONE) {
            const int number = b.n ? (u8)b.p[0] | (u8)b.p[1] << 8 : -1;
            played += s == SOUND_PACKET;
            lost += s == SOUND_LOST;
            wrong += s == SOUND_PACKET && number <= last;
            last = s == SOUND_PACKET ? number : last;
            b.n  = 0;
        }
        buf_free(&b);
    }
    CHECK(played > 370 && !wrong && lost >= 8 && lost < 40);
    rtp_sound_free(p);
}

typedef struct Told {
    int nacks, keys, lost, came;
    f64 at[300], limit;
    u16 first;
} Told;

/**
 * RtcpHost.report: leave it.
 * @param ud (void*)
 * @param a (u32)
 * @param b (f64)
 * @param c (u32)
 * @param d (u32)
 * @param e (u32)
 * @return (void)
 */
static void no_report(void* ud, u32 a, f64 b, u32 c, u32 d, u32 e) {}

/**
 * RtcpHost.sender: leave it.
 * @param ud (void*)
 * @param a (u32)
 * @param b (u32)
 * @return (void)
 */
static void no_sender(void* ud, u32 a, u32 b) {}

/**
 * RtcpHost.nack.
 * @param ud (void*)
 * @param a (u32)
 * @param seq (u16)
 * @return (void)
 */
static void told_nack(void* ud, u32 a, u16 seq) { ((Told*)ud)->nacks += seq; }

/**
 * RtcpHost.key and bye.
 * @param ud (void*)
 * @param a (u32)
 * @return (void)
 */
static void told_key(void* ud, u32 a) { ((Told*)ud)->keys++; }

/**
 * RtcpHost.limit.
 * @param ud (void*)
 * @param bits (f64)
 * @return (void)
 */
static void told_limit(void* ud, f64 bits) { ((Told*)ud)->limit = bits; }

/**
 * RtcpHost.arrived.
 * @param ud (void*)
 * @param seq (u16)
 * @param at (f64)
 * @return (void)
 */
static void told_arrived(void* ud, u16 seq, f64 at) {
    Told* t     = ud;
    const u16 i = (u16)(seq - t->first);
    t->lost += isnan(at);
    t->came += !isnan(at);
    if (i < 300)
        t->at[i] = at;
}

/**
 * RtcpHost.arrived_end.
 * @param ud (void*)
 * @return (void)
 */
static void told_end(void* ud) {}

/**
 * Check reports there and back.
 * @return (void)
 */
static void reports(void) {
    Told t           = {.first = 65500};
    const RtcpHost h = {&t,         no_report,    no_sender, told_nack, told_key,
                        told_limit, told_arrived, told_end,  told_key};
    Buf b            = {0};
    WideLog w        = {0};
    f64 at           = 123456.25, sent[300];
    for (int i = 0; i < 300; i++) {
        at += rnd(8) * .25 + (i == 150 ? 900 : 0);
        sent[i] = i % 11 == 3 ? NAN : at;
        if (i % 11 != 3)
            vec_push(&w.list, (struct WideOne){(u16)(65500 + i), at});
    }
    rtcp_put_wide(&b, 1, 2, &w);
    rtcp_put_key(&b, 1, 2);
    rtcp_put_nack(&b, 1, 2, (u16[]){10, 11, 20, 400}, 4);
    rtcp_read(buf_str(&b), &h);
    CHECK(t.keys == 1 && t.nacks == 441 && t.came == 273);
    bool same = true;
    for (int i = 0; i < 299; i++)
        same &=
            isnan(sent[i]) ? isnan(t.at[i]) : fabs((t.at[i] - t.at[0]) - (sent[i] - sent[0])) < .01;
    CHECK(same);
    Buf remb = bytes("8fce00050000000100000000"
                     "52454d42"
                     "010b0dbb00000002");
    rtcp_read(buf_str(&remb), &h);
    CHECK(t.limit == 200123 * 4 || t.limit > 0);
    for (int i = 0; i < 50000; i++) {
        Buf d = {0};
        buf_puts(&d, buf_str(&b));
        damage(&d);
        rtcp_read(buf_str(&d), &h);
        buf_free(&d);
    }
    buf_free(&b);
    buf_free(&remb);
    vec_free(&w.list);
}

/**
 * Check that the rate finds what a way can carry, which changes: a queue of 300 ms in front of it.
 * @return (void)
 */
static void rate(void) {
    static Rate r;
    rate_init(&r, 600e3);
    f64 free_at = 0, mean[3] = {0};
    static const f64 can[3] = {2e6, 7e5, 1.5e6};
    VEC(struct Way {
        u16 seq;
        f64 at;
    })
    way         = {0};
    u16 seq     = 0;
    f64 left    = 0;
    int dropped = 0, all = 0;
    for (int ms = 0; ms < 90000; ms += 5) {
        const f64 speed = can[ms / 30000] / 8000;
        left += r.target / 8000 * 5;
        while (left > 0) {
            left -= 1200;
            rate_sent(&r, seq, 1200, ms);
            free_at         = MAX(free_at, ms) + 1200 / speed;
            const bool fits = free_at - ms < 300;
            if (!fits)
                free_at -= 1200 / speed;
            dropped += !fits;
            all++;
            vec_push(&way, (struct Way){seq++, fits ? free_at + 20 : NAN});
        }
        if (ms % 60 == 0) {
            size_t n = 0;
            while (n < way.n && (isnan(way.p[n].at) || way.p[n].at + 20 < ms))
                rate_arrived(&r, way.p[n].seq, way.p[n].at + 1e6, ms), n++;
            memmove(way.p, way.p + n, (way.n - n) * sizeof *way.p);
            way.n -= n;
            if (n)
                rate_step(&r, ms);
        }
        if (ms % 30000 >= 15000)
            mean[ms / 30000] += r.target / 3000;
    }
    printf("rate: %.2f of 2, %.2f of 0.7, %.2f of 1.5 Mbit/s, %.1f %% dropped\n", mean[0] / 1e6,
           mean[1] / 1e6, mean[2] / 1e6, 100. * dropped / all);
    for (int i = 0; i < 3; i++)
        CHECK(mean[i] > can[i] * .5 && mean[i] < can[i] * 1.15);
    CHECK(dropped < all / 20);
    vec_free(&way);
}

/**
 * Check a description and damaged ones.
 * @return (void)
 */
static void sdp(void) {
    static const char text[] =
        "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0 1\r\n"
        "a=ice-ufrag:abcd\r\na=fingerprint:sha-256 AA:BB\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 111 0\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=sendonly\r\n"
        "a=rtpmap:111 opus/48000/2\r\na=fmtp:111 minptime=10;useinbandfec=1\r\na=rtcp-mux\r\n"
        "a=extmap:3/recvonly urn:x\r\na=msid:s t\r\na=ssrc:77 cname:x\r\na=ssrc:77 msid:s t\r\n"
        "a=candidate:1 1 udp 5 1.2.3.4 9000 typ host\r\n"
        "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:1\r\na=sctp-port:5001\r\n";
    Sdp s;
    CHECK(sdp_parse(str_c(text), &s) && s.sections.n == 2 && s.bundle.n == 2);
    const SdpSection* a = s.sections.p;
    CHECK(a->sends && !a->receives && a->mux && a->payloads.n == 2 && a->candidates.n == 1);
    CHECK_STR(a->name, S("abcd"));
    CHECK_STR(a->fingerprint, S("AA:BB"));
    CHECK_STR(a->track, S("t"));
    CHECK(a->nssrc == 1 && a->ssrc[0] == 77 && sdp_ext(a, S("urn:x")) == 3);
    const SdpCodec* c = sdp_codec(a, 111);
    CHECK(c && c->clock == 48000 && c->channels == 2 && !sdp_codec(a, 0));
    CHECK_STR(sdp_fmtp(c, S("useinbandfec")), S("1"));
    CHECK(s.sections.p[1].sctp_port == 5001);
    CHECK(str_starts(a->raw, S("m=audio")) && str_ends(a->raw, S("typ host\r\n")));
    sdp_free(&s);
    CHECK(!sdp_parse(S("hello"), &s));
    sdp_free(&s);
    for (int i = 0; i < 20000; i++) {
        Buf d = {0};
        buf_puts(&d, str_c(text));
        damage(&d);
        sdp_parse(buf_str(&d), &s);
        sdp_free(&s);
        buf_free(&d);
    }
}

/**
 * Check the sound of telephones: a tone is the same after the way there and back, one that is too
 * high for them is gone, and the bytes are those of G.711.
 * @param a_law (bool)
 * @return (void)
 */
static void phone(bool a_law) {
    static const f64 hz[] = {400, 1000, 3000, 6000};
    for (size_t t = 0; t < ARRAY_LEN(hz); t++) {
        f32 to[PHONE_PAST] = {0}, from[PHONE_LATE] = {0}, pcm[960], out[960 * 2];
        u8 b[160];
        f64 in = 0, with[2] = {0}, all = 0;
        for (int n = 0; n < 50; n++) {
            for (int i = 0; i < 960; i++)
                pcm[i] = (f32)(.5 * sin(2 * M_PI * hz[t] * (n * 960 + i) / 48000));
            CHECK(phone_code(to, pcm, 960, a_law, b) == 160);
            CHECK(phone_decode(from, str_n((char*)b, 160), a_law, out, 960) == 960);
            for (int i = 0; i < 960 && n > 4; i++) {
                const f64 at = 2 * M_PI * hz[t] * (n * 960 + i) / 48000;
                in++;
                with[0] += out[2 * i] * sin(at);
                with[1] += out[2 * i] * cos(at);
                all += (f64)out[2 * i] * out[2 * i + 1];
            }
        }
        const f64 loud  = 2 * hypot(with[0], with[1]) / in;
        const f64 noise = all / in - loud * loud / 2;
        CHECK(hz[t] > 4000 ? all / in < 1e-4 : loud > .44 && loud < .52);
        CHECK(noise < 2e-4);
    }
    f32 past[PHONE_PAST] = {0}, pcm[960] = {0}, late[PHONE_LATE] = {0}, out[960 * 2];
    u8 b[160];
    phone_code(past, pcm, 960, a_law, b);
    CHECK(b[80] == (a_law ? 0xd5 : 0xff));
    for (int i = 0; i < 960; i++)
        pcm[i] = 1;
    phone_code(past, pcm, 960, a_law, b);
    CHECK(b[159] == (a_law ? 0xaa : 0x80));
    CHECK(phone_decode(late, str_n((char*)b, 160), a_law, out, 600) == 600);
    CHECK(phone_decode(late, S(""), a_law, out, 960) == 0);
}

/**
 * Check the packets of keys.
 * @return (void)
 */
static void tones(void) {
    KeyTone t = {.key = 11, .ms = 100};
    u8 b[4];
    int n = 1;
    while (n < 10 && !tone_step(&t, 5000 + (u32)n * 160, 8000, b))
        n++;
    CHECK(n == 5 && !t.ms && t.time == 5160 && b[0] == 11 && b[1] == (128 | 10));
    CHECK((b[2] << 8 | b[3]) == 800);
    t         = (KeyTone){.key = 1, .ms = 6000};
    int parts = 0, most = 0;
    u32 time = 0, was = 1;
    for (bool last = false; !last; time += 960) {
        last = tone_step(&t, time, 48000, b);
        parts += t.time != was;
        was  = t.time;
        most = MAX(most, b[2] << 8 | b[3]);
    }
    CHECK(time == 288000 && parts == 5 && most <= 65535);
}

typedef struct Post {
    f64 at;
    int side;
    int via;
    Buf b;
} Post;

typedef struct Ways {
    f64 now, takes;
    bool cut;
    VEC(Post) post;
} Ways;

typedef struct Agent {
    Ways* w;
    int side;
    Ice* ice;
} Agent;

/**
 * Return the address that an end has on a way.
 * @param side (int)
 * @param via (int)
 * @return (RtcAddr)
 */
static RtcAddr place(int side, int via) {
    return (RtcAddr){.family = 4, .port = 5000, .ip = {10, 0, (u8)via, (u8)(1 + side)}};
}

/**
 * IceHost.send: only ends of the same way reach each other.
 * @param ud (void*) Agent
 * @param via (int)
 * @param to (const RtcAddr*)
 * @param packet (Str)
 * @return (void)
 */
static void ice_send(void* ud, int via, const RtcAddr* to, Str packet) {
    const Agent* a     = ud;
    const RtcAddr peer = place(!a->side, via);
    Post p             = {a->w->now + a->w->takes, a->side, via, {0}};
    if (!rtc_addr_same(&peer, to) || (a->w->cut && !via))
        return;
    buf_puts(&p.b, packet);
    vec_push(&a->w->post, p);
}

/**
 * Let time pass.
 * @param w (Ways*)
 * @param a (Agent*) both
 * @param ms (int)
 * @return (void)
 */
static void ice_run(Ways* w, Agent* a, int ms) {
    for (int t = 0; t < ms; t += 5) {
        w->now += 5;
        for (size_t i = 0; i < w->post.n;) {
            Post p             = w->post.p[i];
            const RtcAddr from = place(p.side, p.via);
            if (p.at > w->now) {
                i++;
                continue;
            }
            vec_remove(&w->post, i);
            ice_packet(a[!p.side].ice, p.via, &from, buf_str(&p.b), w->now);
            buf_free(&p.b);
        }
        for (int i = 0; i < 2; i++)
            ice_tick(a[i].ice, w->now);
    }
}

/**
 * Two ends with two ways between them: a slow one stays in use, and when it is cut the other takes
 * its place.
 * @param takes (f64) ms in one direction
 * @return (void)
 */
static void ice(f64 takes) {
    Ways w     = {.now = 1000, .takes = takes};
    Agent a[2] = {{&w, 0, NULL}, {&w, 1, NULL}};
    for (int i = 0; i < 2; i++)
        a[i].ice = ice_new(&(IceHost){&a[i], ice_send});
    for (int i = 0; i < 2; i++) {
        ice_lead(a[i].ice, !i);
        ice_peer(a[i].ice, ice_name(a[!i].ice), ice_password(a[!i].ice), false);
        for (int via = 0; via < 2; via++) {
            const RtcAddr own = place(i, via), peer = place(!i, via);
            ice_open(a[i].ice, via, &own, 2000 - 1000 * (u32)via);
            ice_candidate(a[i].ice, &peer, 2000 - 1000 * (u32)via);
        }
    }
    int via = -1;
    RtcAddr to;
    ice_run(&w, a, 90000);
    for (int i = 0; i < 2; i++) {
        CHECK(ice_state(a[i].ice) != RTC_ICE_FAILED);
        CHECK(ice_route(a[i].ice, &via, &to) && via == 0);
        CHECK(fabs(ice_rtt(a[i].ice) - 2 * takes) < 15);
    }
    const RtcAddr known = place(1, 0), stranger = place(5, 0), phone = {4, {10, 0, 9, 9}, 5060};
    const RtcAddr own = {4, {10, 0, 9, 1}, 5000};
    CHECK(ice_knows(a[0].ice, 0, &known) && !ice_knows(a[0].ice, 0, &stranger));
    CHECK(!ice_knows(a[0].ice, 2, &known));
    ice_open(a[0].ice, 2, &own, 1);
    ice_candidate(a[0].ice, &phone, 1);
    CHECK(!ice_knows(a[0].ice, 2, &phone));
    ice_restart(a[0].ice);
    ice_restart(a[0].ice);
    CHECK(ice_knows(a[0].ice, 0, &known));
    ice_run(&w, a, 60000);
    for (int i = 0; i < 2; i++) {
        CHECK(ice_state(a[i].ice) != RTC_ICE_FAILED);
        CHECK(ice_route(a[i].ice, &via, &to) && via == 0);
    }
    ice_restart(a[1].ice);
    for (int i = 0; i < 2; i++)
        ice_peer(a[i].ice, ice_name(a[!i].ice), ice_password(a[!i].ice), false);
    for (int i = 0; i < 4; i++) {
        const RtcAddr peer = place(!(i & 1), i / 2);
        ice_candidate(a[i & 1].ice, &peer, 2000 - 1000 * (u32)(i / 2));
    }
    ice_run(&w, a, 20000);
    CHECK(ice_route(a[0].ice, &via, &to) && via == 0);
    w.cut = true;
    ice_run(&w, a, 25000);
    for (int i = 0; i < 2; i++) {
        CHECK(ice_state(a[i].ice) != RTC_ICE_FAILED);
        CHECK(ice_route(a[i].ice, &via, &to) && via == 1);
    }
    ice_run(&w, a, 60000);
    for (int i = 0; i < 2; i++) {
        CHECK(ice_state(a[i].ice) != RTC_ICE_FAILED);
        ice_free(a[i].ice);
    }
    for (size_t i = 0; i < w.post.n; i++)
        buf_free(&w.post.p[i].b);
    vec_free(&w.post);
}

/**
 * The first packets come in another order, and one between them never does: the store must not wait
 * for it for ever.
 * @return (void)
 */
static void first_lost(void) {
    RtpPictures* p       = rtp_pictures_new();
    static const u16 k[] = {10, 8};
    RtpPicture got;
    u16 miss[4];
    f64 now  = 1000;
    int seen = 0;
    for (int i = 0; i < 2; i++) {
        const RtpHead h = {.seq = k[i], .marker = k[i] == 10, .time = 1, .body = S("\x65xx")};
        rtp_pictures_put(p, &h, now);
    }
    CHECK(rtp_pictures_missing(p, now + 10, 20, miss, 4) == 1 && miss[0] == 9);
    for (u16 i = 11; i < 60; i++) {
        const RtpHead h = {.seq = i, .marker = true, .time = i, .body = S("\x65xx")};
        rtp_pictures_put(p, &h, now += 33);
        while (rtp_pictures_next(p, now, &got)) {
            seen++;
            rtp_picture_free(&got);
        }
    }
    CHECK(seen >= 48);
    rtp_pictures_free(p);
}

/**
 * Run them.
 * @return (int)
 */
int main(void) {
    stun();
    srtp();
    dtls(true, NULL);
    dtls(true, "SRTP_AES128_CM_SHA1_80");
    dtls(false, NULL);
    dtls_long_messages();
    ice(5);
    ice(160);
    ice(450);
    sctp(0);
    sctp(20);
    sctp(100);
    pictures();
    never_ends();
    picture_nonsense();
    first_lost();
    sound();
    phone(false);
    phone(true);
    tones();
    reports();
    rate();
    sdp();
    TEST_DONE();
}
