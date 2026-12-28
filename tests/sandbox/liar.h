#ifndef LIAR_H
#define LIAR_H
#include "children.h"
#include <unistd.h>

static const IpcProtocol* liar_protocol;
static Str (*liar_block)(const char* name, u32 n);
static Str (*liar_text)(const char* name);
static u64 liar_seed = 1;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static inline u32 liar_rnd(u32 n) {
    liar_seed ^= liar_seed << 13;
    liar_seed ^= liar_seed >> 7;
    liar_seed ^= liar_seed << 17;
    return n ? (u32)(liar_seed >> 16) % n : 0;
}

/**
 * Fill a struct of a message with random numbers and strings, most of them within their limits.
 * @param m (const IpcMessage*)
 * @param body (u8*)
 * @param junk (Str)
 * @return (void)
 */
static inline void lie(const IpcMessage* m, u8* body, Str junk) {
    const u32 n = liar_rnd(6);
    memset(body, 0, m->size);
    for (u16 i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        const u64 v       = liar_rnd(4) ? liar_rnd(9) : (u64)liar_rnd(0xffffffffu) << liar_rnd(33);
        if (f->type == IPC_BOOL)
            body[f->at] = v & 1;
        else if (f->type == IPC_U32)
            *(u32*)(void*)(body + f->at) = (u32)MIN(v, f->max);
        else if (f->type == IPC_U64)
            *(u64*)(void*)(body + f->at) = MIN(v, f->max);
        else if (f->type == IPC_BYTES)
            *(Str*)(void*)(body + f->at) =
                liar_rnd(12) ? liar_block ? liar_block(f->name, n) : str_n("0123456789", n)
                             : str_n(junk.p, liar_rnd((u32)MIN(f->max, junk.n)));
        else if (f->type == IPC_TEXT)
            *(Str*)(void*)(body + f->at) = liar_text ? liar_text(f->name) : S("video/mp4");
        else
            *(IpcShared*)(void*)(body + f->at) = (IpcShared){.h = IPC_NO_HANDLE};
        if (liar_rnd(8) && !strcmp(f->name, "ok"))
            body[f->at] = true;
        if (liar_rnd(8) && !strcmp(f->name, "in_room"))
            body[f->at] = false;
        if (liar_rnd(8) && i && !strcmp(f->name, "data") && !strcmp(f[-1].name, "n"))
            *(u64*)(void*)(body + f[-1].at) = ((const Str*)(const void*)(body + f->at))->n;
    }
}

/**
 * Choose a message that a child may send: most of the time the one that says most.
 * @return (u32)
 */
static inline u32 liar_choice(void) {
    u32 id = 0;
    for (u32 i = 0; i < liar_protocol->nmessages && liar_rnd(4); i++)
        if ((liar_protocol->messages[i].from & IPC_CHILD) &&
            (!(liar_protocol->messages[id].from & IPC_CHILD) ||
             liar_protocol->messages[i].nfields > liar_protocol->messages[id].nfields))
            id = i;
    while (!(liar_protocol->messages[id].from & IPC_CHILD))
        id = liar_rnd(liar_protocol->nmessages);
    return id;
}

/**
 * Answer everything with a message that means nothing.
 * @param c (IpcChannel*)
 * @return (void)
 */
static inline void lying_child(IpcChannel* c) {
    static _Alignas(16) u8 body[IPC_BODY_MAX];
    IpcIncoming in;
    u32 serial = 0;
    Buf junk   = {0};
    arc4random_buf(&liar_seed, sizeof liar_seed);
    for (int i = 0; i < 1 << 16; i++)
        buf_putc(&junk, (char)(liar_rnd(3) ? liar_rnd(3) : liar_rnd(256)));
    for (IpcResult r; (r = ipc_recv(c, &in, 20)) == IPC_GOT || r == IPC_NOTHING;) {
        if (r == IPC_GOT)
            serial = in.serial;
        const u32 id = liar_choice();
        lie(&liar_protocol->messages[id], body, buf_str(&junk));
        if (!ipc_send(c, id, liar_rnd(9) ? serial : liar_rnd(9), body))
            break;
    }
    buf_free(&junk);
}

/**
 * Tell whether this program was started to lie.
 * @param self (const char*)
 * @return (bool)
 */
static inline bool is_liar(const char* self) {
    const char* mark = strstr(self, ".child");
    return mark && !strncmp(mark, ".child-lies", 11);
}

/**
 * Start liars from now on; after use_own_copy.
 * @param test (const char*)
 * @return (bool)
 */
static inline bool use_liars(const char* test) {
    char child[1100], liar[1100], pages[1110], net[1110];
    snprintf(child, sizeof child, "%s.child", test);
    snprintf(liar, sizeof liar, "%s.child-lies", test);
    snprintf(pages, sizeof pages, "%s-jit", liar);
    snprintf(net, sizeof net, "%s-net", liar);
    unlink(liar);
    unlink(pages);
    unlink(net);
    const bool ok = !link(child, liar) && !link(child, pages) && !link(child, net);
    sandbox_cool();
    sandbox_set_program(liar);
    return ok;
}
#endif
