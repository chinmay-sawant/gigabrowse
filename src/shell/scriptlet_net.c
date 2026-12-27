#include "scriptlets.h"
#include "web.h"

enum { PATH_DEEP = 24, WALK_MAX = 200000 };

typedef struct Walk {
    JSContext* cx;
    bool cut;
    int left;
} Walk;

static bool walk(Walk* w, JSValue v, Str path, int deep);

/**
 * Go on with every entry of an object or an array.
 * @param w (Walk*)
 * @param v (JSValue)
 * @param rest (Str) of the path, behind the sign
 * @param drop (bool) an entry that has the rest goes itself
 * @param deep (int)
 * @return (bool)
 */
static bool walk_each(Walk* w, JSValue v, Str rest, bool drop, int deep) {
    JSContext* cx = w->cx;
    bool any      = false;
    if (js_is_array(cx, v)) {
        for (i64 i = js_length(cx, v); i-- > 0 && w->left > 0;) {
            Walk look         = *w;
            look.cut          = w->cut && !drop;
            const JSValue one = js_get_index(cx, v, (u32)i);
            const bool has    = !rest.n || walk(&look, one, rest, deep + 1);
            w->left           = look.left - 1;
            any |= has;
            if (has && drop && w->cut) {
                const JSValue args[] = {js_int((i32)i), js_int(1)};
                js_call(cx, js_get(cx, v, S("splice")), v, 2, args);
            }
        }
        return any;
    }
    const JSValue keys = js_own_keys(cx, v);
    const i64 n        = js_is_exception(keys) ? 0 : js_length(cx, keys);
    for (i64 i = 0; i < n && w->left > 0; i++) {
        Arena a        = {0};
        Walk look      = *w;
        look.cut       = w->cut && !drop;
        const Str key  = js_to_str(cx, js_get_index(cx, keys, (u32)i), &a);
        const bool has = !rest.n || walk(&look, js_get(cx, v, key), rest, deep + 1);
        w->left        = look.left - 1;
        any |= has;
        if (has && drop && w->cut)
            js_delete(cx, v, key);
        arena_free(&a);
    }
    return any;
}

/**
 * Follow a path from a value, and take away what is at its end when the walk is to cut.
 * @param w (Walk*)
 * @param v (JSValue)
 * @param path (Str)
 * @param deep (int)
 * @return (bool) there is something
 */
static bool walk(Walk* w, JSValue v, Str path, int deep) {
    JSContext* cx = w->cx;
    if (js_has_exception(cx) || !js_is_object(v) || deep > PATH_DEEP || --w->left <= 0)
        return false;
    const ptrdiff_t dot = str_find_ch(path, '.');
    const Str part      = dot < 0 ? path : str_sub(path, 0, (size_t)dot);
    const Str rest      = dot < 0 ? S("") : str_sub(path, (size_t)dot + 1, path.n);
    const bool drop     = str_eq(part, S("[-]")) || str_eq(part, S("{-}"));
    if (drop || str_eq(part, S("[]")) || str_eq(part, S("{}")) || str_eq(part, S("*")))
        return walk_each(w, v, rest, drop, deep);
    if (js_has_own(cx, v, part) != 1)
        return false;
    if (rest.n)
        return walk(w, js_get(cx, v, part), rest, deep + 1);
    if (w->cut)
        js_delete(cx, v, part);
    return true;
}

/**
 * Take out of an object what a scriptlet names, if it has all that it asks for.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*) arguments: paths that go, paths that have to be there
 * @param v (JSValue)
 * @return (bool) something is gone
 */
static bool prune(JSContext* cx, const Scriptlet* s, JSValue v) {
    Walk w    = {.cx = cx, .left = WALK_MAX};
    bool any  = false;
    Str paths = s->nargs ? s->args[0] : S(""), needed = s->nargs > 1 ? s->args[1] : S(""), one;
    if (!js_is_object(v))
        return false;
    while (needed.n) {
        const ptrdiff_t gap = str_find_ch(needed, ' ');
        one                 = gap < 0 ? needed : str_sub(needed, 0, (size_t)gap);
        needed              = gap < 0 ? S("") : str_sub(needed, (size_t)gap + 1, needed.n);
        if (one.n && !walk(&w, v, one, 0)) {
            scriptlet_quiet(cx);
            return false;
        }
    }
    w.cut = true;
    while (paths.n) {
        const ptrdiff_t gap = str_find_ch(paths, ' ');
        one                 = gap < 0 ? paths : str_sub(paths, 0, (size_t)gap);
        paths               = gap < 0 ? S("") : str_sub(paths, (size_t)gap + 1, paths.n);
        any |= one.n && walk(&w, v, one, 0);
    }
    scriptlet_quiet(cx);
    return any;
}

/**
 * JSON.parse that leaves out what a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue parse_fn(JSCall* c) {
    const JSValue v = js_call(c->cx, js_closure_get(c->callee, 1), c->this_val, c->argc, c->argv);
    const Scriptlet* s = scriptlet_of(c->callee);
    if (s && !js_is_exception(v))
        prune(c->cx, s, v);
    return v;
}

/**
 * When the JSON of an answer is there: leave out what a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue parsed_fn(JSCall* c) {
    const Scriptlet* s = scriptlet_of(c->callee);
    if (s)
        prune(c->cx, s, js_argn(c, 0));
    return js_argn(c, 0);
}

/**
 * Response.json that leaves out what a rule names.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue json_fn(JSCall* c) {
    const JSValue p = js_call(c->cx, js_closure_get(c->callee, 1), c->this_val, c->argc, c->argv);
    const Scriptlet* s = scriptlet_of(c->callee);
    if (!s || !js_is_promise(p))
        return p;
    return js_promise_then(
        c->cx, p, scriptlet_fn(c->cx, s, S(""), parsed_fn, 1, 0, JS_UNDEFINED, JS_UNDEFINED),
        JS_UNDEFINED);
}

/**
 * Return the argument that says which requests a scriptlet is about.
 * @param s (const Scriptlet*)
 * @return (Str) empty: all
 */
static Str which(const Scriptlet* s) {
    const bool prunes = s->kind == SL_PRUNE_FETCH || s->kind == SL_PRUNE_XHR,
               swaps  = s->kind == SL_REPLACE_FETCH || s->kind == SL_REPLACE_XHR;
    if (swaps)
        return s->nargs > 2 ? s->args[2] : S("");
    for (int i = 2; prunes && i + 1 < s->nargs; i++)
        if (str_eq(s->args[i], S("propsToMatch")))
            return s->args[i + 1];
    return prunes || !s->nargs ? S("") : s->args[0];
}

/**
 * Read what a rule says about requests: a part of the address, or words like "method:POST url:x".
 * @param s (Scriptlet*) gets needles for the address and the method
 * @return (void)
 */
static void which_read(Scriptlet* s) {
    Str rest = which(s), url = rest, method = S("");
    if (str_find(rest, S("url:")) >= 0 || str_find(rest, S("method:")) >= 0) {
        url = S("");
        while (rest.n) {
            const ptrdiff_t gap = str_find_ch(rest, ' ');
            const Str one       = gap < 0 ? rest : str_sub(rest, 0, (size_t)gap);
            rest                = gap < 0 ? S("") : str_sub(rest, (size_t)gap + 1, rest.n);
            if (str_starts(one, S("url:")))
                url = str_sub(one, 4, one.n);
            else if (str_starts(one, S("method:")))
                method = str_sub(one, 7, one.n);
        }
    }
    needle_set(&s->one, url, true);
    needle_set(&s->two, method, true);
}

/**
 * Tell whether a scriptlet is about a request.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @param url (JSValue)
 * @param method (JSValue) undefined: GET
 * @return (bool)
 */
static bool meant(JSContext* cx, Scriptlet* s, JSValue url, JSValue method) {
    Arena a       = {0};
    const Str u   = js_to_str(cx, url, &a);
    const Str m   = js_is_string(method) ? js_to_str(cx, method, &a) : S("GET");
    const bool is = needle_in(&s->one, u) && needle_in(&s->two, m);
    arena_free(&a);
    scriptlet_quiet(cx);
    return is;
}

/**
 * Make a new text of an answer.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @param text (JSValue) a string
 * @return (JSValue) undefined when it stays
 */
static JSValue text_changed(JSContext* cx, Scriptlet* s, JSValue text) {
    Arena a       = {0};
    Buf b         = {0};
    JSValue out   = JS_UNDEFINED;
    const Str old = js_to_str(cx, text, &a);
    if (s->kind == SL_PRUNE_FETCH || s->kind == SL_PRUNE_XHR) {
        const JSValue v = old.n ? js_json_parse(cx, old) : JS_UNDEFINED;
        if (!js_is_exception(v) && prune(cx, s, v))
            out = js_json_stringify(cx, v);
    } else {
        Needle n;
        needle_set(&n, s->nargs ? s->args[0] : S(""), false);
        if (needle_replace(&n, old, s->nargs > 1 ? s->args[1] : S(""), &b))
            out = js_string(cx, buf_str(&b));
        needle_free(&n);
    }
    scriptlet_quiet(cx);
    buf_free(&b);
    arena_free(&a);
    return out;
}

/**
 * Make a Response.
 * @param cx (JSContext*)
 * @param body (JSValue)
 * @param like (JSValue) a Response whose status, headers and address it gets, or undefined
 * @param url (JSValue) without one like it
 * @return (JSValue)
 */
static JSValue response_make(JSContext* cx, JSValue body, JSValue like, JSValue url) {
    static const Str same[] = {S("status"), S("statusText"), S("headers")};
    const JSValue init      = js_object(cx);
    for (size_t i = 0; i < ARRAY_LEN(same) && js_is_object(like); i++)
        js_set(cx, init, same[i], js_get(cx, like, same[i]));
    const JSValue args[] = {body, init};
    const JSValue r      = js_construct(cx, js_get(cx, js_global(cx), S("Response")), 2, args);
    if (js_is_exception(r))
        return r;
    js_define(cx, r, S("url"), js_is_object(like) ? js_get(cx, like, S("url")) : url,
              JS_CONFIGURABLE);
    if (js_is_object(like))
        js_define(cx, r, S("type"), js_get(cx, like, S("type")), JS_CONFIGURABLE);
    return r;
}

/**
 * When the text of an answer is there: give back the answer, with another text if a rule wants.
 * @param c (JSCall*) capture 1: the Response
 * @return (JSValue)
 */
static JSValue text_there(JSCall* c) {
    const JSValue old  = js_closure_get(c->callee, 1);
    Scriptlet* s       = scriptlet_of(c->callee);
    const JSValue text = s ? text_changed(c->cx, s, js_argn(c, 0)) : JS_UNDEFINED;
    if (js_is_undefined(text))
        return old;
    const JSValue r = response_make(c->cx, text, old, JS_UNDEFINED);
    scriptlet_quiet(c->cx);
    return js_is_exception(r) ? old : r;
}

/**
 * When an answer could not be read twice: give back the first.
 * @param c (JSCall*) capture 1: the Response
 * @return (JSValue)
 */
static JSValue text_lost(JSCall* c) { return js_closure_get(c->callee, 1); }

/**
 * When an answer is there: read a copy of it.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue answer_there(JSCall* c) {
    JSContext* cx      = c->cx;
    const JSValue r    = js_argn(c, 0);
    const Scriptlet* s = scriptlet_of(c->callee);
    if (!s || !js_is_object(r))
        return r;
    const JSValue copy = js_call(cx, js_get(cx, r, S("clone")), r, 0, NULL);
    const JSValue text =
        js_is_exception(copy) ? copy : js_call(cx, js_get(cx, copy, S("text")), copy, 0, NULL);
    scriptlet_quiet(cx);
    if (!js_is_promise(text))
        return r;
    return js_promise_then(cx, text, scriptlet_fn(cx, s, S(""), text_there, 1, 0, r, JS_UNDEFINED),
                           scriptlet_fn(cx, s, S(""), text_lost, 1, 0, r, JS_UNDEFINED));
}

/**
 * Make what a request that never goes out seems to be answered with.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @return (JSValue)
 */
static JSValue made_body(JSContext* cx, const Scriptlet* s) {
    const Str want = s->nargs > 1 ? s->args[1] : S("");
    return js_string(cx, str_eq(want, S("emptyObj"))   ? S("{}")
                         : str_eq(want, S("emptyArr")) ? S("[]")
                         : str_eq(want, S("true"))     ? S("true")
                                                       : S(""));
}

/**
 * fetch without the requests that a rule names, or with other answers to them.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue fetch_fn(JSCall* c) {
    JSContext* cx = c->cx;
    Scriptlet* s  = scriptlet_of(c->callee);
    JSValue url = js_argn(c, 0), method = JS_UNDEFINED;
    if (js_is_object(url)) {
        const JSValue inner = js_get(cx, url, S("url"));
        if (js_is_string(inner)) {
            method = js_get(cx, url, S("method"));
            url    = inner;
        }
    }
    if (js_is_object(js_argn(c, 1)) && js_is_string(js_get(cx, c->argv[1], S("method"))))
        method = js_get(cx, c->argv[1], S("method"));
    scriptlet_quiet(cx);
    const bool is = s && c->argc && meant(cx, s, url, method);
    if (is && s->kind == SL_NO_FETCH) {
        const JSValue r = response_make(cx, made_body(cx, s), JS_UNDEFINED, js_to_string(cx, url));
        if (!js_is_exception(r))
            return js_promise_resolve(cx, r);
        scriptlet_quiet(cx);
    }
    const JSValue p = js_call(cx, js_closure_get(c->callee, 1), c->this_val, c->argc, c->argv);
    if (!is || s->kind == SL_NO_FETCH || !js_is_promise(p))
        return p;
    return js_promise_then(
        cx, p, scriptlet_fn(cx, s, S(""), answer_there, 1, 0, JS_UNDEFINED, JS_UNDEFINED),
        JS_UNDEFINED);
}

/**
 * XMLHttpRequest.open that marks the requests a rule is about.
 * @param c (JSCall*) capture 2: the symbol
 * @return (JSValue)
 */
static JSValue open_fn(JSCall* c) {
    JSContext* cx      = c->cx;
    Scriptlet* s       = scriptlet_of(c->callee);
    const JSValue mark = js_closure_get(c->callee, 2);
    if (s && js_is_object(c->this_val)) {
        JSValue note = JS_UNDEFINED;
        if (c->argc > 1 && meant(cx, s, c->argv[1], c->argv[0])) {
            note = js_object(cx);
            js_set(cx, note, S("url"), js_to_string(cx, c->argv[1]));
        }
        js_define_v(cx, c->this_val, mark, note, JS_WC);
        scriptlet_quiet(cx);
    }
    return js_call(cx, js_closure_get(c->callee, 1), c->this_val, c->argc, c->argv);
}

/**
 * Tell the listeners of a request that it is over.
 * @param c (JSCall*) capture 1: the request
 * @return (JSValue)
 */
static JSValue over_fn(JSCall* c) {
    static const Str types[] = {S("readystatechange"), S("load"), S("loadend")};
    JSContext* cx            = c->cx;
    const JSValue x          = js_closure_get(c->callee, 1);
    for (size_t i = 0; i < ARRAY_LEN(types); i++) {
        const JSValue type  = js_string(cx, types[i]);
        const JSValue event = js_construct(cx, js_get(cx, js_global(cx), S("Event")), 1, &type);
        if (!js_is_exception(event))
            js_call(cx, js_get(cx, x, S("dispatchEvent")), x, 1, &event);
        scriptlet_quiet(cx);
    }
    return JS_UNDEFINED;
}

/**
 * XMLHttpRequest.send that sends nothing for the requests a rule is about, and says they went well.
 * @param c (JSCall*) capture 2: the symbol
 * @return (JSValue)
 */
static JSValue send_fn(JSCall* c) {
    JSContext* cx   = c->cx;
    Scriptlet* s    = scriptlet_of(c->callee);
    const JSValue x = c->this_val;
    const JSValue note =
        s && js_is_object(x) ? js_get_v(cx, x, js_closure_get(c->callee, 2)) : JS_UNDEFINED;
    if (!js_is_object(note))
        return js_call(cx, js_closure_get(c->callee, 1), x, c->argc, c->argv);
    const JSValue body = made_body(cx, s);
    Arena a            = {0};
    const Str type     = js_to_str(cx, js_get(cx, x, S("responseType")), &a);
    const JSValue json =
        str_eq(type, S("json"))
            ? js_call(cx, js_get(cx, js_get(cx, js_global(cx), S("JSON")), S("parse")),
                      JS_UNDEFINED, 1, &body)
            : JS_UNDEFINED;
    arena_free(&a);
    scriptlet_quiet(cx);

    const struct {
        Str name;
        JSValue v;
    } shown[] = {{S("readyState"), js_int(4)},
                 {S("status"), js_int(200)},
                 {S("statusText"), js_string(cx, S("OK"))},
                 {S("responseURL"), js_get(cx, note, S("url"))},
                 {S("responseText"), body},
                 {S("response"), js_is_object(json) ? json : body}};

    for (size_t i = 0; i < ARRAY_LEN(shown); i++)
        js_define(cx, x, shown[i].name, shown[i].v, JS_CONFIGURABLE);
    js_promise_then(cx, js_promise_resolve(cx, JS_UNDEFINED),
                    scriptlet_fn(cx, s, S(""), over_fn, 0, 0, x, JS_UNDEFINED), JS_UNDEFINED);
    scriptlet_quiet(cx);
    return JS_UNDEFINED;
}

/**
 * Getter of response and responseText that shows what a rule makes of the answer.
 * @param c (JSCall*) capture 1: the old getter, 2: the symbol
 * @return (JSValue)
 */
static JSValue response_get(JSCall* c) {
    JSContext* cx     = c->cx;
    const JSValue old = js_call(cx, js_closure_get(c->callee, 1), c->this_val, 0, NULL);
    Scriptlet* s      = scriptlet_of(c->callee);
    if (!s || js_is_exception(old) || !js_is_object(c->this_val))
        return old;
    const JSValue note  = js_get_v(cx, c->this_val, js_closure_get(c->callee, 2));
    const JSValue state = js_get(cx, c->this_val, S("readyState"));
    scriptlet_quiet(cx);
    if (!js_is_object(note) || !js_is_number(state) || js_as_number(state) != 4)
        return old;
    const Str was = c->magic ? S("text") : S("whole"), is = c->magic ? S("text2") : S("whole2");
    if (js_strict_equals(js_get(cx, note, was), old))
        return js_get(cx, note, is);
    JSValue made = JS_UNDEFINED;
    if (js_is_string(old))
        made = text_changed(cx, s, old);
    else if (js_is_object(old) && s->kind == SL_PRUNE_XHR)
        prune(cx, s, old);
    else if (js_is_object(old)) {
        const JSValue text = js_json_stringify(cx, old);
        const JSValue next = js_is_string(text) ? text_changed(cx, s, text) : JS_UNDEFINED;
        Arena a            = {0};
        if (js_is_string(next))
            made = js_json_parse(cx, js_to_str(cx, next, &a));
        arena_free(&a);
    }
    scriptlet_quiet(cx);
    if (js_is_undefined(made) || js_is_exception(made))
        made = old;
    js_set(cx, note, was, old);
    js_set(cx, note, is, made);
    return made;
}

/**
 * Stand in for the parts of XMLHttpRequest that a scriptlet needs.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @return (void)
 */
static void requests_wrap(JSContext* cx, const Scriptlet* s) {
    const JSValue ctor = js_get(cx, js_global(cx), S("XMLHttpRequest"));
    const JSValue x    = js_is_object(ctor) ? js_get(cx, ctor, S("prototype")) : JS_UNDEFINED;
    const JSValue mark = js_symbol(cx, S(""));
    if (!scriptlet_wrap(cx, s, x, S("open"), open_fn, mark))
        return;
    if (s->kind == SL_NO_XHR) {
        scriptlet_wrap(cx, s, x, S("send"), send_fn, mark);
        return;
    }
    static const Str shown[] = {S("response"), S("responseText")};
    for (int i = 0; i < (int)ARRAY_LEN(shown); i++) {
        const JSValue old = scriptlet_getter(cx, x, shown[i], false);
        if (js_is_function(old))
            js_define_accessor(cx, x, shown[i],
                               scriptlet_fn(cx, s, shown[i], response_get, 0, i, old, mark),
                               JS_UNDEFINED, JS_ENUMERABLE | JS_CONFIGURABLE);
    }
}

/**
 * Begin a scriptlet of this file.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @return (void)
 */
void fetching_begin(JSContext* cx, Scriptlet* s) {
    const JSValue global = js_global(cx);
    which_read(s);
    if (s->kind == SL_PRUNE) {
        const JSValue answer = js_get(cx, global, S("Response"));
        scriptlet_wrap(cx, s, js_get(cx, global, S("JSON")), S("parse"), parse_fn, JS_UNDEFINED);
        if (js_is_object(answer))
            scriptlet_wrap(cx, s, js_get(cx, answer, S("prototype")), S("json"), json_fn,
                           JS_UNDEFINED);
        return;
    }
    if ((s->kind == SL_NO_FETCH || s->kind == SL_NO_XHR) && needle_empty(&s->one) &&
        needle_empty(&s->two))
        return;
    if (s->kind == SL_PRUNE_XHR || s->kind == SL_REPLACE_XHR || s->kind == SL_NO_XHR)
        requests_wrap(cx, s);
    else
        scriptlet_wrap(cx, s, global, S("fetch"), fetch_fn, JS_UNDEFINED);
}
