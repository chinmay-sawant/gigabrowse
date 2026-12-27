#include "css.h"
#include "cut.h"
#include "edits.h"
#include "filter_int.h"

enum { PATTERN_MAX = 1024, BADFILTERS_MAX = 2000, NESTED_MAX = 16 };

#define POOL_MAX (1u << 30)

/**
 * Copy text to the pool with a NUL behind it.
 * @param f (Filters*)
 * @param s (Str)
 * @param lower (bool)
 * @return (u32) offset
 */
u32 filter_pool_add(Filters* f, Str s, bool lower) {
    u32 at = (u32)f->pool.n;
    vec_reserve(&f->pool, f->pool.n + s.n + 1);
    char* to = f->pool.p + at;
    for (size_t i = 0; i < s.n; i++)
        to[i] = lower ? (char)ch_lower(s.p[i]) : s.p[i];
    to[s.n] = 0;
    f->pool.n += s.n + 1;
    return at;
}

/**
 * Take the part of s before the next separator off its front.
 * @param s (Str*)
 * @param sep (char)
 * @param out (Str*)
 * @return (bool) false at the end
 */
bool filter_next_part(Str* s, char sep, Str* out) {
    if (!s->p)
        return false;
    ptrdiff_t at = str_find_ch(*s, sep);
    *out         = at < 0 ? *s : str_sub(*s, 0, (size_t)at);
    *s           = at < 0 ? (Str){0} : str_sub(*s, (size_t)at + 1, s->n);
    return true;
}

/**
 * Compile the value of domain=.
 * @param f (Filters*)
 * @param v (Str)
 * @return (u32) index of the list, 0 when it is empty or has a name we cannot use
 */
static u32 domains_add(Filters* f, Str v) {
    size_t at = f->doms.n;
    vec_push(&f->doms, 0u);
    Str d;
    while (filter_next_part(&v, '|', &d)) {
        d        = str_trim(d);
        bool neg = d.n && d.p[0] == '~';
        d        = str_sub(d, neg, d.n);
        if (!d.n || d.p[0] == '/') {
            f->doms.n = at;
            return 0;
        }
        vec_push(&f->doms, (filter_host_hash(d) & ~1u) | neg);
    }
    f->doms.p[at] = (u32)(f->doms.n - at - 1);
    return f->doms.p[at] ? (u32)at : 0;
}

/**
 * Compile a regular expression.
 * @param f (Filters*)
 * @param pattern (Str) without the slashes
 * @param any_case (bool)
 * @return (u32) its index, 0 when it makes no sense
 */
u32 filter_regex_add(Filters* f, Str pattern, bool any_case) {
    VEC(u16) wide = {0};
    for (size_t i = 0; i < pattern.n; i++)
        vec_push(&wide, (u8)pattern.p[i]);
    const char* err;
    Regexp* re = wide.n ? re_compile(wide.p, wide.n, any_case ? RE_ICASE : 0, &err) : NULL;
    vec_free(&wide);
    if (!re)
        return 0;
    vec_push(&f->regs, (FilterRegex){.re = re});
    return (u32)f->regs.n - 1;
}

/**
 * Take the next option off the front of a list; a comma behind a backslash is part of its value.
 * @param s (Str*)
 * @param out (Str*)
 * @return (bool) false at the end
 */
static bool next_option(Str* s, Str* out) {
    size_t n = 0;
    if (!s->p)
        return false;
    while (n < s->n && (s->p[n] != ',' || (n && s->p[n - 1] == '\\')))
        n++;
    *out = str_sub(*s, 0, n);
    *s   = n == s->n ? (Str){0} : str_sub(*s, n + 1, s->n);
    return true;
}

typedef struct OptName {
    Str name;
    u16 types, flag, not_flag;
} OptName;

static const OptName option_names[] = {
    {S("script"), T_SCRIPT, 0, 0},
    {S("image"), T_IMAGE, 0, 0},
    {S("stylesheet"), T_STYLE, 0, 0},
    {S("css"), T_STYLE, 0, 0},
    {S("xmlhttprequest"), T_FETCH, 0, 0},
    {S("xhr"), T_FETCH, 0, 0},
    {S("subdocument"), T_FRAME, 0, 0},
    {S("frame"), T_FRAME, 0, 0},
    {S("font"), T_FONT, 0, 0},
    {S("media"), T_MEDIA, 0, 0},
    {S("ping"), T_PING, 0, 0},
    {S("websocket"), T_SOCKET, 0, 0},
    {S("object"), T_OBJECT, 0, 0},
    {S("other"), T_OTHER, 0, 0},
    {S("popup"), T_POPUP, 0, 0},
    {S("popunder"), T_POPUP, 0, 0},
    {S("document"), T_PAGE, 0, 0},
    {S("doc"), T_PAGE, 0, 0},
    {S("generichide"), T_GENERIC_HIDE, 0, 0},
    {S("ghide"), T_GENERIC_HIDE, 0, 0},
    {S("elemhide"), T_HIDE, 0, 0},
    {S("ehide"), T_HIDE, 0, 0},
    {S("all"), T_ANY | T_POPUP | T_PAGE, 0, 0},
    {S("third-party"), 0, R_THIRD, R_FIRST},
    {S("3p"), 0, R_THIRD, R_FIRST},
    {S("first-party"), 0, R_FIRST, R_THIRD},
    {S("1p"), 0, R_FIRST, R_THIRD},
    {S("important"), 0, R_IMPORTANT, 0},
    {S("match-case"), 0, R_CASE, 0},
};

typedef struct Draft {
    NetRule r;
    NetMore more;
    u16 yes, no;
    Str value;
    bool bad;
} Draft;

/**
 * Take in an option that has a value, or one of the old names for one.
 * @param f (Filters*)
 * @param name (Str)
 * @param v (Str)
 * @param d (Draft*)
 * @return (int) 1 done, 0 it is another kind of option, -1 the rule cannot be used
 */
static int option_value(Filters* f, Str name, Str v, Draft* d) {
    static const struct {
        Str name;
        u8 kind;
        Str value;
    } kinds[] = {{S("redirect"), K_REDIRECT, {0}},
                 {S("redirect-rule"), K_REDIRECT_RULE, {0}},
                 {S("rewrite"), K_REDIRECT, {0}},
                 {S("empty"), K_REDIRECT, S("nooptext")},
                 {S("mp4"), K_REDIRECT, S("noopmp4-1s")},
                 {S("removeparam"), K_PARAM, {0}},
                 {S("queryprune"), K_PARAM, {0}},
                 {S("csp"), K_CSP, {0}},
                 {S("inline-script"), K_CSP, S("script-src 'unsafe-eval' * blob: data:")},
                 {S("inline-font"), K_CSP, S("font-src *")},
                 {S("permissions"), K_PERMISSIONS, {0}},
                 {S("cut"), K_CUT, {0}},
                 {S("replace"), K_REPLACE, {0}}};

    static const Str lists[] = {S("domain"), S("from"), S("to"), S("denyallow")};
    for (size_t i = 0; i < ARRAY_LEN(lists); i++)
        if (str_eq(name, lists[i])) {
            u32* to = i < 2 ? &d->r.dom : i == 2 ? &d->more.to : &d->more.deny;
            return !*to && (*to = domains_add(f, v)) ? 1 : -1;
        }
    if (str_eq(name, S("reason")))
        return 1;
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        if (str_eq(name, kinds[i].name)) {
            if (d->r.kind != K_BLOCK)
                return -1;
            d->r.kind = kinds[i].kind;
            d->value  = kinds[i].value.n ? kinds[i].value : v;
            return 1;
        }
    return 0;
}

/**
 * Compile the options behind the $ of a network rule.
 * @param f (Filters*)
 * @param opts (Str)
 * @param d (Draft*)
 * @return (bool) false when there is one we do not know
 */
static bool options_parse(Filters* f, Str opts, Draft* d) {
    Str o;
    while (next_option(&opts, &o)) {
        o            = str_trim(o);
        ptrdiff_t eq = str_find_ch(o, '=');
        Str value    = eq < 0 ? S("") : str_sub(o, (size_t)eq + 1, o.n);
        const int is = option_value(f, eq < 0 ? o : str_sub(o, 0, (size_t)eq), value, d);
        if (is < 0)
            return false;
        if (is || (o.n && str_eq(str_trim(o), S("_"))))
            continue;
        if (str_eq(o, S("badfilter"))) {
            d->bad = true;
            continue;
        }
        bool neg         = o.n && o.p[0] == '~';
        Str name         = str_sub(o, neg, o.n);
        const OptName* t = NULL;
        for (size_t i = 0; i < ARRAY_LEN(option_names) && !t; i++)
            if (str_ieq(name, option_names[i].name))
                t = &option_names[i];
        if (!t || (neg && !t->types && !t->not_flag))
            return false;
        d->r.flags |= neg ? t->not_flag : t->flag;
        if (neg)
            d->no |= t->types;
        else
            d->yes |= t->types;
    }
    return true;
}

/**
 * Work out which requests a rule is about.
 * @param d (Draft*)
 * @return (void)
 */
static void types_set(Draft* d) {
    if (d->r.kind == K_CUT || d->r.kind == K_REPLACE) {
        const u16 may = d->r.kind == K_CUT ? T_FETCH | T_PAGE | T_FRAME : T_FETCH;
        d->r.types    = (d->yes ? d->yes : may) & (u16)~d->no & may;
        return;
    }
    const bool head = d->r.kind == K_CSP || d->r.kind == K_PERMISSIONS;
    u16 all         = head ? T_PAGE | T_FRAME : T_ANY;
    if (d->r.kind == K_PARAM)
        all |= T_PAGE;
    d->r.types = (d->yes ? d->yes : all) & (u16)~d->no;
    if (head)
        d->r.types &= all;
    else if (d->r.kind == K_PARAM)
        d->r.types &= (u16) ~(T_POPUP | T_GENERIC_HIDE | T_HIDE);
    else if (d->r.kind != K_BLOCK)
        d->r.types &= T_ANY;
    else if (!(d->r.flags & R_EXCEPT))
        d->r.types &= (u16)~T_OF_PAGE;
}

/**
 * Tell whether a value that goes into the head of an answer may do so: a policy that reports would
 * tell a stranger of the visit.
 * @param v (Str)
 * @return (bool)
 */
static bool policy_ok(Str v) {
    for (size_t i = 0; i < v.n; i++)
        if ((u8)v.p[i] < ' ' || (u8)v.p[i] > '~')
            return false;
    return str_find(v, S("report")) < 0;
}

/**
 * Tell whether the value of a rule that changes the body of answers makes sense, and the list may
 * have it: one for cookie notices could say yes with it. Other kinds pass.
 * @param f (const Filters*)
 * @param kind (u8)
 * @param v (Str)
 * @return (bool)
 */
static bool edit_ok(const Filters* f, u8 kind, Str v) {
    if (kind == K_REPLACE) {
        Str pattern, with, flags;
        return f->trusted && !f->refuses && replace_split(v, &pattern, &with, &flags);
    }
    Cut* c = kind == K_CUT ? cut_new(v) : NULL;
    cut_free(c);
    return c || kind != K_CUT;
}

/**
 * Keep what a rule has besides a pattern.
 * @param f (Filters*)
 * @param d (Draft*)
 * @return (bool) false when its value makes no sense
 */
static bool more_add(Filters* f, Draft* d) {
    NetMore* m = &d->more;
    Str v      = d->value;
    if (d->r.kind == K_BLOCK && !m->to && !m->deny && !m->re)
        return true;
    const bool head = d->r.kind == K_CSP || d->r.kind == K_PERMISSIONS;
    if (head && (!policy_ok(v) || (!v.n && !(d->r.flags & R_EXCEPT))))
        return false;
    if (!(d->r.flags & R_EXCEPT) && !edit_ok(f, d->r.kind, v))
        return false;
    if (d->r.kind == K_REDIRECT && d->r.flags & R_EXCEPT)
        d->r.kind = K_REDIRECT_RULE;
    if (d->r.kind == K_PARAM) {
        const bool neg = v.n && v.p[0] == '~';
        Str re         = str_sub(v, neg, v.n);
        const bool any = str_ends(re, S("/i"));
        if (re.n > 2 && re.p[0] == '/' && (any || re.p[re.n - 1] == '/') &&
            !(m->value_re = filter_regex_add(f, str_sub(re, 1, re.n - 1 - any), any)))
            return false;
    }
    m->value = v.n ? filter_pool_add(f, v, false) : 0;
    vec_push(&f->more, *m);
    d->r.more = (u32)f->more.n - 1;
    f->acts |= d->r.kind != K_BLOCK;
    return true;
}

/**
 * Take the anchors and the stars at the ends off a pattern.
 * @param s (Str)
 * @param flags (u16*) gets what the anchors mean
 * @return (Str)
 */
static Str anchors_parse(Str s, u16* flags) {
    if (str_starts(s, S("||"))) {
        *flags |= R_HOST;
        s = str_sub(s, 2, s.n);
    } else if (str_starts(s, S("|"))) {
        *flags |= R_START;
        s = str_sub(s, 1, s.n);
    }
    if (s.n && s.p[s.n - 1] == '|') {
        *flags |= R_END;
        s.n--;
    }
    if (s.n && s.p[0] == '*')
        *flags &= (u16) ~(R_HOST | R_START);
    if (s.n && s.p[s.n - 1] == '*')
        *flags &= (u16)~R_END;
    while (s.n && s.p[0] == '*')
        s = str_sub(s, 1, s.n);
    while (s.n && s.p[s.n - 1] == '*')
        s.n--;
    if (str_find_ch(s, '*') < 0 && str_find_ch(s, '^') < 0)
        *flags |= R_PLAIN;
    return s;
}

/**
 * Find the $ in front of the options of a rule.
 * @param s (Str)
 * @return (size_t) where the options start; 0 when there are none
 */
static size_t options_start(Str s) {
    size_t from = 0;
    if (s.n && s.p[0] == '/')
        for (size_t i = 1; i < s.n; i++)
            if (s.p[i] == '/' && s.p[i - 1] != '\\' && (i + 1 == s.n || s.p[i + 1] == '$'))
                from = i + 1;
    const ptrdiff_t replaces = str_find(s, S("replace="));
    const bool option        = replaces > 0 && strchr("$,", s.p[replaces - 1]);
    for (size_t d = option ? (size_t)replaces : s.n; d-- > from;) {
        if (s.p[d] != '$' || d + 1 >= s.n)
            continue;
        const char c = s.p[d + 1];
        if (ch_alpha(c) || ch_digit(c) || c == '~' || c == '_') {
            if (from && s.p[from] == '$' && d != from)
                continue;
            return d + 1;
        }
    }
    return 0;
}

/**
 * Compile the pattern of a rule.
 * @param f (Filters*)
 * @param s (Str)
 * @param d (Draft*)
 * @return (bool) false when it cannot be used
 */
static bool pattern_add(Filters* f, Str s, Draft* d) {
    NetRule* r = &d->r;
    if (s.n > 2 && s.p[0] == '/' && s.p[s.n - 1] == '/') {
        s = str_sub(s, 1, s.n - 1);
        if (s.n > PATTERN_MAX || !(d->more.re = filter_regex_add(f, s, !(r->flags & R_CASE))))
            return false;
        r->flags |= R_REGEX;
    } else
        s = anchors_parse(s, &r->flags);

    const bool held = r->dom || d->more.to || d->more.deny || d->r.kind != K_BLOCK;
    if (s.n > PATTERN_MAX || (s.n < 3 && !held))
        return false;
    r->pat = filter_pool_add(f, s, !(r->flags & (R_CASE | R_REGEX)));
    r->len = (u16)s.n;
    return true;
}

/**
 * Compile a network rule, unless it could never apply here or is of a kind we do not know.
 * @param f (Filters*)
 * @param s (Str) one line
 * @return (bool)
 */
bool filter_network_add(Filters* f, Str s) {
    Draft d = {0};
    if (str_starts(s, S("@@"))) {
        d.r.flags = R_EXCEPT;
        s         = str_sub(s, 2, s.n);
    }
    const size_t doms = f->doms.n, at = options_start(s);
    bool ok = !at || options_parse(f, str_sub(s, at, s.n), &d);
    if (at)
        s = str_sub(s, 0, at - 1);
    if (ok)
        types_set(&d);
    ok = ok && d.r.types && (d.r.flags & (R_FIRST | R_THIRD)) != (R_FIRST | R_THIRD) &&
         pattern_add(f, s, &d) && more_add(f, &d);
    if (!ok) {
        f->doms.n = doms;
        return false;
    }
    if (!d.bad)
        vec_push(&f->rules, d.r);
    else if (f->bad.n < BADFILTERS_MAX)
        vec_push(&f->bad, d.r);
    return true;
}

/**
 * Compile one line of a list.
 * @param f (Filters*)
 * @param s (Str) trimmed and not empty
 * @return (bool) it was a rule that we know
 */
static bool line_add(Filters* f, Str s) {
    size_t at, len;
    if (s.p[0] == '!' || (s.p[0] == '[' && s.p[s.n - 1] == ']') || str_starts(s, S("# ")))
        return false;
    char kind = filter_hide_marker(s, &at, &len);
    if (kind == 'x')
        return false;
    if (kind)
        return filter_hide_add(f, str_sub(s, 0, at), str_sub(s, at + len, s.n), kind);
    ptrdiff_t gap = str_find_ch(s, ' ');
    if (gap >= 0 && str_find(str_sub(s, 0, (size_t)gap), S("csp=")) < 0 &&
        str_find(str_sub(s, 0, (size_t)gap), S("permissions=")) < 0 &&
        str_find(str_sub(s, 0, (size_t)gap), S("replace=")) < 0)
        return false;
    return filter_network_add(f, s);
}

/**
 * Make an empty set of rules.
 * @return (Filters*)
 */
Filters* filters_new(void) {
    Filters* f = xcalloc(1, sizeof *f);
    vec_push(&f->doms, 0u);
    vec_push(&f->more, (NetMore){0});
    vec_push(&f->regs, (FilterRegex){0});
    vec_push(&f->pool, '\0');
    return f;
}

/**
 * Free a set of rules; NULL is allowed.
 * @param f (Filters*)
 * @return (void)
 */
void filters_free(Filters* f) {
    if (!f)
        return;
    for (size_t i = 1; i < f->regs.n; i++)
        re_free(f->regs.p[i].re);
    vec_free(&f->regs);
    vec_free(&f->more);
    vec_free(&f->pool);
    vec_free(&f->doms);
    vec_free(&f->rules);
    vec_free(&f->bad);
    vec_free(&f->hide);
    free(f->heads);
    free(f);
}

/**
 * Tell what a word in a condition stands for: the browsers and blockers that lists tell apart are
 * others, and only what is done here is claimed.
 * @param word (Str)
 * @return (bool)
 */
static bool word_holds(Str word) {
    return str_eq(word, S("true")) || str_eq(word, S("ext_ublock")) ||
           str_eq(word, S("cap_user_stylesheet"));
}

static bool either_holds(Str* s, int deep);

/**
 * Evaluate one part of a condition: a word, its opposite or a group.
 * @param s (Str*) goes on behind it
 * @param deep (int)
 * @return (bool)
 */
static bool part_holds(Str* s, int deep) {
    *s = str_trim(*s);
    if (!s->n || deep > NESTED_MAX)
        return false;
    const char c = s->p[0];
    if (c == '!' || c == '(') {
        *s         = str_sub(*s, 1, s->n);
        bool holds = c == '!' ? !part_holds(s, deep + 1) : either_holds(s, deep + 1);
        *s         = str_trim(*s);
        if (c == '(' && s->n && s->p[0] == ')')
            *s = str_sub(*s, 1, s->n);
        return holds;
    }
    size_t n = 0;
    while (n < s->n && (ch_alpha(s->p[n]) || ch_digit(s->p[n]) || s->p[n] == '_'))
        n++;
    const bool holds = word_holds(str_sub(*s, 0, n));
    *s               = str_sub(*s, n, s->n);
    return holds;
}

/**
 * Evaluate a condition of parts joined by && and ||, from the left.
 * @param s (Str*) goes on behind it
 * @param deep (int)
 * @return (bool)
 */
static bool either_holds(Str* s, int deep) {
    bool any = false, all = part_holds(s, deep);
    for (;;) {
        *s              = str_trim(*s);
        const bool both = str_starts(*s, S("&&"));
        if (!both && !str_starts(*s, S("||")))
            return any || all;
        *s = str_sub(*s, 2, s->n);
        if (both) {
            const bool next = part_holds(s, deep);
            all             = all && next;
        } else {
            any = any || all;
            all = part_holds(s, deep);
        }
    }
}

/**
 * Follow the lines that say which programs a part of a list is for.
 * @param line (Str) begins with "!#"
 * @param off (u32*) a bit for each part around this line, the lowest for the innermost: skipped
 * @param deep (int*)
 * @return (void)
 */
static void condition_line(Str line, u32* off, int* deep) {
    if (str_starts(line, S("!#if"))) {
        Str cond = str_sub(line, 4, line.n);
        *off     = *off << 1 | !(*deep < NESTED_MAX && either_holds(&cond, 0));
        ++*deep;
    } else if (*deep && str_starts(line, S("!#else")))
        *off ^= 1;
    else if (*deep && str_starts(line, S("!#endif"))) {
        *off >>= 1;
        --*deep;
    }
}

/**
 * Say whether the lists that are added next may use what only a careful maker should: rules that
 * set any value or press buttons.
 * @param f (Filters*)
 * @param on (bool)
 * @return (void)
 */
void filters_trust(Filters* f, bool on) { f->trusted = on; }

/**
 * Drop from the lists that are added next what could consent to something.
 * @param f (Filters*)
 * @param on (bool)
 * @return (void)
 */
void filters_refuse(Filters* f, bool on) { f->refuses = on; }

/**
 * Add the rules of a list and return how many were understood.
 * @param f (Filters*) before filters_build
 * @param text (Str)
 * @return (size_t)
 */
size_t filters_add(Filters* f, Str text) {
    size_t n = 0;
    u32 off  = 0;
    int deep = 0;
    Str line;
    while (filter_next_part(&text, '\n', &line) && f->pool.n < POOL_MAX) {
        line = str_trim(line);
        if (str_starts(line, S("!#")))
            condition_line(line, &off, &deep);
        else if (line.n && !off)
            n += line_add(f, line);
    }
    return n;
}

/**
 * Tell whether a rule about requests works by itself.
 * @param rule (Str)
 * @return (bool)
 */
static bool network_works(Str rule) {
    Filters* f    = filters_new();
    const bool is = filter_network_add(f, rule);
    filters_free(f);
    return is;
}

/**
 * Find what is wrong with a rule about requests: an option, else the pattern.
 * @param s (Str) one that is not understood, without the @@ of exceptions
 * @param part (Str*) gets the option
 * @return (FilterFault)
 */
static FilterFault network_fault(Str s, Str* part) {
    const size_t at = options_start(s);
    Str opts        = at ? str_sub(s, at, s.n) : (Str){0};
    while (next_option(&opts, part)) {
        Buf alone = {0};
        buf_printf(&alone, "||a.example^$" STR_FMT, STR_ARG(*part));
        const bool works = network_works(buf_str(&alone));
        buf_free(&alone);
        if (!works)
            return FAULT_OPTION;
    }
    *part = (Str){0};
    if (at)
        s = str_sub(s, 0, at - 1);
    if (s.n > 2 && s.p[0] == '/' && s.p[s.n - 1] == '/')
        return FAULT_REGEX;
    if (str_find_ch(s, ' ') >= 0)
        return FAULT_SPACE;
    u16 flags;
    return anchors_parse(s, &flags).n < 3 ? FAULT_SHORT : FAULT_KIND;
}

/**
 * Tell what is wrong with a line of a list.
 * @param line (Str)
 * @param part (Str*) gets the option that is not understood, a part of line; else empty
 * @return (FilterFault) FAULT_NONE also for remarks and empty lines
 */
FilterFault filter_fault(Str line, Str* part) {
    size_t at = 0, len = 0;
    *part = (Str){0};
    line  = str_trim(line);
    if (!line.n || line.p[0] == '!' || str_starts(line, S("# ")) ||
        (line.p[0] == '[' && line.p[line.n - 1] == ']'))
        return FAULT_NONE;
    Filters* f      = filters_new();
    const bool ok   = line_add(f, line);
    const char kind = filter_hide_marker(line, &at, &len);
    const Str what  = str_trim(str_sub(line, at + len, line.n));

    const bool here = kind && !ok && kind != 'x' && filter_hide_add(f, S("a.example"), what, kind);
    filters_free(f);
    if (!kind)
        return ok ? FAULT_NONE
                  : network_fault(str_sub(line, str_starts(line, S("@@")) * 2, line.n), part);
    if (ok && kind == '#' && !filter_procedural(what)) {
        Selector* x = selector_parse(what, false, false);
        selector_free(x);
        return x ? FAULT_NONE : FAULT_SELECTOR;
    }
    if (ok)
        return FAULT_NONE;
    if (here)
        return FAULT_SITE;
    return kind == 'x' || !what.n || what.p[0] == '+' || what.p[0] == '^' ? FAULT_KIND
                                                                          : FAULT_SELECTOR;
}
