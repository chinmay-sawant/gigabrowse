#include "event.h"
#include "link.h"
#include "sw.h"
#include "os.h"
#include "pack.h"

enum { PORTS_MAX = 100, WIRES_MAX = 20000, MOVES_MAX = 4096 };

typedef struct Wire {
    u64 id;
    Link* l;
    int end;
} Wire;

static WebWires g_out;
static WebInbox* g_in;
static VEC(Wire) g_wires;

/**
 * Tell whether objects of an interface can go to another process: what they are written as is
 * checked when it is read.
 * @param id (u32) WebIfaceId
 * @return (bool)
 */
bool web_msg_leaves(u32 id) {
    switch (id) {
    case WI_Blob:
    case WI_File:
    case WI_ImageData:
    case WI_DOMException:
    case WI_DOMPoint:
    case WI_DOMPointReadOnly:
    case WI_DOMRect:
    case WI_DOMRectReadOnly:
    case WI_DOMMatrix:
    case WI_DOMMatrixReadOnly:
    case WI_DOMQuad:
        return true;
    default:
        return false;
    }
}

/**
 * Say how messages leave this process.
 * @param w (const WebWires*)
 * @param net (Net*) whose loop is woken when one waits
 * @return (void)
 */
void web_wires_use(const WebWires* w, Net* net) {
    g_out = *w;
    if (!g_in)
        g_in = web_inbox_new(net);
}

/**
 * Send what the ports have got from threads and scripts of this process.
 * @return (void)
 */
void web_wires_turn(void) {
    if (g_in)
        web_inbox_drain(g_in, NULL);
}

/**
 * Make one side of a link a wire.
 * @param id (u64)
 * @param l (Link*) whose reference it takes over
 * @param end (int)
 * @return (void)
 */
static void lay(u64 id, Link* l, int end) {
    vec_push(&g_wires, ((Wire){id, l, end}));
    pthread_mutex_lock(&l->mu);
    l->side[end].in   = web_inbox_ref(g_in);
    l->side[end].wire = true;
    if (l->side[end].q.n || l->side[1 - end].closed)
        web_link_ring(l, end);
    pthread_mutex_unlock(&l->mu);
}

/**
 * Take a wire away.
 * @param i (size_t)
 * @return (void)
 */
static void cut(size_t i) {
    const Wire x = g_wires.p[i];
    vec_remove(&g_wires, i);
    pthread_mutex_lock(&x.l->mu);
    WebInbox* in          = x.l->side[x.end].in;
    x.l->side[x.end].in   = NULL;
    x.l->side[x.end].wire = false;
    pthread_mutex_unlock(&x.l->mu);
    web_inbox_unref(in);
    web_link_unref(x.l);
}

/**
 * Find a wire by its number.
 * @param id (u64)
 * @return (size_t) SIZE_MAX: there is none
 */
static size_t wire_of(u64 id) {
    for (size_t i = 0; i < g_wires.n; i++)
        if (g_wires.p[i].id == id)
            return i;
    return SIZE_MAX;
}

/**
 * Read the head of a message: the numbers of its ports, and their places among what was
 * transferred.
 * @param bytes (Str*) loses it
 * @param ids (u64*) PORTS_MAX of them
 * @param at (u32*) likewise
 * @param nmove (u32*)
 * @return (size_t) how many ports, SIZE_MAX: it is no message
 */
static size_t head_read(Str* bytes, u64* ids, u32* at, u32* nmove) {
    Pack p      = {.in = *bytes};
    const u32 n = pack_u32(&p, 0, PORTS_MAX);
    *nmove      = pack_u32(&p, 0, MOVES_MAX);
    for (u32 i = 0; i < n && !p.bad; i++) {
        pack_raw(&p, &ids[i], sizeof ids[i]);
        at[i] = pack_u32(&p, 0, MOVES_MAX);
        p.bad |= at[i] >= *nmove || (i && at[i] <= at[i - 1]);
        for (u32 k = 0; k < i; k++)
            p.bad |= ids[k] == ids[i];
    }
    *bytes = p.in;
    return p.bad ? SIZE_MAX : n;
}

/**
 * Read the numbers of the ports that go along with a message.
 * @param bytes (Str)
 * @param out (u64*)
 * @param max (size_t)
 * @return (size_t) SIZE_MAX: it is no message, or has more
 */
size_t web_wires_in(Str bytes, u64* out, size_t max) {
    u64 ids[PORTS_MAX];
    u32 at[PORTS_MAX], nmove;
    const size_t n = head_read(&bytes, ids, at, &nmove);
    if (n > max)
        return SIZE_MAX;
    memcpy(out, ids, n * sizeof *ids);
    return n;
}

/**
 * Write a message for another process; its ports become wires.
 * @param m (WebMsg*) loses its ports
 * @param out (Buf*)
 * @return (bool) false: it has something in it that cannot leave this process
 */
static bool pack(WebMsg* m, Buf* out) {
    Buf body = {0};
    if (m->moved.n || m->cluster || m->ports.n > PORTS_MAX || m->nmove > MOVES_MAX ||
        g_wires.n + m->ports.n > WIRES_MAX || !js_clone_pack(m->c, &body)) {
        buf_free(&body);
        return false;
    }
    Pack p = {.out = out};
    pack_u32(&p, (u32)m->ports.n, PORTS_MAX);
    pack_u32(&p, m->nmove, MOVES_MAX);
    for (size_t i = 0; i < m->ports.n; i++) {
        Note* n = m->ports.p[i];
        u64 id;
        os_random(&id, sizeof id);
        pack_raw(&p, &id, sizeof id);
        pack_u32(&p, m->at.p[i], MOVES_MAX);
        lay(id, n->l, n->end);
        free(n);
    }
    m->ports.n = 0;
    buf_puts(out, buf_str(&body));
    buf_free(&body);
    return true;
}

/**
 * Tell whether an object may be in a message that came from elsewhere, for js_clone_unpack.
 * @param ud (void*) u32: how many things were transferred with it
 * @param s (Str) as worker.c writes it
 * @return (bool)
 */
static bool may_be(void* ud, Str s) {
    u32 n    = 0;
    size_t i = 1;
    for (; i < s.n && s.p[i] >= '0' && s.p[i] <= '9' && n < 100000; i++)
        n = n * 10 + (u32)(s.p[i] - '0');
    if (i < 2)
        return false;
    if (s.p[0] == 't')
        return i == s.n && n < *(const u32*)ud;
    return s.p[0] == 'o' && i < s.n && s.p[i] == ' ' && web_msg_leaves(n);
}

/**
 * Read a message of another process.
 * @param bytes (Str)
 * @return (WebMsg*) one that nobody can read when the bytes are none
 */
static WebMsg* unpack(Str bytes) {
    u64 ids[PORTS_MAX];
    u32 at[PORTS_MAX];
    WebMsg* m      = xcalloc(1, sizeof *m);
    const size_t n = head_read(&bytes, ids, at, &m->nmove);
    m->c           = n > PORTS_MAX ? NULL : js_clone_unpack(bytes, may_be, &m->nmove);
    if (!m->c || g_wires.n + n > WIRES_MAX) {
        m->nmove = 0;
        web_msg_lose(m);
        return m;
    }
    for (size_t i = 0; i < n; i++) {
        if (wire_of(ids[i]) != SIZE_MAX) {
            web_msg_lose(m);
            break;
        }
        Link* l = xcalloc(1, sizeof *l);
        pthread_mutex_init(&l->mu, NULL);
        l->refs = 1;
        vec_push(&m->ports, web_note(l, 1));
        vec_push(&m->at, at[i]);
        lay(ids[i], l, 0);
    }
    return m;
}

/**
 * Inbox message: send on what one side of a link has got that is a wire.
 * @param w (Web*) none
 * @param p (void*) Note
 * @return (void)
 */
void web_wire_run(Web* w, void* p) {
    Note* n = p;
    Link* l = n->l;
    UNUSED(w);
    for (;;) {
        size_t i = 0;
        while (i < g_wires.n && (g_wires.p[i].l != l || g_wires.p[i].end != n->end))
            i++;
        if (i == g_wires.n)
            break;
        const u64 id = g_wires.p[i].id;
        LinkSide* s  = &l->side[n->end];
        pthread_mutex_lock(&l->mu);
        const bool over = !s->q.n && l->side[1 - n->end].closed;
        WebMsg* m       = s->q.n ? s->q.p[0] : NULL;
        if (m)
            vec_remove(&s->q, 0);
        pthread_mutex_unlock(&l->mu);
        if (over) {
            g_out.port(g_out.ud, id, S(""), true);
            cut(i);
        }
        if (!m)
            break;
        Buf b = {0};
        pack(m, &b);
        g_out.port(g_out.ud, id, buf_str(&b), false);
        buf_free(&b);
        web_msg_free(m);
    }
    web_note_drop(n);
}

/**
 * Take in what another process says about a port.
 * @param id (u64)
 * @param bytes (Str) a message
 * @param over (bool) instead: it was closed, or its process is gone
 * @return (void)
 */
void web_port_got(u64 id, Str bytes, bool over) {
    const size_t i = wire_of(id);
    if (i == SIZE_MAX)
        return;
    const Wire x = g_wires.p[i];
    if (over) {
        atomic_fetch_add(&x.l->refs, 1);
        cut(i);
        web_link_close(x.l, x.end);
        web_link_unref(x.l);
        return;
    }
    WebMsg* m   = unpack(bytes);
    LinkSide* s = &x.l->side[1 - x.end];
    pthread_mutex_lock(&x.l->mu);
    const bool gone = s->closed;
    if (!gone) {
        vec_push(&s->q, m);
        web_link_ring(x.l, 1 - x.end);
    }
    pthread_mutex_unlock(&x.l->mu);
    if (gone)
        web_msg_free(m);
}

/**
 * postMessage of a window that is in another process; self is its Page.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue post(WCall* w) {
    Web* from        = web_caller(w);
    const WVal* opt  = &w->a[1];
    const bool old   = w->overload == 0;
    const Str target = old ? w->a[1].s : opt->dict[WD_WindowPostMessageOptions_targetOrigin].s;
    const WSeq* move = !old          ? &opt->dict[WD_WindowPostMessageOptions_transfer].seq
                       : w->a[2].has ? &w->a[2].seq
                                     : NULL;
    Buf want = {0}, origin = {0}, bytes = {0};
    if (!web_target_origin(w, from, target, &want))
        return JS_EXCEPTION;
    WebMsg* m = web_msg_write_away(w, w->a[0].v, move);
    if (m) {
        pack(m, &bytes);
        web_msg_free(m);
        web_origin(from, &origin);
        g_out.post(g_out.ud, w->self, from->page, buf_str(&origin), buf_str(&want),
                   buf_str(&bytes));
    }
    buf_free(&bytes);
    buf_free(&origin);
    buf_free(&want);
    return m ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Call postMessage() of a window in another process as script of `from` would.
 * @param from (Web*)
 * @param to (Page*) that stands for it here, NULL: it is gone
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue web_post_away(Web* from, Page* to, int argc, const JSValue* argv) {
    const WebIface* f = &web_ifaces[WI_Window];
    if (!to || !g_out.post)
        return JS_UNDEFINED;
    for (int i = 0; i < f->nmembers; i++)
        if (f->members[i].kind == WM_OP && !strcmp(f->members[i].name, "postMessage")) {
            const WebMember* m = &f->members[i];
            WCall w            = {.cx       = from->cx,
                                  .w        = from,
                                  .self     = to,
                                  .this_val = web_window(from),
                                  .m        = m,
                                  .iface    = f};
            JSValue r          = web_invoke(&w, m->sigs, m->nsigs, post, argc, argv);
            arena_free(&w.ar);
            return r;
        }
    return JS_UNDEFINED;
}

/**
 * Take in a message that a window of another process has sent to one of ours.
 * @param to (Web*)
 * @param m (const WebPosted*)
 * @return (void)
 */
void web_posted(Web* to, const WebPosted* m) {
    if (!to || to->dead)
        return;
    web_enter(to);
    WebMsg* x     = unpack(m->bytes);
    JSValue ports = 0, data = web_msg_read(to, x, &ports);
    web_msg_free(x);
    if (js_is_exception(data)) {
        js_take_exception(to->cx);
        data  = JS_NULL;
        ports = JS_UNDEFINED;
    }
    const JSValue items[6] = {data,
                              ports,
                              web_str(to, m->origin),
                              m->from ? web_window_for(to, m->from) : JS_NULL,
                              m->want.n ? web_str(to, m->want) : JS_NULL,
                              js_number(0)};
    web_window_message(to, items);
    web_leave(to);
}
