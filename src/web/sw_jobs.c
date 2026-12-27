#include "sw.h"

#define DAY_MS 86400000.0
#define RUN_MS 60000.0
#define JOBS_MAX 200
#define REGS_MAX 100
#define SCRIPT_MAX ((size_t)32 << 20)

struct SwJob {
    SwHost* h;
    SwCmdKind kind;
    Str key, scope, url, top, page;
    bool module;
    int via;
    WebInbox* reply;
    u32 ticket;
    f64 due;
    bool running;
    NetRequest* r;
    Buf src;
    int status;
    bool script;
    Str allowed, csp;
    u32 import;
    SwVersion* v;
    f64 since;
};

/**
 * Free a job, whatever it has come to.
 * @param j (SwJob*) off the list
 * @return (void)
 */
static void job_free(SwJob* j) {
    if (j->r)
        net_cancel(j->r);
    Str* all[] = {&j->key, &j->scope, &j->url, &j->top, &j->page, &j->allowed, &j->csp};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        free((char*)all[i]->p);
    buf_free(&j->src);
    web_inbox_unref(j->reply);
    sw_version_unref(j->v);
    free(j);
}

/**
 * End a job and let the next one for its scope begin.
 * @param j (SwJob*)
 * @return (void)
 */
static void job_end(SwJob* j) {
    SwHost* h = j->h;
    for (size_t i = 0; i < h->jobs.n; i++)
        if (h->jobs.p[i] == j) {
            vec_remove(&h->jobs, i);
            break;
        }
    net_nudge(h->net);
    job_free(j);
}

/**
 * Settle the promise of who asked for a job, once.
 * @param j (SwJob*)
 * @param t (SwTell*) taken over
 * @return (void)
 */
static void job_reply(SwJob* j, SwTell* t) {
    sw_reply_to(j->reply, j->ticket, t);
    web_inbox_unref(j->reply);
    j->reply = NULL;
}

/**
 * End a job with an error for who asked.
 * @param j (SwJob*)
 * @param error (const char*) static name
 * @param text (const char*)
 * @return (void)
 */
static void job_fail(SwJob* j, const char* error, const char* text) {
    SwTell* t = sw_tell(SWT_REPLY);
    Buf b     = {0};
    t->error  = error;
    buf_printf(
        &b,
        "Failed to %s a ServiceWorker for scope ('" STR_FMT "') with script ('" STR_FMT "'): %s",
        j->kind == SWC_REGISTER ? "register" : "update", STR_ARG(j->scope), STR_ARG(j->url), text);
    t->text = sw_own(buf_str(&b));
    buf_free(&b);
    job_reply(j, t);
    job_end(j);
}

/**
 * Give who asked for a job the registration.
 * @param j (SwJob*)
 * @param r (const SwReg*)
 * @return (void)
 */
static void job_give(SwJob* j, const SwReg* r) {
    SwTell* t = sw_tell(SWT_REPLY);
    SwNews n;
    sw_news_of(r, &n);
    vec_push(&t->regs, n);
    job_reply(j, t);
}

/**
 * Find the registration that a job is about.
 * @param j (const SwJob*)
 * @return (SwReg*) or NULL
 */
static SwReg* job_reg(const SwJob* j) {
    for (size_t i = 0; i < j->h->regs.n; i++) {
        SwReg* r = j->h->regs.p[i];
        if (!r->gone && str_eq(r->scope, j->scope) && str_eq(r->key, j->key))
            return r;
    }
    return NULL;
}

/**
 * Return the newest version of a registration.
 * @param r (const SwReg*) or NULL
 * @return (SwVersion*) or NULL
 */
static SwVersion* newest(const SwReg* r) {
    return !r                     ? NULL
           : r->at[SW_INSTALLING] ? r->at[SW_INSTALLING]
           : r->at[SW_WAITING]    ? r->at[SW_WAITING]
                                  : r->at[SW_ACTIVE];
}

/**
 * Count the registrations of a site.
 * @param h (const SwHost*)
 * @param key (Str)
 * @return (int)
 */
static int regs_of(const SwHost* h, Str key) {
    int n = 0;
    for (size_t i = 0; i < h->regs.n; i++)
        n += !h->regs.p[i]->gone && str_eq(h->regs.p[i]->key, key);
    return n;
}

/**
 * Tell whether a site may have one more job wait.
 * @param h (const SwHost*)
 * @param key (Str)
 * @return (bool)
 */
bool sw_job_fits(const SwHost* h, Str key) {
    int n = 0;
    for (size_t i = 0; i < h->jobs.n; i++)
        n += str_eq(h->jobs.p[i]->key, key);
    return n < JOBS_MAX;
}

/**
 * Run the script that has come as a new version.
 * @param j (SwJob*)
 * @return (void)
 */
static void job_start(SwJob* j) {
    SwReg* r   = job_reg(j);
    bool fresh = !r;
    if (fresh && regs_of(j->h, j->key) >= REGS_MAX) {
        job_fail(j, "TypeError", "The site has too many registrations.");
        return;
    }
    if (fresh)
        r = sw_reg_new(j->h, j->key, j->scope);
    if (fresh || str_eq(j->top, r->origin)) {
        free((char*)r->top.p);
        r->top = sw_own(j->top);
    }
    r->via        = j->via;
    j->v          = sw_version_new(r, j->url, j->module);
    j->v->csp     = j->csp;
    j->csp        = (Str){0};
    j->v->scripts = sw_scripts_new();
    j->since      = now_ms();
    sw_scripts_add(j->v->scripts, j->url, buf_str(&j->src));
    buf_free(&j->src);
    if (!sw_version_wake(j->v))
        sw_job_ran(j->h, j->v, false);
}

/**
 * Drop a registration that never got a version.
 * @param r (SwReg*)
 * @return (void)
 */
static void drop_empty(SwReg* r) {
    if (!newest(r))
        sw_reg_drop(r);
}

/**
 * The script of a version has run. For a new one that ends the registering and begins the
 * installing.
 * @param h (SwHost*)
 * @param v (SwVersion*)
 * @param ok (bool)
 * @return (void)
 */
void sw_job_ran(SwHost* h, SwVersion* v, bool ok) {
    SwJob* j = NULL;
    for (size_t i = 0; i < h->jobs.n; i++)
        if (h->jobs.p[i]->v == v)
            j = h->jobs.p[i];
    if (!j || v->state != WE_ServiceWorkerState_parsed)
        return;
    SwReg* r = v->reg;
    if (!ok) {
        j->v = NULL;
        sw_version_unref(v);
        job_fail(j, "TypeError", "ServiceWorker script evaluation failed");
        drop_empty(r);
        return;
    }
    v->state             = WE_ServiceWorkerState_installing;
    r->at[SW_INSTALLING] = sw_version_ref(v);
    r->checked           = wall_ms();
    r->seq++;
    job_give(j, r);
    sw_tell_news(r, NULL, true);
    SwPending* p = sw_send(v, sw_event_new(v, SWE_INSTALL));
    if (p)
        p->job = j;
    else
        sw_job_installed(h, j, false);
}

/**
 * The install event of a new version is over.
 * @param h (SwHost*)
 * @param j (SwJob*) may have ended meanwhile
 * @param ok (bool)
 * @return (void)
 */
void sw_job_installed(SwHost* h, SwJob* j, bool ok) {
    bool there = false;
    for (size_t i = 0; i < h->jobs.n; i++)
        there |= h->jobs.p[i] == j;
    if (!there)
        return;
    SwReg* r = j->v->reg;
    if (ok)
        sw_installed(r);
    else {
        SwVersion* v         = r->at[SW_INSTALLING];
        r->at[SW_INSTALLING] = NULL;
        sw_retire(v);
    }
    job_end(j);
    if (!ok)
        drop_empty(r);
}

/**
 * Tell whether the script may serve the scope: its folder, or what its server allows instead, has
 * to hold it.
 * @param j (const SwJob*)
 * @return (bool)
 */
static bool scope_fits(const SwJob* j) {
    Url script, most, scope;
    if (!url_parse(j->url, NULL, &script))
        return false;
    bool ok = url_parse(j->allowed.p ? j->allowed : S("./"), &script, &most);
    if (ok && url_parse(j->scope, NULL, &scope)) {
        ok = url_same_origin(&most, &scope) && str_starts(scope.path, most.path);
        url_free(&scope);
    } else if (ok)
        ok = false;
    if (most.href.p)
        url_free(&most);
    url_free(&script);
    return ok;
}

/**
 * Fetch callback: look at the head of a script.
 * @param ud (void*) SwJob*
 * @param n (const NetResponse*)
 * @return (void)
 */
static void script_head(void* ud, const NetResponse* n) {
    SwJob* j = ud;
    MimeType m;
    j->status = n->raw_status;
    j->script = headers_extract_mime(&n->raw_headers, &m);
    if (j->script) {
        j->script = mime_is_javascript(m.essence);
        mime_free(&m);
    }
    if (j->import)
        return;
    Buf b = {0};
    headers_get_all(&n->raw_headers, S("content-security-policy"), &b);
    free((char*)j->csp.p);
    j->csp      = sw_own(buf_str(&b));
    Str allowed = headers_get(&n->raw_headers, S("service-worker-allowed"));
    free((char*)j->allowed.p);
    j->allowed = allowed.p ? sw_own(allowed) : (Str){0};
    buf_free(&b);
}

/**
 * Fetch callback: collect a script; more than it may be is cut, and refused at the end.
 * @param ud (void*) SwJob*
 * @param s (Str)
 * @return (void)
 */
static void script_data(void* ud, Str s) {
    SwJob* j = ud;
    if (j->src.n <= SCRIPT_MAX)
        buf_puts(&j->src, s);
}

static void job_compare(SwJob* j);

/**
 * Fetch callback: a script is there. The main one is judged, then all are compared.
 * @param ud (void*) SwJob*
 * @param err (const char*)
 * @return (void)
 */
static void script_done(void* ud, const char* err) {
    SwJob* j = ud;
    j->r     = NULL;
    char why[96];
    if (j->import) {
        if (err || j->status < 200 || j->status > 299)
            j->src.n = 0;
        job_compare(j);
    } else if (err && str_eq(str_c(err), S("http: redirect not allowed")))
        job_fail(j, "SecurityError",
                 "The script resource is behind a redirect, which is disallowed.");
    else if (err)
        job_fail(j, "TypeError", "An unknown error occurred when fetching the script.");
    else if (j->status < 200 || j->status > 299) {
        snprintf(why, sizeof why,
                 "A bad HTTP response code (%d) was received when fetching the "
                 "script.",
                 j->status);
        job_fail(j, "TypeError", why);
    } else if (!j->script)
        job_fail(j, "SecurityError", "The script has an unsupported MIME type.");
    else if (j->src.n > SCRIPT_MAX)
        job_fail(j, "TypeError", "The script is too large.");
    else if (!scope_fits(j))
        job_fail(j, "SecurityError",
                 "The path of the provided scope is not under the max scope allowed. Adjust the "
                 "scope, move the Service Worker script, or use the Service-Worker-Allowed HTTP "
                 "header to allow the scope.");
    else
        job_compare(j);
}

/**
 * Fetch a script of a job.
 * @param j (SwJob*)
 * @param url (Str)
 * @return (void)
 */
static void script_fetch(SwJob* j, Str url) {
    const SwReg* r = job_reg(j);
    bool old       = r && wall_ms() - r->checked > DAY_MS;
    bool cached    = j->via == WE_ServiceWorkerUpdateViaCache_all ||
                  (j->import && j->via == WE_ServiceWorkerUpdateViaCache_imports);
    Headers h = {0};
    Buf o     = {0};
    Url u;
    if (!url_parse(j->url, NULL, &u))
        return;
    url_origin(&u, &o);
    url_free(&u);
    if (!j->import)
        headers_add(&h, S("Service-Worker"), S("script"));
    NetFetch f      = {.method   = S("GET"),
                       .url      = url,
                       .headers  = &h,
                       .origin   = buf_str(&o),
                       .referrer = j->import ? j->url : j->page,
                       .mode     = j->import && !j->module ? MODE_NO_CORS
                                   : j->import             ? MODE_CORS
                                                           : MODE_SAME_ORIGIN,
                       .cred     = CRED_SAME_ORIGIN,
                       .redirect = j->import ? REDIR_FOLLOW : REDIR_ERROR,
                       .cache    = old || !cached ? CACHE_NO_CACHE : CACHE_DEFAULT,
                       .dest     = j->import ? S("script") : S("serviceworker"),
                       .priority = -1};
    ServiceAsk ask  = {.url = j->url, .top = j->top};
    NetCallbacks cb = {.ud = j, .headers = script_head, .data = script_data, .done = script_done};
    j->src.n        = 0;
    j->status       = 0;
    j->r            = browser_service_fetch(j->h->b, &ask, &f, &cb);
    headers_free(&h);
    buf_free(&o);
}

/**
 * Compare the script that has come with that of the newest version. The same again: go on with the
 * next one that it imports, and there is nothing new when all are the same.
 * @param j (SwJob*)
 * @return (void)
 */
static void job_compare(SwJob* j) {
    SwReg* r           = job_reg(j);
    const SwVersion* v = newest(r);
    if (!v && (j->import || j->kind == SWC_UPDATE)) {
        job_fail(j, "TypeError", "The registration is gone.");
        return;
    }
    if (!v || !v->scripts || !str_eq(v->url, j->url) || v->module != j->module) {
        if (j->import)
            job_end(j);
        else
            job_start(j);
        return;
    }
    Str url;
    Buf had  = {0};
    bool all = !sw_scripts_at(v->scripts, j->import, &url, &had);
    if (!all && !(j->import && !j->src.n) && !str_eq(buf_str(&had), buf_str(&j->src))) {
        buf_free(&had);
        if (!j->import) {
            job_start(j);
            return;
        }
        j->src.n = 0;
        sw_scripts_at(v->scripts, 0, &url, &j->src);
        job_start(j);
        return;
    }
    buf_free(&had);
    j->import++;
    if (sw_scripts_at(v->scripts, j->import, &url, &had)) {
        buf_free(&had);
        script_fetch(j, url);
        return;
    }
    r->checked = wall_ms();
    r->seq += r->via != j->via;
    r->via = j->via;
    sw_save(r);
    job_give(j, r);
    job_end(j);
}

/**
 * Begin a job.
 * @param j (SwJob*)
 * @return (void)
 */
static void job_run(SwJob* j) {
    SwReg* r     = job_reg(j);
    SwVersion* v = newest(r);
    j->running   = true;
    if (j->kind == SWC_UNREGISTER) {
        SwTell* t = sw_tell(SWT_REPLY);
        t->flag   = r != NULL;
        if (t->flag)
            sw_unregister(r);
        job_reply(j, t);
        job_end(j);
        return;
    }
    if (j->kind == SWC_UPDATE) {
        if (!r || !v) {
            job_fail(j, "TypeError", "The registration is gone.");
            return;
        }
        free((char*)j->url.p);
        j->url    = sw_own(v->url);
        j->module = v->module;
        j->via    = r->via;
        sw_scripts_load(r, v);
    } else if (r && v && str_eq(v->url, j->url) && v->module == j->module && r->via == j->via) {
        job_give(j, r);
        job_end(j);
        return;
    }
    if (v)
        sw_scripts_load(r, v);
    script_fetch(j, j->url);
}

/**
 * Put a job at the end of the queue.
 * @param h (SwHost*)
 * @param c (const SwCmd*) REGISTER, UPDATE or UNREGISTER
 * @param r (SwReg*) that it is about, or NULL for a new one
 * @return (void)
 */
void sw_job_add(SwHost* h, const SwCmd* c, SwReg* r) {
    SwJob* j  = xcalloc(1, sizeof *j);
    j->h      = h;
    j->kind   = c->kind;
    j->key    = sw_own(r ? r->key : c->key);
    j->scope  = sw_own(r ? r->scope : c->b);
    j->url    = sw_own(r ? S("") : c->a);
    j->top    = sw_own(r ? r->top : c->top);
    j->page   = sw_own(c->page);
    j->module = c->type == WE_WorkerType_module;
    j->via    = c->via;
    j->reply  = c->reply ? web_inbox_ref(c->reply) : NULL;
    j->ticket = c->ticket;
    vec_push(&h->jobs, j);
    net_nudge(h->net);
}

/**
 * Look for an update of a registration some time from now, unless that is about to happen.
 * @param r (SwReg*)
 * @param delay_ms (f64)
 * @return (void)
 */
void sw_job_soon(SwReg* r, f64 delay_ms) {
    SwHost* h = r->h;
    for (size_t i = 0; i < h->jobs.n; i++)
        if (job_reg(h->jobs.p[i]) == r)
            return;
    SwCmd c = {.kind = SWC_UPDATE};
    sw_job_add(h, &c, r);
    vec_last(&h->jobs)->due = now_ms() + delay_ms;
}

/**
 * Begin the jobs whose turn it is, and end those whose script does not get ready.
 * @param h (SwHost*)
 * @param now (f64)
 * @return (void)
 */
void sw_jobs_turn(SwHost* h, f64 now) {
    for (size_t i = 0; i < h->jobs.n; i++) {
        SwJob* j = h->jobs.p[i];
        if (j->v && j->v->state == WE_ServiceWorkerState_parsed && now - j->since > RUN_MS) {
            sw_job_ran(h, j->v, false);
            return;
        }
        bool first = !j->running && now >= j->due;
        for (size_t k = 0; k < i && first; k++)
            first = !(str_eq(h->jobs.p[k]->scope, j->scope) && str_eq(h->jobs.p[k]->key, j->key)) ||
                    !h->jobs.p[k]->running;
        if (first) {
            size_t n = h->jobs.n;
            job_run(j);
            if (h->jobs.n != n)
                return;
        }
    }
}

/**
 * Return when sw_jobs_turn has something to do again, or INFINITY.
 * @param h (const SwHost*)
 * @return (f64)
 */
f64 sw_jobs_wake(const SwHost* h) {
    f64 t = INFINITY;
    for (size_t i = 0; i < h->jobs.n; i++) {
        const SwJob* j = h->jobs.p[i];
        bool behind    = false;
        for (size_t k = 0; k < h->jobs.n; k++)
            behind |= k != i && h->jobs.p[k]->running && str_eq(h->jobs.p[k]->scope, j->scope);
        if (!j->running && !behind)
            t = MIN(t, j->due);
        else if (j->v && j->v->state == WE_ServiceWorkerState_parsed)
            t = MIN(t, j->since + RUN_MS + 1);
    }
    return t;
}

/**
 * Find a version that is not a part of its registration yet.
 * @param h (SwHost*)
 * @param id (u64)
 * @return (SwVersion*) or NULL
 */
SwVersion* sw_job_version(SwHost* h, u64 id) {
    for (size_t i = 0; i < h->jobs.n; i++)
        if (h->jobs.p[i]->v && h->jobs.p[i]->v->id == id)
            return h->jobs.p[i]->v;
    return NULL;
}

/**
 * A registration goes away: end the jobs that have a version of it.
 * @param h (SwHost*)
 * @param r (const SwReg*)
 * @return (void)
 */
void sw_jobs_lost(SwHost* h, const SwReg* r) {
    for (size_t i = h->jobs.n; i-- > 0;) {
        SwJob* j = h->jobs.p[i];
        if (!j->v || j->v->reg != r)
            continue;
        vec_remove(&h->jobs, i);
        job_free(j);
    }
}

/**
 * Drop all jobs without an answer.
 * @param h (SwHost*)
 * @return (void)
 */
void sw_jobs_free(SwHost* h) {
    while (h->jobs.n)
        job_free(vec_pop(&h->jobs));
}
