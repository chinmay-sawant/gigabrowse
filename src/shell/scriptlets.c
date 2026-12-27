#include "scriptlets.h"
#include "web.h"
#include <math.h>

static const struct {
    const char* name;
    ScriptletKind kind;
} names[] = {
    {"set-constant", SL_SET},
    {"set", SL_SET},
    {"abort-on-property-read", SL_ABORT_READ},
    {"aopr", SL_ABORT_READ},
    {"abort-on-property-write", SL_ABORT_WRITE},
    {"aopw", SL_ABORT_WRITE},
    {"abort-current-script", SL_ABORT_SCRIPT},
    {"abort-current-inline-script", SL_ABORT_SCRIPT},
    {"acs", SL_ABORT_SCRIPT},
    {"acis", SL_ABORT_SCRIPT},
    {"prevent-addEventListener", SL_NO_LISTENER},
    {"addEventListener-defuser", SL_NO_LISTENER},
    {"aeld", SL_NO_LISTENER},
    {"prevent-setTimeout", SL_NO_TIMEOUT},
    {"no-setTimeout-if", SL_NO_TIMEOUT},
    {"setTimeout-defuser", SL_NO_TIMEOUT},
    {"nostif", SL_NO_TIMEOUT},
    {"prevent-setInterval", SL_NO_INTERVAL},
    {"no-setInterval-if", SL_NO_INTERVAL},
    {"setInterval-defuser", SL_NO_INTERVAL},
    {"nosiif", SL_NO_INTERVAL},
    {"prevent-requestAnimationFrame", SL_NO_FRAME},
    {"no-requestAnimationFrame-if", SL_NO_FRAME},
    {"norafif", SL_NO_FRAME},
    {"adjust-setTimeout", SL_FAST_TIMEOUT},
    {"nano-setTimeout-booster", SL_FAST_TIMEOUT},
    {"nano-stb", SL_FAST_TIMEOUT},
    {"adjust-setInterval", SL_FAST_INTERVAL},
    {"nano-setInterval-booster", SL_FAST_INTERVAL},
    {"nano-sib", SL_FAST_INTERVAL},
    {"prevent-window-open", SL_NO_OPEN},
    {"window.open-defuser", SL_NO_OPEN},
    {"no-window-open-if", SL_NO_OPEN},
    {"nowoif", SL_NO_OPEN},
    {"noeval", SL_NO_EVAL},
    {"silent-noeval", SL_NO_EVAL},
    {"noeval-if", SL_NO_EVAL},
    {"prevent-eval-if", SL_NO_EVAL},
    {"alert-buster", SL_NO_ALERT},
    {"json-prune", SL_PRUNE},
    {"json-prune-fetch-response", SL_PRUNE_FETCH},
    {"json-prune-xhr-response", SL_PRUNE_XHR},
    {"trusted-replace-fetch-response", SL_REPLACE_FETCH},
    {"trusted-rpfr", SL_REPLACE_FETCH},
    {"trusted-replace-xhr-response", SL_REPLACE_XHR},
    {"prevent-fetch", SL_NO_FETCH},
    {"no-fetch-if", SL_NO_FETCH},
    {"prevent-xhr", SL_NO_XHR},
    {"no-xhr-if", SL_NO_XHR},
    {"set-cookie", SL_COOKIE},
    {"set-cookie-reload", SL_COOKIE_RELOAD},
    {"set-local-storage-item", SL_LOCAL_ITEM},
    {"set-session-storage-item", SL_SESSION_ITEM},
    {"remove-cookie", SL_REMOVE_COOKIE},
    {"cookie-remover", SL_REMOVE_COOKIE},
    {"remove-attr", SL_REMOVE_ATTR},
    {"ra", SL_REMOVE_ATTR},
    {"remove-class", SL_REMOVE_CLASS},
    {"rc", SL_REMOVE_CLASS},
    {"set-attr", SL_SET_ATTR},
    {"href-sanitizer", SL_CLEAN_LINK},
    {"remove-node-text", SL_REMOVE_TEXT},
    {"rmnt", SL_REMOVE_TEXT},
    {"trusted-click-element", SL_CLICK},
};

static struct {
    VEC(Scriptlet*) all;
    VEC(Scriptlet*) over;
    u32 last;
} g_work;

/**
 * Take the next argument off a call.
 * @param s (Str*) goes on behind it
 * @param b (Buf*) gets it without quotes and escapes
 * @return (void)
 */
static void next_arg(Str* s, Buf* b) {
    b->n             = 0;
    *s               = str_trim(*s);
    const char quote = s->n && strchr("'\"`", s->p[0]) && s->p[0] ? s->p[0] : 0;
    size_t i         = 0;
    if (quote) {
        size_t end = 1;
        while (end < s->n && (s->p[end] != quote || s->p[end - 1] == '\\'))
            end++;
        size_t k = end + 1;
        while (k < s->n && s->p[k] == ' ')
            k++;
        if (end < s->n && (k >= s->n || s->p[k] == ',')) {
            for (i = 1; i < end; i++)
                if (s->p[i] != '\\' || i + 1 >= end || s->p[i + 1] != quote)
                    buf_putc(b, s->p[i]);
            *s = str_sub(*s, k + 1, s->n);
            return;
        }
    }
    for (; i < s->n && s->p[i] != ','; i++) {
        if (s->p[i] == '\\' && i + 1 < s->n && s->p[i + 1] == ',')
            i++;
        buf_putc(b, s->p[i]);
    }
    *s = str_sub(*s, i + 1, s->n);
    while (b->n && b->p[b->n - 1] == ' ')
        b->n--;
}

/**
 * Find a scriptlet by its name.
 * @param name (Str)
 * @param trusted (bool*) it was called by its trusted name
 * @return (ScriptletKind)
 */
static ScriptletKind kind_of(Str name, bool* trusted) {
    static const Str prefix = S("trusted-"), js = S(".js");
    if (str_ends(name, js))
        name.n -= js.n;
    *trusted = str_starts(name, prefix);
    for (int bare = 0; bare < 1 + *trusted; bare++) {
        Str n = bare ? str_sub(name, prefix.n, name.n) : name;
        for (size_t i = 0; i < ARRAY_LEN(names); i++)
            if (str_eq(n, str_c(names[i].name)))
                return names[i].kind;
    }
    return SL_NONE;
}

/**
 * Tell whether a call names a scriptlet that we have and that the list may use.
 * @param call (Str)
 * @param trusted (bool)
 * @return (bool)
 */
bool scriptlet_known(Str call, bool trusted) {
    Buf b = {0};
    bool is;
    next_arg(&call, &b);
    const ScriptletKind k = kind_of(buf_str(&b), &is);
    buf_free(&b);
    return k != SL_NONE && (trusted || !is);
}

/**
 * Tell whether a call leaves cookie notices alone or answers them with a plain no. What presses a
 * button or stores anything else could be a yes.
 * @param call (Str)
 * @return (bool)
 */
bool scriptlet_refuses(Str call) {
    static const char* const no[] = {"false",    "0",         "no",        "n",        "off",
                                     "deny",     "denied",    "decline",   "declined", "reject",
                                     "refuse",   "refused",   "rejected",  "disagree", "disallow",
                                     "disabled", "necessary", "essential", "none",     "$remove$"};
    Buf b                         = {0};
    bool is;
    next_arg(&call, &b);
    const ScriptletKind k = kind_of(buf_str(&b), &is);
    bool fine = k != SL_CLICK && k != SL_COOKIE && k != SL_COOKIE_RELOAD && k != SL_LOCAL_ITEM &&
                k != SL_SESSION_ITEM;
    if (!fine && k != SL_CLICK) {
        next_arg(&call, &b);
        next_arg(&call, &b);
        for (size_t i = 0; i < ARRAY_LEN(no) && !fine; i++)
            fine = str_ieq(buf_str(&b), str_c(no[i]));
    }
    buf_free(&b);
    return fine;
}

/**
 * Make a scriptlet of a call.
 * @param call (Str)
 * @param doc (u32) document it is for
 * @return (Scriptlet*) or NULL
 */
static Scriptlet* scriptlet_make(Str call, u32 doc) {
    Scriptlet* s = xcalloc(1, sizeof *s);
    Buf b        = {0};
    next_arg(&call, &b);
    s->kind = kind_of(buf_str(&b), &s->trusted);
    while (call.n && s->nargs < ARGS_MAX) {
        next_arg(&call, &b);
        s->args[s->nargs++] = arena_str(&s->a, buf_str(&b));
    }
    buf_free(&b);
    s->doc = doc;
    s->id  = ++g_work.last;
    if (s->kind == SL_NONE) {
        arena_free(&s->a);
        free(s);
        return NULL;
    }
    return s;
}

/**
 * Free a scriptlet.
 * @param s (Scriptlet*)
 * @return (void)
 */
static void scriptlet_free(Scriptlet* s) {
    needle_free(&s->one);
    needle_free(&s->two);
    arena_free(&s->a);
    free(s);
}

/**
 * Find the scriptlet that a function was made for. Functions outlive documents.
 * @param callee (JSValue)
 * @return (Scriptlet*) NULL when its document is gone
 */
Scriptlet* scriptlet_of(JSValue callee) {
    const u32 id = (u32)js_as_number(js_closure_get(callee, 0));
    size_t lo = 0, hi = g_work.all.n;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g_work.all.p[mid]->id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < g_work.all.n && g_work.all.p[lo]->id == id ? g_work.all.p[lo] : NULL;
}

/**
 * Make a function that belongs to a scriptlet.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @param name (Str)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param a (JSValue) capture 1
 * @param b (JSValue) capture 2
 * @return (JSValue)
 */
JSValue scriptlet_fn(JSContext* cx, const Scriptlet* s, Str name, JSNative fn, int length,
                     int magic, JSValue a, JSValue b) {
    const JSValue caps[] = {js_number(s->id), a, b};
    return js_closure(cx, name, fn, length, magic, caps, 3);
}

/**
 * Put a function in the place of a method.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @param owner (JSValue)
 * @param name (Str)
 * @param fn (JSNative)
 * @param more (JSValue)
 * @return (bool) false when there is no such method
 */
bool scriptlet_wrap(JSContext* cx, const Scriptlet* s, JSValue owner, Str name, JSNative fn,
                    JSValue more) {
    f64 length = 0;
    if (!js_is_object(owner))
        return false;
    const JSValue old = js_get(cx, owner, name);
    if (js_is_exception(old) || !js_is_function(old)) {
        scriptlet_quiet(cx);
        return false;
    }
    js_to_number(cx, js_get(cx, old, S("length")), &length);
    js_put(cx, owner, name, scriptlet_fn(cx, s, name, fn, (int)length, 0, old, more));
    scriptlet_quiet(cx);
    return true;
}

/**
 * Return a getter or a setter that an object has itself.
 * @param cx (JSContext*)
 * @param owner (JSValue)
 * @param name (Str)
 * @param setter (bool)
 * @return (JSValue) undefined when there is none
 */
JSValue scriptlet_getter(JSContext* cx, JSValue owner, Str name, bool setter) {
    const JSValue object = js_get(cx, js_global(cx), S("Object"));
    const JSValue fn     = js_get(cx, object, S("getOwnPropertyDescriptor"));
    const JSValue args[] = {owner, js_string(cx, name)};
    const JSValue d      = js_is_function(fn) ? js_call(cx, fn, object, 2, args) : JS_UNDEFINED;
    const JSValue got =
        js_is_object(d) ? js_get(cx, d, setter ? S("set") : S("get")) : JS_UNDEFINED;
    scriptlet_quiet(cx);
    return js_is_function(got) ? got : JS_UNDEFINED;
}

/**
 * Do nothing.
 * @param c (JSCall*)
 * @return (JSValue) undefined
 */
static JSValue noop(JSCall* c) {
    UNUSED(c);
    return JS_UNDEFINED;
}

/**
 * Make a function that does nothing.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue scriptlet_noop(JSContext* cx) { return js_function(cx, S(""), noop, 0, 0, NULL); }

/**
 * Forget what was thrown: a scriptlet that fails must not be an error of the page.
 * @param cx (JSContext*)
 * @return (void)
 */
void scriptlet_quiet(JSContext* cx) {
    if (js_has_exception(cx))
        js_take_exception(cx);
}

typedef struct Batch {
    const Str* calls;
    size_t n;
} Batch;

/**
 * In the realm of a page: begin the scriptlets of its document.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) Batch
 * @return (void)
 */
static void begin_all(Page* p, JSContext* cx, void* ud) {
    const Batch* b = ud;
    for (size_t i = 0; i < b->n; i++) {
        Scriptlet* s = scriptlet_make(b->calls[i], page_document_id(p));
        if (!s)
            continue;
        vec_push(&g_work.all, s);
        if (s->kind < SL_PRUNE)
            trap_begin(cx, s);
        else if (s->kind < SL_COOKIE)
            fetching_begin(cx, s);
        else
            task_begin(p, cx, s);
        scriptlet_quiet(cx);
    }
}

/**
 * Begin the scriptlets of a document, before its scripts run.
 * @param p (Page*)
 * @param calls (const Str*)
 * @param n (size_t)
 * @return (void)
 */
void scriptlets_begin(Page* p, const Str* calls, size_t n) {
    if (n)
        page_call(p, begin_all, &(Batch){calls, n});
}

/**
 * Let the scriptlets that work on the document of a page have another look.
 * @param p (Page*)
 * @return (f64) when to call again, in now_ms() time
 */
f64 scriptlets_again(Page* p) {
    const u32 doc = page_document_id(p);
    f64 next      = INFINITY;
    for (size_t i = 0; i < g_work.all.n; i++) {
        Scriptlet* s = g_work.all.p[i];
        if (s->doc == doc && s->kind >= SL_REMOVE_COOKIE && !s->done)
            next = MIN(next, task_again(p, s));
    }
    return next;
}

/**
 * Tell whether a rule takes the text out of a script, so that it does not run.
 * @param doc (u32)
 * @param text (Str)
 * @return (bool)
 */
bool scriptlets_refuse(u32 doc, Str text) {
    for (size_t i = 0; i < g_work.all.n; i++) {
        Scriptlet* s = g_work.all.p[i];
        if (s->doc == doc && s->kind == SL_REMOVE_TEXT && needle_in(&s->one, S("script")) &&
            needle_in(&s->two, text))
            return true;
    }
    return false;
}

/**
 * A document is gone, and with it its scriptlets. What still calls their functions gets the old
 * ones.
 * @param doc (u32)
 * @return (void)
 */
void scriptlets_left(u32 doc) {
    size_t n = 0;
    for (size_t i = 0; i < g_work.all.n; i++)
        if (g_work.all.p[i]->doc == doc)
            vec_push(&g_work.over, g_work.all.p[i]);
        else
            g_work.all.p[n++] = g_work.all.p[i];
    g_work.all.n = n;
}

/**
 * Free the scriptlets of documents that are gone.
 * @return (void)
 */
void scriptlets_trim(void) {
    for (size_t i = 0; i < g_work.over.n; i++)
        scriptlet_free(g_work.over.p[i]);
    vec_free(&g_work.over);
    if (!g_work.all.n)
        vec_free(&g_work.all);
}
