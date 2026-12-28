#include "internal.h"
#include "phonelink.h"

#define NUMBER(m, most) IPC_NUM(PhoneMsg, m, most)
#define TEXT(m, most) IPC_STR(PhoneMsg, m, most)
#define BLOB(m, most) IPC_BLOB(PhoneMsg, m, most)
#define CONN NUMBER(conn, UINT32_MAX)
#define ORDER(...) IPC_MESSAGE(PhoneMsg, IPC_BROKER, __VA_ARGS__)
#define NEWS(...) IPC_MESSAGE(PhoneMsg, IPC_CHILD, __VA_ARGS__)

static const IpcMessage messages[PHONE__N] = {
    [PHONE_BEGIN] = ORDER(TEXT(id, PHONE_ID_MOST), TEXT(name, PHONE_NAME), BLOB(key, PHONE_CERT),
                          BLOB(cert, PHONE_CERT)),
    [PHONE_HEAR]  = ORDER(NUMBER(n, UINT32_MAX), BLOB(data, PHONE_DATAGRAM)),
    [PHONE_OPEN]  = ORDER(CONN, NUMBER(on, 1), TEXT(id, PHONE_ID_MOST)),
    [PHONE_GO]    = ORDER(CONN),
    [PHONE_TRUST] = ORDER(CONN, NUMBER(on, 1)),
    [PHONE_IN]    = ORDER(CONN, BLOB(data, PHONE_BYTES)),
    [PHONE_ASK]   = ORDER(CONN, NUMBER(on, 1), NUMBER(time, 1ull << 40)),
    [PHONE_PROVE] = ORDER(CONN, NUMBER(n, STEP__N - 1), BLOB(data, PHONE_PROOF_N)),
    [PHONE_SEND]  = ORDER(CONN, TEXT(text, PHONE_URL)),
    [PHONE_CLOSE] = ORDER(CONN),
    [PHONE_FOUND] = NEWS(NUMBER(n, UINT32_MAX), NUMBER(port, UINT16_MAX), TEXT(id, PHONE_ID_MOST)),
    [PHONE_HELLO] = NEWS(CONN, TEXT(id, PHONE_ID_MOST)),
    [PHONE_UP]    = NEWS(CONN, NUMBER(on, 1), NUMBER(n, 1), TEXT(id, PHONE_ID_MOST),
                         TEXT(name, PHONE_NAME), BLOB(cert, PHONE_CERT), BLOB(open, PHONE_PUBLIC)),
    [PHONE_OUT]   = NEWS(CONN, BLOB(data, PHONE_BYTES)),
    [PHONE_ASKED] = NEWS(CONN, NUMBER(on, 1), NUMBER(time, 1ull << 40)),
    [PHONE_PROOF] = NEWS(CONN, NUMBER(n, STEP__N - 1), BLOB(data, PHONE_PROOF_N)),
    [PHONE_GOT]   = NEWS(CONN, NUMBER(n, GIFT__N - 1), TEXT(name, 60 * 4), TEXT(text, PHONE_TEXT),
                         TEXT(link, PHONE_URL), TEXT(code, PHONE_CODE), TEXT(host, PHONE_HOST),
                         TEXT(frame, PHONE_HOST)),
    [PHONE_OVER]  = NEWS(CONN),
};

const IpcProtocol phones_protocol = {"phones", messages, ARRAY_LEN(messages)};

/**
 * Send news to the browser; callback of the talker.
 * @param ud (void*) IpcChannel*
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void send_news(void* ud, const PhoneMsg* m) { ipc_send(ud, m->what, 0, m); }

/**
 * Do what the browser says until it is gone.
 * @param c (IpcChannel*)
 * @return (void)
 */
void phones_run(IpcChannel* c) {
    PhoneTalk* t = phone_talk_new(send_news, c);
    IpcIncoming in;
    while (ipc_recv(c, &in, -1) == IPC_GOT) {
        PhoneMsg m = *(const PhoneMsg*)in.body;
        m.what     = in.id;
        phone_talk_do(t, &m);
    }
    phone_talk_free(t);
}

struct PhoneBox {
    SbProcess* p;
    PhoneTalk* talk;
    void (*tell)(void* ud, const PhoneMsg* m);
    void* ud;
};

static bool g_apart;

/**
 * Have a process of its own for phones from now on.
 * @return (bool) false: there is no program for it
 */
bool phones_install(void) { return g_apart = sandbox_can_start(SB_PHONE); }

/**
 * Begin to speak with phones.
 * @param tell (void (*)(void* ud, const PhoneMsg* m)) called by phonebox_do and phonebox_look
 * @param ud (void*)
 * @return (PhoneBox*) NULL: its process does not start
 */
PhoneBox* phonebox_open(void (*tell)(void* ud, const PhoneMsg* m), void* ud) {
    PhoneBox* b  = xcalloc(1, sizeof *b);
    *b           = (PhoneBox){.tell = tell, .ud = ud};
    SbProcess* p = g_apart ? sandbox_start_ready(SB_PHONE) : NULL;
    if (g_apart && !p) {
        free(b);
        return NULL;
    }
    b->p = p;
    if (p)
        ipc_set_protocol(sandbox_channel(p), &phones_protocol);
    else
        b->talk = phone_talk_new(tell, ud);
    return b;
}

/**
 * Give an order.
 * @param b (PhoneBox*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
void phonebox_do(PhoneBox* b, const PhoneMsg* m) {
    if (b->talk)
        phone_talk_do(b->talk, m);
    else
        ipc_send(sandbox_channel(b->p), m->what, 0, m);
}

/**
 * Tell whether news could be true: the child has read them out of what strangers sent.
 * @param m (const PhoneMsg*)
 * @return (bool)
 */
static bool sound(const PhoneMsg* m) {
    if (m->what == PHONE_FOUND || m->what == PHONE_HELLO || m->what == PHONE_UP)
        return phone_id_ok(m->id);
    for (size_t i = 0; i < m->code.n; i++)
        if (!ch_alpha(m->code.p[i]) && !ch_digit(m->code.p[i]) && m->code.p[i] != '-')
            return false;
    return true;
}

/**
 * Pass on the news that have come.
 * @param b (PhoneBox*)
 * @return (bool) false: the process has ended, or says what cannot be. Close the box
 */
bool phonebox_look(PhoneBox* b) {
    IpcIncoming in;
    IpcResult r = IPC_NOTHING;
    while (b->p && (r = ipc_recv(sandbox_channel(b->p), &in, 0)) == IPC_GOT) {
        PhoneMsg m = *(const PhoneMsg*)in.body;
        m.what     = in.id;
        if (!sound(&m))
            return false;
        b->tell(b->ud, &m);
    }
    return r == IPC_NOTHING;
}

/**
 * Return what is readable when there may be news.
 * @param b (const PhoneBox*)
 * @return (IpcHandle) IPC_NO_HANDLE: news come with phonebox_do only
 */
IpcHandle phonebox_waits(const PhoneBox* b) {
    return b->p ? ipc_waits(sandbox_channel(b->p)) : IPC_NO_HANDLE;
}

/**
 * Tell whether orders wait here because the process is slow to take them.
 * @param b (const PhoneBox*)
 * @return (size_t) their bytes
 */
size_t phonebox_unsent(const PhoneBox* b) { return b->p ? ipc_unsent(sandbox_channel(b->p)) : 0; }

/**
 * End it all at once, without a word to the phones.
 * @param b (PhoneBox*) or NULL
 * @return (void)
 */
void phonebox_close(PhoneBox* b) {
    if (!b)
        return;
    if (b->p)
        sandbox_end(b->p);
    phone_talk_free(b->talk);
    free(b);
}
