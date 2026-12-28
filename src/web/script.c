#include "event.h"
#include "fetch.h"

/**
 * Run a classic script and its microtask checkpoint; exceptions are reported, not returned.
 * @param w (Web*)
 * @param src (Str)
 * @param url (Str)
 * @param line (int)
 * @param current (Element*)
 * @return (void)
 */
void web_run_script(Web* w, Str src, Str url, int line, Element* current) {
    if (w->dead)
        return;
    Element* old      = w->current_script;
    w->current_script = current;
    if (current)
        current->n.pins++;
    web_enter(w);
    Web* was     = web_world_set(w->rt, w);
    JSValue hold = web_window(w);
    if (js_is_exception(js_eval(w->cx, src, url, line, JS_EVAL_SCRIPT)))
        web_report_pending(w);
    w->rt->world = was;
    web_leave(w);
    if (current && !w->dead)
        current->n.pins--;
    w->current_script = old;
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Return true if d is the live document of a page that has scripting on.
 * @param d (Document*)
 * @return (bool)
 */
bool web_may_run_scripts(Document* d) {
    Web* w = d ? web_doc(d)->w : NULL;
    return w && !w->dead && w->page && w->doc == d && page_scripting(w->page);
}

/**
 * Return true for an HTML or SVG script element.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_script(const Node* n) { return el_is(n, T_script) || el_is_svg(n, T_script); }

/**
 * Mark a script not made by the parser as "force async", unless it has the async attribute.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_script_unstarted(Web* w, Element* e) {
    nodex(&e->n)->force_async = !el_has(e, A_async);
    web_trust_script(w, &e->n);
}

/**
 * Queue a script that may have become ready to run and pin its node.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @return (void)
 */
static void candidate(WebRT* rt, Node* n) {
    if (n->already_started || n->parser_inserted)
        return;
    n->pins++;
    vec_push(&rt->pending, n);
}

/**
 * Queue the scripts, and from script also the iframes, in a tree that was just inserted.
 * @param w (Web*)
 * @param root (Node*)
 * @return (void)
 */
void web_script_inserted(Web* w, Node* root) {
    if (!w->page || root->doc != w->doc)
        return;
    if (root->parent && is_script(root->parent))
        candidate(w->rt, root->parent);
    bool scripted = w->rt->depth > 0;
    for (Node* n = root; n; n = node_walk(n, root, false)) {
        if (is_script(n))
            candidate(w->rt, n);
        else if (scripted && el_is(n, T_iframe)) {
            n->pins++;
            vec_push(&w->rt->pending, n);
        }
    }
}

/**
 * Prepare the queued scripts and fire the load events of blank iframes, in order.
 * @param w (Web*)
 * @return (void)
 */
void web_run_pending_scripts(Web* w) {
    WebRT* rt = w->rt;
    if (rt->moving)
        return;
    Web* was    = web_world_set(rt, NULL);
    Node** list = rt->pending.p;
    size_t n    = rt->pending.n;
    memset(&rt->pending, 0, sizeof rt->pending);
    JSValue hold = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < n; i++)
        js_array_push(w->cx, hold, web_wrap_node(w, list[i]));
    for (size_t i = 0; i < n; i++) {
        Node* s = web_unwrap_node(js_get_index(w->cx, hold, (u32)i));
        if (!s)
            continue;
        s->pins--;
        if (el_is(s, T_iframe)) {
            if (s->in_document && page_take_blank_load((Element*)s))
                web_dispatch_simple(web_of_node(s), s, S("load"), (EventInit){0});
            continue;
        }
        if (s->in_document && !s->already_started && web_may_run_scripts(s->doc)) {
            NodeX* x = nodex_get(s);
            page_prepare_script(web_doc(s->doc)->w->page, (Element*)s, x && x->force_async);
        }
    }
    free(list);
    rt->world = was;
}

typedef struct Rule {
    Str key, url;
} Rule;

typedef VEC(Rule) Rules;

typedef struct Scope {
    Str prefix;
    Rules rules;
} Scope;
typedef struct Mod Mod;
typedef struct Load Load;

struct WebModules {
    Rules imports;
    VEC(Scope) scopes;
    Rules integrity;
    Map resolved;
    VEC(Mod*) mods;
    Map by_url;
    VEC(Load*) loads;
};

/**
 * Return the module state of w, created at the first use.
 * @param w (Web*)
 * @return (struct WebModules*)
 */
static struct WebModules* mods(Web* w) {
    if (!w->mods)
        w->mods = xcalloc(1, sizeof *w->mods);
    return w->mods;
}

/**
 * Return an owned, NUL-terminated copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str dup(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Add a rule with copied strings, sorted by descending key; the first of a key stays.
 * @param r (Rules*)
 * @param key (Str)
 * @param url (Str)
 * @return (void)
 */
static void add_rule(Rules* r, Str key, Str url) {
    size_t lo = 0, hi = r->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int c    = str_cmp(r->p[m].key, key);
        if (!c)
            return;
        if (c > 0)
            lo = m + 1;
        else
            hi = m;
    }
    vec_insert(r, lo, (Rule){dup(key), url.p ? dup(url) : (Str){0}});
}

/**
 * Free the rules and their strings.
 * @param r (Rules*)
 * @return (void)
 */
static void free_rules(Rules* r) {
    for (size_t i = 0; i < r->n; i++) {
        free((char*)r->p[i].key.p);
        free((char*)r->p[i].url.p);
    }
    vec_free(r);
}

/**
 * Append the URL that a specifier spells to out; false if it is a bare specifier.
 * @param spec (Str)
 * @param base (Str)
 * @param out (Buf*)
 * @param special (bool*)
 * @return (bool)
 */
static bool url_like(Str spec, Str base, Buf* out, bool* special) {
    Url b, u;
    bool rel = str_starts(spec, S("/")) || str_starts(spec, S("./")) || str_starts(spec, S("../")),
         ok;
    if (rel) {
        if (!url_parse(base, NULL, &b))
            return false;
        ok = url_parse(spec, &b, &u);
        url_free(&b);
    } else
        ok = url_parse(spec, NULL, &u);
    if (!ok)
        return false;
    buf_puts(out, u.href);
    if (special)
        *special = url_is_special(&u);
    url_free(&u);
    return true;
}

/**
 * Return true if a module with this specifier, or below this prefix, was already resolved.
 * @param w (Web*)
 * @param key (Str)
 * @return (bool)
 */
static bool used_before(Web* w, Str key) {
    Map* m = &mods(w)->resolved;
    if (map_has(m, key))
        return true;
    if (str_ends(key, S("/")))
        for (size_t i = 0; i < m->cap; i++)
            if (m->ents[i].used && str_starts(m->ents[i].key, key))
                return true;
    return false;
}

/**
 * Add the entries of an import map object to out; integrity keeps the values as they are.
 * @param w (Web*)
 * @param map (JSValue)
 * @param base (Str)
 * @param out (Rules*)
 * @param integrity (bool)
 * @return (void)
 */
static void read_rules(Web* w, JSValue map, Str base, Rules* out, bool integrity) {
    JSContext* cx = w->cx;
    JSValue keys  = js_own_keys(cx, map);
    for (i64 i = 0, n = js_length(cx, keys); i < n && out->n < 100000; i++) {
        Arena a    = {0};
        JSValue kv = js_get_index(cx, keys, (u32)i), v = js_get_v(cx, map, kv);
        Str key = arena_str(&a, js_str_atomic(cx, kv)),
            val = js_is_string(v) ? arena_str(&a, js_str_atomic(cx, v)) : (Str){0};
        Buf k = {0}, u = {0};
        if (integrity) {
            if (url_like(key, base, &k, NULL) && val.p)
                add_rule(out, buf_str(&k), val);
        } else if (key.n) {
            if (!url_like(key, base, &k, NULL)) {
                k.n = 0;
                buf_puts(&k, key);
            }
            bool ok = val.p && url_like(val, base, &u, NULL) &&
                      !(str_ends(key, S("/")) && !str_ends(buf_str(&u), S("/")));
            if (!used_before(w, buf_str(&k)))
                add_rule(out, buf_str(&k), ok ? buf_str(&u) : (Str){0});
        }
        buf_free(&k);
        buf_free(&u);
        arena_free(&a);
    }
}

/**
 * Merge an import map into that of w; a malformed one is reported as an error.
 * @param w (Web*)
 * @param json (Str)
 * @return (void)
 */
void web_set_import_map(Web* w, Str json) {
    if (w->dead || !w->doc)
        return;
    JSContext* cx = w->cx;
    JSValue m     = js_json_parse(cx, json);
    if (js_is_exception(m)) {
        web_report_pending(w);
        return;
    }
    const char* bad = NULL;
    JSValue im = 0, sc = 0, in = 0;
    if (!js_is_object(m) || js_is_array(cx, m))
        bad = "Failed to parse import map: top-level value must be a JSON object";
    else {
#define PART(v, n)                                                                                 \
    if (js_has_own(cx, m, S(n)) > 0) {                                                             \
        v = js_get(cx, m, S(n));                                                                   \
        if (!js_is_object(v) || js_is_array(cx, v))                                                \
            bad = "Failed to parse import map: \"" n "\" top-level key must be a JSON object.";    \
    }
        PART(im, "imports") PART(sc, "scopes") PART(in, "integrity")
    }
    JSValue keys = sc && !bad ? js_own_keys(cx, sc) : 0;
    i64 ns       = keys ? js_length(cx, keys) : 0;
    for (i64 i = 0; i < ns; i++) {
        JSValue v = js_get_v(cx, sc, js_get_index(cx, keys, (u32)i));
        if (!js_is_object(v) || js_is_array(cx, v))
            bad = "Failed to parse import map: the value of a scope must be a JSON object.";
    }
    if (bad) {
        js_throw_error(cx, JS_TYPE_ERROR, "%s", bad);
        web_report_pending(w);
        return;
    }
    struct WebModules* M = mods(w);
    Str base             = w->doc->base_url;
    if (im)
        read_rules(w, im, base, &M->imports, false);
    if (in)
        read_rules(w, in, base, &M->integrity, true);
    for (i64 i = 0; i < ns && i < 10000; i++) {
        JSValue kv = js_get_index(cx, keys, (u32)i);
        Url b, u;
        if (!url_parse(base, NULL, &b))
            break;
        bool ok = url_parse(js_str_atomic(cx, kv), &b, &u);
        url_free(&b);
        if (!ok)
            continue;
        size_t at = 0;
        while (at < M->scopes.n && str_cmp(M->scopes.p[at].prefix, u.href) > 0)
            at++;
        if (at == M->scopes.n || !str_eq(M->scopes.p[at].prefix, u.href))
            vec_insert(&M->scopes, at, (Scope){.prefix = dup(u.href)});
        url_free(&u);
        read_rules(w, js_get_v(cx, sc, kv), base, &M->scopes.p[at].rules, false);
    }
}

/**
 * Return the base URL of a script: the document's base for an inline script, else its own URL.
 * @param w (Web*)
 * @param url (Str)
 * @return (Str)
 */
static Str base_of(Web* w, Str url) {
    return w->doc && str_eq(url, w->doc->url) ? w->doc->base_url : url;
}

/**
 * 1 found, 0 no match, -1 threw
 * @param w (Web*)
 * @param r (const Rules*)
 * @param spec (Str)
 * @param plain (bool)
 * @param out (Buf*)
 * @return (int)
 */
static int match(Web* w, const Rules* r, Str spec, bool plain, Buf* out) {
    for (size_t i = 0; i < r->n; i++) {
        const Rule* x = &r->p[i];
        bool exact    = str_eq(x->key, spec);
        if (!exact && !(plain && str_ends(x->key, S("/")) && str_starts(spec, x->key)))
            continue;
        if (!x->url.p) {
            js_throw_error(w->cx, JS_TYPE_ERROR,
                           "Failed to resolve module specifier \"" STR_FMT
                           "\": the import map entry for \"" STR_FMT
                           "\" is blocked by a null value.",
                           STR_ARG(spec), STR_ARG(x->key));
            return -1;
        }
        if (exact) {
            buf_puts(out, x->url);
            return 1;
        }
        Url b, u;
        bool ok = url_parse(x->url, NULL, &b);
        if (ok) {
            ok = url_parse(str_sub(spec, x->key.n, spec.n), &b, &u);
            url_free(&b);
        }
        if (ok) {
            ok = str_starts(u.href, x->url);
            if (ok)
                buf_puts(out, u.href);
            url_free(&u);
        }
        if (ok)
            return 1;
        js_throw_error(w->cx, JS_TYPE_ERROR,
                       "Failed to resolve module specifier \"" STR_FMT
                       "\": the resolved URL is not below \"" STR_FMT "\".",
                       STR_ARG(spec), STR_ARG(x->url));
        return -1;
    }
    return 0;
}

/**
 * Append the URL of a module specifier to out, through the import map; false = threw.
 * @param w (Web*)
 * @param spec (Str)
 * @param base (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool resolve(Web* w, Str spec, Str base, Buf* out) {
    struct WebModules* M = mods(w);
    Buf as               = {0};
    bool special = false, is_url = url_like(spec, base, &as, &special);
    Str norm = is_url ? buf_str(&as) : spec;
    int got  = 0;
    for (size_t i = 0; i < M->scopes.n && !got; i++) {
        Str p = M->scopes.p[i].prefix;
        if (str_eq(p, base) || (str_ends(p, S("/")) && str_starts(base, p)))
            got = match(w, &M->scopes.p[i].rules, norm, !is_url || special, out);
    }
    if (!got)
        got = match(w, &M->imports, norm, !is_url || special, out);
    if (!got && is_url) {
        buf_puts(out, norm);
        got = 1;
    }
    if (!got) {
        js_throw_error(w->cx, JS_TYPE_ERROR,
                       "Failed to resolve module specifier \"" STR_FMT
                       "\". Relative references must start with either \"/\", \"./\", or \"../\".",
                       STR_ARG(spec));
        got = -1;
    }
    if (got > 0 && M->resolved.n < 100000)
        map_set(&M->resolved, norm, M);
    buf_free(&as);
    return got > 0;
}

typedef enum { MOD_FETCHING, MOD_FAILED, MOD_BROKEN, MOD_READY } ModState;

struct Mod {
    Web* w;
    Str url, type;
    CredMode cred;
    bool lazy;
    Str policy, importer;
    ModState state;
    JSValue mod, error;
    NetRequest* req;
    Buf body;
    bool bad;
    Str final;
    VEC(Mod*) deps;
    VEC(Load*) waiting;
};

struct Load {
    Web* w;
    Mod* root;
    Map seen;
    u32 pending;
    bool failed, broken;
    Element* script;
    JSValue script_js, promise;
};

/**
 * Mark the module records, errors and pending loads of w.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_modules_trace(JSTracer* t, Web* w) {
    struct WebModules* M = w->mods;
    if (!M)
        return;
    for (size_t i = 0; i < M->mods.n; i++) {
        js_trace(t, M->mods.p[i]->mod);
        js_trace(t, M->mods.p[i]->error);
    }
    for (size_t i = 0; i < M->loads.n; i++) {
        js_trace(t, M->loads.p[i]->script_js);
        js_trace(t, M->loads.p[i]->promise);
    }
}

/**
 * Free a load.
 * @param l (Load*)
 * @return (void)
 */
static void load_free(Load* l) {
    map_free(&l->seen);
    free(l);
}

/**
 * Cancel the module fetches of w and free its module state.
 * @param w (Web*)
 * @return (void)
 */
void web_modules_free(Web* w) {
    struct WebModules* M = w->mods;
    if (!M)
        return;
    w->mods = NULL;
    for (size_t i = 0; i < M->mods.n; i++) {
        Mod* m = M->mods.p[i];
        if (m->req)
            web_fetch_cancel(w, m->req);
        buf_free(&m->body);
        free((char*)m->url.p);
        free((char*)m->type.p);
        free((char*)m->final.p);
        free((char*)m->policy.p);
        free((char*)m->importer.p);
        vec_free(&m->deps);
        vec_free(&m->waiting);
        free(m);
    }
    for (size_t i = 0; i < M->loads.n; i++)
        load_free(M->loads.p[i]);
    vec_free(&M->mods);
    vec_free(&M->loads);
    free_rules(&M->imports);
    free_rules(&M->integrity);
    for (size_t i = 0; i < M->scopes.n; i++) {
        free((char*)M->scopes.p[i].prefix.p);
        free_rules(&M->scopes.p[i].rules);
    }
    vec_free(&M->scopes);
    map_free(&M->by_url);
    map_free(&M->resolved);
    free(M);
}

typedef struct From {
    CredMode cred;
    Str policy, referrer;
    bool lazy;
} From;

static Mod* get_module(Web* w, Str url, Str type, const From* from);

/**
 * Return true if a "type" import attribute is absent or one that we support.
 * @param type (Str)
 * @return (bool)
 */
static bool type_ok(Str type) {
    return !type.p || str_eq(type, S("json")) || str_eq(type, S("text")) || str_eq(type, S("css"));
}

/**
 * Mark a module as broken and take the pending exception as its error.
 * @param m (Mod*)
 * @return (void)
 */
static void mod_broken(Mod* m) {
    m->state = MOD_BROKEN;
    m->error = js_take_exception(m->w->cx);
}

/**
 * Compile the source of a module, resolve its imports and start to load them.
 * @param m (Mod*)
 * @param src (Str)
 * @return (void)
 */
static void mod_source(Mod* m, Str src) {
    Web* w        = m->w;
    JSContext* cx = w->cx;
    Str url       = m->final.p ? m->final : m->url;
    if (str_eq(m->type, S("json"))) {
        m->mod = js_module_json(cx, src, url);
        if (js_is_exception(m->mod))
            mod_broken(m);
        else
            m->state = MOD_READY;
        return;
    }
    if (str_eq(m->type, S("text"))) {
        m->mod   = js_module_value(cx, js_string(cx, src));
        m->state = MOD_READY;
        return;
    }
    if (str_eq(m->type, S("css"))) {
        JSValue sheet = web_css_module(w, src, url);
        if (js_is_exception(sheet))
            mod_broken(m);
        else {
            m->mod   = js_module_value(cx, sheet);
            m->state = MOD_READY;
        }
        return;
    }
    JSValue v = js_module_compile(cx, src, url);
    if (js_is_exception(v)) {
        mod_broken(m);
        return;
    }
    m->mod        = v;
    int n         = js_module_nrequests(v);
    VEC(Str) urls = {0};
    Arena a       = {0};
    bool ok       = true;
    for (int i = 0; i < n && ok; i++) {
        Str type = js_module_request_type(cx, v, i);
        if (type.p)
            type = arena_str(&a, type);
        if (!type_ok(type)) {
            js_throw_error(cx, JS_TYPE_ERROR, "\"" STR_FMT "\" is not a valid module type.",
                           STR_ARG(type));
            ok = false;
            break;
        }
        Buf u = {0};
        ok    = resolve(w, arena_str(&a, js_module_request(cx, v, i)), base_of(w, url), &u);
        if (ok) {
            vec_push(&urls, arena_str(&a, buf_str(&u)));
            vec_push(&urls, type);
        }
        buf_free(&u);
    }
    if (!ok)
        mod_broken(m);
    else {
        m->state  = MOD_READY;
        From from = {m->cred, m->policy, base_of(w, url), m->lazy};
        for (int i = 0; i < n; i++)
            vec_push(&m->deps, get_module(w, urls.p[2 * i], urls.p[2 * i + 1], &from));
    }
    vec_free(&urls);
    arena_free(&a);
}

static void load_finish(Load* l);

/**
 * Walk the graph from first and count the modules that the load still has to wait for.
 * @param l (Load*)
 * @param first (Mod*)
 * @return (void)
 */
static void load_visit(Load* l, Mod* first) {
    VEC(Mod*) todo = {0};
    vec_push(&todo, first);
    while (todo.n) {
        Mod* m  = vec_pop(&todo);
        Str key = {(const char*)&m, sizeof m};
        if (map_has(&l->seen, key))
            continue;
        map_set(&l->seen, key, m);
        switch (m->state) {
        case MOD_FETCHING:
            l->pending++;
            vec_push(&m->waiting, l);
            break;
        case MOD_FAILED:
            l->failed = true;
            break;
        case MOD_BROKEN:
            l->broken = true;
            break;
        case MOD_READY:
            for (size_t i = m->deps.n; i-- > 0;)
                vec_push(&todo, m->deps.p[i]);
            break;
        }
    }
    vec_free(&todo);
}

/**
 * Which error to report depends on the root, not on what arrived first: the first one in the order
 * of the import statements.
 * @param root (Mod*)
 * @param lost (bool*) set when a part could not be loaded; may be NULL
 * @return (JSValue)
 */
static JSValue first_error(Mod* root, bool* lost) {
    VEC(Mod*) todo = {0};
    Map seen       = {0};
    JSValue e      = 0;
    vec_push(&todo, root);
    while (todo.n && !e) {
        Mod* m  = vec_pop(&todo);
        Str key = {(const char*)&m, sizeof m};
        if (map_has(&seen, key))
            continue;
        map_set(&seen, key, m);
        if (m->state == MOD_BROKEN)
            e = m->error;
        if (lost && m->state == MOD_FAILED)
            *lost = true;
        for (size_t i = m->deps.n; i-- > 0;)
            vec_push(&todo, m->deps.p[i]);
    }
    vec_free(&todo);
    map_free(&seen);
    return e;
}

/**
 * Continue the loads that waited for m, which just left MOD_FETCHING.
 * @param m (Mod*)
 * @return (void)
 */
static void mod_settled(Mod* m) {
    Web* w    = m->w;
    Load** ls = m->waiting.p;
    size_t n  = m->waiting.n;
    memset(&m->waiting, 0, sizeof m->waiting);
    for (size_t i = 0; i < n; i++) {
        ls[i]->pending--;
        map_del(&ls[i]->seen, (Str){(const char*)&m, sizeof m});
        load_visit(ls[i], m);
    }
    for (size_t i = 0; i < n && !w->dead; i++)
        if (!ls[i]->pending)
            load_finish(ls[i]);
    free(ls);
}

/**
 * Check status and MIME type of a module response; keep its referrer policy and final URL.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    Mod* m = ud;
    MimeType t;
    bool typed = headers_extract_mime(&r->headers, &t);
    Str policy = referrer_policy_parse(&r->headers);
    if (policy.n) {
        free((char*)m->policy.p);
        m->policy = dup(policy);
    }
    const bool held = web_worker_headers(m->w, m->url, r);
    bool file       = str_starts(m->url, S("file:"));
    m->bad          = !held || (!file && (r->status < 200 || r->status > 299)) ||
                      !(file || str_eq(m->type, S("text")) ||
                        (typed && (str_eq(m->type, S("json"))  ? mime_is_json(t.essence)
                                   : str_eq(m->type, S("css")) ? str_ieq(t.essence, S("text/css"))
                                                               : mime_is_javascript(t.essence))));
    if (typed)
        mime_free(&t);
    if (r->url.href.n && !r->url.has_fragment)
        m->final = dup(r->url.href);
}

/**
 * The next import of it tries again.
 * @param m (Mod*)
 * @return (void)
 */
static void failed(Mod* m) {
    m->state = MOD_FAILED;
    Buf k    = {0};
    buf_puts(&k, m->type);
    buf_putc(&k, ' ');
    buf_puts(&k, m->url);
    if (map_get(&mods(m->w)->by_url, buf_str(&k)) == m)
        map_del(&mods(m->w)->by_url, buf_str(&k));
    buf_free(&k);
}

/**
 * Collect the body of a module response.
 * @param ud (void*)
 * @param chunk (Str)
 * @return (void)
 */
static void on_data(void* ud, Str chunk) { buf_puts(&((Mod*)ud)->body, chunk); }

/**
 * Decode a fetched module as UTF-8, compile it and continue the loads that wait for it.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Mod* m = ud;
    Web* w = m->w;
    m->req = NULL;
    if (w->dead)
        return;
    if (err || m->bad)
        failed(m);
    else {
        Buf text      = {0};
        EncDecoder* d = enc_decoder_new("UTF-8", false, false);
        enc_decode(d, buf_str(&m->body), true, &text);
        enc_decoder_free(d);
        mod_source(m, buf_str(&text));
        buf_free(&text);
    }
    buf_free(&m->body);
    web_enter(w);
    JSValue hold = web_window(w);
    mod_settled(m);
    web_leave(w);
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Create a module owned by w; keep enters it in the module map under its type and URL.
 * @param w (Web*)
 * @param url (Str)
 * @param type (Str)
 * @param keep (bool)
 * @return (Mod*)
 */
static Mod* mod_new(Web* w, Str url, Str type, bool keep) {
    Mod* m  = xcalloc(1, sizeof *m);
    m->w    = w;
    m->url  = dup(url);
    m->type = dup(type);
    vec_push(&mods(w)->mods, m);
    if (keep) {
        Buf k = {0};
        buf_puts(&k, type);
        buf_putc(&k, ' ');
        buf_puts(&k, url);
        map_set(&mods(w)->by_url, buf_str(&k), m);
        buf_free(&k);
    }
    return m;
}

/**
 * Return the module for a URL and type from the module map, or NULL.
 * @param w (Web*)
 * @param url (Str)
 * @param type (Str)
 * @return (Mod*)
 */
static Mod* find_module(Web* w, Str url, Str type) {
    Buf k = {0};
    buf_puts(&k, type);
    buf_putc(&k, ' ');
    buf_puts(&k, url);
    Mod* m = map_get(&mods(w)->by_url, buf_str(&k));
    buf_free(&k);
    return m;
}

/**
 * Return the module for a URL and type; the first request for it starts the fetch.
 * @param w (Web*)
 * @param url (Str)
 * @param type (Str)
 * @param from (const From*)
 * @return (Mod*)
 */
static Mod* get_module(Web* w, Str url, Str type, const From* from) {
    Mod* m = find_module(w, url, type);
    if (m)
        return m;
    m            = mod_new(w, url, type, true);
    bool revoked = str_starts(url, S("blob:")) && !web_blob_url_live(url);
    if ((!w->page && !w->worker) || revoked) {
        failed(m);
        return m;
    }
    m->cred     = from->cred;
    m->lazy     = from->lazy;
    m->policy   = dup(from->policy);
    m->importer = dup(from->referrer);
    Buf o       = {0};
    web_origin(w, &o);
    Str integrity   = S("");
    const Rules* in = &mods(w)->integrity;
    for (size_t i = 0; i < in->n; i++)
        if (str_eq(in->p[i].key, url))
            integrity = in->p[i].url;
    Headers h = {0};
    if (type.n)
        headers_add(&h, S("Accept"),
                    str_eq(type, S("json"))  ? S("application/json,*/*;q=0.5")
                    : str_eq(type, S("css")) ? S("text/css,*/*;q=0.1")
                                             : S("text/plain,*/*;q=0.5"));
    NetFetch f      = {.method          = S("GET"),
                       .url             = m->url,
                       .origin          = buf_str(&o),
                       .referrer        = m->importer,
                       .referrer_policy = m->policy,
                       .headers         = type.n ? &h : NULL,
                       .integrity       = integrity,
                       .mode            = MODE_CORS,
                       .cred            = m->cred,
                       .dest            = str_eq(type, S("css")) ? S("style")
                                          : type.n               ? m->type
                                                                 : S("script"),
                       .priority        = from->lazy ? -1 : 5};
    NetCallbacks cb = {m, on_headers, on_data, on_done, NULL};
    NetRequest* r   = web_fetch(w, &f, &cb);
    if (m->state == MOD_FETCHING) {
        m->req = r;
        if (!r)
            failed(m);
    }
    headers_free(&h);
    buf_free(&o);
    return m;
}

/**
 * Tell the engine which module each import statement of a loaded graph means.
 * @param l (Load*)
 * @return (void)
 */
static void link_graph(Load* l) {
    for (size_t i = 0; i < l->seen.cap; i++)
        if (l->seen.ents[i].used) {
            Mod* m = l->seen.ents[i].val;
            for (size_t k = 0; k < m->deps.n; k++)
                js_module_set_request(l->w->cx, m->mod, (int)k, m->deps.p[k]->mod);
        }
}

/**
 * Promise callback: report the reason as an uncaught exception.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue report_reason(JSCall* c) {
    Web* w = web_of(c->cx);
    if (w && !w->dead)
        web_report_exception(w, js_argn(c, 0));
    return JS_UNDEFINED;
}

/**
 * Promise callback of import(): resolve the promise with the module namespace.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue got_namespace(JSCall* c) {
    js_resolve(c->cx, js_closure_get(c->callee, 0),
               js_module_namespace(c->cx, js_closure_get(c->callee, 1)));
    return JS_UNDEFINED;
}

/**
 * Promise callback of import(): reject the promise with the same reason.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue got_reason(JSCall* c) {
    js_reject(c->cx, js_closure_get(c->callee, 0), js_argn(c, 0));
    return JS_UNDEFINED;
}

/**
 * Finish and free a load: evaluate its graph, or report the failure to script or promise.
 * @param l (Load*)
 * @return (void)
 */
static void load_finish(Load* l) {
    Web* w               = l->w;
    JSContext* cx        = w->cx;
    struct WebModules* M = w->mods;
    for (size_t i = 0; i < M->loads.n; i++)
        if (M->loads.p[i] == l) {
            vec_remove(&M->loads, i);
            break;
        }
    JSValue script = l->script_js, promise = l->promise,
            error = l->broken && !l->failed ? first_error(l->root, NULL) : 0;
    if (!l->failed && !error)
        link_graph(l);
    Mod* root   = l->root;
    bool failed = l->failed, external = script && l->script && el_has(l->script, A_src);
    load_free(l);
    if (promise) {
        if (failed)
            js_throw_error(cx, JS_TYPE_ERROR,
                           "Failed to fetch dynamically imported module: " STR_FMT,
                           STR_ARG(root->url));
        if (failed)
            error = js_take_exception(cx);
        if (error) {
            js_reject(cx, promise, error);
            return;
        }
    }
    if (failed) {
        if (script)
            web_fire(w, script, S("error"), (EventInit){0});
        return;
    }
    if (error)
        web_report_exception(w, error);
    else {
        JSValue mod = root->mod;
        web_enter(w);
        w->rt->no_write++;
        JSValue r = js_module_evaluate(cx, mod);
        w->rt->no_write--;
        if (js_is_exception(r)) {
            r = js_promise_new(cx);
            js_reject(cx, r, js_take_exception(cx));
        }
        if (promise) {
            JSValue caps[2] = {promise, mod};
            js_promise_then(cx, r, js_closure(cx, S(""), got_namespace, 1, 0, caps, 2),
                            js_closure(cx, S(""), got_reason, 1, 0, caps, 2));
        } else
            js_promise_then(cx, r, JS_UNDEFINED, js_function(cx, S(""), report_reason, 1, 0, NULL));
        web_leave(w);
        if (script && w->rt->depth == 1) {
            w->rt->depth = 0;
            web_microtasks(w);
            w->rt->depth = 1;
        }
    }
    if (external && !w->dead)
        web_fire(w, script, S("load"), (EventInit){0});
}

/**
 * Load the graph of root for a script element or an import() promise, whichever is given.
 * @param w (Web*)
 * @param root (Mod*)
 * @param script (Element*)
 * @param promise (JSValue)
 * @return (void)
 */
static void start(Web* w, Mod* root, Element* script, JSValue promise) {
    Load* l      = xcalloc(1, sizeof *l);
    l->w         = w;
    l->root      = root;
    l->script    = script;
    l->script_js = script ? web_wrap_node(w, &script->n) : 0;
    l->promise   = promise;
    vec_push(&mods(w)->loads, l);
    load_visit(l, root);
    if (!l->pending)
        load_finish(l);
}

/**
 * Run a module script with this source; an external one goes into the module map.
 * @param w (Web*)
 * @param src (Str)
 * @param url (Str)
 * @param script (Element*)
 * @return (void)
 */
void web_run_module(Web* w, Str src, Str url, Element* script) {
    if (w->dead || !w->doc)
        return;
    web_enter(w);
    JSValue hold  = web_window(w);
    bool external = script && el_has(script, A_src);
    Mod* m        = external ? find_module(w, url, S("")) : NULL;
    if (!m) {
        m         = mod_new(w, url, S(""), external);
        m->cred   = script && str_ieq(el_get(script, A_crossorigin), S("use-credentials"))
                        ? CRED_INCLUDE
                        : CRED_SAME_ORIGIN;
        m->policy = dup(script ? el_get(script, A_referrerpolicy) : S(""));
        mod_source(m, src);
    }
    start(w, m, script, 0);
    web_leave(w);
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Return the base URL of a referrer; code of unknown origin counts as the document's.
 * @param w (Web*)
 * @param referrer (Str)
 * @return (Str)
 */
static Str known_base(Web* w, Str referrer) {
    Url r;
    Str base = base_of(w, referrer);
    if (!url_parse(base, NULL, &r))
        return web_base_url(w);
    url_free(&r);
    return base;
}

/**
 * Host hook of import(): resolve and load the module, then settle the promise.
 * @param cx (JSContext*)
 * @param referrer (Str)
 * @param specifier (Str)
 * @param type (Str)
 * @param promise (JSValue)
 * @return (void)
 */
static void import_dynamic(JSContext* cx, Str referrer, Str specifier, Str type, JSValue promise) {
    Web* w = web_of(cx);
    Buf u  = {0};
    if (!w || w->dead || (!w->doc && !w->worker) || web_worker_service(w->worker)) {
        js_throw_error(cx, JS_TYPE_ERROR, "Cannot import modules in this context");
        js_reject(cx, promise, js_take_exception(cx));
        return;
    }
    bool ok = type_ok(type);
    if (!ok)
        js_throw_error(cx, JS_TYPE_ERROR, "\"" STR_FMT "\" is not a valid module type.",
                       STR_ARG(type));
    else {
        ok = resolve(w, specifier, known_base(w, referrer), &u);
    }
    if (!ok)
        js_reject(cx, promise, js_take_exception(cx));
    else {
        Mod* by   = find_module(w, referrer, S(""));
        From from = {by ? by->cred : CRED_SAME_ORIGIN, by ? by->policy : S(""),
                     known_base(w, referrer), true};
        start(w, get_module(w, buf_str(&u), type, &from), NULL, promise);
    }
    buf_free(&u);
}

/**
 * Implement import.meta.resolve(); the closure holds the URL of the module.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue meta_resolve(JSCall* c) {
    Web* w   = web_of(c->cx);
    Arena a  = {0};
    Str spec = js_to_str(c->cx, js_argn(c, 0), &a);
    if (!spec.p) {
        arena_free(&a);
        return JS_EXCEPTION;
    }
    Str base  = arena_str(&a, js_str_atomic(c->cx, js_closure_get(c->callee, 0)));
    Buf u     = {0};
    JSValue v = w && !w->dead && resolve(w, spec, base_of(w, base), &u)
                    ? js_string(c->cx, buf_str(&u))
                : js_has_exception(c->cx) ? JS_EXCEPTION
                                          : JS_UNDEFINED;
    buf_free(&u);
    arena_free(&a);
    return v;
}

/**
 * Host hook: define url and resolve on import.meta.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param url (Str)
 * @param meta (JSValue)
 * @return (void)
 */
static void import_meta(JSContext* cx, JSValue mod, Str url, JSValue meta) {
    Web* w    = web_of(cx);
    JSValue u = js_string(cx, w ? base_of(w, url) : url), raw = js_string(cx, url);
    js_set(cx, meta, S("url"), u);
    js_set(cx, meta, S("resolve"), js_closure(cx, S("resolve"), meta_resolve, 1, 0, &raw, 1));
}

/**
 * Host hook: return true if the CSP of the page lets strings be compiled.
 * @param cx (JSContext*)
 * @param ask (const JSEvalAsk*)
 * @return (bool)
 */
static bool allow_eval(JSContext* cx, const JSEvalAsk* ask) {
    Web* w = web_of(cx);
    if (w && w->worker)
        return web_trusted_eval(w, ask) && web_worker_evals(w);
    if (!w || !w->page)
        return true;
    return w->home
               ? w->world_eval
               : web_trusted_eval(w, ask) && page_csp_eval(w->page, js_str_atomic(cx, ask->code));
}

/**
 * JSHostHooks: a microtask sees nodes as the world does that it was queued in.
 * @param cx (JSContext*)
 * @return (void)
 */
static void enter_job(JSContext* cx) {
    Web* w = web_of(cx);
    if (w)
        web_world_set(w->rt, w);
}

/**
 * Install the host hooks for modules, promise rejections and eval in the runtime.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_script_hooks(WebRT* rt) {
    static const JSHostHooks hooks = {.import_dynamic    = import_dynamic,
                                      .import_meta       = import_meta,
                                      .promise_rejection = web_promise_rejection,
                                      .allow_eval        = allow_eval,
                                      .eval_text         = web_eval_text,
                                      .job_begins        = enter_job};
    js_set_host_hooks(rt->rt, &hooks);
}

/**
 * Call the completion callback of web_load_module once.
 * @param w (Web*)
 * @param ok (bool)
 * @return (void)
 */
static void entry_done(Web* w, bool ok) {
    if (w->entry_done) {
        void (*fn)(Web*, bool) = w->entry_done;
        w->entry_done          = NULL;
        fn(w, ok);
    }
}

/**
 * Promise callback: the entry module was evaluated.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue entry_ok(JSCall* c) {
    Web* w = web_of(c->cx);
    if (w && !w->dead)
        entry_done(w, true);
    return JS_UNDEFINED;
}

/**
 * Promise callback: the entry module threw, or did not load (null reason).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue entry_bad(JSCall* c) {
    Web* w = web_of(c->cx);
    if (!w || w->dead)
        return JS_UNDEFINED;
    bool threw = mods(w)->mods.n && mods(w)->mods.p[0]->state != MOD_FAILED;
    if (threw)
        web_report_exception(w, js_argn(c, 0));
    entry_done(w, threw);
    return JS_UNDEFINED;
}

/**
 * Load and run a worker's entry module; done gets false if it could not be loaded.
 * @param w (Web*)
 * @param url (Str)
 * @param done (void (*)(Web* w, bool ok))
 * @return (bool)
 */
bool web_load_module(Web* w, Str url, void (*done)(Web* w, bool ok)) {
    w->entry_done = done;
    JSValue p     = js_promise_new(w->cx);
    js_promise_then(w->cx, p, js_function(w->cx, S(""), entry_ok, 1, 0, NULL),
                    js_function(w->cx, S(""), entry_bad, 1, 0, NULL));
    start(w, get_module(w, url, S(""), &(From){CRED_SAME_ORIGIN, S(""), web_url(w), false}), NULL,
          p);
    return true;
}

/**
 * Load and run a module of a worklet.
 * @param w (Web*)
 * @param url (Str)
 * @param include (bool) send cookies to other sites too
 * @param promise (JSValue) settled with undefined, or with what the module threw, or null when it
 * could not be loaded
 * @return (void)
 */
void web_load_worklet_module(Web* w, Str url, bool include, JSValue promise) {
    start(w,
          get_module(w, url, S(""),
                     &(From){include ? CRED_INCLUDE : CRED_SAME_ORIGIN, S(""), web_url(w), false}),
          NULL, promise);
}

/**
 * Tell what became of a module that was loaded.
 * @param w (Web*)
 * @param url (Str)
 * @return (int) 0: it ran, 1: it could not be loaded, 2: it, or a part of it, is no module
 */
int web_module_fate(Web* w, Str url) {
    Mod* m          = find_module(w, url, S(""));
    bool lost       = !m;
    const bool torn = m && first_error(m, &lost);
    return lost ? 1 : torn ? 2 : 0;
}
