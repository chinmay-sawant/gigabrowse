#include "permissions.h"
#include "sw.h"
#include "image.h"
#include <math.h>

#define ICON_MAX (4u << 20)
#define ICON_WAIT 5000

typedef struct Note {
    WebTarget t;
    u32 id;
    bool wanted;
    Str title, body, lang, tag, icon, image, badge;
    const char* dir;
    f64 when;
    bool renotify, stay;
    i8 silent;
    JSValue data;
    u64 reg;
    JSValue actions;
    bool loading;
    WebOp op;
    NetRequest* r;
    Buf bytes;
} Note;

/**
 * Return a copy that note_free() frees.
 * @param s (Str)
 * @return (Str)
 */
static Str keep(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Tracer of Notification: its data.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void note_trace(JSTracer* t, void* p) {
    js_trace(t, ((Note*)p)->data);
    js_trace(t, ((Note*)p)->actions);
}

/**
 * Finalizer of Notification.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void note_free(JSRuntime* rt, void* p) {
    Note* n    = p;
    Str* all[] = {&n->title, &n->body, &n->lang, &n->tag, &n->icon, &n->image, &n->badge};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        free((char*)all[i]->p);
    buf_free(&n->bytes);
}

WEB_CLASS(Notification, .trace = note_trace, .finalize = note_free);

/**
 * Let go of a notification that will have no more events.
 * @param w (Web*)
 * @param n (Note*)
 * @return (void)
 */
static void note_end(Web* w, Note* n) {
    WebGrants* g = web_grants(w);
    n->id        = 0;
    n->wanted    = false;
    for (size_t i = g->notes.n; i-- > 0;)
        if (g->notes.p[i] == n)
            vec_remove(&g->notes, i);
    web_unkeep(w, n);
}

/**
 * The document goes: what is on the screen stays there.
 * @param w (Web*)
 * @return (void)
 */
void web_notes_free(Web* w) {
    WebGrants* g = web_grants(w);
    while (g->notes.n)
        web_unkeep(w, vec_pop(&g->notes));
}

/**
 * Put a notification on the screen, with its icon if that came.
 * @param w (Web*)
 * @param n (Note*)
 * @return (void)
 */
static void note_show(Web* w, Note* n) {
    if (!n->wanted)
        return;
    JSValue self  = SELF(n);
    Image* im     = n->bytes.n ? image_decode(buf_str(&n->bytes)) : NULL;
    WebNotice out = {.title    = n->title,
                     .body     = n->body,
                     .tag      = n->tag,
                     .silent   = n->silent > 0,
                     .renotify = n->renotify,
                     .stay     = n->stay,
                     .icon     = im && im->nframes ? im->frames[0].s : NULL};
    n->id         = w->page ? page_notify(w->page, &out) : 0;
    if (im)
        image_free(im);
    buf_free(&n->bytes);
    if (!n->id) {
        note_end(w, n);
        web_fire(w, self, S("error"), (EventInit){0});
    }
    HOLD(self);
}

/**
 * The icon is there, or will not come.
 * @param n (Note*)
 * @return (void)
 */
static void icon_end(Note* n) {
    if (!n->loading)
        return;
    n->loading = false;
    n->r       = NULL;
    web_op_remove(&n->op);
}

/**
 * WebOp.kill: drop the request of an icon.
 * @param op (WebOp*)
 * @return (void)
 */
static void icon_kill(WebOp* op) {
    Note* n = (Note*)((char*)op - offsetof(Note, op));
    if (n->r)
        web_fetch_cancel(op->w, n->r);
    n->r       = NULL;
    n->loading = false;
}

/**
 * Collect the icon, up to ICON_MAX.
 * @param ud (void*) Note*
 * @param s (Str)
 * @return (void)
 */
static void icon_data(void* ud, Str s) {
    Note* n = ud;
    if (n->bytes.n + s.n <= ICON_MAX)
        buf_puts(&n->bytes, s);
}

/**
 * The request of an icon ended: show the notification.
 * @param ud (void*) Note*
 * @param err (const char*)
 * @return (void)
 */
static void icon_done(void* ud, const char* err) {
    Note* n      = ud;
    Web* w       = n->op.w;
    JSValue self = SELF(n);
    icon_end(n);
    if (err)
        n->bytes.n = 0;
    web_enter(w);
    note_show(w, n);
    web_leave(w);
    HOLD(self);
}

/**
 * Task: show a notification whose icon takes too long without it.
 * @param w (Web*)
 * @param self (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void icon_late(Web* w, JSValue self, void* ud) {
    Note* n = OP(self);
    if (!n->loading)
        return;
    NetRequest* r = n->r;
    icon_end(n);
    if (r)
        web_fetch_cancel(w, r);
    n->bytes.n = 0;
    note_show(w, n);
}

/**
 * Task: show a new notification, or say that this is not allowed.
 * @param w (Web*)
 * @param self (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void note_begin(Web* w, JSValue self, void* ud) {
    Note* n = OP(self);
    if (!n->wanted)
        return;
    if (web_permission(w, PERM_NOTIFY) != PERM_ALLOW) {
        note_end(w, n);
        web_fire(w, self, S("error"), (EventInit){0});
        return;
    }
    if (!n->icon.n) {
        note_show(w, n);
        return;
    }
    NetFetch f      = {.method = S("GET"),
                       .url    = n->icon,
                       .dest   = S("image"),
                       .mode   = MODE_NO_CORS,
                       .cred   = CRED_INCLUDE};
    NetCallbacks cb = {.ud = n, .data = icon_data, .done = icon_done};
    n->loading      = true;
    web_op_add(w, &n->op, self, icon_kill);
    n->r = web_fetch(w, &f, &cb);
    if (!n->r && n->loading) {
        icon_end(n);
        note_show(w, n);
        return;
    }
    web_post_task(w, icon_late, self, NULL, ICON_WAIT);
}

/**
 * Return the address in a member of the options, resolved; empty when there is none.
 * @param w (Web*)
 * @param v (const WVal*)
 * @return (Str) a copy
 */
static Str address(Web* w, const WVal* v) {
    Buf b = {0};
    Url u;
    if (v->has && v->s.n && web_resolve(w, v->s, &b) && url_parse(buf_str(&b), NULL, &u))
        url_free(&u);
    else
        b.n = 0;
    Str out = keep(b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return out;
}

WEB_CTOR(Notification) {
    const WVal* d = w->a[1].dict;
    if (w->w->worker)
        return web_type_error(w, "Illegal constructor. Use "
                                 "ServiceWorkerRegistration.showNotification() instead.");
#define OPT(m) d[WD_NotificationOptions_##m]
    if (OPT(renotify).b && !OPT(tag).s.n)
        return web_type_error(w, "Notifications which set the renotify flag must specify a "
                                 "non-empty tag.");
    if (OPT(actions).seq.n)
        return web_type_error(w, "Actions are only supported for persistent notifications shown "
                                 "using ServiceWorkerRegistration.showNotification().");
    JSValue data = OPT(data).has ? web_clone(w, w->w, OPT(data).v, NULL, NULL) : JS_NULL;
    if (js_is_exception(data))
        return data;
    Note* n = web_obj_new_ctor(w, sizeof *n);
    if (!n)
        return JS_EXCEPTION;
    static const char* const dirs[] = {"auto", "ltr", "rtl"};
    n->title                        = keep(w->a[0].s);
    n->body                         = keep(OPT(body).s);
    n->lang                         = keep(OPT(lang).s);
    n->tag                          = keep(OPT(tag).s);
    n->icon                         = address(w->w, &OPT(icon));
    n->image                        = address(w->w, &OPT(image));
    n->badge                        = address(w->w, &OPT(badge));
    n->dir                          = dirs[CLAMP(OPT(dir).e, 0, 2)];
    n->when     = OPT(timestamp).has ? (f64)OPT(timestamp).ul : floor(wall_ms());
    n->renotify = OPT(renotify).b;
    n->stay     = OPT(requireInteraction).b;
    n->silent   = OPT(silent).kind == WT_BOOL ? OPT(silent).b : -1;
    n->data     = data;
    n->wanted   = true;
#undef OPT
    if (w->w->page) {
        vec_push(&web_grants(w->w)->notes, n);
        web_keep(w->w, n);
    }
    web_post_task(w->w, note_begin, SELF(n), NULL, 0);
    return SELF(n);
}

/**
 * Read what showNotification() was given.
 * @param w (WCall*)
 * @param out (SwNote*) empty; to be freed with sw_note_free, also after a failure
 * @return (bool) false: threw
 */
static bool note_read(WCall* w, SwNote* out) {
    const WVal* d = w->a[1].dict;
#define OPT(m) d[WD_NotificationOptions_##m]
    if (OPT(renotify).b && !OPT(tag).s.n) {
        web_type_error(w,
                       "Notifications which set the renotify flag must specify a non-empty tag.");
        return false;
    }
    Buf data = {0};
    if (OPT(data).has && !web_value_save(w, OPT(data).v, &data)) {
        buf_free(&data);
        return false;
    }
    *out = (SwNote){.title    = keep(w->a[0].s),
                    .body     = keep(OPT(body).s),
                    .tag      = keep(OPT(tag).s),
                    .lang     = keep(OPT(lang).s),
                    .icon     = address(w->w, &OPT(icon)),
                    .image    = address(w->w, &OPT(image)),
                    .badge    = address(w->w, &OPT(badge)),
                    .data     = keep(data.n ? buf_str(&data) : S("")),
                    .dir      = CLAMP(OPT(dir).e, 0, 2),
                    .silent   = OPT(silent).kind == WT_BOOL ? OPT(silent).b : -1,
                    .when     = OPT(timestamp).has ? (f64)OPT(timestamp).ul : floor(wall_ms()),
                    .renotify = OPT(renotify).b,
                    .stay     = OPT(requireInteraction).b};
#undef OPT
    buf_free(&data);
    return true;
}

WEB_OP(ServiceWorkerRegistration, showNotification) {
    SwCmd* c = sw_cmd(SWC_NOTIFY);
    c->reg   = sw_reg_id(w->this_val);
    c->note  = xcalloc(1, sizeof *c->note);
    if (note_read(w, c->note))
        return sw_ask(w->w, c);
    sw_cmd_free(c);
    return JS_EXCEPTION;
}

WEB_OP(ServiceWorkerRegistration, getNotifications) {
    const WVal* tag = &w->a[0].dict[WD_GetNotificationOptions_tag];
    SwCmd* c        = sw_cmd(SWC_NOTES);
    c->reg          = sw_reg_id(w->this_val);
    c->a            = keep(tag->s);
    return sw_ask(w->w, c);
}

/**
 * Make the Notification object for one that a service worker has shown.
 * @param w (Web*)
 * @param from (const SwNote*)
 * @param reg (u64)
 * @return (JSValue)
 */
JSValue sw_note_object(Web* w, const SwNote* from, u64 reg) {
    static const char* const dirs[] = {"auto", "ltr", "rtl"};
    Note* n                         = web_obj_new(w, WI_Notification, sizeof *n);
    JSValue self                    = SELF(n);
    n->title                        = keep(from->title);
    n->body                         = keep(from->body);
    n->lang                         = keep(from->lang);
    n->tag                          = keep(from->tag);
    n->icon                         = keep(from->icon);
    n->image                        = keep(from->image);
    n->badge                        = keep(from->badge);
    n->dir                          = dirs[from->dir];
    n->when                         = from->when;
    n->renotify                     = from->renotify;
    n->stay                         = from->stay;
    n->silent                       = (i8)from->silent;
    n->id                           = from->id;
    n->reg                          = reg;
    n->data                         = JS_NULL;
    JSValue data                    = from->data.n ? web_value_load(w, from->data) : JS_NULL;
    if (js_is_exception(data))
        js_take_exception(w->cx);
    else
        n->data = data;
    return self;
}

/**
 * Return an array of the notifications that the host tells of.
 * @param w (Web*)
 * @param t (const SwTell*)
 * @return (JSValue)
 */
JSValue sw_note_objects(Web* w, const SwTell* t) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < t->notes.n; i++)
        js_array_push(w->cx, a, sw_note_object(w, &t->notes.p[i], t->event));
    return a;
}

/**
 * Tell whether a notification is one of this document.
 * @param w (const Web*)
 * @param id (u32)
 * @return (bool)
 */
bool web_has_notice(const Web* w, u32 id) {
    bool has = false;
    for (size_t i = 0; w->grants && i < w->grants->notes.n; i++)
        has |= w->grants->notes.p[i]->id == id;
    return has;
}

/**
 * Something happened to a notification that a page of the tab showed.
 * @param w (Web*)
 * @param id (u32)
 * @param e (NoticeEvent)
 * @return (void)
 */
void web_noticed(Web* w, u32 id, NoticeEvent e) {
    static const char* const types[] = {[NOTICE_SHOWN]   = "show",
                                        [NOTICE_FAILED]  = "error",
                                        [NOTICE_CLICKED] = "click",
                                        [NOTICE_CLOSED]  = "close"};
    const WebGrants* g               = w->grants;
    for (size_t i = 0; g && i < g->notes.n; i++) {
        Note* n = g->notes.p[i];
        if (n->id != id)
            continue;
        JSValue self = SELF(n);
        web_enter(w);
        if (e == NOTICE_FAILED || e == NOTICE_CLOSED)
            note_end(w, n);
        web_fire(w, self, str_c(types[e]), (EventInit){.cancelable = e == NOTICE_CLICKED});
        web_leave(w);
        HOLD(self);
        return;
    }
}

/**
 * Return the permission as script names it.
 * @param w (Web*)
 * @return (Str)
 */
static Str permission_name(Web* w) {
    PermState s = web_permission(w, PERM_NOTIFY);
    return s == PERM_ALLOW ? S("granted") : s == PERM_ASK ? S("default") : S("denied");
}

WEB_GET(Notification, permission) { return web_str(w->w, permission_name(w->w)); }

WEB_GET(Notification, maxActions) { return js_int(0); }

/**
 * WebAskFn of requestPermission(): [promise, callback].
 * @param w (Web*)
 * @param data (JSValue)
 * @param granted (u32)
 * @return (void)
 */
static void note_answer(Web* w, JSValue data, u32 granted) {
    JSValue name = web_str(w, permission_name(w)), fn = js_get_index(w->cx, data, 1);
    if (js_is_function(fn))
        web_call_report(w, fn, JS_UNDEFINED, 1, &name);
    if (!w->dead)
        js_resolve(w->cx, js_get_index(w->cx, data, 0), name);
}

WEB_OP(Notification, requestPermission) {
    JSValue pair[2] = {js_promise_new(w->cx), w->argc && w->a[0].has ? w->a[0].v : JS_NULL};
    web_ask(w->w, PERM_BIT(PERM_NOTIFY), note_answer, js_array(w->cx, pair, 2));
    return pair[0];
}

#define NOTE ((Note*)w->self)

WEB_OP(Notification, close) {
    Note* n = NOTE;
    if (n->reg) {
        SwCmd* c    = sw_cmd(SWC_NOTE_CLOSE);
        c->reg      = n->reg;
        c->note     = xcalloc(1, sizeof *c->note);
        c->note->id = n->id;
        sw_post(w->w, c);
        return JS_UNDEFINED;
    }
    if (!n->wanted)
        return JS_UNDEFINED;
    if (n->id && w->w->page)
        page_notify_close(w->w->page, n->id);
    else
        note_end(w->w, n);
    return JS_UNDEFINED;
}

WEB_GET(Notification, title) { return web_str(w->w, NOTE->title); }

WEB_GET(Notification, dir) { return web_str(w->w, str_c(NOTE->dir)); }

WEB_GET(Notification, lang) { return web_str(w->w, NOTE->lang); }

WEB_GET(Notification, body) { return web_str(w->w, NOTE->body); }

WEB_GET(Notification, tag) { return web_str(w->w, NOTE->tag); }

WEB_GET(Notification, icon) { return web_str(w->w, NOTE->icon); }

WEB_GET(Notification, image) { return web_str(w->w, NOTE->image); }

WEB_GET(Notification, badge) { return web_str(w->w, NOTE->badge); }

WEB_GET(Notification, timestamp) { return js_number(NOTE->when); }

WEB_GET(Notification, renotify) { return js_bool(NOTE->renotify); }

WEB_GET(Notification, silent) { return NOTE->silent < 0 ? JS_NULL : js_bool(NOTE->silent); }

WEB_GET(Notification, requireInteraction) { return js_bool(NOTE->stay); }

WEB_GET(Notification, data) { return NOTE->data; }

WEB_GET(Notification, actions) {
    if (!NOTE->actions)
        NOTE->actions = web_frozen(w->w, js_array(w->cx, NULL, 0));
    return NOTE->actions;
}
