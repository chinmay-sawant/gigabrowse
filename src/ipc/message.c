#include "internal.h"

/**
 * Return the place of a field in a message struct.
 * @param body (const void*)
 * @param f (const IpcField*)
 * @return (const void*)
 */
static const void* member(const void* body, const IpcField* f) { return (const u8*)body + f->at; }

/**
 * Append the fields of a message to out. Handles are not part of the bytes, only their size is.
 * @param m (const IpcMessage*)
 * @param body (const void*)
 * @param out (Buf*)
 * @return (void)
 */
void ipc_encode(const IpcMessage* m, const void* body, Buf* out) {
    static const u8 widths[] = {[IPC_BOOL] = 1, [IPC_U32] = 4, [IPC_U64] = 8};
    for (int i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        const void* at    = member(body, f);
        if (f->type == IPC_TEXT || f->type == IPC_BYTES) {
            const Str* s = at;
            u32 n        = (u32)s->n;
            buf_put(out, &n, sizeof n);
            buf_puts(out, *s);
        } else if (f->type == IPC_SHARED) {
            const IpcShared* shared = at;
            u64 n                   = shared->h == IPC_NO_HANDLE ? 0 : shared->size;
            buf_put(out, &n, sizeof n);
        } else {
            buf_put(out, at, widths[f->type]);
        }
    }
}

/**
 * Return the handle a message carries, IPC_NO_HANDLE when it has none.
 * @param m (const IpcMessage*)
 * @param body (const void*)
 * @return (IpcHandle)
 */
IpcHandle ipc_message_handle(const IpcMessage* m, const void* body) {
    for (int i = 0; i < m->nfields; i++)
        if (m->fields[i].type == IPC_SHARED)
            return ((const IpcShared*)member(body, &m->fields[i]))->h;
    return IPC_NO_HANDLE;
}

/**
 * Move n bytes from the front of the frame to a variable; false when there are fewer.
 * @param frame (Str*)
 * @param to (void*)
 * @param n (size_t)
 * @return (bool)
 */
static bool take(Str* frame, void* to, size_t n) {
    if (frame->n < n)
        return false;
    memcpy(to, frame->p, n);
    *frame = str_n(frame->p + n, frame->n - n);
    return true;
}

/**
 * Tell whether a string is UTF-8 as it should be: no NUL, surrogate, overlong form or cut
 * character.
 * @param s (Str)
 * @return (bool)
 */
static bool clean_text(Str s) {
    for (size_t i = 0; i < s.n;) {
        const u8 c = (u8)s.p[i++];
        if (c < 0x80) {
            if (!c)
                return false;
            continue;
        }
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
        if (c < 0xC2 || c > 0xF4 || s.n - i < (size_t)more)
            return false;
        u32 cp = c & (0x3Fu >> more);
        for (int k = 0; k < more; k++, i++) {
            if (((u8)s.p[i] & 0xC0) != 0x80)
                return false;
            cp = cp << 6 | ((u8)s.p[i] & 0x3F);
        }
        if (cp < (more == 3   ? 0x10000u
                  : more == 2 ? 0x800u
                              : 0x80u) ||
            cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000))
            return false;
    }
    return true;
}

/**
 * Read one number within its limit.
 * @param f (const IpcField*)
 * @param frame (Str*)
 * @param to (void*)
 * @return (bool)
 */
static bool number(const IpcField* f, Str* frame, void* to) {
    u8 flag;
    u32 small;
    u64 large;
    switch (f->type) {
    case IPC_BOOL:
        if (!take(frame, &flag, 1) || flag > 1)
            return false;
        *(bool*)to = flag;
        return true;
    case IPC_U32:
        if (!take(frame, &small, 4) || small > f->max)
            return false;
        *(u32*)to = small;
        return true;
    default:
        if (!take(frame, &large, 8) || large > f->max)
            return false;
        *(u64*)to = large;
        return true;
    }
}

/**
 * Read one string or piece of memory within its limit.
 * @param f (const IpcField*)
 * @param frame (Str*)
 * @param handle (IpcHandle*)
 * @param to (void*)
 * @return (bool)
 */
static bool block(const IpcField* f, Str* frame, IpcHandle* handle, void* to) {
    if (f->type == IPC_SHARED) {
        IpcShared s = {.h = *handle};
        if (!take(frame, &s.size, 8) || s.size > f->max || !s.size != (s.h == IPC_NO_HANDLE))
            return false;
        *handle         = IPC_NO_HANDLE;
        *(IpcShared*)to = s;
        return true;
    }
    u32 n;
    if (!take(frame, &n, 4) || n > f->max || n > frame->n)
        return false;
    Str s  = str_n(frame->p, n);
    *frame = str_n(frame->p + n, frame->n - n);
    if (f->type == IPC_TEXT && !clean_text(s))
        return false;
    *(Str*)to = s;
    return true;
}

/**
 * Fill a message struct from its bytes; false when anything is missing, left over or beyond a
 * limit.
 * @param m (const IpcMessage*)
 * @param frame (Str)
 * @param handle (IpcHandle)
 * @param body (void*)
 * @return (bool)
 */
bool ipc_decode(const IpcMessage* m, Str frame, IpcHandle handle, void* body) {
    memset(body, 0, m->size);
    for (int i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        void* to          = (u8*)body + f->at;
        if (!(f->type <= IPC_U64 ? number(f, &frame, to) : block(f, &frame, &handle, to)))
            return false;
    }
    return !frame.n && handle == IPC_NO_HANDLE;
}

/**
 * Copy a message with its strings into one block, which outlives the next ipc_recv. A NUL is behind
 * each string.
 * @param in (const IpcIncoming*)
 * @return (IpcIncoming*)
 */
IpcIncoming* ipc_keep(const IpcIncoming* in) {
    const IpcMessage* m = in->type;
    const size_t body   = (sizeof(IpcIncoming) + 15) & ~(size_t)15;
    size_t text         = 0;
    for (u16 i = 0; i < m->nfields; i++)
        if (m->fields[i].type == IPC_TEXT || m->fields[i].type == IPC_BYTES)
            text += ((const Str*)(const void*)((const u8*)in->body + m->fields[i].at))->n + 1;
    u8* block         = xmalloc(body + m->size + text);
    IpcIncoming* copy = (void*)block;
    *copy             = *in;
    copy->body        = block + body;
    memcpy(block + body, in->body, m->size);
    char* to = (char*)block + body + m->size;
    for (u16 i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        if (f->type != IPC_TEXT && f->type != IPC_BYTES)
            continue;
        Str* s = (void*)(block + body + f->at);
        if (s->n)
            memcpy(to, s->p, s->n);
        s->p     = to;
        to[s->n] = 0;
        to += s->n + 1;
    }
    return copy;
}
