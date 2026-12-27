#include "parser.h"

typedef enum {
    M_UNLINKED,
    M_LINKING,
    M_LINKED,
    M_EVALUATING,
    M_EVALUATING_ASYNC,
    M_EVALUATED
} ModStatus;

typedef struct ImportEnt {
    JSValue name;
    i32 request;
    JSValue mod;
    u32 slot;
    u32 pos;
    JSValue ns;
} ImportEnt;

typedef struct ExportEnt {
    JSValue name, import_name;
    i32 request;
    u32 slot;
    u32 pos;
} ExportEnt;

typedef struct JSModule {
    Cell h;
    JSContext* cx;
    Script* script;
    FnCode* code;
    Env* env;
    Coroutine* co;
    JSValue ns, meta, error, promise, cycle_root;
    u32 nreq, nimp, nexp;
    JSValue* req;
    ImportEnt* imp;
    ExportEnt* exp;
    ModStatus status;
    bool has_error, has_tla;
    u32 dfs, anc;
    u32 async_order;
    u32 pending;
    JList parents;
} JSModule;

#define as_mod(v) ((JSModule*)vptr(v))

/**
 * Mark what a module record refers to.
 * @param t (JSTracer*)
 * @param c (Cell*)
 * @return (void)
 */
void jm_trace(JSTracer* t, Cell* c) {
    JSModule* m = (JSModule*)c;
    gc_mark_cell(t, m->cx);
    gc_mark_cell(t, m->script);
    gc_mark_cell(t, m->code);
    gc_mark_cell(t, m->env);
    gc_mark_cell(t, m->co);
    gc_mark_value(t, m->ns);
    gc_mark_value(t, m->meta);
    gc_mark_value(t, m->error);
    gc_mark_value(t, m->promise);
    gc_mark_value(t, m->cycle_root);
    gc_mark_cell(t, m->parents.a);
    for (u32 i = 0; i < m->nreq * 3; i++)
        gc_mark_value(t, m->req[i]);
    for (u32 i = 0; i < m->nimp; i++) {
        gc_mark_value(t, m->imp[i].name);
        gc_mark_value(t, m->imp[i].mod);
        gc_mark_value(t, m->imp[i].ns);
    }
    for (u32 i = 0; i < m->nexp; i++) {
        gc_mark_value(t, m->exp[i].name);
        gc_mark_value(t, m->exp[i].import_name);
    }
}

/**
 * Free the request, import and export tables of a module record.
 * @param rt (JSRuntime*)
 * @param c (Cell*)
 * @return (void)
 */
void jm_finalize(JSRuntime* rt, Cell* c) {
    JSModule* m = (JSModule*)c;
    free(m->req);
    free(m->imp);
    free(m->exp);
}

/**
 * Create an unlinked module record; s is NULL for modules without source text.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @return (JSModule*)
 */
static JSModule* mod_new(JSContext* cx, Script* s) {
    JSModule* m = gc_alloc(cx->rt, sizeof(JSModule), T_MODULE);
    m->cx       = cx;
    m->script   = s;
    m->ns = m->meta = m->error = m->promise = m->cycle_root = JS_UNDEFINED;
    if (s)
        s->mod = vcell(m);
    return m;
}

/**
 * Copy requests, imports and exports of a parsed module into its record.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param P (Parser*)
 * @param f (Func*)
 * @return (void)
 */
void jm_attach(JSContext* cx, JSValue mod, Parser* P, Func* f) {
    JSModule* m = as_mod(mod);
    u32 n       = 0;
    for (ModRequest* r = P->requests; r; r = r->next)
        n++;
    m->req = xcalloc(n * 3 + 1, 8);
    for (ModRequest* r = P->requests; r; r = r->next, m->nreq++) {
        m->req[m->nreq * 3]     = r->spec;
        m->req[m->nreq * 3 + 1] = r->type;
        m->req[m->nreq * 3 + 2] = JS_UNDEFINED;
    }
    n = 0;
    for (ModEntry* e = P->imports; e; e = e->next)
        n++;
    m->imp = xcalloc(n + 1, sizeof(ImportEnt));
    for (ModEntry* e = P->imports; e; e = e->next)
        m->imp[m->nimp++] = (ImportEnt){
            .name = e->import_name, .request = e->request, .mod = JS_UNDEFINED, .pos = e->pos};
    n = 0;
    for (ModEntry* e = P->exports; e; e = e->next)
        n++;
    m->exp = xcalloc(n + 1, sizeof(ExportEnt));
    for (ModEntry* e = P->exports; e; e = e->next) {
        ExportEnt x = {.name        = e->export_name,
                       .import_name = e->import_name,
                       .request     = e->request,
                       .pos         = e->pos};
        if (e->request < 0) {
            Var* v = scope_find(f->scope, e->local_name);
            if (v->kind == VK_IMPORT) {
                ImportEnt* im = &m->imp[v->slot];
                x.import_name = im->name;
                x.request     = im->request;
                if (im->name == AK(v_ns)) {
                    x.request = -2;
                    x.slot    = (u32)v->slot;
                }
            } else
                x.slot = (u32)v->slot;
        }
        m->exp[m->nexp++] = x;
    }
    m->has_tla = f->has_await;
}

/**
 * Store the environment of a module when its code has created it.
 * @param mod (JSValue)
 * @param env (Env*)
 * @return (void)
 */
void jm_set_env(JSValue mod, Env* env) { as_mod(mod)->env = env; }

/**
 * Return the environment of a module, or NULL before linking and for other values.
 * @param mod (JSValue)
 * @return (Env*)
 */
Env* jm_env(JSValue mod) { return v_is(mod, T_MODULE) ? as_mod(mod)->env : NULL; }

/**
 * Compile a source text module; JS_EXCEPTION with a SyntaxError when it is malformed.
 * @param cx (JSContext*)
 * @param src (Str)
 * @param url (Str)
 * @return (JSValue)
 */
JSValue js_module_compile(JSContext* cx, Str src, Str url) {
    Script* s   = jscript_new(cx, src, url, 1);
    JSModule* m = mod_new(cx, s);
    m->code     = jc_compile(cx, s, CK_MODULE, true, NULL, false);
    return m->code ? vcell(m) : JS_EXCEPTION;
}

/**
 * Make a module whose default export is the parsed JSON text.
 * @param cx (JSContext*)
 * @param json (Str)
 * @param url (Str)
 * @return (JSValue)
 */
JSValue js_module_json(JSContext* cx, Str json, Str url) {
    UNUSED(url);
    if (!cx->json_parse)
        return js_throw_error(cx, JS_ERROR, "JSON modules are not available");
    return js_module_value(cx, TRY(cx->json_parse(cx, vcell(jstr_utf8(cx->rt, json)))));
}

/**
 * Make a synthetic module whose only export is the default one, v.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_module_value(JSContext* cx, JSValue v) {
    JSModule* m       = mod_new(cx, NULL);
    m->env            = gc_alloc(cx->rt, sizeof(Env) + 8, T_ENV);
    m->env->h.aux     = 1;
    m->env->v[0]      = v;
    m->exp            = xcalloc(1, sizeof(ExportEnt));
    m->exp[m->nexp++] = (ExportEnt){.name = AK(dflt), .request = -1};
    return vcell(m);
}

/**
 * Return the number of distinct modules that the source imports.
 * @param mod (JSValue)
 * @return (int)
 */
int js_module_nrequests(JSValue mod) { return v_is(mod, T_MODULE) ? (int)as_mod(mod)->nreq : 0; }

/**
 * Return the specifier of request i; borrowed like js_str_atomic.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param i (int)
 * @return (Str)
 */
Str js_module_request(JSContext* cx, JSValue mod, int i) {
    return js_str_atomic(cx, as_mod(mod)->req[i * 3]);
}

/**
 * Return the type attribute of request i, with p NULL when there is none.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param i (int)
 * @return (Str)
 */
Str js_module_request_type(JSContext* cx, JSValue mod, int i) {
    JSValue t = as_mod(mod)->req[i * 3 + 1];
    return v_str(t) ? js_str_atomic(cx, t) : (Str){0};
}

/**
 * Link request i to a loaded module; other values are ignored.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param i (int)
 * @param target (JSValue)
 * @return (void)
 */
void js_module_set_request(JSContext* cx, JSValue mod, int i, JSValue target) {
    UNUSED(cx);
    if (v_is(target, T_MODULE))
        as_mod(mod)->req[i * 3 + 2] = target;
}

typedef struct Binding {
    JSModule* mod;
    u32 slot;
    bool ns, ambiguous;
} Binding;

typedef struct ResolveSet {
    struct ResolveSet* up;
    JSModule* m;
    JSValue name;
} ResolveSet;

/**
 * Return the module loaded for a request, or NULL when the host supplied none.
 * @param m (JSModule*)
 * @param req (i32)
 * @return (JSModule*)
 */
static JSModule* target(JSModule* m, i32 req) {
    JSValue t = m->req[req * 3 + 2];
    return v_is(t, T_MODULE) ? as_mod(t) : NULL;
}

/**
 * Implement ResolveExport: the binding of a name, not found, or ambiguous; set stops cycles.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param name (JSValue)
 * @param set (ResolveSet*)
 * @return (Binding)
 */
static Binding resolve_export(JSContext* cx, JSModule* m, JSValue name, ResolveSet* set) {
    for (ResolveSet* s = set; s; s = s->up)
        if (s->m == m && s->name == name)
            return (Binding){0};
    if ((char*)__builtin_frame_address(0) < cx->rt->stack_limit)
        return (Binding){0};
    ResolveSet me = {set, m, name};
    for (u32 i = 0; i < m->nexp; i++) {
        ExportEnt* e = &m->exp[i];
        if (e->name != name)
            continue;
        if (e->request == -1)
            return (Binding){.mod = m, .slot = e->slot};
        if (e->request == -2) {
            JSModule* t = target(m, m->imp[e->slot].request);
            return (Binding){.mod = t, .ns = true};
        }
        JSModule* t = target(m, e->request);
        if (!t)
            return (Binding){0};
        if (e->import_name == AK(v_ns))
            return (Binding){.mod = t, .ns = true};
        return resolve_export(cx, t, e->import_name, &me);
    }
    if (name == AK(dflt))
        return (Binding){0};
    Binding star = {0};
    for (u32 i = 0; i < m->nexp; i++) {
        ExportEnt* e = &m->exp[i];
        if (e->name || e->import_name != AK(star))
            continue;
        JSModule* t = target(m, e->request);
        if (!t)
            continue;
        Binding b = resolve_export(cx, t, name, &me);
        if (b.ambiguous)
            return b;
        if (!b.mod)
            continue;
        if (!star.mod)
            star = b;
        else if (b.mod != star.mod || b.ns != star.ns || (!b.ns && b.slot != star.slot))
            return (Binding){.ambiguous = true};
    }
    return star;
}

/**
 * Implement GetExportedNames, adding to *out; star exports leave out the default export.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param seen (HashTab**)
 * @param out (HashTab**)
 * @param top (bool)
 * @return (void)
 */
static void export_names(JSContext* cx, JSModule* m, HashTab** seen, HashTab** out, bool top) {
    if (hash_find(cx->rt, *seen, vcell(m)) ||
        (char*)__builtin_frame_address(0) < cx->rt->stack_limit)
        return;
    *seen = hash_set(cx->rt, *seen, vcell(m), JS_TRUE);
    for (u32 i = 0; i < m->nexp; i++)
        if (m->exp[i].name && (top || m->exp[i].name != AK(dflt)))
            *out = hash_set(cx->rt, *out, m->exp[i].name, JS_TRUE);
    for (u32 i = 0; i < m->nexp; i++)
        if (!m->exp[i].name) {
            JSModule* t = target(m, m->exp[i].request);
            if (t)
                export_names(cx, t, seen, out, false);
        }
}

/**
 * Order namespace entries by the code units of their names, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_names(const void* a, const void* b) {
    return jstr_cmp(NULL, as_str(*(const JSValue*)a), as_str(*(const JSValue*)b));
}

/**
 * Implement GetModuleNamespace; the object is created once and leaves out ambiguous names.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (JSValue)
 */
static JSValue get_namespace(JSContext* cx, JSModule* m) {
    if (v_obj(m->ns))
        return m->ns;
    HashTab *seen = hash_new(cx->rt), *names = hash_new(cx->rt);
    export_names(cx, m, &seen, &names, true);
    ValArray* a = valarray_new(cx->rt, names->n * 3 + 1);
    u32 n       = 0;
    for (u32 i = 0; i < names->used; i++)
        if (names->e[i].key)
            a->v[n * 3] = names->e[i].key, n++;
    qsort(a->v, n, 24, cmp_names);
    u32 w        = 0;
    HashTab* idx = hash_new(cx->rt);
    for (u32 i = 0; i < n; i++) {
        JSValue nm = a->v[i * 3];
        Binding b  = resolve_export(cx, m, nm, NULL);
        if (!b.mod)
            continue;
        a->v[w * 3]     = nm;
        a->v[w * 3 + 1] = vcell(b.mod);
        a->v[w * 3 + 2] = js_int(b.ns ? -1 : (i32)b.slot);
        idx             = hash_set(cx->rt, idx, nm, js_int((i32)w));
        w++;
    }
    for (u32 i = w * 3; i < a->h.aux; i++)
        a->v[i] = JS_EMPTY;
    JSBoxObj* o = (JSBoxObj*)jo_new_class(cx, C_NAMESPACE, sizeof(JSBoxObj), JS_NULL);
    o->v        = vcell(a);
    o->v2       = vcell(idx);
    o->pos      = w;
    jo_add(cx, &o->o, cx->rt->atoms[SYM_toStringTag], CSTR("Module"), 0);
    o->o.h.flags |= OF_NOEXT;
    return m->ns = vcell(o);
}

/**
 * Return the namespace object of a linked module.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @return (JSValue)
 */
JSValue js_module_namespace(JSContext* cx, JSValue mod) { return get_namespace(cx, as_mod(mod)); }

/**
 * Return the entry index of an exported name, or -1.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (i32)
 */
static i32 ns_find(JSContext* cx, JSObject* o, PropKey k) {
    if (key_is_symbol(k))
        return -1;
    JSValue i = hash_get(
        cx->rt, (HashTab*)vptr(((JSBoxObj*)o)->v2),
        key_is_index(k) ? vcell(jstr_atomize(cx->rt, as_str(key_to_value(cx->rt, k)))) : k);
    return i ? js_as_int(i) : -1;
}

/**
 * Return the live value of entry i; ReferenceError while it is uninitialized.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue ns_value(JSContext* cx, JSObject* o, u32 i) {
    ValArray* a = (ValArray*)vptr(((JSBoxObj*)o)->v);
    JSModule* m = as_mod(a->v[i * 3 + 1]);
    i32 slot    = js_as_int(a->v[i * 3 + 2]);
    if (slot < 0)
        return get_namespace(cx, m);
    JSValue v = m->env ? m->env->v[slot] : JS_EMPTY;
    return v ? v
             : jerr_key(cx, JS_REFERENCE_ERROR, "Cannot access '%s' before initialization",
                        a->v[i * 3]);
}

/**
 * Implement [[GetOwnProperty]] of namespace objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int ns_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    i32 i = ns_find(cx, o, k);
    if (i < 0)
        return key_is_symbol(k) ? jo_ordinary_get_own(cx, o, k, d) : 0;
    JSValue v = ns_value(cx, o, (u32)i);
    if (v == JS_EXCEPTION)
        return -1;
    *d = PD_DATA(v, PA_W | PA_E);
    return 1;
}

/**
 * Implement [[DefineOwnProperty]] of namespace objects, which accepts only what is there.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int ns_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    if (key_is_symbol(k))
        return jo_ordinary_define(cx, o, k, d);
    PropDesc cur;
    int r = ns_get_own(cx, o, k, &cur);
    if (r <= 0)
        return r;
    if ((d->flags & PD_HAS_C && d->flags & PA_C) || (d->flags & PD_HAS_E && !(d->flags & PA_E)) ||
        PD_IS_ACC(d) || (d->flags & PD_HAS_W && !(d->flags & PA_W)))
        return 0;
    return d->flags & PD_HAS_VALUE ? jv_same_value(d->value, cur.value) : 1;
}

/**
 * Implement [[HasProperty]] of namespace objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int ns_has(JSContext* cx, JSObject* o, PropKey k) {
    return key_is_symbol(k) ? jo_ordinary_has(cx, o, k) : ns_find(cx, o, k) >= 0;
}

/**
 * Implement [[Get]] of namespace objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue ns_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    if (key_is_symbol(k))
        return jo_ordinary_get(cx, o, k, receiver);
    i32 i = ns_find(cx, o, k);
    return i < 0 ? JS_UNDEFINED : ns_value(cx, o, (u32)i);
}

/**
 * Implement [[Set]] of namespace objects: always refused.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int ns_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) { return 0; }

/**
 * Implement [[Delete]] of namespace objects: exports cannot be deleted.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int ns_del(JSContext* cx, JSObject* o, PropKey k) {
    return key_is_symbol(k) ? jo_ordinary_delete(cx, o, k) : ns_find(cx, o, k) < 0;
}

/**
 * Implement [[OwnPropertyKeys]] of namespace objects: sorted exports, then symbols.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
static bool ns_keys(JSContext* cx, JSObject* o, JList* out) {
    ValArray* a = (ValArray*)vptr(((JSBoxObj*)o)->v);

    for (u32 i = 0; i < ((JSBoxObj*)o)->pos; i++)
        jlist_push(cx, out, jstr_to_key(cx->rt, as_str(a->v[i * 3])));
    JList syms = {0};
    jo_ordinary_own_keys(cx, o, &syms);
    for (u32 i = 0; i < syms.n; i++)
        if (key_is_symbol(syms.a->v[i]))
            jlist_push(cx, out, syms.a->v[i]);
    return true;
}

/**
 * Implement [[GetPrototypeOf]] of namespace objects: null.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue)
 */
static JSValue ns_get_proto(JSContext* cx, JSObject* o) { return JS_NULL; }

/**
 * Implement [[SetPrototypeOf]] of namespace objects, which accepts only null.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param p (JSValue)
 * @return (int)
 */
static int ns_set_proto(JSContext* cx, JSObject* o, JSValue p) { return js_is_null(p); }

/**
 * Implement [[IsExtensible]] of namespace objects: never.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int ns_is_ext(JSContext* cx, JSObject* o) { return 0; }

/**
 * Implement [[PreventExtensions]] of namespace objects: already the case.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int ns_prevent(JSContext* cx, JSObject* o) { return 1; }

static const ExoticOps ns_ops = {.get_own       = ns_get_own,
                                 .define        = ns_define,
                                 .has           = ns_has,
                                 .get           = ns_get,
                                 .set           = ns_set,
                                 .del           = ns_del,
                                 .own_keys      = ns_keys,
                                 .get_proto     = ns_get_proto,
                                 .set_proto     = ns_set_proto,
                                 .is_extensible = ns_is_ext,
                                 .prevent_ext   = ns_prevent};

/**
 * Register the namespace object hooks before any thread can create a runtime.
 * @return (void)
 */
__attribute__((constructor)) static void jm_init(void) { js_classes[C_NAMESPACE].ops = &ns_ops; }

/**
 * Return where the value of import i lives; NULL before its module is linked.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param i (u32)
 * @return (JSValue*)
 */
JSValue* jm_import_slot(JSContext* cx, JSValue mod, u32 i) {
    ImportEnt* e = &as_mod(mod)->imp[i];
    if (e->ns)
        return &e->ns;
    if (!v_is(e->mod, T_MODULE) || !as_mod(e->mod)->env)
        return NULL;
    return &as_mod(e->mod)->env->v[e->slot];
}

/**
 * Throw the SyntaxError for an import that names no export, or an ambiguous one.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param req (i32)
 * @param name (JSValue)
 * @param ambiguous (bool)
 * @param pos (u32)
 * @return (JSValue)
 */
static JSValue unresolved(JSContext* cx, JSModule* m, i32 req, JSValue name, bool ambiguous,
                          u32 pos) {
    Buf b = {0}, n = {0};
    jstr_to_buf(cx->rt, as_str(m->req[req * 3]), &b);
    jstr_to_buf(cx->rt, as_str(name), &n);
    js_throw_error(cx, JS_SYNTAX_ERROR,
                   ambiguous ? "The requested module '" STR_FMT
                               "' contains conflicting star exports for name '" STR_FMT "'"
                             : "The requested module '" STR_FMT
                               "' does not provide an export named '" STR_FMT "'",
                   STR_ARG(buf_str(&b)), STR_ARG(buf_str(&n)));
    buf_free(&b);
    buf_free(&n);
    if (m->script && js_is_error(cx->rt->exc))
        jerr_set_script_pos(cx, cx->rt->exc, m->script, pos);
    return JS_EXCEPTION;
}

/**
 * Implement InitializeEnvironment: resolve all imports and hoist functions; false on exception.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (bool)
 */
static bool init_env(JSContext* cx, JSModule* m) {
    for (u32 i = 0; i < m->nexp; i++) {
        ExportEnt* e = &m->exp[i];
        if (!e->name || e->request < 0)
            continue;
        Binding b = resolve_export(cx, m, e->name, NULL);
        if (!b.mod) {
            unresolved(cx, m, e->request, e->import_name, b.ambiguous, e->pos);
            return false;
        }
    }
    for (u32 i = 0; i < m->nimp; i++) {
        ImportEnt* e = &m->imp[i];
        JSModule* t  = target(m, e->request);
        if (e->name == AK(v_ns)) {
            e->ns = get_namespace(cx, t);
            continue;
        }
        Binding b = resolve_export(cx, t, e->name, NULL);
        if (!b.mod) {
            unresolved(cx, m, e->request, e->name, b.ambiguous, e->pos);
            return false;
        }
        if (b.ns)
            e->ns = get_namespace(cx, b.mod);
        else {
            e->mod  = vcell(b.mod);
            e->slot = b.slot;
        }
    }
    if (!m->code)
        return true;
    JSValue co =
        vm_run_code(m->cx, vm_closure(m->cx, m->code, NULL), JS_UNDEFINED, JS_UNDEFINED, 0, NULL);
    if (co == JS_EXCEPTION)
        return false;
    m->co = (Coroutine*)vptr(co);
    return true;
}

typedef struct ModStack {
    VEC(JSModule*) v;
    u32 index;
} ModStack;

/**
 * Implement InnerModuleLinking; false on exception, leaving the unfinished modules on st.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param st (ModStack*)
 * @return (bool)
 */
static bool link_module(JSContext* cx, JSModule* m, ModStack* st) {
    if (m->status != M_UNLINKED)
        return true;
    CHECK_STACK(cx, false);
    m->status = M_LINKING;
    m->dfs = m->anc = st->index++;
    vec_push(&st->v, m);
    for (u32 i = 0; i < m->nreq; i++) {
        JSModule* t = target(m, (i32)i);
        if (!t) {
            Buf b = {0};
            jstr_to_buf(cx->rt, as_str(m->req[i * 3]), &b);
            jerr_type(cx, "Failed to resolve module specifier \"" STR_FMT "\"",
                      STR_ARG(buf_str(&b)));
            buf_free(&b);
            return false;
        }
        if (!link_module(cx, t, st))
            return false;
        if (t->status == M_LINKING)
            m->anc = MIN(m->anc, t->anc);
    }
    if (!init_env(cx, m))
        return false;
    if (m->anc == m->dfs) {
        JSModule* t;
        do {
            t         = vec_pop(&st->v);
            t->status = M_LINKED;
        } while (t != m);
    }
    return true;
}

/**
 * Link a module and all it imports; on failure they return to the unlinked state.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (bool)
 */
static bool link_root(JSContext* cx, JSModule* m) {
    ModStack st = {0};
    bool ok     = link_module(cx, m, &st);
    if (!ok)
        for (size_t i = 0; i < st.v.n; i++) {
            st.v.p[i]->status = M_UNLINKED;
            st.v.p[i]->co     = NULL;
        }
    vec_free(&st.v);
    return ok;
}

static void execute_async(JSContext* cx, JSModule* m);

/**
 * Mark a module as evaluated with an error that every later importer receives.
 * @param m (JSModule*)
 * @param e (JSValue)
 * @return (void)
 */
static void set_error(JSModule* m, JSValue e) {
    m->status    = M_EVALUATED;
    m->has_error = true;
    m->error     = e;
}

/**
 * Runs the body of a module without top-level await.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (bool)
 */
static bool execute_sync(JSContext* cx, JSModule* m) {
    if (!m->co)
        return true;
    JSPromise* p   = jp_new(m->cx);
    p->handled     = true;
    m->co->promise = vcell(p);
    vm_resume(m->cx, m->co, RESUME_NEXT, JS_UNDEFINED, NULL);
    m->co = NULL;
    if (cx->rt->terminating)
        return false;
    if (p->state == 2) {
        js_throw(cx, p->result);
        return false;
    }
    return true;
}

/**
 * Return the next number for ordering modules that wait for each other.
 * @param rt (JSRuntime*)
 * @return (u32)
 */
static u32 next_order(JSRuntime* rt) { return ++rt->async_eval_counter; }

/**
 * Mark a module as evaluating asynchronously, after those marked before it.
 * @param rt (JSRuntime*)
 * @param m (JSModule*)
 * @return (void)
 */
static void mark_async(JSRuntime* rt, JSModule* m) { m->async_order = next_order(rt); }

/**
 * Implement InnerModuleEvaluation; false on exception, leaving unfinished modules on st.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param st (ModStack*)
 * @return (bool)
 */
static bool eval_module(JSContext* cx, JSModule* m, ModStack* st) {
    if (m->status == M_EVALUATING_ASYNC || m->status == M_EVALUATED) {
        if (m->has_error) {
            js_throw(cx, m->error);
            return false;
        }
        return true;
    }
    if (m->status == M_EVALUATING)
        return true;
    CHECK_STACK(cx, false);
    m->status = M_EVALUATING;
    m->dfs = m->anc = st->index++;
    m->pending      = 0;
    vec_push(&st->v, m);
    for (u32 i = 0; i < m->nreq; i++) {
        JSModule* t = target(m, (i32)i);
        if (!eval_module(cx, t, st))
            return false;
        if (t->status == M_EVALUATING)
            m->anc = MIN(m->anc, t->anc);
        else {
            if (v_is(t->cycle_root, T_MODULE))
                t = as_mod(t->cycle_root);
            if (t->has_error) {
                js_throw(cx, t->error);
                return false;
            }
        }
        if (t->async_order && t->status != M_EVALUATED) {
            m->pending++;
            jlist_push(cx, &t->parents, vcell(m));
        }
    }
    if (m->pending || m->has_tla) {
        mark_async(cx->rt, m);
        if (!m->pending)
            execute_async(cx, m);
    } else if (!execute_sync(cx, m))
        return false;
    if (m->anc == m->dfs) {
        JSModule* t;
        do {
            t             = vec_pop(&st->v);
            t->status     = t->async_order ? M_EVALUATING_ASYNC : M_EVALUATED;
            t->cycle_root = vcell(m);
        } while (t != m);
    }
    return true;
}

/**
 * Implement AsyncModuleExecutionRejected: fail the module and all that wait for it.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param e (JSValue)
 * @return (void)
 */
static void async_rejected(JSContext* cx, JSModule* m, JSValue e) {
    if (m->status == M_EVALUATED)
        return;
    set_error(m, e);
    m->async_order = 0;
    if (js_is_promise(m->promise))
        jp_reject(cx, as_promise(m->promise), e);
    for (u32 i = 0; i < m->parents.n; i++)
        async_rejected(cx, as_mod(m->parents.a->v[i]), e);
}

/**
 * Implement GatherAvailableAncestors: collect importers that wait for nothing else.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @param out (JList*)
 * @return (void)
 */
static void gather(JSContext* cx, JSModule* m, JList* out) {
    for (u32 i = 0; i < m->parents.n; i++) {
        JSModule* p = as_mod(m->parents.a->v[i]);
        bool dup    = false;
        for (u32 j = 0; j < out->n; j++)
            dup |= out->a->v[j] == vcell(p);
        if (dup || (v_is(p->cycle_root, T_MODULE) && as_mod(p->cycle_root)->has_error))
            continue;
        if (--p->pending == 0) {
            jlist_push(cx, out, vcell(p));
            if (!p->has_tla)
                gather(cx, p, out);
        }
    }
}

/**
 * Order modules by when they became asynchronous, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_order(const void* a, const void* b) {
    u32 x = as_mod(*(const JSValue*)a)->async_order, y = as_mod(*(const JSValue*)b)->async_order;
    return x < y ? -1 : x > y;
}

/**
 * Implement AsyncModuleExecutionFulfilled: run the importers that waited for the module.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (void)
 */
static void async_fulfilled(JSContext* cx, JSModule* m) {
    if (m->status == M_EVALUATED)
        return;
    m->status      = M_EVALUATED;
    m->async_order = 0;
    if (js_is_promise(m->promise))
        jp_resolve(cx, as_promise(m->promise), JS_UNDEFINED);
    JList ready = {0};
    gather(cx, m, &ready);
    if (ready.n)
        qsort(ready.a->v, ready.n, 8, cmp_order);
    for (u32 i = 0; i < ready.n; i++) {
        JSModule* p = as_mod(ready.a->v[i]);
        if (p->status == M_EVALUATED)
            continue;
        if (p->has_tla)
            execute_async(cx, p);
        else if (!execute_sync(cx, p)) {
            if (cx->rt->terminating)
                return;
            async_rejected(cx, p, js_take_exception(cx));
        } else {
            p->status      = M_EVALUATED;
            p->async_order = 0;
            if (js_is_promise(p->promise))
                jp_resolve(cx, as_promise(p->promise), JS_UNDEFINED);
        }
    }
}

/**
 * Handler for the end of a module body with top-level await; magic 1 = rejected.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue async_done(JSCall* c) {
    JSModule* m = as_mod(js_closure_get(c->callee, 0));
    if (c->magic)
        async_rejected(c->cx, m, js_argn(c, 0));
    else
        async_fulfilled(c->cx, m);
    return JS_UNDEFINED;
}

/**
 * Implement ExecuteAsyncModule: start a body that uses top-level await.
 * @param cx (JSContext*)
 * @param m (JSModule*)
 * @return (void)
 */
static void execute_async(JSContext* cx, JSModule* m) {
    JSPromise* p   = jp_new(m->cx);
    JSValue self   = vcell(m);
    m->co->promise = vcell(p);
    jp_then_internal(cx, p, js_closure(m->cx, S(""), async_done, 1, 0, &self, 1),
                     js_closure(m->cx, S(""), async_done, 1, 1, &self, 1), JS_UNDEFINED);
    Coroutine* co = m->co;
    m->co         = NULL;
    vm_resume(m->cx, co, RESUME_NEXT, JS_UNDEFINED, NULL);
}

/**
 * Link and evaluate a module; returns its promise, JS_EXCEPTION only when stopped.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @return (JSValue)
 */
JSValue js_module_evaluate(JSContext* cx, JSValue mod) {
    if (UNLIKELY(cx->halted) && js_refuse(cx))
        return JS_EXCEPTION;
    JSModule* m     = as_mod(mod);
    JSPromise* fail = NULL;
    if (m->status == M_UNLINKED && !link_root(cx, m)) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        fail = jp_new(cx);
        jp_reject_pending(cx, fail);
        return vcell(fail);
    }
    if ((m->status == M_EVALUATING_ASYNC || m->status == M_EVALUATED) &&
        v_is(m->cycle_root, T_MODULE))
        m = as_mod(m->cycle_root);
    if (js_is_promise(m->promise))
        return m->promise;
    JSPromise* p = jp_new(cx);
    m->promise   = vcell(p);
    if (m->status == M_EVALUATED && m->has_error) {
        jp_reject(cx, p, m->error);
        return vcell(p);
    }
    if (m->status == M_EVALUATING)
        return vcell(p);
    ModStack st = {0};
    bool ok     = eval_module(cx, m, &st);
    if (cx->rt->terminating) {
        vec_free(&st.v);
        return JS_EXCEPTION;
    }
    if (!ok) {
        JSValue e = js_take_exception(cx);
        for (size_t i = 0; i < st.v.n; i++) {
            set_error(st.v.p[i], e);
            st.v.p[i]->cycle_root = vcell(st.v.p[i]);
        }
        jp_reject(cx, p, e);
    } else if (!m->async_order)
        jp_resolve(cx, p, JS_UNDEFINED);
    vec_free(&st.v);
    return vcell(p);
}

/**
 * Return import.meta of a module, filled in by the host at the first use.
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @return (JSValue)
 */
JSValue jm_import_meta(JSContext* cx, JSValue mod) {
    JSModule* m = as_mod(mod);
    if (v_obj(m->meta))
        return m->meta;
    m->meta = vcell(jo_new(cx, JS_NULL));
    if (cx->rt->hooks.import_meta)
        cx->rt->hooks.import_meta(cx, mod, m->script->url, m->meta);
    return cx->rt->has_exc ? JS_EXCEPTION : m->meta;
}

/**
 * Read the type attribute from the options of import(); false on exception.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param type (JSValue*)
 * @return (bool)
 */
static bool import_type(JSContext* cx, JSValue opts, JSValue* type) {
    *type = JS_UNDEFINED;
    if (js_is_undefined(opts))
        return true;
    if (!v_obj(opts)) {
        jerr_type(cx, "The second argument of import() must be an object");
        return false;
    }
    JSValue w = jo_get(cx, as_obj(opts), AK(with_), opts);
    if (w == JS_EXCEPTION)
        return false;
    if (js_is_undefined(w))
        return true;
    if (!v_obj(w)) {
        jerr_type(cx, "The 'with' option must be an object");
        return false;
    }
    JList keys = {0};
    if (!jo_own_keys(cx, as_obj(w), &keys))
        return false;
    JSValue bad = 0;
    for (u32 i = 0; i < keys.n; i++) {
        PropKey k = keys.a->v[i];
        PropDesc d;
        if (key_is_symbol(k))
            continue;
        int r = jo_get_own(cx, as_obj(w), k, &d);
        if (r < 0)
            return false;
        if (!r || !(d.flags & PA_E))
            continue;
        JSValue v = jo_get(cx, as_obj(w), k, w);
        if (v == JS_EXCEPTION)
            return false;
        if (!v_str(v)) {
            jerr_type(cx, "Import attribute value must be a string");
            return false;
        }
        if (k == AK(type))
            *type = v;
        else
            bad = k;
    }
    if (bad) {
        jerr_key(cx, JS_TYPE_ERROR, "Invalid attribute key \"%s\".", bad);
        return false;
    }
    return true;
}

/**
 * Implement import(): ask the host to load the module; failures reject the promise.
 * @param cx (JSContext*)
 * @param from (FnCode*)
 * @param spec (JSValue)
 * @param opts (JSValue)
 * @return (JSValue)
 */
JSValue jm_dynamic_import(JSContext* cx, FnCode* from, JSValue spec, JSValue opts) {
    JSPromise* p = jp_new(cx);
    JSValue type, s = jv_to_str(cx, spec);
    if (s == JS_EXCEPTION || !import_type(cx, opts, &type)) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        jp_reject_pending(cx, p);
        return vcell(p);
    }
    if (!cx->rt->hooks.import_dynamic) {
        jerr_value(cx, JS_TYPE_ERROR, "Failed to resolve module specifier %s", s);
        jp_reject_pending(cx, p);
        return vcell(p);
    }
    Buf a = {0}, b = {0};
    jstr_to_buf(cx->rt, as_str(s), &a);
    if (v_str(type)) {
        buf_puts(&b, S(""));
        buf_reserve(&b, 1);
        jstr_to_buf(cx->rt, as_str(type), &b);
    }
    cx->rt->hooks.import_dynamic(
        cx, (from->script->referrer ? from->script->referrer : from->script)->url, buf_str(&a),
        buf_str(&b), vcell(p));
    buf_free(&a);
    buf_free(&b);
    if (cx->rt->has_exc) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        jp_reject_pending(cx, p);
    }
    return vcell(p);
}
