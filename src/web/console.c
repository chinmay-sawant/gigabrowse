#include "event.h"
#include "jsdebug.h"

enum { LV_LOG, LV_INFO, LV_WARN, LV_ERROR, LV_DEBUG };

const WebWatch* web_watch;

/**
 * Tell developer tools, if there are any, that a page has changed what its site keeps.
 * @param w (Web*)
 * @return (void)
 */
void web_kept(Web* w) {
    if (web_watch && w->page)
        web_watch->kept(web_watch->ud, w->page);
}

static _Thread_local const char* g_kind;

typedef struct WebConsole {
    JSValue describe;
    Map counts, timers;
    int indent;
} WebConsole;

/**
 * Return the console state of a realm, made on first use.
 * @param w (Web*)
 * @return (WebConsole*)
 */
static WebConsole* con(Web* w) {
    if (!w->console) {
        w->console           = xcalloc(1, sizeof *w->console);
        w->console->describe = js_get(w->cx, js_get(w->cx, js_global(w->cx), S("Object")),
                                      S("getOwnPropertyDescriptor"));
    }
    return w->console;
}

/**
 * Mark what the console state of a realm holds.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_console_trace(JSTracer* t, Web* w) {
    if (w->console)
        js_trace(t, w->console->describe);
}

/**
 * Free a map together with its malloc'd values.
 * @param m (Map*)
 * @return (void)
 */
static void free_vals(Map* m) {
    for (size_t i = 0; i < m->cap; i++)
        if (m->ents[i].used)
            free(m->ents[i].val);
    map_free(m);
}

/**
 * Free the console state of a realm.
 * @param w (Web*)
 * @return (void)
 */
void web_console_free(Web* w) {
    if (!w->console)
        return;
    free_vals(&w->console->counts);
    free_vals(&w->console->timers);
    free(w->console);
    w->console = NULL;
}

typedef struct Ins {
    Web* w;
    JSContext* cx;
    Buf* out;
    JSValue stack[8];
    int depth;
    u32 budget;
} Ins;

/**
 * Append s in the first of the quotes ' " ` that it does not contain.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_quoted(Buf* b, Str s) {
    char q = str_find_ch(s, '\'') < 0 ? '\'' : str_find_ch(s, '"') < 0 ? '"' : '`';
    buf_putc(b, q);
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] == '\n')
            buf_puts(b, S("\\n"));
        else
            buf_putc(b, s.p[i]);
    buf_putc(b, q);
}

/**
 * Append ToString of a primitive; symbols as Symbol(description).
 * @param s (Ins*)
 * @param v (JSValue)
 * @return (void)
 */
static void put_js(Ins* s, JSValue v) {
    Arena a = {0};
    if (js_is_symbol(v)) {
        JSValue d = js_get(s->cx, v, S("description"));
        buf_printf(s->out, "Symbol(" STR_FMT ")",
                   STR_ARG(js_is_string(d) ? js_str_atomic(s->cx, d) : S("")));
    } else
        buf_puts(s->out, js_to_str(s->cx, v, &a));
    arena_free(&a);
}

/**
 * Drop a pending exception: v, or undefined when it is JS_EXCEPTION.
 * @param s (Ins*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue quiet(Ins* s, JSValue v) {
    if (js_is_exception(v)) {
        js_take_exception(s->cx);
        return JS_UNDEFINED;
    }
    return v;
}

/**
 * Read an own property without running getters; *acc names the accessor kind, else NULL.
 * @param s (Ins*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue*)
 * @param acc (const char**)
 * @return (bool)
 */
static bool own_data(Ins* s, JSValue o, JSValue key, JSValue* v, const char** acc) {
    JSValue a[2] = {o, key}, d = quiet(s, js_call(s->cx, con(s->w)->describe, JS_UNDEFINED, 2, a));
    if (!js_is_object(d))
        return false;
    *acc = NULL;
    if (js_has_own(s->cx, d, S("value")) > 0)
        *v = js_get(s->cx, d, S("value"));
    else {
        bool g   = js_is_function(js_get(s->cx, d, S("get"))),
             set = js_is_function(js_get(s->cx, d, S("set")));
        *acc     = g && set ? "[Getter/Setter]" : g ? "[Getter]" : "[Setter]";
    }
    return true;
}

/**
 * Append the name of the constructor of o; false when it has none.
 * @param s (Ins*)
 * @param o (JSValue)
 * @param b (Buf*)
 * @return (bool)
 */
static bool ctor_name(Ins* s, JSValue o, Buf* b) {
    for (JSValue p = quiet(s, js_get_proto(s->cx, o)); js_is_object(p);
         p         = quiet(s, js_get_proto(s->cx, p))) {
        JSValue c, n;
        const char* acc;
        if (!own_data(s, p, js_string(s->cx, S("constructor")), &c, &acc) || acc ||
            !js_is_function(c))
            continue;
        if (!own_data(s, c, js_string(s->cx, S("name")), &n, &acc) || acc || !js_is_string(n))
            return false;
        buf_puts(b, js_str_atomic(s->cx, n));
        return b->n > 0;
    }
    return false;
}

/**
 * Append a one-line description of a DOM node.
 * @param b (Buf*)
 * @param n (Node*)
 * @return (void)
 */
static void put_node(Buf* b, Node* n) {
    if (is_el(n)) {
        Element* e = (Element*)n;
        buf_putc(b, '<');
        buf_puts(b, atom_str(e->tag));
        for (size_t i = 0; i < e->attrs.n && i < 8; i++)
            buf_printf(b, " " STR_FMT "=\"" STR_FMT "\"", STR_ARG(atom_str(e->attrs.p[i].name)),
                       STR_ARG(str_sub(e->attrs.p[i].value, 0, 200)));
        buf_putc(b, '>');
        if (n->first)
            buf_printf(b, "...</" STR_FMT ">", STR_ARG(atom_str(e->tag)));
    } else if (n->type == NODE_TEXT)
        put_quoted(b, str_sub(buf_str(&((Text*)n)->data), 0, 1000));
    else if (n->type == NODE_COMMENT)
        buf_printf(b, "<!--" STR_FMT "-->", STR_ARG(str_sub(buf_str(&((Text*)n)->data), 0, 1000)));
    else if (n->type == NODE_DOCUMENT)
        buf_puts(b, S("#document"));
    else if (n->type == NODE_FRAGMENT)
        buf_puts(b, n->is_shadow_root ? S("#shadow-root") : S("#document-fragment"));
    else if (n->type == NODE_DOCTYPE)
        buf_printf(b, "<!DOCTYPE " STR_FMT ">", STR_ARG(((Doctype*)n)->name));
    else
        buf_puts(b, S("#node"));
}

static void inspect(Ins* s, JSValue v, bool top);

typedef struct Pairs {
    Ins* s;
    u32 n;
    bool map;
} Pairs;

/**
 * Iteration callback: append one Map or Set entry; false stops after 100 or out of budget.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool put_item(JSContext* cx, JSValue item, void* ud) {
    Pairs* p = ud;
    if (p->n)
        buf_puts(p->s->out, S(", "));
    if (p->n++ >= 100 || p->s->out->n > p->s->budget) {
        buf_puts(p->s->out, S("..."));
        return false;
    }
    if (p->map) {
        inspect(p->s, js_get_index(cx, item, 0), false);
        buf_puts(p->s->out, S(" => "));
        item = js_get_index(cx, item, 1);
    }
    inspect(p->s, item, false);
    return true;
}

/**
 * Append the String() of an object or, for a date, its ISO form; exceptions are dropped.
 * @param s (Ins*)
 * @param v (JSValue)
 * @param date (bool)
 * @return (void)
 */
static void put_object_string(Ins* s, JSValue v, bool date) {
    Arena a = {0};
    Str t   = js_to_str(s->cx, date ? quiet(s, js_json_stringify(s->cx, v)) : v, &a);
    if (date && str_eq(t, S("null")))
        buf_puts(s->out, S("Invalid Date"));
    else if (t.p)
        buf_puts(s->out, date && t.n > 1 ? str_sub(t, 1, t.n - 1) : t);
    else
        js_take_exception(s->cx);
    arena_free(&a);
}

/**
 * Append an error as its stack, or as its string when it has none. An Error is not asked, as its
 * getters could write to the console again.
 * @param s (Ins*)
 * @param v (JSValue)
 * @return (void)
 */
static void put_error(Ins* s, JSValue v) {
    if (js_is_error(v)) {
        js_debug_text(s->cx, v, s->out);
        return;
    }
    JSValue st = quiet(s, js_get(s->cx, v, S("stack")));
    if (js_is_string(st) && js_str_atomic(s->cx, st).n)
        buf_puts(s->out, js_str_atomic(s->cx, st));
    else
        put_object_string(s, v, false);
}

/**
 * Append "[Function: name]".
 * @param s (Ins*)
 * @param v (JSValue)
 * @return (void)
 */
static void put_function(Ins* s, JSValue v) {
    JSValue name;
    const char* acc;
    buf_puts(s->out, S("[Function"));
    if (own_data(s, v, js_string(s->cx, S("name")), &name, &acc) && !acc && js_is_string(name) &&
        js_str_atomic(s->cx, name).n) {
        buf_puts(s->out, S(": "));
        buf_puts(s->out, js_str_atomic(s->cx, name));
    }
    buf_putc(s->out, ']');
}

/**
 * Append the values console shows without looking inside; false for any other object.
 * @param s (Ins*)
 * @param v (JSValue)
 * @param top (bool)
 * @return (bool)
 */
static bool put_simple(Ins* s, JSValue v, bool top) {
    Buf* b  = s->out;
    Node* n = js_is_object(v) ? web_unwrap_node(v) : NULL;
    if (js_is_string(v)) {
        Str t = js_str_atomic(s->cx, v);
        if (top)
            buf_puts(b, t);
        else
            put_quoted(b, str_sub(t, 0, 10000));
    } else if (js_is_bigint(v)) {
        put_js(s, v);
        buf_putc(b, 'n');
    } else if (js_is_number(v) && js_as_number(v) == 0 && signbit(js_as_number(v)))
        buf_puts(b, S("-0"));
    else if (!js_is_object(v))
        put_js(s, v);
    else if (n && n->type != NODE_ATTR)
        put_node(b, n);
    else
        return false;
    return true;
}

/**
 * Append an own property, or fallback when there is none; accessors show their kind.
 * @param s (Ins*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param fallback (Str)
 * @return (void)
 */
static void put_property(Ins* s, JSValue o, JSValue key, Str fallback) {
    JSValue x;
    const char* acc;
    if (!own_data(s, o, key, &x, &acc))
        buf_puts(s->out, fallback);
    else if (acc)
        buf_puts(s->out, str_c(acc));
    else
        inspect(s, x, false);
}

/**
 * Append the elements of an array, at most 100.
 * @param s (Ins*)
 * @param v (JSValue)
 * @param len (i64)
 * @return (void)
 */
static void put_elements(Ins* s, JSValue v, i64 len) {
    for (i64 i = 0; i < len; i++) {
        if (i)
            buf_puts(s->out, S(", "));
        if (i >= 100 || s->out->n > s->budget) {
            buf_printf(s->out, "... %lld more items", (long long)(len - i));
            break;
        }
        put_property(s, v, js_number((f64)i), S("<empty>"));
    }
}

/**
 * Append a property name, in quotes unless it is a plain identifier.
 * @param b (Buf*)
 * @param name (Str)
 * @return (void)
 */
static void put_key(Buf* b, Str name) {
    bool plain = name.n > 0;
    for (size_t c = 0; c < name.n; c++)
        plain &= ch_alpha(name.p[c]) || name.p[c] == '_' || name.p[c] == '$' ||
                 (c && ch_digit(name.p[c]));
    if (plain)
        buf_puts(b, name);
    else
        put_quoted(b, name);
}

/**
 * Append the own properties of v, without the indices of arrays, after shown items of it.
 * @param s (Ins*)
 * @param v (JSValue)
 * @param arr (bool)
 * @param shown (u32)
 * @param any (bool)
 * @return (void)
 */
static void put_properties(Ins* s, JSValue v, bool arr, u32 shown, bool any) {
    JSContext* cx = s->cx;
    JSValue keys  = quiet(s, js_own_keys(cx, v));
    i64 nk        = js_is_object(keys) ? js_length(cx, keys) : 0;
    for (i64 i = 0; i < nk; i++) {
        JSValue k = js_get_index(cx, keys, (u32)i);
        if (!js_is_string(k))
            continue;
        Str ks = js_str_atomic(cx, k);
        if (arr && ks.n && ch_digit(ks.p[0])) {
            if (nk > 100000)
                break;
            continue;
        }
        if (shown++ || any)
            buf_puts(s->out, S(", "));
        if (shown > 100 || s->out->n > s->budget) {
            buf_puts(s->out, S("..."));
            break;
        }
        put_key(s->out, ks);
        buf_puts(s->out, S(": "));
        put_property(s, v, k, S("undefined"));
    }
}

/**
 * Append what stands before the properties of an object: class, size and "{".
 * @param s (Ins*)
 * @param v (JSValue)
 * @param name (Str)
 * @param collection (bool)
 * @return (void)
 */
static void put_prefix(Ins* s, JSValue v, Str name, bool collection) {
    if (!name.p)
        buf_puts(s->out, S("[Object: null prototype] "));
    else if (!str_eq(name, S("Object"))) {
        buf_puts(s->out, name);
        if (!collection)
            buf_putc(s->out, ' ');
    }
    if (collection) {
        JSValue size = quiet(s, js_get(s->cx, v, S("size")));
        if (js_is_number(size))
            buf_printf(s->out, "(%d) ", (int)js_as_number(size));
    }
    buf_putc(s->out, '{');
}

/**
 * Append v in the style of a developer console; top shows a string without quotes.
 * @param s (Ins*)
 * @param v (JSValue)
 * @param top (bool)
 * @return (void)
 */
static void inspect(Ins* s, JSValue v, bool top) {
    JSContext* cx = s->cx;
    if (put_simple(s, v, top))
        return;
    for (int i = 0; i < s->depth; i++)
        if (s->stack[i] == v) {
            buf_puts(s->out, S("[Circular]"));
            return;
        }
    if (js_is_error(v) || web_unwrap(v, WI_DOMException)) {
        put_error(s, v);
        return;
    }
    if (js_is_function(v)) {
        put_function(s, v);
        return;
    }
    if (js_is_regexp(v) || js_is_date(v)) {
        put_object_string(s, v, js_is_date(v));
        return;
    }
    Buf name_buf = {0};
    Str name     = ctor_name(s, v, &name_buf) ? buf_str(&name_buf) : (Str){0};
    if (s->depth >= 3 || s->out->n > s->budget)
        buf_printf(s->out, "[" STR_FMT "]", STR_ARG(name.p ? name : S("Object")));
    else {
        bool arr = js_is_array(cx, v), map = js_is_map(v), collection = map || js_is_set(v);
        s->stack[s->depth++] = v;
        i64 len              = arr ? js_length(cx, v) : 0;
        Pairs p              = {s, 0, map};
        if (arr) {
            buf_putc(s->out, '[');
            put_elements(s, v, len);
        } else
            put_prefix(s, v, name, collection);
        if (collection && !js_iterate(cx, v, put_item, &p))
            js_take_exception(cx);
        put_properties(s, v, arr, p.n, len > 0);
        buf_putc(s->out, arr ? ']' : '}');
        s->depth--;
    }
    buf_free(&name_buf);
}

/**
 * Append v as console.log shows it, at most about 100 KB, without running page code.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
void web_inspect(JSContext* cx, JSValue v, Buf* out) {
    Web* w = web_of(cx);
    if (!w || w->dead)
        return;
    Ins s = {.w = w, .cx = cx, .out = out, .budget = (u32)MIN(out->n + 100000, 4000000000u)};
    inspect(&s, v, true);
}

/**
 * Append an argument as the format specifier c asks; %c, for styles, prints nothing.
 * @param w (Web*)
 * @param c (char)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
static void put_formatted(Web* w, char c, JSValue v, Buf* out) {
    Ins s = {.w = w, .cx = w->cx, .out = out};
    if (c == 's' && js_is_string(v))
        buf_puts(out, js_str_atomic(w->cx, v));
    else if (c == 's' && !js_is_object(v))
        put_js(&s, v);
    else if (c == 'd' || c == 'i' || c == 'f') {
        f64 d;
        if (js_is_object(v) || js_is_symbol(v) || js_is_bigint(v) || !js_to_number(w->cx, v, &d))
            d = NAN;
        put_js(&s, js_number(c == 'f' ? d : trunc(d) + 0.0));
    } else if (c != 'c')
        web_inspect(w->cx, v, out);
}

/**
 * Append the arguments after from, applying the Formatter of the console standard.
 * @param w (WCall*)
 * @param from (int)
 * @param out (Buf*)
 * @return (void)
 */
static void format(WCall* w, int from, Buf* out) {
    int i = from;
    if (i < w->argc && js_is_string(w->a[i].v)) {
        Str f = web_arena_str(w, w->a[i++].v, false);
        for (size_t k = 0; k < f.n; k++) {
            char c    = k + 1 < f.n ? f.p[k + 1] : 0;
            bool spec = f.p[k] == '%' && c && strchr("sdifoOcj%", c) && (c == '%' || i < w->argc);
            if (spec)
                k++;
            if (!spec || c == '%')
                buf_putc(out, f.p[k]);
            else
                put_formatted(w->w, c, w->a[i++].v, out);
        }
        if (i < w->argc)
            buf_putc(out, ' ');
    }
    for (int first = i; i < w->argc; i++) {
        if (i > first)
            buf_putc(out, ' ');
        web_inspect(w->cx, w->a[i].v, out);
    }
}

/**
 * Send a line to the console of the page or worker, indented by the open groups.
 * @param w (Web*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void emit(Web* w, int level, Str text, Str file, int line) {
    if (!w->page && !w->worker)
        return;
    int in = w->console ? w->console->indent * 2 : 0;
    Buf b  = {0};
    for (size_t i = 0; in && i <= text.n;) {
        ptrdiff_t e = str_find_ch(str_sub(text, i, text.n), '\n');
        size_t end  = e < 0 ? text.n : i + (size_t)e;
        buf_printf(&b, "%*s" STR_FMT "%s", in, "", STR_ARG(str_sub(text, i, end)),
                   e < 0 ? "" : "\n");
        i = end + 1;
    }
    if (w->page)
        page_console(w->page, level, in ? buf_str(&b) : text, file, line);
    else
        web_worker_console(w, level, in ? buf_str(&b) : text, file, line);
    buf_free(&b);
}

/**
 * Print a line with its source position; level is one of LV_*.
 * @param w (Web*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
void web_console_out(Web* w, int level, Str text, Str file, int line) {
    emit(w, level, text, file, line);
}

/**
 * Print an error line with its source position.
 * @param w (Web*)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
void web_console_error(Web* w, Str text, Str file, int line) {
    emit(w, LV_ERROR, text, file, line);
}

/**
 * "    at f (url:line:col)" of the caller
 * @param w (WCall*)
 * @param line (int*)
 * @return (Str)
 */
static Str caller(WCall* w, int* line) {
    Str s        = js_capture_stack(w->cx, &w->ar, 0);
    *line        = 0;
    ptrdiff_t nl = str_find_ch(s, '\n');
    if (nl == 0) {
        s  = str_sub(s, 1, s.n);
        nl = str_find_ch(s, '\n');
    }
    if (nl >= 0)
        s = str_sub(s, 0, (size_t)nl);
    s = str_trim(s);
    if (str_ends(s, S(")"))) {
        ptrdiff_t o = -1;
        for (size_t i = 0; i < s.n; i++)
            if (s.p[i] == '(')
                o = (ptrdiff_t)i;
        s = str_sub(s, (size_t)(o + 1), s.n - 1);
    } else if (str_starts(s, S("at ")))
        s = str_sub(s, 3, s.n);
    size_t c2 = s.n, c1;
    while (c2 && s.p[c2 - 1] != ':')
        c2--;
    c1 = c2 ? c2 - 1 : 0;
    while (c1 && s.p[c1 - 1] != ':')
        c1--;
    if (!c1 || !c2 || !ch_digit(s.p[c1]))
        return s;
    i64 n;
    if (web_parse_long(str_sub(s, c1, c2 - 1), &n))
        *line = (int)n;
    return str_sub(s, 0, c1 - 1);
}

/**
 * Tell developer tools about a call of the console.
 * @param w (WCall*)
 * @param kind (const char*)
 * @param from (int) the first argument that is shown
 * @param text (Str)
 * @return (void)
 */
static void tell_watch(WCall* w, const char* kind, int from, Str text) {
    if (!web_watch || !w->w->page)
        return;
    JSValue argv[32];
    int n = 0;
    for (int i = from; i < w->argc && n < 32; i++)
        argv[n++] = w->a[i].v;
    web_watch->console(web_watch->ud, w->w, kind, n, argv, text);
}

/**
 * Print text with the position of the calling script; returns undefined.
 * @param w (WCall*)
 * @param level (int)
 * @param text (Str)
 * @return (JSValue)
 */
static JSValue say(WCall* w, int level, Str text) {
    static const char* const kinds[] = {"log", "info", "warning", "error", "debug"};
    int line;
    Str f = caller(w, &line);
    tell_watch(w, g_kind ? g_kind : kinds[level], g_kind && *g_kind == 'a', text);
    emit(w->w, level, text, f, line);
    return JS_UNDEFINED;
}

/**
 * Format the arguments after from and print them, behind an optional "prefix: ".
 * @param w (WCall*)
 * @param level (int)
 * @param prefix (const char*)
 * @param from (int)
 * @return (JSValue)
 */
static JSValue print(WCall* w, int level, const char* prefix, int from) {
    static _Thread_local int deep;
    Buf b = {0};
    if (prefix)
        buf_puts(&b, str_c(prefix));
    if (prefix && from < w->argc)
        buf_puts(&b, S(": "));
    if (deep < 3) {
        deep++;
        format(w, from, &b);
        deep--;
    } else
        buf_puts(&b, S("..."));
    say(w, level, b.p ? buf_str(&b) : S(""));
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_OP(console, log) { return print(w, LV_LOG, NULL, 0); }

WEB_OP(console, info) { return print(w, LV_INFO, NULL, 0); }

WEB_OP(console, warn) { return print(w, LV_WARN, NULL, 0); }

WEB_OP(console, error) { return print(w, LV_ERROR, NULL, 0); }

WEB_OP(console, debug) { return print(w, LV_DEBUG, NULL, 0); }

WEB_OP(console, dirxml) { return print(w, LV_LOG, NULL, 0); }

WEB_OP(console, assert) {
    if (w->a[0].b)
        return JS_UNDEFINED;
    g_kind = "assert";
    print(w, LV_ERROR, "Assertion failed", 1);
    g_kind = NULL;
    return JS_UNDEFINED;
}

WEB_OP(console, clear) {
    con(w->w)->indent = 0;
    tell_watch(w, "clear", 0, S("console.clear"));
    return JS_UNDEFINED;
}

WEB_OP(console, dir) {
    Buf b = {0};
    web_inspect(w->cx, w->a[0].v, &b);
    g_kind = "dir";
    say(w, LV_LOG, buf_str(&b));
    g_kind = NULL;
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_OP(console, trace) {
    Buf b = {0};
    buf_puts(&b, S("Trace"));
    if (w->argc)
        buf_puts(&b, S(": "));
    format(w, 0, &b);
    Str s = js_capture_stack(w->cx, &w->ar, 0);
    if (s.n && s.p[0] != '\n')
        buf_putc(&b, '\n');
    buf_puts(&b, s);
    g_kind = "trace";
    say(w, LV_LOG, buf_str(&b));
    g_kind = NULL;
    buf_free(&b);
    return JS_UNDEFINED;
}

/**
 * Print the arguments, if any, and indent what follows.
 * @param w (WCall*)
 * @param kind (const char*)
 * @return (JSValue)
 */
static JSValue group(WCall* w, const char* kind) {
    g_kind = kind;
    if (w->argc)
        print(w, LV_LOG, NULL, 0);
    else
        tell_watch(w, kind, 0, S(""));
    g_kind        = NULL;
    WebConsole* c = con(w->w);
    if (c->indent < 32)
        c->indent++;
    return JS_UNDEFINED;
}

WEB_OP(console, group) { return group(w, "startGroup"); }

WEB_OP(console, groupCollapsed) { return group(w, "startGroupCollapsed"); }

WEB_OP(console, groupEnd) {
    WebConsole* c = con(w->w);
    if (c->indent)
        c->indent--;
    tell_watch(w, "endGroup", 0, S(""));
    return JS_UNDEFINED;
}

WEB_OP(console, count) {
    Map* m = &con(w->w)->counts;
    Str l  = w->a[0].s;
    u32* n = map_get(m, l);
    if (!n) {
        if (m->n > 10000)
            return JS_UNDEFINED;
        map_set(m, l, n = xcalloc(1, sizeof *n));
    }
    return say(w, LV_LOG, arena_printf(&w->ar, STR_FMT ": %u", STR_ARG(l), ++*n));
}

WEB_OP(console, countReset) {
    u32* n = map_get(&con(w->w)->counts, w->a[0].s);
    if (!n)
        return say(
            w, LV_WARN,
            arena_printf(&w->ar, "Count for '" STR_FMT "' does not exist", STR_ARG(w->a[0].s)));
    *n = 0;
    return JS_UNDEFINED;
}

WEB_OP(console, time) {
    Map* m = &con(w->w)->timers;
    if (map_get(m, w->a[0].s))
        return say(w, LV_WARN,
                   arena_printf(&w->ar, "Timer '" STR_FMT "' already exists", STR_ARG(w->a[0].s)));
    if (m->n > 10000)
        return JS_UNDEFINED;
    f64* t = xmalloc(sizeof *t);
    *t     = now_ms();
    map_set(m, w->a[0].s, t);
    return JS_UNDEFINED;
}

/**
 * Print the time a named timer has run, and delete it when end is set.
 * @param w (WCall*)
 * @param end (bool)
 * @return (JSValue)
 */
static JSValue timer(WCall* w, bool end) {
    Map* m = &con(w->w)->timers;
    f64* t = map_get(m, w->a[0].s);
    if (!t)
        return say(w, LV_WARN,
                   arena_printf(&w->ar, "Timer '" STR_FMT "' does not exist", STR_ARG(w->a[0].s)));
    Buf b = {0};
    buf_printf(&b, STR_FMT ": %.3f ms", STR_ARG(w->a[0].s), now_ms() - *t);
    if (w->argc > 1) {
        buf_putc(&b, ' ');
        format(w, 1, &b);
    }
    say(w, LV_LOG, buf_str(&b));
    buf_free(&b);
    if (end) {
        free(t);
        map_del(m, w->a[0].s);
    }
    return JS_UNDEFINED;
}

WEB_OP(console, timeLog) { return timer(w, false); }

WEB_OP(console, timeEnd) { return timer(w, true); }

WEB_OP(console, timeStamp) { return JS_UNDEFINED; }

WEB_OP(console, profile) { return JS_UNDEFINED; }

WEB_OP(console, profileEnd) { return JS_UNDEFINED; }

typedef VEC(Str) Strs;

/**
 * Return the index of a table column, adding it while there are fewer than 64.
 * @param cols (Strs*)
 * @param w (WCall*)
 * @param name (Str)
 * @return (u32)
 */
static u32 column(Strs* cols, WCall* w, Str name) {
    for (size_t i = 0; i < cols->n; i++)
        if (str_eq(cols->p[i], name))
            return (u32)i;
    if (cols->n < 64)
        vec_push(cols, arena_str(&w->ar, name));
    return (u32)MIN(cols->n - 1, 63);
}

/**
 * Return the text of a table cell, at most 200 bytes, in the arena of the call.
 * @param w (WCall*)
 * @param v (JSValue)
 * @return (Str)
 */
static Str cell(WCall* w, JSValue v) {
    Buf b = {0};
    Ins s = {.w = w->w, .cx = w->cx, .out = &b, .depth = 3, .budget = 200};
    inspect(&s, v, false);
    Str r = arena_str(&w->ar, str_sub(buf_str(&b), 0, 200));
    buf_free(&b);
    return r;
}

typedef struct Table {
    Strs cols;
    Str (*grid)[65];
    u32 rows;
    bool fixed, values;
} Table;

/**
 * Put the properties of one row into its cells, adding columns unless the caller gave them.
 * @param w (WCall*)
 * @param s (Ins*)
 * @param t (Table*)
 * @param line (Str*)
 * @param row (JSValue)
 * @return (void)
 */
static void table_row(WCall* w, Ins* s, Table* t, Str* line, JSValue row) {
    JSContext* cx = w->cx;
    JSValue ks    = quiet(s, js_own_keys(cx, row));
    for (i64 k = 0, n = js_is_object(ks) ? MIN(js_length(cx, ks), 64) : 0; k < n; k++) {
        JSValue key = js_get_index(cx, ks, (u32)k);
        Str name    = arena_str(&w->ar, js_str_atomic(cx, key));
        u32 c       = 0;
        while (c < t->cols.n && !str_eq(t->cols.p[c], name))
            c++;
        if (c == t->cols.n) {
            if (t->fixed)
                continue;
            c = column(&t->cols, w, name);
        }
        if (c && c < 64)
            line[c] = cell(w, quiet(s, js_get_v(cx, row, key)));
    }
}

/**
 * Append the table as text, each column as wide as its longest cell.
 * @param t (const Table*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_table(const Table* t, Buf* b) {
    size_t nc      = MIN(t->cols.n, 64);
    size_t wid[65] = {0};
    for (size_t c = 0; c < 65; c++) {
        if (c >= nc && (c != 64 || !t->values))
            continue;
        wid[c] = c == 64 ? 6 : utf8_to_utf16_len(t->cols.p[c]);
        for (u32 r = 0; r < t->rows; r++)
            wid[c] = MAX(wid[c], utf8_to_utf16_len(t->grid[r][c]));
    }
    for (u32 r = 0; r <= t->rows; r++) {
        for (size_t c = 0; c < 65; c++) {
            if (!wid[c] && (c >= nc))
                continue;
            Str text = r ? t->grid[r - 1][c] : c == 64 ? S("Values") : t->cols.p[c];
            buf_puts(b, c ? S(" | ") : S("| "));
            buf_puts(b, text);
            for (size_t p = utf8_to_utf16_len(text); p < wid[c]; p++)
                buf_putc(b, ' ');
        }
        buf_puts(b, S(" |"));
        if (r < t->rows)
            buf_putc(b, '\n');
    }
}

WEB_OP(console, table) {
    JSContext* cx = w->cx;
    JSValue data  = w->a[0].v;
    if (!js_is_object(data))
        return print(w, LV_LOG, NULL, 0);
    Ins s   = {.w = w->w, .cx = cx};
    Table t = {0};
    vec_push(&t.cols, S("(index)"));
    if (w->a[1].kind == WT_SEQ)
        for (u32 i = 0; i < w->a[1].seq.n; i++)
            column(&t.cols, w, w->a[1].seq.v[i].s);
    t.fixed      = t.cols.n > 1;
    JSValue rows = quiet(&s, js_own_keys(cx, data));
    t.rows       = (u32)MIN(js_is_object(rows) ? js_length(cx, rows) : 0, 1000);
    t.grid       = arena_alloc(&w->ar, sizeof *t.grid * (t.rows + 1));
    for (u32 r = 0; r < t.rows; r++) {
        JSValue rk = js_get_index(cx, rows, r), row = quiet(&s, js_get_v(cx, data, rk));
        t.grid[r][0] = arena_str(&w->ar, js_str_atomic(cx, rk));
        if (js_is_object(row))
            table_row(w, &s, &t, t.grid[r], row);
        else {
            t.grid[r][64] = cell(w, row);
            t.values      = true;
        }
    }
    Buf b = {0};
    put_table(&t, &b);
    g_kind = "table";
    say(w, LV_LOG, buf_str(&b));
    g_kind = NULL;
    buf_free(&b);
    vec_free(&t.cols);
    return JS_UNDEFINED;
}
