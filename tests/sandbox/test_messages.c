#include "net.h"
#include "../../src/ipc/internal.h"
#include "../../src/sandbox/internal.h"
#include "../test.h"
#include "os.h"

enum { ROUNDS = 400, FRAMES = 4000 };

static const IpcProtocol* const protocols[] = {&sandbox_control_protocol, &decoder_protocol,
                                               &renderer_protocol, &netwire_protocol};
static u64 g_seed                           = 0x9E3779B97F4A7C15;

/**
 * Return the next number of a fixed sequence, so that a failure can be repeated.
 * @return (u64)
 */
static u64 next(void) {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    return g_seed ^= g_seed << 17;
}

/**
 * Append a string of a length up to the limit, mostly short, now and then the longest.
 * @param f (const IpcField*)
 * @param out (Buf*)
 * @return (void)
 */
static void random_string(const IpcField* f, Buf* out) {
    static const char* const bits[] = {"a", "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "/"};
    const u64 most                  = next() % 16 ? MIN(f->max, 40) : f->max;
    const u64 want                  = most ? next() % (most + 1) : 0;
    const size_t start              = out->n;
    while (out->n - start < want) {
        const Str bit = str_c(bits[next() % ARRAY_LEN(bits)]);
        if (f->type == IPC_TEXT && out->n - start + bit.n > want)
            break;
        if (f->type == IPC_TEXT)
            buf_puts(out, bit);
        else
            buf_putc(out, (char)next());
    }
}

/**
 * Fill a message with numbers and strings that its table allows.
 * @param m (const IpcMessage*)
 * @param body (u8*)
 * @param text (Buf*)
 * @return (void)
 */
static void fill(const IpcMessage* m, u8* body, Buf* text) {
    size_t starts[32], ends[32];
    memset(body, 0, m->size);
    text->n = 0;
    for (int i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        void* to          = body + f->at;
        const u64 any     = next() % 8 ? next() : f->max;
        const u64 number  = f->max == UINT64_MAX ? any : any % (f->max + 1);
        starts[i]         = text->n;
        if (f->type == IPC_BOOL)
            *(bool*)to = number & 1;
        else if (f->type == IPC_U32)
            *(u32*)to = (u32)number;
        else if (f->type == IPC_U64)
            *(u64*)to = number;
        else if (f->type == IPC_SHARED)
            *(IpcShared*)to = (IpcShared){.h = IPC_NO_HANDLE};
        else
            random_string(f, text);
        ends[i] = text->n;
    }
    for (int i = 0; i < m->nfields; i++)
        if (m->fields[i].type == IPC_TEXT || m->fields[i].type == IPC_BYTES)
            *(Str*)(body + m->fields[i].at) = str_n(text->p + starts[i], ends[i] - starts[i]);
}

/**
 * Tell whether two structs of a message say the same.
 * @param m (const IpcMessage*)
 * @param a (const u8*)
 * @param b (const u8*)
 * @return (bool)
 */
static bool alike(const IpcMessage* m, const u8* a, const u8* b) {
    static const size_t sizes[] = {[IPC_BOOL] = 1, [IPC_U32] = 4, [IPC_U64] = 8};
    for (int i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        const void *p = a + f->at, *q = b + f->at;
        if (f->type == IPC_TEXT || f->type == IPC_BYTES ? !str_eq(*(const Str*)p, *(const Str*)q)
            : f->type == IPC_SHARED ? ((const IpcShared*)p)->h != ((const IpcShared*)q)->h
                                    : memcmp(p, q, sizes[f->type]) != 0)
            return false;
    }
    return true;
}

/**
 * Tell whether every field of a struct is within its limit and every string within the frame.
 * @param m (const IpcMessage*)
 * @param body (const u8*)
 * @param frame (Str)
 * @return (bool)
 */
static bool within(const IpcMessage* m, const u8* body, Str frame) {
    for (int i = 0; i < m->nfields; i++) {
        const IpcField* f = &m->fields[i];
        const void* at    = body + f->at;
        const Str* s      = at;
        if ((f->type == IPC_BOOL && *(const u8*)at > 1) ||
            (f->type == IPC_U32 && *(const u32*)at > f->max) ||
            (f->type == IPC_U64 && *(const u64*)at > f->max))
            return false;
        if (f->type != IPC_TEXT && f->type != IPC_BYTES)
            continue;
        if (s->n > f->max || s->p < frame.p || s->p + s->n > frame.p + frame.n ||
            (f->type == IPC_TEXT && memchr(s->p, 0, s->n)))
            return false;
    }
    return true;
}

/**
 * Send random contents of a message through its bytes, then damage those in every way.
 * @param m (const IpcMessage*)
 * @return (void)
 */
static void test_message(const IpcMessage* m) {
    _Alignas(16) u8 sent[IPC_BODY_MAX], got[IPC_BODY_MAX];
    Buf text = {0}, bytes = {0};
    bool same = true, strict = true, bounded = true;
    for (int i = 0; i < ROUNDS; i++) {
        fill(m, sent, &text);
        bytes.n = 0;
        ipc_encode(m, sent, &bytes);
        same &= ipc_decode(m, buf_str(&bytes), IPC_NO_HANDLE, got) && alike(m, sent, got);
        const size_t cut = bytes.n ? next() % bytes.n : 0;

        char* less = xmalloc(cut + 1);
        memcpy(less, bytes.p, cut);
        strict &= !bytes.n || !ipc_decode(m, str_n(less, cut), IPC_NO_HANDLE, got);
        free(less);
        strict &= !ipc_decode(m, buf_str(&bytes), 5, got);
        for (int k = 0; k < 8 && bytes.n; k++) {
            const size_t at = next() % 3 ? next() % MIN(bytes.n, (size_t)64) : next() % bytes.n;
            bytes.p[at]     = (char)(next() % 4 ? next() : 0xFF);
            bounded &= !ipc_decode(m, buf_str(&bytes), IPC_NO_HANDLE, got) ||
                       within(m, got, buf_str(&bytes));
        }
        buf_putc(&bytes, 0);
    }
    CHECK(same);
    CHECK(strict);
    CHECK(bounded);
    buf_free(&text);
    buf_free(&bytes);
}

/**
 * Make a channel between a broker and a child that keeps to a protocol of its own.
 * @param honest (const IpcProtocol*)
 * @param liar (const IpcProtocol*)
 * @param broker (IpcChannel**)
 * @param child (IpcChannel**)
 * @return (void)
 */
static void connect_pair(const IpcProtocol* honest, const IpcProtocol* liar, IpcChannel** broker,
                         IpcChannel** child) {
    IpcHandle ends[2];
    CHECK(ipc_pair(ends));
    *broker = ipc_open(ends[0], IPC_BROKER, honest);
    *child  = ipc_open(ends[1], IPC_CHILD, liar);
}

typedef struct Word {
    u32 number;
    Str text;
    IpcShared memory;
} Word;

enum { WORD_CHILD, WORD_BROKER, WORD_MORE };

static const IpcMessage words[] = {
    IPC_MESSAGE(Word, IPC_CHILD, IPC_NUM(Word, number, 10), IPC_STR(Word, text, 8)),
    IPC_MESSAGE(Word, IPC_BROKER, IPC_NUM(Word, number, 10), IPC_MEMORY(Word, memory, 4096)),
};
static const IpcMessage loads[] = {
    IPC_MESSAGE(Word, IPC_BROKER, IPC_BLOB(Word, text, 200 << 10)),
};
static const IpcProtocol heavy  = {"loads", loads, ARRAY_LEN(loads)};
static const IpcProtocol honest = {"words", words, ARRAY_LEN(words)};

static const IpcMessage lies[] = {
    IPC_MESSAGE(Word, IPC_CHILD, IPC_NUM(Word, number, UINT32_MAX), IPC_BLOB(Word, text, 64 << 20)),
    IPC_MESSAGE(Word, IPC_CHILD, IPC_NUM(Word, number, UINT32_MAX),
                IPC_MEMORY(Word, memory, UINT64_MAX)),
    IPC_MESSAGE(Word, IPC_CHILD, IPC_NUM(Word, number, UINT32_MAX)),
};
static const IpcProtocol liar = {"lies", lies, ARRAY_LEN(lies)};

/**
 * Send one message as a liar and return what the broker makes of it.
 * @param id (u32)
 * @param w (const Word*)
 * @return (IpcResult)
 */
static IpcResult lie(u32 id, const Word* w) {
    IpcChannel *broker, *child;
    IpcIncoming in;
    connect_pair(&honest, &liar, &broker, &child);
    ipc_send(child, id, 0, w);
    ipc_flush(child, 200);
    IpcResult r = ipc_recv(broker, &in, 200);
    if (r == IPC_BROKEN) {
        CHECK(*ipc_why(broker));
        ipc_send(child, WORD_CHILD, 0, &(Word){.number = 1, .text = S("ok")});
        CHECK(ipc_recv(broker, &in, 0) == IPC_BROKEN);
        CHECK(!ipc_send(broker, WORD_BROKER, 0, &(Word){.memory.h = IPC_NO_HANDLE}));
    }
    ipc_free(child);
    ipc_free(broker);
    return r;
}

/**
 * Send what the table forbids.
 * @return (void)
 */
static void test_lies(void) {
    CHECK(lie(WORD_CHILD, &(Word){.number = 10, .text = S("12345678")}) == IPC_GOT);
    CHECK(lie(WORD_CHILD, &(Word){.number = 11, .text = S("")}) == IPC_BROKEN);
    CHECK(lie(WORD_CHILD, &(Word){.number = 1, .text = S("123456789")}) == IPC_BROKEN);
    CHECK(lie(WORD_CHILD, &(Word){.text = S("a\0b")}) == IPC_BROKEN);
    CHECK(lie(WORD_CHILD, &(Word){.text = S("\xC0\xAF")}) == IPC_BROKEN);
    CHECK(lie(WORD_CHILD, &(Word){.text = S("\xED\xA0\x80")}) == IPC_BROKEN);
    CHECK(lie(WORD_BROKER, &(Word){.number = 1, .memory.h = IPC_NO_HANDLE}) == IPC_BROKEN);
    CHECK(lie(WORD_MORE, &(Word){.number = 1}) == IPC_BROKEN);
}

/**
 * Give the broker a handle, send more than is allowed at once, and do not read.
 * @return (void)
 */
static void test_quotas(void) {
    IpcChannel *broker, *child;
    IpcIncoming in;
    IpcShm s;
    IpcResult r = IPC_GOT;
    int n       = 0;
    CHECK(ipc_shm_new(&s, 4096, true));
    CHECK(lie(WORD_BROKER, &(Word){.memory = ipc_shm_share(&s)}) == IPC_BROKEN);
    ipc_shm_free(&s);

    const f64 start = now_ms();
    connect_pair(&honest, &liar, &broker, &child);
    while (r == IPC_GOT && n < 10 * IPC_BURST) {
        for (int i = 0; i < 100; i++)
            ipc_send(child, WORD_CHILD, 0, &(Word){.number = 1});
        while ((r = ipc_recv(broker, &in, 0)) == IPC_GOT)
            n++;
        r = r == IPC_NOTHING ? IPC_GOT : r;
    }
    CHECK(r == IPC_BROKEN);
    CHECK(n >= IPC_BURST && n <= IPC_BURST + (now_ms() - start) * IPC_RATE / 1000 + 1);
    ipc_free(child);
    ipc_free(broker);

    connect_pair(&heavy, &liar, &broker, &child);
    char* much  = xcalloc(1, 200 << 10);
    bool taken  = true;
    size_t sent = 0;

    const Word load = {.text = str_n(much, 200 << 10)};

    for (; taken && sent < 4 * IPC_QUEUE_MAX; sent += 200 << 10)
        taken = ipc_send(broker, 0, 0, &load);
    CHECK(!taken && *ipc_why(broker));
    free(much);
    ipc_free(child);
    ipc_free(broker);
}

/**
 * Write random frames, whole and cut off, whose heads look right just often enough.
 * @return (void)
 */
static void test_noise(void) {
    bool fine = true;
    for (int i = 0; i < FRAMES; i++) {
        const IpcProtocol* proto = protocols[next() % ARRAY_LEN(protocols)];
        IpcHandle ends[2];
        IpcIncoming in;
        Buf bytes = {0}, text = {0};
        _Alignas(16) u8 body[IPC_BODY_MAX];
        const u32 id        = (u32)(next() % proto->nmessages);
        const IpcMessage* m = &proto->messages[id];
        fill(m, body, &text);
        buf_put(&bytes, &(struct {
            u32 n[4];
            u64 name;
        }){{0, id}, 0},
                24);
        ipc_encode(m, body, &bytes);
        const u32 n = (u32)(bytes.n - 24);
        memcpy(bytes.p, &n, 4);
        for (u64 k = next() % 4; k; k--)
            bytes.p[next() % MIN(bytes.n, (size_t)40)] = (char)next();
        size_t part = next() % 4 ? bytes.n : next() % bytes.n;
        CHECK(ipc_pair(ends));
        IpcChannel* broker    = ipc_open(ends[0], IPC_BROKER, proto);
        const IpcHandle child = ipc_sys_open(ends[1]);
        ipc_sys_write(child, bytes.p, &part, IPC_NO_HANDLE);
        IpcResult r = IPC_GOT;
        for (int k = 0; k < 3 && r == IPC_GOT; k++)
            if ((r = ipc_recv(broker, &in, 0)) == IPC_GOT)
                fine &= in.id < proto->nmessages && (in.type->from & IPC_CHILD);
        ipc_sys_shut(child);
        r = ipc_recv(broker, &in, 0);
        fine &= r != IPC_GOT;
        ipc_free(broker);
        buf_free(&bytes);
        buf_free(&text);
    }
    CHECK(fine);
}

/**
 * Send memory to a child of this process's own and read it back within its bounds.
 * @return (void)
 */
static void test_memory(void) {
    IpcChannel *broker, *child;
    IpcIncoming in;
    IpcShm ours, theirs;
    char back[8] = "";
    CHECK(!ipc_shm_new(&ours, 0, true));
    CHECK(ipc_shm_new(&ours, 4096, true));
    connect_pair(&honest, &honest, &broker, &child);
    CHECK(ipc_send(broker, WORD_BROKER, 7, &(Word){.memory = ipc_shm_share(&ours)}));
    CHECK(ipc_recv(child, &in, 1000) == IPC_GOT && in.serial == 7);
    CHECK(ipc_shm_open(&theirs, &((const Word*)in.body)->memory, true) && theirs.n == 4096);
    CHECK(ipc_shm_write(&theirs, 4090, "secret", 6));
    CHECK(ipc_shm_read(&ours, 4090, back, 6) && !memcmp(back, "secret", 6));
    CHECK(!ipc_shm_read(&ours, 4090, back, 7));
    CHECK(!ipc_shm_read(&ours, UINT64_MAX, back, 2));
    CHECK(!ipc_shm_write(&theirs, 4097, back, 0));
    ipc_shm_free(&theirs);
    ipc_shm_free(&ours);
    ipc_free(child);
    CHECK(ipc_recv(broker, &in, 1000) == IPC_CLOSED);
    ipc_free(broker);
}

/**
 * A socket that is passed on works at the other end, also many times over, and what is told of its
 * arrival is no message; a child that tells of one it never got is cut off.
 * @return (void)
 */
static void test_sockets(void) {
    IpcChannel *broker, *child;
    IpcIncoming in;
    char b[4];
    connect_pair(&honest, &honest, &broker, &child);
    for (u32 i = 0; i < 1000; i++) {
        IpcHandle ends[2];
        CHECK(ipc_pair(ends));
        CHECK(ipc_send(broker, WORD_BROKER, i, &(Word){.memory = {.h = ends[1], .size = 1}}));
        os_sock_close((int)ends[1]);
        CHECK(ipc_recv(child, &in, 1000) == IPC_GOT && in.serial == i);
        const IpcHandle got = ipc_claim(child);
        CHECK(ipc_recv(broker, &in, 0) == IPC_NOTHING);
        CHECK(os_send((int)ends[0], "abc", 3) == 3 && os_recv((int)got, b, sizeof b) == 3);
        os_sock_close((int)got);
        CHECK(os_recv((int)ends[0], b, sizeof b) == 0);
        os_sock_close((int)ends[0]);
    }
    const u32 never[] = {0, UINT32_MAX, 0, 0, 0, 0};
    CHECK(os_send((int)ipc_waits(child), (const char*)never, sizeof never) == sizeof never);
    CHECK(ipc_recv(broker, &in, 1000) == IPC_BROKEN);
    ipc_free(child);
    ipc_free(broker);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    for (size_t p = 0; p < ARRAY_LEN(protocols); p++)
        for (u32 i = 0; i < protocols[p]->nmessages; i++)
            test_message(&protocols[p]->messages[i]);
    test_lies();
    test_quotas();
    test_noise();
    test_memory();
#ifndef _WIN32
    test_sockets();
#endif
    TEST_DONE();
}
