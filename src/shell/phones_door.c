#include "phones.h"
#include "sandbox.h"
#include <errno.h>
#include <math.h>
#include <openssl/crypto.h>
#include <pthread.h>

enum {
    STRANGERS = 4,
    ALIKE     = 2,
    RECENT    = 32,
    SEEN      = 32,
    OUT_MOST  = 1 << 20,
    SLOW      = 1 << 20,
    HEARD     = 40,
    NEWS_MOST = 200
};

#define PROVE_MS 10000.
#define REST_MS 5000.
#define APART_MS 400.

bool (*pdoor_near)(OsNear* out) = os_near;
u16 pdoor_udp                   = PHONE_UDP;
bool pdoor_any;
f64 pdoor_look_ms = 15000;

typedef struct Recent {
    u8 ip[RECENT][4];
    f64 at[RECENT];
    int next;
} Recent;

typedef struct Wire {
    u32 conn;
    int sock;
    OsAddr at;
    bool dialling;
    bool proven;
    f64 left;
    char id[PHONE_ID_MOST + 1];
    f64 since;
    Buf out;
} Wire;

static struct {
    pthread_mutex_t lock;
    pthread_t thread;
    OsLoop* loop;
    bool on, stop;
    DoorNotes news, orders;
    Net* wake;
} door = {.lock = PTHREAD_MUTEX_INITIALIZER};

static struct {
    PhoneBox* box;
    bool heard;
    OsNear lan;
    bool there;
    int tcp, udp;
    u32 conns;
    VEC(Wire) wires;
    Recent dials, calls;
    OsAddr seen[SEEN];
    u32 nseen;
    f64 look;
} in = {.tcp = -1, .udp = -1};

/**
 * Copy a message with its strings.
 * @param m (const PhoneMsg*)
 * @return (DoorNote)
 */
static DoorNote note_of(const PhoneMsg* m) {
    DoorNote d  = {.m = *m};
    Str* s      = &d.m.id;
    const int n = (int)(&d.m.data - s) + 1;
    for (int i = 0; i < n; i++)
        d.n += s[i].n;
    d.text   = xmalloc(d.n + 1);
    size_t k = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].n)
            memcpy(d.text + k, s[i].p, s[i].n);
        s[i].p = d.text + k;
        k += s[i].n;
    }
    return d;
}

/**
 * Free a note.
 * @param n (DoorNote*)
 * @return (void)
 */
void pdoor_note_free(DoorNote* n) {
    if (n->text)
        OPENSSL_cleanse(n->text, n->n);
    free(n->text);
    *n = (DoorNote){0};
}

/**
 * Tell the main thread something.
 * @param n (DoorNote)
 * @return (void)
 */
static void post(DoorNote n) {
    pthread_mutex_lock(&door.lock);
    vec_push(&door.news, n);
    pthread_mutex_unlock(&door.lock);
    net_nudge(door.wake);
}

/**
 * Find a connection by its number.
 * @param conn (u32)
 * @return (Wire*) or NULL
 */
static Wire* wire_of(u32 conn) {
    for (size_t i = 0; i < in.wires.n; i++)
        if (in.wires.p[i].conn == conn)
            return &in.wires.p[i];
    return NULL;
}

/**
 * Close a connection.
 * @param conn (u32)
 * @param tell (bool) the child and the main thread do not know yet
 * @return (void)
 */
static void hang_up(u32 conn, bool tell) {
    Wire* w = wire_of(conn);
    if (!w)
        return;
    os_loop_remove(door.loop, w->sock);
    os_sock_close(w->sock);
    buf_free(&w->out);
    vec_remove(&in.wires, (size_t)(w - in.wires.p));
    if (tell && in.box)
        phonebox_do(in.box, &(PhoneMsg){.what = PHONE_CLOSE, .conn = conn});
    post(note_of(&(PhoneMsg){.what = PHONE_OVER, .conn = conn}));
}

/**
 * Take the news of the child. Bytes go to their socket, all else to the main thread.
 * @param ud (void*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void on_news(void* ud, const PhoneMsg* m) {
    Wire* w = m->conn ? wire_of(m->conn) : NULL;
    UNUSED(ud);
    if (m->what != PHONE_FOUND && !w)
        return;
    if (m->what == PHONE_OUT) {
        buf_puts(&w->out, m->data);
        return;
    }
    if (m->what == PHONE_OVER) {
        if (w->out.n)
            os_send(w->sock, w->out.p, w->out.n);
        hang_up(m->conn, false);
        return;
    }
    if (m->what == PHONE_UP)
        w->proven = true;
    DoorNote n = note_of(m);
    n.at       = w ? w->at : in.seen[m->n % SEEN];
    post(n);
}

/**
 * Write what waits for a phone.
 * @param w (Wire*)
 * @return (bool) false: the connection is over
 */
static bool writes(Wire* w) {
    size_t at = 0;
    while (at < w->out.n) {
        const ptrdiff_t n = os_send(w->sock, w->out.p + at, w->out.n - at);
        if (n < 0 && os_net_error() != EAGAIN)
            return false;
        if (n < 0)
            break;
        at += (size_t)n;
    }
    w->out.n -= at;
    memmove(w->out.p, w->out.p + at, at ? w->out.n : 0);
    return w->out.n <= OUT_MOST;
}

/**
 * Tell whether what is read now would only wait.
 * @return (bool)
 */
static bool swamped(void) {
    pthread_mutex_lock(&door.lock);
    const bool full = door.news.n > NEWS_MOST;
    pthread_mutex_unlock(&door.lock);
    return full || phonebox_unsent(in.box) >= SLOW;
}

/**
 * Read what a phone has sent.
 * @param conn (u32)
 * @return (bool) false: the connection is over
 */
static bool reads(u32 conn) {
    char b[PHONE_BYTES];
    bool ok = true;
    for (Wire* w; ok && !swamped() && (w = wire_of(conn));) {
        const ptrdiff_t n = os_recv(w->sock, b, sizeof b);
        if (n <= 0) {
            ok = n < 0 && os_net_error() == EAGAIN;
            break;
        }
        phonebox_do(in.box,
                    &(PhoneMsg){.what = PHONE_IN, .conn = conn, .data = str_n(b, (size_t)n)});
    }
    OPENSSL_cleanse(b, sizeof b);
    return ok;
}

/**
 * Tell whether somebody was here a moment ago, and note that they are here now.
 * @param r (Recent*)
 * @param a (const OsAddr*)
 * @return (bool)
 */
static bool too_often(Recent* r, const OsAddr* a) {
    const f64 now = now_ms();
    for (int i = 0; i < RECENT; i++)
        if (r->at[i] > 0 && now - r->at[i] < APART_MS && !memcmp(r->ip[i], a->ip, 4))
            return !pdoor_any;
    memcpy(r->ip[r->next], a->ip, 4);
    r->at[r->next] = now;
    r->next        = (r->next + 1) % RECENT;
    return false;
}

/**
 * Tell whether an address is in the network that this computer is in.
 * @param a (const OsAddr*)
 * @return (bool)
 */
static bool nearby(const OsAddr* a) {
    u32 x = 0;
    if (a->v6 || in.lan.bits < 1 || in.lan.bits > 32)
        return false;
    for (int i = 0; i < 4; i++)
        x = x << 8 | (u32)(a->ip[i] ^ in.lan.me.ip[i]);
    return !(x >> (32 - in.lan.bits));
}

/**
 * Count the connections of which nobody has proven who is there.
 * @param at (const OsAddr*) only those with this address; NULL: all
 * @return (int)
 */
static int unproven(const OsAddr* at) {
    int n = 0;
    for (size_t i = 0; i < in.wires.n; i++)
        n += !in.wires.p[i].proven && (!at || !memcmp(in.wires.p[i].at.ip, at->ip, 4));
    return n;
}

/**
 * Keep a new connection.
 * @param sock (int)
 * @param at (const OsAddr*)
 * @param id (Str) whom we have dialled; empty: it came by itself
 * @return (void)
 */
static void wire_add(int sock, const OsAddr* at, Str id) {
    Wire w = {.conn = ++in.conns, .sock = sock, .at = *at, .dialling = id.n > 0, .since = now_ms()};
    memcpy(w.id, id.p, MIN(id.n, sizeof w.id - 1));
    os_sock_no_wait(sock);
    vec_push(&in.wires, w);
    os_loop_add(door.loop, sock, &in);
    if (!w.dialling)
        phonebox_do(in.box, &(PhoneMsg){.what = PHONE_OPEN, .conn = w.conn});
}

/**
 * Take those who have connected.
 * @return (void)
 */
static void welcome(void) {
    for (int s; in.tcp >= 0 && (s = os_accept(in.tcp)) >= 0;) {
        OsAddr at = {0};
        if (!os_sock_peer(s, &at) || !nearby(&at) || too_often(&in.dials, &at) ||
            unproven(NULL) >= STRANGERS || unproven(&at) >= ALIKE || in.wires.n >= PHONE_CONNS) {
            os_sock_close(s);
            continue;
        }
        os_sock_keep(s);
        wire_add(s, &at, S(""));
    }
}

/**
 * Pass on the datagrams that have come.
 * @return (void)
 */
static void hear(void) {
    char b[PHONE_DATAGRAM];
    OsAddr from;
    for (int i = 0; i < HEARD && in.udp >= 0; i++) {
        const ptrdiff_t n = os_recv_from(in.udp, b, sizeof b, &from);
        if (n < 0)
            return;
        if (!n || !nearby(&from) || too_often(&in.calls, &from))
            continue;
        in.seen[++in.nseen % SEEN] = from;
        phonebox_do(
            in.box,
            &(PhoneMsg){.what = PHONE_HEAR, .n = in.nseen % SEEN, .data = str_n(b, (size_t)n)});
    }
}

/**
 * See how a connection goes on.
 * @param conn (u32)
 * @return (bool) false: it is over
 */
static bool serve_wire(u32 conn) {
    Wire* w = wire_of(conn);
    if (w->dialling) {
        const int e = os_connect_result(&(OsEvent){.s = w->sock, .writable = true});
        if (e && e != EINPROGRESS)
            return false;
        if (!e) {
            w->dialling = false;
            phonebox_do(
                in.box,
                &(PhoneMsg){.what = PHONE_OPEN, .conn = conn, .on = true, .id = str_c(w->id)});
        }
    } else if (w->left > 0)
        return now_ms() - w->left < REST_MS;
    else if (!reads(conn)) {
        if (!(w = wire_of(conn)) || !w->proven)
            return false;
        w->left = now_ms();
        phonebox_do(in.box, &(PhoneMsg){.what = PHONE_CLOSE, .conn = conn});
        return true;
    }
    w = wire_of(conn);
    return !w || (writes(w) && (w->proven || now_ms() - w->since < PROVE_MS));
}

/**
 * Stop listening, and end all connections.
 * @return (void)
 */
static void leave(void) {
    int* const socks[] = {&in.tcp, &in.udp};
    while (in.wires.n)
        hang_up(vec_last(&in.wires).conn, true);
    for (int i = 0; i < 2; i++)
        if (*socks[i] >= 0) {
            os_loop_remove(door.loop, *socks[i]);
            os_sock_close(*socks[i]);
            *socks[i] = -1;
        }
}

/**
 * Listen at the address in the local network only, and for datagrams.
 * @return (void)
 */
static void enter(void) {
    OsAddr a = in.lan.me, any = {.port = pdoor_udp};
    leave();
    if (!in.there)
        return;
    a.port = pdoor_any ? 0 : PHONE_UDP;
    while ((in.tcp = os_listen(&a)) < 0 && !pdoor_any && a.port < PHONE_TCP_LAST)
        a.port++;
    if (a.ip[0] == 127)
        memcpy(any.ip, a.ip, 4);
    in.udp          = os_open_udp(&any);
    const int all[] = {in.tcp, in.udp};
    for (int i = 0; i < 2; i++)
        if (all[i] >= 0) {
            os_sock_no_wait(all[i]);
            os_loop_add(door.loop, all[i], &in);
        }
    post(note_of(&(PhoneMsg){.what = DOOR_OPENED, .port = in.tcp < 0 ? 0 : a.port}));
}

/**
 * Look whether this computer is in another network now.
 * @return (void)
 */
static void look_around(void) {
    OsNear now = {0};
    if (now_ms() < in.look)
        return;
    const bool there = pdoor_near(&now);
    in.look          = now_ms() + pdoor_look_ms;
    if (there == in.there && !memcmp(&now, &in.lan, sizeof now))
        return;
    leave();
    in.there   = there;
    in.lan     = there ? now : (OsNear){0};
    DoorNote n = note_of(&(PhoneMsg){.what = DOOR_NET, .on = there});
    n.lan      = in.lan;
    post(n);
}

/**
 * Do what the main thread wants.
 * @param n (const DoorNote*)
 * @return (void)
 */
static void obey(const DoorNote* n) {
    const PhoneMsg* m = &n->m;
    int error         = 0;
    if (m->what == DOOR_ENTER)
        enter();
    else if (m->what == DOOR_LEAVE)
        leave();
    else if (m->what == DOOR_CALL && in.udp >= 0) {
        OsAddr all = in.lan.all;
        all.port   = all.port ? all.port : pdoor_udp;
        os_send_to(in.udp, m->data.p, m->data.n, &all);
    } else if (m->what == DOOR_DIAL && in.tcp >= 0 && in.wires.n < PHONE_CONNS && nearby(&n->at) &&
               unproven(&n->at) < ALIKE) {
        const int s = os_connect(&n->at, &error);
        if (s >= 0)
            wire_add(s, &n->at, m->id);
    } else if (m->what == PHONE_CLOSE && wire_of(m->conn) && wire_of(m->conn)->dialling)
        hang_up(m->conn, false);
    else if (m->what < PHONE_NEWS && (m->what == PHONE_BEGIN || wire_of(m->conn)))
        phonebox_do(in.box, m);
}

/**
 * Take the orders that wait.
 * @return (bool) false: it is over
 */
static bool take_orders(void) {
    DoorNotes all = {0};
    pthread_mutex_lock(&door.lock);
    const bool stop = door.stop;
    all             = door.orders;
    door.orders     = (DoorNotes){0};
    pthread_mutex_unlock(&door.lock);
    for (size_t i = 0; i < all.n; i++) {
        if (!stop)
            obey(&all.p[i]);
        pdoor_note_free(&all.p[i]);
    }
    vec_free(&all);
    return !stop;
}

/**
 * Look at all that may have changed once.
 * @return (bool) false: the child has ended
 */
static bool turn(void) {
    u32 conns[PHONE_CONNS];
    welcome();
    hear();
    size_t n = 0;
    for (; n < in.wires.n; n++)
        conns[n] = in.wires.p[n].conn;
    for (size_t i = 0; i < n; i++)
        if (wire_of(conns[i]) && !serve_wire(conns[i]))
            hang_up(conns[i], true);
    if (!phonebox_look(in.box))
        return false;
    for (size_t i = in.wires.n; i-- > 0;)
        if (!in.wires.p[i].dialling && !in.wires.p[i].left && !writes(&in.wires.p[i]))
            hang_up(in.wires.p[i].conn, true);
    return true;
}

/**
 * The thread.
 * @param ud (void*)
 * @return (void*)
 */
static void* serve(void* ud) {
    UNUSED(ud);
    os_thread_name("phones");
    in.box = phonebox_open(on_news, NULL);
    if (in.box && phonebox_waits(in.box) != IPC_NO_HANDLE) {
        os_loop_add(door.loop, (int)phonebox_waits(in.box), &door);
        in.heard = true;
    }
    in.look  = 0;
    in.there = false;
    in.lan   = (OsNear){.bits = -1};
    bool ok  = in.box != NULL;
    while (ok && take_orders()) {
        OsEvent ev[PHONE_CONNS + 4];
        look_around();
        ok              = turn();
        const bool busy = phonebox_unsent(in.box) || swamped();
        const f64 wait  = busy ? 20 : unproven(NULL) ? 500 : in.look - now_ms();
        if (ok)
            os_loop_wait(door.loop, ev, ARRAY_LEN(ev), MAX(wait, 1));
    }
    leave();
    if (in.heard)
        os_loop_remove(door.loop, (int)phonebox_waits(in.box));
    in.heard = false;
    phonebox_close(in.box);
    in.box = NULL;
    vec_free(&in.wires);
    if (!ok)
        post(note_of(&(PhoneMsg){.what = DOOR_DEAD}));
    return NULL;
}

/**
 * Start the thread.
 * @param wake (Net*) told when there is news
 * @return (bool)
 */
bool pdoor_open(Net* wake) {
    if (door.on)
        return true;
    door.loop = os_loop_new();
    door.wake = wake;
    door.stop = false;
    door.on   = door.loop && !pthread_create(&door.thread, NULL, serve, NULL);
    if (!door.on && door.loop)
        os_loop_free(door.loop);
    return door.on;
}

/**
 * End the thread, all connections, and what it had to say.
 * @return (void)
 */
void pdoor_close(void) {
    DoorNotes rest = {0};
    if (!door.on)
        return;
    pthread_mutex_lock(&door.lock);
    door.stop = true;
    pthread_mutex_unlock(&door.lock);
    os_loop_wake(door.loop);
    pthread_join(door.thread, NULL);
    door.on = false;
    pdoor_news(&rest);
    for (size_t i = 0; i < rest.n; i++)
        pdoor_note_free(&rest.p[i]);
    for (size_t i = 0; i < door.orders.n; i++)
        pdoor_note_free(&door.orders.p[i]);
    vec_free(&rest);
    vec_free(&door.orders);
    os_loop_free(door.loop);
    door.loop = NULL;
}

/**
 * Tell the thread to do something.
 * @param m (const PhoneMsg*)
 * @param at (const OsAddr*) or NULL
 * @return (void)
 */
void pdoor_order(const PhoneMsg* m, const OsAddr* at) {
    if (!door.on)
        return;
    DoorNote n = note_of(m);
    if (at)
        n.at = *at;
    pthread_mutex_lock(&door.lock);
    vec_push(&door.orders, n);
    pthread_mutex_unlock(&door.lock);
    os_loop_wake(door.loop);
}

/**
 * Take the news of the thread.
 * @param out (DoorNotes*) empty
 * @return (void)
 */
void pdoor_news(DoorNotes* out) {
    pthread_mutex_lock(&door.lock);
    *out      = door.news;
    door.news = (DoorNotes){0};
    pthread_mutex_unlock(&door.lock);
}
