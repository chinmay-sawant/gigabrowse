#include "ctap.h"
#include "cbor.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>

enum { MAKE = 0x01, GET = 0x02, INFO = 0x04, PIN = 0x06, GET_NEXT = 0x08, SELECT = 0x0B };

enum {
    ST_OK        = 0x00,
    ST_EXCLUDED  = 0x19,
    ST_ALG       = 0x26,
    ST_DENIED    = 0x27,
    ST_FULL      = 0x28,
    ST_OPTION    = 0x2B,
    ST_CANCEL    = 0x2D,
    ST_NONE      = 0x2E,
    ST_TIMEOUT   = 0x2F,
    ST_PIN_WRONG = 0x31,
    ST_PIN_LOCK  = 0x32,
    ST_PIN_AUTH  = 0x33,
    ST_PIN_PAUSE = 0x34,
    ST_PIN_UNSET = 0x35,
    ST_PIN_NEED  = 0x36,
    ST_LOST      = 0xFF
};

enum { MAY_MAKE = 1, MAY_GET = 2 };

#define NAME_MAX_LEN 64
#define ACCOUNTS 32

typedef struct Key {
    Channel c;
    const AuthnAsk* a;
    const u8* hash;
    AuthnAnswer* r;
    Buf info;
    bool can_store, can_verify, has_pin, tokens, make_without, always_verify;
    bool prf, prf_make, protect, min_pin, select;
    int protocol;
    size_t list_max, id_max;
    u8 via;
    u8 token[32];
    size_t ntoken;
    bool verify;
    PinKeys prf_keys;
    AuthnAccount who[ACCOUNTS];
} Key;

/**
 * Send a command.
 * @param k (Key*)
 * @param cmd (u8)
 * @param params (const Buf*) or NULL
 * @param out (Buf*) the answer without its status
 * @return (u8) the status
 */
static u8 call(Key* k, u8 cmd, const Buf* params, Buf* out) {
    Buf b = {0};
    buf_putc(&b, (char)cmd);
    if (params)
        buf_puts(&b, buf_str(params));
    const bool ok = hid_call(&k->c, HID_CBOR, buf_str(&b), out) && out->n;
    OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
    if (!ok)
        return ST_LOST;
    const u8 status = (u8)out->p[0];
    memmove(out->p, out->p + 1, --out->n);
    return status;
}

/**
 * Return how it ended, from a status that is not success.
 * @param k (const Key*)
 * @param status (u8)
 * @return (CtapEnd)
 */
static CtapEnd ended(const Key* k, u8 status) {
    if (ctap_stopped(k->c.user) || status == ST_CANCEL)
        return CTAP_STOPPED;
    switch (status) {
    case ST_LOST:
        return k->c.gone ? CTAP_GONE : CTAP_FAILED;
    case ST_EXCLUDED:
        return CTAP_KNOWN;
    case ST_NONE:
        return CTAP_NOT_HERE;
    case ST_ALG:
    case ST_OPTION:
        return CTAP_UNFIT;
    case ST_FULL:
        return CTAP_FULL;
    case ST_PIN_LOCK:
        return CTAP_PIN_LOCKED;
    case ST_PIN_PAUSE:
        return CTAP_PIN_PAUSED;
    case ST_PIN_UNSET:
        return CTAP_NO_PIN;
    default:
        return CTAP_FAILED;
    }
}

/**
 * Tell whether a list of texts has one.
 * @param list (Cbor)
 * @param z (const char*)
 * @return (bool)
 */
static bool lists(Cbor list, const char* z) {
    Str rest = list.s;
    Cbor one;
    for (i64 i = 0; list.kind == CB_ARRAY && i < list.n && cbor_next(&rest, &one); i++)
        if (one.kind == CB_TEXT && str_eq(one.s, str_c(z)))
            return true;
    return false;
}

/**
 * Find out what the key can do.
 * @param k (Key*)
 * @return (bool) false: it does not know CTAP2 after all
 */
static bool read_info(Key* k) {
    static const struct {
        const char* name;
        u8 via;
    } ways[] = {{"usb", VIA_USB},       {"nfc", VIA_NFC},           {"ble", VIA_BLE},
                {"hybrid", VIA_HYBRID}, {"internal", VIA_INTERNAL}, {"smart-card", VIA_CARD}};

    if (call(k, INFO, NULL, &k->info) != ST_OK)
        return false;
    const Cbor all = cbor_read(buf_str(&k->info));
    if (all.kind != CB_MAP)
        return false;
    const Cbor ext = cbor_get(&all, 2), opt = cbor_get(&all, 4), kinds = cbor_get(&all, 6),
               list = cbor_get(&all, 7), id = cbor_get(&all, 8), by = cbor_get(&all, 9);
    k->can_store     = cbor_true(&opt, "rk");
    k->can_verify    = cbor_true(&opt, "uv");
    k->has_pin       = cbor_true(&opt, "clientPin");
    k->tokens        = cbor_true(&opt, "pinUvAuthToken");
    k->make_without  = cbor_true(&opt, "makeCredUvNotRqd");
    k->always_verify = cbor_true(&opt, "alwaysUv");
    k->prf           = lists(ext, "hmac-secret");
    k->prf_make      = lists(ext, "hmac-secret-mc");
    k->protect       = lists(ext, "credProtect");
    k->min_pin       = lists(ext, "minPinLength");
    k->select        = lists(cbor_get(&all, 1), "FIDO_2_1");
    k->protocol      = 1;
    Str rest         = kinds.s;
    Cbor one;
    if (kinds.kind == CB_ARRAY && cbor_next(&rest, &one) && one.kind == CB_UINT && one.n == 2)
        k->protocol = 2;
    k->list_max = list.kind == CB_UINT && list.n > 0 ? (size_t)MIN(list.n, 64) : 8;
    k->id_max   = id.kind == CB_UINT && id.n > 0 ? (size_t)MIN(id.n, 1023) : 1023;
    for (size_t i = 0; i < ARRAY_LEN(ways); i++)
        if (lists(by, ways[i].name))
            k->via |= ways[i].via;
    if (!k->via)
        k->via = VIA_USB;
    return true;
}

/**
 * Begin a command about the PIN.
 * @param k (const Key*)
 * @param sub (int)
 * @param more (int) members that follow
 * @return (Buf)
 */
static Buf pin_command(const Key* k, int sub, int more) {
    Buf b = {0};
    cbor_map(&b, (u64)(2 + more));
    cbor_int(&b, 1);
    cbor_int(&b, k->protocol);
    cbor_int(&b, 2);
    cbor_int(&b, sub);
    return b;
}

/**
 * Agree on a secret with the key.
 * @param k (Key*)
 * @param keys (PinKeys*)
 * @param cose (Buf*) our half, for the commands that follow
 * @return (u8) status
 */
static u8 agree(Key* k, PinKeys* keys, Buf* cose) {
    enum { GET_KEY = 2, ECDH_ES = -25 };

    Buf out = {0}, b = pin_command(k, GET_KEY, 0);
    u8 st = call(k, PIN, &b, &out), xy[64];
    if (st == ST_OK) {
        const Cbor all = cbor_read(buf_str(&out)), theirs = cbor_get(&all, 1);
        EVP_PKEY* mine = ec_new();
        if (theirs.kind == CB_MAP && cose_point(theirs.all, xy) &&
            pin_agree(keys, k->protocol, mine, xy)) {
            ec_point(mine, xy);
            cose_put(cose, ECDH_ES, xy);
        } else
            st = ST_LOST;
        EVP_PKEY_free(mine);
    }
    buf_free(&b);
    buf_free(&out);
    return st;
}

/**
 * Ask how many tries for the PIN are left.
 * @param k (Key*)
 * @return (int) -1 when the key does not tell
 */
static int tries_left(Key* k) {
    enum { GET_RETRIES = 1 };

    Buf out = {0}, b = pin_command(k, GET_RETRIES, 0);
    int left = -1;
    if (call(k, PIN, &b, &out) == ST_OK) {
        const Cbor all = cbor_read(buf_str(&out)), n = cbor_get(&all, 3);
        left = n.kind == CB_UINT ? (int)MIN(n.n, 99) : -1;
    }
    buf_free(&b);
    buf_free(&out);
    return left;
}

/**
 * Get a token, for the PIN or for what the key does by itself to know its user.
 * @param k (Key*)
 * @param pin (const Buf*) NULL: by itself
 * @return (u8) status
 */
static u8 fetch_token(Key* k, const Buf* pin) {
    enum { OLD = 5, BY_ITSELF = 6, BY_PIN = 9 };

    PinKeys keys;
    Buf cose = {0}, out = {0}, sealed = {0}, token = {0};
    u8 st         = agree(k, &keys, &cose), half[32];
    const int sub = !pin ? BY_ITSELF : k->tokens ? BY_PIN : OLD;
    if (st == ST_OK) {
        Buf b = pin_command(k, sub, sub == OLD ? 2 : pin ? 4 : 3);
        cbor_int(&b, 3);
        buf_puts(&b, buf_str(&cose));
        if (pin) {
            sha256(buf_str(pin), half);
            pin_seal(&keys, str_n((char*)half, 16), &sealed);
            cbor_int(&b, 6);
            cbor_bytes(&b, buf_str(&sealed));
        }
        if (sub != OLD) {
            cbor_int(&b, 9);
            cbor_int(&b, k->a->create ? MAY_MAKE | MAY_GET : MAY_GET);
            cbor_int(&b, 10);
            cbor_texts(&b, k->a->rp);
        }
        st = call(k, PIN, &b, &out);
        buf_free(&b);
    }
    if (st == ST_OK) {
        const Cbor all = cbor_read(buf_str(&out)), t = cbor_get(&all, 2);
        const bool ok = t.kind == CB_BYTES && pin_unseal(&keys, t.s, &token) &&
                        (token.n == 16 || token.n == 32);
        if (ok) {
            memcpy(k->token, token.p, token.n);
            k->ntoken = token.n;
        }
        st = ok ? ST_OK : ST_LOST;
    }
    OPENSSL_cleanse(token.p, token.n);
    OPENSSL_cleanse(&keys, sizeof keys);
    OPENSSL_cleanse(half, sizeof half);
    buf_free(&token);
    buf_free(&sealed);
    buf_free(&cose);
    buf_free(&out);
    return st;
}

/**
 * Ask the user for the PIN until it is right.
 * @param k (Key*)
 * @return (CtapEnd) CTAP_DONE when there is a token
 */
static CtapEnd ask_pin(Key* k) {
    if (!k->c.user->pin)
        return CTAP_UNFIT;
    for (bool wrong = false;; wrong = true) {
        Buf pin        = {0};
        const int left = tries_left(k);
        if (!left)
            return CTAP_PIN_LOCKED;
        const bool given = k->c.user->pin(k->c.user->ud, left, wrong, &pin);
        const u8 st      = given ? fetch_token(k, &pin) : ST_CANCEL;
        OPENSSL_cleanse(pin.p, pin.n);
        buf_free(&pin);
        if (st == ST_OK)
            return CTAP_DONE;
        if (st != ST_PIN_WRONG)
            return ended(k, st);
    }
}

/**
 * Have the user known to the key, when that is asked for or the key wants it.
 * @param k (Key*)
 * @return (CtapEnd) CTAP_DONE: go on
 */
static CtapEnd know_user(Key* k) {
    const AuthnAsk* a = k->a;
    const bool can    = k->has_pin || k->can_verify;
    bool need = k->always_verify || a->verify == WISH_MUST || (a->verify == WISH_MAYBE && can);
    if (a->create && k->has_pin && !(k->make_without && a->resident == WISH_NONE))
        need = true;
    if (!need)
        return CTAP_DONE;
    if (!can)
        return a->verify == WISH_MUST || k->always_verify ? CTAP_NO_PIN : CTAP_DONE;
    if (k->can_verify && !k->tokens) {
        k->verify = true;
        return CTAP_DONE;
    }
    if (k->can_verify) {
        const u8 st = fetch_token(k, NULL);
        if (st == ST_OK)
            return CTAP_DONE;
        if (!k->has_pin || st == ST_LOST || st == ST_CANCEL)
            return ended(k, st);
    }
    return ask_pin(k);
}

/**
 * Write how a credential is named.
 * @param b (Buf*)
 * @param id (Str)
 * @return (void)
 */
static void put_id(Buf* b, Str id) {
    cbor_map(b, 2);
    cbor_text(b, "id");
    cbor_bytes(b, id);
    cbor_text(b, "type");
    cbor_text(b, "public-key");
}

/**
 * Write the proof that we have a token, as the two last members of a command.
 * @param k (const Key*)
 * @param b (Buf*)
 * @param at (int) number of the first
 * @return (void)
 */
static void put_proof(const Key* k, Buf* b, int at) {
    if (!k->ntoken)
        return;
    Buf mac = {0};
    pin_mac(k->protocol, str_n((const char*)k->token, k->ntoken), str_n((const char*)k->hash, 32),
            &mac);
    cbor_int(b, at);
    cbor_bytes(b, buf_str(&mac));
    cbor_int(b, at + 1);
    cbor_int(b, k->protocol);
    buf_free(&mac);
}

/**
 * Write a command that signs, for some of the credentials.
 * @param k (const Key*)
 * @param ids (const AuthnId*)
 * @param n (size_t)
 * @param ext (const Buf*) or empty
 * @param touch (bool) false: only to see whether it has one
 * @param app (bool) in the name of the AppID
 * @return (Buf)
 */
static Buf get_command(const Key* k, const AuthnId* ids, size_t n, const Buf* ext, bool touch,
                       bool app) {
    Buf b           = {0};
    const bool opts = !touch || k->verify;
    cbor_map(&b, 2 + (n > 0) + (ext->n > 0) + opts + (k->ntoken ? 2 : 0));
    cbor_int(&b, 1);
    cbor_texts(&b, app ? k->a->appid : k->a->rp);
    cbor_int(&b, 2);
    cbor_bytes(&b, str_n((const char*)k->hash, 32));
    if (n) {
        cbor_int(&b, 3);
        cbor_array(&b, n);
        for (size_t i = 0; i < n; i++)
            put_id(&b, ids[i].id);
    }
    if (ext->n) {
        cbor_int(&b, 4);
        buf_puts(&b, buf_str(ext));
    }
    if (opts) {
        cbor_int(&b, 5);
        cbor_map(&b, (u64)(!touch + (k->verify && touch)));
        if (!touch) {
            cbor_text(&b, "up");
            cbor_bool(&b, false);
        } else {
            cbor_text(&b, "uv");
            cbor_bool(&b, true);
        }
    }
    put_proof(k, &b, 6);
    return b;
}

/**
 * Find a credential of the request that the key has, without a touch.
 * @param k (Key*)
 * @param app (bool) made for the AppID
 * @param status (u8*) of the last command
 * @return (const AuthnId*) or NULL
 */
static const AuthnId* find(Key* k, bool app, u8* status) {
    AuthnId some[64];
    Buf out            = {0};
    const AuthnId* got = NULL;
    *status            = ST_NONE;
    for (size_t i = 0; i < k->a->ids.n && !got;) {
        size_t n = 0;
        for (; i < k->a->ids.n && n < MIN(k->list_max, ARRAY_LEN(some)); i++)
            if (k->a->ids.p[i].id.n && k->a->ids.p[i].id.n <= k->id_max)
                some[n++] = k->a->ids.p[i];
        if (!n)
            break;
        Buf b   = get_command(k, some, n, &(Buf){0}, false, app);
        *status = call(k, GET, &b, &out);
        buf_free(&b);
        if (*status != ST_OK && *status != ST_NONE)
            break;
        if (*status != ST_OK)
            continue;
        const Cbor all = cbor_read(buf_str(&out)), who = cbor_get(&all, 1);
        const Cbor id = cbor_named(&who, "id");
        for (size_t m = 0; m < k->a->ids.n && !got; m++)
            if (id.kind == CB_BYTES ? str_eq(id.s, k->a->ids.p[m].id)
                                    : n == 1 && str_eq(some[0].id, k->a->ids.p[m].id))
                got = &k->a->ids.p[m];
    }
    buf_free(&out);
    return got;
}

/**
 * Return the inputs of prf for a credential.
 * @param a (const AuthnAsk*)
 * @param id (Str)
 * @return (const AuthnSalts*) or NULL
 */
static const AuthnSalts* salts_for(const AuthnAsk* a, Str id) {
    const AuthnSalts* all = NULL;
    for (size_t i = 0; i < a->salts.n; i++) {
        if (!a->salts.p[i].id.n)
            all = &a->salts.p[i];
        else if (str_eq(a->salts.p[i].id, id))
            return &a->salts.p[i];
    }
    return all;
}

/**
 * Write what hmac-secret takes.
 * @param k (Key*)
 * @param s (const AuthnSalts*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_salts(Key* k, const AuthnSalts* s, Buf* b) {
    u8 salts[64];
    Buf cose = {0}, sealed = {0}, mac = {0};
    prf_salt(s->first, salts);
    if (s->two)
        prf_salt(s->second, salts + 32);
    const bool ok = agree(k, &k->prf_keys, &cose) == ST_OK &&
                    pin_seal(&k->prf_keys, str_n((char*)salts, s->two ? 64 : 32), &sealed);
    if (ok) {
        pin_mac(k->protocol, str_n((char*)k->prf_keys.mac, 32), buf_str(&sealed), &mac);
        cbor_map(b, k->protocol == 2 ? 4 : 3);
        cbor_int(b, 1);
        buf_puts(b, buf_str(&cose));
        cbor_int(b, 2);
        cbor_bytes(b, buf_str(&sealed));
        cbor_int(b, 3);
        cbor_bytes(b, buf_str(&mac));
        if (k->protocol == 2) {
            cbor_int(b, 4);
            cbor_int(b, 2);
        }
    }
    buf_free(&cose);
    buf_free(&sealed);
    buf_free(&mac);
    return ok;
}

/**
 * Take the results of prf out of authenticator data.
 * @param k (Key*)
 * @param data (Str)
 * @param name (const char*) of the extension
 * @return (void)
 */
static void take_prf(Key* k, Str data, const char* name) {
    AuthData d;
    Buf b = {0};
    if (!authdata_read(data, &d))
        return;
    const Cbor ext = cbor_read(d.ext), got = cbor_named(&ext, name);
    if (got.kind == CB_BYTES && pin_unseal(&k->prf_keys, got.s, &b) && (b.n == 32 || b.n == 64)) {
        k->r->prf_first = arena_str(&k->r->mem, str_n(b.p, 32));
        if (b.n == 64)
            k->r->prf_second = arena_str(&k->r->mem, str_n(b.p + 32, 32));
    }
    OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
}

/**
 * Write the extensions of a new credential.
 * @param k (Key*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_make_extensions(Key* k, Buf* b) {
    const AuthnAsk* a  = k->a;
    const bool protect = a->protect && k->protect, prf = a->prf && k->prf,
               min = a->min_pin && k->min_pin, eval = prf && k->prf_make && a->salts.n;
    const int n = protect + prf + min + eval;
    if (!n)
        return;
    cbor_map(b, (u64)n);
    if (protect) {
        cbor_text(b, "credProtect");
        cbor_int(b, a->protect);
    }
    if (prf) {
        cbor_text(b, "hmac-secret");
        cbor_bool(b, true);
    }
    if (min) {
        cbor_text(b, "minPinLength");
        cbor_bool(b, true);
    }
    if (eval) {
        cbor_text(b, "hmac-secret-mc");
        if (!put_salts(k, &a->salts.p[0], b))
            cbor_bool(b, false);
    }
}

/**
 * Write the command that makes a credential.
 * @param k (Key*)
 * @param known (const AuthnId*) one that it has and must refuse for, or NULL
 * @param store (bool) it can be found without its name
 * @return (Buf)
 */
static Buf make_command(Key* k, const AuthnId* known, bool store) {
    const AuthnAsk* a = k->a;
    Buf b = {0}, ext = {0};
    put_make_extensions(k, &ext);
    const Str name  = str_cut(a->user_name, NAME_MAX_LEN),
              shown = str_cut(a->user_shown, NAME_MAX_LEN);
    const bool opts = store || k->verify;
    cbor_map(&b, 4 + (known != NULL) + (ext.n > 0) + opts + (k->ntoken ? 2 : 0));
    cbor_int(&b, 1);
    cbor_bytes(&b, str_n((const char*)k->hash, 32));
    cbor_int(&b, 2);
    cbor_map(&b, 2);
    cbor_text(&b, "id");
    cbor_texts(&b, a->rp);
    cbor_text(&b, "name");
    cbor_texts(&b, str_cut(a->rp_name, NAME_MAX_LEN));
    cbor_int(&b, 3);
    cbor_map(&b, 2 + (shown.n > 0));
    cbor_text(&b, "id");
    cbor_bytes(&b, a->user);
    cbor_text(&b, "name");
    cbor_texts(&b, name);
    if (shown.n) {
        cbor_text(&b, "displayName");
        cbor_texts(&b, shown);
    }
    cbor_int(&b, 4);
    cbor_array(&b, (u64)a->nalgs);
    for (int i = 0; i < a->nalgs; i++) {
        cbor_map(&b, 2);
        cbor_text(&b, "alg");
        cbor_int(&b, a->algs[i]);
        cbor_text(&b, "type");
        cbor_text(&b, "public-key");
    }
    if (known) {
        cbor_int(&b, 5);
        cbor_array(&b, 1);
        put_id(&b, known->id);
    }
    if (ext.n) {
        cbor_int(&b, 6);
        buf_puts(&b, buf_str(&ext));
    }
    if (opts) {
        cbor_int(&b, 7);
        cbor_map(&b, (u64)(store + k->verify));
        if (store) {
            cbor_text(&b, "rk");
            cbor_bool(&b, true);
        }
        if (k->verify) {
            cbor_text(&b, "uv");
            cbor_bool(&b, true);
        }
    }
    put_proof(k, &b, 8);
    buf_free(&ext);
    return b;
}

/**
 * Fill in the answer from what the key gives back for a new credential.
 * @param k (Key*)
 * @param out (const Buf*)
 * @return (bool)
 */
static bool read_made(Key* k, const Buf* out) {
    AuthnAnswer* r = k->r;
    const Cbor all = cbor_read(buf_str(out)), fmt = cbor_get(&all, 1), data = cbor_get(&all, 2),
               st = cbor_get(&all, 3);
    AuthData d;
    if (fmt.kind != CB_TEXT || data.kind != CB_BYTES || st.kind != CB_MAP ||
        !authdata_read(data.s, &d) || !answer_made(r, data.s))
        return false;
    if (!str_eq(fmt.s, S("none"))) {
        Buf b = {0};
        cbor_map(&b, 3);
        cbor_text(&b, "fmt");
        cbor_texts(&b, fmt.s);
        cbor_text(&b, "attStmt");
        buf_puts(&b, st.all);
        cbor_text(&b, "authData");
        cbor_bytes(&b, data.s);
        r->make = arena_str(&r->mem, buf_str(&b));
        buf_free(&b);
    }
    const Cbor ext = cbor_read(d.ext);
    r->prf_on      = cbor_true(&ext, "hmac-secret");
    if (k->a->prf && k->prf_make && k->a->salts.n)
        take_prf(k, data.s, "hmac-secret-mc");
    return true;
}

/**
 * Make a credential.
 * @param k (Key*)
 * @return (CtapEnd)
 */
static CtapEnd make(Key* k) {
    const AuthnAsk* a = k->a;
    u8 st;
    if ((a->resident == WISH_MUST && !k->can_store) || (a->large && a->blob_support == WISH_MUST) ||
        (a->protect_must && a->protect > 1 && !k->protect))
        return CTAP_UNFIT;
    const CtapEnd known = know_user(k);
    if (known != CTAP_DONE)
        return known;
    const AuthnId* has = find(k, false, &st);
    if (!has && a->appid.n)
        has = find(k, true, &st);
    if (st == ST_LOST)
        return ended(k, st);
    const bool store = a->resident != WISH_NONE && k->can_store;
    Buf out = {0}, b = make_command(k, has, store);
    st          = call(k, MAKE, &b, &out);
    CtapEnd end = st != ST_OK ? ended(k, st) : read_made(k, &out) ? CTAP_DONE : CTAP_FAILED;
    if (has && st == ST_OK)
        end = CTAP_KNOWN;

    k->r->resident = store || !k->can_store || k->select ? store : -1;
    k->r->via      = k->via;
    buf_free(&b);
    buf_free(&out);
    return end;
}

/**
 * Read one answer to a request to sign.
 * @param all (const Cbor*)
 * @param only (Str) the credential when the key does not name it
 * @param r (AuthnAnswer*)
 * @return (bool)
 */
static bool read_got(const Cbor* all, Str only, AuthnAnswer* r) {
    const Cbor who = cbor_get(all, 1), data = cbor_get(all, 2), sig = cbor_get(all, 3),
               user = cbor_get(all, 4), id = cbor_named(&who, "id"),
               handle = cbor_named(&user, "id");
    AuthData d;
    if (data.kind != CB_BYTES || sig.kind != CB_BYTES || !authdata_read(data.s, &d) ||
        (id.kind != CB_BYTES && !only.n))
        return false;
    r->id   = arena_str(&r->mem, id.kind == CB_BYTES ? id.s : only);
    r->auth = arena_str(&r->mem, data.s);
    r->sig  = arena_str(&r->mem, sig.s);
    r->user = handle.kind == CB_BYTES ? arena_str(&r->mem, handle.s) : (Str){0};
    return true;
}

/**
 * Let the user choose among the accounts that the key has for the site.
 * @param k (Key*)
 * @param n (i64) how many
 * @return (CtapEnd)
 */
static CtapEnd choose(Key* k, i64 n) {
    AuthnAnswer* r = k->r;

    struct {
        Str id, auth, sig, user;
    } got[ACCOUNTS];

    Buf out  = {0};
    int have = 0;
    for (; have < MIN(n, ACCOUNTS); have++) {
        if (have) {
            const u8 st    = call(k, GET_NEXT, NULL, &out);
            const Cbor all = cbor_read(buf_str(&out));
            if (st != ST_OK || !read_got(&all, S(""), r))
                break;
        }
        const Cbor all  = cbor_read(have ? buf_str(&out) : buf_str(&k->info)),
                   user = cbor_get(&all, 4), name = cbor_named(&user, "name"),
                   shown = cbor_named(&user, "displayName");
        got[have].id     = r->id;
        got[have].auth   = r->auth;
        got[have].sig    = r->sig;
        got[have].user   = r->user;
        k->who[have] =
            (AuthnAccount){r->id, r->user, arena_str(&r->mem, name.s), arena_str(&r->mem, shown.s)};
    }
    buf_free(&out);
    const int at = k->c.user->pick ? k->c.user->pick(k->c.user->ud, k->who, have) : 0;
    if (at < 0 || at >= have)
        return CTAP_STOPPED;
    r->id   = got[at].id;
    r->auth = got[at].auth;
    r->sig  = got[at].sig;
    r->user = got[at].user;
    return CTAP_DONE;
}

/**
 * Find which of the listed credentials the key is to sign with.
 * @param k (Key*)
 * @param one (const AuthnId**) NULL when the key is to choose
 * @param many (size_t*) credentials to send for it to choose from
 * @param app (bool*) it is registered under the old name of the site
 * @return (CtapEnd) other than CTAP_DONE when the key has none of them
 */
static CtapEnd which(Key* k, const AuthnId** one, size_t* many, bool* app) {
    const AuthnAsk* a = k->a;
    u8 st             = ST_OK;
    if (!a->ids.n)
        return CTAP_DONE;
    *one = find(k, false, &st);
    if (!*one && a->appid.n && st == ST_NONE) {
        *one = find(k, true, &st);
        *app = *one != NULL;
    }
    const bool hides = st == ST_NONE && k->verify && a->ids.n <= k->list_max;
    if (!*one && !hides)
        return ended(k, st == ST_OK ? ST_NONE : st);
    if (!*one && a->ids.n == 1)
        *one = &a->ids.p[0];
    *many = *one ? 0 : a->ids.n;
    return CTAP_DONE;
}

/**
 * Sign in with a credential.
 * @param k (Key*)
 * @return (CtapEnd)
 */
static CtapEnd get(Key* k) {
    const AuthnAsk* a  = k->a;
    AuthnAnswer* r     = k->r;
    const AuthnId* one = NULL;
    size_t many        = 0;
    bool app           = false;
    CtapEnd end        = know_user(k);
    if (end == CTAP_DONE)
        end = which(k, &one, &many, &app);
    if (end != CTAP_DONE)
        return end;
    Buf ext                 = {0};
    const AuthnSalts* salts = a->prf && k->prf ? salts_for(a, one ? one->id : S("")) : NULL;
    if (salts) {
        cbor_map(&ext, 1);
        cbor_text(&ext, "hmac-secret");
        if (!put_salts(k, salts, &ext))
            ext.n = 0;
    }
    Buf b       = many ? get_command(k, a->ids.p, many, &ext, true, false)
                       : get_command(k, one, one != NULL, &ext, true, app);
    const u8 st = call(k, GET, &b, &k->info);
    buf_free(&b);
    buf_free(&ext);
    if (st != ST_OK)
        return ended(k, st);
    const Cbor all = cbor_read(buf_str(&k->info)), n = cbor_get(&all, 5);
    if (!read_got(&all, one ? one->id : S(""), r))
        return CTAP_FAILED;
    r->used_appid = app;
    if (!one && n.kind == CB_UINT && n.n > 1) {
        const CtapEnd chosen = choose(k, n.n);
        if (chosen != CTAP_DONE)
            return chosen;
    }
    if (salts)
        take_prf(k, r->auth, "hmac-secret");
    return CTAP_DONE;
}

/**
 * Have a security key do what is asked for.
 * @param port (const CtapPort*)
 * @param a (const AuthnAsk*)
 * @param hash (const u8[32]) of the client data
 * @param user (const CtapUser*)
 * @param out (AuthnAnswer*)
 * @return (CtapEnd)
 */
CtapEnd ctap_run(const CtapPort* port, const AuthnAsk* a, const u8 hash[32], const CtapUser* user,
                 AuthnAnswer* out) {
    Key k       = {.c = {.port = port, .user = user}, .a = a, .hash = hash, .r = out};
    CtapEnd end = CTAP_FAILED;
    if (!hid_open(&k.c))
        end = ended(&k, ST_LOST);
    else if (!(k.c.can & HID_CAN_CBOR) || !read_info(&k))
        end = k.c.can & HID_NO_MSG ? CTAP_FAILED : u2f_run(&k.c, a, hash, out);
    else {
        u8 st    = ST_OK;
        Buf none = {0};
        if (user->several && user->several(user->ud) && k.select)
            st = call(&k, SELECT, NULL, &none);
        end = st != ST_OK ? ended(&k, st) : a->create ? make(&k) : get(&k);
        buf_free(&none);
    }
    out->here = end == CTAP_DONE && k.via == VIA_INTERNAL;
    buf_free(&k.info);
    OPENSSL_cleanse(k.token, sizeof k.token);
    OPENSSL_cleanse(&k.prf_keys, sizeof k.prf_keys);
    return end;
}
