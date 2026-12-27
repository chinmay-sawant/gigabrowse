#include "internal.h"

enum { READ_STEP = 64 << 10, KEPT_MOST = 256 };

enum { HANDLE_ALONG = 1, HANDLE_TOLD = 2 };

#define GOT_IT UINT32_MAX

typedef struct Header {
    u32 length, id, serial, has_handle;
    u64 name;
} Header;

typedef struct Passing {
    size_t at;
    IpcHandle h;
} Passing;

struct IpcChannel {
    IpcHandle h, process;
    IpcSide side;
    const IpcProtocol* proto;
    Buf in, out;
    size_t in_at, out_at;
    VEC(Passing) passing;
    VEC(IpcHandle) kept;
    IpcHandle came[IPC_HANDLES_MAX];
    int ncame;
    IpcHandle given;
    Buf picked;
    const char* why;
    f64 allowance, allowed_at;
    _Alignas(16) u8 body[IPC_BODY_MAX];
};

/**
 * Mark the channel as broken for good, with the reason.
 * @param c (IpcChannel*)
 * @param why (const char*)
 * @return (IpcResult)
 */
static IpcResult broken(IpcChannel* c, const char* why) {
    if (!c->why)
        c->why = why;
    return IPC_BROKEN;
}

/**
 * Wrap a handle of ipc_pair, which the channel owns from now on.
 * @param h (IpcHandle)
 * @param side (IpcSide)
 * @param proto (const IpcProtocol*)
 * @return (IpcChannel*)
 */
IpcChannel* ipc_open(IpcHandle h, IpcSide side, const IpcProtocol* proto) {
    IpcChannel* c = xcalloc(1, sizeof *c);
    c->h          = ipc_sys_open(h);
    c->process    = IPC_NO_HANDLE;
    c->given      = IPC_NO_HANDLE;
    c->side       = side;
    c->allowance  = IPC_BURST;
    c->allowed_at = now_ms();
    ipc_set_protocol(c, proto);
    return c;
}

/**
 * Close the handle of the last message when nobody took it.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void drop_given(IpcChannel* c) {
    if (c->given != IPC_NO_HANDLE)
        ipc_sys_close(c->given);
    c->given = IPC_NO_HANDLE;
}

/**
 * Take the handle of the last message, which is closed with the next one else.
 * @param c (IpcChannel*)
 * @return (IpcHandle)
 */
IpcHandle ipc_claim(IpcChannel* c) {
    const IpcHandle h = c->given;
    c->given          = IPC_NO_HANDLE;
    return h;
}

/**
 * Close the channel with every handle that was on its way.
 * @param c (IpcChannel*)
 * @return (void)
 */
void ipc_free(IpcChannel* c) {
    if (!c)
        return;
    drop_given(c);
    for (int i = 0; i < c->ncame; i++)
        ipc_sys_close(c->came[i]);
    for (size_t i = 0; i < c->passing.n; i++)
        ipc_sys_close(c->passing.p[i].h);
    vec_free(&c->passing);
    for (size_t i = 0; i < c->kept.n; i++)
        ipc_sys_close(c->kept.p[i]);
    vec_free(&c->kept);
    buf_free(&c->in);
    buf_free(&c->picked);
    buf_free(&c->out);
    ipc_sys_shut(c->h);
    free(c);
}

/**
 * Speak another protocol from here on.
 * @param c (IpcChannel*)
 * @param proto (const IpcProtocol*)
 * @return (void)
 */
void ipc_set_protocol(IpcChannel* c, const IpcProtocol* proto) {
    for (u32 i = 0; i < proto->nmessages; i++)
        if (proto->messages[i].size > IPC_BODY_MAX)
            panic("ipc: %s is too large", proto->messages[i].name);
    c->proto = proto;
}

/**
 * Name the process that handles are made for.
 * @param c (IpcChannel*)
 * @param process (IpcHandle)
 * @return (void)
 */
void ipc_set_peer(IpcChannel* c, IpcHandle process) { c->process = process; }

/**
 * Return what to wait for, beside other things, until something can be received.
 * @param c (const IpcChannel*)
 * @return (IpcHandle)
 */
IpcHandle ipc_waits(const IpcChannel* c) { return c->h; }

/**
 * Return how many bytes the other side has not taken yet.
 * @param c (const IpcChannel*)
 * @return (size_t)
 */
size_t ipc_unsent(const IpcChannel* c) { return c->out.n - c->out_at; }

/**
 * Tell whether the next message is here already, read together with the one before it.
 * @param c (const IpcChannel*)
 * @return (bool)
 */
bool ipc_holds(const IpcChannel* c) {
    Header h;
    if (c->why || c->in.n - c->in_at < sizeof h)
        return false;
    memcpy(&h, c->in.p + c->in_at, sizeof h);
    return c->in.n - c->in_at - sizeof h >= h.length;
}

/**
 * Return why the channel is broken, "" when it is not.
 * @param c (const IpcChannel*)
 * @return (const char*)
 */
const char* ipc_why(const IpcChannel* c) { return c->why ? c->why : ""; }

/**
 * Close the copy of a handle that went out, at once or when the other side has it.
 * @param c (IpcChannel*)
 * @param h (IpcHandle)
 * @return (void)
 */
static void part_with(IpcChannel* c, IpcHandle h) {
    if (!ipc_sys_keeps(h)) {
        ipc_sys_close(h);
        return;
    }
    vec_push(&c->kept, h);
    if (c->kept.n > KEPT_MOST) {
        ipc_sys_close(c->kept.p[0]);
        vec_remove(&c->kept, 0);
    }
}

/**
 * Write what the other side takes without waiting; false when it is gone.
 * @param c (IpcChannel*)
 * @return (bool)
 */
static bool push(IpcChannel* c) {
    while (c->out_at < c->out.n) {
        IpcHandle pass = IPC_NO_HANDLE;
        size_t end     = c->out.n;
        if (c->passing.n && c->passing.p[0].at == c->out_at)
            pass = c->passing.p[0].h;
        const size_t next = pass == IPC_NO_HANDLE ? 0 : 1;
        if (c->passing.n > next)
            end = c->passing.p[next].at;
        size_t n       = end - c->out_at;
        const SysIo io = ipc_sys_write(c->h, c->out.p + c->out_at, &n, pass);
        if (io == SYS_WOULD_WAIT)
            return true;
        if (io == SYS_CLOSED) {
            broken(c, "the other side is gone");
            return false;
        }
        c->out_at += n;
        if (pass != IPC_NO_HANDLE) {
            vec_remove(&c->passing, 0);
            part_with(c, pass);
        }
    }
    c->out.n = c->out_at = 0;
    return true;
}

/**
 * Forget what has been written once that is most of the queue, which a slow reader never lets run
 * empty.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void compact(IpcChannel* c) {
    if (!c->out_at || c->out_at < c->out.n / 2)
        return;
    memmove(c->out.p, c->out.p + c->out_at, c->out.n - c->out_at);
    c->out.n -= c->out_at;
    for (size_t i = 0; i < c->passing.n; i++)
        c->passing.p[i].at -= c->out_at;
    c->out_at = 0;
}

/**
 * Queue a message and write as much of the queue as the other side takes at once.
 * @param c (IpcChannel*)
 * @param id (u32)
 * @param serial (u32)
 * @param body (const void*)
 * @return (bool)
 */
bool ipc_send(IpcChannel* c, u32 id, u32 serial, const void* body) {
    if (c->why)
        return false;
    if (id >= c->proto->nmessages || !(c->proto->messages[id].from & c->side))
        panic("ipc: %s has no message %u to send", c->proto->name, id);
    compact(c);
    const IpcMessage* m   = &c->proto->messages[id];
    const size_t at       = c->out.n;
    const IpcHandle given = ipc_message_handle(m, body);
    Header h              = {.id = id, .serial = serial, .has_handle = given != IPC_NO_HANDLE};
    if (h.has_handle) {
        Passing p = {.at = at};
        if (!ipc_sys_give(given, c->process, &p.h, &h.name)) {
            broken(c, "a handle could not be given");
            return false;
        }
        if (p.h != IPC_NO_HANDLE) {
            vec_push(&c->passing, p);
            h.has_handle = ipc_sys_keeps(p.h) ? HANDLE_TOLD : HANDLE_ALONG;
        }
    }
    c->allowance = MIN(c->allowance + 1, IPC_BURST);
    buf_put(&c->out, &h, sizeof h);
    ipc_encode(m, body, &c->out);
    h.length = (u32)(c->out.n - at - sizeof h);
    memcpy(c->out.p + at, &h, sizeof h);
    if (h.length > IPC_FRAME_MAX)
        panic("ipc: %s is longer than a frame", m->name);
    if (!push(c))
        return false;
    if (c->out.n - c->out_at > IPC_QUEUE_MAX) {
        broken(c, "the other side does not read");
        return false;
    }
    return true;
}

/**
 * Wait until everything queued is written; false when time is up or the other side is gone.
 * @param c (IpcChannel*)
 * @param timeout_ms (int)
 * @return (bool)
 */
bool ipc_flush(IpcChannel* c, int timeout_ms) {
    const f64 end = now_ms() + timeout_ms;
    while (!c->why && push(c) && c->out.n) {
        const f64 left = end - now_ms();
        if (timeout_ms >= 0 && left <= 0)
            return false;
        ipc_sys_wait(c->h, true, timeout_ms < 0 ? -1 : (int)left + 1);
    }
    return !c->why;
}

/**
 * Count one message of a child against what it may send; false when it sends too many.
 * @param c (IpcChannel*)
 * @return (bool)
 */
static bool afford(IpcChannel* c) {
    if (c->allowance < 1) {
        const f64 now = now_ms();
        c->allowance  = MIN(IPC_BURST, (now - c->allowed_at) * IPC_RATE / 1000);
        c->allowed_at = now;
    }
    return c->side == IPC_CHILD || (c->allowance -= 1) >= 0;
}

/**
 * Find the handle that belongs to a frame: the first that came, or the one the header names.
 * @param c (IpcChannel*)
 * @param h (const Header*)
 * @param out (IpcHandle*)
 * @return (bool)
 */
static bool claim_handle(IpcChannel* c, const Header* h, IpcHandle* out) {
    *out = IPC_NO_HANDLE;
    if (!h->has_handle)
        return !h->name;
    if (h->has_handle > HANDLE_TOLD || c->side == IPC_BROKER)
        return false;
    if (h->name) {
        *out = (IpcHandle)h->name;
        return true;
    }
    if (!c->ncame)
        return false;
    *out = c->came[0];
    memmove(c->came, c->came + 1, sizeof *c->came * (size_t)--c->ncame);
    if (h->has_handle == HANDLE_TOLD) {
        const Header got = {.id = GOT_IT};
        buf_put(&c->out, &got, sizeof got);
        push(c);
    }
    return true;
}

/**
 * Take in that the other side has the handle that went out first.
 * @param c (IpcChannel*)
 * @param h (const Header*)
 * @return (bool) false: it cannot have one
 */
static bool got_it(IpcChannel* c, const Header* h) {
    if (!c->kept.n || h->length || h->serial || h->has_handle || h->name)
        return false;
    ipc_sys_close(c->kept.p[0]);
    vec_remove(&c->kept, 0);
    c->in_at += sizeof *h;
    return true;
}

/**
 * Hand out the next complete frame, if there is one.
 * @param c (IpcChannel*)
 * @param in (IpcIncoming*)
 * @return (IpcResult)
 */
static IpcResult parse(IpcChannel* c, IpcIncoming* in) {
    Header h;
    if (c->in.n - c->in_at < sizeof h)
        return IPC_NOTHING;
    memcpy(&h, c->in.p + c->in_at, sizeof h);
    if (h.length > IPC_FRAME_MAX)
        return broken(c, "a frame is too long");
    if (h.id == GOT_IT && got_it(c, &h))
        return parse(c, in);
    if (h.id >= c->proto->nmessages || !(c->proto->messages[h.id].from & ~(u32)c->side))
        return broken(c, "a message that the other side has no right to send");
    if (c->in.n - c->in_at - sizeof h < h.length)
        return IPC_NOTHING;
    if (!afford(c))
        return broken(c, "too many messages");
    const IpcMessage* m = &c->proto->messages[h.id];
    IpcHandle handle;
    if (!claim_handle(c, &h, &handle))
        return broken(c, "a handle that does not belong here");
    c->given  = handle;
    Str frame = str_n(c->in.p + c->in_at + sizeof h, h.length);
    if (!ipc_decode(m, frame, handle, c->body))
        return broken(c, "a malformed message");
    c->in_at += sizeof h + h.length;
    *in = (IpcIncoming){.id = h.id, .serial = h.serial, .type = m, .body = c->body};
    return IPC_GOT;
}

/**
 * Read what has arrived, as far as one step goes.
 * @param c (IpcChannel*)
 * @return (SysIo)
 */
static SysIo pull(IpcChannel* c) {
    if (c->in_at) {
        memmove(c->in.p, c->in.p + c->in_at, c->in.n - c->in_at);
        c->in.n -= c->in_at;
        c->in_at = 0;
    }
    IpcHandle handles[IPC_HANDLES_MAX];
    int nhandles = 0;
    size_t n     = READ_STEP;
    buf_reserve(&c->in, n);
    const SysIo io = ipc_sys_read(c->h, c->in.p + c->in.n, &n, handles, &nhandles);
    if (io != SYS_DONE)
        return io;
    c->in.n += n;
    for (int i = 0; i < MIN(nhandles, IPC_HANDLES_MAX); i++)
        if (c->side == IPC_CHILD && c->ncame < IPC_HANDLES_MAX)
            c->came[c->ncame++] = handles[i];
        else
            ipc_sys_close(handles[i]);
    if (nhandles && c->side == IPC_BROKER)
        broken(c, "a handle from a child");
    return SYS_DONE;
}

/**
 * Take the first complete frame with an id out of what has arrived.
 * @param c (IpcChannel*)
 * @param id (u32)
 * @param in (IpcIncoming*)
 * @return (IpcResult)
 */
static IpcResult pick(IpcChannel* c, u32 id, IpcIncoming* in) {
    int handles = 0;
    Header h;
    for (size_t at = c->in_at; c->in.n - at >= sizeof h; at += sizeof h + h.length) {
        memcpy(&h, c->in.p + at, sizeof h);
        if (h.length > IPC_FRAME_MAX)
            return broken(c, "a frame is too long");
        if (c->in.n - at - sizeof h < h.length)
            break;
        if (h.id != id) {
            handles += h.has_handle && !h.name;
            continue;
        }
        const size_t n = sizeof h + h.length;
        c->picked.n    = 0;
        buf_put(&c->picked, c->in.p + at, n);
        memmove(c->in.p + c->in_at + n, c->in.p + c->in_at, at - c->in_at);
        memcpy(c->in.p + c->in_at, c->picked.p, n);
        if (h.has_handle && !h.name && handles < c->ncame) {
            const IpcHandle own = c->came[handles];
            memmove(c->came + 1, c->came, sizeof *c->came * (size_t)handles);
            c->came[0] = own;
        }
        return parse(c, in);
    }
    return IPC_NOTHING;
}

/**
 * Wait for the next message, or the next with a certain id. What the message before it pointed to
 * is gone afterwards.
 * @param c (IpcChannel*)
 * @param id (const u32*) NULL: any
 * @param in (IpcIncoming*)
 * @param timeout_ms (int)
 * @return (IpcResult)
 */
static IpcResult receive(IpcChannel* c, const u32* id, IpcIncoming* in, int timeout_ms) {
    const f64 end = timeout_ms > 0 ? now_ms() + timeout_ms : 0;
    drop_given(c);
    for (;;) {
        if (c->why)
            return IPC_BROKEN;
        const IpcResult r = id ? pick(c, *id, in) : parse(c, in);
        if (r != IPC_NOTHING)
            return r;
        const SysIo io = pull(c);
        if (io == SYS_CLOSED)
            return c->in.n ? broken(c, "a frame that never ended") : IPC_CLOSED;
        if (io == SYS_DONE)
            continue;
        if (!push(c))
            return IPC_CLOSED;
        const f64 left = timeout_ms < 0 ? -1 : timeout_ms ? end - now_ms() : 0;
        if (timeout_ms >= 0 && left <= 0)
            return IPC_NOTHING;
        ipc_sys_wait(c->h, c->out.n > 0, timeout_ms < 0 ? -1 : (int)left + 1);
    }
}

/**
 * Wait for the next message. What the message before it pointed to is gone afterwards.
 * @param c (IpcChannel*)
 * @param in (IpcIncoming*)
 * @param timeout_ms (int)
 * @return (IpcResult)
 */
IpcResult ipc_recv(IpcChannel* c, IpcIncoming* in, int timeout_ms) {
    return receive(c, NULL, in, timeout_ms);
}

/**
 * Wait for the next message with an id, and leave those that come before it.
 * @param c (IpcChannel*)
 * @param id (u32)
 * @param in (IpcIncoming*)
 * @param timeout_ms (int)
 * @return (IpcResult)
 */
IpcResult ipc_await(IpcChannel* c, u32 id, IpcIncoming* in, int timeout_ms) {
    return receive(c, &id, in, timeout_ms);
}
