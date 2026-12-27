#include "internal.h"
#include <math.h>
#include <openssl/md5.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

enum { MAX_ALLOWED = 64, LIFETIME_S = 600, MAX_TRIES = 6 };

#define SURE_MS 7000.
#define ALLOW_AGAIN_MS 200000.

struct Turn {
    TurnHost h;
    TurnState state;
    Buf user, password, realm, nonce;
    u8 key[16];
    bool known;
    u8 id[12];
    int asked;
    int tries, refusals;
    f64 due, refresh_at;
    RtcAddr relayed;

    struct {
        RtcAddr peer;
        f64 at;
    } allowed[MAX_ALLOWED];

    int nallowed;
};

/**
 * Make a client of a relay; turn_tick makes it ask.
 * @param h (const TurnHost*) copied
 * @param user (Str)
 * @param password (Str)
 * @return (Turn*)
 */
Turn* turn_new(const TurnHost* h, Str user, Str password) {
    Turn* t = xcalloc(1, sizeof *t);
    t->h    = *h;
    buf_puts(&t->user, user);
    buf_puts(&t->password, password);
    t->refresh_at = INFINITY;
    return t;
}

/**
 * Append what every signed request has, sign it and send it.
 * @param t (Turn*)
 * @param b (Buf*)
 * @return (void)
 */
static void finish(Turn* t, Buf* b) {
    if (t->known) {
        stun_put(b, AT_USERNAME, buf_str(&t->user));
        stun_put(b, AT_REALM, buf_str(&t->realm));
        stun_put(b, AT_NONCE, buf_str(&t->nonce));
    }
    stun_end(b, str_n((const char*)t->key, t->known ? sizeof t->key : 0));
    t->h.send(t->h.ud, buf_str(b));
}

/**
 * Ask for an address, or for more time.
 * @param t (Turn*)
 * @param method (int)
 * @param seconds (u32) 0: give it back
 * @param now (f64)
 * @return (void)
 */
static void ask(Turn* t, int method, u32 seconds, f64 now) {
    Buf b = {0};
    if (!t->tries)
        RAND_bytes(t->id, sizeof t->id);
    stun_begin(&b, method | STUN_REQUEST, t->id);
    if (method == STUN_ALLOCATE)
        stun_put_number(&b, AT_TRANSPORT, 17u << 24, 4);
    stun_put_number(&b, AT_LIFETIME, seconds, 4);
    finish(t, &b);
    buf_free(&b);
    t->asked = method;
    t->due   = now + (t->h.sure ? SURE_MS : 250. * (1 << MIN(t->tries, 5)));
    t->tries++;
}

/**
 * Give the address back and free the client.
 * @param t (Turn*) NULL is allowed
 * @return (void)
 */
void turn_free(Turn* t) {
    if (!t)
        return;
    if (t->state == TURN_OPEN)
        ask(t, STUN_REFRESH, 0, 0);
    buf_free(&t->user);
    buf_free(&t->password);
    buf_free(&t->realm);
    buf_free(&t->nonce);
    free(t);
}

/**
 * Do what is due.
 * @param t (Turn*)
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 turn_tick(Turn* t, f64 now) {
    if (t->state == TURN_FAILED)
        return INFINITY;
    if (now >= t->refresh_at) {
        t->tries      = 0;
        t->refresh_at = INFINITY;
        ask(t, STUN_REFRESH, LIFETIME_S, now);
    } else if ((t->state == TURN_ASKING && !t->asked) || (t->asked && now >= t->due)) {
        if (t->tries >= (t->h.sure ? 1 : MAX_TRIES))
            t->state = TURN_FAILED;
        else
            ask(t, t->state == TURN_ASKING ? STUN_ALLOCATE : STUN_REFRESH, LIFETIME_S, now);
    }
    return t->state == TURN_FAILED ? INFINITY : MIN(t->asked ? t->due : INFINITY, t->refresh_at);
}

/**
 * Take over realm and nonce of a refusal, and ask again with the password.
 * @param t (Turn*)
 * @param m (const Stun*)
 * @param now (f64)
 * @return (void)
 */
static void refused(Turn* t, const Stun* m, f64 now) {
    const u64 code  = stun_number(m, AT_ERROR, 4);
    const int error = (int)((code >> 8 & 7) * 100 + (code & 255));
    const Str realm = stun_get(m, AT_REALM), nonce = stun_get(m, AT_NONCE);
    if ((error != 401 && error != 438) || !nonce.n || ++t->refusals > 3 ||
        (error == 401 && t->known)) {
        t->state = TURN_FAILED;
        return;
    }
    if (realm.n) {
        t->realm.n = 0;
        buf_puts(&t->realm, realm);
    }
    t->nonce.n = 0;
    buf_puts(&t->nonce, nonce);
    Buf b = {0};
    buf_printf(&b, STR_FMT ":" STR_FMT ":" STR_FMT, STR_ARG(buf_str(&t->user)),
               STR_ARG(buf_str(&t->realm)), STR_ARG(buf_str(&t->password)));
    EVP_Digest(b.p, b.n, t->key, NULL, EVP_md5(), NULL);
    buf_free(&b);
    t->known = true;
    t->tries = 0;
    ask(t, t->asked, LIFETIME_S, now);
}

/**
 * Take a packet of the server.
 * @param t (Turn*)
 * @param packet (Str)
 * @param now (f64)
 * @param from (RtcAddr*) gets the peer
 * @param data (Str*) and what it sent; borrows from packet
 * @return (bool) false: there is nothing in it for others
 */
bool turn_packet(Turn* t, Str packet, f64 now, RtcAddr* from, Str* data) {
    Stun m;
    if (!stun_parse(packet, &m))
        return false;
    if (m.type == (STUN_DATA | STUN_INDICATION)) {
        *data = stun_get(&m, AT_DATA);
        return t->state == TURN_OPEN && data->n && stun_address(&m, AT_PEER, from);
    }
    if (!t->asked || memcmp(m.id, t->id, 12) || (m.type & ~STUN_CLASS) != t->asked)
        return false;
    if ((m.type & STUN_CLASS) == STUN_ERROR) {
        refused(t, &m, now);
        return false;
    }
    if (t->known && !stun_signed(&m, str_n((const char*)t->key, sizeof t->key)))
        return false;
    const f64 seconds = (f64)stun_number(&m, AT_LIFETIME, 4);
    t->refresh_at     = now + CLAMP(seconds / 2, 30, 1800) * 1000;
    t->refusals       = 0;
    if (t->asked == STUN_ALLOCATE)
        t->state = stun_address(&m, AT_RELAYED, &t->relayed) ? TURN_OPEN : TURN_FAILED;
    t->asked = 0;
    t->tries = 0;
    return false;
}

/**
 * Have the server let packets of a peer through, unless it does already.
 * @param t (Turn*)
 * @param peer (const RtcAddr*)
 * @param now (f64)
 * @return (bool) false when there are too many
 */
static bool allow(Turn* t, const RtcAddr* peer, f64 now) {
    int i = 0;
    while (i < t->nallowed && !rtc_addr_same(&t->allowed[i].peer, peer))
        i++;
    if (i == MAX_ALLOWED)
        return false;
    if (i == t->nallowed) {
        t->allowed[t->nallowed++].peer = *peer;
        t->allowed[i].at               = -INFINITY;
    }
    if (now - t->allowed[i].at < ALLOW_AGAIN_MS)
        return true;
    t->allowed[i].at = isinf(t->allowed[i].at) ? now - ALLOW_AGAIN_MS + 1000 : now;
    Buf b            = {0};
    u8 id[12];
    RAND_bytes(id, sizeof id);
    stun_begin(&b, STUN_PERMISSION | STUN_REQUEST, id);
    stun_put_address(&b, AT_PEER, peer);
    finish(t, &b);
    buf_free(&b);
    return true;
}

/**
 * Send bytes to a peer.
 * @param t (Turn*) open
 * @param to (const RtcAddr*)
 * @param bytes (Str)
 * @param now (f64)
 * @return (void)
 */
void turn_send(Turn* t, const RtcAddr* to, Str bytes, f64 now) {
    if (t->state != TURN_OPEN || !allow(t, to, now))
        return;
    Buf b = {0};
    u8 id[12];
    RAND_bytes(id, sizeof id);
    stun_begin(&b, STUN_SEND | STUN_INDICATION, id);
    stun_put_address(&b, AT_PEER, to);
    stun_put(&b, AT_DATA, bytes);
    stun_end(&b, S(""));
    t->h.send(t->h.ud, buf_str(&b));
    buf_free(&b);
}

/**
 * The server cannot be reached any more.
 * @param t (Turn*)
 * @return (void)
 */
void turn_break(Turn* t) { t->state = TURN_FAILED; }

/**
 * Return how it stands.
 * @param t (const Turn*)
 * @return (TurnState)
 */
TurnState turn_state(const Turn* t) { return t->state; }

/**
 * Return the address at the relay.
 * @param t (const Turn*) open
 * @return (const RtcAddr*)
 */
const RtcAddr* turn_address(const Turn* t) { return &t->relayed; }
