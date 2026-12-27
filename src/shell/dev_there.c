#include "dev_far.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { SESSIONS_MAX = 4096, TEXTS_MAX = 100000, PUMP_MS = 250 };

typedef struct There {
    int serial;
    DevClient* c;
} There;

static VEC(There) g_there;
static VEC(Tab*) g_tabs;

typedef struct Echo {
    const Page* p;
    int n;
} Echo;

static VEC(Echo) g_echoes;
static const Str* g_files;

/**
 * Write or read a list of texts.
 * @param p (Pack*)
 * @param l (char***) of a VEC(char*)
 * @param n (size_t*)
 * @param cap (size_t*)
 * @return (void)
 */
static void texts(Pack* p, char*** l, size_t* n, size_t* cap) {
    VEC(char*) v    = {.p = *l, .n = *n, .cap = *cap};
    const u32 count = pack_u32(p, (u32)v.n, TEXTS_MAX);
    for (u32 i = 0; i < count && !p->bad; i++) {
        Str s = p->out ? str_c(v.p[i]) : S("");
        pack_bytes(p, &s);
        if (!p->out && !p->bad)
            vec_push(&v, str_dupz(s));
    }
    *l   = v.p;
    *n   = v.n;
    *cap = v.cap;
}

/**
 * Write or read the scripts that a session has for new documents.
 * @param p (Pack*)
 * @param s (DevSession*)
 * @return (void)
 */
static void boots(Pack* p, DevSession* s) {
    const u32 count = pack_u32(p, (u32)s->boots.n, TEXTS_MAX);
    for (u32 i = 0; i < count && !p->bad; i++) {
        const DevBoot b = p->out ? s->boots.p[i] : (DevBoot){0};
        u32 id          = pack_u32(p, (u32)b.id, INT32_MAX);
        Str source = str_c(b.source), world = str_c(b.world);
        pack_bytes(p, &source);
        pack_bytes(p, &world);
        if (!p->out && !p->bad)
            dev_boot_add(s, (int)id, source, world);
    }
}

/**
 * Write or read the sessions about a tab.
 * @param p (Pack*)
 * @param s (DevState*)
 * @return (void)
 */
void dev_pack_state(Pack* p, DevState* s) {
    PACK_NUM(p, s->tab, INT32_MAX);
    PACK_NUM(p, s->first, INT32_MAX);
    PACK_NUM(p, s->place, UINT32_MAX);
    pack_raw(p, &s->loader, sizeof s->loader);
    PACK_NUM(p, s->n, SESSIONS_MAX);
    if (!p->out) {
        s->n = p->bad ? 0 : s->n;
        s->p = arena_array(p->mem, DevPart, s->n + 1);
        memset(s->p, 0, sizeof *s->p * (s->n + 1));
    }
    for (u32 i = 0; i < s->n && !p->bad; i++) {
        DevPart* x = &s->p[i];
        if (!p->out) {
            x->of  = arena_new(p->mem, DevSession);
            *x->of = (DevSession){0};
        }
        PACK_NUM(p, x->serial, INT32_MAX);
        PACK_NUM(p, x->on, UINT32_MAX);
        PACK_FLAG(p, x->ours);
        boots(p, x->of);
        texts(p, &x->of->bindings.p, &x->of->bindings.n, &x->of->bindings.cap);
        texts(p, &x->of->sticky.p, &x->of->sticky.n, &x->of->sticky.cap);
    }
}

/**
 * Write or read what is pointed out.
 * @param p (Pack*)
 * @param l (DevLit*)
 * @return (void)
 */
void dev_pack_lit(Pack* p, DevLit* l) {
    Rect* const all[] = {&l->at.content, &l->at.padding, &l->at.border, &l->at.margin};
    PACK_NUM(p, l->node, INT32_MAX);
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        all[i]->x = pack_f32(p, all[i]->x);
        all[i]->y = pack_f32(p, all[i]->y);
        all[i]->w = pack_f32(p, all[i]->w);
        all[i]->h = pack_f32(p, all[i]->h);
    }
    pack_text(p, &l->label);
    PACK_NUM(p, l->nmarks, MARKS_MAX);
    if (!p->out) {
        l->nmarks = p->bad ? 0 : l->nmarks;
        l->marks  = arena_array(p->mem, DevMark, l->nmarks + 1);
        memset(l->marks, 0, sizeof *l->marks * (l->nmarks + 1));
    }
    for (u32 i = 0; i < l->nmarks && !p->bad; i++) {
        DevMark* m = &l->marks[i];
        PACK_NUM(p, m->kind, MARK_STOP);
        PACK_NUM(p, m->n, INT32_MAX);
        m->r.x = pack_f32(p, m->r.x);
        m->r.y = pack_f32(p, m->r.y);
        m->r.w = pack_f32(p, m->r.w);
        m->r.h = pack_f32(p, m->r.h);
    }
}

/**
 * Write or read a message of a session.
 * @param p (Pack*)
 * @param session (int*)
 * @param json (Str*)
 * @return (void)
 */
void dev_pack_call(Pack* p, int* session, Str* json) {
    *session = (int)pack_u32(p, (u32)*session, INT32_MAX);
    pack_bytes(p, json);
}

/**
 * Send something about a tab to the browser.
 * @param p (Page*)
 * @param say (DevTold)
 * @param session (int)
 * @param json (Str) for DEV_SAYS
 * @return (void)
 */
static void tell(Page* p, DevTold say, int session, Str json) {
    Buf b   = {0};
    Pack to = {.out = &b};
    pack_u32(&to, say, UINT32_MAX);
    if (say != DEV_SAID)
        pack_u32(&to, (u32)session, UINT32_MAX);
    if (say == DEV_SAYS)
        pack_bytes(&to, &json);
    page_host_ask(p, HOST_DEV, buf_str(&b), NULL);
    buf_free(&b);
}

/**
 * Return the tab that a page is the page of, as tools know it here.
 * @param p (const Page*)
 * @return (Tab*) or NULL
 */
static Tab* tab_at(const Page* p) {
    for (size_t i = 0; i < g_tabs.n; i++)
        if (g_tabs.p[i]->page == p)
            return g_tabs.p[i];
    return NULL;
}

/**
 * DevClient.send: the browser passes it on.
 * @param ud (void*) the number of the session there
 * @param json (Str)
 * @return (void)
 */
static void send_up(void* ud, Str json) {
    const int serial = (int)(intptr_t)ud;
    for (size_t i = 0; i < g_there.n; i++) {
        const Tab* t =
            g_there.p[i].serial == serial ? dev_tab(g_there.p[i].c->sessions.p[0]->tab) : NULL;
        if (t && t->page)
            tell(t->page, DEV_SAYS, serial, json);
    }
}

/**
 * DevSide.tabs.
 * @param out (DevTabs*)
 * @return (void)
 */
static void tabs(DevTabs* out) {
    for (size_t i = 0; i < g_tabs.n; i++)
        vec_push(out, g_tabs.p[i]);
}

/**
 * DevSide.browser.
 * @param t (const Tab*)
 * @return (Browser*)
 */
static Browser* browser_of(const Tab* t) { return page_browser(t->page); }

/**
 * DevSide.busy: nothing is freed here while a page is on the stack anyway.
 * @param more (int)
 * @return (void)
 */
static void busy(int more) { UNUSED(more); }

/**
 * DevSide.leave: what else the browser did for the session it undoes itself.
 * @param s (DevSession*)
 * @return (void)
 */
static void leave(DevSession* s) { dev_profile_leave(s); }

/**
 * DevSide.nobody.
 * @return (void)
 */
static void nobody(void) {}

/**
 * DevSide.loader: the browser gives the numbers.
 * @param p (Page*)
 * @param begins (bool)
 * @return (u64)
 */
static u64 loader(Page* p, bool begins) {
    Buf q = {0}, b = {0};
    Pack ask = {.out = &q}, in = {0};
    u64 n = 0;
    pack_u32(&ask, DEV_LOADER, UINT32_MAX);
    pack_u32(&ask, page_parent(p) ? page_serial(p) : 0, UINT32_MAX);
    pack_u32(&ask, begins, 1);
    page_host_ask(p, HOST_DEV, buf_str(&q), &b);
    in.in = buf_str(&b);
    pack_raw(&in, &n, sizeof n);
    buf_free(&q);
    buf_free(&b);
    return n;
}

/**
 * DevSide.failure: the browser alone knows, and tells it with the request.
 * @param p (Page*)
 * @return (const char*)
 */
static const char* failure(Page* p) {
    UNUSED(p);
    return "net::ERR_FAILED";
}

/**
 * DevSide.nest: a script stands still, and only what tools say is looked at.
 * @param more (bool (*)(void))
 * @return (void)
 */
static void nest(bool (*more)(void)) { renderer_nest(HOST_DEV, more); }

/**
 * DevSide.stopped: the browser sees the event and tells the user.
 * @param t (Tab*)
 * @return (void)
 */
static void stopped(Tab* t) { UNUSED(t); }

/**
 * DevSide.console: the browser hears of the line by PageHost too, and must not tell it twice.
 * @return (void)
 */
static void console(void) {
    for (size_t i = 0; i < g_tabs.n; i++)
        if (dev_wants(g_tabs.p[i]->id, DEV_LOG)) {
            tell(g_tabs.p[i]->page, DEV_SAID, 0, S(""));
            return;
        }
}

/**
 * DevSide.elsewhere: all that comes here is done here.
 * @param c (DevCall*)
 * @param method (Str)
 * @return (bool)
 */
static bool elsewhere(DevCall* c, Str method) {
    UNUSED(c);
    UNUSED(method);
    return false;
}

/**
 * DevSide.after.
 * @param c (DevCall*)
 * @param method (Str)
 * @return (void)
 */
static void after(DevCall* c, Str method) {
    UNUSED(c);
    UNUSED(method);
}

/**
 * DevSide.enter.
 * @param t (Tab*)
 * @return (void)
 */
static void enter(Tab* t) { UNUSED(t); }

/**
 * DevSide.goes: the browser navigates tabs, and never asks this process to.
 * @param t (Tab*)
 * @param url (Str)
 * @return (void)
 */
static void goes(Tab* t, Str url) {
    UNUSED(t);
    UNUSED(url);
}

/**
 * DevSide.files.
 * @return (const Str*)
 */
static const Str* files(void) { return g_files; }

/**
 * DevSide.asks: the browser sees the request, and is told before it who asks.
 * @param t (Tab*)
 * @param url (Str)
 * @param who (Str)
 * @return (void)
 */
static void asks(Tab* t, Str url, Str who) {
    Buf b   = {0};
    Pack to = {.out = &b};
    pack_u32(&to, DEV_ASKS, UINT32_MAX);
    pack_bytes(&to, &url);
    pack_bytes(&to, &who);
    page_host_ask(t->page, HOST_DEV, buf_str(&b), NULL);
    buf_free(&b);
}

static struct {
    Page* p;
    int node;
    bool stops;
    DevLit told;
    u64 marks;
} g_lit;

/**
 * Tell the browser where the element is that it points out, if that has changed.
 * @param p (const Page*) of the tab
 * @param anyway (bool)
 * @return (void)
 */
static void lit_look(const Page* p, bool anyway) {
    const Tab* t = g_lit.p && g_lit.p == p ? tab_at(p) : NULL;
    Node* n      = t && g_lit.node ? dev_node(g_lit.node) : NULL;
    DevLit now   = {0};
    Buf name = {0}, b = {0};
    if (!t)
        return;
    if (!g_lit.node && !g_lit.stops && !anyway)
        return;
    if (n && dev_box(t, n, &now.at)) {
        now.node  = g_lit.node;
        now.label = str_cut(dev_node_label(n, &name), 80);
    }
    now.marks = xcalloc(MARKS_MAX, sizeof *now.marks);
    if (now.node || g_lit.stops)
        now.nmarks = (u32)dev_marks(t, now.node ? dev_node(now.node) : NULL, g_lit.stops, now.marks,
                                    MARKS_MAX);
    const u64 sum = stable_hash((Str){(const char*)now.marks, now.nmarks * sizeof *now.marks});
    if (anyway || now.node != g_lit.told.node || sum != g_lit.marks ||
        memcmp(&now.at, &g_lit.told.at, sizeof now.at) != 0) {
        Pack to = {.out = &b};
        pack_u32(&to, DEV_LIT, UINT32_MAX);
        dev_pack_lit(&to, &now);
        page_host_ask(g_lit.p, HOST_DEV, buf_str(&b), NULL);
        g_lit.told       = now;
        g_lit.told.label = S("");
        g_lit.told.marks = NULL;
        g_lit.marks      = sum;
    }
    free(now.marks);
    buf_free(&name);
    buf_free(&b);
}

/**
 * Point an element out from now on.
 * @param p (Page*) of the tab
 * @param n (Node*) or NULL
 * @return (void)
 */
static void lit_set(Page* p, Node* n) {
    while (n && !is_el(n))
        n = flat_parent(n);
    const int node = n ? dev_node_id(n) : 0;
    const bool was = g_lit.p == p && g_lit.node == node;
    g_lit.p        = p;
    g_lit.node     = node;
    if (!was)
        lit_look(p, true);
}

/**
 * Overlay.highlightNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void highlight(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n)
        lit_set(c->t->page, n);
}

/**
 * Overlay.hideHighlight.
 * @param c (DevCall*)
 * @return (void)
 */
static void hide(DevCall* c) { lit_set(c->t->page, NULL); }

static const DevMethod overlay_methods[] = {
    {"Overlay.highlightNode", highlight}, {"Overlay.hideHighlight", hide}, {0}};

static const DevMethod* const tables[] = {
    dev_runtime_methods, dev_frame_methods, dev_emulate_methods,
    dev_dom_methods,     dev_css_methods,   dev_debug_methods,
    dev_search_methods,  dev_ax_methods,    dev_undo_methods,
    dev_look_methods,    dev_marks_methods, dev_store_methods,
    dev_profile_methods, overlay_methods,   NULL};
static const DevSide there = {.single    = true,
                              .tables    = tables,
                              .tabs      = tabs,
                              .browser   = browser_of,
                              .busy      = busy,
                              .leave     = leave,
                              .nobody    = nobody,
                              .loader    = loader,
                              .failure   = failure,
                              .nest      = nest,
                              .stopped   = stopped,
                              .console   = console,
                              .elsewhere = elsewhere,
                              .after     = after,
                              .enter     = enter,
                              .goes      = goes,
                              .files     = files,
                              .asks      = asks};

/**
 * Return the tool that stands for a session of the browser.
 * @param serial (int)
 * @return (DevClient*) or NULL
 */
static DevClient* client_of(int serial) {
    for (size_t i = 0; i < g_there.n; i++)
        if (g_there.p[i].serial == serial)
            return g_there.p[i].c;
    return NULL;
}

/**
 * Do again what a tool has asked of all documents to come. It hears no answers.
 * @param c (DevClient*)
 * @return (void)
 */
static void again(DevClient* c) {
    DevSession* s = c->sessions.p[0];
    s->mute       = true;
    for (size_t i = 0; i < s->sticky.n; i++)
        dev_handle(c, str_c(s->sticky.p[i]));
    s->mute = false;
}

/**
 * Take over what a session has for documents to come.
 * @param c (DevClient*)
 * @param from (DevPart*) its lists are taken
 * @param fresh (bool) it was not known here
 * @return (void)
 */
static void take_part(DevClient* c, DevPart* from, bool fresh) {
    DevSession* s = c->sessions.p[0];
    dev_boots_clear(s);
    dev_texts_clear(&s->bindings.p, &s->bindings.n);
    dev_texts_clear(&s->sticky.p, &s->sticky.n);
    vec_free(&s->boots);
    vec_free(&s->bindings);
    vec_free(&s->sticky);
    s->boots    = from->of->boots;
    s->bindings = from->of->bindings;
    s->sticky   = from->of->sticky;
    s->on       = (from->on & ~(u32)DEV_DEBUG) | (s->on & DEV_DEBUG);
    if (fresh)
        again(c);
}

/**
 * Take over the sessions about a tab: new ones come, those that are not named end.
 * @param p (Page*)
 * @param x (DevState*)
 * @return (void)
 */
static void take_state(Page* p, DevState* x) {
    Tab* t = tab_at(p);
    if (!t && x->n) {
        t = xcalloc(1, sizeof *t);
        vec_push(&g_tabs, t);
    }
    if (!t)
        return;
    t->id       = x->tab;
    t->page     = p;
    dev.place   = x->place;
    dev.serials = MAX(dev.serials, x->first);
    for (size_t i = g_there.n; i-- > 0;) {
        DevClient* c = g_there.p[i].c;
        bool named   = c->sessions.p[0]->tab != t->id;
        for (u32 k = 0; k < x->n; k++)
            named |= x->p[k].serial == g_there.p[i].serial;
        if (!named) {
            vec_remove(&g_there, i);
            dev_client_free(c);
        }
    }
    for (u32 k = 0; k < x->n; k++) {
        DevClient* c     = client_of(x->p[k].serial);
        const bool fresh = !c;
        if (!c) {
            c = dev_client_on(&there,
                              (DevClient){.send = send_up,
                                          .ud   = (void*)(intptr_t)x->p[k].serial,
                                          .ours = x->p[k].ours},
                              DEV_TARGET, t->id);
            vec_push(&g_there, (There){x->p[k].serial, c});
        }
        take_part(c, &x->p[k], fresh);
    }
    if (!x->n)
        dev_there_gone(p);
}

/**
 * Read a state and take it over.
 * @param p (Page*)
 * @param in (Pack*)
 * @return (u64) the number of the document that begins
 */
static u64 read_state(Page* p, Pack* in) {
    DevState x = {0};
    dev_pack_state(in, &x);
    if (!in->bad)
        take_state(p, &x);
    return x.loader;
}

/**
 * RendererHost.called with HOST_DEV.
 * @param p (Page*)
 * @param bytes (Str)
 * @return (void)
 */
void dev_there_called(Page* p, Str bytes) {
    Arena a       = {0};
    Pack in       = {.in = bytes, .mem = &a};
    const u32 say = pack_u32(&in, 0, DEV_TOLDS - 1);
    if (say == DEV_STATE) {
        read_state(p, &in);
    } else if (say == DEV_ECHO) {
        vec_push(&g_echoes, (Echo){p, (int)pack_u32(&in, 0, INT32_MAX)});
    } else if (say == DEV_STOPS) {
        g_lit.stops = pack_u32(&in, 0, 1) != 0;
        g_lit.p     = p;
        lit_look(p, true);
    } else if (say == DEV_PICK) {
        const bool any = pack_u32(&in, 0, 1) != 0;
        const f32 x = pack_f32(&in, 0), y = pack_f32(&in, 0);
        const Tab* t = tab_at(p);
        if (t && !in.bad)
            lit_set(p, any ? dev_node_at(t, x, y) : NULL);
    } else if (say == DEV_CALL) {
        int serial = 0;
        Str json = {0}, chosen = {0};
        dev_pack_call(&in, &serial, &json);
        pack_bytes(&in, &chosen);
        DevClient* c = in.bad ? NULL : client_of(serial);
        g_files      = &chosen;
        if (c)
            dev_handle(c, json);
        g_files = NULL;
    }
    arena_free(&a);
}

/**
 * DocumentHooks.phase.
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param url (Str)
 * @param wanted (bool) the browser has said that tools look at this tab
 * @return (void)
 */
void dev_there_phase(Page* p, DocPhase phase, u32 doc, Str url, bool wanted) {
    const bool top = !page_parent(p);
    if (top && (phase == DOC_STARTED || phase == DOC_BACK) && (wanted || tab_at(p))) {
        Arena a = {0};
        Buf q = {0}, b = {0};
        pack_u32(&(Pack){.out = &q}, DEV_BEGINS, UINT32_MAX);
        page_host_ask(p, HOST_DEV, buf_str(&q), &b);
        read_state(p, &(Pack){.in = buf_str(&b), .mem = &a});
        arena_free(&a);
        buf_free(&q);
        buf_free(&b);
    }
    if (dev.on && !(top && phase == DOC_GOING))
        dev_phase(p, phase, doc, url);
}

/**
 * DocumentHooks.in_use: a document that tools look at does not rest.
 * @param p (Page*)
 * @return (bool)
 */
bool dev_there_in_use(Page* p) { return tab_at(page_top(p)) != NULL; }

/**
 * The page of a tab goes, or its last tool.
 * @param p (const Page*)
 * @return (void)
 */
void dev_there_gone(const Page* p) {
    Tab* t = tab_at(p);
    for (size_t i = g_echoes.n; i-- > 0;)
        if (g_echoes.p[i].p == p)
            vec_remove(&g_echoes, i);
    if (g_lit.p == p) {
        g_lit.p     = NULL;
        g_lit.stops = false;
    }
    if (!t)
        return;
    if (dev_debug_stopped() == t->id)
        dev_debug_leave();
    for (size_t i = g_there.n; i-- > 0;) {
        DevClient* c = g_there.p[i].c;
        if (c->sessions.p[0]->tab != t->id)
            continue;
        vec_remove(&g_there, i);
        dev_client_free(c);
    }
    for (size_t i = 0; i < g_tabs.n; i++)
        if (g_tabs.p[i] == t) {
            vec_remove(&g_tabs, i);
            break;
        }
    free(t);
}

/**
 * RendererHost.turned: what input has led to is under way, so it can be answered.
 * @param p (const Page*)
 * @return (void)
 */
void dev_there_turned(const Page* p) {
    dev_slow(p);
    lit_look(p, false);
    dev_store_turn();
    if (tab_at(p))
        dev_drags_look(tab_at(p));
    for (size_t i = 0; i < g_echoes.n;)
        if (g_echoes.p[i].p == p) {
            const int n = g_echoes.p[i].n;
            vec_remove(&g_echoes, i);
            tell((Page*)p, DEV_ECHO, n, S(""));
        } else
            i++;
}

/**
 * Do what tools wait for.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 dev_there_pump(f64 now) {
    if (!dev.on)
        return INFINITY;
    dev_debug_pump();
    return dev_debug_busy() ? now + PUMP_MS : INFINITY;
}
