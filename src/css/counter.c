#include "engine.h"
#include "../../include/unicode.h"
#include "counter_tab.h"
#include <math.h>

enum { MAX_CHAIN = 16, MAX_PARTS = 120, MAX_BYTES = 1 << 16 };

enum {
    SYS_CYCLIC,
    SYS_NUMERIC,
    SYS_ALPHABETIC,
    SYS_SYMBOLIC,
    SYS_ADDITIVE,
    SYS_FIXED,
    SYS_CHINESE,
    SYS_ETHIOPIC
};

typedef struct Style {
    const Rule* r[MAX_CHAIN + 1];
    int n;
} Style;

/**
 * The predefined styles as rules, with the values their descriptors would have as an @counter-style
 * sheet.
 * @param a (Arena*)
 * @param z (const char*)
 * @return (const Val*)
 */
static const Val* text_val(Arena* a, const char* z) {
    Val* v = arena_new(a, Val);
    v->t   = VT_STR;
    v->s   = z;
    v->n   = (u32)strlen(z);
    return v;
}

/**
 * Make a two-item sequence value, the shape of a descriptor such as `pad: 3 "0"`.
 * @param a (Arena*)
 * @param x (const Val*)
 * @param y (const Val*)
 * @return (const Val*)
 */
static const Val* pair(Arena* a, const Val* x, const Val* y) {
    return val_new_list(a, VT_SEQ, 0, (const Val*[]){x, y}, 2);
}

/**
 * Make one end of a range descriptor; CTR_INF becomes the keyword `infinite`.
 * @param a (Arena*)
 * @param v (i32)
 * @return (const Val*)
 */
static const Val* bound(Arena* a, i32 v) {
    return v == CTR_INF ? val_new_kw(a, KW_infinite) : val_new_num(a, v);
}

/**
 * Append a descriptor to a rule as if it had been parsed.
 * @param r (Rule*)
 * @param name (const char*)
 * @param v (const Val*)
 * @return (void)
 */
static void add_desc(Rule* r, const char* name, const Val* v) {
    vec_push(&r->decls->d, (Decl){.prop = PROP_CUSTOM, .custom = atom(str_c(name)), .v = v});
}

/**
 * Append the @counter-style rule for one row of the predefined table to a sheet.
 * @param s (Sheet*)
 * @param c (const CounterDef*)
 * @return (void)
 */
static void add_predefined(Sheet* s, const CounterDef* c) {
    Arena* a          = &s->a;
    Rule* r           = arena_new(a, Rule);
    r->type           = RULE_COUNTER_STYLE;
    r->sheet          = s;
    r->name           = atom(str_c(c->name));
    r->decls          = decls_new(a, (Str){"", 0}, 0);
    r->decls->rule    = r;
    r->decls->kind    = RULE_COUNTER_STYLE;
    VEC(const Val*) v = {0};
    const Val* kw     = val_new_kw(a, c->system);
    add_desc(r, "system", c->extends ? pair(a, kw, text_val(a, c->extends)) : kw);
    if (c->ranged) {
        const Val* b =
            val_new_list(a, VT_LIST, 0, (const Val*[]){bound(a, c->from), bound(a, c->to)}, 2);
        add_desc(r, "range", val_new_list(a, VT_COMMA, 0, &b, 1));
    }
    if (c->symbols) {
        for (const char* const* z = c->symbols; *z; z++)
            vec_push(&v, text_val(a, *z));
        add_desc(r, "symbols", val_new_list(a, VT_LIST, 0, v.p, (int)v.n));
        v.n = 0;
    }
    if (c->additive) {
        for (const CounterWeight* w = c->additive; w->symbol; w++)
            vec_push(&v, pair(a, val_new_num(a, w->value), text_val(a, w->symbol)));
        add_desc(r, "additive-symbols", val_new_list(a, VT_COMMA, 0, v.p, (int)v.n));
    }
    if (c->pad_symbol)
        add_desc(r, "pad", pair(a, val_new_num(a, c->pad), text_val(a, c->pad_symbol)));
    if (c->negative)
        add_desc(r, "negative", text_val(a, c->negative));
    if (c->suffix)
        add_desc(r, "suffix", text_val(a, c->suffix));
    if (c->fallback)
        add_desc(r, "fallback", text_val(a, c->fallback));
    vec_free(&v);
    vec_push(&s->root.kids, r);
}

/**
 * Return the sheet of predefined counter styles, built on first use and kept for good.
 * @return (const Sheet*)
 */
static const Sheet* predefined(void) {
    static Sheet* s;
    if (!s) {
        Sheet* made = sheet_new(ORIGIN_UA, false);
        for (int i = 0; i < css_ncounter_defs; i++)
            add_predefined(made, &css_counter_defs[i]);
        s = made;
    }
    return s;
}

/**
 * Return a NUM or CALC value rounded to an integer and clamped to the range of i32.
 * @param v (const Val*)
 * @return (i64)
 */
i64 val_int(const Val* v) {
    f64 x = 0;
    if (v->t == VT_CALC) {
        UnitEnv u   = {.font = style_initial(), .root_size = 16};
        CalcEnv env = unit_env(&u);
        if (!calc_eval(v->calc, &env, &x))
            x = 0;
    } else
        x = v->num;
    return (i64)CLAMP(floor(x + 0.5), -2147483648.0, 2147483647.0);
}

/**
 * Return the text of a symbol, a string or identifier; empty for any other value.
 * @param v (const Val*)
 * @return (Str)
 */
static Str sym(const Val* v) {
    return v->t == VT_STR || v->t == VT_IDENT ? val_str(v)
           : v->t == VT_KW                    ? kw_str(v->kw)
                                              : (Str){0};
}

/**
 * Return the number of items of a list value: 1 for a single value, 0 for NULL.
 * @param v (const Val*)
 * @return (u32)
 */
static u32 count(const Val* v) { return !v ? 0 : v->t == VT_LIST || v->t == VT_COMMA ? v->n : 1; }

/**
 * Return item `i` of a list value; a single value is its own only item.
 * @param v (const Val*)
 * @param i (u32)
 * @return (const Val*)
 */
static const Val* item(const Val* v, u32 i) {
    return v->t == VT_LIST || v->t == VT_COMMA ? v->v[i] : v;
}

/**
 * Return the name in `system: extends <name>`, or NULL for every other system.
 * @param r (const Rule*)
 * @return (const Val*)
 */
static const Val* extended(const Rule* r) {
    const Val* v = rule_desc(r, S("system"));
    return v && v->t == VT_SEQ && val_kw(v->v[0], KW_extends) ? v->v[1] : NULL;
}

/**
 * A rule whose symbols do not fit its system defines nothing.
 * @param r (const Rule*)
 * @return (bool)
 */
static bool defines(const Rule* r) {
    const Val *sys = rule_desc(r, S("system")), *add = rule_desc(r, S("additive-symbols"));
    u32 n = count(rule_desc(r, S("symbols")));
    if (extended(r))
        return !n && !add;
    u16 k = !sys ? KW_symbolic : sys->t == VT_KW ? sys->kw : sys->v[0]->kw;
    if (k == KW_additive)
        return add != NULL;
    return n >= (k == KW_alphabetic || k == KW_numeric ? 2u : 1u);
}

/**
 * Find the valid @counter-style rule that wins in the tree of a host (NULL: the document).
 * @param se (StyleEngine*)
 * @param host (Element*)
 * @param name (Atom)
 * @return (const Rule*)
 */
static const Rule* in_tree(StyleEngine* se, Element* host, Atom name) {
    const TreeStyles* t   = tree_at(se, host);
    const NamedRule* best = NULL;
    if (t && t->ix)
        for (size_t i = 0; i < t->ix->counters.n; i++) {
            const NamedRule* r = &t->ix->counters.p[i];
            if (r->rule->name == name && (!best || r->layer >= best->layer) && defines(r->rule))
                best = r;
        }
    return best ? best->rule : NULL;
}

/**
 * Find a predefined counter style, following CSS Lists aliases; NULL when unknown.
 * @param name (Str)
 * @return (const Rule*)
 */
static const Rule* built_in(Str name) {
    static const char* const alias[][2] = {
        {"japanese", "japanese-informal"},         {"korean-hangul", "korean-hangul-formal"},
        {"korean-hanja", "korean-hanja-informal"}, {"simp-chinese", "simp-chinese-informal"},
        {"trad-chinese", "trad-chinese-informal"}, {"cjk-ideographic", "trad-chinese-informal"}};
    for (size_t i = 0; i < ARRAY_LEN(alias); i++)
        if (str_ieq(name, str_c(alias[i][0])))
            name = str_c(alias[i][1]);
    const Sheet* s = predefined();
    for (size_t i = 0; i < s->root.kids.n; i++)
        if (str_ieq(atom_str(s->root.kids.p[i]->name), name))
            return s->root.kids.p[i];
    return NULL;
}

/**
 * Names the specification defines are lowercased where they are written; an author's own keep their
 * case.
 * @param s (Str)
 * @return (Atom)
 */
Atom counter_name(Str s) {
    const Rule* r = built_in(s);
    return !r ? atom(s) : str_ieq(atom_str(r->name), s) ? r->name : atom_lower(s);
}

/**
 * Find a counter style by tree-scoped lookup from element `e` outwards, then the built-in ones.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param name (Atom)
 * @return (const Rule*)
 */
static const Rule* find(StyleEngine* se, Element* e, Atom name) {
    const Rule* r = e && e->shadow ? in_tree(se, e, name) : NULL;

    for (Element* x = e; !r && x;) {
        Element* h = host_of(node_root(&x->n));
        if (!h)
            break;
        r = in_tree(se, h, name);
        x = h;
    }
    if (!r)
        r = in_tree(se, NULL, name);
    return r ? r : built_in(atom_str(name));
}

/**
 * Collect a counter style and the ones it extends; unknown names and cycles end in decimal.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param name (Atom)
 * @param st (Style*)
 * @return (void)
 */
static void resolve(StyleEngine* se, Element* e, Atom name, Style* st) {
    st->n = 0;
    for (;;) {
        const Rule* r = find(se, e, name);
        if (!r || st->n == MAX_CHAIN)
            r = built_in(S("decimal"));
        for (int i = 0; i < st->n; i++)
            if (st->r[i] == r) {
                st->n = i + 1;
                r     = built_in(S("decimal"));
                break;
            }
        st->r[st->n++] = r;
        const Val* x   = extended(r);
        if (!x || st->n > MAX_CHAIN)
            return;
        name = counter_name(sym(x));
    }
}

/**
 * Return a descriptor from the first style of an extends chain that has it, or NULL.
 * @param st (const Style*)
 * @param name (const char*)
 * @return (const Val*)
 */
static const Val* desc(const Style* st, const char* name) {
    for (int i = 0; i < st->n; i++) {
        const Val* v = rule_desc(st->r[i], str_c(name));
        if (v)
            return v;
    }
    return NULL;
}

/**
 * Report whether a rule is one of the predefined styles whose name starts with `prefix`.
 * @param r (const Rule*)
 * @param prefix (const char*)
 * @return (bool)
 */
static bool is_builtin(const Rule* r, const char* prefix) {
    return r->sheet == predefined() && str_starts(atom_str(r->name), str_c(prefix));
}

/**
 * Append 0 to 9999 in Chinese longhand, formal or informal by the name of the rule.
 * @param r (const Rule*)
 * @param v (i64)
 * @param b (Buf*)
 * @return (void)
 */
static void chinese(const Rule* r, i64 v, Buf* b) {
    static const char *const digits[4]       = {"零一二三四五六七八九", "零壹贰叁肆伍陆柒捌玖",
                                                "零一二三四五六七八九", "零壹貳參肆伍陸柒捌玖"},
                             *const marks[2] = {"十百千", "拾佰仟"};
    bool trad                                = str_starts(atom_str(r->name), S("trad")),
         formal                              = !str_ends(atom_str(r->name), S("informal"));
    const char *d = digits[trad * 2 + formal], *m = marks[formal];
    if (!v) {
        buf_put(b, d, 3);
        return;
    }
    bool zero = false, any = false;
    for (int p = 3, w = 1000; p >= 0; p--, w /= 10) {
        int x = (int)(v / w % 10);
        if (!x) {
            zero = any;
            continue;
        }
        if (zero)
            buf_put(b, d, 3);
        zero = false;
        if (!(!formal && p == 1 && v < 20))
            buf_put(b, d + x * 3, 3);
        if (p)
            buf_put(b, m + (p - 1) * 3, 3);
        any = true;
    }
}

/**
 * Append a positive number in the ethiopic-numeric system of CSS Counter Styles 3.
 * @param v (i64)
 * @param b (Buf*)
 * @return (void)
 */
static void ethiopic(i64 v, Buf* b) {
    if (v == 1) {
        buf_puts(b, S("\xE1\x8D\xA9"));
        return;
    }
    int g[8], n = 0;
    for (i64 x = v; x; x /= 100)
        g[n++] = (int)(x % 100);
    for (int i = n - 1; i >= 0; i--) {
        if (g[i] && !(g[i] == 1 && (i == n - 1 || i & 1))) {
            if (g[i] / 10)
                buf_put_cp(b, 0x1371 + (u32)(g[i] / 10));
            if (g[i] % 10)
                buf_put_cp(b, 0x1368 + (u32)(g[i] % 10));
        }
        if (i & 1) {
            if (g[i])
                buf_put_cp(b, 0x137B);
        } else if (i)
            buf_put_cp(b, 0x137C);
    }
}

/**
 * Count grapheme clusters for `pad`, stopping just past MAX_PARTS.
 * @param s (Str)
 * @return (size_t)
 */
static size_t graphemes(Str s) {
    size_t n = 0;
    for (size_t i = 0; i < s.n && n <= MAX_PARTS; i = uc_next_grapheme(s, i))
        n++;
    return n;
}

/**
 * Where a disclosure triangle points, 0 right 1 down 2 left 3 up: closed along the line, open along
 * the block axis.
 * @param cs (const ComputedStyle*)
 * @param open (bool)
 * @return (int)
 */
static int arrow(const ComputedStyle* cs, bool open) {
    int wm = cs ? cs->writing_mode : 0;
    if (open)
        return wm == 0 ? 1 : wm == 1 ? 2 : 0;
    return (wm ? 1 : 0) + (cs && cs->direction == 1 ? 2 : 0);
}

/**
 * Return the algorithm SYS_* of a counter style; some built-in ones have their own.
 * @param st (const Style*)
 * @return (int)
 */
static int system_of(const Style* st) {
    const Rule *base = st->r[st->n - 1], *algo = st->n > 1 ? st->r[st->n - 2] : base;
    if (is_builtin(algo, "ethiopic"))
        return SYS_ETHIOPIC;
    if (is_builtin(algo, "simp-") || is_builtin(algo, "trad-"))
        return SYS_CHINESE;
    const Val* sys = rule_desc(base, S("system"));
    switch (!sys ? KW_symbolic : sys->t == VT_KW ? sys->kw : sys->v[0]->kw) {
    case KW_cyclic:
        return SYS_CYCLIC;
    case KW_numeric:
        return SYS_NUMERIC;
    case KW_alphabetic:
        return SYS_ALPHABETIC;
    case KW_additive:
        return SYS_ADDITIVE;
    case KW_fixed:
        return SYS_FIXED;
    default:
        return SYS_SYMBOLIC;
    }
}

/**
 * Report whether a value is in the range of a counter style, by default that of its algorithm.
 * @param st (const Style*)
 * @param s (int)
 * @param value (i64)
 * @return (bool)
 */
static bool in_range(const Style* st, int s, i64 value) {
    const Val* range = desc(st, "range");
    if (!range || range->t == VT_KW)
        return s == SYS_ALPHABETIC || s == SYS_SYMBOLIC ? value >= 1
               : s == SYS_ADDITIVE                      ? value >= 0
                                                        : true;
    for (u32 i = 0; i < count(range); i++) {
        const Val* r = item(range, i);
        if ((r->v[0]->t == VT_KW || value >= val_int(r->v[0])) &&
            (r->v[1]->t == VT_KW || value <= val_int(r->v[1])))
            return true;
    }
    return false;
}

/**
 * Append a value in positional digits; false when an alphabetic system has none for it.
 * @param syms (const Val*)
 * @param s (int)
 * @param v (i64)
 * @param b (Buf*)
 * @return (bool)
 */
static bool positional(const Val* syms, int s, i64 v, Buf* b) {
    u32 d[40];
    int nd      = 0;
    const i64 n = count(syms);
    if (s == SYS_ALPHABETIC) {
        if (!v)
            return false;
        for (; v; v /= n) {
            v--;
            d[nd++] = (u32)(v % n);
        }
    } else
        do
            d[nd++] = (u32)(v % n);
        while ((v /= n));
    while (nd)
        buf_puts(b, sym(item(syms, d[--nd])));
    return true;
}

/**
 * Append a value as a sum of weighted symbols; false when they cannot add up to it.
 * @param add (const Val*)
 * @param v (i64)
 * @param b (Buf*)
 * @return (bool)
 */
static bool additive(const Val* add, i64 v, Buf* b) {
    i64 parts = 0;
    bool zero = !v;
    for (u32 i = 0; i < count(add); i++) {
        const Val* a = item(add, i);
        i64 w = val_int(a->v[0]), reps = w ? v / w : zero;
        Str x = sym(a->v[1]);
        if ((parts += reps) > MAX_PARTS || b->n + (u64)reps * x.n > MAX_BYTES)
            return false;
        for (i64 j = 0; j < reps; j++)
            buf_puts(b, x);
        if (!w && zero)
            return true;
        v -= reps * w;
        if (!v && !zero)
            return true;
    }
    return false;
}

/**
 * Append a value without its sign by the algorithm `s`; false when it cannot represent it.
 * @param st (const Style*)
 * @param s (int)
 * @param v (i64)
 * @param cs (const ComputedStyle*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_magnitude(const Style* st, int s, i64 v, const ComputedStyle* cs, Buf* b) {
    const Rule *base = st->r[st->n - 1], *algo = st->n > 1 ? st->r[st->n - 2] : base;
    const Val* syms = rule_desc(base, S("symbols"));
    const i64 n     = count(syms);
    switch (s) {
    case SYS_CYCLIC:
        if (is_builtin(base, "disclosure-")) {
            static const u16 tri[4] = {0x25B8, 0x25BE, 0x25C2, 0x25B4};
            buf_put_cp(b, tri[arrow(cs, is_builtin(base, "disclosure-open"))]);
        } else
            buf_puts(b, sym(item(syms, (u32)(((v - 1) % n + n) % n))));
        return true;
    case SYS_FIXED: {
        const Val* sys = rule_desc(base, S("system"));
        i64 first      = sys->t == VT_SEQ && sys->v[1] ? val_int(sys->v[1]) : 1;
        if (v < first || v - first >= n)
            return false;
        buf_puts(b, sym(item(syms, (u32)(v - first))));
        return true;
    }
    case SYS_NUMERIC:
    case SYS_ALPHABETIC:
        return positional(syms, s, v, b);
    case SYS_SYMBOLIC: {
        i64 reps = (v + n - 1) / n;
        Str x    = v ? sym(item(syms, (u32)((v - 1) % n))) : (Str){0};
        if (!v || reps > MAX_PARTS || (u64)reps * x.n > MAX_BYTES)
            return false;
        for (i64 i = 0; i < reps; i++)
            buf_puts(b, x);
        return true;
    }
    case SYS_ADDITIVE:
        return additive(rule_desc(base, S("additive-symbols")), v, b);
    case SYS_CHINESE:
        if (v > 9999)
            return false;
        chinese(algo, v, b);
        return true;
    case SYS_ETHIOPIC:
        if (v < 1)
            return false;
        ethiopic(v, b);
        return true;
    default:
        return true;
    }
}

/**
 * Append a representation with its sign, padded as the style asks; false when that is too long.
 * @param st (const Style*)
 * @param body (Str)
 * @param neg (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool put_padded(const Style* st, Str body, bool neg, Buf* out) {
    const Val *ng = desc(st, "negative"), *pad = desc(st, "pad");
    Str before = !neg ? (Str){0}
                 : ng ? sym(item(ng, 0))
                      : S("-"),
        after  = neg && count(ng) > 1 ? sym(item(ng, 1)) : (Str){0};
    i64 want   = 0;
    Str x      = {0};
    if (pad) {
        want = val_int(pad->v[0]) - (i64)(graphemes(body) + graphemes(before) + graphemes(after));
        x    = sym(pad->v[1]);
    }
    if (want > MAX_PARTS || (want > 0 && (u64)want * x.n > MAX_BYTES))
        return false;
    buf_puts(out, before);
    for (i64 i = 0; i < want; i++)
        buf_puts(out, x);
    buf_puts(out, body);
    buf_puts(out, after);
    return true;
}

/**
 * Append a value in a counter style; false, with nothing added, when the style cannot show it.
 * @param st (const Style*)
 * @param value (i64)
 * @param cs (const ComputedStyle*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool represent(const Style* st, i64 value, const ComputedStyle* cs, Buf* out) {
    int s = system_of(st);
    if (!in_range(st, s, value))
        return false;
    bool neg = value < 0 && s != SYS_CYCLIC && s != SYS_FIXED;
    Buf b    = {0};
    bool ok =
        put_magnitude(st, s, neg ? -value : value, cs, &b) && put_padded(st, buf_str(&b), neg, out);
    buf_free(&b);
    return ok;
}

/**
 * Append a counter's text in the named style, with prefix and suffix when it is a marker.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param name (Atom)
 * @param value (i32)
 * @param marker (bool)
 * @param out (Buf*)
 * @return (void)
 */
void style_counter(StyleEngine* se, Element* e, Atom name, i32 value, bool marker, Buf* out) {
    if (!name || name == ATOM("none"))
        return;
    if (name == ATOM("decimal")) {
        css_put_num(out, value);
        if (marker)
            buf_puts(out, S(". "));
        return;
    }
    Style first, st;
    resolve(se, e, name, &first);
    const Val *prefix = marker ? desc(&first, "prefix") : NULL,
              *suffix = marker ? desc(&first, "suffix") : NULL;
    if (prefix)
        buf_puts(out, sym(prefix));
    const ComputedStyle* cs = e ? e->style : NULL;
    st                      = first;
    for (int i = 0;; i++) {
        if (represent(&st, value, cs, out))
            break;
        const Val* f = i < MAX_CHAIN ? desc(&st, "fallback") : NULL;
        resolve(se, e, f ? counter_name(sym(f)) : ATOM("decimal"), &st);
    }
    if (marker)
        buf_puts(out, suffix ? sym(suffix) : S(". "));
}
