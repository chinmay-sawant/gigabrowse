#include "scriptlets.h"
#include "web.h"
#include <math.h>

#define HELD S("held")
#define FIXED S("fixed")
#define ASK S("ask")
#define TELL S("tell")

/**
 * Return a promise from a function of a list's choice.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue promise_fn(JSCall* c) {
    return js_promise_resolve(c->cx, c->magic ? js_object(c->cx) : JS_UNDEFINED);
}

/**
 * Return a boolean from a function of a list's choice.
 * @param c (JSCall*) magic: which
 * @return (JSValue)
 */
static JSValue bool_fn(JSCall* c) { return js_bool(c->magic); }

/**
 * Throw from a function of a list's choice.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue throw_fn(JSCall* c) { return js_throw_error(c->cx, JS_ERROR, "%s", ""); }

/**
 * Read a number.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool number_read(Str s, f64* out) {
    char text[32], *end;
    if (!s.n || s.n >= sizeof text || !(ch_digit(s.p[0]) || s.p[0] == '-' || s.p[0] == '.'))
        return false;
    memcpy(text, s.p, s.n);
    text[s.n] = 0;
    *out      = strtod(text, &end);
    return !*end && isfinite(*out);
}

/**
 * Make the value that a rule wants a property to have.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @param out (JSValue*)
 * @return (bool) false when it is none that lists may use
 */
static bool value_make(JSContext* cx, const Scriptlet* s, JSValue* out) {
    const Str v = s->nargs > 1 ? s->args[1] : S("");
    f64 n;

    const struct {
        Str name;
        JSValue v;
    } plain[] = {{S("undefined"), JS_UNDEFINED},
                 {S("false"), JS_FALSE},
                 {S("true"), JS_TRUE},
                 {S("null"), JS_NULL}};

    static const struct {
        Str name;
        JSNative fn;
        int magic;
    } fns[] = {{S("trueFunc"), bool_fn, 1},
               {S("falseFunc"), bool_fn, 0},
               {S("throwFunc"), throw_fn, 0},
               {S("noopPromiseResolve"), promise_fn, 0},
               {S("noopPromiseFunc"), promise_fn, 1}};

    static const Str words[] = {S("yes"),      S("no"),       S("on"),      S("off"),
                                S("y"),        S("n"),        S("accept"),  S("reject"),
                                S("accepted"), S("rejected"), S("allowed"), S("denied")};
    for (size_t i = 0; i < ARRAY_LEN(plain); i++)
        if (str_eq(v, plain[i].name)) {
            *out = plain[i].v;
            return true;
        }
    for (size_t i = 0; i < ARRAY_LEN(fns); i++)
        if (str_eq(v, fns[i].name)) {
            *out = js_function(cx, S(""), fns[i].fn, 0, fns[i].magic, NULL);
            return true;
        }
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        if (str_eq(v, words[i])) {
            *out = js_string(cx, v);
            return true;
        }
    if (str_eq(v, S("noopFunc")))
        *out = scriptlet_noop(cx);
    else if (str_eq(v, S("''")) || (!v.n && s->nargs > 1))
        *out = js_string(cx, S(""));
    else if (str_eq(v, S("[]")) || str_eq(v, S("emptyArr")))
        *out = js_array(cx, NULL, 0);
    else if (str_eq(v, S("{}")) || str_eq(v, S("emptyObj")))
        *out = js_object(cx);
    else if (number_read(v, &n) && (s->trusted || fabs(n) <= 32767))
        *out = js_number(n);
    else if (s->trusted && str_starts(v, S("json:")))
        *out = js_json_parse(cx, str_sub(v, 5, v.n));
    else if (s->trusted)
        *out = js_string(cx, v);
    else
        return false;
    return !js_is_exception(*out);
}

/**
 * Tell whether two values are of the kind that typeof tells apart.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
static bool same_kind(JSValue a, JSValue b) {
    return js_is_function(a) == js_is_function(b) && js_is_object(a) == js_is_object(b) &&
           js_is_string(a) == js_is_string(b) && js_is_number(a) == js_is_number(b) &&
           js_is_bool(a) == js_is_bool(b);
}

static bool trap_at(JSContext* cx, Scriptlet* s, JSValue owner, int at);

/**
 * Return a part of the path that a scriptlet is about: "a.b.c".
 * @param s (const Scriptlet*)
 * @param at (int)
 * @param last (bool*)
 * @return (Str) empty behind the end
 */
static Str path_part(const Scriptlet* s, int at, bool* last) {
    Str rest = s->nargs ? s->args[0] : S("");
    for (;; at--) {
        const ptrdiff_t dot = str_find_ch(rest, '.');
        *last               = dot < 0;
        Str part            = dot < 0 ? rest : str_sub(rest, 0, (size_t)dot);
        if (!at)
            return part;
        if (dot < 0)
            return S("");
        rest = str_sub(rest, (size_t)dot + 1, rest.n);
    }
}

/**
 * Tell whether the script that runs is one that a rule is about.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @return (bool)
 */
static bool script_meant(JSContext* cx, Scriptlet* s) {
    if (s->asking)
        return false;
    s->asking              = true;
    const JSValue document = js_get(cx, js_global(cx), S("document"));
    const JSValue script   = js_get(cx, document, S("currentScript"));
    Node* n                = js_is_object(script) ? web_unwrap_node(script) : NULL;
    s->asking              = false;
    scriptlet_quiet(cx);
    if (!is_el(n))
        return false;
    const Str src = el_get((Element*)n, A_src);
    Buf b         = {0};
    bool meant    = needle_empty(&s->two) || (src.n && needle_in(&s->two, src));
    if (meant && !needle_empty(&s->one)) {
        node_text_content(n, &b);
        meant = needle_in(&s->one, src.n ? src : buf_str(&b));
    }
    buf_free(&b);
    return meant;
}

/**
 * End the script that asked.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @return (JSValue) JS_EXCEPTION
 */
static JSValue end_script(JSContext* cx, const Scriptlet* s) {
    bool last;
    Str name = path_part(s, 0, &last);
    return js_throw_error(cx, JS_REFERENCE_ERROR, STR_FMT " is not defined", STR_ARG(name));
}

/**
 * Getter of a trap.
 * @param c (JSCall*) magic: place in the path
 * @return (JSValue)
 */
static JSValue trap_get(JSCall* c) {
    const JSValue cell = js_closure_get(c->callee, 1);
    Scriptlet* s       = scriptlet_of(c->callee);
    bool last          = false;
    if (s)
        path_part(s, c->magic, &last);
    if (last && s->kind == SL_SET)
        return js_get(c->cx, cell, FIXED);
    if (last &&
        (s->kind == SL_ABORT_READ || (s->kind == SL_ABORT_SCRIPT && script_meant(c->cx, s))))
        return end_script(c->cx, s);
    const JSValue ask = js_get(c->cx, cell, ASK);
    return js_is_function(ask) ? js_call(c->cx, ask, c->this_val, 0, NULL)
                               : js_get(c->cx, cell, HELD);
}

/**
 * Setter of a trap.
 * @param c (JSCall*) magic: place in the path
 * @return (JSValue)
 */
static JSValue trap_set(JSCall* c) {
    const JSValue cell = js_closure_get(c->callee, 1), v = js_argn(c, 0);
    Scriptlet* s = scriptlet_of(c->callee);
    bool last    = false;
    if (s)
        path_part(s, c->magic, &last);
    if (last && s->kind == SL_SET) {
        const JSValue fixed = js_get(c->cx, cell, FIXED);
        if (!js_is_nullish(v) && !js_is_nullish(fixed) && !same_kind(v, fixed))
            js_set(c->cx, cell, FIXED, v);
        return JS_UNDEFINED;
    }
    if (last &&
        (s->kind == SL_ABORT_WRITE || (s->kind == SL_ABORT_SCRIPT && script_meant(c->cx, s))))
        return end_script(c->cx, s);
    js_set(c->cx, cell, HELD, v);
    if (s && !last && js_is_object(v))
        trap_at(c->cx, s, v, c->magic + 1);
    const JSValue tell = js_get(c->cx, cell, TELL);
    if (js_is_function(tell))
        js_call(c->cx, tell, c->this_val, 1, &v);
    return JS_UNDEFINED;
}

/**
 * Set a trap on a part of the path, or go on to where the next one is.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @param owner (JSValue)
 * @param at (int)
 * @return (bool)
 */
static bool trap_at(JSContext* cx, Scriptlet* s, JSValue owner, int at) {
    bool last;
    const Str name = path_part(s, at, &last);
    if (!name.n || at >= CHAIN_MAX)
        return false;
    const JSValue now = js_get(cx, owner, name);
    if (js_is_exception(now)) {
        scriptlet_quiet(cx);
        return false;
    }
    if (!last && js_is_object(now))
        return trap_at(cx, s, now, at + 1);
    const JSValue cell = js_object(cx);
    if (last && s->kind == SL_SET) {
        JSValue v;
        if (!value_make(cx, s, &v) ||
            (!js_is_nullish(now) && !js_is_nullish(v) && !same_kind(now, v)))
            return false;
        js_set(cx, cell, FIXED, v);
    }
    js_set(cx, cell, HELD, now);
    js_set(cx, cell, ASK, scriptlet_getter(cx, owner, name, false));
    js_set(cx, cell, TELL, scriptlet_getter(cx, owner, name, true));
    const JSValue get = scriptlet_fn(cx, s, name, trap_get, 0, at, cell, JS_UNDEFINED),
                  set = scriptlet_fn(cx, s, name, trap_set, 1, at, cell, JS_UNDEFINED);
    const bool ok =
        js_define_accessor(cx, owner, name, get, set, JS_ENUMERABLE | (last ? 0 : JS_CONFIGURABLE));
    scriptlet_quiet(cx);
    return ok;
}

/**
 * Call the function that a wrapper stands for.
 * @param c (JSCall*)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue pass_on(JSCall* c, const JSValue* argv) {
    return js_call(c->cx, js_closure_get(c->callee, 1), c->this_val, c->argc, argv);
}

/**
 * Tell whether what a needle looks for is in the text of a value: a function's source, mostly.
 * @param cx (JSContext*)
 * @param n (Needle*)
 * @param v (JSValue)
 * @return (bool)
 */
static bool text_has(JSContext* cx, Needle* n, JSValue v) {
    if (needle_empty(n))
        return true;
    Arena a       = {0};
    const Str s   = js_to_str(cx, v, &a);
    const bool is = s.p && needle_in(n, s);
    arena_free(&a);
    scriptlet_quiet(cx);
    return is;
}

/**
 * addEventListener without the listeners that a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue listener_fn(JSCall* c) {
    Scriptlet* s = scriptlet_of(c->callee);
    JSValue what = js_argn(c, 1);
    if (s && js_is_object(what) && !js_is_function(what)) {
        const JSValue handle = js_get(c->cx, what, S("handleEvent"));
        scriptlet_quiet(c->cx);
        if (js_is_function(handle))
            what = handle;
    }
    if (s && text_has(c->cx, &s->one, js_argn(c, 0)) && text_has(c->cx, &s->two, what))
        return JS_UNDEFINED;
    return pass_on(c, c->argv);
}

/**
 * Tell whether the wait of a timer is one that a rule is about: "", "*", "500" or "!500".
 * @param c (const JSCall*)
 * @param want (Str)
 * @return (bool)
 */
static bool wait_fits(const JSCall* c, Str want) {
    const bool other = want.n && want.p[0] == '!';
    f64 is           = 0, n;
    want             = str_sub(want, other, want.n);
    if (!number_read(want, &n))
        return true;
    if (js_is_number(js_argn(c, 1)))
        js_to_number(c->cx, js_argn(c, 1), &is);
    return (is == n) != other;
}

/**
 * setTimeout, setInterval and requestAnimationFrame that forget what a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue timer_fn(JSCall* c) {
    Scriptlet* s = scriptlet_of(c->callee);
    if (!s || !c->argc || !text_has(c->cx, &s->one, c->argv[0]) ||
        !wait_fits(c, s->nargs > 1 ? s->args[1] : S("")))
        return pass_on(c, c->argv);
    const JSValue args[] = {scriptlet_noop(c->cx), js_argn(c, 1)};
    return js_call(c->cx, js_closure_get(c->callee, 1), c->this_val, MIN(c->argc, 2), args);
}

/**
 * setTimeout and setInterval that go faster, for pages that make one wait.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue fast_fn(JSCall* c) {
    Scriptlet* s = scriptlet_of(c->callee);
    f64 by = .05, wait = 0;
    if (!s || c->argc < 2 || !js_is_number(c->argv[1]) || !text_has(c->cx, &s->one, c->argv[0]) ||
        !wait_fits(c, s->nargs > 1 && s->args[1].n ? s->args[1] : S("1000")))
        return pass_on(c, c->argv);
    if (s->nargs > 2)
        number_read(s->args[2], &by);
    js_to_number(c->cx, c->argv[1], &wait);
    JSValue* args = xcalloc((size_t)c->argc, sizeof *args);
    memcpy(args, c->argv, (size_t)c->argc * sizeof *args);
    args[1]           = js_number(wait * CLAMP(by, .001, 50.));
    const JSValue got = js_call(c->cx, js_closure_get(c->callee, 1), c->this_val, c->argc, args);
    free(args);
    return got;
}

/**
 * window.open that opens nothing for the addresses a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue open_fn(JSCall* c) {
    Scriptlet* s = scriptlet_of(c->callee);
    if (s && text_has(c->cx, &s->one, c->argc ? c->argv[0] : js_string(c->cx, S(""))))
        return JS_NULL;
    return pass_on(c, c->argv);
}

/**
 * eval that leaves out what a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue eval_fn(JSCall* c) {
    Scriptlet* s = scriptlet_of(c->callee);
    return s && text_has(c->cx, &s->one, js_argn(c, 0)) ? JS_UNDEFINED : pass_on(c, c->argv);
}

/**
 * alert that says nothing.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue alert_fn(JSCall* c) {
    return scriptlet_of(c->callee) ? JS_UNDEFINED : pass_on(c, c->argv);
}

/**
 * Begin a scriptlet of this file.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @return (void)
 */
void trap_begin(JSContext* cx, Scriptlet* s) {
    const JSValue global = js_global(cx);
    const Str one = s->nargs ? s->args[0] : S(""), two = s->nargs > 1 ? s->args[1] : S("");

    static const struct {
        ScriptletKind kind;
        Str name;
        JSNative fn;
    } wraps[] = {{SL_NO_TIMEOUT, S("setTimeout"), timer_fn},
                 {SL_NO_INTERVAL, S("setInterval"), timer_fn},
                 {SL_NO_FRAME, S("requestAnimationFrame"), timer_fn},
                 {SL_FAST_TIMEOUT, S("setTimeout"), fast_fn},
                 {SL_FAST_INTERVAL, S("setInterval"), fast_fn},
                 {SL_NO_OPEN, S("open"), open_fn},
                 {SL_NO_EVAL, S("eval"), eval_fn},
                 {SL_NO_ALERT, S("alert"), alert_fn}};

    if (s->kind <= SL_ABORT_SCRIPT) {
        const bool script = s->kind == SL_ABORT_SCRIPT;
        needle_set(&s->one, script ? two : S(""), false);
        needle_set(&s->two, script && s->nargs > 2 ? s->args[2] : S(""), false);
        Str path = one;
        if (str_starts(path, S("window.")) || str_starts(path, S("self.")))
            s->args[0] = str_sub(path, (size_t)str_find_ch(path, '.') + 1, path.n);
        trap_at(cx, s, global, 0);
        return;
    }
    if (s->kind == SL_NO_LISTENER) {
        needle_set(&s->one, one, false);
        needle_set(&s->two, two, false);
        if (needle_empty(&s->one) && needle_empty(&s->two))
            return;
        const JSValue target = js_get(cx, global, S("EventTarget"));
        scriptlet_wrap(cx, s, js_is_object(target) ? js_get(cx, target, S("prototype")) : JS_NULL,
                       S("addEventListener"), listener_fn, JS_UNDEFINED);
        return;
    }
    const bool old = s->kind == SL_NO_OPEN && (str_eq(one, S("0")) || str_eq(one, S("1")));
    Buf b          = {0};
    if (old)
        buf_printf(&b, "%s" STR_FMT, one.p[0] == '0' ? "!" : "", STR_ARG(two));
    needle_set(&s->one, old ? buf_str(&b) : s->kind == SL_NO_ALERT ? S("") : one, true);
    needle_set(&s->two, S(""), false);
    buf_free(&b);
    const bool timer = s->kind >= SL_NO_TIMEOUT && s->kind <= SL_NO_FRAME;
    if (timer && needle_empty(&s->one) && !two.n)
        return;
    for (size_t i = 0; i < ARRAY_LEN(wraps); i++)
        if (wraps[i].kind == s->kind)
            scriptlet_wrap(cx, s, global, wraps[i].name, wraps[i].fn, JS_UNDEFINED);
}
