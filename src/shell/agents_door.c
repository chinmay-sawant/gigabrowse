/* agents_door.c - the connections of agents. The browser listens on a port of this computer only,
 * while the user has that on; a file of the profile that nobody else can read names the port and a
 * token, new each time, and whoever does not begin with it is sent away. `--mcp` starts this
 * program as the go-between that agents know how to start: it reads that file and passes lines on.
 * Two threads for each connection read and write, so that an agent that stalls holds up nothing. */
#include "agents.h"
#include "os.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define TOKEN_LEN 64
#define HELLO_MS 5000.0
#define LOOK_MS 10000.0        /* how long a reader sleeps before it looks whether it has to end */
#define LAST_MS 2000.0         /* for what is still to be sent when a connection ends */
#define SENDS_MOST (32u << 20) /* bytes that wait for a slow agent before it is dropped */
#define NEWS_MOST 256          /* lines that wait for the browser */

typedef struct Link {
    u32 id;
    int s, users;
    bool gone, over; /* the browser is through with it; nothing more will come */
    Buf out;
    pthread_cond_t more;
    struct Link* next;
} Link;

static struct {
    pthread_mutex_t mu;
    bool open;
    u32 round, ids; /* round: of the listening thread that counts */
    u16 port;
    char token[TOKEN_LEN + 1];
    Link* links;
    VEC(DoorNews) news;
} door = {.mu = PTHREAD_MUTEX_INITIALIZER};

/* ---- connections ---- */
/**
 * Put news in the line for the browser; the lock is held.
 * @param l (const Link*)
 * @param what (DoorWhat)
 * @param line (Str)
 * @return (void)
 */
static void tell(const Link* l, DoorWhat what, Str line) {
    DoorNews n = {.who = l->id, .what = (u8)what};
    buf_puts(&n.line, line);
    vec_push(&door.news, n);
    plat_wake();
}

/**
 * Let go of a connection; the last one closes and frees it. The lock is held.
 * @param l (Link*)
 * @return (void)
 */
static void let_go(Link* l) {
    if (--l->users)
        return;
    for (Link** at = &door.links; *at; at = &(*at)->next)
        if (*at == l) {
            *at = l->next;
            break;
        }
    os_sock_close(l->s);
    buf_free(&l->out);
    pthread_cond_destroy(&l->more);
    free(l);
}

/**
 * Send all of a text; false when the other side is gone.
 * @param s (int)
 * @param text (Str)
 * @return (bool)
 */
static bool send_all(int s, Str text) {
    while (text.n) {
        ptrdiff_t k = os_send(s, text.p, text.n);
        if (k < 0 && os_net_error() != EAGAIN)
            return false;
        if (k < 0)
            os_sock_wait(s, true, LOOK_MS);
        else
            text = str_sub(text, (size_t)k, text.n);
    }
    return true;
}

/**
 * Thread: send what the browser says until it is through with the connection.
 * @param ud (void*) Link*
 * @return (void*)
 */
static void* writer(void* ud) {
    Link* l = ud;
    os_thread_name("agent-out");
    pthread_mutex_lock(&door.mu);
    for (bool ok = true; ok;) {
        while (!l->out.n && !l->gone && !l->over)
            pthread_cond_wait(&l->more, &door.mu);
        if (!l->out.n && (l->gone || l->over))
            break;
        Buf now = l->out;
        l->out  = (Buf){0};
        pthread_mutex_unlock(&door.mu);
        ok = send_all(l->s, buf_str(&now));
        buf_free(&now);
        pthread_mutex_lock(&door.mu);
    }
    os_sock_finish(l->s);
    let_go(l);
    pthread_mutex_unlock(&door.mu);
    return NULL;
}

/**
 * Take the whole lines out of what came in and pass them on. The lock is held.
 * @param l (Link*)
 * @param in (Buf*)
 * @return (bool) false when the browser cannot keep up
 */
static bool pass_lines(Link* l, Buf* in) {
    size_t from = 0;
    for (;;) {
        Str left      = str_sub(buf_str(in), from, in->n);
        ptrdiff_t end = str_find_ch(left, '\n');
        if (end < 0)
            break;
        if (door.news.n >= NEWS_MOST)
            return false;
        Str line = str_trim(str_sub(left, 0, (size_t)end));
        if (line.n)
            tell(l, DOOR_LINE_IN, line);
        from += (size_t)end + 1;
    }
    memmove(in->p, in->p + from, in->n - from);
    in->n -= from;
    return true;
}

/**
 * Compare a line with the token in a time that does not depend on where they differ.
 * @param line (Str)
 * @param token (const char*) TOKEN_LEN bytes
 * @return (bool)
 */
static bool same(Str line, const char* token) {
    u8 d = line.n != TOKEN_LEN;
    for (size_t i = 0; i < line.n && i < TOKEN_LEN; i++)
        d |= (u8)(line.p[i] ^ token[i]);
    return !d;
}

/**
 * Read the first line of a connection, which has to be the token and to come soon.
 * @param s (int)
 * @param token (const char*)
 * @return (bool)
 */
static bool greeted(int s, const char* token) {
    char line[TOKEN_LEN + 1];
    size_t n       = 0;
    const f64 till = now_ms() + HELLO_MS;
    while (n < sizeof line) {
        if (!os_sock_wait(s, false, MAX(0, till - now_ms())))
            return false;
        ptrdiff_t k = os_recv(s, line + n, sizeof line - n);
        if (k <= 0)
            return false;
        n += (size_t)k;
    }
    return line[TOKEN_LEN] == '\n' && same(str_n(line, TOKEN_LEN), token);
}

/**
 * Wait until the last has been sent, but not for a program that does not take it: it would keep its
 * place for ever. The lock is held.
 * @param l (Link*) whose reader calls this
 * @return (void)
 */
static void see_off(Link* l) {
    const f64 till = now_ms() + LAST_MS;
    while (l->users > 1 && now_ms() < till) {
        pthread_mutex_unlock(&door.mu);
        os_sleep(20);
        pthread_mutex_lock(&door.mu);
    }
    if (l->users > 1)
        os_sock_finish(l->s);
}

/**
 * Thread: check who is there, then pass on what it says.
 * @param ud (void*) Link*
 * @return (void*)
 */
static void* reader(void* ud) {
    Link* l = ud;
    Buf in  = {0};
    char token[TOKEN_LEN + 1];
    os_thread_name("agent-in");
    pthread_mutex_lock(&door.mu);
    memcpy(token, door.token, sizeof token);
    pthread_mutex_unlock(&door.mu);
    bool ok = greeted(l->s, token);
    pthread_mutex_lock(&door.mu);
    if (ok && !l->gone) {
        l->users++;
        if (os_thread(writer, l, 0))
            tell(l, DOOR_CAME, S(""));
        else {
            l->users--;
            ok = false;
        }
    }
    const bool came = ok && !l->gone;
    while (ok && !l->gone) {
        char part[8192];
        pthread_mutex_unlock(&door.mu);
        ptrdiff_t k = os_sock_wait(l->s, false, LOOK_MS) ? os_recv(l->s, part, sizeof part) : -2;
        pthread_mutex_lock(&door.mu);
        if (k == -2)
            continue;
        if (k > 0)
            buf_put(&in, part, (size_t)k);
        ok = k > 0 && pass_lines(l, &in) && in.n <= DOOR_LINE;
    }
    if (came && !l->gone)
        tell(l, DOOR_GONE, S(""));
    else
        l->gone = true;
    pthread_cond_signal(&l->more);
    see_off(l);
    let_go(l);
    pthread_mutex_unlock(&door.mu);
    buf_free(&in);
    return NULL;
}

/* ---- the port ---- */
/**
 * Take a new connection, unless there are too many.
 * @param s (int)
 * @return (void)
 */
static void admit(int s) {
    int n = 0;
    pthread_mutex_lock(&door.mu);
    for (const Link* l = door.links; l; l = l->next)
        n++;
    Link* l = n < DOOR_MOST && door.open ? xcalloc(1, sizeof *l) : NULL;
    if (l) {
        *l = (Link){.id = ++door.ids, .s = s, .users = 1, .next = door.links};
        pthread_cond_init(&l->more, NULL);
        door.links = l;
        if (!os_thread(reader, l, 0))
            let_go(l);
    } else
        os_sock_close(s);
    pthread_mutex_unlock(&door.mu);
}

typedef struct Listener {
    int s;
    u32 round;
} Listener;

/**
 * Thread: wait for connections until the door is closed.
 * @param ud (void*) Listener*
 * @return (void*)
 */
static void* listener(void* ud) {
    Listener me = *(Listener*)ud;
    free(ud);
    os_thread_name("agent-door");
    for (;;) {
        int s = os_accept(me.s);
        pthread_mutex_lock(&door.mu);
        const bool on = door.open && door.round == me.round;
        pthread_mutex_unlock(&door.mu);
        if (!on && s >= 0)
            os_sock_close(s);
        if (!on)
            break;
        if (s >= 0)
            admit(s);
        else
            os_sleep(200); /* too many files are open, for one: that passes */
    }
    os_sock_close(me.s);
    return NULL;
}

/**
 * Open a connection to a port of this computer.
 * @param port (u16)
 * @return (int) -1 when nobody listens
 */
static int knock(u16 port) {
    int error;
    int s = os_connect(&(OsAddr){.ip = {127, 0, 0, 1}, .port = port}, &error);
    return s;
}

/**
 * Tell whether agents can connect.
 * @return (bool)
 */
bool door_is_open(void) { return door.open; }

/**
 * Listen for agents, and write down where and with which token.
 * @param p (const Profile*)
 * @return (bool)
 */
bool door_open(const Profile* p) {
    if (door.open)
        return true;
    OsAddr a      = {.ip = {127, 0, 0, 1}};
    int s         = p->dir ? os_listen(&a) : -1;
    Buf b         = {0};
    Listener* who = xcalloc(1, sizeof *who);
    u8 raw[TOKEN_LEN / 2];
    if (s < 0) {
        free(who);
        return false;
    }
    os_random(raw, sizeof raw);
    pthread_mutex_lock(&door.mu);
    for (size_t i = 0; i < sizeof raw; i++)
        snprintf(door.token + 2 * i, 3, "%02x", raw[i]);
    door.open = true;
    door.port = a.port;
    *who      = (Listener){s, ++door.round};
    pthread_mutex_unlock(&door.mu);
    buf_printf(&b, "%d %s\n", a.port, door.token);
    bool wrote   = profile_file_write(p, DOOR_FILE, buf_str(&b));
    bool started = wrote && os_thread(listener, who, 0);
    buf_free(&b);
    if (started)
        return true;
    os_sock_close(s);
    free(who);
    door.open = false;
    return false;
}

/**
 * Stop listening and end all connections.
 * @param p (const Profile*)
 * @return (void)
 */
void door_close(const Profile* p) {
    if (!door.open)
        return;
    pthread_mutex_lock(&door.mu);
    door.open = false;
    for (Link* l = door.links; l; l = l->next) {
        l->gone = true;
        pthread_cond_signal(&l->more);
    }
    for (size_t i = 0; i < door.news.n; i++)
        buf_free(&door.news.p[i].line);
    vec_free(&door.news);
    memset(door.token, 0, sizeof door.token);
    pthread_mutex_unlock(&door.mu);
    int s = knock(door.port); /* so that the thread that waits there sees it */
    if (s >= 0) {
        os_sock_wait(s, true, 200);
        os_sock_close(s);
    }
    char* path = profile_path(p, DOOR_FILE);
    os_remove(path);
    free(path);
}

/**
 * Take the next news of a connection.
 * @param out (DoorNews*)
 * @return (bool) false when there are none
 */
bool door_next(DoorNews* out) {
    pthread_mutex_lock(&door.mu);
    const bool any = door.news.n > 0;
    if (any) {
        *out = door.news.p[0];
        vec_remove(&door.news, 0);
    }
    pthread_mutex_unlock(&door.mu);
    return any;
}

/**
 * Find a connection. The lock is held.
 * @param who (u32)
 * @return (Link*) or NULL
 */
static Link* link_of(u32 who) {
    Link* l = door.links;
    while (l && l->id != who)
        l = l->next;
    return l && !l->gone ? l : NULL;
}

/**
 * Send a line to an agent; one that takes nothing for too long is dropped.
 * @param who (u32)
 * @param line (Str)
 * @return (void)
 */
void door_say(u32 who, Str line) {
    pthread_mutex_lock(&door.mu);
    Link* l = link_of(who);
    if (l && l->out.n + line.n > SENDS_MOST) {
        l->gone  = true;
        l->out.n = 0;
        tell(l, DOOR_GONE, S(""));
    } else if (l) {
        buf_puts(&l->out, line);
        buf_putc(&l->out, '\n');
    }
    if (l)
        pthread_cond_signal(&l->more);
    pthread_mutex_unlock(&door.mu);
}

/**
 * End a connection once what was said has been sent.
 * @param who (u32)
 * @return (void)
 */
void door_shut(u32 who) {
    pthread_mutex_lock(&door.mu);
    Link* l = link_of(who);
    if (l) {
        l->gone = true;
        pthread_cond_signal(&l->more);
    }
    pthread_mutex_unlock(&door.mu);
}

/* ---- the go-between ---- */
/**
 * Thread: pass what the agent says to the browser.
 * @param ud (void*) int*, the socket
 * @return (void*)
 */
static void* from_agent(void* ud) {
    const int s = *(int*)ud;
    char part[8192];
    ptrdiff_t k;
    while ((k = os_read(0, part, sizeof part)) > 0)
        if (!send_all(s, str_n(part, (size_t)k)))
            break;
    os_sock_finish(s);
    return NULL;
}

/**
 * Connect to the browser that has a profile open, and say the token.
 * @param dir (const char*)
 * @return (int) a socket, or -1
 */
static int find_browser(const char* dir) {
    char path[4096];
    Buf b    = {0};
    int port = 0, end = 0, s = -1;
    snprintf(path, sizeof path, "%s/" DOOR_FILE, dir);
    if (file_read(path, &b)) {
        buf_putc(&b, 0);
        if (sscanf(b.p, "%d %n", &port, &end) == 1 && port > 0 && port < 65536 && end > 0)
            s = knock((u16)port);
    }
    if (s >= 0 && (!os_sock_wait(s, true, HELLO_MS) || !send_all(s, str_c(b.p + end)))) {
        os_sock_close(s);
        s = -1;
    }
    buf_free(&b);
    return s;
}

/**
 * Pass messages between an agent, on stdin and stdout, and the browser that runs.
 * @param dir (const char*) of the profile; NULL: that of the user
 * @return (int) the status to exit with
 */
int agents_bridge(const char* dir) {
    char* own = dir ? NULL : profile_default_dir();
    int s     = find_browser(dir ? dir : own);
    free(own);
    bool said = false;
    char part[8192];
    if (s >= 0 && os_thread(from_agent, &s, 0))
        for (;;) {
            os_sock_wait(s, false, -1);
            ptrdiff_t k = os_recv(s, part, sizeof part);
            if (k < 0 && os_net_error() == EAGAIN)
                continue;
            if (k <= 0 || !os_write(1, part, (size_t)k))
                break;
            said = true;
        }
    if (said)
        return 0;
    fprintf(stderr,
            "%s is not running, or access for agents is off. The user can turn it on in "
            "the browser, at about:agents.\n",
            APP_NAME);
    return 1;
}
