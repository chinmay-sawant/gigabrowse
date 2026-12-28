#include "phones.h"
#include "message.h"
#include "package.h"
#include "vault.h"
#include "window_priv.h"
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdio.h>

#define APART 600
#define CODE_MS (2 * 6e4)
#define KEEP_MS (10 * 6e4)
#define CALL_MS 5000.
#define SECOND_CALL_MS 3000.
#define PROVE_MS 5000.
#define CROSS_MS 10000.
#define TRIES 3
#define DEATHS 3

f64 phones_seek_ms = 3 * 6e4, phones_ask_ms = 30000;

static struct {
    bool loaded, on, opened;
    Buf id, key, cert, open;
    char* name;
    VEC(Phone) phones;
    VEC(PhoneNet) nets;
    VEC(PhoneGuest) guests;
    VEC(PhoneItem) items;
    VEC(OsAddr) refused;
    char net[33], router[48];
    OsAddr me;
    u16 port;
    const char* bad;
    f64 seeking;
    f64 call;
    f64 deaths[DEATHS];
    int ids;
    int tries;
    int told;
    bool changed;
} g;

/**
 * Return the name of the secret of this profile.
 * @param out (char*)
 * @param cap (size_t)
 * @return (const char*) out
 */
static const char* secret_name(char* out, size_t cap) {
    return secret_named(SECRET_PHONES, app_home()->prof.dir, out, cap);
}

/**
 * Append a line with a word, a text, and bytes in hexadecimal.
 * @param t (Buf*)
 * @param word (Str)
 * @param a (Str)
 * @param b (Str)
 * @param bytes (Str)
 * @return (void)
 */
static void put_line(Buf* t, Str word, Str a, Str b, Str bytes) {
    Buf hex = {0};
    buf_reserve(&hex, 2 * bytes.n + 1);
    hex_put(&hex, (const u8*)bytes.p, bytes.n);
    put_rec(t, 4, (Str[]){word, a, b, buf_str(&hex)});
    secret_free(&hex);
}

/**
 * Write down who this computer is, the phones and the networks.
 * @return (bool)
 */
static bool save(void) {
    char name[2048];
    Buf t = {0};
    buf_reserve(&t, 32 << 10);
    put_line(&t, S("me"), buf_str(&g.id), str_c(g.name), buf_str(&g.key));
    put_line(&t, S("cert"), S(""), S(""), buf_str(&g.cert));
    for (size_t i = 0; i < g.phones.n; i++)
        put_line(&t, S("phone"), str_c(g.phones.p[i].id), str_c(g.phones.p[i].name),
                 buf_str(&g.phones.p[i].cert));
    for (size_t i = 0; i < g.nets.n && !os_brand.mobile; i++)
        put_line(&t, S("net"), str_c(g.nets.p[i].id), str_c(g.nets.p[i].name), S(""));
    const bool ok = secret_write(secret_name(name, sizeof name), buf_str(&t)) == SECRET_OK;
    secret_free(&t);
    return ok;
}

/**
 * Read bytes in hexadecimal.
 * @param s (Str)
 * @param most (size_t)
 * @param out (Buf*) empty
 * @return (bool)
 */
static bool bytes_of(Str s, size_t most, Buf* out) {
    const size_t n = s.n / 2;
    if (!n || n > most || s.n % 2)
        return false;
    buf_reserve(out, n);
    out->n = n;
    return hex_read(s, (u8*)out->p, n);
}

/**
 * Take over a line of the secret.
 * @param f (const Str*) four
 * @return (void)
 */
static void read_line(const Str* f) {
    if (str_eq(f[0], S("me")) && phone_id_ok(f[1]) && bytes_of(f[3], PHONE_CERT, &g.key)) {
        buf_puts(&g.id, f[1]);
        set_z(&g.name, f[2]);
    } else if (str_eq(f[0], S("cert")))
        bytes_of(f[3], PHONE_CERT, &g.cert);
    else if (str_eq(f[0], S("phone")) && phone_id_ok(f[1]) && g.phones.n < PHONES_MOST) {
        Phone p = {0};
        if (!bytes_of(f[3], PHONE_CERT, &p.cert)) {
            buf_free(&p.cert);
            return;
        }
        p.id   = str_dupz(f[1]);
        p.name = str_dupz(f[2]);
        vec_push(&g.phones, p);
    } else if (str_eq(f[0], S("net")) && f[1].n == 32 && g.nets.n < PHONE_NETS) {
        PhoneNet n = {.name = str_dupz(f[2])};
        memcpy(n.id, f[1].p, 32);
        vec_push(&g.nets, n);
    }
}

/**
 * Read the secret.
 * @return (bool) false: there is none, or it cannot be had
 */
static bool load(void) {
    char name[2048];
    Buf t = {0};
    Str f[4];
    size_t pos = 0;
    if (secret_read(secret_name(name, sizeof name), &t) == SECRET_OK)
        for (int n; (n = next_rec(&t, &pos, f, 4)) > 0;)
            if (n == 4)
                read_line(f);
    secret_free(&t);
    return g.id.n && g.key.n && g.cert.n && phone_open_half(buf_str(&g.cert), &g.open);
}

/**
 * Forget something that was sent.
 * @param i (size_t)
 * @return (void)
 */
static void item_drop(size_t i) {
    PhoneItem* t      = &g.items.p[i];
    char* const all[] = {t->phone, t->from, t->text, t->link, t->host, t->frame};
    for (size_t k = 0; k < ARRAY_LEN(all); k++) {
        if (all[k])
            OPENSSL_cleanse(all[k], strlen(all[k]));
        free(all[k]);
    }
    OPENSSL_cleanse(t->code, sizeof t->code);
    vec_remove(&g.items, i);
    g.changed = true;
}

/**
 * Forget somebody who is not paired.
 * @param i (size_t)
 * @return (void)
 */
static void guest_drop(size_t i) {
    PhoneGuest* a = &g.guests.p[i];
    free(a->id);
    free(a->name);
    buf_free(&a->cert);
    buf_free(&a->open);
    phone_proof_end(&a->proof);
    vec_remove(&g.guests, i);
    g.changed = true;
}

/**
 * Forget a phone.
 * @param i (size_t)
 * @return (void)
 */
static void phone_drop(size_t i) {
    free(g.phones.p[i].id);
    free(g.phones.p[i].name);
    buf_free(&g.phones.p[i].cert);
    vec_remove(&g.phones, i);
    g.changed = true;
}

/**
 * Forget everything in memory, but not what is written down.
 * @return (void)
 */
static void clear(void) {
    pdoor_close();
    while (g.items.n)
        item_drop(0);
    while (g.guests.n)
        guest_drop(0);
    while (g.phones.n)
        phone_drop(0);
    for (size_t i = 0; i < g.nets.n; i++)
        free(g.nets.p[i].name);
    vec_free(&g.items);
    vec_free(&g.guests);
    vec_free(&g.refused);
    vec_free(&g.phones);
    vec_free(&g.nets);
    secret_free(&g.key);
    buf_free(&g.id);
    buf_free(&g.cert);
    buf_free(&g.open);
    free(g.name);
    memset(&g, 0, sizeof g);
    g.loaded = true;
}

/**
 * Find a phone by its id.
 * @param id (Str)
 * @return (Phone*) or NULL
 */
static Phone* phone_by(Str id) {
    for (size_t i = 0; i < g.phones.n; i++)
        if (str_eq(str_c(g.phones.p[i].id), id))
            return &g.phones.p[i];
    return NULL;
}

/**
 * Find the phone that speaks over a connection.
 * @param conn (u32)
 * @return (Phone*) or NULL
 */
static Phone* phone_on(u32 conn) {
    for (size_t i = 0; i < g.phones.n; i++)
        if (conn && g.phones.p[i].conn == conn)
            return &g.phones.p[i];
    return NULL;
}

/**
 * Find somebody who is not paired by the connection.
 * @param conn (u32)
 * @return (PhoneGuest*) or NULL
 */
static PhoneGuest* guest_on(u32 conn) {
    for (size_t i = 0; i < g.guests.n; i++)
        if (g.guests.p[i].conn == conn)
            return &g.guests.p[i];
    return NULL;
}

/**
 * Tell whether the network that this computer is in is one of the user's.
 * @return (bool)
 */
static bool is_own(void) {
    for (size_t i = 0; i < g.nets.n; i++)
        if (*g.net && !strcmp(g.nets.p[i].id, g.net))
            return true;
    return false;
}

/**
 * Tell whether the user is looking for a phone.
 * @return (bool)
 */
static bool seeking(void) { return g.seeking > now_ms(); }

/**
 * Tell whether the user has said no to a device at an address in this search.
 * @param at (const OsAddr*)
 * @return (bool)
 */
static bool refused(const OsAddr* at) {
    for (size_t i = 0; i < g.refused.n; i++)
        if (!memcmp(g.refused.p[i].ip, at->ip, 4))
            return true;
    return false;
}

/**
 * Give an order about a connection.
 * @param what (PhoneWhat)
 * @param conn (u32)
 * @param on (bool)
 * @param time (u64)
 * @return (void)
 */
static void order(PhoneWhat what, u32 conn, bool on, u64 time) {
    pdoor_order(&(PhoneMsg){.what = what, .conn = conn, .on = on, .time = time}, NULL);
}

/**
 * Tell all devices in the network where this one listens.
 * @return (void)
 */
static void call(void) {
    Buf b = {0};
    if (!g.port)
        return;
    phone_announce(buf_str(&g.id), str_c(g.name), g.port, &b);
    pdoor_order(&(PhoneMsg){.what = DOOR_CALL, .data = buf_str(&b)}, NULL);
    buf_free(&b);
}

/**
 * End a question, and say why.
 * @param a (PhoneGuest*)
 * @param why (const char*) or NULL
 * @return (void)
 */
static void ask_end(PhoneGuest* a, const char* why) {
    a->ask = a->began = false;
    a->yes = a->agreed = false;
    *a->key            = 0;
    g.bad              = why;
    g.changed          = true;
    phone_proof_end(&a->proof);
}

/**
 * Begin a question, without characters yet.
 * @param a (PhoneGuest*)
 * @param here (bool) the user has begun it
 * @return (void)
 */
static void ask_begin(PhoneGuest* a, bool here) {
    ask_end(a, NULL);
    a->ask   = true;
    a->began = here;
    a->due   = now_ms() + (here ? phones_ask_ms : PROVE_MS);
    if (a->ours)
        phone_proof_new(&a->proof, buf_str(&g.cert), buf_str(&a->cert));
}

/**
 * Send a step of pairing to one of our own browsers.
 * @param conn (u32)
 * @param step (PhoneStep)
 * @param data (Str)
 * @return (void)
 */
static void prove(u32 conn, PhoneStep step, Str data) {
    pdoor_order(&(PhoneMsg){.what = PHONE_PROVE, .conn = conn, .n = step, .data = data}, NULL);
}

/**
 * Keep a phone when the user and the phone have both said yes.
 * @param a (PhoneGuest*)
 * @return (void)
 */
static void pair_when_agreed(PhoneGuest* a) {
    if (!a->yes || !a->agreed || g.phones.n >= PHONES_MOST)
        return;
    Phone p = {.id      = str_dupz(str_c(a->id)),
               .name    = str_dupz(str_c(a->name)),
               .conn    = a->conn,
               .dialled = a->dialled,
               .since   = a->since};
    buf_puts(&p.cert, buf_str(&a->cert));
    vec_push(&g.phones, p);
    order(PHONE_TRUST, a->conn, true, 0);
    guest_drop((size_t)(a - g.guests.p));
    g.seeking = 0;
    g.bad     = save()            ? NULL
                : os_brand.mobile ? "The computer is connected, but the system did not store that."
                                  : "The phone is connected, but the system did not store that.";
}

/**
 * Tell whether a question is open.
 * @return (bool)
 */
static bool asking(void) {
    for (size_t i = 0; i < g.guests.n; i++)
        if (g.guests.p[i].ask)
            return true;
    return false;
}

/**
 * Close all connections with an address that are not paired, and take none in this search.
 * @param at (OsAddr)
 * @return (void)
 */
static void refuse(OsAddr at) {
    vec_push(&g.refused, at);
    for (size_t i = g.guests.n; i-- > 0;)
        if (refused(&g.guests.p[i].at)) {
            order(PHONE_CLOSE, g.guests.p[i].conn, false, 0);
            guest_drop(i);
        }
}

/**
 * End a pairing that the other side has ended or lost.
 * @param p (Phone*)
 * @return (void)
 */
static void phone_ended(Phone* p) {
    const u32 conn = p->conn;
    phone_drop((size_t)(p - g.phones.p));
    save();
    order(PHONE_CLOSE, conn, false, 0);
}

/**
 * Take over that the other side does not want to be paired.
 * @param a (PhoneGuest*)
 * @return (void)
 */
static void on_no(PhoneGuest* a) {
    if (!a->ask)
        return;
    if (a->ours && !*a->key)
        ask_end(a, a->began ? "The other device did not take the question. Open this page there, "
                              "look for devices, and try it again."
                            : NULL);
    else
        ask_end(a, a->ours           ? "The other device said no."
                   : os_brand.mobile ? "The computer said no."
                                     : "The phone said no.");
}

/**
 * Handle what a phone says about being paired; only a question of the user begins it.
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void on_asked(const PhoneMsg* m) {
    Phone* p      = phone_on(m->conn);
    PhoneGuest* a = guest_on(m->conn);
    if (p && (!m->on || m->time))
        phone_ended(p);
    if (!a)
        return;
    if (!m->on)
        on_no(a);
    else if (a->ours)
        order(PHONE_ASK, a->conn, false, 0);
    else if (a->ask) {
        a->agreed = true;
        a->due    = now_ms() + 2 * phones_ask_ms;
        g.changed = true;
        pair_when_agreed(a);
    } else if (m->time && seeking() && !asking()) {
        order(PHONE_ASK, a->conn, false, 0);
        ask_end(a, "A device asks to be connected. If it is yours, choose Connect next to its "
                   "name here.");
    }
}

/**
 * Decide whether one of our own browsers may ask now, and make ready for it.
 * @param a (PhoneGuest*)
 * @return (bool)
 */
static bool may_ask(PhoneGuest* a) {
    if (!a->ours || !seeking() || asking() || !pages_shown(LIB_PHONE))
        return false;
    if (g.tries >= TRIES) {
        g.bad     = "Devices asked too often. Look again to go on.";
        g.changed = true;
        return false;
    }
    g.tries++;
    ask_begin(a, false);
    return true;
}

/**
 * Handle a step of pairing with one of our own browsers; a wrong one ends its tries.
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void on_proof(const PhoneMsg* m) {
    Phone* p             = phone_on(m->conn);
    PhoneGuest* a        = guest_on(m->conn);
    const PhoneStep step = (PhoneStep)m->n;
    PhoneStep reply      = STEP_NONE;
    u8 out[PHONE_PROOF_N];
    if (p && step == STEP_COMMIT)
        phone_ended(p);
    if (!a || (!a->ask && step != STEP_COMMIT))
        return;
    if (!a->ask && !may_ask(a)) {
        order(PHONE_ASK, a->conn, false, 0);
        return;
    }
    if (!a->ours || !phone_proof_take(&a->proof, step, m->data, &reply, out)) {
        order(PHONE_ASK, a->conn, false, 0);
        ask_end(a, "The other device did not follow the pairing steps, so nothing was connected. "
                   "Somebody else may be in this network.");
        refuse(a->at);
        return;
    }
    if (reply)
        prove(a->conn, reply, str_n((char*)out, sizeof out));
    if (a->proof.at == PROOF_SHOWN && !*a->key) {
        memcpy(a->key, a->proof.key, sizeof a->key);
        a->due    = now_ms() + 2 * phones_ask_ms;
        g.changed = true;
    }
    if (step == STEP_YES) {
        a->agreed = true;
        a->due    = now_ms() + 2 * phones_ask_ms;
        g.changed = true;
        pair_when_agreed(a);
    }
}

/**
 * Append a name in quotes, as names of strangers are to be shown.
 * @param name (const char*)
 * @param b (Buf*)
 * @return (void)
 */
void phones_put_name(const char* name, Buf* b) {
    buf_printf(b, "\xE2\x80\x9C%s\xE2\x80\x9D", name);
}

/**
 * Open or copy what the message is about; its button.
 * @param w (Win*)
 * @return (void)
 */
static void take_told(Win* w) { phones_take(w, g.told); }

/**
 * Say in the window in front that something has come, with a button for it.
 * @param t (const PhoneItem*)
 * @return (void)
 */
static void say_item(const PhoneItem* t) {
    Win* w = app_home()->front;
    Buf b  = {0};
    if (!w || t->kind == GIFT_NOTE)
        return;
    if (t->kind == GIFT_FILE)
        buf_puts(&b, tr_text(S("Files are not accepted. One was sent by ")));
    else if (t->kind == GIFT_LARGE)
        buf_puts(&b, tr_text(S("The text is too long. It was sent by ")));
    else if (*t->link && t->kind != GIFT_PAGE)
        buf_puts(&b, tr_text(S("Text with a link from ")));
    else
        buf_puts(&b, t->kind == GIFT_PAGE ? tr_text(S("Page from ")) : tr_text(S("Text from ")));
    phones_put_name(t->phone, &b);
    if (*t->link)
        buf_printf(&b, ": " STR_FMT, STR_ARG(str_cut(url_host_of(str_c(t->link)), 60)));
    buf_putc(&b, 0);
    if (t->kind == GIFT_FILE || t->kind == GIFT_LARGE)
        win_toast(w, b.p, 0);
    else {
        g.told = t->id;
        win_toast_call(w, b.p, *t->link ? "Open" : "Copy", take_told);
    }
    buf_free(&b);
}

/**
 * Keep what a paired phone has sent, and say so.
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void on_got(const PhoneMsg* m) {
    const Phone* p   = phone_on(m->conn);
    const bool plain = m->n == GIFT_TEXT || m->n == GIFT_CLIP;
    const Str link   = m->n == GIFT_PAGE ? m->text : m->link;
    if (!p || (m->n == GIFT_PAGE && !url_of_web(link)))
        return;
    PhoneItem t = {.id        = ++g.ids,
                   .kind      = (PhoneGift)m->n,
                   .phone     = str_dupz(str_c(p->name)),
                   .from      = str_dupz(m->name),
                   .text      = str_dupz(plain ? m->text : S("")),
                   .link      = str_dupz(url_of_web(link) ? link : S("")),
                   .host      = str_dupz(m->host),
                   .frame     = str_dupz(m->frame),
                   .code_till = boot_ms() + CODE_MS,
                   .till      = boot_ms() + (plain || m->n == GIFT_PAGE ? KEEP_MS : CODE_MS)};
    snprintf(t.code, sizeof t.code, STR_FMT, STR_ARG(str_cut(m->code, PHONE_CODE)));
    while (g.items.n >= PHONE_ITEMS)
        item_drop(0);
    vec_push(&g.items, t);
    g.changed = true;
    say_item(&vec_last(&g.items));
    Win* w = app_home()->front;
    if (*t.code && w && !app.in_page)
        login_look(w, false);
    if (t.kind == GIFT_FILE || t.kind == GIFT_LARGE)
        item_drop(g.items.n - 1);
}

/**
 * Return the last code that was sent and is for a page.
 * @param at (Str) the origin of the page
 * @param top (Str) the address of the tab
 * @return (const PhoneItem*) or NULL
 */
const PhoneItem* phones_code(Str at, Str top) {
    for (size_t i = g.items.n; i-- > 0;) {
        const PhoneItem* t = &g.items.p[i];
        MessageCode c      = {0};
        if (!*t->code || t->code_till <= boot_ms())
            continue;
        snprintf(c.code, sizeof c.code, "%s", t->code);
        snprintf(c.host, sizeof c.host, "%s", t->host);
        snprintf(c.frame, sizeof c.frame, "%s", t->frame);
        return message_code_for(&c, at, top) ? t : NULL;
    }
    return NULL;
}

/**
 * Return something that was sent.
 * @param i (int) counted from the last one
 * @return (const PhoneItem*) or NULL
 */
const PhoneItem* phones_item(int i) {
    return i >= 0 && (size_t)i < g.items.n ? &g.items.p[g.items.n - 1 - (size_t)i] : NULL;
}

/**
 * Return something that was sent by its number.
 * @param id (int)
 * @return (const PhoneItem*) or NULL
 */
const PhoneItem* phones_item_by(int id) {
    for (size_t i = 0; i < g.items.n; i++)
        if (g.items.p[i].id == id)
            return &g.items.p[i];
    return NULL;
}

/**
 * Forget something that was sent and used.
 * @param id (int)
 * @return (void)
 */
void phones_item_done(int id) {
    for (size_t i = g.items.n; i-- > 0;)
        if (g.items.p[i].id == id)
            item_drop(i);
}

/**
 * Open the link of what was sent, or copy its text.
 * @param w (Win*)
 * @param item (int)
 * @return (void)
 */
void phones_take(Win* w, int item) {
    const PhoneItem* t = phones_item_by(item);
    if (!t)
        return;
    if (t->kind == GIFT_NOTE && *t->code)
        win_toast(w, secret_copy(str_c(t->code)) ? "Code copied" : "The code was not copied", 0);
    else if (*t->link)
        link_arrived(str_c(t->link), S("phone"));
    else if (*t->text) {
        plat_clip_write(str_c(t->text));
        win_toast(w, "Copied", 0);
    }
    phones_item_done(item);
}

/**
 * Take over in which network this computer is, and listen there when it is one of the user's.
 * @param n (const DoorNote*)
 * @return (void)
 */
static void on_net(const DoorNote* n) {
    u8 md[EVP_MAX_MD_SIZE], raw[10];
    unsigned len = 0;
    *g.net = *g.router = 0;
    g.port             = 0;
    g.seeking          = 0;
    g.me               = n->lan.me;
    g.changed          = true;
    if (!n->m.on)
        return;
    memcpy(raw, n->lan.mac, 6);
    memcpy(raw + 6, n->lan.router.ip, 4);
    if (EVP_Digest(raw, sizeof raw, md, &len, EVP_sha256(), NULL) == 1)
        for (int i = 0; i < 16; i++)
            snprintf(g.net + 2 * i, 3, "%02x", md[i]);
    const u8* ip = n->lan.router.ip;
    snprintf(g.router, sizeof g.router, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    if (is_own())
        order((PhoneWhat)DOOR_ENTER, 0, false, 0);
}

/**
 * Tell whether the child has ended so often that it is not started again.
 * @return (bool)
 */
static bool gave_up(void) { return g.deaths[0] > 0 && g.deaths[DEATHS - 1] - g.deaths[0] < 6e4; }

/**
 * Close all connections; the next round opens the door anew.
 * @return (void)
 */
static void hang_up(void) {
    for (size_t i = 0; i < g.phones.n; i++)
        g.phones.p[i].conn = 0;
    while (g.guests.n)
        guest_drop(0);
    pdoor_close();
    g.opened = false;
    g.port   = 0;
}

/**
 * Take over that the child has ended, and begin anew unless it does so all the time.
 * @return (void)
 */
static void on_dead(void) {
    memmove(g.deaths, g.deaths + 1, sizeof g.deaths - sizeof g.deaths[0]);
    g.deaths[DEATHS - 1] = now_ms();
    hang_up();
    g.changed = true;
    if (gave_up())
        g.bad = os_brand.mobile
                    ? "Communication with computers failed several times. It is off until "
                      "the browser starts again."
                    : "Communication with phones failed several times. It is off until the "
                      "browser starts again.";
}

/**
 * Tell whether a new connection replaces the old one; of crossed calls the smaller id wins.
 * @param dialled (bool) we made the old one
 * @param since (f64) when that came
 * @param m (const PhoneMsg*) PHONE_UP of the new one
 * @return (bool)
 */
static bool replaces(bool dialled, f64 since, const PhoneMsg* m) {
    if (!m->n || dialled == m->on || now_ms() - since > CROSS_MS)
        return true;
    return m->on == (str_cmp(buf_str(&g.id), m->id) < 0);
}

/**
 * Take over that a paired phone is here.
 * @param p (Phone*)
 * @param m (const PhoneMsg*) PHONE_UP, with the certificate of the phone
 * @return (void)
 */
static void phone_comes(Phone* p, const PhoneMsg* m) {
    if (p->conn && !replaces(p->dialled, p->since, m)) {
        order(PHONE_CLOSE, m->conn, false, 0);
        return;
    }
    if (p->conn)
        order(PHONE_CLOSE, p->conn, false, 0);
    p->conn    = m->conn;
    p->dialled = m->on;
    p->since   = now_ms();
    set_z(&p->name, m->name);
    order(PHONE_TRUST, m->conn, true, 0);
    g.changed = true;
}

/**
 * Leave one connection of a device that is not paired and has two.
 * @param m (const PhoneMsg*) PHONE_UP of the new one
 * @return (bool) false: the old one stays
 */
static bool only_one(const PhoneMsg* m) {
    for (size_t i = g.guests.n; i-- > 0;) {
        const PhoneGuest* a = &g.guests.p[i];
        if (!m->n || !str_eq(buf_str(&a->cert), m->cert))
            continue;
        if (a->ask || !replaces(a->dialled, a->since, m))
            return false;
        order(PHONE_CLOSE, a->conn, false, 0);
        guest_drop(i);
    }
    return true;
}

/**
 * Decide about somebody who has proven to have the key of a certificate.
 * @param n (const DoorNote*)
 * @return (void)
 */
static void on_up(const DoorNote* n) {
    const PhoneMsg* m = &n->m;
    Phone* p          = phone_by(m->id);
    if (p) {
        if (!str_eq(buf_str(&p->cert), m->cert)) {
            LOGW("phones", "somebody has the id of a paired phone and another key");
            order(PHONE_CLOSE, m->conn, false, 0);
            return;
        }
        phone_comes(p, m);
        return;
    }
    if (!seeking() || refused(&n->at) || !only_one(m) || g.guests.n >= PHONE_CONNS) {
        order(PHONE_CLOSE, m->conn, false, 0);
        return;
    }
    PhoneGuest a = {.conn    = m->conn,
                    .at      = n->at,
                    .id      = str_dupz(m->id),
                    .name    = str_dupz(m->name),
                    .ours    = m->n,
                    .dialled = m->on,
                    .since   = now_ms()};
    buf_puts(&a.cert, m->cert);
    buf_puts(&a.open, m->open);
    vec_push(&g.guests, a);
    order(PHONE_TRUST, m->conn, false, 0);
    g.changed = true;
}

/**
 * Connect to a device that says where it listens, if it is paired or looked for.
 * @param n (const DoorNote*)
 * @return (void)
 */
static void on_found(const DoorNote* n) {
    const Phone* p = phone_by(n->m.id);
    OsAddr at      = n->at;
    bool here      = p && p->conn;
    for (size_t i = 0; i < g.guests.n; i++)
        here |= str_eq(str_c(g.guests.p[i].id), n->m.id);
    if (here || (!p && (!seeking() || refused(&n->at))) ||
        (!pdoor_any && (n->m.port < PHONE_UDP || n->m.port > PHONE_TCP_LAST)))
        return;
    at.port = (u16)n->m.port;
    pdoor_order(&(PhoneMsg){.what = DOOR_DIAL, .id = n->m.id}, &at);
}

/**
 * Forget a connection.
 * @param conn (u32)
 * @return (void)
 */
static void on_over(u32 conn) {
    Phone* p      = phone_on(conn);
    PhoneGuest* a = guest_on(conn);
    if (p)
        p->conn = 0;
    if (a && a->ask)
        g.bad = os_brand.mobile ? "The computer is no longer reachable. Try it again."
                                : "The phone is no longer reachable. Try it again.";
    if (a)
        guest_drop((size_t)(a - g.guests.p));
    g.changed |= p != NULL;
}

/**
 * Handle one piece of news.
 * @param n (const DoorNote*)
 * @return (void)
 */
static void on_note(const DoorNote* n) {
    switch (n->m.what) {
    case DOOR_NET:
        on_net(n);
        break;
    case DOOR_OPENED:
        g.port    = (u16)n->m.port;
        g.bad     = g.port ? g.bad : "No free port was found to listen at.";
        g.call    = now_ms() + SECOND_CALL_MS;
        g.changed = true;
        call();
        break;
    case DOOR_DEAD:
        on_dead();
        break;
    case PHONE_FOUND:
        on_found(n);
        break;
    case PHONE_HELLO:
        order(phone_by(n->m.id) || (seeking() && !refused(&n->at)) ? PHONE_GO : PHONE_CLOSE,
              n->m.conn, false, 0);
        break;
    case PHONE_UP:
        on_up(n);
        break;
    case PHONE_ASKED:
        on_asked(&n->m);
        break;
    case PHONE_PROOF:
        on_proof(&n->m);
        break;
    case PHONE_GOT:
        on_got(&n->m);
        break;
    default:
        on_over(n->m.conn);
    }
}

/**
 * Make sure that what is kept was read, when it is switched on.
 * @return (void)
 */
static void ensure(void) {
    if (g.loaded)
        return;
    g.loaded = true;
    if (!app_home()->prof.set.phones)
        return;
    g.on = load();
    if (!g.on) {
        clear();
        g.bad = os_brand.mobile ? "The system did not return what was stored about your computers."
                                : "The system did not return what was stored about your phones.";
    }
}

/**
 * Tell how it stands.
 * @param out (PhoneState*)
 * @return (void)
 */
void phones_state(PhoneState* out) {
    ensure();
    *out = (PhoneState){.on      = g.on,
                        .own     = is_own(),
                        .port    = g.port,
                        .me      = g.me,
                        .name    = g.name ? g.name : "",
                        .bad     = g.bad,
                        .seeking = seeking() ? g.seeking : 0};
    memcpy(out->net, g.net, sizeof out->net);
    memcpy(out->router, g.router, sizeof out->router);
}

/**
 * Return a phone that is paired.
 * @param i (size_t)
 * @return (const Phone*) or NULL
 */
const Phone* phones_at(size_t i) { return i < g.phones.n ? &g.phones.p[i] : NULL; }

/**
 * Return a device that could be paired.
 * @param i (int)
 * @return (const PhoneGuest*) or NULL
 */
const PhoneGuest* phones_guest(int i) {
    return i >= 0 && (size_t)i < g.guests.n ? &g.guests.p[i] : NULL;
}

/**
 * Return a network of the user's.
 * @param i (size_t)
 * @return (const PhoneNet*) or NULL
 */
const PhoneNet* phones_net(size_t i) { return i < g.nets.n ? &g.nets.p[i] : NULL; }

/**
 * Remember in the settings whether it is on.
 * @param on (bool)
 * @return (void)
 */
static void remember(bool on) {
    app_home()->prof.set.phones = on;
    profile_save_settings(&app_home()->prof);
}

/**
 * Switch it on or off.
 * @param on (bool)
 * @param name (Str) what others see of this computer; empty: as it was
 * @return (const char*) NULL, or why it cannot be switched on
 */
const char* phones_switch(bool on, Str name) {
    Buf clean = {0};
    ensure();
    if (!on) {
        clear();
        remember(false);
        return NULL;
    }
    if (g.on)
        return NULL;
    clear();
    phone_name_clean(name, &clean);
    bool ok = load();
    if (!ok) {
        clear();
        ok = phone_own_new(&g.id, &g.key, &g.cert) && phone_open_half(buf_str(&g.cert), &g.open);
    }
    if (clean.n || !g.name || !*g.name)
        set_z(&g.name, clean.n ? buf_str(&clean) : os_brand.mobile ? S("Phone") : S("Computer"));
    buf_free(&clean);
    if (!ok || !save()) {
        clear();
        return "The system did not store the key, so nothing was switched on.";
    }
    g.on = true;
    remember(true);
    return NULL;
}

/**
 * Change what others see of this computer.
 * @param name (Str)
 * @return (void)
 */
void phones_rename(Str name) {
    Buf clean = {0};
    phone_name_clean(name, &clean);
    if (g.on && clean.n) {
        set_z(&g.name, buf_str(&clean));
        save();
        hang_up();
    }
    buf_free(&clean);
}

/**
 * Call the network that this computer is in one of the user's, or no longer.
 * @param own (bool)
 * @return (void)
 */
void phones_own_net(bool own) {
    if (!g.on || !*g.net || own == is_own())
        return;
    if (own && g.nets.n >= PHONE_NETS) {
        free(g.nets.p[0].name);
        vec_remove(&g.nets, 0);
    }
    if (own) {
        PhoneNet n = {.name = str_dupz(str_c(g.router))};
        memcpy(n.id, g.net, sizeof n.id);
        vec_push(&g.nets, n);
        order((PhoneWhat)DOOR_ENTER, 0, false, 0);
    }
    for (size_t i = own ? 0 : g.nets.n; i-- > 0;)
        if (!strcmp(g.nets.p[i].id, g.net)) {
            free(g.nets.p[i].name);
            vec_remove(&g.nets, i);
            order((PhoneWhat)DOOR_LEAVE, 0, false, 0);
            g.port = 0;
        }
    if (!own)
        g.seeking = 0;
    save();
    g.changed = true;
}

/**
 * Let phones that are not paired find this computer for some minutes, or no longer.
 * @param on (bool)
 * @return (void)
 */
void phones_seek(bool on) {
    g.seeking   = on && g.port ? now_ms() + phones_seek_ms : 0;
    g.bad       = NULL;
    g.call      = on ? now_ms() : 0;
    g.refused.n = 0;
    g.tries     = 0;
    for (size_t i = on ? 0 : g.guests.n; i-- > 0;) {
        order(PHONE_CLOSE, g.guests.p[i].conn, false, 0);
        guest_drop(i);
    }
    g.changed = true;
}

/**
 * Give way to what the user begins: end a question of another device that has nothing to show yet.
 * @param conn (u32) of the device that the user has chosen
 * @return (bool) false: a question is on show, or this device is just asking
 */
static bool gives_way(u32 conn) {
    for (size_t i = 0; i < g.guests.n; i++) {
        PhoneGuest* a = &g.guests.p[i];
        if (a->ask && (a->began || *a->key || a->conn == conn))
            return false;
        if (a->ask) {
            order(PHONE_ASK, a->conn, false, 0);
            ask_end(a, NULL);
        }
    }
    return true;
}

/**
 * Ask a device to be paired, with a commitment or with a time that nobody can foresee.
 * @param conn (u32)
 * @return (void)
 */
void phones_ask(u32 conn) {
    PhoneGuest* a = guest_on(conn);
    u8 commit[PHONE_PROOF_N];
    u32 dice = 0;
    if (!a || !gives_way(conn))
        return;
    ask_begin(a, true);
    if (a->ours) {
        if (phone_proof_begin(&a->proof, commit))
            prove(conn, STEP_COMMIT, str_n((char*)commit, sizeof commit));
        else
            ask_end(a, "Nothing was connected.");
        return;
    }
    os_random(&dice, sizeof dice);
    const u64 time = (u64)(wall_ms() / 1000) - APART + dice % (2 * APART + 1);
    phone_compare(buf_str(&g.open), buf_str(&a->open), time, a->key);
    order(PHONE_ASK, conn, true, time);
}

/**
 * Take the answer of the user; after a no the device gets no other try in this search.
 * @param conn (u32)
 * @param yes (bool) they are the same
 * @return (void)
 */
void phones_answer(u32 conn, bool yes) {
    PhoneGuest* a = guest_on(conn);
    if (!a || !a->ask)
        return;
    if (!*a->key) {
        order(PHONE_ASK, conn, false, 0);
        ask_end(a, NULL);
        return;
    }
    if (!yes) {
        order(PHONE_ASK, conn, false, 0);
        ask_end(a, "Nothing was connected. If the characters were not the same, somebody else may "
                   "be in this network.");
        refuse(a->at);
        return;
    }
    if (a->ours && !a->yes)
        prove(conn, STEP_YES, S(""));
    a->yes    = true;
    g.changed = true;
    pair_when_agreed(a);
}

/**
 * End the pairing with a phone, and tell it when it is here.
 * @param id (const char*)
 * @return (void)
 */
void phones_drop(const char* id) {
    Phone* p = phone_by(str_c(id));
    if (!p)
        return;
    if (p->conn) {
        order(PHONE_ASK, p->conn, false, 0);
        order(PHONE_CLOSE, p->conn, false, 0);
    }
    phone_drop((size_t)(p - g.phones.p));
    save();
}

/**
 * Switch it off and forget the phones, the networks and the key of this computer.
 * @return (void)
 */
void phones_forget(void) {
    char name[2048];
    phones_switch(false, S(""));
    secret_write(secret_name(name, sizeof name), S(""));
}

/**
 * Tell whether the page of a tab can be sent to a phone.
 * @param t (const Tab*)
 * @return (bool)
 */
bool phones_can_send(const Tab* t) {
    return app_home()->prof.set.phones && !app.prof.incognito && t &&
           url_of_web(str_c(t->url ? t->url : ""));
}

/**
 * Return the title of a command as it is said on this device.
 * @param cmd (int)
 * @param title (const char*) as it is on a computer
 * @param on_phone (bool)
 * @return (const char*)
 */
const char* phones_title(int cmd, const char* title, bool on_phone) {
    if (!on_phone || (cmd != CMD_PHONE && cmd != CMD_PHONE_SEND))
        return title;
    return cmd == CMD_PHONE ? "Connect a Computer" : "Send to Computer";
}

/**
 * Let the user choose among the phones that are here.
 * @param w (Win*)
 * @return (u32) the connection; 0: none
 */
static u32 choose(Win* w) {
    MenuItem items[PHONES_MOST];
    u32 conns[PHONES_MOST];
    char* names[PHONES_MOST];
    int n = 0;
    for (size_t i = 0; i < g.phones.n; i++)
        if (g.phones.p[i].conn) {
            conns[n] = g.phones.p[i].conn;
            names[n] = str_dupz(str_c(g.phones.p[i].name));
            items[n] = (MenuItem){names[n], n + 1, false, false};
            n++;
        }
    const int pick = n > 1 ? plat_menu(w, w->w / 2, 60, items, n) : n;
    for (int i = 0; i < n; i++)
        free(names[i]);
    return pick > 0 ? conns[pick - 1] : 0;
}

/**
 * Show the page about phones; the button of a message.
 * @param w (Win*)
 * @return (void)
 */
static void show_phones(Win* w) { win_command(w, CMD_PHONE); }

/**
 * Send the page in front to a phone, which opens it or shows a notification for it.
 * @param w (Win*)
 * @return (void)
 */
void phones_send(Win* w) {
    const Tab* t = win_tab(w);
    Buf b        = {0};
    bool any     = false;
    ensure();
    if (!phones_can_send(t) || app.in_page)
        return;
    for (size_t i = 0; i < g.phones.n; i++)
        any |= g.phones.p[i].conn != 0;
    if (!any) {
        win_toast_call(w,
                       os_brand.mobile ? "No computer is here now"
                                       : "No phone is here now. Open KDE Connect on it",
                       "Show", show_phones);
        return;
    }
    char* url      = str_dupz(str_c(t->url));
    const u32 conn = strlen(url) <= PHONE_URL ? choose(w) : 0;
    const Phone* p = phone_on(conn);
    if (p && !w->closing) {
        pdoor_order(&(PhoneMsg){.what = PHONE_SEND, .conn = conn, .text = str_c(url)}, NULL);
        buf_puts(&b, tr_text(S("Page sent to ")));
        phones_put_name(p->name, &b);
        buf_putc(&b, 0);
        win_toast(w, b.p, 0);
    }
    buf_free(&b);
    free(url);
}

/**
 * End what has lasted too long.
 * @param now (f64) now_ms
 * @return (f64) when to look again
 */
static f64 expire(f64 now) {
    f64 next = INFINITY;
    for (size_t i = g.items.n; i-- > 0;)
        if (g.items.p[i].till <= boot_ms())
            item_drop(i);
        else
            next = MIN(next, now + g.items.p[i].till - boot_ms());
    for (size_t i = 0; i < g.guests.n; i++) {
        PhoneGuest* a = &g.guests.p[i];
        if (a->ask && a->due <= now) {
            order(PHONE_ASK, a->conn, false, 0);
            ask_end(a, a->began || *a->key ? "It took too long. Try it again." : NULL);
        } else if (a->ask)
            next = MIN(next, a->due);
    }
    return next;
}

/**
 * Go on with phones: news, calls, and what is over.
 * @param now (f64) now_ms
 * @return (f64) when to call again
 */
f64 phones_pump(f64 now) {
    DoorNotes news = {0};
    if (!g.loaded && !app.prof.set.phones)
        return INFINITY;
    ensure();
    if (g.on && !g.opened && !gave_up()) {
        g.opened = pdoor_open(browser_net(app_home()->b));
        pdoor_order(&(PhoneMsg){.what = PHONE_BEGIN,
                                .id   = buf_str(&g.id),
                                .name = str_c(g.name),
                                .key  = buf_str(&g.key),
                                .cert = buf_str(&g.cert)},
                    NULL);
    }
    pdoor_news(&news);
    for (size_t i = 0; i < news.n; i++) {
        if (g.on)
            on_note(&news.p[i]);
        pdoor_note_free(&news.p[i]);
    }
    vec_free(&news);
    f64 next = expire(now);
    if (g.seeking > 0 && g.seeking <= now && !asking())
        phones_seek(false);
    if (g.call > 0 && g.call <= now) {
        call();
        g.call = seeking() ? now + CALL_MS : 0;
    }
    if (g.call > 0)
        next = MIN(next, g.call);
    if (g.seeking > 0)
        next = MIN(next, MAX(g.seeking, now + 500));
    if (g.changed)
        pages_touch(LIB_PHONE);
    g.changed = false;
    return next;
}

/**
 * Let go of everything when the browser ends.
 * @return (void)
 */
void phones_close(void) {
    clear();
    g.loaded = false;
}
