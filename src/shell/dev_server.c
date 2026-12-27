#include "dev.h"
#include "os.h"
#include <errno.h>
#include <math.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <stdio.h>

enum { PEERS_MAX = 16, HEAD_MAX = 16384 };

#define MESSAGE_MAX ((size_t)100 << 20)
#define OUT_MAX ((size_t)256 << 20)

typedef struct Peer {
    int sock, serial;
    bool open;
    bool last;
    Buf in, out, whole;
    size_t sent;
} Peer;

typedef struct Letter {
    int peer;
    bool hello, bye;
    char path[200];
    Str text;
} Letter;

static struct {
    pthread_mutex_t lock;
    pthread_t thread;
    OsLoop* loop;
    int listener, port;
    bool on, stop;
    char secret[33];
    VEC(Peer*) peers;
    VEC(Letter) letters;
    int serials;
    Net* net;
} server = {.lock = PTHREAD_MUTEX_INITIALIZER, .listener = -1};

const char* dev_option;

typedef struct Guest {
    int peer;
    DevClient* client;
} Guest;

static VEC(Guest) guests;

/**
 * Post something to the main thread. The lock is held.
 * @param l (Letter)
 * @return (void)
 */
static void post(Letter l) {
    vec_push(&server.letters, l);
    if (server.net)
        net_nudge(server.net);
}

/**
 * Append a WebSocket frame to what goes to a tool.
 * @param p (Peer*)
 * @param op (int)
 * @param s (Str)
 * @return (void)
 */
static void put_frame(Peer* p, int op, Str s) {
    buf_putc(&p->out, (char)(0x80 | op));
    if (s.n < 126)
        buf_putc(&p->out, (char)s.n);
    else if (s.n < 65536) {
        buf_putc(&p->out, 126);
        buf_putc(&p->out, (char)(s.n >> 8));
        buf_putc(&p->out, (char)s.n);
    } else {
        buf_putc(&p->out, 127);
        for (int i = 7; i >= 0; i--)
            buf_putc(&p->out, (char)((u64)s.n >> 8 * i));
    }
    buf_puts(&p->out, s);
}

/**
 * Answer an HTTP request and close.
 * @param p (Peer*)
 * @param status (const char*)
 * @param body (Str)
 * @return (void)
 */
static void answer(Peer* p, const char* status, Str body) {
    buf_printf(&p->out,
               "HTTP/1.1 %s\r\nContent-Type: application/json; charset=UTF-8\r\n"
               "Content-Length: %zu\r\nConnection: close\r\n\r\n",
               status, body.n);
    buf_puts(&p->out, body);
    p->last = true;
}

/**
 * Return the value of a header of a request.
 * @param head (Str)
 * @param name (const char*)
 * @return (Str) empty when it is not there
 */
static Str header(Str head, const char* name) {
    size_t n = strlen(name);
    while (head.n) {
        ptrdiff_t e = str_find(head, S("\r\n"));
        Str line    = str_sub(head, 0, e < 0 ? head.n : (size_t)e);
        head        = e < 0 ? S("") : str_sub(head, (size_t)e + 2, head.n);
        if (line.n > n && line.p[n] == ':' && str_ieq(str_sub(line, 0, n), str_c(name)))
            return str_trim(str_sub(line, n + 1, line.n));
    }
    return S("");
}

/**
 * Compare a part of a path with the secret in a time that tells nothing.
 * @param s (Str)
 * @return (bool)
 */
static bool knows_secret(Str s) {
    u8 diff = s.n != 32;
    for (size_t i = 0; i < 32; i++)
        diff |= (u8)((i < s.n ? s.p[i] : 0) ^ server.secret[i]);
    return !diff;
}

/**
 * Tell whether a request comes from a program of the user and not from a page.
 * @param head (Str)
 * @return (bool)
 */
static bool is_welcome(Str head) {
    Str host = header(head, "Host"), origin = header(head, "Origin");
    ptrdiff_t colon = str_find_ch(host, ':');
    Str name        = colon < 0 ? host : str_sub(host, 0, (size_t)colon);
    if (!str_eq(name, S("127.0.0.1")) && !str_ieq(name, S("localhost")))
        return false;
    return !origin.n || str_starts(origin, S("devtools://"));
}

/**
 * Write the answer to /json/version or /json/list.
 * @param p (Peer*)
 * @param list (bool)
 * @return (void)
 */
static void describe(Peer* p, bool list) {
    Buf b = {0};
    if (list)
        post((Letter){.peer = p->serial, .path = "list"});
    else
        dev_put(&b,
                "{'Browser':%z,'Protocol-Version':'1.3','User-Agent':%z,'webSocketDebuggerUrl':"
                "'ws://127.0.0.1:%d/devtools/browser/%r'}",
                "Chrome/" NET_UA_VERSION ".0.0.0", net_default_user_agent(), server.port,
                str_c(server.secret));
    if (!list)
        answer(p, "200 OK", buf_str(&b));
    buf_free(&b);
}

/**
 * Handle the head of a request.
 * @param p (Peer*)
 * @param head (Str)
 * @return (void)
 */
static void request(Peer* p, Str head) {
    ptrdiff_t e = str_find_ch(head, ' '),
              f = e < 0 ? -1 : str_find_ch(str_sub(head, (size_t)e + 1, head.n), ' ');
    Str path    = f < 0 ? S("") : str_sub(head, (size_t)e + 1, (size_t)(e + 1 + f));
    if (!str_starts(head, S("GET ")) || !is_welcome(head)) {
        answer(p, "403 Forbidden", S(""));
        return;
    }
    ptrdiff_t slash = -1;
    for (size_t i = 0; i < path.n; i++)
        if (path.p[i] == '/')
            slash = (ptrdiff_t)i;
    Str tail = str_sub(path, (size_t)(slash + 1), path.n), key = header(head, "Sec-WebSocket-Key");
    if (path.n > 34 && knows_secret(str_sub(path, 1, 33)) && path.p[33] == '/') {
        Str what = str_sub(path, 33, path.n);
        if (str_starts(what, S("/json/version")))
            describe(p, false);
        else if (str_starts(what, S("/json")))
            describe(p, true);
        else
            answer(p, "404 Not Found", S(""));
        return;
    }
    if (!knows_secret(tail) || !str_starts(path, S("/devtools/"))) {
        answer(p, "403 Forbidden", S(""));
        return;
    }
    if (!key.n || !str_ieq(header(head, "Upgrade"), S("websocket"))) {
        answer(p, "400 Bad Request", S(""));
        return;
    }
    Buf b = {0}, accept = {0};
    u8 md[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    buf_puts(&b, key);
    buf_puts(&b, S("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    EVP_Digest(b.p, b.n, md, &n, EVP_sha1(), NULL);
    base64_put((Str){(const char*)md, n}, &accept);
    buf_printf(&p->out,
               "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Accept: " STR_FMT "\r\n\r\n",
               STR_ARG(buf_str(&accept)));
    buf_free(&b);
    buf_free(&accept);
    p->open     = true;
    Letter l    = {.peer = p->serial, .hello = true};
    Str between = str_sub(path, 10, (size_t)slash);
    if (str_starts(between, S("page/")))
        between = str_sub(between, 5, between.n);
    snprintf(l.path, sizeof l.path, STR_FMT, (int)MIN(between.n, 100), between.p);
    post(l);
}

/**
 * Take the next frame out of what has come in.
 * @param p (Peer*)
 * @return (int) 1: there was one, 0: more has to come, -1: this is no WebSocket
 */
static int next_frame(Peer* p) {
    const u8* b = (const u8*)p->in.p;
    size_t n = p->in.n, head = 6;
    if (n < 2)
        return 0;
    int op    = b[0] & 15;
    bool fin  = b[0] & 0x80;
    u64 len   = b[1] & 127;
    int extra = len == 126 ? 2 : len == 127 ? 8 : 0;
    if (!(b[1] & 0x80) || b[0] & 0x70 || (op >= 8 && (!fin || extra)))
        return -1;
    head += (size_t)extra;
    if (n < head)
        return 0;
    if (extra) {
        len = 0;
        for (int i = 0; i < extra; i++)
            len = len << 8 | b[2 + i];
    }
    if (len > MESSAGE_MAX || p->whole.n + len > MESSAGE_MAX)
        return -1;
    if (n < head + len)
        return 0;
    const u8* mask = b + head - 4;
    char* data     = p->in.p + head;
    for (size_t i = 0; i < len; i++)
        data[i] ^= (char)mask[i & 3];
    Str s = {data, (size_t)len};
    if (op == 8) {
        put_frame(p, 8, str_sub(s, 0, MIN(s.n, 2)));
        p->last = true;
    } else if (op == 9)
        put_frame(p, 10, s);
    else if (op <= 2) {
        buf_puts(&p->whole, s);
        if (fin) {
            Str whole = buf_str(&p->whole);
            post((Letter){.peer = p->serial, .text = {str_dupz(whole), whole.n}});
            p->whole.n = 0;
        }
    } else if (op != 10)
        return -1;
    memmove(p->in.p, p->in.p + head + len, n - head - len);
    p->in.n = n - head - len;
    return 1;
}

/**
 * Read a piece of what a tool has sent.
 * @param p (Peer*)
 * @param more (bool*) set to false when that was all for now
 * @return (bool) false: the connection is over
 */
static bool reads(Peer* p, bool* more) {
    char b[65536];
    ptrdiff_t n = os_recv(p->sock, b, sizeof b);
    if (n <= 0) {
        *more = false;
        return n < 0 && os_net_error() == EAGAIN;
    }
    buf_put(&p->in, b, (size_t)n);
    if (!p->open) {
        ptrdiff_t end = str_find(buf_str(&p->in), S("\r\n\r\n"));
        if (end < 0)
            return p->in.n < HEAD_MAX;
        if (p->last)
            return true;
        request(p, str_sub(buf_str(&p->in), 0, (size_t)end));
        size_t used = (size_t)end + 4;
        memmove(p->in.p, p->in.p + used, p->in.n - used);
        p->in.n -= used;
    }
    int r = 1;
    while (p->open && !p->last && r > 0)
        r = next_frame(p);
    return r >= 0;
}

/**
 * Write what waits for a tool.
 * @param p (Peer*)
 * @return (bool) false: the connection is over
 */
static bool writes(Peer* p) {
    while (p->sent < p->out.n) {
        ptrdiff_t n = os_send(p->sock, p->out.p + p->sent, p->out.n - p->sent);
        if (n < 0)
            return os_net_error() == EAGAIN;
        p->sent += (size_t)n;
    }
    p->out.n = p->sent = 0;
    return !p->last;
}

/**
 * Close a connection. The lock is held.
 * @param i (size_t)
 * @return (void)
 */
static void close_peer(size_t i) {
    Peer* p = server.peers.p[i];
    post((Letter){.peer = p->serial, .bye = true});
    os_loop_remove(server.loop, p->sock);
    os_sock_close(p->sock);
    buf_free(&p->in);
    buf_free(&p->out);
    buf_free(&p->whole);
    free(p);
    vec_remove(&server.peers, i);
}

/**
 * Take the connections that have come. The lock is held.
 * @return (void)
 */
static void welcome(void) {
    for (int s; (s = os_accept(server.listener)) >= 0;) {
        if (server.peers.n >= PEERS_MAX) {
            os_sock_close(s);
            continue;
        }
        os_sock_no_wait(s);
        Peer* p = xcalloc(1, sizeof *p);
        *p      = (Peer){.sock = s, .serial = ++server.serials};
        vec_push(&server.peers, p);
        os_loop_add(server.loop, s, p);
    }
}

/**
 * Read and write what a tool and this browser have for each other. The lock is held.
 * @param p (Peer*)
 * @return (bool) false: the connection is over
 */
static bool serve_peer(Peer* p) {
    for (bool more = true; more && !p->last;)
        if (!reads(p, &more))
            return false;
    return (!p->out.n || writes(p)) && p->out.n <= OUT_MAX;
}

/**
 * The thread: wait for tools, until told to stop.
 * @param ud (void*)
 * @return (void*)
 */
static void* serve(void* ud) {
    UNUSED(ud);
    os_thread_name("devtools");
    pthread_mutex_lock(&server.lock);
    while (!server.stop) {
        welcome();
        for (size_t i = server.peers.n; i-- > 0;)
            if (!serve_peer(server.peers.p[i]))
                close_peer(i);
        pthread_mutex_unlock(&server.lock);
        OsEvent ev[PEERS_MAX];
        os_loop_wait(server.loop, ev, PEERS_MAX, INFINITY);
        pthread_mutex_lock(&server.lock);
    }
    while (server.peers.n)
        close_peer(server.peers.n - 1);
    pthread_mutex_unlock(&server.lock);
    return NULL;
}

/**
 * Send a message to a tool: DevClient.send.
 * @param ud (void*) serial of the Peer
 * @param json (Str)
 * @return (void)
 */
static void send_json(void* ud, Str json) {
    int serial = (int)(intptr_t)ud;
    pthread_mutex_lock(&server.lock);
    for (size_t i = 0; i < server.peers.n; i++)
        if (server.peers.p[i]->serial == serial)
            put_frame(server.peers.p[i], 1, json);
    pthread_mutex_unlock(&server.lock);
    os_loop_wake(server.loop);
}

/**
 * Close the socket that listens. The thread does not run.
 * @return (void)
 */
static void shut(void) {
    if (server.listener >= 0) {
        os_loop_remove(server.loop, server.listener);
        os_sock_close(server.listener);
    }
    if (server.loop)
        os_loop_free(server.loop);
    server.loop     = NULL;
    server.listener = -1;
    server.on       = false;
    server.net      = NULL;
}

/**
 * Open the socket.
 * @param port (int) 0: any that is free
 * @return (bool)
 */
bool dev_serve(int port) {
    if (server.on)
        return true;
    OsAddr a = {.ip = {127, 0, 0, 1}, .port = (u16)port};
    u8 raw[16];
    server.loop     = os_loop_new();
    server.listener = server.loop ? os_listen(&a) : -1;
    if (server.listener < 0) {
        shut();
        return false;
    }
    os_sock_no_wait(server.listener);
    os_loop_add(server.loop, server.listener, &server);
    os_random(raw, sizeof raw);
    for (int i = 0; i < 16; i++)
        snprintf(server.secret + 2 * i, 3, "%02x", raw[i]);
    server.port = a.port;
    server.net  = browser_net(app_home()->b);
    server.stop = false;
    server.on   = !pthread_create(&server.thread, NULL, serve, NULL);
    if (!server.on)
        shut();
    return server.on;
}

/**
 * Tell whether tools from outside can connect.
 * @return (bool)
 */
bool dev_serving(void) { return server.on; }

/**
 * Append the address that a tool needs.
 * @param out (Buf*)
 * @return (bool) false: the socket is not open
 */
bool dev_address(Buf* out) {
    if (server.on)
        buf_printf(out, "ws://127.0.0.1:%d/devtools/browser/%s", server.port, server.secret);
    return server.on;
}

/**
 * Forget a tool that has gone.
 * @param peer (int)
 * @return (void)
 */
static void guest_gone(int peer) {
    for (size_t i = guests.n; i-- > 0;)
        if (guests.p[i].peer == peer) {
            DevClient* c = guests.p[i].client;
            vec_remove(&guests, i);
            dev_client_free(c);
        }
}

/**
 * Close the socket and send all tools away.
 * @return (void)
 */
void dev_serve_stop(void) {
    if (!server.on)
        return;
    pthread_mutex_lock(&server.lock);
    server.stop = true;
    pthread_mutex_unlock(&server.lock);
    os_loop_wake(server.loop);
    pthread_join(server.thread, NULL);
    while (guests.n)
        guest_gone(guests.p[0].peer);
    for (size_t i = 0; i < server.letters.n; i++)
        free((char*)server.letters.p[i].text.p);
    vec_free(&server.letters);
    vec_free(&server.peers);
    vec_free(&guests);
    shut();
}

/**
 * Answer a request for the list of pages.
 * @param peer (int)
 * @return (void)
 */
static void send_list(int peer) {
    Buf b        = {0};
    int n        = 0;
    const App* a = app_home();
    buf_putc(&b, '[');
    for (size_t i = 0; i < a->wins.n; i++)
        for (size_t k = 0; k < a->wins.p[i]->tabs.n; k++) {
            const Tab* t = a->wins.p[i]->tabs.p[k];
            Buf id       = {0};
            if (!dev_may_see(t))
                continue;
            dev_target_id(DEV_TARGET, t->id, &id);
            dev_put(&b,
                    "%r{'id':%s,'type':'page','title':%z,'url':%s,'webSocketDebuggerUrl':"
                    "'ws://127.0.0.1:%d/devtools/page/%r/%r'}",
                    n++ ? S(",") : S(""), buf_str(&id), t->title ? t->title : "", tab_url(t),
                    server.port, buf_str(&id), str_c(server.secret));
            buf_free(&id);
        }
    buf_putc(&b, ']');
    pthread_mutex_lock(&server.lock);
    for (size_t i = 0; i < server.peers.n; i++)
        if (server.peers.p[i]->serial == peer)
            answer(server.peers.p[i], "200 OK", buf_str(&b));
    pthread_mutex_unlock(&server.lock);
    os_loop_wake(server.loop);
    buf_free(&b);
}

/**
 * Close the connection of a tool that asked for a page which is not there.
 * @param peer (int)
 * @return (void)
 */
static void send_away(int peer) {
    pthread_mutex_lock(&server.lock);
    for (size_t i = 0; i < server.peers.n; i++)
        if (server.peers.p[i]->serial == peer) {
            put_frame(server.peers.p[i], 8, S(""));
            server.peers.p[i]->last = true;
        }
    pthread_mutex_unlock(&server.lock);
    os_loop_wake(server.loop);
}

/**
 * A tool has connected: make its first session, and tell the user.
 * @param l (const Letter*)
 * @return (void)
 */
static void say_hello(const Letter* l) {
    int tab = 0;
    if (strncmp(l->path, "browser", 7)) {
        App* a = app_home();
        for (size_t i = 0; i < a->wins.n && !tab; i++)
            for (size_t k = 0; k < a->wins.p[i]->tabs.n && !tab; k++) {
                Buf id = {0};
                dev_target_id(DEV_TARGET, a->wins.p[i]->tabs.p[k]->id, &id);
                if (str_eq(buf_str(&id), str_c(l->path)) && dev_may_see(a->wins.p[i]->tabs.p[k]))
                    tab = a->wins.p[i]->tabs.p[k]->id;
                buf_free(&id);
            }
        if (!tab) {
            send_away(l->peer);
            return;
        }
    }
    DevClient* c =
        dev_client(send_json, (void*)(intptr_t)l->peer, tab ? DEV_TARGET : DEV_BROWSER, tab, false);
    vec_push(&guests, (Guest){l->peer, c});
    dev_say_connected();
}

/**
 * Handle what the thread has posted.
 * @return (void)
 */
void dev_serve_pump(void) {
    if (!server.on)
        return;
    for (;;) {
        pthread_mutex_lock(&server.lock);
        bool any = server.letters.n > 0;
        Letter l = {0};
        if (any) {
            l = server.letters.p[0];
            vec_remove(&server.letters, 0);
        }
        pthread_mutex_unlock(&server.lock);
        if (!any)
            return;
        if (l.bye)
            guest_gone(l.peer);
        else if (l.hello)
            say_hello(&l);
        else if (l.path[0])
            send_list(l.peer);
        for (size_t i = 0; l.text.p && i < guests.n; i++)
            if (guests.p[i].peer == l.peer) {
                dev_message(guests.p[i].client, l.text);
                break;
            }
        free((char*)l.text.p);
        if (!server.on)
            return;
    }
}
