#include "internal.h"
#include "far.h"
#include "os.h"

#define ASK_MS 40

/**
 * Return the page whose script is running, or NULL.
 * @param b (Browser*)
 * @return (Page*)
 */
static Page* realm_page(Browser* b) {
    const JSContext* cx = js_interrupted(b->rt);
    for (size_t i = 0; i < b->pages.n; i++) {
        const View* v = b->pages.p[i]->v;
        if (v && v->web && web_context(v->web) == cx)
            return b->pages.p[i];
    }
    return NULL;
}

/**
 * Let no script of a tab run any more.
 * @param b (Browser*)
 * @param top (const Page*)
 * @return (void)
 */
static void halt_tab(Browser* b, const Page* top) {
    for (size_t i = 0; i < b->pages.n; i++) {
        Page* p = b->pages.p[i];
        if (root_of(p) == top && p->v && p->v->web)
            js_halt(web_context(p->v->web));
    }
    b->kill = true;
}

/**
 * Ask the host about a page that keeps everything waiting, but not all the time, and do what it
 * says.
 * @param b (Browser*)
 * @param p (Page*) at work, or NULL when it is not known
 * @param now (f64)
 * @return (int) STUCK_
 */
static int ask_host(Browser* b, Page* p, f64 now) {
    if (!p)
        return STUCK_USUAL;
    if (now - b->told_at < ASK_MS)
        return STUCK_GO_ON;
    Page* top  = root_of(p);
    int say    = b->stuck(top, now - b->task_start);
    b->told_at = now_ms();
    if (say == STUCK_WAIT)
        b->task_start = b->told_at;
    else if (say == STUCK_STOP)
        halt_tab(b, top);
    return say;
}

/**
 * Tell whether a task has kept the user waiting for too long. What he does is looked at every tenth
 * of a second, once the task has gone on for as long as it may in any case.
 * @param b (Browser*)
 * @param now (f64)
 * @return (bool)
 */
static bool holds_up(Browser* b, f64 now) {
    f64 taken = now - b->task_start;
    int host  = b->stuck && taken > TASK_LEAVE_MS ? ask_host(b, realm_page(b), now) : STUCK_USUAL;
    if (host != STUCK_USUAL)
        return host == STUCK_STOP;
    if (taken > TASK_LIMIT_MS)
        return true;
    if (!b->waiting || taken < TASK_LEAVE_MS || now - b->asked_at < 100)
        return false;
    b->asked_at = now;
    int waits   = b->waiting();
    return waits == WAITS_TO_LEAVE || (waits && taken > TASK_WAIT_MS);
}

/**
 * Poll function of layouts: they go on unless the host wants an end.
 * @param view (void*) View whose layout it is
 * @return (bool)
 */
bool layout_polled(void* view) {
    View* v    = view;
    Browser* b = v->b;
    f64 now    = now_ms();
    if (!b->stuck || !b->task_start || now - b->task_start < TASK_LEAVE_MS || v->p->dead)
        return false;
    if (ask_host(b, v->p, now) != STUCK_STOP)
        return false;
    v->p->cut = true;
    return true;
}

/**
 * Put an error in the place of a document whose layout was stopped.
 * @param p (Page*)
 * @return (void)
 */
void page_cut_short(Page* p) {
    p->cut = false;
    if (!p->dead && !p->nav && layout_stopped(p->v->l))
        nav_stuck(p);
}

/**
 * Tell the script runtime to stop: killed, over the task limit, or past the deadline of page_run.
 * @param ud (void*)
 * @return (bool)
 */
static bool interrupted(void* ud) {
    Browser* b = ud;
    if (b->kill)
        return true;
    prof_script_sample(b->rt);
    f64 now = now_ms();
    return (b->task_start && holds_up(b, now)) || (b->run_deadline && now > b->run_deadline);
}

/**
 * Create the network and script runtime all pages share; a NULL cfg means the defaults.
 * @param cfg (const BrowserConfig*)
 * @return (Browser*)
 */
Browser* browser_new(const BrowserConfig* cfg) {
    static const BrowserConfig none;
    if (!cfg)
        cfg = &none;
    dom_init();
    text_init();
    Browser* b  = xcalloc(1, sizeof *b);
    b->dark     = cfg->dark;
    b->get_only = cfg->get_only;
    b->waiting  = cfg->waiting;
    b->push     = str_dupz(str_c(cfg->push_service ? cfg->push_service : ""));
    b->stuck    = cfg->stuck;
    b->net      = net_new(&(NetConfig){.profile_dir        = cfg->profile_dir,
                                       .insecure_test_mode = cfg->insecure_test_mode,
                                       .gpc                = cfg->gpc,
                                       .apart              = cfg->apart,
                                       .elsewhere          = cfg->elsewhere});
    net_set_near(b->net, near_ask, b);
    b->rt = js_runtime_new();
    os_random(b->secret, sizeof b->secret);
    js_set_interrupt(b->rt, interrupted, b);
    if (cfg->profile_script)
        prof_script_start(b->rt);
    return b;
}

/**
 * Drop every page and free the browser; hosts get no more callbacks.
 * @param b (Browser*)
 * @return (void)
 */
void browser_free(Browser* b) {
    if (!b)
        return;
    mem_watch(NULL, b);
    engine_enter(b);
    for (size_t i = b->pages.n; i-- > 0;)
        if (i < b->pages.n && !b->pages.p[i]->parent) {
            b->pages.p[i]->h = (PageHost){0};
            page_drop(b->pages.p[i]);
        }
    engine_leave(b);
    web_sw_end(b);
    far_sw_free(b);
    if (net_serial(b->net)) {
        web_browser_over(net_serial(b->net));
        svg_images_forget();
    }
    page_profile_end(NULL, NULL);
    prof_script_stop();
    JSRuntime* before = web_rt_use(b->rt);
    js_runtime_free(b->rt);
    web_rt_use(before);
    net_free(b->net);
    free(b->push);
    vec_free(&b->pages);
    vec_free(&b->dead_pages);
    vec_free(&b->dead_views);
    vec_free(&b->dead_navs);
    vec_free(&b->asks);
    vec_free(&b->nears);
    vec_free(&b->img_jobs);
    far_notes_free(&b->unkept);
    far_notes_free(&b->unkept_dbs);
    map_free(&b->iconless);
    free(b);
}

/**
 * Return the network of the browser, which keeps ownership.
 * @param b (Browser*)
 * @return (Net*)
 */
Net* browser_net(Browser* b) { return b->net; }

/**
 * Return the script runtime of the browser, which keeps ownership.
 * @param b (Browser*)
 * @return (JSRuntime*)
 */
JSRuntime* browser_runtime(Browser* b) { return b->rt; }

/**
 * Restart the script time limit for a new task, unless a nested call is still inside one.
 * @param b (Browser*)
 * @return (void)
 */
void engine_task(Browser* b) {
    if (b->depth <= 1) {
        b->task_start = now_ms();
        b->kill       = false;
    }
}

/**
 * Open a bracket around engine work: nothing dropped inside is freed until the last one closes.
 * @param b (Browser*)
 * @return (void)
 */
void engine_enter(Browser* b) {
    if (!b->depth++)
        b->rt_before = web_rt_use(b->rt);
    engine_task(b);
}

/**
 * Free a page and its history once nothing on the stack can refer to it.
 * @param p (Page*)
 * @return (void)
 */
static void page_memory_free(Page* p) {
    ui_page_free(p);
    for (size_t i = 0; i < p->hist.n; i++)
        entry_free(&p->hist.p[i]);
    vec_free(&p->hist);
    vec_free(&p->frames);
    drop_own(&p->name);
    drop_own(&p->last_title);
    far_notes_free(&p->session);
    page_state_free(p->waking);
    canvas_sum_free(&p->sum);
    videos_drop(p);
    parts_drop(p);
    free(p);
}

/**
 * Close a bracket; the outermost one frees the pages, views and navigations dropped inside.
 * @param b (Browser*)
 * @return (void)
 */
void engine_leave(Browser* b) {
    if (b->depth > 1) {
        b->depth--;
        return;
    }
    while (b->dead_navs.n || b->dead_views.n || b->dead_pages.n) {
        if (b->dead_navs.n)
            nav_free(vec_pop(&b->dead_navs));
        else if (b->dead_views.n)
            view_free(vec_pop(&b->dead_views));
        else {
            Page* gone = vec_pop(&b->dead_pages);
            web_session_end(b->rt, gone);
            page_memory_free(gone);
        }
    }
    web_rt_use(b->rt_before);
    b->depth      = 0;
    b->task_start = 0;
    b->kill       = false;
}

/**
 * Create an origin with one reference and a copy of its serialization.
 * @param opaque (bool)
 * @param ser (Str)
 * @return (Site*)
 */
static Site* site_make(bool opaque, Str ser) {
    static u64 last;
    Site* s = xcalloc(1, sizeof *s);
    *s      = (Site){.refs = 1, .opaque = opaque, .ser = own(ser), .serial = ++last};
    return s;
}

/**
 * Create a new opaque origin, equal only to itself; the caller owns one reference.
 * @return (Site*)
 */
Site* site_opaque(void) { return site_make(true, S("null")); }

/**
 * Create the origin of a URL, opaque for file: URLs; the caller owns one reference.
 * @param u (const Url*)
 * @return (Site*)
 */
Site* site_of_url(const Url* u) {
    if (str_eq(u->scheme, S("file")))
        return site_make(true, S("file://"));
    Buf b = {0};
    url_origin(u, &b);
    Site* s = site_make(str_eq(buf_str(&b), S("null")), buf_str(&b));
    buf_free(&b);
    return s;
}

/**
 * Return what the network keeps caches and connections apart by for the document at u: its origin.
 * One that has none is named after its site, or after nothing but itself: nobody else may find
 * what is kept for it, in later runs of the browser neither.
 * @param s (Site*) of the document
 * @param u (const Url*)
 * @return (Str) borrowed from s
 */
Str site_partition(Site* s, const Url* u) {
    if (!str_eq(s->ser, S("null")))
        return s->ser;
    if (!s->part.n) {
        Buf b   = {0};
        Str own = psl_registrable_domain(u->host);
        if (str_starts(u->scheme, S("http")))
            buf_printf(&b, "null " STR_FMT "://" STR_FMT, STR_ARG(u->scheme),
                       STR_ARG(own.n ? own : u->host));
        else
            buf_printf(&b, "null %llu %.0f", (unsigned long long)s->serial, wall_ms());
        s->part = (Str){str_dupz(buf_str(&b)), b.n};
        buf_free(&b);
    }
    return s->part;
}

/**
 * Take one more reference to an origin and return it.
 * @param s (Site*)
 * @return (Site*)
 */
Site* site_ref(Site* s) {
    s->refs++;
    return s;
}

/**
 * Release one reference to an origin and free it with the last; NULL is allowed.
 * @param s (Site*)
 * @return (void)
 */
void site_unref(Site* s) {
    if (s && --s->refs == 0) {
        free((char*)s->ser.p);
        free((char*)s->part.p);
        free(s);
    }
}

/**
 * Tell whether two origins are the same; opaque ones only when they are one object.
 * @param a (const Site*)
 * @param b (const Site*)
 * @return (bool)
 */
bool site_same(const Site* a, const Site* b) {
    return a == b || (a && b && !a->opaque && !b->opaque && str_eq(a->ser, b->ser));
}
