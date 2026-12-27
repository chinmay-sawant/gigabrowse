#include "linux_wire.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define SERVER_IDS 0xff000000u
#define FDS_MAX 28

typedef struct Object {
    int kind;
    void* on;
} Object;

static struct {
    int fd;
    Buf out, in;
    size_t at;
    VEC(int) out_fds, in_fds;
    VEC(Object) ours;
    VEC(Object) theirs;
    VEC(u32) spare;
    bool broken;
} wire = {.fd = -1};

/**
 * Connect to the display server.
 * @return (bool)
 */
bool wire_open(void) {
    const char *given = getenv("WAYLAND_SOCKET"), *name = getenv("WAYLAND_DISPLAY"),
               *dir = getenv("XDG_RUNTIME_DIR");
    if (given && *given) {
        wire.fd = atoi(given);
        fcntl(wire.fd, F_SETFD, FD_CLOEXEC);
        unsetenv("WAYLAND_SOCKET");
    } else {
        struct sockaddr_un a = {.sun_family = AF_UNIX};
        if (!name || !*name || (name[0] != '/' && !dir))
            return false;
        int n = name[0] == '/' ? snprintf(a.sun_path, sizeof a.sun_path, "%s", name)
                               : snprintf(a.sun_path, sizeof a.sun_path, "%s/%s", dir, name);
        if (n < 0 || (size_t)n >= sizeof a.sun_path)
            return false;
        wire.fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (wire.fd < 0 || connect(wire.fd, (struct sockaddr*)&a, sizeof a)) {
            wire_close();
            return false;
        }
    }
    vec_push(&wire.ours, (Object){0});
    return true;
}

/**
 * End the connection.
 * @return (void)
 */
void wire_close(void) {
    if (wire.fd >= 0)
        close(wire.fd);
    for (size_t i = 0; i < wire.in_fds.n; i++)
        close(wire.in_fds.p[i]);
    for (size_t i = 0; i < wire.out_fds.n; i++)
        close(wire.out_fds.p[i]);
    buf_free(&wire.out);
    buf_free(&wire.in);
    vec_free(&wire.out_fds);
    vec_free(&wire.in_fds);
    vec_free(&wire.ours);
    vec_free(&wire.theirs);
    vec_free(&wire.spare);
    memset(&wire, 0, sizeof wire);
    wire.fd = -1;
}

/**
 * Return the descriptor to wait on.
 * @return (int)
 */
int wire_fd(void) { return wire.fd; }

/**
 * Find an object by its number.
 * @param object (u32)
 * @return (Object*) NULL when there never was one
 */
static Object* find(u32 object) {
    if (object >= SERVER_IDS)
        return object - SERVER_IDS < wire.theirs.n ? &wire.theirs.p[object - SERVER_IDS] : NULL;
    return object && object < wire.ours.n ? &wire.ours.p[object] : NULL;
}

/**
 * Make a number for a new object of ours.
 * @param kind (int) not 0
 * @param on (void*) what it belongs to
 * @return (u32)
 */
u32 wire_make(int kind, void* on) {
    if (wire.spare.n) {
        u32 id          = vec_pop(&wire.spare);
        wire.ours.p[id] = (Object){kind, on};
        return id;
    }
    vec_push(&wire.ours, (Object){kind, on});
    return (u32)wire.ours.n - 1;
}

/**
 * Return the kind that an object was made with.
 * @param object (u32)
 * @return (int) 0 when it is gone
 */
int wire_kind(u32 object) {
    const Object* o = find(object);
    return o ? o->kind : 0;
}

/**
 * Return what an object belongs to.
 * @param object (u32)
 * @return (void*)
 */
void* wire_on(u32 object) {
    const Object* o = find(object);
    return o ? o->on : NULL;
}

/**
 * Note an object that the server has made.
 * @param object (u32)
 * @param kind (int)
 * @return (void)
 */
void wire_adopt(u32 object, int kind) {
    if (object < SERVER_IDS || object - SERVER_IDS > 4096)
        return;
    while (wire.theirs.n <= object - SERVER_IDS)
        vec_push(&wire.theirs, (Object){0});
    wire.theirs.p[object - SERVER_IDS] = (Object){kind, NULL};
}

/**
 * Ignore what still comes for an object that we have destroyed.
 * @param object (u32)
 * @return (void)
 */
void wire_forget(u32 object) {
    Object* o = find(object);
    if (o)
        *o = (Object){0};
}

/**
 * Use a number again, now that the server has done so, too.
 * @param object (u32)
 * @return (void)
 */
void wire_deleted(u32 object) {
    if (object >= SERVER_IDS || !find(object))
        return;
    wire.ours.p[object] = (Object){0};
    vec_push(&wire.spare, object);
}

/**
 * Append a word.
 * @param v (u32)
 * @return (void)
 */
static void put(u32 v) { buf_put(&wire.out, &v, 4); }

/**
 * Append a string with its length and its zero, filled up to a word.
 * @param s (const char*) NULL for none
 * @return (void)
 */
static void put_text(const char* s) {
    static const char zeros[4];
    if (!s) {
        put(0);
        return;
    }
    size_t n = strlen(s) + 1;
    put((u32)n);
    buf_put(&wire.out, s, n);
    buf_put(&wire.out, zeros, (4 - n % 4) % 4);
}

/**
 * Send a request; it leaves with the next wire_flush.
 * @param object (u32)
 * @param op (int)
 * @param form (const char*) a letter for each argument
 * @return (void)
 */
void wire_send(u32 object, int op, const char* form, ...) {
    va_list ap;
    size_t from = wire.out.n;
    put(object);
    put(0);
    va_start(ap, form);
    for (const char* f = form; *f; f++) {
        if (*f == 'f')
            put((u32)(i32)(va_arg(ap, f64) * 256));
        else if (*f == 's')
            put_text(va_arg(ap, const char*));
        else if (*f == 'h') {
            int fd = fcntl(va_arg(ap, int), F_DUPFD_CLOEXEC, 0);
            vec_push(&wire.out_fds, fd);
        } else
            put(va_arg(ap, u32));
    }
    va_end(ap);
    u32 head = (u32)(wire.out.n - from) << 16 | (u32)op;
    memcpy(wire.out.p + from + 4, &head, 4);
    if (wire.out.n > 32768 || wire.out_fds.n >= FDS_MAX)
        wire_flush();
}

/**
 * Send what waits, and wait for a server that is slow to take it.
 * @return (bool) false when it has gone
 */
bool wire_flush(void) {
    while (wire.out.n && !wire.broken) {
        union {
            struct cmsghdr h;
            char room[CMSG_SPACE(sizeof(int) * FDS_MAX)];
        } c;
        struct iovec io = {wire.out.p, wire.out.n};
        struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1};
        size_t nfds     = MIN(wire.out_fds.n, (size_t)FDS_MAX);
        if (nfds) {
            memset(&c, 0, sizeof c);
            m.msg_control    = &c;
            m.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
            c.h.cmsg_level   = SOL_SOCKET;
            c.h.cmsg_type    = SCM_RIGHTS;
            c.h.cmsg_len     = CMSG_LEN(sizeof(int) * nfds);
            memcpy(CMSG_DATA(&c.h), wire.out_fds.p, sizeof(int) * nfds);
        }
        ssize_t n = sendmsg(wire.fd, &m, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd f = {wire.fd, POLLOUT, 0};
            wire.broken     = poll(&f, 1, 5000) <= 0;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            wire.broken = true;
            break;
        }
        memmove(wire.out.p, wire.out.p + n, wire.out.n - (size_t)n);
        wire.out.n -= (size_t)n;
        for (size_t i = 0; i < nfds; i++)
            close(wire.out_fds.p[i]);
        memmove(wire.out_fds.p, wire.out_fds.p + nfds, (wire.out_fds.n - nfds) * sizeof(int));
        wire.out_fds.n -= nfds;
    }
    return !wire.broken;
}

/**
 * Read all that has come, without waiting.
 * @return (bool) false when the server has gone
 */
bool wire_read(void) {
    if (wire.at) {
        memmove(wire.in.p, wire.in.p + wire.at, wire.in.n - wire.at);
        wire.in.n -= wire.at;
        wire.at = 0;
    }
    for (;;) {
        union {
            struct cmsghdr h;
            char room[CMSG_SPACE(sizeof(int) * FDS_MAX)];
        } c;

        buf_reserve(&wire.in, 8192);
        struct iovec io = {wire.in.p + wire.in.n, 8192};
        struct msghdr m = {
            .msg_iov = &io, .msg_iovlen = 1, .msg_control = &c, .msg_controllen = sizeof c};
        ssize_t n = recvmsg(wire.fd, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return errno == EAGAIN || errno == EWOULDBLOCK;
        for (struct cmsghdr* h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h)) {
            if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS)
                continue;
            size_t k = (h->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < k; i++) {
                int fd;
                memcpy(&fd, CMSG_DATA(h) + i * sizeof fd, sizeof fd);
                vec_push(&wire.in_fds, fd);
            }
        }
        if (n == 0)
            return false;
        wire.in.n += (size_t)n;
        if (n < 8192)
            return true;
    }
}

/**
 * Take the next whole message out of what has been read.
 * @param m (WireMsg*)
 * @return (bool) false when there is none
 */
bool wire_next(WireMsg* m) {
    u32 head[2];
    if (wire.in.n - wire.at < 8)
        return false;
    memcpy(head, wire.in.p + wire.at, 8);
    size_t n = head[1] >> 16;
    if (n < 8 || wire.in.n - wire.at < n)
        return false;
    m->object = head[0];
    m->op     = head[1] & 0xffff;
    m->at     = (const u8*)wire.in.p + wire.at + 8;
    m->end    = m->at + n - 8;
    wire.at += n;
    return true;
}

/**
 * Read a number.
 * @param m (WireMsg*)
 * @return (u32)
 */
u32 wire_u(WireMsg* m) {
    u32 v = 0;
    if (m->end - m->at >= 4) {
        memcpy(&v, m->at, 4);
        m->at += 4;
    }
    return v;
}

/**
 * Read a number with a sign.
 * @param m (WireMsg*)
 * @return (i32)
 */
i32 wire_i(WireMsg* m) { return (i32)wire_u(m); }

/**
 * Read a number with a fraction.
 * @param m (WireMsg*)
 * @return (f32)
 */
f32 wire_f(WireMsg* m) { return (f32)wire_i(m) / 256; }

/**
 * Read an array of bytes.
 * @param m (WireMsg*)
 * @return (Str) borrowed
 */
Str wire_array(WireMsg* m) {
    u32 n    = wire_u(m);
    size_t k = MIN((size_t)n, (size_t)(m->end - m->at));
    Str s    = str_n((const char*)m->at, k);
    m->at += MIN((k + 3) & ~(size_t)3, (size_t)(m->end - m->at));
    return s;
}

/**
 * Read a string.
 * @param m (WireMsg*)
 * @return (Str) borrowed, without the zero at its end
 */
Str wire_s(WireMsg* m) {
    Str s = wire_array(m);
    return s.n ? str_n(s.p, strnlen(s.p, s.n)) : S("");
}

/**
 * Take the file descriptor that came first.
 * @return (int) -1 when none did
 */
int wire_take_fd(void) {
    if (!wire.in_fds.n)
        return -1;
    int fd = wire.in_fds.p[0];
    vec_remove(&wire.in_fds, 0);
    return fd;
}
