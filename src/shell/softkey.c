#include "softkey.h"
#include "cbor.h"
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <time.h>

enum { FIRST = 57, NEXT = 59 };

static const u8 no_make[16] = {0};

/**
 * Copy bytes, with a zero behind them.
 * @param s (Str)
 * @return (char*)
 */
static char* dup_bytes(Str s) { return str_dupz(s.p ? s : S("")); }

/**
 * Free what a credential has.
 * @param c (SoftCred*)
 * @return (void)
 */
static void cred_free(SoftCred* c) {
    free(c->id);
    free(c->rp);
    free(c->user);
    free(c->name);
    free(c->shown);
    EVP_PKEY_free(c->key);
}

/**
 * Return the name of a credential.
 * @param c (const SoftCred*)
 * @return (Str)
 */
static Str id_of(const SoftCred* c) { return str_n(c->id, c->nid); }

/**
 * Remove a credential.
 * @param k (SoftKey*)
 * @param i (size_t)
 * @return (void)
 */
void soft_remove(SoftKey* k, size_t i) {
    cred_free(&k->creds.p[i]);
    vec_remove(&k->creds, i);
}

/**
 * Add a credential.
 * @param k (SoftKey*)
 * @param id (Str) empty: a random one
 * @param rp (Str)
 * @param user (Str)
 * @param stored (bool)
 * @param pkcs8 (Str) empty: a new key
 * @param count (u32) of signatures
 * @return (bool) false: that is no key
 */
bool soft_add(SoftKey* k, Str id, Str rp, Str user, bool stored, Str pkcs8, u32 count) {
    u8 random[32];
    const u8* p = (const u8*)pkcs8.p;
    if (RAND_bytes(random, sizeof random) != 1)
        return false;
    if (!id.n)
        id = str_n((char*)random, sizeof random);
    SoftCred c = {.nid = id.n, .nuser = user.n, .stored = stored, .count = count, .protect = 1};
    c.key      = pkcs8.n ? d2i_AutoPrivateKey(NULL, &p, (long)pkcs8.n) : ec_new();
    c.id       = dup_bytes(id);
    c.rp       = dup_bytes(rp);
    c.user     = dup_bytes(user);
    c.name     = dup_bytes(S(""));
    c.shown    = dup_bytes(S(""));
    sha256(rp, c.app);
    if (!c.key || RAND_bytes(c.secret[0], sizeof c.secret) != 1) {
        cred_free(&c);
        return false;
    }
    vec_push(&k->creds, c);
    return true;
}

/**
 * Put a message into the queue of reports.
 * @param k (SoftKey*)
 * @param cmd (u8)
 * @param data (Str)
 * @return (void)
 */
static void reply(SoftKey* k, u8 cmd, Str data) {
    u8 r[HID_REPORT] = {(u8)(k->channel >> 24),
                        (u8)(k->channel >> 16),
                        (u8)(k->channel >> 8),
                        (u8)k->channel,
                        cmd | 0x80,
                        (u8)(data.n >> 8),
                        (u8)data.n};
    size_t n         = MIN(data.n, (size_t)FIRST);
    memcpy(r + 7, data.p, n);
    buf_put(&k->out, r, sizeof r);
    for (u8 seq = 0; n < data.n; seq++) {
        const size_t some = MIN(data.n - n, (size_t)NEXT);
        memset(r + 4, 0, sizeof r - 4);
        r[4] = seq;
        memcpy(r + 5, data.p + n, some);
        n += some;
        buf_put(&k->out, r, sizeof r);
    }
}

/**
 * Answer a CTAP2 command.
 * @param k (SoftKey*)
 * @param status (u8)
 * @param body (const Buf*) or NULL
 * @return (void)
 */
static void answer(SoftKey* k, u8 status, const Buf* body) {
    Buf b = {0};
    buf_putc(&b, (char)status);
    if (body)
        buf_puts(&b, buf_str(body));
    reply(k, HID_CBOR, buf_str(&b));
    buf_free(&b);
}

/**
 * Answer a U2F command.
 * @param k (SoftKey*)
 * @param sw (int)
 * @param body (const Buf*) or NULL
 * @return (void)
 */
static void answer_u2f(SoftKey* k, int sw, const Buf* body) {
    Buf b = {0};
    if (body)
        buf_puts(&b, buf_str(body));
    buf_putc(&b, (char)(sw >> 8));
    buf_putc(&b, (char)sw);
    reply(k, HID_MSG, buf_str(&b));
    buf_free(&b);
}

/**
 * Sign bytes with a credential.
 * @param c (const SoftCred*)
 * @param data (Str)
 * @param more (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void sign(const SoftCred* c, Str data, Str more, Buf* out) {
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    u8 sig[600];
    size_t n = sizeof sig;
    if (EVP_DigestSignInit(m, NULL, EVP_sha256(), NULL, c->key) == 1 &&
        EVP_DigestSignUpdate(m, data.p, data.n) == 1 &&
        EVP_DigestSignUpdate(m, more.p, more.n) == 1 && EVP_DigestSignFinal(m, sig, &n) == 1)
        buf_put(out, sig, n);
    EVP_MD_CTX_free(m);
}

/**
 * Answer a U2F message.
 * @param k (SoftKey*)
 * @param data (Str)
 * @return (void)
 */
static void u2f(SoftKey* k, Str data) {
    enum { HEAD = 7, REGISTER = 1, SIGN = 2, VERSION = 3, LOOK = 7 };

    const u8* p = (const u8*)data.p;
    Buf out     = {0};
    if (data.n < HEAD - 3) {
        answer_u2f(k, 0x6700, NULL);
        return;
    }
    const size_t n = data.n >= HEAD ? (size_t)p[5] << 8 | p[6] : 0;
    if (p[1] == VERSION) {
        buf_puts(&out, S("U2F_V2"));
        answer_u2f(k, 0x9000, &out);
    } else if (data.n < HEAD + n || n < 64)
        answer_u2f(k, 0x6700, NULL);
    else if (p[1] == REGISTER) {
        k->blinks = !k->touched;
        if (!k->touched)
            answer_u2f(k, 0x6985, NULL);
        else if (soft_add(k, S(""), S(""), S(""), false, S(""), 0)) {
            SoftCred* c = &vec_last(&k->creds);
            u8 xy[64];
            memcpy(c->app, p + HEAD + 32, 32);
            ec_point(c->key, xy);
            buf_put(&out, (u8[]){5, 4}, 2);
            buf_put(&out, xy, sizeof xy);
            buf_putc(&out, (char)c->nid);
            buf_puts(&out, id_of(c));
            buf_put(&out, (u8[]){0x30, 0}, 2);
            sign(c, data, S(""), &out);
            answer_u2f(k, 0x9000, &out);
        }
    } else if (p[1] == SIGN) {
        SoftCred* c  = NULL;
        const Str id = str_n(data.p + HEAD + 65, n > 65 ? p[HEAD + 64] : 0);
        for (size_t i = 0; i < k->creds.n && n >= 65 + id.n; i++)
            if (str_eq(id_of(&k->creds.p[i]), id) && !memcmp(k->creds.p[i].app, p + HEAD + 32, 32))
                c = &k->creds.p[i];
        k->blinks = c && p[2] != LOOK && !k->touched;
        if (!c)
            answer_u2f(k, 0x6A80, NULL);
        else if (p[2] == LOOK || !k->touched)
            answer_u2f(k, 0x6985, NULL);
        else {
            Buf what = {0};
            c->count++;
            const u8 head[] = {1, (u8)(c->count >> 24), (u8)(c->count >> 16), (u8)(c->count >> 8),
                               (u8)c->count};
            buf_put(&what, c->app, 32);
            buf_put(&what, head, sizeof head);
            buf_put(&out, head, sizeof head);
            sign(c, buf_str(&what), str_n(data.p + HEAD, 32), &out);
            buf_free(&what);
            answer_u2f(k, 0x9000, &out);
        }
    } else
        answer_u2f(k, 0x6D00, NULL);
    buf_free(&out);
}

/**
 * Tell what the key can do.
 * @param k (SoftKey*)
 * @return (void)
 */
static void info(SoftKey* k) {
    static const struct {
        u8 via;
        const char* name;
    } ways[] = {{VIA_USB, "usb"},       {VIA_NFC, "nfc"},           {VIA_BLE, "ble"},
                {VIA_HYBRID, "hybrid"}, {VIA_INTERNAL, "internal"}, {VIA_CARD, "smart-card"}};

    Buf b            = {0};
    const bool fresh = k->kind == SOFT_CTAP21;
    const int ext    = k->prf + (k->prf && fresh) + k->protect + k->min_pin;
    int nways        = 0;
    for (size_t i = 0; i < ARRAY_LEN(ways); i++)
        nways += (k->via & ways[i].via) != 0;
    cbor_map(&b, (u64)(6 + (ext > 0) + (nways > 0)));
    cbor_int(&b, 1);
    cbor_array(&b, fresh ? 2 : 1);
    cbor_text(&b, "FIDO_2_0");
    if (fresh)
        cbor_text(&b, "FIDO_2_1");
    if (ext) {
        cbor_int(&b, 2);
        cbor_array(&b, (u64)ext);
        if (k->protect)
            cbor_text(&b, "credProtect");
        if (k->prf)
            cbor_text(&b, "hmac-secret");
        if (k->prf && fresh)
            cbor_text(&b, "hmac-secret-mc");
        if (k->min_pin)
            cbor_text(&b, "minPinLength");
    }
    cbor_int(&b, 3);
    cbor_bytes(&b, str_n((const char*)no_make, sizeof no_make));
    cbor_int(&b, 4);
    cbor_map(&b, (u64)(2 + k->verifies + fresh));
    cbor_text(&b, "rk");
    cbor_bool(&b, k->store);
    if (k->verifies) {
        cbor_text(&b, "uv");
        cbor_bool(&b, true);
    }
    cbor_text(&b, "clientPin");
    cbor_bool(&b, *k->pin != 0);
    if (fresh) {
        cbor_text(&b, "pinUvAuthToken");
        cbor_bool(&b, true);
    }
    cbor_int(&b, 6);
    cbor_array(&b, 1);
    cbor_int(&b, k->protocol);
    cbor_int(&b, 7);
    cbor_int(&b, (i64)k->list_max);
    cbor_int(&b, 8);
    cbor_int(&b, 255);
    if (nways) {
        cbor_int(&b, 9);
        cbor_array(&b, (u64)nways);
        for (size_t i = 0; i < ARRAY_LEN(ways); i++)
            if (k->via & ways[i].via)
                cbor_text(&b, ways[i].name);
    }
    answer(k, 0, &b);
    buf_free(&b);
}

/**
 * Hand out a token, for the right PIN or when the key knows its user.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @param by_pin (bool)
 * @return (void)
 */
static void give_token(SoftKey* k, const Cbor* all, bool by_pin) {
    enum {
        WRONG   = 0x31,
        LOCKED  = 0x32,
        PAUSED  = 0x34,
        UNSET   = 0x35,
        DENIED  = 0x27,
        DAMAGED = 0x02
    };

    PinKeys keys;
    u8 xy[64], hash[32], st = 0;
    Buf got = {0}, sealed = {0}, out = {0};
    const Cbor theirs = cbor_get(all, 3), half = cbor_get(all, 6);
    if (theirs.kind != CB_MAP || !cose_point(theirs.all, xy) ||
        !pin_agree(&keys, k->protocol, k->pair, xy))
        st = DAMAGED;
    else if (!by_pin)
        st = k->verifies && k->verified ? 0 : DENIED;
    else if (!*k->pin)
        st = UNSET;
    else if (!k->tries)
        st = LOCKED;
    else if (k->streak >= 3)
        st = PAUSED;
    else {
        sha256(str_c(k->pin), hash);
        if (half.kind != CB_BYTES || !pin_unseal(&keys, half.s, &got) || got.n != 16 ||
            memcmp(got.p, hash, 16)) {
            k->tries--;
            k->streak++;
            st = !k->tries ? LOCKED : k->streak >= 3 ? PAUSED : WRONG;
            EVP_PKEY_free(k->pair);
            k->pair = ec_new();
        } else {
            k->tries  = 8;
            k->streak = 0;
        }
    }
    if (!st) {
        RAND_bytes(k->token, sizeof k->token);
        const Cbor perms = cbor_get(all, 9);
        k->perms         = perms.kind == CB_UINT ? (u8)perms.n : 3;
        pin_seal(&keys, str_n((char*)k->token, sizeof k->token), &sealed);
        cbor_map(&out, 1);
        cbor_int(&out, 2);
        cbor_bytes(&out, buf_str(&sealed));
    }
    answer(k, st, st ? NULL : &out);
    buf_free(&got);
    buf_free(&sealed);
    buf_free(&out);
}

/**
 * Answer a command about the PIN.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @return (void)
 */
static void pin(SoftKey* k, const Cbor* all) {
    enum { RETRIES = 1, AGREE = 2, OLD = 5, BY_ITSELF = 6, BY_PIN = 9, ECDH = -25 };

    const i64 sub = cbor_get(all, 2).n;
    Buf out       = {0};
    u8 xy[64];
    if (cbor_get(all, 1).n != k->protocol)
        answer(k, 0x02, NULL);
    else if (sub == RETRIES) {
        cbor_map(&out, 1);
        cbor_int(&out, 3);
        cbor_int(&out, k->tries);
        answer(k, 0, &out);
    } else if (sub == AGREE) {
        ec_point(k->pair, xy);
        cbor_map(&out, 1);
        cbor_int(&out, 1);
        cose_put(&out, ECDH, xy);
        answer(k, 0, &out);
    } else if (sub == OLD || sub == BY_PIN || sub == BY_ITSELF)
        give_token(k, all, sub != BY_ITSELF);
    else
        answer(k, 0x3E, NULL);
    buf_free(&out);
}

/**
 * Check how the user is known in a command.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @param at (int) number of the proof
 * @param hash (Str)
 * @param uv (bool) the command wants the key to know them by itself
 * @param known (bool*)
 * @return (u8) status
 */
static u8 check_user(SoftKey* k, const Cbor* all, int at, Str hash, bool uv, bool* known) {
    const Cbor proof = cbor_get(all, at);
    *known           = false;
    if (proof.kind == CB_BYTES) {
        Buf mac = {0};
        pin_mac(k->protocol, str_n((char*)k->token, sizeof k->token), hash, &mac);
        *known = str_eq(buf_str(&mac), proof.s) && (k->perms & (at == 8 ? 1 : 2));
        buf_free(&mac);
        return *known ? 0 : 0x33;
    }
    if (uv && !k->verifies)
        return 0x2B;
    if (uv && !k->verified)
        return 0x27;
    *known = uv;
    return 0;
}

/**
 * Tell whether a list of descriptors names a credential.
 * @param list (Cbor)
 * @param c (const SoftCred*)
 * @return (bool)
 */
static bool names(Cbor list, const SoftCred* c) {
    Str rest = list.s;
    Cbor one;
    for (i64 i = 0; list.kind == CB_ARRAY && i < list.n && cbor_next(&rest, &one); i++) {
        const Cbor id = cbor_named(&one, "id");
        if (id.kind == CB_BYTES && str_eq(id.s, id_of(c)))
            return true;
    }
    return false;
}

/**
 * Answer hmac-secret.
 * @param k (SoftKey*)
 * @param c (const SoftCred*)
 * @param in (const Cbor*)
 * @param known (bool)
 * @param out (Buf*) of the extension
 * @return (bool)
 */
static bool do_prf(SoftKey* k, const SoftCred* c, const Cbor* in, bool known, Buf* out) {
    const Cbor theirs = cbor_get(in, 1), sealed = cbor_get(in, 2), proof = cbor_get(in, 3);
    PinKeys keys;
    u8 xy[64], res[64];
    Buf salts = {0}, mac = {0}, back = {0};
    bool ok = theirs.kind == CB_MAP && cose_point(theirs.all, xy) &&
              pin_agree(&keys, k->protocol, k->pair, xy) && sealed.kind == CB_BYTES &&
              pin_unseal(&keys, sealed.s, &salts) && (salts.n == 32 || salts.n == 64);
    if (ok) {
        pin_mac(k->protocol, str_n((char*)keys.mac, 32), sealed.s, &mac);
        ok = str_eq(buf_str(&mac), proof.s);
    }
    if (ok) {
        const Str secret = str_n((const char*)c->secret[known], 32);
        for (size_t i = 0; i < salts.n; i += 32)
            hmac256(secret, str_n(salts.p + i, 32), res + i);
        ok = pin_seal(&keys, str_n((char*)res, salts.n), &back);
        cbor_bytes(out, buf_str(&back));
    }
    buf_free(&salts);
    buf_free(&mac);
    buf_free(&back);
    return ok;
}

/**
 * Check a command to make a credential, before the finger is asked for.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @param known (bool*) the user is
 * @return (u8) status
 */
static u8 make_check(SoftKey* k, const Cbor* all, bool* known) {
    const Cbor hash = cbor_get(all, 1), rp = cbor_get(all, 2), user = cbor_get(all, 3),
               algs = cbor_get(all, 4), opt = cbor_get(all, 7);
    bool es256 = false;
    Str rest   = algs.s;
    Cbor one;
    *known = false;
    for (i64 i = 0; algs.kind == CB_ARRAY && i < algs.n && cbor_next(&rest, &one); i++) {
        const Cbor alg = cbor_named(&one, "alg");
        es256 |= alg.kind == CB_NEG && alg.n == -7;
    }
    if (hash.kind != CB_BYTES || cbor_named(&rp, "id").kind != CB_TEXT ||
        cbor_named(&user, "id").kind != CB_BYTES)
        return 0x14;
    if (!es256)
        return 0x26;
    if (cbor_true(&opt, "rk") && !k->store)
        return 0x2B;
    const u8 st = check_user(k, all, 8, hash.s, cbor_true(&opt, "uv"), known);
    return !st && !*known && *k->pin ? 0x36 : st;
}

/**
 * Store the credential that a command asks for, in the place of the one that its user had.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @return (u8) status; the credential is the last of the key
 */
static u8 make_store(SoftKey* k, const Cbor* all) {
    const Cbor rp = cbor_get(all, 2), user = cbor_get(all, 3), not = cbor_get(all, 5),
               opt = cbor_get(all, 7), site = cbor_named(&rp, "id"), who = cbor_named(&user, "id"),
               name = cbor_named(&user, "name"), shown = cbor_named(&user, "displayName");
    for (size_t i = 0; i < k->creds.n; i++)
        if (names(not, &k->creds.p[i]) && str_eq(str_c(k->creds.p[i].rp), site.s))
            return 0x19;
    if (!soft_add(k, S(""), site.s, who.s, cbor_true(&opt, "rk"), S(""), 0))
        return 0x7F;
    SoftCred* c = &vec_last(&k->creds);
    free(c->name);
    free(c->shown);
    c->name  = dup_bytes(name.s);
    c->shown = dup_bytes(shown.s);
    for (size_t i = 0; c->stored && i + 1 < k->creds.n; i++)
        if (k->creds.p[i].stored && !strcmp(k->creds.p[i].rp, c->rp) &&
            str_eq(str_n(k->creds.p[i].user, k->creds.p[i].nuser), str_n(c->user, c->nuser))) {
            soft_remove(k, i);
            break;
        }
    return 0;
}

/**
 * Answer the extensions of a new credential.
 * @param k (SoftKey*)
 * @param c (SoftCred*)
 * @param ext (const Cbor*)
 * @param known (bool) the user is
 * @param out (Buf*) left empty when there is nothing to say
 * @return (void)
 */
static void make_ext(SoftKey* k, SoftCred* c, const Cbor* ext, bool known, Buf* out) {
    const Cbor protect = cbor_named(ext, "credProtect"), eval = cbor_named(ext, "hmac-secret-mc");
    const bool prf   = k->prf && cbor_true(ext, "hmac-secret"),
               min   = k->min_pin && cbor_true(ext, "minPinLength"),
               guard = k->protect && protect.kind == CB_UINT;
    Buf secret       = {0};
    const bool mc    = prf && eval.kind == CB_MAP && do_prf(k, c, &eval, known, &secret);
    const int n      = prf + min + guard + mc;
    c->protect       = guard ? (u8)protect.n : 1;
    if (n)
        cbor_map(out, (u64)n);
    if (guard) {
        cbor_text(out, "credProtect");
        cbor_int(out, c->protect);
    }
    if (prf) {
        cbor_text(out, "hmac-secret");
        cbor_bool(out, true);
    }
    if (min) {
        cbor_text(out, "minPinLength");
        cbor_int(out, 4);
    }
    if (mc) {
        cbor_text(out, "hmac-secret-mc");
        buf_puts(out, buf_str(&secret));
    }
    buf_free(&secret);
}

/**
 * Make a credential.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @param touched (bool) false: check it, and say whether the finger is needed
 * @return (bool) it waits for the finger
 */
static bool make(SoftKey* k, const Cbor* all, bool touched) {
    bool known;
    u8 st = make_check(k, all, &known);
    if (!st && !touched)
        return true;
    if (!st)
        st = make_store(k, all);
    if (st) {
        answer(k, st, NULL);
        return false;
    }
    const Cbor hash = cbor_get(all, 1), rp = cbor_get(all, 2), ext = cbor_get(all, 6),
               site = cbor_named(&rp, "id");
    SoftCred* c     = &vec_last(&k->creds);
    Buf data = {0}, cose = {0}, more = {0}, out = {0}, sig = {0};
    u8 xy[64];
    ec_point(c->key, xy);
    cose_put(&cose, -7, xy);
    make_ext(k, c, &ext, known, &more);
    authdata_put(&data, site.s,
                 (u8)(AUTH_UP | AUTH_AT | (known ? AUTH_UV : 0) | (more.n ? AUTH_ED : 0)), 0);
    authdata_put_key(&data, no_make, id_of(c), buf_str(&cose));
    buf_puts(&data, buf_str(&more));
    sign(c, buf_str(&data), hash.s, &sig);
    cbor_map(&out, 3);
    cbor_int(&out, 1);
    cbor_text(&out, "packed");
    cbor_int(&out, 2);
    cbor_bytes(&out, buf_str(&data));
    cbor_int(&out, 3);
    cbor_map(&out, 2);
    cbor_text(&out, "alg");
    cbor_int(&out, -7);
    cbor_text(&out, "sig");
    cbor_bytes(&out, buf_str(&sig));
    answer(k, 0, &out);
    buf_free(&data);
    buf_free(&cose);
    buf_free(&more);
    buf_free(&out);
    buf_free(&sig);
    return false;
}

/**
 * Sign with one of the credentials that were found.
 * @param k (SoftKey*)
 * @param c (SoftCred*)
 * @param hash (Str)
 * @param ext (const Cbor*) or NULL
 * @param up (bool)
 * @param known (bool)
 * @param count (int) of all that were found, 0: do not tell
 * @return (void)
 */
static void assert_one(SoftKey* k, SoftCred* c, Str hash, const Cbor* ext, bool up, bool known,
                       int count) {
    Buf data = {0}, sig = {0}, out = {0}, secret = {0};
    const Cbor in  = ext ? cbor_named(ext, "hmac-secret") : (Cbor){0};
    const bool prf = k->prf && in.kind == CB_MAP && up && do_prf(k, c, &in, known, &secret);
    if (up)
        c->count++;
    authdata_put(&data, str_c(c->rp),
                 (u8)((up ? AUTH_UP : 0) | (known ? AUTH_UV : 0) | (prf ? AUTH_ED : 0)), c->count);
    if (prf) {
        cbor_map(&data, 1);
        cbor_text(&data, "hmac-secret");
        buf_puts(&data, buf_str(&secret));
    }
    sign(c, buf_str(&data), hash, &sig);
    cbor_map(&out, (u64)(3 + (c->nuser > 0) + (count > 1)));
    cbor_int(&out, 1);
    cbor_map(&out, 2);
    cbor_text(&out, "id");
    cbor_bytes(&out, id_of(c));
    cbor_text(&out, "type");
    cbor_text(&out, "public-key");
    cbor_int(&out, 2);
    cbor_bytes(&out, buf_str(&data));
    cbor_int(&out, 3);
    cbor_bytes(&out, buf_str(&sig));
    if (c->nuser) {
        const bool tell = count != 0 && known;
        cbor_int(&out, 4);
        cbor_map(&out, tell ? 3 : 1);
        cbor_text(&out, "id");
        cbor_bytes(&out, str_n(c->user, c->nuser));
        if (tell) {
            cbor_text(&out, "name");
            cbor_text(&out, c->name);
            cbor_text(&out, "displayName");
            cbor_text(&out, c->shown);
        }
    }
    if (count > 1) {
        cbor_int(&out, 5);
        cbor_int(&out, count);
    }
    answer(k, 0, &out);
    buf_free(&data);
    buf_free(&sig);
    buf_free(&out);
    buf_free(&secret);
}

/**
 * Sign in.
 * @param k (SoftKey*)
 * @param all (const Cbor*)
 * @param touched (bool) false: check it, and say whether the finger is needed
 * @return (bool) it waits for the finger
 */
static bool get(SoftKey* k, const Cbor* all, bool touched) {
    const Cbor rp = cbor_get(all, 1), hash = cbor_get(all, 2), allow = cbor_get(all, 3),
               ext = cbor_get(all, 4), opt = cbor_get(all, 5), up = cbor_named(&opt, "up");
    const bool quiet = up.kind == CB_BOOL && !up.n;
    bool known       = false;
    u8 st            = rp.kind != CB_TEXT || hash.kind != CB_BYTES || hash.s.n != 32 ? 0x14 : 0;
    if (!st)
        st = check_user(k, all, 6, hash.s, cbor_true(&opt, "uv"), &known);
    k->nmatch = 0;
    for (size_t i = k->creds.n; i-- > 0 && !st;) {
        const SoftCred* c = &k->creds.p[i];
        const bool listed = allow.kind == CB_ARRAY && names(allow, c);
        if (!str_eq(str_c(c->rp), rp.s) || (allow.kind == CB_ARRAY ? !listed : !c->stored) ||
            (c->protect == 3 && !known) || (c->protect == 2 && !known && !listed))
            continue;
        if (k->nmatch < (int)ARRAY_LEN(k->matches))
            k->matches[k->nmatch++] = i;
    }
    if (st || !k->nmatch) {
        answer(k, st ? st : 0x2E, NULL);
        return false;
    }
    if (!quiet && !touched)
        return true;
    k->at_match    = 1;
    k->verify_next = known;
    memcpy(k->hash_next, hash.s.p, sizeof k->hash_next);
    k->ext_next.n = 0;
    if (ext.kind == CB_MAP)
        buf_puts(&k->ext_next, ext.all);
    assert_one(k, &k->creds.p[k->matches[0]], hash.s, &ext, !quiet, known,
               allow.kind == CB_ARRAY ? 0 : k->nmatch);
    return false;
}

/**
 * Do a CTAP2 command, or put it aside until the finger comes.
 * @param k (SoftKey*)
 * @param data (Str)
 * @param touched (bool)
 * @return (bool) it waits
 */
static bool ctap2(SoftKey* k, Str data, bool touched) {
    enum { MAKE = 1, GET = 2, INFO = 4, PIN = 6, GET_NEXT = 8, SELECT = 11 };

    const Cbor all = cbor_read(str_sub(data, 1, data.n)), next = cbor_read(buf_str(&k->ext_next));
    switch (data.n ? data.p[0] : 0) {
    case MAKE:
        return make(k, &all, touched);
    case GET:
        return get(k, &all, touched);
    case INFO:
        info(k);
        return false;
    case PIN:
        pin(k, &all);
        return false;
    case GET_NEXT:
        if (k->at_match < k->nmatch)
            assert_one(k, &k->creds.p[k->matches[k->at_match++]],
                       str_n((char*)k->hash_next, sizeof k->hash_next), &next, true, k->verify_next,
                       1);
        else
            answer(k, 0x30, NULL);
        return false;
    case SELECT:
        if (touched)
            answer(k, 0, NULL);
        return !touched;
    default:
        answer(k, 0x01, NULL);
        return false;
    }
}

/**
 * Do what a whole message says.
 * @param k (SoftKey*)
 * @return (void)
 */
static void message(SoftKey* k) {
    enum { OURS = 0x01020304 };

    const Str data = buf_str(&k->in);
    if (k->cmd == HID_INIT) {
        Buf b = {0};
        buf_puts(&b, data);
        buf_put(&b,
                (u8[]){OURS >> 24, OURS >> 16 & 255, OURS >> 8 & 255, OURS & 255, 2, 1, 0, 0,
                       k->kind == SOFT_U2F ? 0 : HID_CAN_CBOR},
                9);
        reply(k, HID_INIT, buf_str(&b));
        buf_free(&b);
    } else if (k->cmd == HID_CANCEL) {
        if (k->asked.n)
            answer(k, 0x2D, NULL);
        k->asked.n = 0;
        k->blinks  = false;
    } else if (k->cmd == HID_MSG)
        u2f(k, data);
    else if (k->cmd == HID_CBOR && k->kind != SOFT_U2F) {
        k->asked.n = 0;
        if (ctap2(k, data, false)) {
            buf_puts(&k->asked, data);
            k->blinks = true;
        }
    } else
        reply(k, HID_ERROR, S("\x01"));
}

/**
 * CtapPort.send: take a report.
 * @param ud (void*)
 * @param r (const u8[HID_REPORT])
 * @return (bool)
 */
static bool soft_send(void* ud, const u8 r[HID_REPORT]) {
    SoftKey* k = ud;
    pthread_mutex_lock(&k->lock);
    const bool ok = !k->gone;
    if (r[4] & 0x80) {
        k->channel = (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3];
        k->cmd     = r[4] & 0x7F;
        k->want    = (size_t)r[5] << 8 | r[6];
        k->in.n    = 0;
        buf_put(&k->in, r + 7, MIN(k->want, (size_t)FIRST));
    } else
        buf_put(&k->in, r + 5, MIN(k->want - k->in.n, (size_t)NEXT));
    if (ok && k->in.n >= k->want)
        message(k);
    pthread_mutex_unlock(&k->lock);
    return ok;
}

/**
 * CtapPort.recv: give a report; a key that waits says so every 20 ms.
 * @param ud (void*)
 * @param r (u8[HID_REPORT])
 * @param ms (int)
 * @return (int)
 */
static int soft_recv(void* ud, u8 r[HID_REPORT], int ms) {
    SoftKey* k = ud;
    pthread_mutex_lock(&k->lock);
    if (k->asked.n && k->touched && !k->gone) {
        k->blinks = false;
        ctap2(k, buf_str(&k->asked), true);
        k->asked.n = 0;
    }
    const int got = k->gone ? -1 : k->out.n >= HID_REPORT;
    if (got > 0) {
        memcpy(r, k->out.p, HID_REPORT);
        memmove(k->out.p, k->out.p + HID_REPORT, k->out.n -= HID_REPORT);
    }
    const bool alive = !got && k->asked.n;
    if (alive) {
        reply(k, HID_ALIVE, S("\x02"));
        memcpy(r, k->out.p, HID_REPORT);
        k->out.n = 0;
    }
    pthread_mutex_unlock(&k->lock);
    if (got || (!alive && ms <= 0))
        return got;
    nanosleep(&(struct timespec){0, MIN(MAX(ms, 1), 20) * 1000000L}, NULL);
    return alive;
}

/**
 * Make a key.
 * @param kind (SoftKind)
 * @return (SoftKey*)
 */
SoftKey* soft_new(SoftKind kind) {
    SoftKey* k = xcalloc(1, sizeof *k);
    *k         = (SoftKey){.kind     = kind,
                           .touched  = true,
                           .via      = VIA_USB,
                           .protocol = kind == SOFT_CTAP21 ? 2 : 1,
                           .tries    = 8,
                           .list_max = 8,
                           .pair     = ec_new()};
    pthread_mutex_init(&k->lock, NULL);
    return k;
}

/**
 * CtapPort.close.
 * @param ud (void*)
 * @return (void)
 */
static void soft_close(void* ud) {
    SoftKey* k = ud;
    pthread_mutex_lock(&k->lock);
    k->busy--;
    pthread_mutex_unlock(&k->lock);
}

/**
 * Return what one talks to the key with.
 * @param k (SoftKey*)
 * @return (CtapPort)
 */
CtapPort soft_port(SoftKey* k) {
    pthread_mutex_lock(&k->lock);
    k->busy++;
    pthread_mutex_unlock(&k->lock);
    return (CtapPort){k, soft_send, soft_recv, soft_close};
}

/**
 * Pull a key out, and free it when nobody talks to it any more.
 * @param k (SoftKey*)
 * @return (void)
 */
void soft_free(SoftKey* k) {
    if (!k)
        return;
    for (bool busy = true; busy;) {
        pthread_mutex_lock(&k->lock);
        k->gone = true;
        busy    = k->busy > 0;
        pthread_mutex_unlock(&k->lock);
        if (busy)
            nanosleep(&(struct timespec){0, 5000000}, NULL);
    }
    while (k->creds.n)
        soft_remove(k, 0);
    vec_free(&k->creds);
    buf_free(&k->in);
    buf_free(&k->out);
    buf_free(&k->asked);
    buf_free(&k->ext_next);
    EVP_PKEY_free(k->pair);
    pthread_mutex_destroy(&k->lock);
    free(k);
}
