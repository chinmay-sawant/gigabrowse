#include "ctap.h"
#include <openssl/rand.h>
#include <time.h>

#define FIRST 57
#define NEXT 59
#define MESSAGE_MAX 7609
#define SILENCE_MS 3000
#define LOOK_MS 100
#define EVERYONE 0xFFFFFFFFu

/**
 * Tell whether the user or the page has given up.
 * @param u (const CtapUser*)
 * @return (bool)
 */
bool ctap_stopped(const CtapUser* u) { return u->stop && atomic_load(u->stop); }

/**
 * Write the number of a channel.
 * @param r (u8*)
 * @param id (u32)
 * @return (void)
 */
static void put_id(u8* r, u32 id) {
    for (int i = 0; i < 4; i++)
        r[i] = (u8)(id >> (24 - 8 * i));
}

/**
 * Read the number of a channel.
 * @param r (const u8*)
 * @return (u32)
 */
static u32 get_id(const u8* r) { return (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3]; }

/**
 * Send a message.
 * @param c (Channel*)
 * @param cmd (u8)
 * @param data (Str)
 * @return (bool)
 */
static bool send_all(Channel* c, u8 cmd, Str data) {
    u8 r[HID_REPORT] = {0};
    if (data.n > MESSAGE_MAX)
        return false;
    put_id(r, c->id);
    r[4]     = cmd | 0x80;
    r[5]     = (u8)(data.n >> 8);
    r[6]     = (u8)data.n;
    size_t n = MIN(data.n, (size_t)FIRST);
    memcpy(r + 7, data.p, n);
    bool ok = c->port->send(c->port->ud, r);
    for (u8 seq = 0; ok && n < data.n; seq++) {
        const size_t some = MIN(data.n - n, (size_t)NEXT);
        memset(r + 4, 0, sizeof r - 4);
        r[4] = seq;
        memcpy(r + 5, data.p + n, some);
        n += some;
        ok = c->port->send(c->port->ud, r);
    }
    c->gone |= !ok;
    return ok;
}

/**
 * Receive the next report of our channel.
 * @param c (Channel*)
 * @param r (u8[HID_REPORT])
 * @param until (f64) now_ms
 * @return (int) 1, 0 when none came, -1 when the key is gone
 */
static int next_report(Channel* c, u8 r[HID_REPORT], f64 until) {
    for (;;) {
        const f64 left = until - now_ms();
        const int got  = c->port->recv(c->port->ud, r, (int)CLAMP(left, 0, LOOK_MS));
        if (got < 0)
            c->gone = true;
        if (got < 0 || (got && get_id(r) == c->id))
            return got;
        if (left <= 0 || (!got && ctap_stopped(c->user)))
            return 0;
    }
}

/**
 * Receive the rest of a message whose first report is there.
 * @param c (Channel*)
 * @param r (u8[HID_REPORT]) the first one; overwritten
 * @param out (Buf*)
 * @return (bool)
 */
static bool receive_rest(Channel* c, u8 r[HID_REPORT], Buf* out) {
    const size_t whole = (size_t)r[5] << 8 | r[6];
    buf_put(out, r + 7, MIN(whole, (size_t)FIRST));
    for (u8 seq = 0; out->n < whole; seq++) {
        if (next_report(c, r, now_ms() + SILENCE_MS) != 1 || r[4] != seq)
            return false;
        buf_put(out, r + 5, MIN(whole - out->n, (size_t)NEXT));
    }
    return whole <= MESSAGE_MAX;
}

/**
 * Wait a little.
 * @param ms (int)
 * @return (void)
 */
static void rest(int ms) { nanosleep(&(struct timespec){0, ms * 1000000L}, NULL); }

/**
 * Send a message and wait for the answer, for as long as the key says that it is at work.
 * @param c (Channel*)
 * @param cmd (u8)
 * @param data (Str)
 * @param out (Buf*) replaced by the answer
 * @return (bool)
 */
bool hid_call(Channel* c, u8 cmd, Str data, Buf* out) {
    enum { WANTS_TOUCH = 2, BUSY = 6, TRIES = 20 };

    u8 r[HID_REPORT];
    bool told = false, touch = false;
    out->n = 0;
    if (ctap_stopped(c->user) || !send_all(c, cmd, data))
        return false;
    f64 until = now_ms() + SILENCE_MS;
    for (int tries = 0;;) {
        if (!told && ctap_stopped(c->user)) {
            told  = true;
            until = now_ms() + SILENCE_MS / 3;
            if (!send_all(c, HID_CANCEL, S("")))
                return false;
        }
        const int got = next_report(c, r, MIN(until, now_ms() + LOOK_MS));
        if (got < 0 || (!got && now_ms() >= until))
            return false;
        if (!got)
            continue;
        const u8 kind = r[4] & 0x7F;
        if (kind == HID_ALIVE) {
            until = told ? until : now_ms() + SILENCE_MS;
            if (r[7] == WANTS_TOUCH && !touch && c->user->touch)
                c->user->touch(c->user->ud);
            touch = r[7] == WANTS_TOUCH;
        } else if (kind == HID_ERROR && r[7] == BUSY && ++tries < TRIES && !told) {
            rest(LOOK_MS);
            if (!send_all(c, cmd, data))
                return false;
            until = now_ms() + SILENCE_MS;
        } else if (kind == cmd)
            return receive_rest(c, r, out) && !told;
        else if (kind == HID_ERROR)
            return false;
    }
}

/**
 * Get a channel of our own.
 * @param c (Channel*) with port and user
 * @return (bool)
 */
bool hid_open(Channel* c) {
    enum { NONCE = 8, TRIES = 3 };

    u8 nonce[NONCE], r[HID_REPORT];
    c->id = EVERYONE;
    for (int i = 0; i < TRIES && !c->gone && !ctap_stopped(c->user); i++) {
        if (RAND_bytes(nonce, NONCE) != 1 || !send_all(c, HID_INIT, str_n((char*)nonce, NONCE)))
            return false;
        const f64 until = now_ms() + SILENCE_MS / 3;
        while (next_report(c, r, until) == 1)
            if ((r[4] & 0x7F) == HID_INIT && !memcmp(r + 7, nonce, NONCE)) {
                c->id  = get_id(r + 15);
                c->can = r[23];
                return true;
            }
    }
    return false;
}
