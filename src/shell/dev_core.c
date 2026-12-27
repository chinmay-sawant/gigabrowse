#include "dev.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

Dev dev;

const DevSide* dev_side;

enum { MESSAGE_VALUES = 2000000 };

typedef struct Coming {
    u32 page, frame;
    u64 loader;
} Coming;

static VEC(Coming) coming;

/**
 * Append a number as JSON has it.
 * @param b (Buf*)
 * @param v (f64)
 * @return (void)
 */
static void put_num(Buf* b, f64 v) {
    if (v == floor(v) && fabs(v) < 1e15)
        buf_printf(b, "%.0f", v);
    else
        buf_printf(b, "%.6f", isfinite(v) ? v : 0);
}

/**
 * Append JSON written with ' for "; see dev.h for the % letters.
 * @param b (Buf*)
 * @param fmt (const char*)
 * @param ap (va_list)
 * @return (void)
 */
void dev_vput(Buf* b, const char* fmt, va_list ap) {
    for (const char* f = fmt; *f; f++) {
        if (*f != '%') {
            buf_putc(b, *f == '\'' ? '"' : *f);
            continue;
        }
        switch (*++f) {
        case 's':
            json_quote(b, va_arg(ap, Str));
            break;
        case 'z':
            json_quote(b, str_c(va_arg(ap, const char*)));
            break;
        case 'r':
            buf_puts(b, va_arg(ap, Str));
            break;
        case 'd':
            buf_printf(b, "%d", va_arg(ap, int));
            break;
        case 'u':
            buf_printf(b, "%u", va_arg(ap, u32));
            break;
        case 'f':
            put_num(b, va_arg(ap, f64));
            break;
        case 'b':
            buf_puts(b, va_arg(ap, int) ? S("true") : S("false"));
            break;
        default:
            panic("dev_put: %s", fmt);
        }
    }
}

/**
 * Append JSON; see dev_vput.
 * @param b (Buf*)
 * @param fmt (const char*)
 * @return (void)
 */
void dev_put(Buf* b, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    dev_vput(b, fmt, ap);
    va_end(ap);
}

/**
 * Return the time that events carry: seconds since some moment.
 * @return (f64)
 */
f64 dev_stamp(void) { return now_ms() / 1000; }

/**
 * Switch off what a session has on. After that it hears and does nothing.
 * @param s (DevSession*)
 * @return (void)
 */
static void leave(DevSession* s) {
    dev_debug_off(s);
    dev_trips_end(s);
    dev_acts_leave(s);
    dev_search_leave(s);
    dev_undo_leave(s);
    dev_look_leave(s);
    dev_side->leave(s);
    s->on       = 0;
    s->tab      = 0;
    s->discover = s->attach = false;
}

/**
 * End a session that has been taken from its client.
 * @param s (DevSession*)
 * @return (void)
 */
void dev_session_end(DevSession* s) {
    leave(s);
    vec_push(&dev.dead, s);
}

/**
 * Forget the scripts that a session has for new documents.
 * @param s (DevSession*)
 * @return (void)
 */
void dev_boots_clear(DevSession* s) {
    for (size_t i = 0; i < s->boots.n; i++) {
        free(s->boots.p[i].source);
        free(s->boots.p[i].world);
    }
    s->boots.n = 0;
}

/**
 * Add a script for new documents to a session.
 * @param s (DevSession*)
 * @param id (int)
 * @param source (Str)
 * @param world (Str) empty: the world of the page
 * @return (void)
 */
void dev_boot_add(DevSession* s, int id, Str source, Str world) {
    vec_push(&s->boots,
             ((DevBoot){
                 .id = id, .source = str_dupz(source), .world = world.n ? str_dupz(world) : NULL}));
}

/**
 * Free the texts of a list and empty it.
 * @param p (char***) of a VEC(char*)
 * @param n (size_t*)
 * @return (void)
 */
void dev_texts_clear(char*** p, size_t* n) {
    for (size_t i = 0; i < *n; i++)
        free((*p)[i]);
    *n = 0;
}

/**
 * Find a session by its number.
 * @param serial (int)
 * @return (DevSession*) or NULL when it has ended
 */
DevSession* dev_session_by(int serial) {
    EACH_SESSION(s)
    if (s->serial == serial)
        return s;
    return NULL;
}

/**
 * Free a session that has ended.
 * @param s (DevSession*)
 * @return (void)
 */
static void ended_free(DevSession* s) {
    dev_boots_clear(s);
    dev_texts_clear(&s->bindings.p, &s->bindings.n);
    dev_texts_clear(&s->sticky.p, &s->sticky.n);
    dev_texts_clear(&s->blocked.p, &s->blocked.n);
    vec_free(&s->blocked);
    vec_free(&s->boots);
    vec_free(&s->bindings);
    vec_free(&s->sticky);
    free(s->headers);
    free(s);
}

/**
 * Connect a tool.
 * @param side (const DevSide*) the one that this process is
 * @param x (DevClient) send, ud and ours
 * @param kind (DevKind) what its first session is about
 * @param tab (int) Tab.id
 * @return (DevClient*)
 */
DevClient* dev_client_on(const DevSide* side, DevClient x, DevKind kind, int tab) {
    DevClient* c  = xcalloc(1, sizeof *c);
    DevSession* s = xcalloc(1, sizeof *s);
    dev_side      = side;
    *c = (DevClient){.serial = ++dev.serials, .send = x.send, .ud = x.ud, .ours = x.ours};
    *s = (DevSession){.serial = ++dev.serials, .client = c, .kind = kind, .tab = tab, .filter = ""};
    dev_dom_join(s);
    vec_push(&c->sessions, s);
    vec_push(&dev.clients, c);
    if (!dev.on) {
        dev.on = true;
        dev_console_begin();
    }
    return c;
}

/**
 * Forget all that was kept for tools, once the last one has gone.
 * @return (void)
 */
static void nobody_left(void) {
    dev.on    = false;
    web_watch = NULL;
    dev_release(0, NULL, 0);
    for (size_t i = 0; i < dev.docs.n; i++)
        dev_dom_drop(dev.docs.p[i].page, dev.docs.p[i].doc);
    dev_side->nobody();
    vec_free(&dev.docs);
    vec_free(&dev.ctxs);
    vec_free(&coming);
}

/**
 * Disconnect a tool. While a message is at work its memory stays; a page that stood still for it
 * goes on all the same.
 * @param c (DevClient*)
 * @return (void)
 */
void dev_client_free(DevClient* c) {
    c->gone = true;
    c->send = NULL;
    for (size_t i = 0; i < c->sessions.n; i++)
        leave(c->sessions.p[i]);
    if (dev.depth)
        return;
    for (size_t i = 0; i < dev.clients.n; i++)
        if (dev.clients.p[i] == c) {
            vec_remove(&dev.clients, i);
            break;
        }
    while (c->sessions.n)
        ended_free(vec_pop(&c->sessions));
    vec_free(&c->sessions);
    free(c);
    if (!dev.clients.n)
        nobody_left();
}

/**
 * Free the sessions and tools that left while they were at work.
 * @return (void)
 */
void dev_bury(void) {
    if (dev.depth)
        return;
    while (dev.dead.n)
        ended_free(vec_pop(&dev.dead));
    for (size_t i = dev.clients.n; i-- > 0;)
        if (dev.clients.p[i]->gone)
            dev_client_free(dev.clients.p[i]);
}

/**
 * Send a text to a tool, unless it has left.
 * @param c (DevClient*)
 * @param json (Str)
 * @return (void)
 */
static void send_to(DevClient* c, Str json) {
    if (!c->gone && c->send)
        c->send(c->ud, json);
}

/**
 * Send an event to a session.
 * @param s (DevSession*)
 * @param method (const char*)
 * @param params (Str)
 * @return (void)
 */
void dev_emit_to(DevSession* s, const char* method, Str params) {
    Buf b = {0};
    dev_put(&b, "{'method':%z,'params':%r", method, params.n ? params : S("{}"));
    if (s->id[0])
        dev_put(&b, ",'sessionId':%z", s->id);
    buf_putc(&b, '}');
    send_to(s->client, buf_str(&b));
    buf_free(&b);
}

/**
 * Send an event to the sessions about a tab that want to hear of a domain.
 * @param tab (int) Tab.id
 * @param domain (u32) DevDomain
 * @param method (const char*)
 * @param params (Str)
 * @return (void)
 */
void dev_emit(int tab, u32 domain, const char* method, Str params) {
    EACH_SESSION(s)
    if (s->kind == DEV_TARGET && s->tab == tab && (s->on & domain) == domain)
        dev_emit_to(s, method, params);
}

/**
 * Tell whether a session about a tab wants to hear of a domain.
 * @param tab (int) Tab.id
 * @param domain (u32)
 * @return (bool)
 */
bool dev_wants(int tab, u32 domain) {
    EACH_SESSION(s)
    if (s->kind == DEV_TARGET && s->tab == tab && s->on & domain)
        return true;
    return false;
}

/**
 * Tell whether another program wants to hear of a domain of a tab, and not only our inspector.
 * @param tab (int)
 * @param domain (u32)
 * @return (bool)
 */
bool dev_theirs(int tab, u32 domain) {
    EACH_SESSION(s)
    if (s->kind == DEV_TARGET && s->tab == tab && s->on & domain && !s->client->ours)
        return true;
    return false;
}

/**
 * Say why a call fails.
 * @param c (DevCall*)
 * @param fmt (const char*)
 * @return (void)
 */
void dev_fail(DevCall* c, const char* fmt, ...) {
    char text[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    c->err.n = 0;
    buf_puts(&c->err, str_c(text));
    if (!c->code)
        c->code = -32000;
}

/**
 * Answer a message.
 * @param s (DevSession*)
 * @param id (f64)
 * @param result (Str)
 * @param error (Str) empty: it went well
 * @param code (int)
 * @return (void)
 */
void dev_answer(DevSession* s, f64 id, Str result, Str error, int code) {
    if (s->mute)
        return;
    Buf b = {0};
    dev_put(&b, "{'id':%f,", id);
    if (error.n)
        dev_put(&b, "'error':{'code':%d,'message':%s}", code, error);
    else
        dev_put(&b, "'result':%r", result.n ? result : S("{}"));
    if (s->id[0])
        dev_put(&b, ",'sessionId':%z", s->id);
    buf_putc(&b, '}');
    send_to(s->client, buf_str(&b));
    buf_free(&b);
}

/**
 * Answer a message some time after it came, if who sent it is still there.
 * @param client (int) DevClient.serial
 * @param session (int) DevSession.serial
 * @param id (f64)
 * @param result (Str)
 * @param error (Str)
 * @return (void)
 */
void dev_reply(int client, int session, f64 id, Str result, Str error) {
    EACH_SESSION(s)
    if (s->serial == session && s->client->serial == client) {
        dev_answer(s, id, result, error, -32000);
        return;
    }
}

/**
 * Find what a method does; NULL when there is no such method.
 * @param name (Str)
 * @return (const DevMethod*)
 */
static const DevMethod* method_of(Str name) {
    for (const DevMethod* const* table = dev_side->tables; *table; table++)
        for (const DevMethod* m = *table; m->name; m++)
            if (str_eq(name, str_c(m->name)))
                return m;
    return NULL;
}

/**
 * Find a session of a tool; id empty: its first one.
 * @param c (const DevClient*)
 * @param id (Str)
 * @return (DevSession*)
 */
static DevSession* session_of(const DevClient* c, Str id) {
    for (size_t i = 0; i < c->sessions.n; i++)
        if (str_eq(id, str_c(c->sessions.p[i]->id)))
            return c->sessions.p[i];
    return NULL;
}

/**
 * Run a call, and answer it unless that comes later.
 * @param c (DevCall*)
 * @param method (Str)
 * @return (void)
 */
static void run_call(DevCall* c, Str method) {
    c->method          = method;
    const DevMethod* m = method_of(method);
    const int serial   = c->s->serial;
    bool to_browser    = str_starts(method, S("Target.")) || str_starts(method, S("Browser.")) ||
                      str_starts(method, S("Storage.")) ||
                      str_eq(method, S("Runtime.runIfWaitingForDebugger"));
    if (c->s->kind != DEV_BROWSER)
        c->t = dev_tab(c->s->tab);
    if (c->t)
        dev_side->enter(c->t);
    if (!m || (c->s->kind != DEV_TARGET && !to_browser)) {
        c->code = -32601;
        dev_fail(c, "'" STR_FMT "' wasn't found", (int)MIN(method.n, 200), method.p);
    } else if (c->s->kind != DEV_BROWSER && (!c->t || !c->t->page))
        dev_fail(c, "The page is not there");
    else if (!dev_side->elsewhere(c, method))
        m->run(c);
    DevSession* s = dev_session_by(serial);
    if (s && c->t)
        c->t = dev_tab(s->tab);
    if (s && !c->err.n)
        dev_side->after(c, method);
    if (s && (!c->later || c->err.n))
        dev_answer(s, c->id, buf_str(&c->out), buf_str(&c->err), c->code);
}

/**
 * Handle a message of a tool.
 * @param c (DevClient*)
 * @param json (Str)
 * @return (void)
 */
void dev_handle(DevClient* c, Str json) {
    Arena a       = {0};
    const Json* m = json_parse_most(&a, json, MESSAGE_VALUES);
    if (!c->gone && m && m->type == JSON_OBJECT) {
        DevSession* s =
            dev_side->single ? c->sessions.p[0] : session_of(c, json_text(m, "sessionId"));
        DevCall call = {
            .s = s, .id = json_num(m, "id", 0), .p = json_get(m, "params"), .text = json};
        dev.depth++;
        if (s)
            run_call(&call, json_text(m, "method"));
        else {
            Buf b = {0};
            dev_put(
                &b,
                "{'id':%f,'error':{'code':-32001,'message':'Session with given id not found.'}}",
                call.id);
            send_to(c, buf_str(&b));
            buf_free(&b);
        }
        dev.depth--;
        buf_free(&call.out);
        buf_free(&call.err);
    } else if (!c->gone)
        send_to(c, S("{\"error\":{\"code\":-32700,\"message\":\"Message must be a valid JSON\"}}"));
    arena_free(&a);
    dev_bury();
}

/**
 * Find a tab that may be looked at.
 * @param id (int)
 * @return (Tab*) or NULL
 */
Tab* dev_tab(int id) {
    DevTabs l = {0};
    Tab* t    = NULL;
    dev_side->tabs(&l);
    for (size_t i = 0; i < l.n; i++)
        if (l.p[i]->id == id)
            t = l.p[i];
    vec_free(&l);
    return t;
}

/**
 * Find the tab that a page or a frame is in.
 * @param p (const Page*)
 * @return (Tab*) or NULL when tools may not see it
 */
Tab* dev_tab_of(const Page* p) {
    const Page* top = page_top((Page*)p);
    DevTabs l       = {0};
    Tab* t          = NULL;
    dev_side->tabs(&l);
    for (size_t i = 0; i < l.n; i++)
        if (l.p[i]->page == top)
            t = l.p[i];
    vec_free(&l);
    return t;
}

/**
 * Append the id of a frame; the page of a tab has the id of its target.
 * @param p (const Page*)
 * @param out (Buf*)
 * @return (void)
 */
void dev_frame_id(const Page* p, Buf* out) {
    Page* top = page_top((Page*)p);
    Tab* t    = top == p ? dev_tab_of(p) : NULL;
    if (t)
        dev_target_id(DEV_TARGET, t->id, out);
    else
        dev_put_frame_id(dev.place, page_serial(p), out);
}

/**
 * Append the id of a frame that is not the page of a tab.
 * @param place (u32) which process has it, 0: the browser
 * @param frame (u32) page_serial there
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_frame_id(u32 place, u32 frame, Buf* out) {
    buf_printf(out, "F%015X%016X", place, frame);
}

/**
 * Find a frame below a page by its id.
 * @param p (Page*)
 * @param id (Str)
 * @return (Page*) or NULL
 */
static Page* frame_below(Page* p, Str id) {
    Buf b = {0};
    dev_frame_id(p, &b);
    bool is = str_eq(buf_str(&b), id);
    buf_free(&b);
    if (is)
        return p;
    for (int i = 0; i < page_nframes(p); i++) {
        Page* f = frame_below(page_frame(p, i), id);
        if (f)
            return f;
    }
    return NULL;
}

/**
 * Find a frame of a tab by its id.
 * @param t (const Tab*)
 * @param id (Str) empty: the page of the tab
 * @return (Page*) or NULL
 */
Page* dev_frame(const Tab* t, Str id) { return id.n ? frame_below(t->page, id) : t->page; }

/**
 * Append the address of the document in a page or frame.
 * @param p (const Page*)
 * @param out (Buf*)
 * @return (void)
 */
void dev_url(const Page* p, Buf* out) {
    const Url* u = page_url((Page*)p);
    buf_puts(out, u && u->href.n ? u->href : S("about:blank"));
}

/**
 * Return what is known of the document that a page shows, noting it when it is new.
 * @param p (Page*)
 * @return (DevDoc*) valid until the next call
 */
DevDoc* dev_doc(Page* p) {
    u32 serial = page_serial(p), doc = page_document_id(p);
    for (size_t i = 0; i < dev.docs.n; i++)
        if (dev.docs.p[i].page == serial && dev.docs.p[i].doc == doc)
            return &dev.docs.p[i];
    Tab* t = dev_tab_of(p);
    vec_push(&dev.docs, (DevDoc){.page   = serial,
                                 .doc    = doc,
                                 .tab    = t ? t->id : 0,
                                 .loader = dev_side->loader(p, false)});
    return &vec_last(&dev.docs);
}

/**
 * Return the number of the document that a page or frame is about to load, the same until it has
 * come.
 * @param p (Page*)
 * @param frame (u32) in a page that a renderer has, 0: the page itself
 * @return (u64)
 */
u64 dev_next_loader(Page* p, u32 frame) {
    for (size_t i = 0; i < coming.n; i++)
        if (coming.p[i].page == page_serial(p) && coming.p[i].frame == frame)
            return coming.p[i].loader;
    vec_push(&coming, (Coming){page_serial(p), frame, ++dev.loaders});
    return dev.loaders;
}

/**
 * Take the number under which a document was asked for, as it is there now.
 * @param p (Page*)
 * @param frame (u32) as for dev_next_loader
 * @return (u64) 0: nobody asked for it
 */
u64 dev_coming(Page* p, u32 frame) {
    for (size_t i = 0; i < coming.n; i++)
        if (coming.p[i].page == page_serial(p) && coming.p[i].frame == frame) {
            const u64 loader = coming.p[i].loader;
            vec_remove(&coming, i);
            return loader;
        }
    return 0;
}

/**
 * A document has gone, and all that was known of it.
 * @param page (u32)
 * @param doc (u32)
 * @return (void)
 */
void dev_doc_gone(u32 page, u32 doc) {
    dev_ctx_drop(page, doc);
    dev_dom_drop(page, doc);
    dev_sheets_drop(page, doc, 0);
    for (size_t i = dev.docs.n; i-- > 0;)
        if (dev.docs.p[i].page == page && dev.docs.p[i].doc == doc)
            vec_remove(&dev.docs, i);
}

/**
 * Something happened to a document in this process.
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param url (Str) for DOC_GOING: where to
 * @return (void)
 */
void dev_phase(Page* p, DocPhase phase, u32 doc, Str url) {
    if (phase == DOC_LEFT) {
        dev_doc_gone(page_serial(p), doc);
        return;
    }
    Tab* t = dev_tab_of(p);
    if (!t)
        return;
    if (phase == DOC_GOING) {
        Buf id = {0};
        dev_frame_id(p, &id);
        dev_say_going(t->id, buf_str(&id), url);
        buf_free(&id);
        return;
    }
    if (phase == DOC_STARTED) {
        for (size_t i = dev.ctxs.n; i-- > 0;)
            if (i < dev.ctxs.n && dev.ctxs.p[i].page == page_serial(p) && dev.ctxs.p[i].doc != doc)
                dev_doc_gone(dev.ctxs.p[i].page, dev.ctxs.p[i].doc);
        const u64 loader   = dev_side->loader(p, true);
        dev_doc(p)->loader = loader;
        if (!page_parent(p))
            dev_profile_page(t->id, p);
    }
    dev_page_phase(t, p, phase);
}
