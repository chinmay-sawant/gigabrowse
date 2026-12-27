#include "filter_int.h"
#include "scriptlets.h"

enum { SELECTOR_MAX = 4096 };

enum { MARK_PROCEDURE = 1, MARK_SCRIPT, MARK_STYLE };

/**
 * Tell whether a character would end a rule or begin something else in a sheet.
 * @param s (Str)
 * @param i (size_t)
 * @param decls (bool) a semicolon is allowed
 * @return (bool)
 */
static bool breaks_out(Str s, size_t i, bool decls) {
    const char c = s.p[i];
    return c == '{' || c == '}' || (c == ';' && !decls) || c == '@' ||
           (c == '/' && i + 1 < s.n && s.p[i + 1] == '*');
}

/**
 * Tell whether a selector or a list of declarations is closed in itself: it cannot end the rule it
 * is put in, nor swallow what follows.
 * @param s (Str)
 * @param decls (bool)
 * @return (bool)
 */
static bool text_closed(Str s, bool decls) {
    char open[32], quote = 0;
    size_t depth = 0;
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        if ((u8)c < ' ')
            return false;
        if (c == '\\') {
            if (++i >= s.n)
                return false;
        } else if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'')
            quote = c;
        else if (c == '(' || c == '[') {
            if (depth == sizeof open)
                return false;
            open[depth++] = c;
        } else if (c == ')' || c == ']') {
            if (!depth || open[--depth] != (c == ')' ? '(' : '['))
                return false;
        } else if (breaks_out(s, i, decls))
            return false;
    }
    return !quote && !depth;
}

/**
 * Tell whether declarations may come from a list: nothing in them loads anything.
 * @param s (Str)
 * @return (bool)
 */
bool filter_style_ok(Str s) {
    static const Str loads[] = {S("url("), S("image("), S("image-set("), S("src("), S("\\")};
    for (size_t i = 0; i < s.n; i++)
        for (size_t k = 0; k < ARRAY_LEN(loads); k++)
            if (str_ieq(str_sub(s, i, i + loads[k].n), loads[k]))
                return false;
    return s.n && text_closed(s, true);
}

/**
 * Tell whether a selector uses the operators that blockers carry out by script.
 * @param s (Str)
 * @return (bool)
 */
bool filter_procedural(Str s) {
    static const Str names[] = {S("has-text("),
                                S("upward("),
                                S("xpath("),
                                S("matches-css"),
                                S("matches-path("),
                                S("matches-attr("),
                                S("matches-media("),
                                S("matches-prop("),
                                S("min-text-length("),
                                S("others("),
                                S("watch-attr"),
                                S("remove("),
                                S("remove-attr("),
                                S("remove-class("),
                                S("style("),
                                S("-abp-"),
                                S("contains("),
                                S("nth-ancestor("),
                                S("if("),
                                S("if-not("),
                                S("shadow(")};
    if (s.p[0] == '+' || s.p[0] == '^')
        return true;
    for (size_t i = 0; i + 1 < s.n; i++)
        if (s.p[i] == ':' && (i == 0 || s.p[i - 1] != '\\'))
            for (size_t k = 0; k < ARRAY_LEN(names); k++)
                if (str_starts(str_sub(s, i + 1, s.n), names[k]))
                    return true;
    return false;
}

/**
 * Put a style rule into the pool.
 * @param f (Filters*)
 * @param sel (Str)
 * @param decls (Str)
 * @return (u32) offset, 0 when it cannot be used
 */
static u32 style_add(Filters* f, Str sel, Str decls) {
    sel   = str_trim(sel);
    decls = str_trim(decls);
    if (!sel.n || filter_procedural(sel) || !text_closed(sel, false) || !filter_style_ok(decls))
        return 0;
    Buf b = {0};
    buf_printf(&b, "%c" STR_FMT "{" STR_FMT "}", MARK_STYLE, STR_ARG(sel), STR_ARG(decls));
    const u32 at = filter_pool_add(f, buf_str(&b), false);
    buf_free(&b);
    return at;
}

/**
 * Put a text that is not a selector into the pool.
 * @param f (Filters*)
 * @param mark (char)
 * @param s (Str)
 * @return (u32) offset
 */
static u32 marked_add(Filters* f, char mark, Str s) {
    vec_push(&f->pool, mark);
    return filter_pool_add(f, s, false) - 1;
}

/**
 * Put what a rule about elements does into the pool, whatever kind it is.
 * @param f (Filters*)
 * @param s (Str) behind the marker
 * @param kind (char) as filter_hide_marker says it
 * @return (u32) offset, 0 when it is of a kind we do not know
 */
static u32 body_add(Filters* f, Str s, char kind) {
    if (!s.n || s.n > SELECTOR_MAX || s.p[0] == '^')
        return 0;
    if (kind == '$') {
        const ptrdiff_t open = str_find_ch(s, '{');
        const bool ends      = open > 0 && s.p[s.n - 1] == '}';
        return ends ? style_add(f, str_sub(s, 0, (size_t)open),
                                str_sub(s, (size_t)open + 1, s.n - 1))
                    : 0;
    }
    if (str_starts(s, S("+js(")) && s.p[s.n - 1] == ')') {
        Str call = str_trim(str_sub(s, 4, s.n - 1));
        if (!call.n && kind != '@')
            return 0;
        if (f->refuses && kind != '@' && !scriptlet_refuses(call))
            return 0;
        return !call.n || scriptlet_known(call, f->trusted || kind == '@')
                   ? marked_add(f, MARK_SCRIPT, call)
                   : 0;
    }
    const ptrdiff_t style = str_find(s, S(":style("));
    if (style > 0 && s.p[s.n - 1] == ')' && !filter_procedural(str_sub(s, 0, (size_t)style)))
        return style_add(f, str_sub(s, 0, (size_t)style), str_sub(s, (size_t)style + 7, s.n - 1));
    if (filter_procedural(s))
        return marked_add(f, MARK_PROCEDURE, s);
    return text_closed(s, false) ? filter_pool_add(f, s, false) : 0;
}

/**
 * Compile a rule about elements, or an exception from one.
 * @param f (Filters*)
 * @param hosts (Str) in front of the marker
 * @param sel (Str)
 * @param kind (char) as filter_hide_marker says it
 * @return (bool)
 */
bool filter_hide_add(Filters* f, Str hosts, Str sel, char kind) {
    const u32 at      = body_add(f, str_trim(sel), kind);
    const bool except = kind == '@';
    if (!at)
        return false;
    const u32 flag = except ? SEL_EXCEPT : 0;

    const bool local = !except && (u8)f->pool.p[at] < ' ';
    bool everywhere = !str_trim(hosts).n, taken = false;
    Str h;
    while (filter_next_part(&hosts, ',', &h)) {
        h        = str_trim(h);
        bool neg = h.n && h.p[0] == '~';
        h        = str_sub(h, neg, h.n);
        if (!h.n || h.p[0] == '/' || (neg && except))
            continue;
        if (str_eq(h, S("*")) || (neg && !taken))
            everywhere = true;
        else if (!neg && !taken)
            everywhere = false;
        taken |= !neg;
        if (!str_eq(h, S("*")))
            vec_push(&f->hide, (HideRule){filter_host_hash(h), at | (neg ? SEL_EXCEPT : flag)});
    }
    everywhere = everywhere && !local;
    if (everywhere)
        vec_push(&f->hide, (HideRule){HOST_COMMON, at | flag});
    return everywhere || taken;
}

/**
 * Find the marker between the hosts and the selector of a rule that hides elements.
 * @param s (Str)
 * @param at (size_t*) where it starts
 * @param len (size_t*)
 * @return (char) '#' for hide, '@' for an exception, '$' for a style, 'x' for what we skip, 0 for a
 * network rule
 */
char filter_hide_marker(Str s, size_t* at, size_t* len) {
    for (size_t i = 0; i + 1 < s.n; i++) {
        if (s.p[i] != '#')
            continue;
        const bool except = s.p[i + 1] == '@';
        bool style = false, script = false;
        size_t k = i + 1 + except;
        for (; k < s.n && k < i + 5 && strchr("?$%", s.p[k]) && s.p[k]; k++) {
            style |= s.p[k] == '$';
            script |= s.p[k] == '%';
        }
        if (k >= s.n || s.p[k] != '#')
            continue;
        *at  = i;
        *len = k + 1 - i;
        return script || (style && except) ? 'x' : style ? '$' : except ? '@' : '#';
    }
    return 0;
}

/**
 * Return a selector.
 * @param f (const Filters*)
 * @param r (HideRule)
 * @return (Str)
 */
static Str selector_of(const Filters* f, HideRule r) {
    return str_c(f->pool.p + (r.sel & ~SEL_EXCEPT));
}

/**
 * Order the rules that hide elements by host, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_host(const void* a, const void* b) {
    const HideRule *x = a, *y = b;
    return x->host != y->host ? (x->host < y->host ? -1 : 1)
           : x->sel < y->sel  ? -1
                              : x->sel > y->sel;
}

/**
 * Finish the rules about elements: generic ones that some site takes back go apart, and all are
 * sorted by host.
 * @param f (Filters*)
 * @return (void)
 */
void filter_hide_build(Filters* f) {
    Map except = {0};
    for (size_t i = 0; i < f->hide.n; i++) {
        HideRule r = f->hide.p[i];
        if (r.sel & SEL_EXCEPT && (r.host == HOST_COMMON || !map_has(&except, selector_of(f, r))))
            map_set(&except, selector_of(f, r),
                    (void*)(uintptr_t)(r.host == HOST_COMMON ? HOST_NONE : HOST_TOUCHED));
    }
    for (size_t i = 0; i < f->hide.n && except.n; i++) {
        HideRule* r = &f->hide.p[i];
        if (r->host == HOST_COMMON)
            r->host = r->sel & SEL_EXCEPT ? HOST_NONE
                                          : (u32)(uintptr_t)map_get(&except, selector_of(f, *r));
    }
    map_free(&except);
    if (f->hide.n)
        qsort(f->hide.p, f->hide.n, sizeof *f->hide.p, by_host);
}

/**
 * Return the first rule that hides something for a host.
 * @param f (const Filters*)
 * @param host (u32)
 * @return (size_t)
 */
static size_t hide_first(const Filters* f, u32 host) {
    size_t lo = 0, hi = f->hide.n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (f->hide.p[mid].host < host)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

typedef struct Asked {
    HideKind kind;
    void (*each)(void* ud, Str s);
    void* ud;
    Map except;
} Asked;

/**
 * Report the rules for one host.
 * @param f (const Filters*)
 * @param host (u32)
 * @param a (const Asked*)
 * @return (void)
 */
static void hide_for(const Filters* f, u32 host, const Asked* a) {
    static const char marks[] = {0, MARK_STYLE, MARK_PROCEDURE, MARK_SCRIPT};
    const char mark           = marks[a->kind];
    for (size_t i = hide_first(f, host); i < f->hide.n && f->hide.p[i].host == host; i++) {
        HideRule r = f->hide.p[i];
        Str s      = selector_of(f, r);
        if (r.sel & SEL_EXCEPT || (mark ? s.p[0] != mark : (u8)s.p[0] < ' ') ||
            map_has(&a->except, s))
            continue;
        a->each(a->ud, str_sub(s, mark != 0, s.n));
    }
}

/**
 * Note the exceptions for a host.
 * @param f (const Filters*)
 * @param host (u32)
 * @param out (Map*)
 * @return (void)
 */
static void excepts_for(const Filters* f, u32 host, Map* out) {
    for (size_t i = hide_first(f, host); i < f->hide.n && f->hide.p[i].host == host; i++)
        if (f->hide.p[i].sel & SEL_EXCEPT)
            map_set(out, selector_of(f, f->hide.p[i]), (void*)1);
}

/**
 * Report the rules of a kind about elements: on every site, or in addition on one page.
 * @param f (const Filters*)
 * @param p (const FilterPage*) or NULL
 * @param kind (HideKind)
 * @param each (void (*)(void* ud, Str text))
 * @param ud (void*)
 * @return (void)
 */
void filters_hide(const Filters* f, const FilterPage* p, HideKind kind,
                  void (*each)(void* ud, Str text), void* ud) {
    static const char all_scripts[] = {MARK_SCRIPT, 0};
    Asked a                         = {.kind = kind, .each = each, .ud = ud};
    if (!p) {
        hide_for(f, HOST_COMMON, &a);
        return;
    }
    if (kind == HIDE_SCRIPT ? p->allow_all : p->hide_nothing)
        return;
    if (kind != HIDE_PLAIN)
        excepts_for(f, HOST_NONE, &a.except);
    for (int k = 0; k < p->nhosts; k++)
        excepts_for(f, p->hosts[k], &a.except);
    if (kind == HIDE_PLAIN && !p->hide_no_generic)
        hide_for(f, HOST_TOUCHED, &a);
    if (kind != HIDE_SCRIPT || !map_has(&a.except, str_c(all_scripts)))
        for (int k = 0; k < p->nhosts; k++)
            hide_for(f, p->hosts[k], &a);
    map_free(&a.except);
}
