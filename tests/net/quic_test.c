#include "quic_kit.h"

static const u32 extensions[] = {0, 10, 13, 16, 27, 43, 45, 51, 57, 17613, 51764, 65037};
static const u32 parameters[] = {0x01, 0x03, 0x04, 0x05, 0x06, 0x07,
                                 0x08, 0x09, 0x0f, 0x11, 0x20, 0x3128};

/**
 * Turn digits into bytes.
 * @param s (const char*)
 * @param b (Buf*) emptied first
 * @return (Str) what is in b then
 */
static Str bytes(const char* s, Buf* b) {
    b->n = 0;
    for (; s[0] && s[1]; s += 2)
        buf_putc(b, (char)(ch_hex(s[0]) << 4 | ch_hex(s[1])));
    return buf_str(b);
}

/**
 * Follow the examples of RFC 9001, appendix A, and RFC 9000, A.1.
 * @return (void)
 */
static void test_keys(void) {
    Buf id = {0}, b = {0};
    QuicKeys k = {0};
    u64 v;
    bytes("8394c8f03e515708", &id);
    CHECK(quic_keys_initial(&k, buf_str(&id), false, true));
    CHECK_STR(str_n((char*)k.iv, 12), bytes("fa044b2f42a3fd3b46fb255c", &b));
    quic_keys_free(&k);
    k = (QuicKeys){0};
    CHECK(quic_keys_initial(&k, buf_str(&id), true, false));
    CHECK_STR(str_n((char*)k.iv, 12), bytes("0ac1493ca1905853b0bba03e", &b));
    quic_keys_free(&k);
    bytes("ff000000010008f067a5502a4262b5746f6b656e04a265ba2eff4d829058fb3f0f2496ba", &b);
    CHECK(quic_retry_ok(buf_str(&id), buf_str(&b)));
    b.p[20] ^= 1;
    CHECK(!quic_retry_ok(buf_str(&id), buf_str(&b)));
    Str s = bytes("c2197c5eff14e88c9d7f3e7d7bbd40254029", &b);
    CHECK(wire_varint(&s, &v) && v == 151288809941952652);
    CHECK(wire_varint(&s, &v) && v == 494878333);
    CHECK(wire_varint(&s, &v) && v == 15293);
    CHECK(wire_varint(&s, &v) && v == 37 && s.n == 2);
    CHECK(!wire_varint(&(Str){s.p, 0}, &v));
    CHECK(quic_full_number(0x9b32, 2, 0xa82f30eb) == 0xa82f9b32);
    buf_free(&id);
    buf_free(&b);
}

/**
 * Follow the examples of RFC 9204, appendix B.
 * @return (void)
 */
static void test_headers(void) {
    QpDecoder d = {.limit = 4096};
    Headers h   = {0};
    Buf b       = {0};
    bool big;
    CHECK(qpack_decode(&d, 0, bytes("0000510b2f696e6465782e68746d6c", &b), &h, &big) == 1);
    CHECK(h.n == 1);
    CHECK_STR(headers_get(&h, S(":path")), S("/index.html"));
    headers_free(&h);
    h = (Headers){0};
    CHECK(!qpack_decode(&d, 4, bytes("03811011", &b), &h, &big));
    CHECK(qpack_instructions(&d, bytes("3fbd01c00f7777772e6578616d706c652e636f6d", &b)));
    CHECK(qpack_instructions(&d, bytes("c10c2f73616d706c652f70617468", &b)));
    CHECK(qpack_decode(&d, 4, bytes("03811011", &b), &h, &big) == 1);
    CHECK_STR(headers_get(&h, S(":authority")), S("www.example.com"));
    CHECK_STR(headers_get(&h, S(":path")), S("/sample/path"));
    CHECK(d.out.n && d.out.p[d.out.n - 1] == (char)0x84);
    headers_free(&h);
    h = (Headers){0};
    CHECK(qpack_decode(&d, 8, bytes("0000ff", &b), &h, &big) < 0);
    headers_free(&h);
    qpack_decoder_free(&d);
    buf_free(&b);
}

/**
 * Take the pieces of the ClientHello out of the first packets.
 * @param sink (int) where they went
 * @param hello (Buf*)
 * @return (int) how many packets
 */
static int gather(int sink, Buf* hello) {
    u8 d[2048];
    int packets = 0;
    QuicKeys k  = {0};
    buf_reserve(hello, 8192);
    for (ssize_t n; poll(&(struct pollfd){sink, POLLIN, 0}, 1, 200) > 0 &&
                    (n = recv(sink, d, sizeof d, 0)) > 0;
         packets++) {
        QuicHead h;
        Str p, data;
        u64 pn, type, off, len;
        CHECK(n == 1250 && quic_head(str_n((char*)d, (size_t)n), 0, &h) && h.type == QP_INITIAL);
        CHECK(h.dcid.n == 8 && !h.scid.n && !h.token.n && h.end == 1250);
        if (!packets)
            CHECK(quic_keys_initial(&k, h.dcid, false, false));
        if (!quic_unprotect(&k, d, &h, (u64)packets, &pn, &p)) {
            CHECK(!"packet opened");
            break;
        }
        CHECK(pn == (u64)packets + 1);
        while (p.n && wire_varint(&p, &type)) {
            CHECK(type <= 1 || type == 6);
            if (type != 6)
                continue;
            bool ok = wire_varint(&p, &off) && wire_varint(&p, &len) && wire_take(&p, len, &data) &&
                      off + len <= 8192;
            CHECK(ok);
            if (!ok)
                break;
            memcpy(hello->p + off, data.p, data.n);
            hello->n = MAX(hello->n, off + len);
        }
    }
    quic_keys_free(&k);
    return packets;
}

/**
 * Tell whether a number is in a list.
 * @param v (const u32*)
 * @param n (size_t)
 * @param x (u64)
 * @return (bool)
 */
static bool listed(const u32* v, size_t n, u64 x) {
    bool found = false;
    for (size_t i = 0; i < n; i++)
        found |= v[i] == x;
    return found;
}

/**
 * Check our transport parameters: those of that browser, and one that nobody knows.
 * @param p (Str)
 * @return (void)
 */
static void check_parameters(Str p) {
    size_t known = 0, unknown = 0;
    while (p.n) {
        u64 id, n;
        Str v;
        if (!wire_varint(&p, &id) || !wire_varint(&p, &n) || !wire_take(&p, n, &v)) {
            CHECK(!"parameters are whole");
            return;
        }
        if (listed(parameters, ARRAY_LEN(parameters), id))
            known++;
        else {
            CHECK(id % 31 == 27 && v.n < 16);
            unknown++;
        }
        CHECK(id != 0x0f || !v.n);
        CHECK(id != 0x11 || v.n == 12);
    }
    CHECK(known == ARRAY_LEN(parameters) && unknown == 1);
}

/**
 * Look at the first packets as somebody on the way does, who can read them all.
 * @param n (Net*)
 * @return (void)
 */
static void test_look(Net* n) {
    Buf order[2] = {0};
    for (int i = 0; i < 2; i++) {
        int port, sink = udp_socket(&port);
        Group g   = {.host = S("localhost"), .port = 443, .tls = true};
        Buf hello = {0};
        Conn* c   = kit_open(n, &g, port);
        CHECK(gather(sink, &hello) == 2);
        Str h        = buf_str(&hello), body;
        size_t found = 0;
        CHECK(h.n > 1500 && h.p[0] == 1 && !h.p[38]);
        CHECK_STR(str_sub(h, 39, 47), S("\0\6\x13\1\x13\2\x13\3"));
        for (size_t at = 51; at + 4 <= h.n; at += 4 + body.n) {
            const u8* e = (const u8*)h.p + at;
            u32 type    = (u32)e[0] << 8 | e[1];
            body        = str_sub(h, at + 4, at + 4 + ((size_t)e[2] << 8 | e[3]));
            CHECK(listed(extensions, ARRAY_LEN(extensions), type));
            buf_printf(&order[i], "%u ", type);
            found++;
            if (type == 57)
                check_parameters(body);
            else if (type == 13)
                CHECK_STR(body, S("\0\x12\4\3\x08\4\4\1\5\3\x08\5\5\1\x08\6\6\1\2\1"));
            else if (type == 10)
                CHECK_STR(body, S("\0\x08\x11\xec\0\x1d\0\x17\0\x18"));
            else if (type == 16)
                CHECK_STR(body, S("\0\3\2h3"));
            else if (type == 43)
                CHECK_STR(body, S("\2\3\4"));
        }
        CHECK(found == ARRAY_LEN(extensions));
        kit_close(c);
        close(sink);
        buf_free(&hello);
    }
    CHECK(!str_eq(buf_str(&order[0]), buf_str(&order[1])));
    buf_free(&order[0]);
    buf_free(&order[1]);
}

/**
 * Check what may go ahead of the handshake, where somebody could send it again.
 * @param n (Net*)
 * @return (void)
 */
static void test_early(Net* n) {
    int port, sink = udp_socket(&port);
    Group g = {.host = S("localhost"), .port = 443, .tls = true};
    Conn* c = kit_open(n, &g, port);
    kit_shake(c, &(QuicLimits){1 << 20, 1 << 18, 1 << 18, 100, 3});

    static const struct {
        const char *method, *body;
        bool retried, may;
    } asks[] = {{"GET", "", false, true},  {"HEAD", "", false, true},    {"POST", "", false, false},
                {"PUT", "", false, false}, {"DELETE", "", false, false}, {"GET", "x", false, false},
                {"GET", "", true, false}};

    for (size_t i = 0; i < ARRAY_LEN(asks); i++) {
        Xfer x      = {.method  = str_c(asks[i].method),
                       .body    = str_c(asks[i].body),
                       .retried = asks[i].retried};
        c->q->shook = false;
        CHECK(h3_can_start(c, &x) == asks[i].may);
        c->q->shook = true;
        CHECK(h3_can_start(c, &x));
    }
    kit_close(c);
    close(sink);
}

/**
 * Return where the next datagram came from.
 * @param sink (int)
 * @param first (u8[8]) its second to ninth byte, where the id of the server is
 * @return (int) a port, 0 when there is none
 */
static int source(int sink, u8 first[8]) {
    struct sockaddr_in a = {0};
    socklen_t n          = sizeof a;
    u8 d[2048];
    poll(&(struct pollfd){sink, POLLIN, 0}, 1, 200);
    ssize_t got = recvfrom(sink, d, sizeof d, 0, (struct sockaddr*)&a, &n);
    if (got < 9)
        return 0;
    memcpy(first, d + 1, 8);
    return ntohs(a.sin_port);
}

/**
 * Move to another path: it is tried with an id of its own, used only once the server has answered
 * there, and the old id is given up.
 * @param n (Net*)
 * @return (void)
 */
static void test_move(Net* n) {
    int port, sink = udp_socket(&port), from, last = 0;
    Group g = {.host = S("localhost"), .port = 443, .tls = true};
    Conn* c = kit_open(n, &g, port);
    Quic* q = c->q;
    u8 id[8], frame[9] = {0x1b};
    f64 wake = INFINITY;
    kit_shake(c, &(QuicLimits){1 << 20, 1 << 18, 1 << 18, 100, 3});
    int old = c->fd;
    quic_move(q);
    CHECK(q->new_fd < 0);
    on_frames(q, QS_APP, c->fd, 1, S("\x1e"));
    quic_move(q);
    CHECK(q->new_fd < 0);
    on_frames(q, QS_APP, c->fd, 2, S("\x18\1\0\x08newpath!0123456789abcdef"));
    CHECK(q->cids.n == 2);
    while ((from = source(sink, id)))
        last = from;
    quic_move(q);
    CHECK(q->new_fd >= 0 && c->fd == old);
    quic_alarm(q, now_ms(), &wake);
    from = source(sink, id);
    CHECK(from && from != last && !memcmp(id, "newpath!", 8));
    on_frames(q, QS_APP, q->new_fd, 3, str_n((char*)frame, 9));
    CHECK(c->fd == old && q->new_fd >= 0);
    int fresh = q->new_fd;
    memcpy(frame + 1, q->challenge, 8);
    on_frames(q, QS_APP, q->new_fd, 4, str_n((char*)frame, 9));
    CHECK(c->fd == fresh && q->new_fd < 0 && q->cids.n == 1 && q->cids.p[0].seq == 1);
    CHECK(q->retire.n == 1 && !q->retire.p[0]);
    quic_run(c);
    for (int next; (next = source(sink, id));)
        last = next;
    CHECK(!q->retire.n && last == from && !memcmp(id, "newpath!", 8));
    q->may_move = false;
    on_frames(q, QS_APP, c->fd, 5, S("\x18\2\0\x08thirdone0123456789abcdef"));
    quic_move(q);
    CHECK(q->new_fd < 0);
    kit_close(c);
    close(sink);
}

/**
 * Keep a packet that comes in one datagram with the end of the handshake until HTTP/3 is there: it
 * mostly has the settings of the server.
 * @param n (Net*)
 * @return (void)
 */
static void test_joined(Net* n) {
    static const char key[32];
    int port, sink = udp_socket(&port);
    Group g    = {.host = S("localhost"), .port = 443, .tls = true};
    Conn* c    = kit_open(n, &g, port);
    Quic* q    = c->q;
    QuicKeys k = {0};
    Buf p      = {0};
    u8 mask[5];
    buf_put(&p, "\x40\1\x0a\3\5\0\4\2\6\x32\0\0\0\0\0\0\0\0\0\0", 20);
    buf_reserve(&p, QUIC_TAG);
    CHECK(quic_keys_set(&k, 0x1301, str_n(key, sizeof key), true));
    CHECK(quic_seal(&k, 1, str_n(p.p, 2), (u8*)p.p + 2, p.n - 2));
    p.n += QUIC_TAG;
    CHECK(quic_mask(&k, (u8*)p.p + 5, mask));
    p.p[0] = (char)(p.p[0] ^ (mask[0] & 0x1f));
    p.p[1] = (char)(p.p[1] ^ mask[1]);
    CHECK(quic_keys_set(&q->rx[QK_APP], 0x1301, str_n(key, sizeof key), false));
    CHECK(quic_keys_set(&q->tx[QK_APP], 0x1301, str_n(key, sizeof key), true));
    q->shook = q->heard = true;
    q->peer             = (QuicLimits){1 << 20, 1 << 18, 1 << 18, 100, 3};
    on_datagram(q, (u8*)p.p, p.n, c->fd);
    CHECK(q->parked.n == 1 && !q->peer_uni);
    on_shook(q);
    CHECK(!c->dead && !q->parked.n && q->peer_uni == 1 && quic_find(q, 3) && quic_find(q, 3)->ud);
    quic_keys_free(&k);
    buf_free(&p);
    kit_close(c);
    close(sink);
}

/**
 * Begin again with the token of a Retry packet, but not with one that leaves no room for a hello.
 * @param n (Net*)
 * @return (void)
 */
static void test_retry(Net* n) {
    static const u8 key[]    = {0xbe, 0x0c, 0x69, 0x0b, 0x9f, 0x66, 0x57, 0x5a,
                                0x1d, 0x76, 0x6b, 0x54, 0xe3, 0x68, 0xc8, 0x4e};
    static const u8 nonce[]  = {0x46, 0x15, 0x99, 0xd3, 0x5d, 0x63,
                                0x2b, 0xf2, 0x23, 0x98, 0x25, 0xbb};
    static const int sizes[] = {80, 512, 513, 1200, 1300};
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
        int port, sink = udp_socket(&port), len;
        Group g = {.host = S("localhost"), .port = 443, .tls = true};
        Conn* c = kit_open(n, &g, port);
        u8 d[2048], id[8];
        Buf p = {0};
        while (source(sink, id)) {
        }
        buf_putc(&p, 8);
        buf_puts(&p, c->q->first_dcid);
        buf_put(&p, "\xf0\0\0\0\1\0\4over", 11);
        for (int k = 0; k < sizes[i]; k++)
            buf_putc(&p, (char)k);
        buf_reserve(&p, QUIC_TAG);
        EVP_CIPHER_CTX* e = EVP_CIPHER_CTX_new();
        CHECK(EVP_EncryptInit_ex(e, EVP_aes_128_gcm(), NULL, key, nonce) == 1 &&
              EVP_EncryptUpdate(e, NULL, &len, (u8*)p.p, (int)p.n) == 1 &&
              EVP_EncryptFinal_ex(e, d, &len) == 1 &&
              EVP_CIPHER_CTX_ctrl(e, EVP_CTRL_AEAD_GET_TAG, QUIC_TAG, p.p + p.n) == 1);
        EVP_CIPHER_CTX_free(e);
        on_datagram(c->q, (u8*)p.p + 9, p.n + QUIC_TAG - 9, c->fd);
        CHECK(c->dead == (sizes[i] > 512));
        quic_run(c);
        int packets = 0;
        for (ssize_t got; poll(&(struct pollfd){sink, POLLIN, 0}, 1, 200) > 0 &&
                          (got = recv(sink, d, sizeof d, 0)) > 0;
             packets++) {
            QuicHead h;
            CHECK(got == 1250 && quic_head(str_n((char*)d, (size_t)got), 0, &h));
            CHECK_STR(h.dcid, S("over"));
            CHECK(h.token.n == (size_t)sizes[i]);
        }
        CHECK(c->dead ? !packets : packets >= 2 && packets <= 4);
        buf_free(&p);
        kit_close(c);
        close(sink);
    }
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    signal(SIGPIPE, SIG_IGN);
    Net* n = kit_net();
    test_keys();
    test_headers();
    test_look(n);
    test_early(n);
    test_move(n);
    test_joined(n);
    test_retry(n);
    kit_net_free(n);
    TEST_DONE();
}
