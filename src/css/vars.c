#include "css_int.h"
#include <math.h>

enum { MAX_SUBST_DEPTH = 200, MAX_SUBST_BYTES = 1 << 20 };

/**
 * Report whether a token type opens a block.
 * @param t (u8)
 * @return (bool)
 */
static bool is_open(u8 t) {
    return t == TK_FUNC || t == TK_LPAREN || t == TK_LBRACK || t == TK_LBRACE;
}

/**
 * Finds the first top-level comma in [i, e).
 * @param t (const Tok*)
 * @param i (int)
 * @param e (int)
 * @return (int)
 */
static int find_comma(const Tok* t, int i, int e) {
    for (; i < e; i++) {
        if (is_open(t[i].type))
            i = (int)MIN(t[i].match, (u32)e);
        else if (t[i].type == TK_COMMA)
            return i;
    }
    return e;
}

/**
 * An argument that may stand in braces: narrows [i, e) to the contents. false: empty, or braces
 * next to something else.
 * @param t (const Tok*)
 * @param i (int*)
 * @param e (int*)
 * @return (bool)
 */
static bool unwrap(const Tok* t, int* i, int* e) {
    if (*i < *e && t[*i].type == TK_LBRACE) {
        if ((int)t[*i].match + 1 != *e)
            return false;
        ++*i;
        --*e;
    } else
        for (int k = *i; k < *e; k++) {
            if (t[k].type == TK_LBRACE)
                return false;
            if (is_open(t[k].type))
                k = (int)MIN(t[k].match, (u32)*e);
        }
    return *i < *e;
}

/**
 * Return the index of the next token of a type outside nested blocks, or `e`.
 * @param t (const Tok*)
 * @param i (int)
 * @param e (int)
 * @param type (u8)
 * @return (int)
 */
static int find_type(const Tok* t, int i, int e, u8 type) {
    for (; i < e; i++) {
        if (t[i].type == type)
            return i;
        if (is_open(t[i].type))
            i = (int)MIN(t[i].match, (u32)e);
    }
    return e;
}

/**
 * Report whether a token range contains var(), attr() or another substitution function.
 * @param t (const Tok*)
 * @param i (int)
 * @param e (int)
 * @return (bool)
 */
static bool has_subst(const Tok* t, int i, int e) {
    for (; i < e; i++)
        if (is_subst(&t[i]))
            return true;
    return false;
}

/**
 * Report whether the second argument of attr() is a valid type; `left` counts its tokens.
 * @param k (const Tok*)
 * @param left (int)
 * @return (bool)
 */
static bool attr_type_ok(const Tok* k, int left) {
    if (!left)
        return true;
    if (k->type == TK_FUNC && k->kw == KW_type)
        return true;
    return left == 1 && ((k->type == TK_IDENT &&
                          (unit_id(k->s) >= 0 || k->kw == KW_raw_string || k->kw == KW_number)) ||
                         (k->type == TK_DELIM && k->s.p[0] == '%'));
}

/**
 * Check the arguments of all substitution functions, as is done at parse time.
 * @param t (const Tok*)
 * @param n (int)
 * @return (bool)
 */
bool raw_syntax_ok(const Tok* t, int n) {
    for (int i = 0; i < n; i++) {
        if (!is_subst(&t[i]))
            continue;
        int e = (int)MIN(t[i].match, (u32)n), c = find_comma(t, i + 1, e), a = i + 1, z = c;
        if (t[i].kw == KW_if) {
            if (a >= e)
                return false;
            while (a < e) {
                z = find_type(t, a, e, TK_SEMI);
                if (find_type(t, a, z, TK_COLON) >= z || t[a].type == TK_COLON)
                    return false;
                a = z + 1;
            }
            continue;
        }
        if (!unwrap(t, &a, &z))
            return false;
        if (t[i].kw == KW_ident)
            continue;
        if (t[i].kw == KW_inherit && !has_subst(t, a, z) &&
            (z != a + 1 || t[a].type != TK_IDENT || t[a].s.n < 3 || !str_starts(t[a].s, S("--"))))
            return false;
        if (t[i].kw != KW_var && t[i].kw != KW_inherit && !has_subst(t, a, z)) {
            if (t[a].type != TK_IDENT)
                return false;
            if (t[i].kw == KW_env)
                for (int k = a + 1; k < z; k++)
                    if (t[k].type != TK_NUM || !(t[k].flags & TF_INT) || t[k].num < 0)
                        return false;
            if (t[i].kw == KW_attr && z > a + 1 &&
                (!attr_type_ok(&t[a + 1], z - a - 1) ||
                 (t[a + 1].type == TK_FUNC && (int)t[a + 1].match + 1 != z)))
                return false;
        }
        if (c + 1 < e && t[c + 1].type == TK_LBRACE && (int)t[c + 1].match + 1 != e)
            return false;
        for (int k = c + 1; k < e; k++) {
            if (is_open(t[k].type)) {
                k = (int)MIN(t[k].match, (u32)e);
                continue;
            }
            if (t[k].type == TK_SEMI || (t[k].type == TK_DELIM && t[k].s.p[0] == '!'))
                return false;
        }
    }
    return true;
}

/**
 * Find the slot of a name in one set, or the free one where it belongs.
 * @param s (const VarSet*)
 * @param name (Atom)
 * @return (VarEnt*)
 */
static VarEnt* slot(const VarSet* s, Atom name) {
    u32 h = name * 2654435761u >> 7;
    for (;; h++) {
        VarEnt* e = &s->ents[h & (s->cap - 1)];
        if (!e->name || e->name == name)
            return e;
    }
}

/**
 * Find a custom property in a set or those below it; NULL when it is not set.
 * @param s (const VarSet*)
 * @param name (Atom)
 * @return (const VarEnt*)
 */
const VarEnt* varset_find(const VarSet* s, Atom name) {
    for (; s; s = s->base)
        if (s->n) {
            const VarEnt* e = slot(s, name);
            if (e->name)
                return e;
        }
    return NULL;
}

/**
 * Call `each` for the name of every custom property that has a value in a style.
 * @param cs (const ComputedStyle*)
 * @param each (void (*)(void* ud, Str name))
 * @param ud (void*)
 * @return (void)
 */
void style_custom_names(const ComputedStyle* cs, void (*each)(void* ud, Str name), void* ud) {
    const VarSet* top = cs && cs->priv ? cs_priv(cs)->vars : NULL;
    for (const VarSet* s = top; s; s = s->base)
        for (u32 i = 0; i < s->cap; i++) {
            const VarEnt* e = &s->ents[i];
            if (e->name && varset_find(top, e->name) == e && e->v)
                each(ud, atom_str(e->name));
        }
}

/**
 * Grow a set to hold `n` entries in all.
 * @param s (VarSet*)
 * @param n (u32)
 * @return (void)
 */
static void varset_room(VarSet* s, u32 n) {
    if (n * 2 <= s->cap)
        return;
    VarSet g = {.cap = MAX(16u, s->cap * 2)};
    while (n * 2 > g.cap)
        g.cap *= 2;
    g.ents = xcalloc(g.cap, sizeof(VarEnt));
    for (u32 i = 0; i < s->cap; i++)
        if (s->ents[i].name)
            *slot(&g, s->ents[i].name) = s->ents[i];
    free(s->ents);
    s->ents = g.ents;
    s->cap  = g.cap;
}

/**
 * Set a custom property in the top set; NULL is the guaranteed-invalid value.
 * @param s (VarSet*)
 * @param name (Atom)
 * @param v (const VarVal*)
 * @return (void)
 */
static void varset_put(VarSet* s, Atom name, const VarVal* v) {
    varset_room(s, s->n + 1);
    VarEnt* e = slot(s, name);
    if (!e->name) {
        e->name = name;
        s->n++;
    }
    e->v = v;
}

/**
 * Drop a reference to a set, freeing it and then those below with their last one.
 * @param s (VarSet*)
 * @return (void)
 */
void varset_unref(VarSet* s) {
    while (s && --s->refs == 0) {
        VarSet* b = s->base;
        free(s->ents);
        arena_free(&s->a);
        free(s);
        s = b;
    }
}

/**
 * Report whether two custom property values are equal, taint included.
 * @param a (const VarVal*)
 * @param b (const VarVal*)
 * @return (bool)
 */
static bool val_same(const VarVal* a, const VarVal* b) {
    return a == b ||
           (a && b && a->hash == b->hash && a->tainted == b->tainted && str_eq(a->text, b->text));
}

/**
 * Report whether the entries of `a` down to `end` have the same values in `b`.
 * @param a (const VarSet*)
 * @param b (const VarSet*)
 * @param end (const VarSet*)
 * @return (bool)
 */
static bool covers(const VarSet* a, const VarSet* b, const VarSet* end) {
    for (const VarSet* s = a; s != end; s = s->base)
        for (u32 i = 0; i < s->cap; i++) {
            if (!s->ents[i].name)
                continue;
            const VarEnt *x = varset_find(a, s->ents[i].name), *y = varset_find(b, s->ents[i].name);
            if (!val_same(x->v, y ? y->v : NULL))
                return false;
        }
    return true;
}

/**
 * Report whether two sets give every custom property the same value.
 * @param a (const VarSet*)
 * @param b (const VarSet*)
 * @return (bool)
 */
bool varset_eq(const VarSet* a, const VarSet* b) {
    if (a == b)
        return true;
    const VarSet *x = a, *y = b;
    while (x && y && x != y)
        if (x->depth >= y->depth)
            x = x->base;
        else
            y = y->base;
    if (x != y)
        x = NULL;
    return covers(a, b, x) && covers(b, a, x);
}

/**
 * Two equal sets become one, so that comparing the styles below, which inherit it, is a matter of
 * pointers.
 * @param old (VarSet*)
 * @param now (VarSet**)
 * @return (void)
 */
void varset_unify(VarSet* old, VarSet** now) {
    if (!old || !*now || old == *now || !varset_eq(old, *now))
        return;
    old->refs++;
    varset_unref(*now);
    *now = old;
}

/**
 * Make a custom property value from a copy of the text.
 * @param a (Arena*)
 * @param text (Str)
 * @return (VarVal*)
 */
static VarVal* new_val(Arena* a, Str text) {
    VarVal* v = arena_new(a, VarVal);
    v->text   = arena_str(a, text);
    v->hash   = str_hash(text);
    return v;
}

/**
 * Copy a custom property value into arena `a`; NULL stays NULL.
 * @param a (Arena*)
 * @param v (const VarVal*)
 * @return (VarVal*)
 */
static VarVal* copy_val(Arena* a, const VarVal* v) {
    if (!v)
        return NULL;
    VarVal* r  = new_val(a, v->text);
    r->tainted = v->tainted;
    return r;
}

/**
 * Long inheritance chains would make lookups slow: merges the upper sets, down to one that is much
 * bigger than they are together. The thousand variables of a theme at the root stay where they are,
 * shared by everybody, and sizes that double keep the chain short.
 * @param s (VarSet*)
 * @return (VarSet*)
 */
static VarSet* flatten(VarSet* s) {
    VarSet *r = xcalloc(1, sizeof *r), *p = s;
    r->refs = 1;
    arena_start(&r->a, 480);
    for (u32 sum = 0; p && (p == s || p->n <= sum * 2); p = p->base) {
        sum += p->n;
        for (u32 i = 0; i < p->cap; i++)
            if (p->ents[i].name && !(r->n && slot(r, p->ents[i].name)->name))
                varset_put(r, p->ents[i].name, copy_val(&r->a, p->ents[i].v));
    }
    if ((r->base = p)) {
        p->refs++;
        r->depth = p->depth + 1;
    }
    varset_unref(s);
    return r;
}

typedef struct VarResolver {
    const Decl* const* d;
    int n;
    u8* state;
    bool* cyclic;
    const VarVal** val;
    int* stack;
    int sp;
    const VarSet* parent;
    VarSet* out;
    SubstCtx* sx;
} VarResolver;

static _Thread_local struct {
    u32 *gen, *idx;
    size_t cap;
    u32 now;
} where;

static const VarVal* resolve(VarResolver* r, int i);

/**
 * Report whether a character can be part of a name or number.
 * @param c (int)
 * @return (bool)
 */
static bool wordy(int c) { return ch_alpha(c) || ch_digit(c) || c == '-' || c == '_' || c >= 0x80; }

/**
 * Append text, with an empty comment between tokens that would otherwise merge.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void glue(Buf* out, Str s) {
    if (!s.n)
        return;
    if (out->n) {
        int a = (u8)out->p[out->n - 1], b = (u8)s.p[0];
        if ((wordy(a) || strchr("#@.+", a)) && (wordy(b) || b == '.' || b == '%' || b == '('))
            buf_puts(out, S("/**/"));
    }
    buf_puts(out, s);
}

static bool walk(SubstCtx* sx, const char* base, const Tok* t, int i, int e, u32 from, u32 to,
                 Buf* out);

/**
 * Return the value of a custom property, resolving it first if it is being computed.
 * @param sx (SubstCtx*)
 * @param name (Atom)
 * @return (const VarVal*)
 */
static const VarVal* lookup(SubstCtx* sx, Atom name) {
    VarResolver* r = sx->resolver;
    if (r && name < where.cap && where.gen[name] == where.now)
        return resolve(r, (int)where.idx[name]);
    const PropReg* reg = sx->se ? engine_registered(sx->se, name) : NULL;
    const VarEnt* x    = r && reg && !reg->inherits ? NULL : varset_find(sx->vars, name);
    return x ? x->v : reg ? reg->initial_text : NULL;
}

/**
 * Report whether tokens are a single custom property name.
 * @param t (const Tok*)
 * @param n (int)
 * @return (bool)
 */
static bool prop_name(const Tok* t, int n) {
    return n == 1 && t->type == TK_IDENT && t->s.n > 2 && str_starts(t->s, S("--"));
}

/**
 * Substitute var() without its fallback; false when the property has no value.
 * @param sx (SubstCtx*)
 * @param t (const Tok*)
 * @param n (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool do_var(SubstCtx* sx, const Tok* t, int n, Buf* out) {
    const VarVal* v = prop_name(t, n) ? lookup(sx, atom(t->s)) : NULL;
    if (v) {
        glue(out, v->text);
        sx->tainted |= v->tainted;
    }
    return v != NULL;
}

/**
 * Substitute inherit(), the value of a custom property on the parent; false if none.
 * @param sx (SubstCtx*)
 * @param t (const Tok*)
 * @param n (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool do_inherit(SubstCtx* sx, const Tok* t, int n, Buf* out) {
    if (sx->uses)
        *sx->uses |= SU_EXPLICIT_INHERIT | SU_FROM_PARENT | SU_ATTR;
    if (!prop_name(t, n))
        return false;
    Atom name          = atom(t->s);
    const PropReg* reg = sx->se ? engine_registered(sx->se, name) : NULL;
    const VarEnt* e    = varset_find(sx->resolver ? sx->resolver->parent : sx->parent, name);
    const VarVal* v    = e ? e->v : reg ? reg->initial_text : NULL;
    if (v) {
        glue(out, v->text);
        sx->tainted |= v->tainted;
    }
    return v != NULL;
}

typedef struct AttrUse {
    const struct AttrUse* up;
    Atom name;
} AttrUse;

/**
 * Replace var(), env() and the like inside an attribute value, and split it again; false if
 * invalid.
 * @param sx (SubstCtx*)
 * @param name (Atom)
 * @param a (Arena*)
 * @param tk (Toks*)
 * @param text (Str*)
 * @return (bool)
 */
static bool attr_expand(SubstCtx* sx, Atom name, Arena* a, Toks* tk, Str* text) {
    const AttrUse use = {sx->attrs, name};
    Buf b             = {0};
    bool good         = raw_syntax_ok(tk->p, (int)tk->n);
    sx->attrs         = &use;
    good              = good && walk(sx, text->p, tk->p, 0, (int)tk->n, 0, (u32)text->n, &b);
    sx->attrs         = use.up;
    *text             = arena_str(a, buf_str(&b));
    buf_free(&b);
    tk->n = 0;
    if (good)
        toks_collect(*text, a, false, tk);
    return good;
}

/**
 * Test an attribute value against the syntax whose tokens are t[i..e), the inside of type().
 * @param t (const Tok*)
 * @param i (u32)
 * @param e (u32)
 * @param tk (const Toks*)
 * @param a (Arena*)
 * @return (bool)
 */
static bool attr_type_matches(const Tok* t, u32 i, u32 e, const Toks* tk, Arena* a) {
    for (size_t k = 0; k < tk->n; k++)
        if (is_subst(&tk->p[k]))
            return false;
    Buf s = {0};
    for (; i < e; i++)
        if (t[i].type == TK_DELIM || t[i].type == TK_IDENT || t[i].type == TK_STR)
            buf_puts(&s, t[i].s);
    bool ok = str_eq(buf_str(&s), S("*"));
    if (!ok) {
        const G* g = grammar_compile_syntax(arena_str(a, buf_str(&s)), a);
        PS p       = {.t = tk->p, .n = (int)tk->n, .a = a};
        const Val* v;
        ok = g && grammar_match_all(g, &p, &v);
    }
    buf_free(&s);
    return ok;
}

/**
 * Substitute attr(), parsed by its type; false when the fallback applies.
 * @param sx (SubstCtx*)
 * @param t (const Tok*)
 * @param i (int)
 * @param c (int)
 * @param out (Buf*)
 * @param plain (bool*)
 * @return (bool)
 */
static bool do_attr(SubstCtx* sx, const Tok* t, int i, int c, Buf* out, bool* plain) {
    if (i + 1 >= c || t[i + 1].type != TK_IDENT ||
        (c > i + 2 && !attr_type_ok(&t[i + 2], c - i - 2)))
        return false;
    Atom name      = sx->el && sx->el->ns == NS_HTML ? atom_lower(t[i + 1].s) : atom(t[i + 1].s);
    const Attr* at = sx->el ? el_attr(sx->el, name) : NULL;
    const Tok* ty  = c > i + 2 ? &t[i + 2] : NULL;
    if (sx->uses)
        *sx->uses |= SU_ATTR;
    *plain = !ty || (ty->type == TK_IDENT && ty->kw == KW_raw_string);
    if (!at)
        return false;
    for (const AttrUse* u = sx->attrs; u; u = u->up)
        if (u->name == name) {
            sx->looped = true;
            return false;
        }
    sx->tainted = true;
    if (*plain) {
        Buf q = {0};
        css_put_string(&q, at->value);
        glue(out, buf_str(&q));
        buf_free(&q);
        return true;
    }
    Arena a  = {0};
    Toks tk  = {0};
    Str text = at->value;
    toks_collect(text, &a, false, &tk);
    bool ok = false;
    if (ty->type == TK_FUNC) {
        ok = (!has_subst(tk.p, 0, (int)tk.n) || attr_expand(sx, name, &a, &tk, &text)) &&
             attr_type_matches(t, (u32)i + 3, ty->match, &tk, &a);
        if (ok)
            glue(out, str_trim(text));
    } else if (tk.n == 1 && tk.p[0].type == TK_NUM) {
        Buf s = {0};
        css_put_num(&s, tk.p[0].num);
        if (ty->kw != KW_number)
            buf_puts(&s, ty->s);
        glue(out, buf_str(&s));
        buf_free(&s);
        ok = true;
    }
    vec_free(&tk);
    arena_free(&a);
    return ok;
}

/**
 * Substitute env(); the insets we know are all 0px, and others give false.
 * @param name (const Tok*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool do_env(const Tok* name, Buf* out) {
    static const char* const zero[] = {
        "safe-area-inset-top",        "safe-area-inset-right",    "safe-area-inset-bottom",
        "safe-area-inset-left",       "safe-area-max-inset-top",  "safe-area-max-inset-right",
        "safe-area-max-inset-bottom", "safe-area-max-inset-left", "keyboard-inset-top",
        "keyboard-inset-right",       "keyboard-inset-bottom",    "keyboard-inset-left",
        "keyboard-inset-width",       "keyboard-inset-height"};
    for (size_t i = 0; i < ARRAY_LEN(zero); i++)
        if (str_eq(name->s, str_c(zero[i]))) {
            glue(out, S("0px"));
            return true;
        }
    return false;
}

/**
 * Substitute ident(), an identifier joined from its arguments; false when invalid.
 * @param sx (SubstCtx*)
 * @param t (const Tok*)
 * @param n (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool do_ident(SubstCtx* sx, const Tok* t, int n, Buf* out) {
    static const G* g;
    if (!g)
        g = grammar_compile(S("<int>"));
    Buf w   = {0};
    Arena a = {0};
    PS p    = {.t = t, .n = n, .a = &a};
    bool ok = n > 0;
    while (ok && p.i < n) {
        const Tok* k = &t[p.i];
        const Val* v;
        if (k->type == TK_IDENT || k->type == TK_STR) {
            buf_puts(&w, k->s);
            p.i++;
        } else if (grammar_match(g, &p, &v)) {
            f64 x = v->num;
            if (v->t == VT_CALC)
                ok = sx->env && calc_eval(v->calc, sx->env, &x);
            buf_printf(&w, "%lld", (long long)floor(CLAMP(x, -2147483648.0, 2147483647.0) + 0.5));
        } else
            ok = false;
    }
    if (ok && w.n) {
        Buf q = {0};
        css_put_ident(&q, buf_str(&w));
        glue(out, buf_str(&q));
        buf_free(&q);
    } else
        ok = false;
    buf_free(&w);
    arena_free(&a);
    return ok;
}

/**
 * Substitute the first branch of if() whose condition holds; false when none does.
 * @param sx (SubstCtx*)
 * @param base (const char*)
 * @param t (const Tok*)
 * @param i (int)
 * @param e (int)
 * @param to (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool do_if(SubstCtx* sx, const char* base, const Tok* t, int i, int e, u32 to, Buf* out) {
    if (sx->uses)
        *sx->uses |= SU_ATTR;
    while (i < e) {
        int z = find_type(t, i, e, TK_SEMI), c = find_type(t, i, z, TK_COLON);
        if (c >= z)
            return false;
        bool yes = c == i + 1 && t[i].kw == KW_else;
        if (!yes) {
            Arena a        = {0};
            struct Cond* q = cond_parse_if(str_n(base + t[i].start, t[c - 1].end - t[i].start), &a);
            ContainerInfo ci = {.sx = sx};
            if (sx->env)
                ci.env = *sx->env;
            yes = q && cond_container(q, &ci);
            arena_free(&a);
            if (!q)
                return false;
        }
        if (yes) {
            Buf f   = {0};
            bool ok = walk(sx, base, t, c + 1, z, t[c].end, z < e ? t[z].start : to, &f);
            if (ok)
                glue(out, str_trim(buf_str(&f)));
            buf_free(&f);
            return ok;
        }
        i = z + 1;
    }
    return false;
}

/**
 * Substitute the function at token `i`, its own arguments first; false on failure.
 * @param sx (SubstCtx*)
 * @param base (const char*)
 * @param t (const Tok*)
 * @param i (int)
 * @param c (int)
 * @param m (int)
 * @param to (u32)
 * @param out (Buf*)
 * @param plain (bool*)
 * @return (bool)
 */
static bool call(SubstCtx* sx, const char* base, const Tok* t, int i, int c, int m, u32 to,
                 Buf* out, bool* plain) {
    u16 kw = t[i].kw;
    if (kw == KW_if)
        return do_if(sx, base, t, i + 1, m, to, out);
    int a = i + 1, z = c;
    if (!unwrap(t, &a, &z))
        return false;
    Arena ar = {0};
    Toks tk  = {0};
    bool ok  = true;
    if (has_subst(t, a, z)) {
        Buf b = {0};
        ok    = walk(sx, base, t, a, z, t[a].start, t[z - 1].end, &b);
        if (ok)
            toks_collect(arena_str(&ar, buf_str(&b)), &ar, false, &tk);
        buf_free(&b);
        t  = tk.p;
        a  = 0;
        z  = (int)tk.n;
        ok = ok && z > 0;
    }
    if (ok)
        ok = kw == KW_var       ? do_var(sx, t + a, z - a, out)
             : kw == KW_inherit ? do_inherit(sx, t + a, z - a, out)
             : kw == KW_env     ? t[a].type == TK_IDENT && do_env(&t[a], out)
             : kw == KW_ident   ? do_ident(sx, t + a, z - a, out)
                                : do_attr(sx, t, a - 1, z, out, plain);
    vec_free(&tk);
    arena_free(&ar);
    return ok;
}

/**
 * Append tokens [i, e) with substitutions made; false when one fails without a fallback.
 * @param sx (SubstCtx*)
 * @param base (const char*)
 * @param t (const Tok*)
 * @param i (int)
 * @param e (int)
 * @param from (u32)
 * @param to (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool walk(SubstCtx* sx, const char* base, const Tok* t, int i, int e, u32 from, u32 to,
                 Buf* out) {
    if (++sx->depth > MAX_SUBST_DEPTH) {
        sx->depth--;
        return false;
    }
    bool ok = true;
    for (; ok && i < e; i++) {
        if (!is_subst(&t[i]))
            continue;
        glue(out, str_n(base + from, t[i].start - from));
        int m = (int)MIN(t[i].match, (u32)e), c = t[i].kw == KW_if ? m : find_comma(t, i + 1, m);
        size_t mark = out->n;
        bool plain  = false;
        u32 close   = m < e ? t[m].start : to;
        if (!call(sx, base, t, i, c, m, close, out, &plain)) {
            out->n = mark;
            if (sx->looped && sx->attrs)
                ok = false;
            else if (c < m) {
                Buf f = {0};
                bool block =
                    c + 1 < m && t[c + 1].type == TK_LBRACE && (int)t[c + 1].match + 1 == m;
                ok = block ? walk(sx, base, t, c + 2, m - 1, t[c + 1].end, t[m - 1].start, &f)
                           : walk(sx, base, t, c + 1, m, t[c].end, close, &f);
                if (ok)
                    glue(out, str_trim(buf_str(&f)));
                buf_free(&f);
            } else if (plain)
                glue(out, S("\"\""));
            else
                ok = false;
        }
        from = m < e ? t[m].end : to;
        i    = m;
        if (out->n > sx->budget)
            ok = false;
    }
    if (ok)
        glue(out, str_n(base + from, to > from ? to - from : 0));
    sx->depth--;
    return ok;
}

/**
 * Append a value with var() and the like substituted; false when it becomes invalid.
 * @param sx (SubstCtx*)
 * @param raw (const RawVal*)
 * @param out (Buf*)
 * @return (bool)
 */
bool subst_text(SubstCtx* sx, const RawVal* raw, Buf* out) {
    if (!raw->has_var || !raw->n) {
        buf_puts(out, raw->text);
        return true;
    }
    if (!sx->budget)
        sx->budget = MAX_SUBST_BYTES;
    u32 off = raw->toks[0].start;
    return walk(sx, raw->text.p - off, raw->toks, 0, raw->n, off, off + (u32)raw->text.n, out);
}

/**
 * Report whether text fits the syntax of a registered property.
 * @param reg (const PropReg*)
 * @param text (Str)
 * @param tainted (bool)
 * @return (bool)
 */
static bool syntax_ok(const PropReg* reg, Str text, bool tainted) {
    if (reg->universal)
        return true;
    Arena a = {0};
    Toks t  = {0};
    toks_collect(text, &a, false, &t);
    PS p = {.t = t.p, .n = (int)t.n, .a = &a, .flags = tainted ? PF_TAINTED : 0};
    const Val* v;
    bool ok = grammar_match_all(reg->syntax, &p, &v);
    vec_free(&t);
    arena_free(&a);
    return ok;
}

/**
 * Return what a custom property gets when it is not set: inherited or initial.
 * @param r (VarResolver*)
 * @param name (Atom)
 * @param reg (const PropReg*)
 * @return (const VarVal*)
 */
static const VarVal* inherited(VarResolver* r, Atom name, const PropReg* reg) {
    if (reg && !reg->inherits)
        return reg->initial_text;
    const VarEnt* e = varset_find(r->parent, name);
    return e ? e->v : reg ? reg->initial_text : NULL;
}

/**
 * Resolve a CSS-wide keyword of a custom property; NULL is the guaranteed-invalid value.
 * @param r (VarResolver*)
 * @param name (Atom)
 * @param reg (const PropReg*)
 * @param kw (u16)
 * @return (const VarVal*)
 */
static const VarVal* resolve_wide(VarResolver* r, Atom name, const PropReg* reg, u16 kw) {
    const VarEnt* e = kw == KW_inherit ? varset_find(r->parent, name) : NULL;
    if (e)
        return e->v;
    if (kw == KW_inherit || kw == KW_initial)
        return reg ? reg->initial_text : NULL;
    return inherited(r, name, reg);
}

/**
 * Substitute the functions in the value of a custom property; NULL is the guaranteed-invalid value.
 * @param r (VarResolver*)
 * @param d (const Decl*)
 * @param reg (const PropReg*)
 * @return (const VarVal*)
 */
static const VarVal* resolve_raw(VarResolver* r, const Decl* d, const PropReg* reg) {
    Buf b           = {0};
    bool wide       = false;
    const VarVal* v = NULL;
    if (d->v->t == VT_RAW && subst_text(r->sx, d->v->raw, &b)) {
        Str s  = str_trim(buf_str(&b));
        u16 kw = d->v->raw->has_var && s.n < 16 ? kw_id(s) : 0;
        if (kw == KW_revert || kw == KW_revert_layer || kw == KW_revert_rule)
            engine_late_wide(d->v->raw, kw);
        wide = kw && (kw == KW_initial || kw == KW_inherit || kw == KW_unset || kw == KW_revert ||
                      kw == KW_revert_layer || kw == KW_revert_rule);
        if (wide)
            v = resolve_wide(r, d->custom, reg, kw);
        else if (!reg || syntax_ok(reg, s, r->sx->tainted)) {
            VarVal* x  = new_val(&r->out->a, s.n || d->v->raw->has_var ? s : S(" "));
            x->tainted = r->sx->tainted;
            v          = x;
        }
    }
    if (!v && reg && !reg->universal && !wide)
        v = inherited(r, d->custom, reg);
    buf_free(&b);
    return v;
}

/**
 * Compute the declared custom property `i` once; NULL when invalid or in a cycle.
 * @param r (VarResolver*)
 * @param i (int)
 * @return (const VarVal*)
 */
static const VarVal* resolve(VarResolver* r, int i) {
    if (r->state[i] == 2)
        return r->cyclic[i] ? NULL : r->val[i];
    if (r->state[i] == 1) {
        for (int k = r->sp - 1; k >= 0; k--) {
            r->cyclic[r->stack[k]] = true;
            if (r->stack[k] == i)
                break;
        }
        return NULL;
    }
    if (r->sp >= MAX_SUBST_DEPTH)
        return NULL;
    r->state[i]       = 1;
    r->stack[r->sp++] = i;
    const bool was = r->sx->tainted, loop = r->sx->looped;
    r->sx->tainted = r->sx->looped = false;
    const Decl* d                  = r->d[i];
    const PropReg* reg             = r->sx->se ? engine_registered(r->sx->se, d->custom) : NULL;
    const VarVal* v                = NULL;
    v = d->v->t == VT_WIDE ? resolve_wide(r, d->custom, reg, d->v->kw) : resolve_raw(r, d, reg);
    r->sx->tainted = was;
    r->sx->looped  = loop;
    r->sp--;
    r->state[i] = 2;
    r->val[i]   = v;
    if (r->cyclic[i] && reg && !reg->universal) {
        r->val[i] = v = inherited(r, d->custom, reg);
        r->cyclic[i]  = false;
    }
    return r->cyclic[i] ? NULL : v;
}

enum { SETS = 256 };

typedef struct SetEnt {
    u64 hash;
    StyleEngine* se;
    VarSet *parent, *set;
    const Decl** d;
    int n;
} SetEnt;

static _Thread_local SetEnt* sets;
static _Thread_local bool sets_on;

/**
 * Switch the cache of computed sets on or off; turning it off keeps its content.
 * @param on (bool)
 * @return (void)
 */
void vars_cache(bool on) { sets_on = on; }

/**
 * Drop the cached sets of an engine.
 * @param se (StyleEngine*)
 * @return (void)
 */
void vars_cache_clear(StyleEngine* se) {
    if (sets)
        for (int i = 0; i < SETS; i++)
            if (sets[i].set && sets[i].se == se) {
                varset_unref(sets[i].set);
                varset_unref(sets[i].parent);
                free(sets[i].d);
                sets[i] = (SetEnt){0};
            }
}

static VarSet* compute(StyleEngine* se, Element* el, VarSet* parent, const Decl* const* d, int n,
                       u16* uses, const CalcEnv* env, const ColorCtx* cx);

/**
 * Compute an element's custom properties, sharing sets; the caller owns a reference.
 * @param se (StyleEngine*)
 * @param el (Element*)
 * @param parent (VarSet*)
 * @param d (const Decl* const*)
 * @param n (int)
 * @param uses (u16*)
 * @param env (const CalcEnv*)
 * @param cx (const ColorCtx*)
 * @return (VarSet*)
 */
VarSet* vars_compute(StyleEngine* se, Element* el, VarSet* parent, const Decl* const* d, int n,
                     u16* uses, const CalcEnv* env, const ColorCtx* cx) {
    bool keep = sets_on && se && (n || engine_registered_at(se, 0));
    u64 h     = (uintptr_t)parent >> 4;
    for (int i = 0; keep && i < n; i++) {
        h = (h ^ (uintptr_t)d[i] >> 3) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    if (!keep)
        return compute(se, el, parent, d, n, uses, env, cx);
    if (!sets)
        sets = xcalloc(SETS, sizeof *sets);
    SetEnt* s = &sets[h & (SETS - 1)];
    if (s->set && s->hash == h && s->se == se && s->parent == parent && s->n == n &&
        (!n || !memcmp(s->d, d, (size_t)n * sizeof *d))) {
        s->set->refs++;
        return s->set;
    }
    u16 u             = 0;
    const size_t late = engine_nlate();
    VarSet* r         = compute(se, el, parent, d, n, &u, env, cx);
    *uses |= u;
    if (!r || u || engine_nlate() != late)
        return r;
    if (s->set) {
        varset_unref(s->set);
        varset_unref(s->parent);
        free(s->d);
    }
    *s = (SetEnt){h, se, parent, r, xmalloc((size_t)MAX(n, 1) * sizeof *d), n};
    if (n)
        memcpy(s->d, d, (size_t)n * sizeof *d);
    r->refs++;
    if (parent)
        parent->refs++;
    return r;
}

/**
 * Compute a set of custom properties, reusing the parent's when nothing differs.
 * @param se (StyleEngine*)
 * @param el (Element*)
 * @param parent (VarSet*)
 * @param d (const Decl* const*)
 * @param n (int)
 * @param uses (u16*)
 * @param env (const CalcEnv*)
 * @param cx (const ColorCtx*)
 * @return (VarSet*)
 */
static VarSet* compute(StyleEngine* se, Element* el, VarSet* parent, const Decl* const* d, int n,
                       u16* uses, const CalcEnv* env, const ColorCtx* cx) {
    int resets = 0;
    const PropReg* reg;
    for (int i = 0; se && (reg = engine_registered_at(se, i)); i++)
        if (!reg->inherits && varset_find(parent, reg->name))
            resets++;
    if (!n && !resets) {
        if (parent)
            parent->refs++;
        return parent;
    }
    VarSet* s = xcalloc(1, sizeof *s);
    s->refs   = 1;
    arena_start(&s->a, 480);
    Arena tmp   = {0};
    int cnt     = MAX(n, 1);
    SubstCtx sx = {
        .vars = parent, .parent = parent, .el = el, .se = se, .uses = uses, .env = env, .cx = cx};
    VarResolver r = {.d      = d,
                     .n      = n,
                     .state  = arena_array(&tmp, u8, cnt),
                     .cyclic = arena_array(&tmp, bool, cnt),
                     .val    = arena_array(&tmp, const VarVal*, cnt),
                     .stack  = arena_array(&tmp, int, MAX_SUBST_DEPTH + 1),
                     .parent = parent,
                     .out    = s,
                     .sx     = &sx};
    sx.resolver   = &r;
    where.now++;
    bool special = false;
    for (int i = 0; i < n; i++) {
        Atom a = d[i]->custom;
        if (a >= where.cap) {
            size_t cap = MAX(where.cap * 2, (size_t)a + 1024);
            where.gen  = xreallocarray(where.gen, cap, sizeof(u32));
            where.idx  = xreallocarray(where.idx, cap, sizeof(u32));
            memset(where.gen + where.cap, 0, (cap - where.cap) * sizeof(u32));
            where.cap = cap;
        }
        where.gen[a] = where.now;
        where.idx[a] = (u32)i;
    }
    for (int i = 0; se && (reg = engine_registered_at(se, i)); i++)
        if (!reg->inherits && varset_find(parent, reg->name))
            varset_put(s, reg->name, copy_val(&s->a, reg->initial_text));
    varset_room(s, s->n + (u32)n);
    bool same = !resets;
    for (int i = 0; i < n; i++) {
        const VarVal* v  = resolve(&r, i);
        const VarEnt* up = varset_find(parent, d[i]->custom);
        special |= se && engine_registered(se, d[i]->custom);
        same = same && up && val_same(up->v, v);
        varset_put(s, d[i]->custom, copy_val(&s->a, v));
    }
    arena_free(&tmp);
    if (same && !special) {
        varset_unref(s);
        parent->refs++;
        return parent;
    }
    if (parent) {
        s->base = parent;
        parent->refs++;
        s->depth = parent->depth + 1;
    }
    return s->depth > 6 ? flatten(s) : s;
}

/**
 * Append a value in computed form: units, colours and URLs resolved.
 * @param b (Buf*)
 * @param v (const Val*)
 * @param env (const CalcEnv*)
 * @param cx (const ColorCtx*)
 * @return (void)
 */
void val_put_computed(Buf* b, const Val* v, const CalcEnv* env, const ColorCtx* cx) {
    if (!v)
        return;
    switch (v->t) {
    case VT_DIM:
    case VT_CALC: {
        Arena a           = {0};
        CalcNode leaf     = {.op = CO_LEAF, .unit = v->unit, .v = v->num};
        const CalcNode* c = calc_simplify(v->t == VT_CALC ? v->calc : &leaf, env, &a);
        if (v->t == VT_CALC && c->op == CO_LEAF && v->kw != CR_ANY) {
            CalcNode k = *c;
            if (v->kw == CR_NONNEG || v->kw == CR_INT0)
                k.v = MAX(k.v, 0);
            if (v->kw == CR_INT1)
                k.v = MAX(k.v, 1);
            if (v->kw == CR_INT || v->kw == CR_INT0 || v->kw == CR_INT1)
                k.v = floor(k.v + 0.5);
            calc_put(b, &k, true);
        } else
            calc_put(b, c, true);
        arena_free(&a);
        break;
    }
    case VT_COLOR: {
        ColorAbs c = color_resolve(v->col, cx);
        color_put_abs(b, c);
        break;
    }
    case VT_URL:
        buf_puts(b, S("url("));
        css_put_string(b, v->url->abs);
        buf_puts(b, v->url->mods);
        buf_putc(b, ')');
        break;
    case VT_FN:
    case VT_SEQ:
    case VT_LIST:
    case VT_COMMA: {
        if (v->t == VT_FN && v->kw == KW_calc_size) {
            val_put(b, v);
            break;
        }
        bool first = true;
        if (v->t == VT_FN) {
            buf_puts(b, fn_name(v->kw));
            buf_putc(b, v->kw ? '(' : '[');
        }
        for (u32 i = 0; i < v->n; i++) {
            const Val* k = v->v[i];
            if (!k || (v->t != VT_LIST && val_no_names(k)))
                continue;
            size_t mark = b->n;
            bool comma  = val_leads_with_comma(k);
            if (!first && !comma)
                buf_puts(b, v->t == VT_COMMA ? S(", ") : S(" "));
            size_t body = b->n;
            val_put_computed(b, k, env, cx);
            if (b->n == body)
                b->n = mark;
            else
                first = false;
        }
        if (v->t == VT_FN)
            buf_putc(b, v->kw ? ')' : ']');
        break;
    }
    default:
        val_put(b, v);
    }
}

/**
 * text as the computed value of a registered property. false: it does not match the syntax.
 * @param reg (const PropReg*)
 * @param text (Str)
 * @param base_url (Str)
 * @param env (const CalcEnv*)
 * @param cx (const ColorCtx*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool registered_text(const PropReg* reg, Str text, Str base_url, const CalcEnv* env,
                            const ColorCtx* cx, Buf* out) {
    Arena a = {0};
    Toks t  = {0};
    toks_collect(text, &a, false, &t);
    PS p = {.t = t.p, .n = (int)t.n, .a = &a, .base_url = base_url, .prop = reg->name};
    const Val* v;
    bool ok = grammar_match_all(reg->syntax, &p, &v);
    if (ok)
        val_put_computed(out, v, env, cx);
    vec_free(&t);
    arena_free(&a);
    return ok;
}

/**
 * Report whether a text contains random() where the context has no value for it.
 * @param sx (const SubstCtx*)
 * @param s (Str)
 * @return (bool)
 */
static bool by_chance(const SubstCtx* sx, Str s) {
    return sx->no_random && str_find(s, S("random(")) >= 0;
}

/**
 * Evaluate a style query for a custom property; NULL `want` asks whether it is set.
 * @param sx (SubstCtx*)
 * @param name (Atom)
 * @param want (const RawVal*)
 * @return (bool)
 */
bool style_query_prop(SubstCtx* sx, Atom name, const RawVal* want) {
    const VarVal *v = lookup(sx, name), *w = NULL;
    if (!want)
        return v != NULL;
    const PropReg* reg = sx->se ? engine_registered(sx->se, name) : NULL;
    VarVal tmp         = {0};
    Buf b = {0}, x = {0}, y = {0};
    if (!subst_text(sx, want, &b)) {
        buf_free(&b);
        return false;
    }
    Str s     = str_trim(buf_str(&b));
    bool same = false;
    if (by_chance(sx, s) || (v && by_chance(sx, v->text)))
        goto done;
    if (str_ieq(s, S("initial")))
        w = reg ? reg->initial_text : NULL;
    else if (str_ieq(s, S("inherit")) || str_ieq(s, S("unset"))) {
        const VarEnt* up =
            str_ieq(s, S("unset")) && reg && !reg->inherits
                ? NULL
                : varset_find(sx->resolver ? sx->resolver->parent : sx->parent, name);
        w = up ? up->v : reg ? reg->initial_text : NULL;
    } else if (str_ieq(s, S("revert")) || str_ieq(s, S("revert-layer")) ||
               str_ieq(s, S("revert-rule")))
        goto done;
    else {
        tmp.text = s;
        w        = &tmp;
    }
    if (!v || !w)
        same = !v && !w;
    else if (reg && !reg->universal && sx->env && sx->cx)
        same = registered_text(reg, v->text, want->base_url, sx->env, sx->cx, &x) &&
               registered_text(reg, w->text, want->base_url, sx->env, sx->cx, &y) &&
               str_eq(buf_str(&x), buf_str(&y));
    else
        same = str_eq(str_trim(v->text), str_trim(w->text));
done:
    buf_free(&b);
    buf_free(&x);
    buf_free(&y);
    return same;
}

/**
 * Evaluate one side of a style range query to a number and its category.
 * @param sx (SubstCtx*)
 * @param r (const RawVal*)
 * @param x (f64*)
 * @param cat (int*)
 * @return (bool)
 */
static bool query_number(SubstCtx* sx, const RawVal* r, f64* x, int* cat) {
    static const G* g[6];
    static const char* const kinds[] = {"<num>", "<length>", "<pct>", "<angle>", "<time>", "<res>"};
    Buf b                            = {0};
    Arena a                          = {0};
    Toks t                           = {0};
    bool ok                          = subst_text(sx, r, &b);
    if (ok)
        toks_collect(arena_str(&a, buf_str(&b)), &a, false, &t);
    if (ok && prop_name(t.p, (int)t.n)) {
        const VarVal* v = lookup(sx, atom(t.p[0].s));
        t.n             = 0;
        if (v && !by_chance(sx, v->text))
            toks_collect(arena_str(&a, v->text), &a, false, &t);
        else
            ok = false;
    }
    bool found = false;
    for (int k = 0; ok && sx->env && !found && k < 6; k++) {
        if (!g[k])
            g[k] = grammar_compile(str_c(kinds[k]));
        PS p = {.t = t.p, .n = (int)t.n, .a = &a};
        const Val* v;
        if (!grammar_match_all(g[k], &p, &v))
            continue;
        CalcNode l = {.op = CO_LEAF, .unit = v->t == VT_NUM ? U_NUM : v->unit, .v = v->num};
        found      = calc_eval(v->t == VT_CALC ? v->calc : &l, sx->env, x);
        *cat       = k;
    }
    if (by_chance(sx, buf_str(&b)))
        found = false;
    vec_free(&t);
    arena_free(&a);
    buf_free(&b);
    return found;
}

/**
 * Compare two sides of a style range query: -1, 0, 1, or -2 when they do not compare.
 * @param sx (SubstCtx*)
 * @param a (const RawVal*)
 * @param b (const RawVal*)
 * @return (int)
 */
int style_query_cmp(SubstCtx* sx, const RawVal* a, const RawVal* b) {
    f64 x = 0, y = 0;
    int p = 0, q = 0;
    if (!query_number(sx, a, &x, &p) || !query_number(sx, b, &y, &q))
        return -2;
    if (p != q && !(p == 0 && x == 0 && q == 1) && !(q == 0 && y == 0 && p == 1))
        return -2;
    return x < y ? -1 : x > y;
}

/**
 * Make an empty set on top of another, taking over its reference.
 * @param base (VarSet*)
 * @return (VarSet*)
 */
static VarSet* above(VarSet* base) {
    VarSet* s = xcalloc(1, sizeof *s);
    s->refs   = 1;
    s->base   = base;
    s->depth  = base->depth + 1;
    arena_start(&s->a, 480);
    return s;
}

/**
 * Bring the values of registered properties in `*vs` into computed form.
 * @param se (StyleEngine*)
 * @param vs (VarSet**)
 * @param parent (VarSet*)
 * @param d (const Decl* const*)
 * @param n (int)
 * @param env (const CalcEnv*)
 * @param cx (const ColorCtx*)
 * @return (void)
 */
void vars_compute_registered(StyleEngine* se, VarSet** vs, VarSet* parent, const Decl* const* d,
                             int n, const CalcEnv* env, const ColorCtx* cx) {
    UNUSED(parent);
    if (!se || !*vs || !engine_registered_at(se, 0))
        return;
    VarSet* own = NULL;
    for (int i = 0; i < n; i++) {
        const PropReg* reg = engine_registered(se, d[i]->custom);
        if (!reg || reg->universal || d[i]->v->t == VT_WIDE)
            continue;
        const VarEnt* e = varset_find(*vs, d[i]->custom);
        if (!e || !e->v)
            continue;
        Arena a = {0};
        Toks t  = {0};
        toks_collect(e->v->text, &a, false, &t);
        PS p = {.t        = t.p,
                .n        = (int)t.n,
                .a        = &a,
                .base_url = d[i]->v->raw->base_url,
                .prop     = reg->name};
        const Val* v;
        if (grammar_match_all(reg->syntax, &p, &v)) {
            Buf b = {0};
            val_put_computed(&b, v, env, cx);
            if (!str_eq(buf_str(&b), e->v->text)) {
                bool tainted = e->v->tainted;
                if (!own)
                    *vs = own = above(*vs);
                VarVal* x  = new_val(&own->a, buf_str(&b));
                x->tainted = tainted;
                varset_put(own, d[i]->custom, x);
            }
            buf_free(&b);
        }
        vec_free(&t);
        arena_free(&a);
    }
}
