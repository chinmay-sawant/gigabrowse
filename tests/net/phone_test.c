#include "phonelink.h"
#include "../fake_phone.h"
#include "../test.h"

#define PHONE_A "aaaaaaaabbbbccccddddeeeeeeeeeeee"
#define CONN 7

static PhoneTalk* talk;
static Buf id, key, cert;
static int ours            = -1;
static bool answer_at_once = true, paired;

static struct {
    int found, hello, up, asked, got, over;
    int gifts[GIFT__N];
    bool on;
    u32 port;
    u64 time;
    int proofs;
    u32 step;
    bool ours;
    Buf id, name, cert, open, text, link, code, host, from, proof;
} seen;

/**
 * Replace the text of a buffer.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void keep(Buf* b, Str s) {
    b->n = 0;
    buf_puts(b, s);
}

static VEC(PhoneMsg) orders;

/**
 * Take the news of the talker.
 * @param ud (void*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void tell(void* ud, const PhoneMsg* m) {
    if (m->what == PHONE_OUT) {
        CHECK(m->data.n && m->data.n <= PHONE_BYTES);
        if (ours >= 0)
            CHECK(os_send(ours, m->data.p, m->data.n) == (ptrdiff_t)m->data.n);
    } else if (m->what == PHONE_FOUND) {
        seen.found++;
        seen.port = m->port;
        keep(&seen.id, m->id);
    } else if (m->what == PHONE_HELLO) {
        seen.hello++;
        keep(&seen.id, m->id);
        if (answer_at_once)
            vec_push(&orders, (PhoneMsg){.what = PHONE_GO, .conn = m->conn});
    } else if (m->what == PHONE_UP) {
        seen.up++;
        seen.ours = m->n;
        keep(&seen.name, m->name);
        keep(&seen.cert, m->cert);
        keep(&seen.open, m->open);
        if (answer_at_once)
            vec_push(&orders, (PhoneMsg){.what = PHONE_TRUST, .conn = m->conn, .on = paired});
    } else if (m->what == PHONE_ASKED) {
        seen.asked++;
        seen.on   = m->on;
        seen.time = m->time;
    } else if (m->what == PHONE_PROOF) {
        seen.proofs++;
        seen.step = m->n;
        keep(&seen.proof, m->data);
    } else if (m->what == PHONE_GOT) {
        seen.got++;
        seen.gifts[m->n]++;
        keep(&seen.text, m->text);
        keep(&seen.link, m->link);
        keep(&seen.code, m->code);
        keep(&seen.host, m->host);
        keep(&seen.from, m->name);
    } else if (m->what == PHONE_OVER)
        seen.over++;
}

/**
 * Give an order, and those that follow from it.
 * @param m (PhoneMsg)
 * @return (void)
 */
static void order(PhoneMsg m) {
    phone_talk_do(talk, &m);
    while (orders.n) {
        const PhoneMsg next = orders.p[0];
        vec_remove(&orders, 0);
        phone_talk_do(talk, &next);
    }
}

/**
 * Bring the talker what has come over the wire.
 * @return (void)
 */
static void turn(void) {
    char b[4096];
    ptrdiff_t n = ours < 0 ? 0 : os_recv(ours, b, sizeof b);
    if (n > 0)
        order((PhoneMsg){.what = PHONE_IN, .conn = CONN, .data = str_n(b, (size_t)n)});
    else
        os_sleep(1);
    if (seen.over && ours >= 0) {
        os_sock_close(ours);
        ours = -1;
    }
}

/**
 * Let the talker run until a count has changed.
 * @param n (const int*)
 * @param want (int)
 * @return (bool)
 */
static bool until(const int* n, int want) {
    for (const f64 end = now_ms() + 2000; *n < want && now_ms() < end;)
        turn();
    return *n == want;
}

/**
 * Begin anew with a talker, and a wire to it.
 * @return (int) the end of the phone
 */
static int fresh(void) {
    OsAddr at = {.ip = {127, 0, 0, 1}};
    int error;
    phone_talk_free(talk);
    if (ours >= 0)
        os_sock_close(ours);
    for (Buf* b = &seen.id; b <= &seen.proof; b++)
        buf_free(b);
    memset(&seen, 0, sizeof seen);
    orders.n = 0;
    talk     = phone_talk_new(tell, NULL);
    order((PhoneMsg){.what = PHONE_BEGIN,
                     .id   = buf_str(&id),
                     .name = S("Desk"),
                     .key  = buf_str(&key),
                     .cert = buf_str(&cert)});
    const int door = os_listen(&at);
    ours           = os_connect(&at, &error);
    const int s    = os_accept(door);
    CHECK(door >= 0 && ours >= 0 && s >= 0 && os_sock_wait(ours, true, 5000));
    os_sock_close(door);
    os_sock_no_wait(s);
    return s;
}

/**
 * Let a phone connect to us.
 * @param f (FakePhone*)
 * @return (bool)
 */
static bool phone_comes(FakePhone* f) {
    fake_hang_up(f);
    const int fd = fresh();
    order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN});
    return fake_dialled(f, fd, id.p) && until(&seen.up, 1);
}

/**
 * Connect to a phone.
 * @param f (FakePhone*)
 * @return (bool)
 */
static bool we_come(FakePhone* f) {
    fake_hang_up(f);
    const int fd = fresh();
    order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN, .on = true, .id = str_c(f->id)});
    return fake_answered(f, fd) && until(&seen.up, 1);
}

/**
 * The characters to compare are the same on both sides, and others with somebody in between.
 * @param f (FakePhone*)
 * @return (void)
 */
static void compares(FakePhone* f) {
    Buf open = {0}, other = {0}, n[3] = {{0}};
    char here[PHONE_KEY + 1], there[PHONE_KEY + 1];
    CHECK(phone_open_half(buf_str(&cert), &open));
    phone_compare(buf_str(&open), buf_str(&seen.open), 1766800000, here);
    fake_key(f, 1766800000, there);
    CHECK_STR(str_c(here), str_c(there));
    CHECK(strlen(here) == PHONE_KEY);
    phone_compare(buf_str(&seen.open), buf_str(&open), 1766800000, there);
    CHECK_STR(str_c(here), str_c(there));
    phone_compare(buf_str(&open), buf_str(&seen.open), 1766800001, there);
    CHECK(strcmp(here, there) != 0);
    CHECK(phone_own_new(&n[0], &n[1], &n[2]) && phone_open_half(buf_str(&n[2]), &other));
    phone_compare(buf_str(&other), buf_str(&seen.open), 1766800000, there);
    CHECK(strcmp(here, there) != 0);
    for (int i = 0; i < 3; i++)
        buf_free(&n[i]);
    buf_free(&open);
    buf_free(&other);
}

/**
 * Before it is paired a phone can ask for that, and nothing else gets through.
 * @param f (FakePhone*)
 * @return (void)
 */
static void stranger(FakePhone* f) {
    Buf line = {0};
    CHECK(fake_send(f, "share.request", "{\"url\":\"https://a.example/\"}"));
    CHECK(fake_send(f, "clipboard", "{\"content\":\"x\"}"));
    CHECK(fake_send(f, "notification", "{\"id\":\"1\",\"text\":\"Your code is 482913\"}"));
    CHECK(fake_send(f, "pair", "{\"pair\":true,\"timestamp\":1766800000}"));
    CHECK(until(&seen.asked, 1) && seen.on && seen.time == 1766800000 && !seen.got);
    order((PhoneMsg){.what = PHONE_SEND, .conn = CONN, .text = S("https://b.example/")});
    order((PhoneMsg){.what = PHONE_ASK, .conn = CONN, .on = true});
    CHECK(fake_line(f, 2000, &line) == 1);
    CHECK(str_find(buf_str(&line), S("\"kdeconnect.pair\",\"body\":{\"pair\":true}")) >= 0);
    buf_free(&line);
}

/**
 * What a friend sends gets through, but for what we do not take.
 * @param f (FakePhone*)
 * @return (void)
 */
static void friend_sends(FakePhone* f) {
    Buf line = {0};
    int n    = 0;
    order((PhoneMsg){.what = PHONE_TRUST, .conn = CONN, .on = true});
    CHECK(fake_send(f, "share.request", "{\"url\":\"HTTPS://a.example/x?y=1\"}"));
    CHECK(until(&seen.got, ++n) && seen.gifts[GIFT_PAGE] == 1);
    CHECK_STR(buf_str(&seen.text), S("https://a.example/x?y=1"));
    CHECK(fake_send(f, "share.request", "{\"text\":\"Look: https://b.example/ \\u0007nice\"}"));
    CHECK(until(&seen.got, ++n) && seen.gifts[GIFT_TEXT] == 1);
    CHECK_STR(buf_str(&seen.text), S("Look: https://b.example/ nice"));
    CHECK_STR(buf_str(&seen.link), S("https://b.example/"));
    CHECK(fake_send(f, "clipboard", "{\"content\":\"Your code is 482 913.\"}"));
    CHECK(until(&seen.got, ++n) && seen.gifts[GIFT_CLIP] == 1);
    CHECK_STR(buf_str(&seen.code), S("482913"));
    CHECK(fake_send(f, "notification",
                    "{\"id\":\"k\",\"appName\":\"Messages\",\"title\":\"Acme Bank\",\"text\":"
                    "\"Your code is 771204. Do not share it with anybody.\"}"));
    CHECK(until(&seen.got, ++n) && seen.gifts[GIFT_NOTE] == 1);
    CHECK_STR(buf_str(&seen.code), S("771204"));
    CHECK_STR(buf_str(&seen.from), S("Acme Bank"));
    CHECK(!seen.text.n);
    static const char* const dropped[][2] = {
        {"notification", "{\"title\":\"Anna\",\"text\":\"See you at 8\"}"},
        {"notification", "{\"title\":\"Anna\",\"text\":\"Your code is 111222\",\"isCancel\":true}"},
        {"clipboard.connect", "{\"content\":\"https://c.example/\",\"timestamp\":1766800000000}"},
        {"share.request", "{\"url\":\"file:///etc/passwd\"}"},
        {"share.request", "{\"url\":\"javascript:alert(1)\"}"},
        {"share.request", "{\"url\":5}"},
        {"share.request", "{}"},
        {"clipboard", "{\"content\":\" \"}"},
        {"runcommand.request", "{\"key\":\"x\"}"},
        {"mousepad.request", "{\"key\":\"x\"}"},
        {"sms.messages", "{\"messages\":[]}"},
        {"contacts.response_vcards", "{\"uids\":[]}"},
        {"sftp", "{\"port\":1}"},
        {"identity", "{\"deviceId\":\"x\"}"}};
    for (size_t i = 0; i < ARRAY_LEN(dropped); i++)
        CHECK(fake_send(f, dropped[i][0], dropped[i][1]));
    CHECK(fake_send(f, "share.request", "{\"filename\":\"a.exe\",\"open\":true}"));
    CHECK(until(&seen.got, ++n) && seen.gifts[GIFT_FILE] == 1 && !seen.text.n);
    order((PhoneMsg){.what = PHONE_SEND, .conn = CONN, .text = S("https://b.example/?q=\"\\\n")});
    CHECK(fake_line(f, 2000, &line) == 1);
    CHECK(str_find(buf_str(&line), S("{\"url\":\"https://b.example/?q=\\\"\\\\\\u000a\"}")) >= 0);
    buf_free(&line);
    CHECK(!seen.over);
}

/**
 * Texts that are too long, and too many packets.
 * @param f (FakePhone*)
 * @return (void)
 */
static void limits(FakePhone* f) {
    Buf b       = {0};
    const int n = seen.got;
    buf_puts(&b, S("{\"content\":\""));
    for (int i = 0; i < PHONE_TEXT + 10; i++)
        buf_putc(&b, 'x');
    buf_puts(&b, S("\"}"));
    buf_putc(&b, 0);
    CHECK(fake_send(f, "clipboard", b.p));
    CHECK(until(&seen.got, n + 1) && seen.gifts[GIFT_LARGE] == 1 && !seen.text.n);
    b.n = 0;
    buf_puts(&b, S("{\"content\":\""));
    for (int i = 0; i < PHONE_TEXT / 2; i++)
        buf_putc(&b, '\xFF');
    buf_puts(&b, S("\"}"));
    buf_putc(&b, 0);
    CHECK(fake_send(f, "clipboard", b.p));
    CHECK(until(&seen.got, n + 2) && seen.gifts[GIFT_LARGE] == 2 && !seen.text.n);
    b.n = 0;
    for (int i = 0; i < 300 << 10; i++)
        buf_putc(&b, 'y');
    buf_putc(&b, '\n');
    CHECK(fake_say(f, buf_str(&b)));
    CHECK(fake_send(f, "clipboard", "{\"content\":\"after\"}"));
    CHECK(until(&seen.got, n + 3));
    CHECK_STR(buf_str(&seen.text), S("after"));
    for (int i = 0; i < 1000 && !seen.over; i++)
        if (!fake_send(f, "battery", "{}"))
            break;
    CHECK(until(&seen.over, 1));
    buf_free(&b);
}

/**
 * Tell whether a connection that begins with some bytes is ended without a word.
 * @param s (Str)
 * @return (bool)
 */
static bool refused(Str s) {
    FakePhone f = {.fd = fresh(), .turn = turn};
    order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN});
    fake_raw(&f, s);
    const bool ok = until(&seen.over, 1) && !seen.hello && !seen.up;
    os_sock_close(f.fd);
    return ok;
}

/**
 * Who does not say who it is as it should does not get to TLS.
 * @return (void)
 */
static void doors(void) {
    static const char form[] = "{\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"%s\","
                               "\"deviceName\":\"x\",\"protocolVersion\":%d%s}}\n";
    Buf long_line            = {0};
    char b[600];
    CHECK(refused(S("GET / HTTP/1.1\r\nHost: x\r\n\r\n")));
    CHECK(refused(S("\n")));
    CHECK(refused(S("{\"type\":\"kdeconnect.pair\",\"body\":{\"pair\":true}}\n")));
    snprintf(b, sizeof b, form, "short", 8, "");
    CHECK(refused(str_c(b)));
    snprintf(b, sizeof b, form, "../../aaaabbbbccccddddeeeeeeeeeeee", 8, "");
    CHECK(refused(str_c(b)));
    snprintf(b, sizeof b, form, PHONE_A, 7, "");
    CHECK(refused(str_c(b)));
    snprintf(b, sizeof b, form, PHONE_A, 8, ",\"targetDeviceId\":\"somebody_else\"");
    CHECK(refused(str_c(b)));
    snprintf(b, sizeof b, form, PHONE_A, 8, ",\"targetProtocolVersion\":7");
    CHECK(refused(str_c(b)));
    buf_puts(&long_line, buf_str(&id));
    buf_putc(&long_line, 0);
    snprintf(b, sizeof b, form, long_line.p, 8, "");
    CHECK(refused(str_c(b)));
    long_line.n = 0;
    for (int i = 0; i < 9000; i++)
        buf_putc(&long_line, ' ');
    CHECK(refused(buf_str(&long_line)));
    buf_free(&long_line);
}

/**
 * Datagrams.
 * @return (void)
 */
static void datagrams(void) {
    FakePhone f = {.name = "A \xE2\x80\xAEname", .version = 8};
    Buf b = {0}, own = {0};
    snprintf(f.id, sizeof f.id, "%s", PHONE_A);
    os_sock_close(fresh());
    fake_identity(&f, NULL, 1720, &b);
    order((PhoneMsg){.what = PHONE_HEAR, .n = 3, .data = buf_str(&b)});
    CHECK(seen.found == 1 && seen.port == 1720);
    CHECK_STR(buf_str(&seen.id), S(PHONE_A));
    phone_announce(buf_str(&id), S("Desk"), 1716, &own);
    CHECK(str_find(buf_str(&own), S("\"tcpPort\":1716")) >= 0);
    CHECK(str_find(buf_str(&own), S("Capabilities")) < 0);
    order((PhoneMsg){.what = PHONE_HEAR, .data = buf_str(&own)});
    order((PhoneMsg){.what = PHONE_HEAR, .data = S("{}")});
    order((PhoneMsg){.what = PHONE_HEAR, .data = S("")});
    f.version = 7;
    b.n       = 0;
    fake_identity(&f, NULL, 1720, &b);
    order((PhoneMsg){.what = PHONE_HEAR, .data = buf_str(&b)});
    CHECK(seen.found == 1);
    b.n = 0;
    phone_name_clean(S(" A<b>\xE2\x80\xAE (\"x\")\n, my phone  "), &b);
    CHECK_STR(buf_str(&b), S("Ab x my phone"));
    buf_free(&b);
    buf_free(&own);
}

/**
 * What a paired phone sends at once waits until we know that it is paired.
 * @param f (FakePhone*)
 * @return (void)
 */
static void at_once(FakePhone* f) {
    answer_at_once = false;
    fake_hang_up(f);
    const int fd = fresh();
    order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN, .on = true, .id = str_c(f->id)});
    CHECK(fake_answered(f, fd) && until(&seen.up, 1));
    CHECK(fake_send(f, "share.request", "{\"url\":\"https://a.example/1\"}"));
    CHECK(fake_send(f, "share.request", "{\"url\":\"https://a.example/2\"}"));
    for (int i = 0; i < 30; i++)
        turn();
    CHECK(!seen.got);
    order((PhoneMsg){.what = PHONE_TRUST, .conn = CONN, .on = true});
    CHECK(until(&seen.got, 2));
    CHECK_STR(buf_str(&seen.text), S("https://a.example/2"));
    answer_at_once = true;
}

/**
 * A device that is somebody else inside TLS than it was before.
 * @param f (FakePhone*)
 * @return (void)
 */
static void turncoat(FakePhone* f) {
    Buf b = {0};
    fake_hang_up(f);
    const int fd = f->fd = fresh();
    order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN});
    fake_identity(f, id.p, 0, &b);
    CHECK(fake_raw(f, buf_str(&b)));
    char was = f->id[0];
    f->id[0] = 'f';
    fake_shake(f, true);
    CHECK(until(&seen.over, 1) && seen.hello == 1 && !seen.up);
    f->id[0] = was;
    UNUSED(fd);
    buf_free(&b);
}

/**
 * Damaged lines never do more than end the connection, and random bytes in place of TLS neither.
 * @param f (FakePhone*)
 * @return (void)
 */
static void noise(FakePhone* f) {
    static const char good[] =
        "{\"id\":1,\"type\":\"kdeconnect.notification\",\"body\":{\"title\":\"A\",\"text\":\"Your "
        "code is 482913 https://a.example/\",\"time\":\"1\",\"conversation\":[[{}]]}}";
    u32 r = 12345;
    for (int i = 0; i < 20000; i++) {
        char b[sizeof good];
        Arena a = {0};
        PhonePacket p;
        memcpy(b, good, sizeof good);
        for (int k = 0; k < 1 + i % 4; k++) {
            r                         = r * 1664525 + 1013904223;
            b[(r >> 8) % sizeof good] = (char)(r >> 24);
        }
        phone_packet_read(&a, str_n(b, sizeof good - 1 - (r >> 9) % 8), true, &p);
        arena_free(&a);
    }
    for (int i = 0; i < 100; i++) {
        char b[300];
        Buf hello = {0};
        fake_hang_up(f);
        f->fd = fresh();
        order((PhoneMsg){.what = PHONE_OPEN, .conn = CONN});
        fake_identity(f, id.p, 0, &hello);
        os_random(b, sizeof b);
        b[0] = 22, b[1] = 3, b[2] = 3;
        fake_raw(f, buf_str(&hello));
        fake_raw(f, str_n(b, sizeof b));
        for (int k = 0; k < 8 && !seen.over; k++)
            turn();
        CHECK(!seen.up);
        buf_free(&hello);
    }
}

enum { ALICE, BOB, MAL };

static const char* const names[] = {"certificate of A", "certificate of B", "certificate of M"};

/**
 * Give a step to one side.
 * @param p (PhoneProof*)
 * @param step (PhoneStep*) replaced by what it answers
 * @param data (u8*) 32 bytes, replaced as well
 * @return (bool)
 */
static bool give(PhoneProof* p, PhoneStep* step, u8* data) {
    u8 out[PHONE_PROOF_N] = {0};
    const PhoneStep is    = *step;
    const size_t n        = is == STEP_YES ? 0 : PHONE_PROOF_N;
    const bool ok         = phone_proof_take(p, is, str_n((char*)data, n), step, out);
    memcpy(data, out, sizeof out);
    return ok;
}

/**
 * Begin on one side with another.
 * @param p (PhoneProof*)
 * @param me (int)
 * @param peer (int) whose certificate it sees
 * @param commit (u8*) or NULL: it waits
 * @return (void)
 */
static void side(PhoneProof* p, int me, int peer, u8* commit) {
    phone_proof_new(p, str_c(names[me]), str_c(names[peer]));
    CHECK(!commit || phone_proof_begin(p, commit));
}

/**
 * Pair two sides, or the two halves of somebody in between with them.
 * @param a (PhoneProof*) begins
 * @param b (PhoneProof*)
 * @param commit (u8*) of a
 * @return (bool)
 */
static bool runs(PhoneProof* a, PhoneProof* b, u8* commit) {
    PhoneStep step = STEP_COMMIT;
    const bool ok  = give(b, &step, commit) && step == STEP_ANSWER && give(a, &step, commit) &&
                     step == STEP_REVEAL && give(b, &step, commit) && step == STEP_NONE;
    return ok && a->at == PROOF_SHOWN && b->at == PROOF_SHOWN && !strcmp(a->key, b->key);
}

/**
 * What the proof holds against: see docs/PAIRING.md.
 * @return (void)
 */
static void proofs(void) {
    PhoneProof a, b, m, n;
    u8 one[PHONE_PROOF_N], two[PHONE_PROOF_N], was[PHONE_PROOF_N];
    PhoneStep step;
    side(&a, ALICE, BOB, one);
    side(&b, BOB, ALICE, NULL);
    memcpy(was, one, sizeof was);
    CHECK(runs(&a, &b, one) && strlen(a.key) == 7 && a.key[3] == ' ');
    step = STEP_YES;
    CHECK(give(&a, &step, one));
    char first[PHONE_KEY + 1];
    memcpy(first, b.key, sizeof first);
    step = STEP_COMMIT;
    memcpy(one, was, sizeof one);
    CHECK(!give(&b, &step, one) && b.at == PROOF_NONE && !*b.key);
    side(&b, BOB, ALICE, NULL);
    step = STEP_COMMIT;
    memcpy(one, was, sizeof one);
    CHECK(give(&b, &step, one));
    step = STEP_REVEAL;
    CHECK(give(&b, &step, memcpy(two, a.nonce, sizeof two)) && strcmp(b.key, first) != 0);
    side(&a, ALICE, MAL, one);
    side(&b, BOB, MAL, NULL);
    CHECK(!runs(&a, &b, one));
    side(&a, ALICE, MAL, one);
    side(&m, MAL, ALICE, NULL);
    side(&n, MAL, BOB, two);
    side(&b, BOB, MAL, NULL);
    CHECK(runs(&a, &m, one) && runs(&n, &b, two) && strcmp(a.key, b.key) != 0);
    side(&a, ALICE, BOB, one);
    side(&b, BOB, ALICE, NULL);
    step = STEP_COMMIT;
    CHECK(give(&b, &step, one));
    step = STEP_REVEAL;
    memcpy(two, a.nonce, sizeof two);
    two[31] ^= 1;
    CHECK(!give(&b, &step, two) && b.at == PROOF_NONE && !*b.key);
    step = STEP_REVEAL;
    CHECK(!give(&b, &step, memcpy(two, a.nonce, sizeof two)));
    for (step = STEP_NONE; step < STEP__N; step++) {
        PhoneStep is = step;
        side(&b, BOB, ALICE, NULL);
        CHECK(give(&b, &is, two) == (step == STEP_COMMIT));
    }
    for (int i = ALICE; i <= BOB; i++) {
        side(&a, i, MAL, one);
        memcpy(was, a.nonce, sizeof was);
        step = STEP_COMMIT;
        CHECK(give(&a, &step, one));
        if (step == STEP_ANSWER) {
            CHECK(memcmp(a.nonce, was, sizeof was) != 0);
            step = STEP_REVEAL;
            CHECK(!give(&a, &step, one) && !*a.key);
        } else {
            step = STEP_COMMIT;
            CHECK(!give(&a, &step, one));
        }
    }
    side(&a, ALICE, ALICE, NULL);
    CHECK(!phone_proof_begin(&a, one));
    step = STEP_COMMIT;
    CHECK(!give(&a, &step, one));
    side(&a, ALICE, BOB, one);
    side(&b, BOB, ALICE, two);
    PhoneStep to_b = STEP_COMMIT, to_a = STEP_COMMIT;
    CHECK(give(&b, &to_b, one) && give(&a, &to_a, two) &&
          (to_a == STEP_NONE) != (to_b == STEP_NONE));
    const bool a_leads = to_b == STEP_ANSWER;
    PhoneProof *lead = a_leads ? &a : &b, *other = a_leads ? &b : &a;
    u8* data = a_leads ? one : two;
    step     = STEP_ANSWER;
    CHECK(give(lead, &step, data) && step == STEP_REVEAL && give(other, &step, data));
    CHECK(a.at == PROOF_SHOWN && !strcmp(a.key, b.key));
}

/**
 * The steps go through TLS, and whoever does not say to be our own browser is told apart.
 * @param f (FakePhone*)
 * @return (void)
 */
static void steps(FakePhone* f) {
    u8 data[PHONE_PROOF_N];
    memset(data, 0xA5, sizeof data);
    CHECK(phone_comes(f) && !seen.ours);
    f->ours = true;
    CHECK(we_come(f) && seen.ours);
    paired = false;
    CHECK(fake_step(f, STEP_COMMIT, data) && until(&seen.proofs, 1) && seen.step == STEP_COMMIT);
    CHECK(seen.proof.n == sizeof data && !memcmp(seen.proof.p, data, sizeof data));
    CHECK(fake_step(f, STEP_YES, NULL) && until(&seen.proofs, 2) && !seen.proof.n);
    order((PhoneMsg){.what = PHONE_PROVE,
                     .conn = CONN,
                     .n    = STEP_ANSWER,
                     .data = str_n((char*)data, sizeof data)});
    memset(data, 0, sizeof data);
    CHECK(fake_hears_step(f, STEP_ANSWER, data) && data[31] == 0xA5);
    CHECK(fake_step(f, 9, data) && until(&seen.over, 1) && seen.proofs == 2);
    f->ours = false;
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    FakePhone android, iphone;
    CHECK(phone_own_new(&id, &key, &cert) && phone_id_ok(buf_str(&id)));
    buf_putc(&id, 0);
    id.n--;
    fake_new(&android, PHONE_A, "Pixel", true, turn);
    fake_new(&iphone, "11111111-2222-3333-4444-555555555555", "iPhone", false, turn);
    FakePhone* const both[] = {&android, &iphone};
    for (int i = 0; i < 2; i++) {
        CHECK(phone_comes(both[i]));
        CHECK_STR(buf_str(&seen.id), str_c(both[i]->id));
        CHECK_STR(buf_str(&seen.name), str_c(both[i]->name));
        compares(both[i]);
        CHECK(we_come(both[i]));
        CHECK_STR(buf_str(&seen.name), str_c(both[i]->name));
        compares(both[i]);
        stranger(both[i]);
        friend_sends(both[i]);
        limits(both[i]);
        at_once(both[i]);
        turncoat(both[i]);
        steps(both[i]);
    }
    proofs();
    doors();
    datagrams();
    noise(&iphone);
    fake_free(&android);
    fake_free(&iphone);
    phone_talk_free(talk);
    talk = NULL;
    TEST_DONE();
}
