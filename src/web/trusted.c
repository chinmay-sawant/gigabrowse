#include "internal.h"
#include "web.h"

typedef struct Trusted {
    WebObj o;
    Str data;
} Trusted;

typedef struct TrustPolicy {
    WebObj o;
    Str name;
    JSValue make[TRUST_URL + 1];
} TrustPolicy;

typedef struct TrustFactory {
    WebObj o;
    VEC(Str) names;
    JSValue dflt, empty[TRUST_URL + 1];
} TrustFactory;

static const struct {
    WebIfaceId id;
    const char* maker;
} kinds[] = {[TRUST_HTML]   = {WI_TrustedHTML, "createHTML"},
             [TRUST_SCRIPT] = {WI_TrustedScript, "createScript"},
             [TRUST_URL]    = {WI_TrustedScriptURL, "createScriptURL"}};

static const char factory_key, text_key;

/**
 * Release the string of a trusted object.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void trusted_finalize(JSRuntime* rt, void* p) { free((char*)((Trusted*)p)->data.p); }

WEB_CLASS(TrustedHTML, .finalize = trusted_finalize);
WEB_CLASS(TrustedScript, .finalize = trusted_finalize);
WEB_CLASS(TrustedScriptURL, .finalize = trusted_finalize);

/**
 * Make a trusted object.
 * @param w (Web*)
 * @param kind (WebTrust)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue trusted_new(Web* w, WebTrust kind, Str s) {
    Trusted* t = web_obj_new(w, kinds[kind].id, sizeof *t);
    t->data    = (Str){str_dupz(s), s.n};
    return t->o.self;
}

/**
 * Return the string of `this`, a trusted object.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue data_js(WCall* w) { return web_str(w->w, ((Trusted*)w->self)->data); }

WEB_OP(TrustedHTML, toString) { return data_js(w); }

WEB_OP(TrustedHTML, toJSON) { return data_js(w); }

WEB_OP(TrustedScript, toString) { return data_js(w); }

WEB_OP(TrustedScript, toJSON) { return data_js(w); }

WEB_OP(TrustedScriptURL, toString) { return data_js(w); }

WEB_OP(TrustedScriptURL, toJSON) { return data_js(w); }

/**
 * Release the name of a policy.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void policy_finalize(JSRuntime* rt, void* p) { free((char*)((TrustPolicy*)p)->name.p); }

/**
 * Mark the functions of a policy.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void policy_trace(JSTracer* t, void* p) {
    for (int k = TRUST_HTML; k <= TRUST_URL; k++)
        js_trace(t, ((TrustPolicy*)p)->make[k]);
}

WEB_CLASS(TrustedTypePolicy, .trace = policy_trace, .finalize = policy_finalize);

WEB_GET(TrustedTypePolicy, name) { return web_str(w->w, ((TrustPolicy*)w->self)->name); }

/**
 * Call the function of a policy for a kind.
 * @param w (Web*)
 * @param p (const TrustPolicy*)
 * @param kind (WebTrust)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param out (Buf*)
 * @return (int) 1: out has its answer; 0: it had none; -1: it threw
 */
static int policy_ask(Web* w, const TrustPolicy* p, WebTrust kind, int argc, const JSValue* argv,
                      Buf* out) {
    if (!p->make[kind])
        return 0;
    JSValue r = js_call(w->cx, p->make[kind], JS_UNDEFINED, argc, argv);
    if (!js_is_exception(r) && !js_is_nullish(r))
        r = js_to_string(w->cx, r);
    if (js_is_exception(r))
        return -1;
    if (js_is_nullish(r))
        return 0;
    buf_puts(out, js_str_atomic(w->cx, r));
    if (kind == TRUST_URL)
        web_usv(out);
    return 1;
}

/**
 * Implement createHTML() and its relatives.
 * @param w (WCall*)
 * @param kind (WebTrust)
 * @return (JSValue)
 */
static JSValue policy_make(WCall* w, WebTrust kind) {
    const TrustPolicy* p = w->self;
    if (!p->make[kind])
        return web_type_error(w,
                              "Policy " STR_FMT "'s TrustedTypePolicyOptions did not specify "
                              "a '%s' member.",
                              STR_ARG(p->name), kinds[kind].maker);
    int n         = MAX(w->argc, 1);
    JSValue* argv = arena_array(&w->ar, JSValue, n);
    JSValue hold  = js_array(w->cx, NULL, 0);
    for (int i = 0; i < n; i++) {
        argv[i] = i ? w->a[i].v : web_str(w->w, w->a[0].s);
        js_array_push(w->cx, hold, argv[i]);
    }
    Buf b     = {0};
    JSValue r = policy_ask(w->w, p, kind, n, argv, &b) < 0
                    ? JS_EXCEPTION
                    : trusted_new(w->w, kind, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return js_is_object(hold) ? r : JS_EXCEPTION;
}

WEB_OP(TrustedTypePolicy, createHTML) { return policy_make(w, TRUST_HTML); }

WEB_OP(TrustedTypePolicy, createScript) { return policy_make(w, TRUST_SCRIPT); }

WEB_OP(TrustedTypePolicy, createScriptURL) { return policy_make(w, TRUST_URL); }

/**
 * Release the names a factory knows.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void factory_finalize(JSRuntime* rt, void* p) {
    TrustFactory* f = p;
    for (size_t i = 0; i < f->names.n; i++)
        free((char*)f->names.p[i].p);
    vec_free(&f->names);
}

/**
 * Mark the default policy and the empty objects of a factory.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void factory_trace(JSTracer* t, void* p) {
    const TrustFactory* f = p;
    js_trace(t, f->dflt);
    for (int k = TRUST_HTML; k <= TRUST_URL; k++)
        js_trace(t, f->empty[k]);
}

WEB_CLASS(TrustedTypePolicyFactory, .trace = factory_trace, .finalize = factory_finalize);

/**
 * Return the factory of a realm, made on first use.
 * @param w (Web*)
 * @return (TrustFactory*)
 */
static TrustFactory* factory(Web* w) {
    JSValue v = *web_same(w, w, WI_Window, &factory_key);
    if (!v) {
        v = ((TrustFactory*)web_obj_new(w, WI_TrustedTypePolicyFactory, sizeof(TrustFactory)))
                ->o.self;
        *web_same(w, w, WI_Window, &factory_key) = v;
    }
    return web_unwrap(v, WI_TrustedTypePolicyFactory);
}

WEB_GET(WindowOrWorkerGlobalScope, trustedTypes) { return factory(w->w)->o.self; }

#define FACTORY ((TrustFactory*)w->self)

WEB_OP(TrustedTypePolicyFactory, createPolicy) {
    enum { MAX_POLICIES = 10000 };

    Str name   = w->a[0].s;
    bool again = false, dflt = str_eq(name, S("default"));
    for (size_t i = 0; i < FACTORY->names.n && !again; i++)
        again = str_eq(FACTORY->names.p[i], name);
    if (w->w->page && !w->w->home && !page_csp_type_policy(w->w->page, name, again))
        return web_type_error(
            w, "Policy \"" STR_FMT "\" is disallowed by the page's Content Security Policy.",
            STR_ARG(name));
    if (dflt && FACTORY->dflt)
        return web_type_error(w, "Policy with name \"default\" already exists.");
    if (FACTORY->names.n >= MAX_POLICIES)
        return web_range_error(w, "Too many policies.");
    static const int members[] = {[TRUST_HTML]   = WD_TrustedTypePolicyOptions_createHTML,
                                  [TRUST_SCRIPT] = WD_TrustedTypePolicyOptions_createScript,
                                  [TRUST_URL]    = WD_TrustedTypePolicyOptions_createScriptURL};
    const WVal* options        = w->a[1].dict;
    TrustPolicy* p             = web_obj_new(w->w, WI_TrustedTypePolicy, sizeof *p);
    p->name                    = (Str){str_dupz(name), name.n};
    for (int k = TRUST_HTML; k <= TRUST_URL; k++)
        if (options[members[k]].has)
            p->make[k] = options[members[k]].v;
    if (!again)
        vec_push(&FACTORY->names, ((Str){str_dupz(name), name.n}));
    if (dflt)
        FACTORY->dflt = p->o.self;
    return p->o.self;
}

WEB_GET(TrustedTypePolicyFactory, defaultPolicy) { return FACTORY->dflt ? FACTORY->dflt : JS_NULL; }

WEB_OP(TrustedTypePolicyFactory, isHTML) { return js_bool(web_unwrap(w->a[0].v, WI_TrustedHTML)); }

WEB_OP(TrustedTypePolicyFactory, isScript) {
    return js_bool(web_unwrap(w->a[0].v, WI_TrustedScript));
}

WEB_OP(TrustedTypePolicyFactory, isScriptURL) {
    return js_bool(web_unwrap(w->a[0].v, WI_TrustedScriptURL));
}

/**
 * Return the empty object of a kind, always the same one.
 * @param w (WCall*)
 * @param kind (WebTrust)
 * @return (JSValue)
 */
static JSValue empty(WCall* w, WebTrust kind) {
    if (!FACTORY->empty[kind])
        FACTORY->empty[kind] = trusted_new(w->w, kind, S(""));
    return FACTORY->empty[kind];
}

WEB_GET(TrustedTypePolicyFactory, emptyHTML) { return empty(w, TRUST_HTML); }

WEB_GET(TrustedTypePolicyFactory, emptyScript) { return empty(w, TRUST_SCRIPT); }

#define TEXT(s) {"" s, sizeof(s) - 1}

static const struct {
    Str el, name;
    WebTrust kind;
    bool svg, attr, prop;
} places[] = {
    {TEXT("iframe"), TEXT("srcdoc"), TRUST_HTML, false, true, true},
    {TEXT("script"), TEXT("src"), TRUST_URL, false, true, true},
    {TEXT("script"), TEXT("href"), TRUST_URL, true, true, false},
    {TEXT("script"), TEXT("innerText"), TRUST_SCRIPT, false, false, true},
    {TEXT("script"), TEXT("textContent"), TRUST_SCRIPT, false, false, true},
    {TEXT("script"), TEXT("text"), TRUST_SCRIPT, false, false, true},
};

/**
 * Tell what an attribute takes.
 * @param el_ns (Atom)
 * @param tag (Str)
 * @param ns (Atom) of the attribute
 * @param name (Str) its local name
 * @return (WebTrust)
 */
static WebTrust attr_kind(Atom el_ns, Str tag, Atom ns, Str name) {
    if (!ns && str_starts(name, S("on")) && web_handler_known(name))
        return TRUST_SCRIPT;
    bool svg = el_ns == ATOM("http://www.w3.org/2000/svg");
    if ((!svg && el_ns != ATOM("http://www.w3.org/1999/xhtml")) ||
        (ns && !(svg && ns == ATOM("http://www.w3.org/1999/xlink"))))
        return TRUST_NONE;
    for (size_t i = 0; i < ARRAY_LEN(places); i++)
        if (places[i].attr && places[i].svg == svg && str_eq(places[i].el, tag) &&
            str_eq(places[i].name, name))
            return places[i].kind;
    return TRUST_NONE;
}

/**
 * Return a namespace argument as an atom; HTML's when it is null or empty.
 * @param a (const WVal*)
 * @return (Atom)
 */
static Atom element_ns(const WVal* a) {
    return a->kind == WT_UNDEF || !a->s.n ? ATOM("http://www.w3.org/1999/xhtml") : atom(a->s);
}

/**
 * Return the name of the interface of a kind, null for TRUST_NONE.
 * @param w (Web*)
 * @param kind (WebTrust)
 * @return (JSValue)
 */
static JSValue kind_js(Web* w, WebTrust kind) {
    return kind ? web_str(w, str_c(web_ifaces[kinds[kind].id].name)) : JS_NULL;
}

WEB_OP(TrustedTypePolicyFactory, getAttributeType) {
    Atom ns = w->a[3].kind == WT_UNDEF || !w->a[3].s.n ? 0 : atom(w->a[3].s);
    return kind_js(w->w, attr_kind(element_ns(&w->a[2]), web_lower(w, w->a[0].s), ns,
                                   web_lower(w, w->a[1].s)));
}

WEB_OP(TrustedTypePolicyFactory, getPropertyType) {
    Str tag = web_lower(w, w->a[0].s), name = w->a[1].s;
    if (element_ns(&w->a[2]) == ATOM("http://www.w3.org/1999/xhtml"))
        for (size_t i = 0; i < ARRAY_LEN(places); i++)
            if (places[i].prop && str_eq(places[i].el, tag) && str_eq(places[i].name, name))
                return kind_js(w->w, places[i].kind);
    bool html = str_eq(name, S("innerHTML")) || str_eq(name, S("outerHTML"));
    return kind_js(w->w, html ? TRUST_HTML : TRUST_NONE);
}

/**
 * Tell what the policy of a realm asks of strings that become code.
 * @param w (const Web*)
 * @return (CspTrust)
 */
static CspTrust asked(const Web* w) {
    return w->worker ? web_worker_trust(w->worker) : page_csp_trust(w->page);
}

/**
 * Tell whether a realm has to show Trusted Types: what runs there is the page's own script.
 * @param w (const Web*)
 * @return (bool)
 */
static bool wants(const Web* w) { return asked(w) != CSP_TRUST_FREE && !w->home && !w->rt->world; }

/**
 * Report where a string came from in the way the specification cuts it: without the beginning that
 * all dynamic functions share.
 * @param w (Web*)
 * @param sink (Str)
 * @param in (Str)
 * @return (void)
 */
static void report(Web* w, Str sink, Str in) {
    if (w->worker) {
        web_worker_console(w, 3,
                           S("A string was used where the policy of this worker requires a "
                             "Trusted Type"),
                           sink, 0);
        return;
    }
    static const char* const starts[] = {"function anonymous", "async function anonymous",
                                         "function* anonymous", "async function* anonymous"};
    for (size_t i = 0; str_eq(sink, S("Function")) && i < ARRAY_LEN(starts); i++)
        if (str_starts(in, str_c(starts[i]))) {
            in = str_sub(in, strlen(starts[i]), in.n);
            break;
        }
    page_csp_untrusted(w->page, sink, in);
}

typedef enum { PASS, CHANGED, REFUSED, THREW } Verdict;

/**
 * Hold a plain string against the page's policy: its default Trusted Types policy may change it,
 * without an answer from there it is reported and, when the policy is enforced, refused.
 * @param w (Web*)
 * @param kind (WebTrust)
 * @param sink (Str)
 * @param in (Str)
 * @param out (Buf*) empty at first
 * @return (Verdict)
 */
static Verdict judge(Web* w, WebTrust kind, Str sink, Str in, Buf* out) {
    if (!wants(w))
        return PASS;
    const CspTrust trust = asked(w);
    const TrustPolicy* p = web_unwrap(factory(w)->dflt, WI_TrustedTypePolicy);
    if (p) {
        JSValue argv[] = {web_str(w, in), web_str(w, str_c(web_ifaces[kinds[kind].id].name)),
                          web_str(w, sink)};
        int r          = policy_ask(w, p, kind, ARRAY_LEN(argv), argv, out);
        if (r)
            return r > 0 ? CHANGED : THREW;
    }
    report(w, sink, in);
    return trust == CSP_TRUST_ENFORCE ? REFUSED : PASS;
}

/**
 * Hold a plain string given to an API against the page's policy.
 * @param w (WCall*)
 * @param kind (WebTrust)
 * @param sink (Str)
 * @param s (Str*) what the default policy made of it afterwards
 * @return (bool) false: threw
 */
bool web_trust(WCall* w, WebTrust kind, Str sink, Str* s) {
    if (!wants(w->w))
        return true;
    Buf b     = {0};
    Verdict v = judge(w->w, kind, sink, *s, &b);
    if (v == CHANGED)
        *s = b.n ? arena_str(&w->ar, buf_str(&b)) : S("");
    buf_free(&b);
    if (v == REFUSED)
        web_type_error(w, "This document requires '%s' assignment.",
                       web_ifaces[kinds[kind].id].name);
    return v < REFUSED;
}

/**
 * Finish the conversion of an argument that may be a Trusted Type: from now on it is a string, and
 * .trusted tells what it was. Plain strings are held against the page's policy where the type names
 * one kind; for others the function does it that is called.
 * @param w (WCall*)
 * @param t (const WebType*) a union
 * @param v (WVal*)
 * @return (bool) false: threw
 */
bool web_trust_arg(WCall* w, const WebType* t, WVal* v) {
    WebTrust want = TRUST_NONE;
    int named     = 0;
    for (int i = 0; i < t->nsub; i++)
        for (WebTrust k = TRUST_HTML; k <= TRUST_URL; k++)
            if (t->sub[i].kind == WT_IFACE && t->sub[i].ref == kinds[k].id) {
                want = k;
                named++;
            }
    if (v->kind == WT_IFACE) {
        for (WebTrust k = TRUST_HTML; k <= TRUST_URL; k++) {
            const Trusted* x = web_unwrap(v->v, kinds[k].id);
            if (!x)
                continue;
            v->kind    = WT_STR;
            v->trusted = k;
            v->s       = arena_str(&w->ar, x->data);
        }
        return true;
    }
    if ((v->kind != WT_STR && v->kind != WT_USV) || named != 1 || !wants(w->w))
        return true;
    const char* iface = w->iface ? w->iface->name : "Window";
    if (!strcmp(iface, "SVGAnimatedString") ||
        (!strcmp(iface, "Document") && w->m && !strncmp(w->m->name, "write", 5)))
        return true;
    char sink[96];
    snprintf(sink, sizeof sink, "%s %s", iface, w->m ? w->m->name : "constructor");
    return web_trust(w, want, str_c(sink), &v->s);
}

/**
 * Hold the value of an attribute against the page's policy before it is set.
 * @param w (WCall*)
 * @param e (const Element*)
 * @param ns (Atom)
 * @param name (Str) the local name
 * @param has (WebTrust) what the value is known to be
 * @param s (Str*)
 * @return (bool) false: threw
 */
bool web_trust_attr(WCall* w, const Element* e, Atom ns, Str name, WebTrust has, Str* s) {
    if (!e || !wants(w->w))
        return true;
    WebTrust kind = attr_kind(web_el_ns(e), atom_str(e->tag), ns, name);
    if (!kind || kind == has)
        return true;
    char sink[96];
    const char* iface = kind == TRUST_SCRIPT ? "Element" : web_ifaces[web_node_iface(&e->n)].name;
    snprintf(sink, sizeof sink, "%s " STR_FMT, iface, STR_ARG(name));
    return web_trust(w, kind, str_c(sink), s);
}

/**
 * Hold the value of an Attr against the page's policy: one without an element can take anything.
 * @param w (WCall*)
 * @param x (const AttrNode*)
 * @param e (const Element*) that has it or is to have it; may be NULL
 * @param s (Str*)
 * @return (bool) false: threw
 */
bool web_trust_attr_node(WCall* w, const AttrNode* x, const Element* e, Str* s) {
    return web_trust_attr(w, e, x->ns_uri, atom_str(x->local), TRUST_NONE, s);
}

/**
 * Note that a script element may run this text.
 * @param w (Web*)
 * @param e (Node*)
 * @param text (Str)
 * @return (void)
 */
void web_trust_text(Web* w, Node* e, Str text) {
    if (!wants(w))
        return;
    JSValue v                   = web_str(w, text);
    *web_state(w, e, &text_key) = v;
}

/**
 * Note that the text a script element has now may run: it was parsed from what was let through.
 * @param w (Web*)
 * @param e (Node*)
 * @return (void)
 */
void web_trust_script(Web* w, Node* e) {
    if (!wants(w))
        return;
    Buf b = {0};
    web_child_text(e, &b);
    web_trust_text(w, e, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

/**
 * Hold the text of a script element against the page's policy before it runs.
 * @param w (Web*)
 * @param e (Element*)
 * @param text (Buf*) what the default policy made of it afterwards
 * @return (bool) false: it must not run
 */
bool web_trusted_script(Web* w, Element* e, Buf* text) {
    if (!wants(w))
        return true;
    JSValue ok = *web_state(w, &e->n, &text_key);
    Str in     = text->n ? buf_str(text) : S("");
    if (js_is_string(ok) && str_eq(js_str_atomic(w->cx, ok), in))
        return true;
    Buf b = {0};
    Verdict v =
        judge(w, TRUST_SCRIPT,
              e->ns == NS_SVG ? S("SVGScriptElement text") : S("HTMLScriptElement text"), in, &b);
    if (v == CHANGED) {
        buf_free(text);
        *text = b;
        return true;
    }
    buf_free(&b);
    if (v == THREW)
        web_report_pending(w);
    return v == PASS;
}

/**
 * Hold the code of a javascript: URL against the policy of the page that goes there.
 * @param w (Web*)
 * @param code (Str) as it is in the URL
 * @param out (Buf*) the code to run
 * @return (bool) false: it must not run
 */
bool web_trusted_url(Web* w, Str code, Buf* out) {
    const Str sink = S("Location href");
    Verdict v      = judge(w, TRUST_SCRIPT, sink, code, out);
    if (v == THREW) {
        js_take_exception(w->cx);
        report(w, sink, code);
        v = asked(w) == CSP_TRUST_ENFORCE ? REFUSED : PASS;
    }
    if (v == PASS)
        buf_puts(out, code);
    return v < REFUSED;
}

/**
 * Host hook: return the code that a TrustedScript given to eval() stands for, or v itself.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue web_eval_text(JSContext* cx, JSValue v) {
    const Trusted* t = web_unwrap(v, WI_TrustedScript);
    return t ? js_string(cx, t->data) : v;
}

/**
 * Tell whether all that a dynamic function is made of came as TrustedScript, unchanged since.
 * @param cx (JSContext*)
 * @param ask (const JSEvalAsk*)
 * @return (bool)
 */
static bool all_trusted(JSContext* cx, const JSEvalAsk* ask) {
    Buf b   = {0};
    bool ok = ask->argc > 0;
    for (int i = 0; i < ask->argc && ok; i++) {
        const Trusted* t = web_unwrap(ask->argv[i], WI_TrustedScript);
        if (!(ok = t != NULL))
            break;
        if (i == ask->argc - 1) {
            ok = str_eq(js_str_atomic(cx, ask->body), t->data);
            break;
        }
        if (i)
            buf_putc(&b, ',');
        buf_puts(&b, t->data);
    }
    if (ok && ask->function)
        ok = str_eq(js_str_atomic(cx, ask->params), b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return ok;
}

/**
 * Hold a string for eval() or a Function constructor against the page's policy. The default policy
 * can let it pass but not change it.
 * @param w (Web*)
 * @param ask (const JSEvalAsk*)
 * @return (bool)
 */
bool web_trusted_eval(Web* w, const JSEvalAsk* ask) {
    if (!wants(w) || all_trusted(w->cx, ask))
        return true;
    Buf in = {0}, out = {0};
    buf_puts(&in, js_str_atomic(w->cx, ask->code));
    Str code  = in.n ? buf_str(&in) : S("");
    Verdict v = judge(w, TRUST_SCRIPT, ask->function ? S("Function") : S("eval"), code, &out);
    if (v == CHANGED && !str_eq(out.n ? buf_str(&out) : S(""), code))
        v = REFUSED;
    buf_free(&in);
    buf_free(&out);
    if (v == THREW)
        js_take_exception(w->cx);
    if (v >= REFUSED)
        js_throw_error(w->cx, JS_EVAL_ERROR,
                       "Refused to evaluate a string as JavaScript because this document requires "
                       "'TrustedScript' assignment");
    return v < REFUSED;
}
