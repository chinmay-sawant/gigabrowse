#include "../../src/shell/cbor.h"
#include "../../src/shell/keyrun.h"
#include "../test.h"
#include <openssl/x509.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK_INT(a, b)                                                                            \
    do {                                                                                           \
        const i64 x_ = (i64)(a), y_ = (i64)(b);                                                    \
        CHECK(x_ == y_);                                                                           \
        if (x_ != y_)                                                                              \
            fprintf(stderr, "  %s:%d got %lld, not %lld\n", __func__, __LINE__, (long long)x_,     \
                    (long long)y_);                                                                \
    } while (0)

typedef struct Finger {
    atomic_bool stop;
    const char* pins[4];
    int asked, left, touched, pick, offered;
} Finger;

/**
 * CtapUser.touch.
 * @param ud (void*)
 * @return (void)
 */
static void touch(void* ud) { ((Finger*)ud)->touched++; }

/**
 * CtapUser.pin.
 * @param ud (void*)
 * @param left (int)
 * @param wrong (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool pin(void* ud, int left, bool wrong, Buf* out) {
    Finger* f = ud;
    CHECK(wrong == (f->asked > 0));
    f->left = left;
    if (f->asked >= 4 || !f->pins[f->asked])
        return false;
    buf_puts(out, str_c(f->pins[f->asked++]));
    return true;
}

/**
 * CtapUser.pick.
 * @param ud (void*)
 * @param who (const AuthnAccount*)
 * @param n (int)
 * @return (int)
 */
static int pick(void* ud, const AuthnAccount* who, int n) {
    Finger* f  = ud;
    f->offered = n;
    CHECK(who[0].user.n > 0);
    return f->pick;
}

/**
 * Make a request for a new credential.
 * @param user (const char*)
 * @return (AuthnAsk)
 */
static AuthnAsk ask_create(const char* user) {
    return (AuthnAsk){.create     = true,
                      .origin     = S("https://login.example.com"),
                      .rp         = S("example.com"),
                      .rp_name    = S("Example"),
                      .challenge  = S("0123456789abcdef"),
                      .user       = str_c(user),
                      .user_name  = str_c(user),
                      .user_shown = S("Somebody"),
                      .algs       = {-7, -257},
                      .nalgs      = 2,
                      .verify     = WISH_MAYBE};
}

/**
 * Make a request to sign in.
 * @param id (Str) p NULL: any
 * @return (AuthnAsk) with a list to be freed
 */
static AuthnAsk ask_get(Str id) {
    AuthnAsk a = {.origin    = S("https://example.com"),
                  .rp        = S("example.com"),
                  .challenge = S("xyz"),
                  .verify    = WISH_MAYBE};
    if (id.p)
        vec_push(&a.ids, (AuthnId){id, 0});
    return a;
}

/**
 * Have a key do a request.
 * @param k (SoftKey*)
 * @param a (const AuthnAsk*)
 * @param f (Finger*)
 * @param out (AuthnAnswer*)
 * @return (CtapEnd)
 */
static CtapEnd run(SoftKey* k, const AuthnAsk* a, Finger* f, AuthnAnswer* out) {
    u8 hash[32];
    Buf client          = {0};
    const CtapUser user = {f, &f->stop, touch, NULL, pin, pick};
    const CtapPort port = soft_port(k);
    *out                = (AuthnAnswer){0};
    authn_client_data(a, &client);
    sha256(buf_str(&client), hash);
    const CtapEnd end = ctap_run(&port, a, hash, &user, out);
    out->client       = arena_str(&out->mem, buf_str(&client));
    port.close(port.ud);
    buf_free(&client);
    return end;
}

/**
 * Check a signature as a site does.
 * @param made (const AuthnAnswer*) of create
 * @param got (const AuthnAnswer*) of get
 * @return (bool)
 */
static bool verifies(const AuthnAnswer* made, const AuthnAnswer* got) {
    const u8* p   = (const u8*)made->spki.p;
    EVP_PKEY* key = d2i_PUBKEY(NULL, &p, (long)made->spki.n);
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    u8 hash[32];
    sha256(got->client, hash);
    const bool ok = key && EVP_DigestVerifyInit(m, NULL, EVP_sha256(), NULL, key) == 1 &&
                    EVP_DigestVerifyUpdate(m, got->auth.p, got->auth.n) == 1 &&
                    EVP_DigestVerifyUpdate(m, hash, sizeof hash) == 1 &&
                    EVP_DigestVerifyFinal(m, (const u8*)got->sig.p, got->sig.n) == 1;
    EVP_MD_CTX_free(m);
    EVP_PKEY_free(key);
    return ok;
}

/**
 * CBOR: what is written is read, damaged and hostile input is refused.
 * @return (void)
 */
static void test_cbor(void) {
    Buf b = {0};
    cbor_map(&b, 3);
    cbor_int(&b, 1);
    cbor_int(&b, -257);
    cbor_int(&b, -3);
    cbor_bytes(&b, S("abc"));
    cbor_text(&b, "name");
    cbor_bool(&b, true);
    const Cbor m = cbor_read(buf_str(&b));
    CHECK(m.kind == CB_MAP && m.n == 3);
    CHECK_INT(cbor_get(&m, 1).n, -257);
    CHECK_STR(cbor_get(&m, -3).s, S("abc"));
    CHECK(cbor_true(&m, "name"));
    CHECK_INT(cbor_get(&m, 7).kind, CB_NONE);
    for (size_t n = 0; n < b.n; n++)
        CHECK_INT(cbor_read(str_n(b.p, n)).kind, CB_NONE);
    b.n = 0;
    cbor_int(&b, 70000);
    CHECK_INT(cbor_read(buf_str(&b)).n, 70000);
    b.n = 0;
    for (int i = 0; i < 100; i++)
        cbor_array(&b, 1);
    CHECK_INT(cbor_read(buf_str(&b)).kind, CB_NONE);
    CHECK_INT(cbor_read(S("\x9b\x7f\xff\xff\xff\xff\xff\xff\xff")).kind, CB_NONE);
    CHECK_INT(cbor_read(S("\x5b\xff\xff\xff\xff\xff\xff\xff\xff")).kind, CB_NONE);
    CHECK_INT(cbor_read(S("\x9f\x01\xff")).kind, CB_NONE);
    buf_free(&b);
}

/**
 * Keys without a PIN: make, sign in with and without a list, refuse to make again.
 * @param kind (SoftKind)
 * @return (void)
 */
static void test_plain(SoftKind kind) {
    SoftKey* k = soft_new(kind);
    k->store   = kind != SOFT_U2F;
    Finger f   = {0};
    AuthnAnswer made, got;
    AuthnAsk a = ask_create("one");
    CHECK_INT(run(k, &a, &f, &made), CTAP_DONE);
    CHECK_INT(made.alg, -7);
    CHECK_INT(made.spki.n, 91);
    CHECK_INT(made.resident, kind == SOFT_CTAP2 ? -1 : 0);
    CHECK(made.id.n == 32 && made.object.n > made.auth.n);
    CHECK((made.make.n > 0) == (kind != SOFT_U2F));
    AuthnAsk g = ask_get(made.id);
    CHECK_INT(run(k, &g, &f, &got), CTAP_DONE);
    CHECK_STR(got.id, made.id);
    CHECK(verifies(&made, &got));
    got.client = S("{}");
    CHECK(!verifies(&made, &got));
    authn_answer_free(&got);
    g.ids.p[0].id = S("a credential of another key");
    CHECK_INT(run(k, &g, &f, &got), CTAP_NOT_HERE);
    authn_answer_free(&got);
    vec_free(&g.ids);
    g = ask_get((Str){0});
    CHECK_INT(run(k, &g, &f, &got), CTAP_NOT_HERE);
    authn_answer_free(&got);
    for (int i = 0; i < 20; i++)
        vec_push(&a.ids, (AuthnId){i == 17 ? made.id : S("somebody else's"), 0});
    CHECK_INT(run(k, &a, &f, &got), CTAP_KNOWN);
    authn_answer_free(&got);
    vec_free(&a.ids);
    a.resident = WISH_MUST;
    CHECK_INT(run(k, &a, &f, &got), kind == SOFT_U2F ? CTAP_UNFIT : CTAP_DONE);
    authn_answer_free(&got);
    a.resident = WISH_NONE;
    a.verify   = WISH_MUST;
    CHECK_INT(run(k, &a, &f, &got), kind == SOFT_U2F ? CTAP_UNFIT : CTAP_NO_PIN);
    authn_answer_free(&got);
    a.verify  = WISH_MAYBE;
    a.algs[0] = -257;
    a.nalgs   = 1;
    CHECK_INT(run(k, &a, &f, &got), CTAP_UNFIT);
    CHECK_INT(f.asked, 0);
    authn_answer_free(&got);
    authn_answer_free(&made);
    soft_free(k);
}

/**
 * PINs: right after a wrong one, given up, none set, too many wrong ones.
 * @param kind (SoftKind)
 * @return (void)
 */
static void test_pin(SoftKind kind) {
    SoftKey* k = soft_new(kind);
    k->store   = true;
    snprintf(k->pin, sizeof k->pin, "%s", "1234\xC3\xA4");
    Finger f = {.pins = {"0000", "1234\xC3\xA4"}};
    AuthnAnswer made, got;
    AuthData d;
    AuthnAsk a = ask_create("one");
    CHECK_INT(run(k, &a, &f, &made), CTAP_DONE);
    CHECK_INT(f.asked, 2);
    CHECK_INT(f.left, 7);
    CHECK(authdata_read(made.auth, &d) && (d.flags & AUTH_UV));
    AuthnAsk g = ask_get(made.id);
    g.verify   = WISH_MUST;
    f          = (Finger){.pins = {"1234\xC3\xA4"}};
    CHECK_INT(run(k, &g, &f, &got), CTAP_DONE);
    CHECK(verifies(&made, &got));
    CHECK(authdata_read(got.auth, &d) && (d.flags & AUTH_UV));
    authn_answer_free(&got);
    g.verify = WISH_NONE;
    f        = (Finger){0};
    CHECK_INT(run(k, &g, &f, &got), CTAP_DONE);
    CHECK(authdata_read(got.auth, &d) && !(d.flags & AUTH_UV));
    authn_answer_free(&got);
    g.verify = WISH_MUST;
    CHECK_INT(run(k, &g, &f, &got), CTAP_STOPPED);
    authn_answer_free(&got);
    f = (Finger){.pins = {"1", "2", "3", "4"}};
    CHECK_INT(run(k, &g, &f, &got), CTAP_PIN_PAUSED);
    CHECK_INT(k->tries, 5);
    authn_answer_free(&got);
    k->streak = 0;
    k->tries  = 1;
    f         = (Finger){.pins = {"1", "2", "3", "4"}};
    CHECK_INT(run(k, &g, &f, &got), CTAP_PIN_LOCKED);
    authn_answer_free(&got);
    vec_free(&g.ids);
    authn_answer_free(&made);
    soft_free(k);
}

/**
 * Accounts that the key finds by itself, and prf.
 * @param kind (SoftKind)
 * @return (void)
 */
static void test_accounts(SoftKind kind) {
    SoftKey* k = soft_new(kind);
    k->store = k->verifies = k->verified = k->prf = k->protect = true;
    Finger f                                                   = {.pick = 1};
    AuthnAnswer one, two, got, again;
    AuthnAsk a = ask_create("one");
    a.resident = WISH_MUST;
    a.prf      = true;
    a.protect  = 3;
    CHECK_INT(run(k, &a, &f, &one), CTAP_DONE);
    CHECK_INT(one.resident, 1);
    CHECK(one.prf_on);
    vec_push(&a.salts, (AuthnSalts){S(""), S("first"), S("second"), true});
    a.user = a.user_name = S("two");
    CHECK_INT(run(k, &a, &f, &two), CTAP_DONE);
    CHECK((two.prf_first.n == 32) == (kind == SOFT_CTAP21));
    AuthnAsk g = ask_get((Str){0});
    g.prf      = true;
    vec_push(&g.salts, (AuthnSalts){S(""), S("first"), S("second"), true});
    CHECK_INT(run(k, &g, &f, &got), CTAP_DONE);
    CHECK_INT(f.offered, 2);
    CHECK_STR(got.user, S("one"));
    CHECK(verifies(&one, &got));
    CHECK(got.prf_first.n == 32 && got.prf_second.n == 32);
    CHECK(!str_eq(got.prf_first, got.prf_second));
    vec_push(&g.ids, (AuthnId){one.id, 0});
    CHECK_INT(run(k, &g, &f, &again), CTAP_DONE);
    CHECK_STR(again.prf_first, got.prf_first);
    CHECK_STR(again.prf_second, got.prf_second);
    authn_answer_free(&again);
    g.rp = S("example.org");
    CHECK_INT(run(k, &g, &f, &again), CTAP_NOT_HERE);
    authn_answer_free(&again);
    k->verified = false;
    g.rp        = S("example.com");
    g.verify    = WISH_MUST;
    CHECK_INT(run(k, &g, &f, &again), CTAP_FAILED);
    authn_answer_free(&again);
    vec_free(&g.ids);
    vec_free(&g.salts);
    vec_free(&a.salts);
    authn_answer_free(&got);
    authn_answer_free(&one);
    authn_answer_free(&two);
    soft_free(k);
}

/**
 * U2F credentials under their old name, for a site that has moved on.
 * @return (void)
 */
static void test_appid(void) {
    static const char app[] = "https://example.com/u2f.json";
    SoftKey* k              = soft_new(SOFT_U2F);
    Finger f                = {0};
    AuthnAnswer got;
    CHECK(soft_add(k, S("old"), str_c(app), S(""), false, S(""), 5));
    AuthnAsk g = ask_get(S("old"));
    CHECK_INT(run(k, &g, &f, &got), CTAP_NOT_HERE);
    authn_answer_free(&got);
    g.appid = str_c(app);
    CHECK_INT(run(k, &g, &f, &got), CTAP_DONE);
    CHECK(got.used_appid);
    CHECK_INT((u8)got.auth.p[36], 6);
    authn_answer_free(&got);
    vec_free(&g.ids);
    AuthnAsk a = ask_create("one");
    a.appid    = str_c(app);
    vec_push(&a.ids, (AuthnId){S("old"), 0});
    CHECK_INT(run(k, &a, &f, &got), CTAP_KNOWN);
    authn_answer_free(&got);
    vec_free(&a.ids);
    soft_free(k);
}

/**
 * Wait until a run is in a state.
 * @param r (KeyRun*)
 * @param s (RunState)
 * @return (RunView)
 */
static RunView wait_for(KeyRun* r, RunState s) {
    RunView v = keyrun_look(r);
    for (int i = 0; i < 1000 && v.state != s; i++) {
        usleep(5000);
        v = keyrun_look(r);
    }
    CHECK_INT(v.state, s);
    return v;
}

/**
 * Runs on threads: two keys, a finger that comes late, one that never comes, a key that goes.
 * @return (void)
 */
static void test_runs(void) {
    AuthnAsk a      = ask_create("one");
    AuthnAnswer got = {0};
    KeyRun* r       = keyrun_start(&a);
    CHECK_INT(keyrun_look(r).state, RUN_WAITS);
    keyrun_stop(r);
    for (int i = 0; i < 2; i++) {
        soft_plugged[i]          = soft_new(i ? SOFT_CTAP21 : SOFT_U2F);
        soft_plugged[i]->touched = false;
    }
    r = keyrun_start(&a);
    wait_for(r, RUN_TOUCH);
    pthread_mutex_lock(&soft_plugged[1]->lock);
    soft_plugged[1]->touched = true;
    pthread_mutex_unlock(&soft_plugged[1]->lock);
    wait_for(r, RUN_DONE);
    keyrun_take(r, &got);
    CHECK(got.object.n && got.client.n);
    authn_answer_free(&got);
    keyrun_stop(r);
    pthread_mutex_lock(&soft_plugged[1]->lock);
    soft_plugged[1]->touched = false;
    pthread_mutex_unlock(&soft_plugged[1]->lock);
    r = keyrun_start(&a);
    wait_for(r, RUN_TOUCH);
    keyrun_stop(r);
    for (int i = 0; i < 2; i++) {
        soft_free(soft_plugged[i]);
        soft_plugged[i] = NULL;
    }
    SoftKey* k = soft_plugged[0] = soft_new(SOFT_CTAP2);
    snprintf(k->pin, sizeof k->pin, "%s", "4321");
    r = keyrun_start(&a);
    CHECK(!wait_for(r, RUN_PIN).wrong);
    keyrun_pin(r, S("1111"));
    usleep(20000);
    CHECK(wait_for(r, RUN_PIN).wrong);
    keyrun_pin(r, S("4321"));
    wait_for(r, RUN_DONE);
    keyrun_stop(r);
    k->touched = false;
    r          = keyrun_start(&a);
    wait_for(r, RUN_PIN);
    keyrun_pin(r, S("4321"));
    wait_for(r, RUN_TOUCH);
    pthread_mutex_lock(&k->lock);
    k->gone = true;
    pthread_mutex_unlock(&k->lock);
    wait_for(r, RUN_WAITS);
    keyrun_stop(r);
    soft_free(k);
    soft_plugged[0] = NULL;
}

/**
 * One key asks which account it is to be when another is touched: the names that the main thread
 * was given are still there to be read.
 * @return (void)
 */
static void test_faster(void) {
    AuthnAsk g = ask_get((Str){0});
    SoftKey* k[2];
    for (int i = 0; i < 2; i++) {
        k[i] = soft_plugged[i] = soft_new(SOFT_CTAP2);
        k[i]->store            = true;
        k[i]->touched          = !i;
        CHECK(soft_add(k[i], S("a"), g.rp, S("one"), true, S(""), 1));
    }
    CHECK(soft_add(k[0], S("b"), g.rp, S("two"), true, S(""), 1));
    KeyRun* r       = keyrun_start(&g);
    const RunView v = wait_for(r, RUN_PICK);
    CHECK_INT(v.n, 2);
    pthread_mutex_lock(&k[1]->lock);
    k[1]->touched = true;
    pthread_mutex_unlock(&k[1]->lock);
    wait_for(r, RUN_DONE);
    usleep(50000);
    for (int i = 0; i < v.n; i++)
        CHECK(v.who[i].name.n + v.who[i].shown.n < 100);
    keyrun_stop(r);
    for (int i = 0; i < 2; i++) {
        soft_free(k[i]);
        soft_plugged[i] = NULL;
    }
}

typedef struct Noise {
    u32 seed, channel;
    int left;
} Noise;

/**
 * CtapPort.send of the noise: remember the channel.
 * @param ud (void*)
 * @param r (const u8[HID_REPORT])
 * @return (bool)
 */
static bool noise_send(void* ud, const u8 r[HID_REPORT]) { return ((Noise*)ud)->left-- > 0; }

/**
 * CtapPort.recv of the noise.
 * @param ud (void*)
 * @param r (u8[HID_REPORT])
 * @param ms (int)
 * @return (int)
 */
static int noise_recv(void* ud, u8 r[HID_REPORT], int ms) {
    Noise* n = ud;
    for (int i = 0; i < HID_REPORT; i++) {
        n->seed = n->seed * 1103515245 + 12345;
        r[i]    = (u8)(n->seed >> 16);
    }
    memset(r, 0xFF, 4);
    r[4] = n->seed >> 30 ? HID_CBOR | 0x80 : (u8)(n->seed >> 24 & 3);
    r[5] &= 3;
    r[7] = r[7] & 3 ? 0 : r[7];
    return n->left-- > 0 ? 1 : -1;
}

/**
 * A hostile key: random answers, and changed bytes in good ones.
 * @return (void)
 */
static void test_hostile(void) {
    AuthnAnswer made, got;
    Finger f = {0};
    for (u32 seed = 1; seed < 300; seed++) {
        Noise n             = {seed * 7919, 0, 60};
        const CtapPort port = {&n, noise_send, noise_recv, NULL};
        const CtapUser user = {&f, &f.stop, touch, NULL, NULL, NULL};
        u8 hash[32]         = {0};
        const AuthnAsk a    = ask_create("one");
        got                 = (AuthnAnswer){0};
        CHECK(ctap_run(&port, &a, hash, &user, &got) != CTAP_DONE);
        authn_answer_free(&got);
    }
    SoftKey* k       = soft_new(SOFT_CTAP21);
    const AuthnAsk a = ask_create("one");
    CHECK_INT(run(k, &a, &f, &made), CTAP_DONE);
    char* data = str_dupz(made.auth);
    for (size_t i = 0; i < made.auth.n * 8; i++) {
        data[i / 8] ^= (char)(1 << i % 8);
        got = (AuthnAnswer){0};
        answer_made(&got, str_n(data, made.auth.n));
        authn_answer_free(&got);
        got = (AuthnAnswer){0};
        CHECK(!answer_made(&got, str_n(data, i / 8)));
        authn_answer_free(&got);
        data[i / 8] ^= (char)(1 << i % 8);
    }
    free(data);
    authn_answer_free(&made);
    soft_free(k);
}

/**
 * Who may speak for whom, base64url, and the client data byte for byte.
 * @return (void)
 */
static void test_origins(void) {
    static const struct {
        const char *origin, *rp;
        bool ok;
    } of[] = {{"https://example.com", "example.com", true},
              {"https://login.example.com", "example.com", true},
              {"https://login.example.com:8443", "login.example.com", true},
              {"https://example.com", "login.example.com", false},
              {"https://example.com", "com", false},
              {"https://a.github.io", "github.io", false},
              {"https://a.github.io", "a.github.io", true},
              {"https://b.example.co.uk", "co.uk", false},
              {"https://b.example.co.uk", "example.co.uk", true},
              {"https://notexample.com", "example.com", false},
              {"https://example.com", "", false},
              {"https://example.com", "Example.com", false},
              {"https://example.com", "example.com:443", false},
              {"https://example.com", "https://example.com", false},
              {"https://example.com", ".example.com", false},
              {"http://example.com", "example.com", false},
              {"http://localhost:8000", "localhost", true},
              {"http://a.localhost", "a.localhost", true},
              {"https://127.0.0.1", "127.0.0.1", false},
              {"https://[::1]", "[::1]", false},
              {"file://", "", false},
              {"null", "example.com", false}};

    for (size_t i = 0; i < ARRAY_LEN(of); i++)
        if (authn_rp_ok(str_c(of[i].origin), str_c(of[i].rp)) != of[i].ok)
            CHECK_STR(str_c(of[i].origin), str_c(of[i].rp));
    Buf b = {0};
    base64url_put(S("\xff\xfe"), &b);
    CHECK_STR(buf_str(&b), S("__4"));
    b.n = 0;
    CHECK(base64url_get(S("__4"), &b));
    CHECK_STR(buf_str(&b), S("\xff\xfe"));
    CHECK(!base64url_get(S("__4="), &b) && !base64url_get(S("+/+/"), &b) &&
          !base64url_get(S("abcde"), &b));
    b.n        = 0;
    AuthnAsk a = {.origin = S("https://a.example"), .challenge = S("\xff"), .create = true};
    authn_client_data(&a, &b);
    CHECK_STR(buf_str(&b), S("{\"type\":\"webauthn.create\",\"challenge\":\"_w\",\"origin\":"
                             "\"https://a.example\",\"crossOrigin\":false}"));
    a = (AuthnAsk){
        .origin = S("https://a.example"), .top = S("https://b.example"), .foreign = true};
    b.n = 0;
    authn_client_data(&a, &b);
    CHECK_STR(buf_str(&b),
              S("{\"type\":\"webauthn.get\",\"challenge\":\"\",\"origin\":\"https://a.example\","
                "\"crossOrigin\":true,\"topOrigin\":\"https://b.example\"}"));
    buf_free(&b);
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    test_cbor();
    test_origins();
    for (SoftKind kind = SOFT_U2F; kind <= SOFT_CTAP21; kind++) {
        test_plain(kind);
        if (kind == SOFT_U2F)
            continue;
        test_pin(kind);
        test_accounts(kind);
    }
    test_appid();
    test_runs();
    test_faster();
    test_hostile();
    TEST_DONE();
}
