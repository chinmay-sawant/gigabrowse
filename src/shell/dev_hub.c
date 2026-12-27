#include "dev_far.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { EARLY_MAX = 200 };

/**
 * Tell whether the page of a tab may be inspected: those of the browser itself may not, nor what
 * is in a space that is shut.
 * @param t (const Tab*)
 * @return (bool)
 */
bool dev_can(const Tab* t) {
    Str url = str_c(t->url);
    if (t->reader || t->print || t->leaving || !t->win || (!t->fav && space_shut(t->space)))
        return false;
    return !str_starts(url, S("about:")) || str_starts(url, S("about:blank")) || t->failed;
}

/**
 * Tell whether tools may see a tab. One in a private window is seen by our inspector only, after
 * the user has opened that on it.
 * @param t (const Tab*)
 * @return (bool)
 */
bool dev_may_see(const Tab* t) {
    if (!t->win || t->win->owner == app_home() || t->win->owner->context)
        return dev_can(t);
    EACH_SESSION(s)
    if (s->client->ours && s->tab == t->id)
        return dev_can(t);
    return false;
}

/**
 * Tell whether a tool looks at a tab.
 * @param t (const Tab*)
 * @return (bool)
 */
bool dev_holds(const Tab* t) {
    EACH_SESSION(s)
    if (s->tab == t->id)
        return true;
    return false;
}

/**
 * Tell whether another program looks at a tab: to its page it is then in front all the time.
 * @param t (const Tab*)
 * @return (bool)
 */
bool dev_drives(const Tab* t) {
    EACH_SESSION(s)
    if (s->tab == t->id && !s->client->ours)
        return true;
    return false;
}

/**
 * List the tabs that some tool may see.
 * @param out (DevTabs*) empty; to be freed
 * @return (void)
 */
void dev_tabs(DevTabs* out) {
    EACH_APP(a)
    for (size_t i = 0; i < a->wins.n; i++)
        for (size_t k = 0; k < a->wins.p[i]->tabs.n; k++)
            if (dev_may_see(a->wins.p[i]->tabs.p[k]))
                vec_push(out, a->wins.p[i]->tabs.p[k]);
}

/**
 * Tell whether a tool looks at the tab that a page is the page of.
 * @param p (const Page*)
 * @return (bool)
 */
bool dev_wanted(const Page* p) {
    const Tab* t = dev.on ? dev_tab_of(p) : NULL;
    return t && dev_holds(t);
}

/**
 * DocumentHooks: something happened to a document. Those in renderers are told of by these.
 * @param b (Browser*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param url (Str)
 * @return (void)
 */
void dev_watch(Browser* b, Page* p, DocPhase phase, u32 doc, Str url) {
    UNUSED(b);
    Buf id = {0};
    Tab* t;
    if (!dev.on)
        return;
    if (page_is_far(page_top(p))) {
        t = phase == DOC_GOING ? dev_tab_of(p) : NULL;
        if (t) {
            dev_target_id(DEV_TARGET, t->id, &id);
            dev_say_going(t->id, buf_str(&id), url);
            buf_free(&id);
        }
        return;
    }
    t = phase == DOC_STARTED && !page_parent(p) ? dev_tab_of(p) : NULL;
    if (t)
        dev_far_over(t);
    dev_phase(p, phase, doc, url);
}

/**
 * NetTap: a request is on its way.
 * @param b (Browser*)
 * @param q (NetTap*)
 * @return (void)
 */
void dev_tap(Browser* b, NetTap* q) {
    if (!dev.on || !q->from)
        return;
    Page* p = browser_page(b, q->from);
    Tab* t  = p ? dev_tab_of(p) : NULL;
    if (t)
        dev_net_tap(t, p, q);
}

typedef struct Early {
    int tab, level, line;
    u32 doc;
    f64 when;
    char *text, *file;
} Early;

static VEC(Early) early;

/**
 * Forget one of these texts.
 * @param i (size_t)
 * @return (void)
 */
static void early_drop(size_t i) {
    free(early.p[i].text);
    free(early.p[i].file);
    vec_remove(&early, i);
}

/**
 * Forget what was kept of a tab.
 * @param tab (int) 0: of all
 * @return (void)
 */
static void early_forget(int tab) {
    for (size_t i = early.n; i-- > 0;)
        if (!tab || early.p[i].tab == tab)
            early_drop(i);
    if (!early.n)
        vec_free(&early);
}

/**
 * Tell a session that has just begun to listen what its page wrote before.
 * @param s (DevSession*)
 * @param t (const Tab*)
 * @param ctx (int) the context of the page
 * @return (void)
 */
void dev_early(DevSession* s, const Tab* t, int ctx) {
    static const char* const kinds[] = {"log", "info", "warning", "error", "debug"};
    for (size_t i = 0; i < early.n; i++) {
        const Early* e = &early.p[i];
        if (e->tab != t->id || e->doc != page_document_id(t->page))
            continue;
        Buf b = {0};
        dev_put(&b,
                "{'type':%z,'args':[{'type':'string','value':%z}],'executionContextId':%d,"
                "'timestamp':%f,'stackTrace':{'callFrames':[{'functionName':'','scriptId':'0',"
                "'url':%z,'lineNumber':%d,'columnNumber':0}]}}",
                kinds[CLAMP(e->level, 0, 4)], e->text, ctx, e->when, e->file, MAX(e->line - 1, 0));
        dev_emit_to(s, "Runtime.consoleAPICalled", buf_str(&b));
        buf_free(&b);
    }
}

/**
 * PageHost: the browser itself has something to say about a page.
 * @param t (Tab*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
void dev_log(Tab* t, int level, Str text, Str file, int line) {
    static const char* const levels[] = {"info", "info", "warning", "error", "verbose"};
    bool said                         = dev.said;
    dev.said                          = false;
    if (t->page) {
        if (early.n >= EARLY_MAX)
            early_drop(0);
        vec_push(&early, (Early){.tab   = t->id,
                                 .level = level,
                                 .line  = line,
                                 .doc   = page_document_id(t->page),
                                 .when  = wall_ms(),
                                 .text  = str_dupz(str_cut(text, 1000)),
                                 .file  = str_dupz(str_cut(file, 300))});
    }
    if (!dev.on || said || !dev_wants(t->id, DEV_LOG))
        return;
    Buf b = {0};
    dev_put(&b,
            "{'entry':{'source':'security','level':%z,'text':%s,'timestamp':%f,'url':%s,"
            "'lineNumber':%d}}",
            levels[CLAMP(level, 0, 4)], text, wall_ms(), file, MAX(line - 1, 0));
    dev_emit(t->id, DEV_LOG, "Log.entryAdded", buf_str(&b));
    buf_free(&b);
}

/**
 * A tab closes, or loses its page: its sessions end.
 * @param t (Tab*)
 * @return (void)
 */
void dev_tab_gone(Tab* t) {
    early_forget(t->id);
    if (!dev.on)
        return;
    inspect_gone(t->id);
    if (dev_debug_stopped())
        dev_debug_leave();
    dev_far_over(t);
    dev_target_gone(t->id);
    for (size_t i = dev.docs.n; i-- > 0;)
        if (i < dev.docs.n && dev.docs.p[i].tab == t->id)
            dev_doc_gone(dev.docs.p[i].page, dev.docs.p[i].doc);
    dev_net_drop(t->id);
}

/**
 * Do what tools wait for.
 * @param now (f64)
 * @return (f64) when to be called again
 */
f64 dev_pump(f64 now) {
    dev_serve_pump();
    if (!dev.depth)
        inspect_bury();
    if (!dev.on)
        return INFINITY;
    dev_debug_pump();
    dev_far_pump();
    dev_targets_look();
    dev_store_turn();
    dev_bury();
    return MIN(now + 250, dev_net_turn());
}

/**
 * Tell whether a page stands still until a tool lets it go on.
 * @return (bool)
 */
bool dev_waits(void) { return dev_debug_stopped() || dev_dialog_open(); }

/**
 * Tell whether the page of a tab stands still until a tool lets it go on.
 * @param t (const Tab*)
 * @return (bool)
 */
bool dev_stands(const Tab* t) { return dev_waits() || (t && dev_far_paused() == t->id); }

/**
 * Go on without the tool that a page stands still for.
 * @return (bool)
 */
bool dev_give_up(void) {
    const int stopped = dev_debug_stopped();
    if (!dev_waits())
        return dev_far_give_up();
    if (dev_dialog_open() || dev_theirs(stopped, DEV_DEBUG))
        dev_serve_stop();
    dev_debug_leave();
    return true;
}

/**
 * A browser is about to be freed, and the runtime of its scripts with it.
 * @param b (Browser*)
 * @return (void)
 */
void dev_browser_gone(Browser* b) { dev_debug_forget(browser_runtime(b)); }

/**
 * Handle what tools send while a page stands still.
 * @param now (f64)
 * @return (f64) when to be called again
 */
f64 dev_wait_pump(f64 now) {
    dev_serve_pump();
    return now + 100;
}

/**
 * Open the socket if the command line asked for it, and say where it is in the line that tools
 * read.
 * @return (void)
 */
void dev_start(void) {
    Buf a = {0};
    if (!dev_option)
        return;
    if (dev_serve(atoi(dev_option)) && dev_address(&a))
        fprintf(stderr, "\nDevTools listening on " STR_FMT "\n", STR_ARG(buf_str(&a)));
    else
        fputs("browser: the port for developer tools could not be opened\n", stderr);
    buf_free(&a);
}

/**
 * End all tools before the browser goes.
 * @return (void)
 */
void dev_end(void) {
    early_forget(0);
    dev_serve_stop();
    dev_debug_leave();
    while (dev.clients.n) {
        size_t n = dev.clients.n;
        dev_client_free(dev.clients.p[0]);
        if (dev.clients.n == n)
            break;
    }
    dev_bury();
    inspect_bury();
    dev_far_end();
    vec_free(&dev.dead);
    vec_free(&dev.clients);
    for (size_t i = 0; i < dev.worlds.n; i++)
        free(dev.worlds.p[i]);
    vec_free(&dev.worlds);
}

/**
 * DevSide.busy.
 * @param more (int)
 * @return (void)
 */
static void busy(int more) { app.in_page += more; }

/**
 * DevSide.leave.
 * @param s (DevSession*)
 * @return (void)
 */
static void leave(DevSession* s) {
    dev_page_gone(s);
    dev_net_leave(s);
    dev_net_quick(s);
    dev_profile_leave(s);
    dev_overlay_leave(s);
    dev_far_forget(s);
    dev_wait_over(s->tab);
    if (s->client->gone && s == s->client->sessions.p[0])
        dev_contexts_leave(s->client);
}

/**
 * DevSide.nobody.
 * @return (void)
 */
static void nobody(void) {
    dev_net_drop(0);
    dev_far_end();
}

/**
 * DevSide.loader.
 * @param p (Page*)
 * @param begins (bool)
 * @return (u64)
 */
static u64 loader(Page* p, bool begins) {
    const u64 asked = begins ? dev_coming(p, 0) : 0;
    return asked ? asked : ++dev.loaders;
}

/**
 * DevSide.console.
 * @return (void)
 */
static void console(void) { dev.said = true; }

/**
 * DevSide.enter.
 * @param t (Tab*)
 * @return (void)
 */
static void enter(Tab* t) { app_enter(t->win->owner); }

/**
 * DevSide.goes.
 * @param t (Tab*)
 * @param url (Str)
 * @return (void)
 */
static void goes(Tab* t, Str url) {
    if (t == win_tab(t->win))
        win_navigate(t->win, url);
    else
        PG(page_navigate(t->page, url));
}

static const DevMethod* const tables[] = {
    dev_target_methods, dev_context_methods, dev_runtime_methods, dev_page_methods,
    dev_frame_methods,  dev_emulate_methods, dev_input_methods,   dev_dom_methods,
    dev_css_methods,    dev_net_methods,     dev_debug_methods,   dev_overlay_methods,
    dev_search_methods, dev_ax_methods,      dev_undo_methods,    dev_look_methods,
    dev_marks_methods,  dev_store_methods,   dev_profile_methods, NULL};
static const DevSide here = {.tables    = tables,
                             .tabs      = dev_tabs,
                             .browser   = tab_browser,
                             .busy      = busy,
                             .leave     = leave,
                             .nobody    = nobody,
                             .loader    = loader,
                             .failure   = dev_net_failure,
                             .nest      = plat_nest,
                             .stopped   = dev_say_stopped,
                             .console   = console,
                             .elsewhere = dev_far_call,
                             .after     = dev_far_after,
                             .enter     = enter,
                             .goes      = goes,
                             .asks      = dev_net_asker,
                             .pace      = dev_net_pace};

/**
 * Connect a tool.
 * @param send (void (*)(void* ud, Str json)) gets answers and events
 * @param ud (void*)
 * @param kind (DevKind) what its first session is about
 * @param tab (int) Tab.id
 * @param ours (bool) it is our inspector
 * @return (DevClient*)
 */
DevClient* dev_client(void (*send)(void* ud, Str json), void* ud, DevKind kind, int tab,
                      bool ours) {
    if (kind == DEV_TARGET)
        dev_far_touch(tab);
    return dev_client_on(&here, (DevClient){.send = send, .ud = ud, .ours = ours}, kind, tab);
}

/**
 * Handle a message of a tool.
 * @param c (DevClient*)
 * @param json (Str)
 * @return (void)
 */
void dev_message(DevClient* c, Str json) {
    KEEP_APP;
    app_enter(app_home());
    dev_handle(c, json);
}
