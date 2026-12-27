#include "dev_far.h"
#include "os.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct Known {
    int tab;
    char *url, *title;
} Known;

typedef struct Waiting {
    int tab, n;
} Waiting;

static VEC(Known) known;
static VEC(Waiting) g_waiting;

/**
 * Append the id of a target.
 * @param kind (DevKind)
 * @param tab (int) Tab.id
 * @param out (Buf*)
 * @return (void)
 */
void dev_target_id(DevKind kind, int tab, Buf* out) {
    buf_printf(out, "%c%031X", kind == DEV_TAB ? 'A' : 'B', (u32)tab);
}

/**
 * Read the id of a target.
 * @param id (Str)
 * @param kind (DevKind*)
 * @return (Tab*) or NULL
 */
static Tab* target_of(Str id, DevKind* kind) {
    if (id.n != 32 || (id.p[0] != 'A' && id.p[0] != 'B'))
        return NULL;
    char z[33];
    memcpy(z, id.p, 32);
    z[32]  = 0;
    *kind  = z[0] == 'A' ? DEV_TAB : DEV_TARGET;
    Tab* t = dev_tab((int)strtoul(z + 24, NULL, 16));
    return t && !(t->win->owner->prof.incognito && !t->win->owner->context) ? t : NULL;
}

/**
 * Tell whether some tool is attached to a target.
 * @param kind (DevKind)
 * @param tab (int)
 * @return (bool)
 */
static bool attached(DevKind kind, int tab) {
    EACH_SESSION(s)
    if (s->kind == kind && s->tab == tab && !s->client->ours)
        return true;
    return false;
}

/**
 * Append a TargetInfo.
 * @param kind (DevKind)
 * @param t (const Tab*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_info(DevKind kind, const Tab* t, Buf* out) {
    Buf id = {0}, context = {0}, from = {0};
    dev_target_id(kind, t->id, &id);
    dev_context_id(t->win->owner->context, &context);
    dev_put(out,
            "{'targetId':%s,'type':%z,'title':%z,'url':%s,'attached':%b,'canAccessOpener':%b,"
            "'browserContextId':%s",
            buf_str(&id), kind == DEV_TAB ? "tab" : "page", t->title ? t->title : "", tab_url(t),
            attached(kind, t->id), t->page && page_opener(t->page), buf_str(&context));
    if (t->from) {
        dev_target_id(kind, t->from, &from);
        dev_put(out, ",'openerId':%s,'openerFrameId':%s", buf_str(&from), buf_str(&from));
    }
    buf_putc(out, '}');
    buf_free(&id);
    buf_free(&context);
    buf_free(&from);
}

/**
 * Tell whether a session wants targets of a kind. Its filter holds the letters of the types that
 * are left out: t for tab, p for page.
 * @param s (const DevSession*)
 * @param kind (DevKind)
 * @return (bool)
 */
static bool wanted(const DevSession* s, DevKind kind) {
    return !strchr(s->filter, kind == DEV_TAB ? 't' : 'p');
}

/**
 * Read a TargetFilter: the first entry that fits a type decides about it.
 * @param f (const Json*) NULL: the usual one, which leaves tabs and the browser out
 * @return (const char*) static, for DevSession.filter
 */
static const char* read_filter(const Json* f) {
    static const char* const types[] = {"tab", "page", "browser"};
    static const char* const names[] = {"", "t", "p", "tp", "b", "tb", "pb", "tpb"};
    bool out[3]                      = {true, false, true};
    for (int i = 0; f && i < 3; i++) {
        const Json* e = f->child;
        while (e && json_text(e, "type").n && !str_eq(json_text(e, "type"), str_c(types[i])))
            e = e->next;
        out[i] = !e || json_true(e, "exclude");
    }
    return names[out[0] | out[1] << 1 | out[2] << 2];
}

/**
 * Tell whether the first document of a tab waits for its tools.
 * @param tab (int)
 * @return (bool)
 */
bool dev_waiting(int tab) {
    for (size_t i = 0; i < g_waiting.n; i++)
        if (g_waiting.p[i].tab == tab)
            return true;
    return false;
}

/**
 * A tool lets a tab go on, or is gone. Once all have, its document is asked for.
 * @param tab (int)
 * @return (void)
 */
void dev_wait_over(int tab) {
    for (size_t i = g_waiting.n; i-- > 0;)
        if (g_waiting.p[i].tab == tab && --g_waiting.p[i].n <= 0) {
            vec_remove(&g_waiting, i);
            dev_net_release(tab);
        }
}

/**
 * Have the first document of a new tab wait for one more session.
 * @param tab (int)
 * @return (void)
 */
static void wait_more(int tab) {
    for (size_t i = 0; i < g_waiting.n; i++)
        if (g_waiting.p[i].tab == tab) {
            g_waiting.p[i].n++;
            return;
        }
    vec_push(&g_waiting, (Waiting){tab, 1});
}

/**
 * Give a session a name that nobody can guess.
 * @param s (DevSession*)
 * @return (void)
 */
static void name_session(DevSession* s) {
    u8 raw[16];
    os_random(raw, sizeof raw);
    for (int i = 0; i < 16; i++)
        snprintf(s->id + 2 * i, 3, "%02X", raw[i]);
}

/**
 * Make a session about a target and tell the one that asked for it.
 * @param by (DevSession*)
 * @param kind (DevKind)
 * @param t (Tab*)
 * @param halt (bool) the tab is new, and waits until the tool has prepared it
 * @return (DevSession*)
 */
static DevSession* attach(DevSession* by, DevKind kind, Tab* t, bool halt) {
    if (halt && kind == DEV_TARGET)
        wait_more(t->id);
    PG(tab_ensure(t));
    DevSession* s = xcalloc(1, sizeof *s);
    s->serial     = ++dev.serials;
    s->client     = by->client;
    s->kind       = kind;
    s->tab        = t->id;
    s->filter     = "t";
    dev_dom_join(s);
    name_session(s);
    vec_push(&by->client->sessions, s);
    dev_far_touch(t->id);
    if (t->page && !app.in_page)
        tab_see(t);
    Buf b = {0};
    dev_put(&b, "{'sessionId':%z,'waitingForDebugger':%b,'targetInfo':", s->id, halt);
    put_info(kind, t, &b);
    buf_putc(&b, '}');
    dev_emit_to(by, "Target.attachedToTarget", buf_str(&b));
    buf_free(&b);
    return s;
}

/**
 * Tell whether a session has attached its tool to a target already.
 * @param by (const DevSession*)
 * @param kind (DevKind)
 * @param tab (int)
 * @return (bool)
 */
static bool has_attached(const DevSession* by, DevKind kind, int tab) {
    for (size_t i = 0; i < by->client->sessions.n; i++) {
        const DevSession* s = by->client->sessions.p[i];
        if (s->kind == kind && s->tab == tab && s->id[0])
            return true;
    }
    return false;
}

/**
 * Attach a session that wants that to what is new for it.
 * @param s (DevSession*)
 * @param t (Tab*)
 * @param fresh (bool) it has just been made
 * @return (void)
 */
static void attach_new(DevSession* s, Tab* t, bool fresh) {
    const bool halt = s->halt && (fresh || s->kind == DEV_TAB);
    if (!s->attach || (s->kind != DEV_BROWSER && s->tab != t->id))
        return;
    if (s->kind == DEV_BROWSER && wanted(s, DEV_TAB) && !has_attached(s, DEV_TAB, t->id))
        attach(s, DEV_TAB, t, halt);
    if (s->kind != DEV_TARGET && wanted(s, DEV_TARGET) && !has_attached(s, DEV_TARGET, t->id))
        attach(s, DEV_TARGET, t, halt && (fresh || dev_waiting(t->id)));
}

/**
 * Send an event with the TargetInfo of a tab to who wants to discover targets.
 * @param only (DevSession*) NULL: all
 * @param method (const char*)
 * @param t (const Tab*)
 * @return (void)
 */
static void tell_info(DevSession* only, const char* method, const Tab* t) {
    EACH_SESSION(s)
    if (s->discover && (!only || s == only))
        for (DevKind k = DEV_TAB; k <= DEV_TARGET; k++) {
            if (!wanted(s, k) && !only)
                continue;
            Buf b = {0};
            buf_puts(&b, S("{\"targetInfo\":"));
            put_info(k, t, &b);
            buf_putc(&b, '}');
            dev_emit_to(s, method, buf_str(&b));
            buf_free(&b);
        }
}

/**
 * Tell tools about a tab they do not know yet.
 * @param t (Tab*)
 * @param fresh (bool) it has just been made, and has no document
 * @return (void)
 */
void dev_target_new(Tab* t, bool fresh) {
    vec_push(&known, (Known){t->id, str_dupz(tab_url(t)), str_dupz(str_c(t->title))});
    tell_info(NULL, "Target.targetCreated", t);
    for (size_t c = 0; c < dev.clients.n; c++)
        for (size_t i = 0; i < dev.clients.p[c]->sessions.n; i++)
            attach_new(dev.clients.p[c]->sessions.p[i], t, fresh);
}

/**
 * A tab is made: tools that want to know of it at once are told before it loads anything.
 * @param t (Tab*)
 * @return (void)
 */
void dev_tab_new(Tab* t) {
    bool any = false;
    EACH_SESSION(s)
    any |= !s->client->ours && (s->discover || (s->attach && s->kind == DEV_BROWSER));
    if (any && dev_may_see(t))
        dev_target_new(t, true);
}

/**
 * Tell tools that a tab has another title or address, if it has.
 * @param t (Tab*)
 * @return (void)
 */
void dev_target_changed(Tab* t) {
    for (size_t i = 0; i < known.n; i++) {
        Known* k = &known.p[i];
        if (k->tab != t->id)
            continue;
        if (str_eq(tab_url(t), str_c(k->url)) && str_eq(str_c(t->title), str_c(k->title)))
            return;
        set_z(&k->url, tab_url(t));
        set_z(&k->title, str_c(t->title));
        tell_info(NULL, "Target.targetInfoChanged", t);
        return;
    }
    dev_target_new(t, false);
}

/**
 * End a session, telling who made it.
 * @param s (DevSession*)
 * @return (void)
 */
static void detach(DevSession* s) {
    DevClient* c = s->client;
    if (s == c->sessions.p[0])
        return;
    Buf b = {0}, id = {0};
    dev_target_id(s->kind, s->tab, &id);
    dev_put(&b, "{'sessionId':%z,'targetId':%s}", s->id, buf_str(&id));
    s->on = 0;
    for (size_t i = 0; i < c->sessions.n; i++)
        if (c->sessions.p[i]->kind < s->kind &&
            (!c->sessions.p[i]->tab || c->sessions.p[i]->tab == s->tab)) {
            dev_emit_to(c->sessions.p[i], "Target.detachedFromTarget", buf_str(&b));
            break;
        }
    buf_free(&b);
    buf_free(&id);
    for (size_t i = 0; i < c->sessions.n; i++)
        if (c->sessions.p[i] == s)
            vec_remove(&c->sessions, i);
    dev_session_end(s);
}

/**
 * Tell tools that a tab is gone, and end their sessions about it.
 * @param tab (int) Tab.id
 * @return (void)
 */
void dev_target_gone(int tab) {
    bool was = false;
    for (size_t i = known.n; i-- > 0;)
        if (known.p[i].tab == tab) {
            free(known.p[i].url);
            free(known.p[i].title);
            vec_remove(&known, i);
            was = true;
        }
    for (size_t c = 0; c < dev.clients.n; c++)
        for (size_t i = dev.clients.p[c]->sessions.n; i-- > 1;)
            if (dev.clients.p[c]->sessions.p[i]->tab == tab)
                detach(dev.clients.p[c]->sessions.p[i]);
    EACH_SESSION(s)
    if (was && s->discover)
        for (DevKind k = DEV_TAB; k <= DEV_TARGET; k++) {
            Buf b = {0}, id = {0};
            dev_target_id(k, tab, &id);
            dev_put(&b, "{'targetId':%s}", buf_str(&id));
            if (wanted(s, k))
                dev_emit_to(s, "Target.targetDestroyed", buf_str(&b));
            buf_free(&b);
            buf_free(&id);
        }
}

/**
 * Find tabs that are new, have changed or are gone, and tell tools.
 * @return (void)
 */
static void look(void) {
    EACH_APP(a)
    for (size_t i = 0; i < a->wins.n; i++)
        for (size_t k = 0; i < a->wins.n && k < a->wins.p[i]->tabs.n; k++)
            if (dev_may_see(a->wins.p[i]->tabs.p[k]))
                dev_target_changed(a->wins.p[i]->tabs.p[k]);
    for (size_t i = known.n; i-- > 0;)
        if (i < known.n && !dev_tab(known.p[i].tab))
            dev_target_gone(known.p[i].tab);
}

/**
 * Keep the tools that asked for it up to date about tabs.
 * @return (void)
 */
void dev_targets_look(void) {
    bool any = false;
    EACH_SESSION(s)
    any |= s->discover || (s->attach && s->kind == DEV_BROWSER);
    if (any)
        look();
}

/**
 * Append a TargetInfo of the browser itself.
 * @param out (Buf*)
 * @return (void)
 */
static void put_browser(Buf* out) {
    dev_put(out, "{'targetId':'browser','type':'browser','title':'','url':'','attached':true,"
                 "'canAccessOpener':false}");
}

/**
 * Target.getTargets.
 * @param c (DevCall*)
 * @return (void)
 */
static void get_targets(DevCall* c) {
    int n         = 0;
    const char* f = read_filter(json_get(c->p, "filter"));
    buf_puts(&c->out, S("{\"targetInfos\":["));
    if (!strchr(f, 'b') && n++ == 0)
        put_browser(&c->out);
    EACH_APP(a)
    for (size_t i = 0; i < a->wins.n; i++)
        for (size_t k = 0; k < a->wins.p[i]->tabs.n; k++)
            for (DevKind kind = DEV_TAB; kind <= DEV_TARGET; kind++)
                if (dev_may_see(a->wins.p[i]->tabs.p[k]) &&
                    !strchr(f, kind == DEV_TAB ? 't' : 'p')) {
                    if (n++)
                        buf_putc(&c->out, ',');
                    put_info(kind, a->wins.p[i]->tabs.p[k], &c->out);
                }
    buf_puts(&c->out, S("]}"));
}

/**
 * Target.setDiscoverTargets: tell of all there are, and of what comes.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_discover(DevCall* c) {
    c->s->discover = false;
    if (!json_true(c->p, "discover"))
        return;
    look();
    const char* before = c->s->filter;
    c->s->discover     = true;
    c->s->filter       = read_filter(json_get(c->p, "filter"));
    for (size_t i = 0; i < known.n; i++) {
        Tab* t = dev_tab(known.p[i].tab);
        for (DevKind k = DEV_TAB; t && k <= DEV_TARGET; k++)
            if (wanted(c->s, k)) {
                Buf b = {0};
                buf_puts(&b, S("{\"targetInfo\":"));
                put_info(k, t, &b);
                buf_putc(&b, '}');
                dev_emit_to(c->s, "Target.targetCreated", buf_str(&b));
                buf_free(&b);
            }
    }
    if (!strchr(c->s->filter, 'b')) {
        Buf b = {0};
        buf_puts(&b, S("{\"targetInfo\":"));
        put_browser(&b);
        buf_putc(&b, '}');
        dev_emit_to(c->s, "Target.targetCreated", buf_str(&b));
        buf_free(&b);
    }
    if (c->s->attach)
        c->s->filter = before;
}

/**
 * Target.setAutoAttach: attach to all there are, and to what comes.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_attach(DevCall* c) {
    c->s->attach = json_true(c->p, "autoAttach");
    if (!c->s->attach)
        return;
    c->s->filter = read_filter(json_get(c->p, "filter"));
    c->s->halt   = json_true(c->p, "waitForDebuggerOnStart");
    if (c->t) {
        attach_new(c->s, c->t, false);
        return;
    }
    dev_targets_look();
    for (size_t i = 0; i < known.n; i++) {
        Tab* t = dev_tab(known.p[i].tab);
        if (t)
            attach_new(c->s, t, false);
    }
}

/**
 * Find the target that a call names; the call fails when there is none.
 * @param c (DevCall*)
 * @param kind (DevKind*)
 * @return (Tab*)
 */
static Tab* named(DevCall* c, DevKind* kind) {
    Tab* t = target_of(json_text(c->p, "targetId"), kind);
    if (!t)
        dev_fail(c, "No target with given id found");
    return t;
}

/**
 * Target.attachToTarget.
 * @param c (DevCall*)
 * @return (void)
 */
static void attach_to(DevCall* c) {
    DevKind kind;
    Tab* t = named(c, &kind);
    if (t && !json_true(c->p, "flatten"))
        dev_fail(c, "Only flat sessions are supported: pass flatten");
    else if (t)
        dev_put(&c->out, "{'sessionId':%z}", attach(c->s, kind, t, false)->id);
}

/**
 * Target.detachFromTarget.
 * @param c (DevCall*)
 * @return (void)
 */
static void detach_from(DevCall* c) {
    Str id = json_text(c->p, "sessionId");
    for (size_t i = 1; i < c->s->client->sessions.n; i++)
        if (str_eq(str_c(c->s->client->sessions.p[i]->id), id) &&
            c->s->client->sessions.p[i] != c->s) {
            detach(c->s->client->sessions.p[i]);
            return;
        }
    dev_fail(c, "No session with given id");
}

/**
 * Tell whether a tool may send a tab to an address: pages of the browser itself are not for tools.
 * @param u (const Url*)
 * @return (bool)
 */
bool dev_may_open(const Url* u) {
    return !str_eq(u->scheme, S("javascript")) &&
           (!str_eq(u->scheme, S("about")) || str_starts(u->href, S("about:blank")));
}

enum { BLANK_MS = 200 };

/**
 * Target.createTarget: a new tab.
 * @param c (DevCall*)
 * @return (void)
 */
static void create_target(DevCall* c) {
    Str url = json_text(c->p, "url");
    if (!url.n)
        url = S("about:blank");
    App* a = dev_context_of(c);
    if (!a)
        return;
    KEEP_APP;
    app_enter(a);
    Win* w = a->front && a->front->owner == a ? a->front : a->wins.n ? a->wins.p[0] : NULL;
    if (!w)
        w = win_new(NULL, false);
    Url u;
    if (!url_parse(url, NULL, &u)) {
        dev_fail(c, "Cannot navigate to invalid URL");
        return;
    }
    const bool may = dev_may_open(&u), blank = str_eq(u.href, S("about:blank"));
    Tab* t = may ? win_open(w, u.href, !json_true(c->p, "background"), -1) : NULL;
    url_free(&u);
    if (!t) {
        dev_fail(c, may ? "Failed to open a new tab" : "This address is not for tools");
        return;
    }
    PG(tab_ensure(t));
    if (blank && t->page)
        PG(page_run(t->page, BLANK_MS));
    dev_targets_look();
    Buf id = {0};
    dev_target_id(json_true(c->p, "forTab") ? DEV_TAB : DEV_TARGET, t->id, &id);
    dev_put(&c->out, "{'targetId':%s}", buf_str(&id));
    buf_free(&id);
}

/**
 * Target.closeTarget.
 * @param c (DevCall*)
 * @return (void)
 */
static void close_target(DevCall* c) {
    DevKind kind;
    Tab* t = named(c, &kind);
    if (!t)
        return;
    buf_puts(&c->out, S("{\"success\":true}"));
    int id = t->id;
    win_close_tab(t->win, tabs_find(t->win, t));
    dev_target_gone(id);
}

/**
 * Target.activateTarget.
 * @param c (DevCall*)
 * @return (void)
 */
static void activate_target(DevCall* c) {
    DevKind kind;
    Tab* t = named(c, &kind);
    if (t)
        win_select_tab(t->win, t);
}

/**
 * Target.getTargetInfo.
 * @param c (DevCall*)
 * @return (void)
 */
static void target_info(DevCall* c) {
    DevKind kind = DEV_TARGET;
    Tab* t       = json_get(c->p, "targetId") ? named(c, &kind) : c->t;
    buf_puts(&c->out, S("{\"targetInfo\":"));
    if (t)
        put_info(kind, t, &c->out);
    else
        buf_puts(&c->out, S("{\"targetId\":\"browser\",\"type\":\"browser\",\"title\":\"\",\"url\":"
                            "\"\",\"attached\":true,\"canAccessOpener\":false}"));
    buf_putc(&c->out, '}');
}

/**
 * Browser.getVersion.
 * @param c (DevCall*)
 * @return (void)
 */
static void version(DevCall* c) {
    dev_put(&c->out,
            "{'protocolVersion':'1.3','product':%z,'revision':'','userAgent':%z,'jsVersion':''}",
            "Chrome/" NET_UA_VERSION ".0.0.0", net_default_user_agent());
}

/**
 * Browser.close.
 * @param c (DevCall*)
 * @return (void)
 */
static void close_browser(DevCall* c) {
    if (c->s->client->ours)
        dev_fail(c, "Not for the inspector");
    else
        plat_quit();
}

/**
 * Browser.getWindowForTarget.
 * @param c (DevCall*)
 * @return (void)
 */
static void window_of(DevCall* c) {
    DevKind kind;
    Tab* t = json_get(c->p, "targetId") ? named(c, &kind) : c->t;
    if (t)
        dev_put(&c->out,
                "{'windowId':1,'bounds':{'left':0,'top':0,'width':%d,'height':%d,'windowState':"
                "'normal'}}",
                (int)t->win->w, (int)t->win->h);
    else if (!c->err.n)
        dev_fail(c, "No target");
}

/**
 * Runtime.runIfWaitingForDebugger.
 * @param c (DevCall*)
 * @return (void)
 */
static void go_on(DevCall* c) {
    if (c->t)
        dev_wait_over(c->t->id);
}

/**
 * Browser.setWindowBounds: windows are the user's. Tools give pages a size of their own.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_bounds(DevCall* c) { UNUSED(c); }

/**
 * Browser.getWindowBounds.
 * @param c (DevCall*)
 * @return (void)
 */
static void get_bounds(DevCall* c) {
    const Win* w = c->t ? c->t->win : app_home()->front;
    dev_put(&c->out, "{'bounds':{'left':0,'top':0,'width':%d,'height':%d,'windowState':'normal'}}",
            w ? (int)w->w : 0, w ? (int)w->h : 0);
}

/**
 * Target.attachToBrowserTarget: one more session about the browser.
 * @param c (DevCall*)
 * @return (void)
 */
static void attach_browser(DevCall* c) {
    DevSession* s = xcalloc(1, sizeof *s);
    s->serial     = ++dev.serials;
    s->client     = c->s->client;
    s->kind       = DEV_BROWSER;
    s->filter     = "t";
    dev_dom_join(s);
    name_session(s);
    vec_push(&c->s->client->sessions, s);
    dev_put(&c->out, "{'sessionId':%z}", s->id);
}

const DevMethod dev_target_methods[] = {{"Target.getTargets", get_targets},
                                        {"Target.setDiscoverTargets", set_discover},
                                        {"Target.setAutoAttach", set_attach},
                                        {"Target.attachToTarget", attach_to},
                                        {"Target.detachFromTarget", detach_from},
                                        {"Target.createTarget", create_target},
                                        {"Target.closeTarget", close_target},
                                        {"Target.activateTarget", activate_target},
                                        {"Target.getTargetInfo", target_info},
                                        {"Browser.setWindowBounds", set_bounds},
                                        {"Runtime.runIfWaitingForDebugger", go_on},
                                        {"Browser.getVersion", version},
                                        {"Browser.close", close_browser},
                                        {"Browser.getWindowForTarget", window_of},
                                        {"Browser.getWindowBounds", get_bounds},
                                        {"Target.attachToBrowserTarget", attach_browser},
                                        {0}};
