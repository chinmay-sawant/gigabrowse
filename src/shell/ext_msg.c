#include "ext.h"
#include <stdarg.h>
#include <stdio.h>

typedef struct CallAnswer {
    int frame;
    u32 doc;
    char* json;
} CallAnswer;

struct ExtGroup {
    u32 ctx, call;
    u8 shape;
    bool closed, done;
    int waiting;
    VEC(CallAnswer) answers;
};

typedef struct Question {
    u64 n;
    ExtGroup* g;
    u32 ctx, doc;
    size_t answer;
} Question;

typedef struct Link {
    u64 n;
    Ext* e;
    u32 opener;
    VEC(u32) others;
} Link;

static VEC(Question) questions;
static VEC(Link) links;
static u64 next_question = 1;

#define NO_RECEIVER "Could not establish connection. Receiving end does not exist."

/**
 * Return an argument of a call.
 * @param c (const ExtCall*)
 * @param i (int)
 * @return (const Json*) NULL when it is absent or null
 */
const Json* call_arg(const ExtCall* c, int i) {
    const Json* x = c->args ? c->args->child : NULL;
    while (x && i-- > 0)
        x = x->next;
    return x && x->type != JSON_NULL ? x : NULL;
}

/**
 * Send the value of a call.
 * @param ctx (u32) who called
 * @param n (u32) number of the call
 * @param json (Str) empty: undefined
 * @return (void)
 */
void reply_done(u32 ctx, u32 n, Str json) {
    ExtPeer* p = peer_find(ctx);
    if (p)
        peer_send(p, wire_new(WIRE_REPLY, ctx, n, S(""), json));
}

/**
 * Let a call fail.
 * @param ctx (u32)
 * @param n (u32)
 * @param why (Str) for the developer
 * @return (void)
 */
void reply_fail(u32 ctx, u32 n, Str why) {
    ExtPeer* p = peer_find(ctx);
    if (p)
        peer_send(p, wire_new(WIRE_FAIL, ctx, n, S(""), why));
}

/**
 * Send the value of a call.
 * @param c (const ExtCall*)
 * @param json (Str) empty: undefined
 * @return (void)
 */
void call_done(const ExtCall* c, Str json) { reply_done(c->ctx, c->n, json); }

/**
 * Let a call fail.
 * @param c (const ExtCall*)
 * @param fmt (const char*) printf format of the reason, for the developer
 * @return (void)
 */
void call_fail(const ExtCall* c, const char* fmt, ...) {
    char why[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, sizeof why, fmt, ap);
    va_end(ap);
    reply_fail(c->ctx, c->n, str_c(why));
}

/**
 * Append a member that is a string to an object.
 * @param b (Buf*)
 * @param key (const char*)
 * @param s (Str)
 * @return (void)
 */
void json_field(Buf* b, const char* key, Str s) {
    buf_printf(b, "%s\"%s\":", b->n && b->p[b->n - 1] != '{' ? "," : "", key);
    json_quote(b, s);
}

/**
 * Begin a call that other contexts answer.
 * @param c (const ExtCall*)
 * @param shape (GroupShape)
 * @return (ExtGroup*) until group_close
 */
ExtGroup* group_new(const ExtCall* c, GroupShape shape) {
    ExtGroup* g = xcalloc(1, sizeof *g);
    *g          = (ExtGroup){.ctx = c->ctx, .call = c->n, .shape = (u8)shape};
    return g;
}

/**
 * Add a question to a call.
 * @param g (ExtGroup*)
 * @param ctx (u32) who answers; 0: a script in the world of the page itself
 * @param frame (int)
 * @param doc (u32) page_document_id, or 0
 * @return (u64) its number
 */
u64 group_ask(ExtGroup* g, u32 ctx, int frame, u32 doc) {
    vec_push(&questions, (Question){next_question, g, ctx, doc, g->answers.n});
    vec_push(&g->answers, (CallAnswer){frame, doc, NULL});
    g->waiting++;
    return next_question++;
}

/**
 * Reply to a call when all questions are answered.
 * @param g (ExtGroup*) freed then
 * @return (void)
 */
static void group_settle(ExtGroup* g) {
    if (!g->closed || g->waiting)
        return;
    Buf b = {0};
    if (g->shape != GROUP_FIRST) {
        buf_putc(&b, '[');
        for (size_t i = 0; i < g->answers.n; i++) {
            const CallAnswer* a = &g->answers.p[i];
            const char* v       = a->json ? a->json : "null";
            buf_puts(&b, i ? S(",") : S(""));
            if (g->shape == GROUP_VALUES)
                buf_puts(&b, str_c(v));
            else
                buf_printf(&b, "{\"frameId\":%d,\"documentId\":\"%u\",\"result\":%s}", a->frame,
                           a->doc, v);
        }
        buf_putc(&b, ']');
        reply_done(g->ctx, g->call, buf_str(&b));
    } else if (!g->done && !g->answers.n)
        reply_fail(g->ctx, g->call, S(NO_RECEIVER));
    else if (!g->done && peer_find(g->ctx))
        peer_send(peer_find(g->ctx), wire_new(WIRE_REPLY, g->ctx, g->call, S("none"), S("")));
    for (size_t i = 0; i < g->answers.n; i++)
        free(g->answers.p[i].json);
    vec_free(&g->answers);
    buf_free(&b);
    free(g);
}

/**
 * All questions of a call are asked.
 * @param g (ExtGroup*)
 * @return (void)
 */
void group_close(ExtGroup* g) {
    g->closed = true;
    group_settle(g);
}

/**
 * Take the answer to a question.
 * @param i (size_t) index of the question
 * @param said (bool) false: there will be none
 * @param json (Str)
 * @return (void)
 */
static void answered(size_t i, bool said, Str json) {
    const Question q = questions.p[i];
    vec_remove(&questions, i);
    q.g->waiting--;
    if (said && q.g->shape != GROUP_FIRST && json.n)
        q.g->answers.p[q.answer].json = str_dupz(json);
    else if (said && !q.g->done) {
        q.g->done = true;
        reply_done(q.g->ctx, q.g->call, json);
    }
    group_settle(q.g);
}

/**
 * Tell whether a context still has to answer something, or waits for an answer.
 * @param ctx (u32)
 * @return (bool)
 */
bool peer_busy(u32 ctx) {
    for (size_t i = 0; i < questions.n; i++)
        if (questions.p[i].ctx == ctx || questions.p[i].g->ctx == ctx)
            return true;
    return false;
}

/**
 * Return the document whose own world has to answer a question.
 * @param n (u64)
 * @return (u32) 0: there is no such question
 */
u32 question_doc(u64 n) {
    for (size_t i = 0; i < questions.n; i++)
        if (questions.p[i].n == n && !questions.p[i].ctx)
            return questions.p[i].doc;
    return 0;
}

/**
 * A document is gone, and the scripts in its own world with it.
 * @param doc (u32)
 * @return (void)
 */
void doc_gone(u32 doc) {
    for (size_t i = questions.n; i-- > 0;)
        if (i < questions.n && !questions.p[i].ctx && questions.p[i].doc == doc)
            answered(i, false, S(""));
}

/**
 * Tell whether a context listens to an event. A worker that has not run yet hears everything that
 * it wanted the last time, and at first everything.
 * @param p (const ExtPeer*)
 * @param event (Str)
 * @return (bool)
 */
static bool hears(const ExtPeer* p, Str event) {
    if (p->role == ROLE_WORKER && !p->e->back.ready)
        return !p->e->wants.n || map_has(&p->e->wants, event);
    return peer_listens(p, event) != NULL;
}

/**
 * Start the worker of an extension if it is asleep and wants an event.
 * @param e (Ext*)
 * @param event (Str)
 * @return (void)
 */
static void wake_for(Ext* e, Str event) {
    if (e->on && e->m->worker.n && !e->back.page && map_has(&e->wants, event))
        back_wake(e);
}

/**
 * Send an event to the pages, the background page and the worker of an extension.
 * @param e (Ext*)
 * @param event (Str)
 * @param args (Str) a list in JSON
 * @return (void)
 */
void ext_fire(Ext* e, Str event, Str args) {
    wake_for(e, event);
    for (size_t i = 0; i < peers.n; i++) {
        ExtPeer* p = peers.p[i];
        if (p->e == e && p->role != ROLE_SCRIPT && hears(p, event)) {
            peer_send(p, wire_new(WIRE_EVENT, 0, 0, event, args));
            if (p->role == ROLE_WORKER)
                e->back.used = now_ms();
        }
    }
}

/**
 * Send an event to the scripts that an extension has in pages.
 * @param e (Ext*)
 * @param event (Str)
 * @param args (Str)
 * @return (void)
 */
void ext_fire_pages(Ext* e, Str event, Str args) {
    for (size_t i = 0; i < peers.n; i++)
        if (peers.p[i]->e == e && peers.p[i]->role == ROLE_SCRIPT && hears(peers.p[i], event))
            peer_send(peers.p[i], wire_new(WIRE_EVENT, 0, 0, event, args));
}

/**
 * Send an event to all extensions that may hear of it.
 * @param event (Str)
 * @param p (ExtPerm) what they need for that, or EP__N
 * @param args (Str)
 * @return (void)
 */
void ext_fire_all(Str event, ExtPerm p, Str args) {
    for (size_t i = 0; i < exts.n; i++)
        if (exts.p[i]->on && (p == EP__N || ext_has(exts.p[i], p)))
            ext_fire(exts.p[i], event, args);
}

/**
 * Append who sent a message, as the receiver learns it.
 * @param p (const ExtPeer*)
 * @param b (Buf*)
 * @return (void)
 */
void sender_json(const ExtPeer* p, Buf* b) {
    ExtDoc d;
    const bool page = peer_doc(p, &d);
    const Tab* tab = p->role == ROLE_SCRIPT || p->role == ROLE_TAB ? tab_by_id(p->tab, NULL) : NULL;
    Buf url = {0}, origin = {0};
    if (page) {
        ext_real_url(d.url, &url);
        Url u;
        if (url_parse(buf_str(&url), NULL, &u)) {
            url_origin(&u, &origin);
            url_free(&u);
        }
    } else {
        buf_printf(&url, "chrome-extension://%s/" STR_FMT, p->e->id, STR_ARG(p->e->m->worker));
        buf_printf(&origin, "chrome-extension://%s", p->e->id);
    }
    buf_putc(b, '{');
    json_field(b, "id", str_c(p->e->id));
    json_field(b, "url", buf_str(&url));
    json_field(b, "origin", buf_str(&origin));
    if (page && tab) {
        buf_printf(b, ",\"frameId\":%d,\"documentId\":\"%u\",\"documentLifecycle\":\"active\"",
                   d.frame, p->doc);
        buf_puts(b, S(",\"tab\":"));
        tab_json(p->e, tab, b);
    }
    buf_putc(b, '}');
    buf_free(&url);
    buf_free(&origin);
}

typedef struct Target {
    int tab;
    int frame;
    u32 doc;
} Target;

/**
 * Tell whether a context is one that a message is for.
 * @param p (const ExtPeer*)
 * @param from (const ExtPeer*)
 * @param t (const Target*)
 * @param event (Str)
 * @return (bool)
 */
static bool is_target(const ExtPeer* p, const ExtPeer* from, const Target* t, Str event) {
    if (p == from || p->e != from->e || !hears(p, event))
        return false;
    if (t->tab < 0)
        return p->role != ROLE_SCRIPT;
    ExtDoc d;
    return p->tab == t->tab && p->role != ROLE_POPUP && peer_doc(p, &d) &&
           (t->frame < 0 || d.frame == t->frame) && (!t->doc || p->doc == t->doc);
}

/**
 * Read whom tabs.sendMessage or tabs.connect is for.
 * @param tab (const Json*)
 * @param opt (const Json*)
 * @return (Target)
 */
static Target target_of(const Json* tab, const Json* opt) {
    char doc[16] = {0};
    Str id       = json_text(opt, "documentId");
    memcpy(doc, id.p, MIN(id.n, sizeof doc - 1));
    return (Target){.tab   = tab && tab->number > 0 && tab->number < 2e9 ? (int)tab->number : 0,
                    .frame = (int)CLAMP(json_num(opt, "frameId", -1), -1, 2e9),
                    .doc   = (u32)strtoul(doc, NULL, 10)};
}

/**
 * Tell whether an argument is the identifier of an extension, which may come before a message.
 * @param j (const Json*)
 * @return (bool)
 */
static bool names_extension(const Json* j) {
    size_t n = 0;
    while (j && j->type == JSON_STRING && n < j->text.n && j->text.p[n] >= 'a' &&
           j->text.p[n] <= 'p')
        n++;
    return n == 32 && j->text.n == 32;
}

/**
 * runtime.sendMessage(id?, message, options?) and tabs.sendMessage(tab, message, options?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void send_message(ExtCall* c) {
    const bool tabs        = str_eq(c->name, S("tabs.sendMessage"));
    const Json* first      = c->args ? c->args->child : NULL;
    const bool named       = !tabs && first && first->next && names_extension(first);
    const Json* msg        = tabs || named ? (first ? first->next : NULL) : first;
    static const Str event = S("runtime.onMessage");
    if (named && !str_eq(first->text, str_c(c->e->id))) {
        call_fail(c, NO_RECEIVER);
        return;
    }
    const Target t = tabs ? target_of(first, call_arg(c, 2)) : (Target){-1, -1, 0};
    Buf b          = {0};
    buf_putc(&b, '[');
    buf_puts(&b, msg ? msg->raw : S("null"));
    buf_putc(&b, ',');
    sender_json(c->from, &b);
    buf_putc(&b, ']');
    ExtGroup* g = group_new(c, GROUP_FIRST);
    if (!tabs)
        wake_for(c->e, event);
    for (size_t i = 0; i < peers.n; i++)
        if (is_target(peers.p[i], c->from, &t, event)) {
            const u64 n = group_ask(g, peers.p[i]->id, 0, 0);
            peer_send(peers.p[i], wire_new(WIRE_EVENT, 0, n, event, buf_str(&b)));
        }
    group_close(g);
    buf_free(&b);
}

/**
 * runtime.connect(id?, info?) and tabs.connect(tab, info?): the number of the call is that of the
 * port.
 * @param c (ExtCall*)
 * @param n (u64)
 * @return (void)
 */
static void open_port(ExtCall* c, u64 n) {
    const bool tabs   = str_eq(c->name, S("tabs.connect"));
    const Json* first = call_arg(c, 0);
    const Json* info  = tabs || (first && first->type != JSON_OBJECT) ? call_arg(c, 1) : first;
    const bool other  = !tabs && names_extension(first) && !str_eq(first->text, str_c(c->e->id));
    const Target t    = tabs ? target_of(first, info) : (Target){-1, -1, 0};
    static const Str event = S("runtime.onConnect");
    Link l                 = {.n = n, .e = c->e, .opener = c->from->id};
    Buf b                  = {0};
    for (size_t i = 0; i < links.n; i++)
        if (links.p[i].n == n)
            return;
    buf_puts(&b, S("[{"));
    json_field(&b, "name", json_text(info, "name"));
    buf_puts(&b, S(",\"sender\":"));
    sender_json(c->from, &b);
    buf_puts(&b, S("}]"));
    if (!tabs && !other)
        wake_for(c->e, event);
    for (size_t i = 0; i < peers.n && !other; i++)
        if (is_target(peers.p[i], c->from, &t, event)) {
            vec_push(&l.others, peers.p[i]->id);
            peer_send(peers.p[i], wire_new(WIRE_EVENT, 0, n, event, buf_str(&b)));
        }
    if (l.others.n)
        vec_push(&links, l);
    else
        peer_send(c->from, wire_new(WIRE_HANGUP, 0, n, S(""), S(NO_RECEIVER)));
    buf_free(&b);
}

/**
 * Send something to an end of a port.
 * @param ctx (u32)
 * @param kind (WireKind)
 * @param n (u64)
 * @param body (Str)
 * @return (void)
 */
static void port_send(u32 ctx, WireKind kind, u64 n, Str body) {
    ExtPeer* p = peer_find(ctx);
    if (p)
        peer_send(p, wire_new(kind, 0, n, S(""), body));
}

/**
 * An end of a port hangs up. The port is gone when that is who opened it, or the last of the
 * others.
 * @param i (size_t) index of the port
 * @param ctx (u32)
 * @return (void)
 */
static void hang_up(size_t i, u32 ctx) {
    Link* l = &links.p[i];
    if (l->opener == ctx)
        for (size_t k = 0; k < l->others.n; k++)
            port_send(l->others.p[k], WIRE_HANGUP, l->n, S(""));
    for (size_t k = 0; k < l->others.n; k++)
        if (l->others.p[k] == ctx) {
            vec_remove(&l->others, k);
            if (!l->others.n)
                port_send(l->opener, WIRE_HANGUP, l->n, S(""));
            break;
        }
    if (l->opener != ctx && l->others.n)
        return;
    vec_free(&l->others);
    vec_remove(&links, i);
}

/**
 * A context has something for a port.
 * @param p (ExtPeer*)
 * @param m (const ExtWire*)
 * @return (void)
 */
static void port_message(ExtPeer* p, const ExtWire* m) {
    if (native_wire(p, m))
        return;
    for (size_t i = 0; i < links.n; i++) {
        Link* l = &links.p[i];
        if (l->n != m->n || l->e != p->e)
            continue;
        bool in = l->opener == p->id;
        for (size_t k = 0; k < l->others.n && !in; k++)
            in = l->others.p[k] == p->id;
        if (!in)
            return;
        if (m->kind == WIRE_HANGUP)
            hang_up(i, p->id);
        else if (l->opener != p->id)
            port_send(l->opener, WIRE_SAY, l->n, m->body);
        else
            for (size_t k = 0; k < l->others.n; k++)
                port_send(l->others.p[k], WIRE_SAY, l->n, m->body);
        return;
    }
}

/**
 * A context ends: nobody waits for it any longer.
 * @param p (ExtPeer*)
 * @return (void)
 */
void peer_gone(ExtPeer* p) {
    native_peer_gone(p->id);
    for (size_t i = questions.n; i-- > 0;)
        if (i < questions.n && questions.p[i].ctx == p->id)
            answered(i, false, S(""));
    for (size_t i = links.n; i-- > 0;) {
        bool in = links.p[i].opener == p->id;
        for (size_t k = 0; k < links.p[i].others.n; k++)
            in |= links.p[i].others.p[k] == p->id;
        if (in)
            hang_up(i, p->id);
    }
    if (!questions.n)
        vec_free(&questions);
    if (!links.n)
        vec_free(&links);
}

/**
 * Find what carries out a function.
 * @param name (Str)
 * @return (const ExtApiRow*) or NULL
 */
static const ExtApiRow* row_of(Str name) {
    static const ExtApiRow messages[] = {
        {"runtime.sendMessage", 0, true, send_message},
        {"tabs.sendMessage", 0, false, send_message},
        {NULL, 0, false, NULL},
    };
    const ExtApiRow* const all[] = {messages,   api_store, api_base, api_tabs,
                                    api_script, api_net,   api_face, api_native};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        for (const ExtApiRow* r = all[i]; r->name; r++)
            if (str_eq(str_c(r->name), name))
                return r;
    return NULL;
}

/**
 * Carry out a call, if its context may make it.
 * @param from (ExtPeer*)
 * @param m (const ExtWire*)
 * @return (void)
 */
static void do_call(ExtPeer* from, const ExtWire* m) {
    Arena a           = {0};
    ExtCall c         = {.e    = from->e,
                         .from = from,
                         .ctx  = from->id,
                         .n    = (u32)m->n,
                         .name = m->name,
                         .args = json_parse(&a, m->body)};
    const bool native = str_eq(m->name, S("runtime.connectNative"));
    const bool connect =
        native || str_eq(m->name, S("runtime.connect")) || str_eq(m->name, S("tabs.connect"));
    const ExtApiRow* r = connect ? NULL : row_of(m->name);
    const u64 perms    = atomic_load(&c.e->sh->perms);
    if (connect && m->n >> 20 != from->id)
        LOGW("ext", "a port with the number of another context");
    else if (native)
        native_connect(&c, m->n);
    else if (connect) {
        if (from->role != ROLE_SCRIPT || !str_eq(m->name, S("tabs.connect")))
            open_port(&c, m->n);
    } else if (!r)
        call_fail(&c, "'" STR_FMT "' does not exist in this browser.", STR_ARG(m->name));
    else if (from->role == ROLE_SCRIPT && !r->scripts)
        call_fail(&c, "'" STR_FMT "' is not for content scripts.", STR_ARG(m->name));
    else if (r->perm && !(r->perm & perms))
        call_fail(&c, "'" STR_FMT "' needs a permission that this extension does not have.",
                  STR_ARG(m->name));
    else
        r->fn(&c);
    arena_free(&a);
}

/**
 * Take a call, an answer or something for a port.
 * @param from (ExtPeer*) NULL for a script in the world of a page
 * @param m (const ExtWire*)
 * @return (void)
 */
void ext_message(ExtPeer* from, const ExtWire* m) {
    if (m->kind == WIRE_ANSWER) {
        for (size_t i = 0; i < questions.n; i++)
            if (questions.p[i].n == m->n &&
                (!questions.p[i].ctx || (from && questions.p[i].ctx == from->id))) {
                answered(i, str_eq(m->name, S("said")), m->body);
                break;
            }
    } else if (from && m->kind == WIRE_CALL)
        do_call(from, m);
    else if (from && (m->kind == WIRE_SAY || m->kind == WIRE_HANGUP))
        port_message(from, m);
}
