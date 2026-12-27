#include "fuzz.h"
#if __has_include("authn.h")
#include "../src/shell/cbor.h"
#include "../src/shell/ctap.h"

typedef struct Device {
    Str rest;
    Buf out;
    size_t sent;
    bool two;
    bool by_piece;
} Device;

/**
 * Take the next part off the input.
 * @param in (Str*)
 * @param out (Str*)
 * @return (bool) false when there is none
 */
static bool next_part(Str* in, Str* out) {
    if (in->n < 2)
        return false;
    const size_t n = (size_t)(u8)in->p[0] << 8 | (u8)in->p[1];
    *out           = str_sub(*in, 2, 2 + n);
    *in            = str_sub(*in, 2 + n, in->n);
    return true;
}

/**
 * Queue a message as reports.
 * @param d (Device*)
 * @param id (const u8*) of the channel
 * @param cmd (u8)
 * @param s (Str)
 * @return (void)
 */
static void queue(Device* d, const u8* id, u8 cmd, Str s) {
    u8 r[HID_REPORT] = {0};
    size_t at        = MIN(s.n, (size_t)57);
    memcpy(r, id, 4);
    r[4] = cmd | 0x80;
    r[5] = (u8)(s.n >> 8);
    r[6] = (u8)s.n;
    memcpy(r + 7, s.p, at);
    buf_put(&d->out, r, sizeof r);
    for (u8 seq = 0; at < s.n; seq++) {
        const size_t n = MIN(s.n - at, (size_t)59);
        memset(r + 4, 0, sizeof r - 4);
        r[4] = seq & 0x7F;
        memcpy(r + 5, s.p + at, n);
        buf_put(&d->out, r, sizeof r);
        at += n;
    }
}

/**
 * CtapPort.send: the first report of a command calls up its answer.
 * @param ud (void*) a Device
 * @param r (const u8[HID_REPORT])
 * @return (bool)
 */
static bool device_send(void* ud, const u8 r[HID_REPORT]) {
    Device* d = ud;
    Str part;
    const u8 cmd = r[4] & 0x7F;
    if (!(r[4] & 0x80) || cmd == HID_CANCEL)
        return true;
    if (cmd == HID_INIT) {
        u8 hello[17] = {0};
        memcpy(hello, r + 7, 8);
        memcpy(hello + 8, "chan", 4);
        hello[16] = d->two ? HID_CAN_CBOR : 0;
        queue(d, r, cmd, str_n((const char*)hello, sizeof hello));
    } else if (!next_part(&d->rest, &part))
        return false;
    else if (!d->by_piece)
        queue(d, r, cmd, part);
    else
        for (size_t at = 0; at < part.n; at += HID_REPORT - 4) {
            u8 one[HID_REPORT] = "chan";
            memcpy(one + 4, part.p + at, MIN(part.n - at, sizeof one - 4));
            buf_put(&d->out, one, sizeof one);
        }
    return true;
}

/**
 * CtapPort.recv.
 * @param ud (void*) a Device
 * @param r (u8[HID_REPORT])
 * @param ms (int)
 * @return (int)
 */
static int device_recv(void* ud, u8 r[HID_REPORT], int ms) {
    Device* d = ud;
    UNUSED(ms);
    if (d->sent == d->out.n)
        return -1;
    memcpy(r, d->out.p + d->sent, HID_REPORT);
    d->sent += HID_REPORT;
    return 1;
}

/**
 * CtapUser.pin: the same one, three times.
 * @param ud (void*) an int*, the tries that are left
 * @param left (int)
 * @param wrong (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool type_pin(void* ud, int left, bool wrong, Buf* out) {
    UNUSED(left), UNUSED(wrong);
    buf_puts(out, S("1234"));
    return (*(int*)ud)-- > 0;
}

/**
 * CtapUser.pick: the last account.
 * @param ud (void*)
 * @param who (const AuthnAccount*)
 * @param n (int)
 * @return (int)
 */
static int pick_last(void* ud, const AuthnAccount* who, int n) {
    UNUSED(ud);
    for (int i = 0; i < n; i++)
        str_hash(who[i].name), str_hash(who[i].shown), str_hash(who[i].id);
    return n - 1;
}

/**
 * Have a hostile key make a credential or sign.
 * @param in (Str) a byte of choices, then the answers
 * @return (void)
 */
static void run_ctap(Str in) {
    const u8 how        = fuzz_byte(&in);
    int pins            = 3;
    Device d            = {.rest = in, .two = !(how & 1), .by_piece = how & 2};
    const u8 hash[32]   = {1};
    const CtapPort port = {&d, device_send, device_recv, NULL};
    const CtapUser user = {.ud = &pins, .pin = type_pin, .pick = pick_last};
    AuthnAsk a          = {.create     = how & 4,
                           .rp         = S("a.test"),
                           .rp_name    = S("A"),
                           .user       = S("1"),
                           .user_name  = S("u"),
                           .user_shown = S("U"),
                           .algs       = {-7, -257, -8},
                           .nalgs      = 3,
                           .prf        = how & 8,
                           .protect    = how & 16 ? 2 : 0,
                           .resident   = how >> 5 & 1,
                           .verify     = (how >> 6) % 3};
    if (how & 32) {
        vec_push(&a.ids, (AuthnId){S("abc"), 0});
        vec_push(&a.ids, (AuthnId){S("other"), 0});
    }
    if (a.prf)
        vec_push(&a.salts, (AuthnSalts){S(""), S("first"), S("second"), true});
    AuthnAnswer r     = {0};
    const CtapEnd end = ctap_run(&port, &a, hash, &user, &r);
    if (end == CTAP_DONE && !r.id.n && !a.ids.n && a.create)
        panic("a credential without a name");
    str_hash(r.auth), str_hash(r.object), str_hash(r.spki), str_hash(r.sig), str_hash(r.make);
    authn_answer_free(&r);
    vec_free(&a.ids);
    vec_free(&a.salts);
    buf_free(&d.out);
}

/**
 * Read an item and everything in it, and authenticator data.
 * @param in (Str)
 * @return (void)
 */
static void run_cbor(Str in) {
    Cbor c;
    AuthData d;
    AuthnAnswer r = {0};
    u8 xy[64];
    for (Str rest = in; cbor_next(&rest, &c);) {
        if (c.all.n > in.n || c.s.n > c.all.n)
            panic("an item of %zu bytes in %zu", c.s.n, c.all.n);
        cbor_get(&c, -2);
        cbor_named(&c, "id");
        cose_point(c.all, xy);
    }
    authdata_read(in, &d);
    answer_made(&r, in);
    authn_answer_free(&r);
}

/**
 * Append a part as next_part takes it off.
 * @param b (Buf*)
 * @param s (const Buf*)
 * @return (void)
 */
static void put_part(Buf* b, const Buf* s) {
    buf_putc(b, (char)(s->n >> 8));
    buf_putc(b, (char)s->n);
    buf_puts(b, buf_str(s));
}

/**
 * Append authenticator data with a new credential.
 * @param b (Buf*)
 * @return (void)
 */
static void put_made(Buf* b) {
    static const u8 make[16] = {1}, xy[64] = {2};
    Buf cose = {0};
    cose_put(&cose, -7, xy);
    authdata_put(b, S("a.test"), AUTH_UP | AUTH_AT, 1);
    authdata_put_key(b, make, S("abc"), buf_str(&cose));
    buf_free(&cose);
}

/**
 * Seeds of the target `ctap`: what a good key says before it makes a credential, and signs.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void ctap_seeds(void (*give)(Str seed)) {
    Buf info = {0}, data = {0}, made = {0}, got = {0}, all = {0};
    buf_putc(&info, 0);
    cbor_map(&info, 3);
    cbor_int(&info, 1);
    cbor_array(&info, 1);
    cbor_text(&info, "FIDO_2_1");
    cbor_int(&info, 2);
    cbor_array(&info, 2);
    cbor_text(&info, "hmac-secret");
    cbor_text(&info, "credProtect");
    cbor_int(&info, 4);
    cbor_map(&info, 1);
    cbor_text(&info, "rk");
    cbor_bool(&info, true);
    put_made(&data);
    buf_putc(&made, 0);
    cbor_map(&made, 3);
    cbor_int(&made, 1);
    cbor_text(&made, "packed");
    cbor_int(&made, 2);
    cbor_bytes(&made, buf_str(&data));
    cbor_int(&made, 3);
    cbor_map(&made, 0);
    buf_putc(&got, 0);
    cbor_map(&got, 4);
    cbor_int(&got, 1);
    cbor_map(&got, 1);
    cbor_text(&got, "id");
    cbor_bytes(&got, S("abc"));
    cbor_int(&got, 2);
    cbor_bytes(&got, str_n(data.p, 37));
    cbor_int(&got, 3);
    cbor_bytes(&got, S("signature"));
    cbor_int(&got, 5);
    cbor_int(&got, 3);
    for (int create = 0; create < 2; create++) {
        all.n = 0;
        buf_putc(&all, create ? 4 : 0);
        put_part(&all, &info);
        for (int i = 0; i < 3; i++)
            put_part(&all, create ? &made : &got);
        give(buf_str(&all));
    }
    buf_free(&info);
    buf_free(&data);
    buf_free(&made);
    buf_free(&got);
    buf_free(&all);
}

/**
 * Seeds of the target `cbor`.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void cbor_seeds(void (*give)(Str seed)) {
    Buf b = {0};
    put_made(&b);
    give(buf_str(&b));
    buf_free(&b);
}

const FuzzTarget fuzz_targets[] = {
    {"ctap", run_ctap, NULL, 0, ctap_seeds}, {"cbor", run_cbor, NULL, 0, cbor_seeds}, {0}};
#else
const FuzzTarget fuzz_targets[] = {{0}};
#endif
