#include "ext_far.h"
#include <math.h>
#include <stdio.h>

enum { IDLE_MS = 200, NAMES_MAX = 10000, SCRIPTS_MAX = 2000, MESSAGES_MAX = 100000 };

typedef struct Known {
    u64 key;
    ExtShared* sh;
} Known;

typedef struct There {
    u32 page, doc;
    Arena a;
    VEC(ExtPlan) plans;
    VEC(u32) contexts;
    VEC(ExtCtx*) open;
    f64 idle;
    int runs;
    bool left;
} There;

typedef struct Sheeted {
    char id[33];
    u32 page, doc;
    u64 what;
    Sheet* s;
} Sheeted;

typedef struct Asked {
    u64 n;
    u32 page;
} Asked;

static VEC(Known) g_known;
static Map g_files;
static VEC(There*) g_there;
static VEC(Sheeted) g_sheets;
static VEC(Asked) g_asked;
static Browser* g_browser;

/**
 * Write or read a number of 64 bits.
 * @param p (Pack*)
 * @param v (u64*)
 * @return (void)
 */
static void wide(Pack* p, u64* v) { pack_raw(p, v, sizeof *v); }

/**
 * Write or read a list of names.
 * @param p (Pack*)
 * @param l (ExtNames*)
 * @return (void)
 */
static void names(Pack* p, ExtNames* l) {
    const u32 n = pack_u32(p, (u32)l->n, NAMES_MAX);
    for (u32 i = 0; i < n && !p->bad; i++) {
        if (!p->out)
            vec_push(l, S(""));
        pack_text(p, &l->p[i]);
    }
}

/**
 * Write or read what a renderer says of a document.
 * @param p (Pack*)
 * @param t (ExtTold*)
 * @return (void)
 */
void ext_pack_told(Pack* p, ExtTold* t) {
    PACK_NUM(p, t->phase, DOC_LEFT);
    PACK_NUM(p, t->page, UINT32_MAX);
    PACK_NUM(p, t->doc, UINT32_MAX);
    PACK_NUM(p, t->parent, UINT32_MAX);
    PACK_FLAG(p, t->blank);
    PACK_FLAG(p, t->failed);
    pack_text(p, &t->url);
    pack_text(p, &t->counts);
}

/**
 * Write or read a question for a file.
 * @param p (Pack*)
 * @param f (ExtFileAsk*)
 * @return (void)
 */
void ext_pack_file(Pack* p, ExtFileAsk* f) {
    pack_text(p, &f->id);
    pack_text(p, &f->path);
    PACK_FLAG(p, f->css);
}

/**
 * Write or read what an extension runs in a document.
 * @param p (Pack*)
 * @param x (ExtPlan*) freed with ext_plan_free when it was read
 * @return (void)
 */
void ext_pack_plan(Pack* p, ExtPlan* x) {
    pack_text(p, &x->id);
    pack_text(p, &x->host);
    wide(p, &x->key);
    PACK_NUM(p, x->ctx, UINT32_MAX);
    PACK_NUM(p, x->n, SCRIPTS_MAX);
    if (!p->out)
        x->s = p->bad ? NULL : xcalloc(x->n + 1, sizeof *x->s);
    for (u32 i = 0; i < x->n && !p->bad; i++) {
        ExtScript s = p->out ? x->s[i] : (ExtScript){0};
        names(p, &s.js);
        names(p, &s.css);
        PACK_NUM(p, s.run_at, RUN_IDLE);
        PACK_FLAG(p, s.main_world);
        PACK_FLAG(p, s.user_css);
        PACK_FLAG(p, s.code);
        if (!p->out)
            x->s[i] = s;
    }
}

/**
 * Free what ext_pack_plan has read.
 * @param x (ExtPlan*)
 * @return (void)
 */
void ext_plan_free(ExtPlan* x) {
    for (u32 i = 0; x->s && i < x->n; i++) {
        vec_free(&x->s[i].js);
        vec_free(&x->s[i].css);
    }
    free(x->s);
    x->s = NULL;
}

/**
 * Write or read a script that is to run now.
 * @param p (Pack*)
 * @param r (ExtRun*)
 * @return (void)
 */
void ext_pack_run(Pack* p, ExtRun* r) {
    pack_text(p, &r->id);
    pack_text(p, &r->host);
    wide(p, &r->key);
    wide(p, &r->n);
    PACK_NUM(p, r->ctx, UINT32_MAX);
    PACK_NUM(p, r->page, UINT32_MAX);
    PACK_NUM(p, r->doc, UINT32_MAX);
    PACK_FLAG(p, r->function);
    pack_bytes(p, &r->code);
    pack_text(p, &r->url);
    pack_bytes(p, &r->args);
}

/**
 * Write or read a sheet that comes or goes.
 * @param p (Pack*)
 * @param s (ExtPut*)
 * @return (void)
 */
void ext_pack_put(Pack* p, ExtPut* s) {
    pack_text(p, &s->id);
    pack_bytes(p, &s->css);
    wide(p, &s->what);
    PACK_NUM(p, s->page, UINT32_MAX);
    PACK_NUM(p, s->doc, UINT32_MAX);
    PACK_FLAG(p, s->user);
    PACK_FLAG(p, s->on);
}

/**
 * Write or read a message.
 * @param p (Pack*)
 * @param m (ExtWire*)
 * @return (void)
 */
void ext_pack_wire(Pack* p, ExtWire* m) {
    PACK_NUM(p, m->ctx, UINT32_MAX);
    PACK_NUM(p, m->kind, WIRE_HANGUP);
    PACK_NUM(p, m->only, UINT32_MAX);
    wide(p, &m->n);
    pack_bytes(p, &m->name);
    pack_bytes(p, &m->body);
}

/**
 * Write or read what the scripts of an extension know of it.
 * @param p (Pack*)
 * @param sh (ExtShared*)
 * @return (void)
 */
void ext_pack_shared(Pack* p, ExtShared* sh) {
    ExtManifest* m = &sh->m;
    Str id         = str_c(sh->id);
    u64 perms      = atomic_load(&sh->perms);
    pack_text(p, &id);
    if (!p->out)
        snprintf(sh->id, sizeof sh->id, STR_FMT, STR_ARG(id));
    wide(p, &perms);
    atomic_store(&sh->perms, perms);
    wide(p, &m->perms);
    wide(p, &m->optional);
    PACK_NUM(p, m->version, 3);
    PACK_FLAG(p, m->action);
    pack_text(p, &m->text);
    u32 n = 0;
    for (size_t i = 0; p->out && i < m->messages.cap; i++)
        n += m->messages.ents[i].used;
    n = pack_u32(p, n, MESSAGES_MAX);
    for (size_t i = 0; p->out && i < m->messages.cap; i++) {
        Str key = m->messages.ents[i].key, says = str_c(m->messages.ents[i].val);
        if (!m->messages.ents[i].used)
            continue;
        pack_bytes(p, &key);
        pack_bytes(p, &says);
    }
    for (u32 i = 0; !p->out && i < n && !p->bad; i++) {
        Str key = {0}, says = {0};
        pack_bytes(p, &key);
        pack_bytes(p, &says);
        if (!p->bad && !map_has(&m->messages, key))
            map_set(&m->messages, key, str_dupz(says));
    }
}

/**
 * Return what the scripts of an extension may know of it, asked for once.
 * @param p (Page*)
 * @param id (Str)
 * @param key (u64)
 * @return (ExtShared*) borrowed, or NULL
 */
static ExtShared* shared_of(Page* p, Str id, u64 key) {
    for (size_t i = g_known.n; i-- > 0;) {
        if (!str_eq(str_c(g_known.p[i].sh->id), id))
            continue;
        if (g_known.p[i].key == key)
            return g_known.p[i].sh;
        shared_unref(g_known.p[i].sh);
        vec_remove(&g_known, i);
    }
    Buf q = {0}, b = {0};
    Pack ask = {.out = &q};
    pack_u32(&ask, EXT_SHARED, UINT32_MAX);
    pack_text(&ask, &id);
    ExtShared* sh = xcalloc(1, sizeof *sh);
    atomic_init(&sh->refs, 1);
    Pack r        = {.in = S(""), .mem = &sh->m.a};
    const bool ok = page_host_ask(p, HOST_EXT, buf_str(&q), &b);
    r.in          = buf_str(&b);
    ext_pack_shared(&r, sh);
    buf_free(&q);
    buf_free(&b);
    if (!ok || r.bad || !str_eq(str_c(sh->id), id)) {
        shared_unref(sh);
        return NULL;
    }
    vec_push(&g_known, ((Known){key, sh}));
    return sh;
}

/**
 * Return the text of a file of an extension, asked for once.
 * @param p (Page*)
 * @param x (const ExtPlan*)
 * @param path (Str)
 * @param css (bool)
 * @return (Str)
 */
static Str file_of(Page* p, const ExtPlan* x, Str path, bool css) {
    Arena a = {0};
    Str name =
        arena_printf(&a, STR_FMT "%llx" STR_FMT "/" STR_FMT, STR_ARG(x->id),
                     (unsigned long long)x->key, STR_ARG(css ? x->host : S("")), STR_ARG(path));
    Buf* file = map_get(&g_files, name);
    if (!file) {
        Buf q         = {0};
        Pack ask      = {.out = &q};
        ExtFileAsk of = {.id = x->id, .path = path, .css = css};
        file          = xcalloc(1, sizeof *file);
        pack_u32(&ask, EXT_FILE, UINT32_MAX);
        ext_pack_file(&ask, &of);
        if (page_host_ask(p, HOST_EXT, buf_str(&q), file)) {
            map_set(&g_files, name, file);
        } else {
            free(file);
            file = NULL;
        }
        buf_free(&q);
    }
    arena_free(&a);
    return file ? buf_str(file) : S("");
}

/**
 * CtxHost.up: a script has something for the browser.
 * @param m (ExtWire*) taken
 * @return (void)
 */
static void up(ExtWire* m) {
    Page* p = NULL;
    Buf b   = {0};
    Pack to = {.out = &b};
    for (size_t i = 0; !p && m->ctx && i < g_there.n; i++)
        for (size_t k = 0; k < g_there.p[i]->contexts.n; k++)
            if (g_there.p[i]->contexts.p[k] == m->ctx)
                p = browser_page(g_browser, g_there.p[i]->page);
    for (size_t i = 0; !m->ctx && i < g_asked.n; i++)
        if (g_asked.p[i].n == m->n) {
            p = browser_page(g_browser, g_asked.p[i].page);
            vec_remove(&g_asked, i);
            break;
        }
    pack_u32(&to, EXT_WIRE, UINT32_MAX);
    ext_pack_wire(&to, m);
    if (p)
        page_host_ask(p, HOST_EXT, buf_str(&b), NULL);
    buf_free(&b);
    free(m);
}

/**
 * Find what is kept about a document.
 * @param page (u32)
 * @param doc (u32)
 * @param make (bool)
 * @return (There*) or NULL
 */
static There* there_of(u32 page, u32 doc, bool make) {
    for (size_t i = 0; i < g_there.n; i++)
        if (g_there.p[i]->page == page && g_there.p[i]->doc == doc)
            return g_there.p[i];
    if (!make)
        return NULL;
    There* t = xcalloc(1, sizeof *t);
    *t       = (There){.page = page, .doc = doc, .idle = INFINITY};
    vec_push(&g_there, t);
    return t;
}

/**
 * Free what is kept about a document that has been left, unless its scripts are still at work.
 * @param t (There*)
 * @return (void)
 */
static void there_free(There* t) {
    if (!t->left || t->runs)
        return;
    for (size_t i = 0; i < t->plans.n; i++)
        ext_plan_free(&t->plans.p[i]);
    vec_free(&t->open);
    vec_free(&t->contexts);
    vec_free(&t->plans);
    arena_free(&t->a);
    free(t);
}

/**
 * Forget a document, and end the contexts in it.
 * @param t (There*)
 * @return (void)
 */
static void there_drop(There* t) {
    for (size_t i = 0; i < g_there.n; i++)
        if (g_there.p[i] == t)
            vec_remove(&g_there, i--);
    for (size_t i = 0; i < t->open.n; i++)
        if (t->open.p[i])
            ctx_close(t->open.p[i]);
    t->open.n = t->contexts.n = 0;
    t->left                   = true;
    there_free(t);
}

/**
 * Return the page that shows a document.
 * @param page (u32)
 * @param doc (u32)
 * @return (Page*) or NULL
 */
static Page* page_with(u32 page, u32 doc) {
    Page* p = browser_page(g_browser, page);
    return p && page_document_id(p) == doc && page_web(p) ? p : NULL;
}

/**
 * Return the world of an extension in a document, made when it is not there.
 * @param t (There*)
 * @param p (Page*)
 * @param sh (ExtShared*)
 * @param ctx (u32)
 * @param host (Str)
 * @param c (ExtCtx**) gets the context; may be NULL
 * @return (Web*) or NULL
 */
static Web* world_of(There* t, Page* p, ExtShared* sh, u32 ctx, Str host, ExtCtx** c) {
    Web* w = web_world(page_web(p), sh, sh->m.version < 3);
    char base[80];
    size_t i = 0;
    while (i < t->contexts.n && t->contexts.p[i] != ctx)
        i++;
    if (w && i == t->contexts.n) {
        snprintf(base, sizeof base, "chrome-extension://" STR_FMT, STR_ARG(host));
        vec_push(&t->contexts, ctx);
        vec_push(&t->open, ctx_new(w, sh, ctx, CTX_SCRIPT, str_c(base)));
    }
    if (c)
        *c = w ? t->open.p[i] : NULL;
    return w && t->open.p[i] ? w : NULL;
}

/**
 * Put the sheets of a script into a document.
 * @param p (Page*)
 * @param x (const ExtPlan*)
 * @param s (const ExtScript*)
 * @return (void)
 */
static void sheets_put(Page* p, const ExtPlan* x, const ExtScript* s) {
    for (size_t i = 0; i < s->css.n; i++) {
        const Str css = file_of(p, x, s->css.p[i], true);
        Sheet* sheet =
            css.n ? sheet_parse(css, S(""), s->user_css ? ORIGIN_USER : ORIGIN_AUTHOR) : NULL;
        if (!sheet)
            continue;
        page_inject_sheet(p, sheet, s->user_css);
        Sheeted now = {.page = page_serial(p), .doc = page_document_id(p), .s = sheet};
        snprintf(now.id, sizeof now.id, STR_FMT, STR_ARG(x->id));
        vec_push(&g_sheets, now);
    }
}

/**
 * Run a script of an extension at its time. It may leave the page, or end the frame it is in.
 * @param t (There*) held by the caller
 * @param x (const ExtPlan*) one of its plans
 * @param s (const ExtScript*) of the plan
 * @return (bool) false: the document has been left
 */
static bool script_run(There* t, const ExtPlan* x, const ExtScript* s) {
    for (size_t f = 0; f < s->js.n; f++) {
        Page* p       = t->left ? NULL : page_with(t->page, t->doc);
        ExtShared* sh = p ? shared_of(p, x->id, x->key) : NULL;
        Web* w        = !sh             ? NULL
                        : s->main_world ? page_web(p)
                        : x->ctx        ? world_of(t, p, sh, x->ctx, x->host, NULL)
                                        : NULL;
        if (!w)
            return p != NULL;
        Buf url = {0};
        buf_printf(&url, "chrome-extension://" STR_FMT "/" STR_FMT, STR_ARG(x->id),
                   STR_ARG(s->code ? S("injected") : rooted(s->js.p[f])));
        web_run_script(w, s->code ? s->js.p[f] : file_of(p, x, s->js.p[f], false), buf_str(&url), 1,
                       NULL);
        buf_free(&url);
    }
    return !t->left;
}

/**
 * Run what extensions want to run in a document at some time.
 * @param page (u32)
 * @param doc (u32)
 * @param at (ExtRunAt)
 * @return (void)
 */
static void scripts_run(u32 page, u32 doc, ExtRunAt at) {
    There* t = there_of(page, doc, false);
    if (!t)
        return;
    t->runs++;
    bool here = true;
    for (size_t i = 0; here && i < t->plans.n; i++) {
        const ExtPlan* x = &t->plans.p[i];
        Page* p          = page_with(page, doc);
        for (u32 k = 0; p && at == RUN_START && k < x->n; k++)
            sheets_put(p, x, &x->s[k]);
        for (u32 k = 0; here && k < x->n; k++)
            if (x->s[k].run_at == at)
                here = script_run(t, x, &x->s[k]);
    }
    t->runs--;
    there_free(t);
}

/**
 * Tell the browser of a document.
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param out (Buf*) gets the answer, or NULL
 * @return (void)
 */
static void tell(Page* p, DocPhase phase, u32 doc, Buf* out) {
    Page* at = p;
    Buf b    = {0};
    Pack to  = {.out = &b};
    while (page_parent(at) && str_eq(page_url(at)->scheme, S("about")))
        at = page_parent(at);
    ExtTold t = {.phase  = phase,
                 .page   = page_serial(p),
                 .doc    = doc,
                 .parent = page_parent(p) ? page_serial(page_parent(p)) : 0,
                 .blank  = str_eq(page_url(p)->scheme, S("about")),
                 .failed = page_failed(p),
                 .url    = page_url(p)->href,
                 .counts = page_url(at)->href};
    pack_u32(&to, out ? EXT_STARTED : EXT_PHASE, UINT32_MAX);
    ext_pack_told(&to, &t);
    page_host_ask(p, HOST_EXT, buf_str(&b), out);
    buf_free(&b);
}

/**
 * A document begins: ask what belongs into it, and run the first of it.
 * @param p (Page*)
 * @param doc (u32)
 * @return (void)
 */
static void begin(Page* p, u32 doc) {
    const u32 page = page_serial(p);
    Buf b          = {0};
    tell(p, DOC_STARTED, doc, &b);
    There* t = there_of(page, doc, true);
    Pack r   = {.in = buf_str(&b), .mem = &t->a};
    for (u32 n = pack_u32(&r, 0, SCRIPTS_MAX); n && !r.bad; n--) {
        ExtPlan x = {0};
        ext_pack_plan(&r, &x);
        vec_push(&t->plans, x);
    }
    buf_free(&b);
    if (!r.bad)
        scripts_run(page, doc, RUN_START);
}

/**
 * DocumentHooks of a renderer: something happened to a document.
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param wanted (bool) at its start: there are extensions
 * @return (void)
 */
void ext_there_phase(Page* p, DocPhase phase, u32 doc, bool wanted) {
    const u32 page = page_serial(p);
    if (phase == DOC_STARTED && wanted) {
        g_browser = page_browser(p);
        ctx_host(&(CtxHost){.up = up});
        begin(p, doc);
        return;
    }
    There* t = there_of(page, doc, false);
    if (!t)
        return;
    tell(p, phase, doc, NULL);
    if (phase == DOC_LEFT) {
        there_drop(t);
        for (size_t i = g_sheets.n; i-- > 0;)
            if (g_sheets.p[i].page == page && g_sheets.p[i].doc == doc) {
                sheet_unref(g_sheets.p[i].s);
                vec_remove(&g_sheets, i);
            }
    } else if (phase == DOC_CONTENT) {
        t->idle = now_ms() + IDLE_MS;
        scripts_run(page, doc, RUN_END);
    } else if (phase == DOC_COMPLETE && t->idle > 0) {
        t->idle = 0;
        scripts_run(page, doc, RUN_IDLE);
    }
}

/**
 * Run the scripts for document_idle whose time has come.
 * @param b (Browser*)
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 ext_there_pump(Browser* b, f64 now) {
    f64 next  = INFINITY;
    g_browser = b;
    for (size_t i = 0; i < g_there.n; i++) {
        There* t = g_there.p[i];
        if (t->idle <= 0 || t->idle == INFINITY)
            continue;
        next = MIN(next, t->idle);
        if (now < t->idle)
            continue;
        t->idle = 0;
        scripts_run(t->page, t->doc, RUN_IDLE);
        return now;
    }
    return next;
}

/**
 * Tell whether extensions have something in the document of a page: it does not rest then.
 * @param p (const Page*)
 * @return (bool)
 */
bool ext_there_in_use(const Page* p) {
    for (size_t i = 0; i < g_there.n; i++)
        if (g_there.p[i]->page == page_serial(p) && (g_there.p[i]->plans.n || g_there.p[i]->open.n))
            return true;
    return false;
}

/**
 * Run a script now.
 * @param r (const ExtRun*)
 * @return (void)
 */
static void run_now(const ExtRun* r) {
    Page* p = page_with(r->page, r->doc);
    if (!p)
        return;
    ExtCtx* c = NULL;
    Web* w    = page_web(p);
    if (r->ctx) {
        ExtShared* sh = shared_of(p, r->id, r->key);
        w = sh ? world_of(there_of(r->page, r->doc, true), p, sh, r->ctx, r->host, &c) : NULL;
    }
    if (w && r->n)
        vec_push(&g_asked, ((Asked){r->n, r->page}));
    if (w)
        ctx_run(w, c, r->n, r->code, r->url, r->function, r->args);
}

/**
 * Put a sheet into a document, or take it out.
 * @param s (const ExtPut*)
 * @return (void)
 */
static void sheet_now(const ExtPut* s) {
    Page* p = page_with(s->page, s->doc);
    if (p && s->on) {
        Sheeted now = {.page = s->page, .doc = s->doc, .what = s->what};
        now.s       = sheet_parse(s->css, S(""), s->user ? ORIGIN_USER : ORIGIN_AUTHOR);
        snprintf(now.id, sizeof now.id, STR_FMT, STR_ARG(s->id));
        page_inject_sheet(p, now.s, s->user);
        vec_push(&g_sheets, now);
        return;
    }
    for (size_t i = g_sheets.n; p && i-- > 0;) {
        const Sheeted* x = &g_sheets.p[i];
        if (x->what != s->what || x->page != s->page || x->doc != s->doc ||
            !str_eq(str_c(x->id), s->id))
            continue;
        page_eject_sheet(p, x->s);
        sheet_unref(x->s);
        vec_remove(&g_sheets, i);
        return;
    }
}

/**
 * An extension is gone: end its contexts, and take its sheets out of all documents.
 * @param id (Str)
 * @return (void)
 */
static void ext_gone(Str id) {
    for (size_t i = g_sheets.n; i-- > 0;) {
        const Sheeted* x = &g_sheets.p[i];
        if (!str_eq(str_c(x->id), id))
            continue;
        Page* p = page_with(x->page, x->doc);
        if (p)
            page_eject_sheet(p, x->s);
        sheet_unref(x->s);
        vec_remove(&g_sheets, i);
    }
    for (size_t i = 0; i < g_there.n; i++)
        for (size_t k = g_there.p[i]->plans.n; k-- > 0;)
            if (str_eq(g_there.p[i]->plans.p[k].id, id)) {
                ext_plan_free(&g_there.p[i]->plans.p[k]);
                vec_remove(&g_there.p[i]->plans, k);
            }
    for (size_t i = g_known.n; i-- > 0;)
        if (str_eq(str_c(g_known.p[i].sh->id), id)) {
            atomic_store(&g_known.p[i].sh->gone, true);
            shared_unref(g_known.p[i].sh);
            vec_remove(&g_known, i);
        }
}

/**
 * End a context.
 * @param ctx (u32)
 * @return (void)
 */
static void close_ctx(u32 ctx) {
    for (size_t i = 0; i < g_there.n; i++)
        for (size_t k = 0; k < g_there.p[i]->contexts.n; k++)
            if (g_there.p[i]->contexts.p[k] == ctx && g_there.p[i]->open.p[k]) {
                ctx_close(g_there.p[i]->open.p[k]);
                g_there.p[i]->open.p[k] = NULL;
            }
}

/**
 * Give a message to the context it is for, as a task of its document.
 * @param m (const ExtWire*)
 * @return (void)
 */
static void wire_give(const ExtWire* m) {
    for (size_t i = 0; i < g_there.n; i++)
        for (size_t k = 0; k < g_there.p[i]->contexts.n; k++) {
            Page* p = g_there.p[i]->contexts.p[k] == m->ctx
                          ? page_with(g_there.p[i]->page, g_there.p[i]->doc)
                          : NULL;
            if (!p)
                continue;
            ExtWire* own = wire_new((WireKind)m->kind, m->ctx, m->n, m->name, m->body);
            own->only    = m->only;
            web_inbox_post(web_inbox(page_web(p)), 0, ctx_wire, free, own);
            return;
        }
}

/**
 * RendererHost.called with HOST_EXT.
 * @param p (Page*)
 * @param bytes (Str)
 * @return (void)
 */
void ext_there_called(Page* p, Str bytes) {
    Arena a   = {0};
    Pack r    = {.in = bytes, .mem = &a};
    ExtRun s  = {0};
    ExtPut c  = {0};
    ExtWire m = {0};
    Str id    = {0};
    u64 perms = 0;
    g_browser = page_browser(p);
    switch ((ExtSays)pack_u32(&r, 0, EXT_SAYS - 1)) {
    case EXT_WIRE:
        ext_pack_wire(&r, &m);
        if (!r.bad)
            wire_give(&m);
        break;
    case EXT_RUN:
        ctx_host(&(CtxHost){.up = up});
        ext_pack_run(&r, &s);
        if (!r.bad)
            run_now(&s);
        break;
    case EXT_SHEET:
        ext_pack_put(&r, &c);
        if (!r.bad)
            sheet_now(&c);
        break;
    case EXT_CLOSE:
        close_ctx(pack_u32(&r, 0, UINT32_MAX));
        break;
    case EXT_GONE:
        pack_text(&r, &id);
        ext_gone(id);
        break;
    case EXT_PERMS:
        pack_text(&r, &id);
        pack_raw(&r, &perms, sizeof perms);
        for (size_t i = 0; !r.bad && i < g_known.n; i++)
            if (str_eq(str_c(g_known.p[i].sh->id), id))
                atomic_store(&g_known.p[i].sh->perms, perms);
        break;
    default:
        break;
    }
    arena_free(&a);
}
