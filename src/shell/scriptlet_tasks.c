#include "scriptlets.h"
#include "web.h"
#include <math.h>
#include <time.h>

#define CLICK_WAIT 10e3
#define CLICK_GAP 60.
#define RELOAD_GAP 30e3

enum { FOUND_MAX = 2000 };

/**
 * Tell whether any list may store a value: one that says yes, no or nothing about anybody.
 * @param v (Str)
 * @return (bool)
 */
static bool value_harmless(Str v) {
    static const char* const words[] = {"true",
                                        "false",
                                        "yes",
                                        "no",
                                        "on",
                                        "off",
                                        "ok",
                                        "t",
                                        "f",
                                        "y",
                                        "n",
                                        "accept",
                                        "reject",
                                        "accepted",
                                        "rejected",
                                        "notaccepted",
                                        "allow",
                                        "disallow",
                                        "deny",
                                        "allowed",
                                        "denied",
                                        "approved",
                                        "disapproved",
                                        "checked",
                                        "unchecked",
                                        "dismiss",
                                        "dismissed",
                                        "enable",
                                        "disable",
                                        "enabled",
                                        "disabled",
                                        "essential",
                                        "nonessential",
                                        "forbidden",
                                        "forever",
                                        "hide",
                                        "hidden",
                                        "necessary",
                                        "required",
                                        "all",
                                        "none",
                                        "functional",
                                        "granted",
                                        "done",
                                        "decline",
                                        "declined",
                                        "closed",
                                        "next",
                                        "mandatory",
                                        "disagree",
                                        "agree",
                                        "null",
                                        "undefined",
                                        "{}",
                                        "[]",
                                        "\"\"",
                                        "''",
                                        ""};
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        if (str_ieq(v, str_c(words[i])))
            return true;
    for (size_t i = 0; i < v.n; i++)
        if (!ch_digit(v.p[i]))
            return false;
    return v.n < 6;
}

/**
 * Write the value that a scriptlet stores.
 * @param s (const Scriptlet*) argument 1
 * @param out (Buf*)
 * @return (bool) false when it may not
 */
static bool stored_value(const Scriptlet* s, Buf* out) {
    const Str v = s->nargs > 1 ? s->args[1] : S("");
    if (!s->trusted && !value_harmless(v))
        return false;
    const f64 now      = wall_ms();
    const time_t whole = (time_t)(now / 1000);
    struct tm t;
    char text[64];
    gmtime_r(&whole, &t);
    if (str_eq(v, S("''")))
        return true;
    if (str_eq(v, S("$now$")))
        buf_printf(out, "%.0f", now);
    else if (str_eq(v, S("$currentDate$"))) {
        strftime(text, sizeof text, "%a %b %d %Y", &t);
        buf_puts(out, str_c(text));
    } else if (str_eq(v, S("$currentISODate$"))) {
        strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%S.000Z", &t);
        buf_puts(out, str_c(text));
    } else
        buf_puts(out, v);
    return true;
}

/**
 * Read the text of document.cookie.
 * @param cx (JSContext*)
 * @param a (Arena*)
 * @return (Str)
 */
static Str cookies_read(JSContext* cx, Arena* a) {
    const JSValue document = js_get(cx, js_global(cx), S("document"));
    const Str s =
        js_is_object(document) ? js_to_str(cx, js_get(cx, document, S("cookie")), a) : S("");
    scriptlet_quiet(cx);
    return s;
}

/**
 * Set document.cookie.
 * @param cx (JSContext*)
 * @param line (Str)
 * @return (void)
 */
static void cookie_write(JSContext* cx, Str line) {
    const JSValue document = js_get(cx, js_global(cx), S("document"));
    if (js_is_object(document))
        js_set(cx, document, S("cookie"), js_string(cx, line));
    scriptlet_quiet(cx);
}

/**
 * Tell whether a cookie is set.
 * @param all (Str) as document.cookie has them
 * @param one (Str) "name=value"
 * @return (bool)
 */
static bool cookie_there(Str all, Str one) {
    while (all.n) {
        const ptrdiff_t end = str_find_ch(all, ';');
        if (str_eq(str_trim(end < 0 ? all : str_sub(all, 0, (size_t)end)), one))
            return true;
        all = end < 0 ? S("") : str_sub(all, (size_t)end + 1, all.n);
    }
    return false;
}

/**
 * Return for how many seconds a cookie is to be kept.
 * @param s (Str) "1day", "1year" or a number of seconds
 * @return (long) 0: until the browser quits
 */
static long keep_for(Str s) {
    char text[16];
    if (str_eq(s, S("1day")))
        return 86400;
    if (str_eq(s, S("1year")))
        return 365 * 86400;
    if (!s.n || s.n >= sizeof text)
        return 0;
    memcpy(text, s.p, s.n);
    text[s.n] = 0;
    return CLAMP(strtol(text, NULL, 10), 0, 365 * 86400);
}

/**
 * Tell whether a site was loaded again a moment ago because of what was stored there: one that
 * forgets it each time would be loaded for ever.
 * @param cx (JSContext*)
 * @return (bool)
 */
static bool reloaded_lately(JSContext* cx) {
    static u64 last;
    static f64 when;
    Arena a      = {0};
    const u64 is = str_hash(
        js_to_str(cx, js_get(cx, js_get(cx, js_global(cx), S("location")), S("origin")), &a));
    const bool lately = is == last && now_ms() < when + RELOAD_GAP;
    last              = is;
    when              = now_ms();
    arena_free(&a);
    scriptlet_quiet(cx);
    return lately;
}

/**
 * set-cookie: answer a notice before it asks.
 * @param cx (JSContext*)
 * @param s (Scriptlet*) name, value, then a path, or seconds and a path when it is trusted
 * @return (void)
 */
static void cookie_set(JSContext* cx, Scriptlet* s) {
    Buf line       = {0};
    Arena a        = {0};
    const Str name = s->nargs ? s->args[0] : S("");
    buf_printf(&line, STR_FMT "=", STR_ARG(name));
    bool ok = name.n && stored_value(s, &line);
    for (size_t i = 0; i < line.n && ok; i++)
        ok = (u8)line.p[i] >= ' ' && line.p[i] != ';';
    if (!ok || cookie_there(cookies_read(cx, &a), buf_str(&line))) {
        buf_free(&line);
        arena_free(&a);
        return;
    }
    const size_t own = line.n;
    const int at     = s->trusted ? 3 : 2;
    const Str path   = s->nargs > at && str_starts(s->args[at], S("/")) ? s->args[at] : S("/");
    buf_printf(&line, "; path=" STR_FMT, STR_ARG(path));
    if (s->trusted && s->nargs > 2 && keep_for(s->args[2]))
        buf_printf(&line, "; max-age=%ld", keep_for(s->args[2]));
    if (str_starts(name, S("__Secure-")) || str_starts(name, S("__Host-")))
        buf_puts(&line, S("; secure"));
    cookie_write(cx, buf_str(&line));
    if (s->kind == SL_COOKIE_RELOAD && cookie_there(cookies_read(cx, &a), str_n(line.p, own)) &&
        !reloaded_lately(cx)) {
        const JSValue location = js_get(cx, js_global(cx), S("location"));
        js_call(cx, js_get(cx, location, S("reload")), location, 0, NULL);
        scriptlet_quiet(cx);
    }
    arena_free(&a);
    buf_free(&line);
}

/**
 * set-local-storage-item and set-session-storage-item.
 * @param cx (JSContext*)
 * @param s (const Scriptlet*)
 * @return (void)
 */
static void item_set(JSContext* cx, const Scriptlet* s) {
    const JSValue store = js_get(
        cx, js_global(cx), s->kind == SL_LOCAL_ITEM ? S("localStorage") : S("sessionStorage"));
    const bool gone = s->nargs > 1 && str_eq(s->args[1], S("$remove$"));
    Buf v           = {0};
    if (!js_is_exception(store) && js_is_object(store) && s->nargs && s->args[0].n &&
        (gone || stored_value(s, &v))) {
        const JSValue args[] = {js_string(cx, s->args[0]), js_string(cx, buf_str(&v))};
        js_call(cx, js_get(cx, store, gone ? S("removeItem") : S("setItem")), store, gone ? 1 : 2,
                args);
    }
    scriptlet_quiet(cx);
    buf_free(&v);
}

/**
 * remove-cookie: let the cookies expire whose names a rule has.
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @param host (Str)
 * @return (void)
 */
static void cookies_drop(JSContext* cx, Scriptlet* s, Str host) {
    Arena a  = {0};
    Str all  = cookies_read(cx, &a);
    Buf line = {0};
    while (all.n) {
        const ptrdiff_t end = str_find_ch(all, ';');
        const Str one       = str_trim(end < 0 ? all : str_sub(all, 0, (size_t)end));
        const ptrdiff_t eq  = str_find_ch(one, '=');
        const Str name      = eq < 0 ? one : str_sub(one, 0, (size_t)eq);
        all                 = end < 0 ? S("") : str_sub(all, (size_t)end + 1, all.n);
        if (!name.n || !needle_in(&s->one, name))
            continue;
        const char* past = "=; path=/; expires=Thu, 01 Jan 1970 00:00:00 GMT";
        line.n           = 0;
        buf_printf(&line, STR_FMT "%s", STR_ARG(name), past);
        cookie_write(cx, buf_str(&line));
        for (Str h = host; h.n;) {
            line.n = 0;
            buf_printf(&line, STR_FMT "%s; domain=" STR_FMT, STR_ARG(name), past, STR_ARG(h));
            cookie_write(cx, buf_str(&line));
            const ptrdiff_t dot = str_find_ch(h, '.');
            h                   = dot < 0 ? S("") : str_sub(h, (size_t)dot + 1, h.n);
        }
    }
    buf_free(&line);
    arena_free(&a);
}

typedef VEC(Element*) Elements;

/**
 * Selector callback: collect an element.
 * @param ud (void*) Elements
 * @param e (Element*)
 * @return (void)
 */
static void take(void* ud, Element* e) {
    Elements* v = ud;
    if (v->n < FOUND_MAX)
        vec_push(v, e);
}

/**
 * Find elements in the document of a page.
 * @param p (Page*)
 * @param sel (Str)
 * @param out (Elements*)
 * @return (void)
 */
static void find(Page* p, Str sel, Elements* out) {
    Selector* x = selector_parse(sel, false, false);
    if (x)
        selector_query_all(x, &page_document(p)->n, take, out);
    selector_free(x);
}

/**
 * Take the next name off a list with bars between them.
 * @param s (Str*)
 * @param out (Str*)
 * @return (bool) false at the end
 */
static bool next_name(Str* s, Str* out) {
    if (!s->n)
        return false;
    const ptrdiff_t bar = str_find_ch(*s, '|');
    *out                = str_trim(bar < 0 ? *s : str_sub(*s, 0, (size_t)bar));
    *s                  = bar < 0 ? S("") : str_sub(*s, (size_t)bar + 1, s->n);
    return true;
}

/**
 * Take a class off an element.
 * @param e (Element*)
 * @param name (Str)
 * @return (void)
 */
void element_drop_class(Element* e, Str name) {
    if (!el_has_class(e, atom(name)))
        return;
    Str rest = el_get(e, A_class);
    Buf b    = {0};
    while (rest.n) {
        size_t n = 0;
        while (n < rest.n && !strchr(" \t\n\f\r", rest.p[n]))
            n++;
        const Str one = str_sub(rest, 0, n);
        if (one.n && !str_eq(one, name))
            buf_printf(&b, "%s" STR_FMT, b.n ? " " : "", STR_ARG(one));
        rest = str_sub(rest, n + 1, rest.n);
    }
    el_set(e, A_class, buf_str(&b));
    buf_free(&b);
}

/**
 * remove-attr and remove-class.
 * @param p (Page*)
 * @param s (const Scriptlet*) names with bars between them, and a selector
 * @return (void)
 */
static void names_drop(Page* p, const Scriptlet* s) {
    Str names = s->nargs ? s->args[0] : S(""), name;
    while (next_name(&names, &name)) {
        const bool attr = s->kind == SL_REMOVE_ATTR;
        Buf sel         = {0};
        Elements v      = {0};
        if (!name.n)
            continue;
        if (s->nargs > 1 && s->args[1].n)
            buf_puts(&sel, s->args[1]);
        else
            buf_printf(&sel, attr ? "[" STR_FMT "]" : "." STR_FMT, STR_ARG(name));
        find(p, buf_str(&sel), &v);
        for (size_t i = 0; i < v.n; i++)
            if (!attr)
                element_drop_class(v.p[i], name);
            else if (el_has(v.p[i], atom(name)))
                el_remove_attr(v.p[i], atom(name));
        vec_free(&v);
        buf_free(&sel);
    }
}

/**
 * set-attr: a harmless value, or that of another attribute.
 * @param p (Page*)
 * @param s (const Scriptlet*) selector, name, value
 * @return (void)
 */
static void attr_put(Page* p, const Scriptlet* s) {
    if (s->nargs < 2 || !s->args[1].n || str_ieq(str_sub(s->args[1], 0, 2), S("on")) ||
        str_ieq(s->args[1], S("srcdoc")))
        return;
    const Atom name = atom(s->args[1]);
    const Str v     = s->nargs > 2 ? s->args[2] : S("");
    const bool copy = v.n > 2 && v.p[0] == '[' && v.p[v.n - 1] == ']';
    Elements found  = {0};
    if (!copy && !s->trusted && !value_harmless(v))
        return;
    find(p, s->args[0], &found);
    for (size_t i = 0; i < found.n; i++) {
        Element* e = found.p[i];
        Str is     = v;
        if (copy)
            is = el_get(e, atom(str_sub(v, 1, v.n - 1)));
        if ((copy && !is.p) || str_eq(el_get(e, name), is) || str_starts(is, S("javascript:")))
            continue;
        char* own = str_dupz(is);
        el_set(e, name, str_c(own));
        free(own);
    }
    vec_free(&found);
}

/**
 * Find the address that a link by way of a counter leads to.
 * @param e (const Element*)
 * @param how (Str) "text", "[attribute]", "?parameter" or "#", one or several after each other
 * @param out (Buf*)
 * @return (void)
 */
static void link_target(const Element* e, Str how, Buf* out) {
    buf_puts(out, el_get(e, A_href));
    while (how.n) {
        const ptrdiff_t gap = str_find_ch(how, ' ');
        const Str one       = gap < 0 ? how : str_sub(how, 0, (size_t)gap);
        Buf next            = {0};
        how                 = gap < 0 ? S("") : str_sub(how, (size_t)gap + 1, how.n);
        if (str_eq(one, S("text")))
            node_text_content(&e->n, &next);
        else if (one.n > 2 && one.p[0] == '[')
            buf_puts(&next, el_get(e, atom(str_sub(one, 1, one.n - 1))));
        else if (one.n > 1 && one.p[0] == '?') {
            Buf key = {0};
            buf_printf(&key, STR_FMT "=", STR_ARG(str_sub(one, 1, one.n)));
            Str rest           = buf_str(out);
            const ptrdiff_t at = str_find_ch(rest, '?');
            rest               = at < 0 ? S("") : str_sub(rest, (size_t)at + 1, rest.n);
            while (rest.n) {
                const ptrdiff_t end = str_find_ch(rest, '&');
                const Str pair      = end < 0 ? rest : str_sub(rest, 0, (size_t)end);
                if (str_starts(pair, buf_str(&key))) {
                    url_percent_decode(str_sub(pair, key.n, pair.n), &next);
                    break;
                }
                rest = end < 0 ? S("") : str_sub(rest, (size_t)end + 1, rest.n);
            }
            buf_free(&key);
        } else if (str_eq(one, S("#"))) {
            const ptrdiff_t at = str_find_ch(buf_str(out), '#');
            buf_puts(&next, at < 0 ? S("") : str_sub(buf_str(out), (size_t)at + 1, out->n));
        } else
            buf_puts(&next, buf_str(out));
        buf_free(out);
        *out = next;
    }
}

/**
 * href-sanitizer: let links lead where they say.
 * @param p (Page*)
 * @param s (const Scriptlet*) selector, and where the address is
 * @return (void)
 */
static void links_clean(Page* p, const Scriptlet* s) {
    Elements v = {0};
    find(p, s->nargs ? s->args[0] : S(""), &v);
    for (size_t i = 0; i < v.n; i++) {
        Buf to = {0};
        Url u;
        link_target(v.p[i], s->nargs > 1 ? s->args[1] : S("text"), &to);
        if (url_parse(str_trim(buf_str(&to)), NULL, &u)) {
            if ((str_eq(u.scheme, S("https")) || str_eq(u.scheme, S("http"))) &&
                !str_eq(el_get(v.p[i], A_href), u.href))
                el_set(v.p[i], A_href, u.href);
            url_free(&u);
        }
        buf_free(&to);
    }
    vec_free(&v);
}

/**
 * remove-node-text: empty the elements or texts that have a word in them. Scripts do not come here,
 * they are asked about before they run.
 * @param p (Page*)
 * @param s (Scriptlet*)
 * @return (void)
 */
static void texts_drop(Page* p, Scriptlet* s) {
    const Str name = s->nargs ? s->args[0] : S("");
    if (str_eq(name, S("#text"))) {
        Node* root = &page_document(p)->n;
        for (Node* n = root; n; n = node_next(n, root))
            if (is_text(n) && as_text(n)->data.n && !el_is(n->parent, T_script) &&
                needle_in(&s->two, buf_str(&as_text(n)->data)))
                text_set(as_text(n), S(""));
        return;
    }
    if (str_eq(name, S("script")) || !name.n || name.p[0] == '/')
        return;
    Elements v = {0};
    find(p, name, &v);
    for (size_t i = 0; i < v.n; i++) {
        Buf b = {0};
        node_text_content(&v.p[i]->n, &b);
        if (b.n && needle_in(&s->two, buf_str(&b)))
            node_set_text_content(&v.p[i]->n, S(""));
        buf_free(&b);
    }
    vec_free(&v);
}

/**
 * Return one of the selectors of a list that is separated by commas outside of parentheses.
 * @param all (Str)
 * @param at (int)
 * @return (Str) empty behind the last
 */
static Str selector_at(Str all, int at) {
    size_t from = 0;
    int depth   = 0;
    for (size_t i = 0; i <= all.n; i++) {
        const char c = i < all.n ? all.p[i] : ',';
        depth += (c == '(' || c == '[') - (c == ')' || c == ']');
        if (c != ',' || (depth > 0 && i < all.n))
            continue;
        if (!at--)
            return str_trim(str_sub(all, from, i));
        from = i + 1;
    }
    return S("");
}

/**
 * Find an element, also one in shadow trees: "host >>> button".
 * @param p (Page*)
 * @param sel (Str)
 * @return (Element*) or NULL
 */
static Element* find_deep(Page* p, Str sel) {
    Node* root = &page_document(p)->n;
    Element* e = NULL;
    while (sel.n && root) {
        const ptrdiff_t in = str_find(sel, S(">>>"));
        Selector* x =
            selector_parse(str_trim(in < 0 ? sel : str_sub(sel, 0, (size_t)in)), false, false);
        e = x ? selector_query(x, root) : NULL;
        selector_free(x);
        if (!e || in < 0)
            return e;
        root = e->shadow;
        sel  = str_sub(sel, (size_t)in + 3, sel.n);
    }
    return NULL;
}

/**
 * Tell whether the site has what a rule asks for before it clicks: "cookie:name", "!cookie:name",
 * and the same with localStorage.
 * @param cx (JSContext*)
 * @param want (Str) several with commas between them
 * @return (bool)
 */
static bool stored_fits(JSContext* cx, Str want) {
    bool fits = true;
    for (int i = 0; fits; i++) {
        Str one = selector_at(want, i);
        if (!one.n)
            break;
        const bool other = one.p[0] == '!';
        one              = str_sub(one, other, one.n);
        Arena a          = {0};
        Needle n         = {0};
        Str have         = S("");
        if (str_starts(one, S("cookie:"))) {
            have = cookies_read(cx, &a);
            needle_set(&n, str_sub(one, 7, one.n), false);
        } else if (str_starts(one, S("localStorage:"))) {
            const JSValue store = js_get(cx, js_global(cx), S("localStorage"));
            if (js_is_object(store)) {
                const JSValue keys = js_json_stringify(cx, store);
                have               = js_is_string(keys) ? js_to_str(cx, keys, &a) : S("");
            }
            needle_set(&n, str_sub(one, 13, one.n), false);
        } else {
            arena_free(&a);
            continue;
        }
        scriptlet_quiet(cx);
        fits = needle_in(&n, have) != other;
        needle_free(&n);
        arena_free(&a);
    }
    return fits;
}

typedef struct Press {
    Scriptlet* s;
    Element* e;
} Press;

/**
 * In the realm of a page: press a button, unless what the site has stored speaks against it.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) Press
 * @return (void)
 */
static void press(Page* p, JSContext* cx, void* ud) {
    const Press* x = ud;
    if (x->s->nargs > 1 && x->s->args[1].n && !stored_fits(cx, x->s->args[1])) {
        x->s->done = true;
        return;
    }
    const JSValue e = web_wrap_node(page_web(p), &x->e->n);
    const JSValue f = js_is_object(e) ? js_get(cx, e, S("click")) : JS_UNDEFINED;
    if (js_is_function(f))
        js_call(cx, f, e, 0, NULL);
    scriptlet_quiet(cx);
}

/**
 * trusted-click-element: press the buttons of a rule one after the other, as they come.
 * @param p (Page*)
 * @param s (Scriptlet*) selectors, what must be stored, a wait in ms
 * @return (f64) when to look again, in now_ms() time
 */
static f64 click_next(Page* p, Scriptlet* s) {
    const f64 now  = now_ms();
    const Str wait = s->nargs > 2 ? s->args[2] : S("");
    f64 first      = 0;
    for (size_t i = 0; i < wait.n && i < 5 && ch_digit(wait.p[i]); i++)
        first = first * 10 + (wait.p[i] - '0');
    if (!s->step && now < s->since + first)
        return s->since + first;
    const Str sel = selector_at(s->nargs ? s->args[0] : S(""), s->step);
    if (!sel.n || now > s->since + first + CLICK_WAIT) {
        s->done = true;
        return INFINITY;
    }
    Element* e = find_deep(p, sel);
    if (!e)
        return s->since + first + CLICK_WAIT + 1;
    s->step++;
    s->since = now - first;
    page_call(p, press, &(Press){s, e});
    return s->done ? INFINITY : now + CLICK_GAP;
}

/**
 * In the realm of a page: let cookies expire.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) Scriptlet
 * @return (void)
 */
static void drop_in(Page* p, JSContext* cx, void* ud) { cookies_drop(cx, ud, page_url(p)->host); }

/**
 * Begin a scriptlet of this file.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param s (Scriptlet*)
 * @return (void)
 */
void task_begin(Page* p, JSContext* cx, Scriptlet* s) {
    s->since = now_ms();
    needle_set(&s->one, s->nargs ? s->args[0] : S(""), false);
    needle_set(&s->two, s->nargs > 1 ? s->args[1] : S(""), false);
    if (s->kind == SL_COOKIE || s->kind == SL_COOKIE_RELOAD)
        cookie_set(cx, s);
    else if (s->kind == SL_LOCAL_ITEM || s->kind == SL_SESSION_ITEM)
        item_set(cx, s);
    else if (s->kind == SL_REMOVE_COOKIE && !needle_empty(&s->one))
        cookies_drop(cx, s, page_url(p)->host);
}

/**
 * Let a scriptlet look at a document that has changed.
 * @param p (Page*)
 * @param s (Scriptlet*)
 * @return (f64) when to call again even without a change, in now_ms() time
 */
f64 task_again(Page* p, Scriptlet* s) {
    if (s->kind == SL_REMOVE_COOKIE && !needle_empty(&s->one))
        page_call(p, drop_in, s);
    else if (s->kind == SL_REMOVE_ATTR || s->kind == SL_REMOVE_CLASS)
        names_drop(p, s);
    else if (s->kind == SL_SET_ATTR)
        attr_put(p, s);
    else if (s->kind == SL_CLEAN_LINK)
        links_clean(p, s);
    else if (s->kind == SL_REMOVE_TEXT)
        texts_drop(p, s);
    else if (s->kind == SL_CLICK)
        return click_next(p, s);
    return INFINITY;
}
