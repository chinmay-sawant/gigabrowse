#include "css_int.h"
#include <math.h>
#include <stdio.h>
#define PI 3.14159265358979323846

typedef struct Type {
    i8 e[CAT_COUNT];
} Type;

typedef struct CP {
    PS* p;
    Arena* a;
    u8 cat;
    bool pct;
    const u16* ch;
    int nch;
    bool ch_angle;
    int nodes;
} CP;

enum { MAX_CALC_DEPTH = 64, MAX_CALC_NODES = 4000 };

/**
 * Allocate a calculation node with room for `n` operands.
 * @param a (Arena*)
 * @param op (u8)
 * @param n (int)
 * @return (CalcNode*)
 */
static CalcNode* cnew(Arena* a, u8 op, int n) {
    CalcNode* c = arena_new(a, CalcNode);
    c->op       = op;
    c->n        = n;
    if (n)
        c->k = arena_array(a, const CalcNode*, n);
    return c;
}

/**
 * Make a number, percentage or dimension node.
 * @param a (Arena*)
 * @param v (f64)
 * @param unit (u8)
 * @return (const CalcNode*)
 */
static const CalcNode* leaf(Arena* a, f64 v, u8 unit) {
    CalcNode* c = cnew(a, CO_LEAF, 0);
    c->v        = v;
    c->unit     = unit;
    return c;
}

/**
 * Report whether two calculations have the same type (the powers of each base unit).
 * @param a (Type)
 * @param b (Type)
 * @return (bool)
 */
static bool type_eq(Type a, Type b) { return !memcmp(&a, &b, sizeof a); }

/**
 * Report whether a type is exactly one category to the first power; CAT_NUM: no unit.
 * @param t (Type)
 * @param cat (int)
 * @return (bool)
 */
static bool type_is(Type t, int cat) {
    Type z = {{0}};
    if (cat != CAT_NUM)
        z.e[cat] = 1;
    return type_eq(t, z);
}

static const struct {
    u16 kw;
    u8 op;
    i8 min, max;
} fns[] = {{KW_calc, CO_SUM, 1, 1},
           {KW__webkit_calc, CO_SUM, 1, 1},
           {KW_min, CO_MIN, 1, 127},
           {KW_max, CO_MAX, 1, 127},
           {KW_clamp, CO_CLAMP, 3, 3},
           {KW_round, CO_ROUND, 1, 2},
           {KW_mod, CO_MOD, 2, 2},
           {KW_rem, CO_REM, 2, 2},
           {KW_abs, CO_ABS, 1, 1},
           {KW_sign, CO_SIGN, 1, 1},
           {KW_sin, CO_SIN, 1, 1},
           {KW_cos, CO_COS, 1, 1},
           {KW_tan, CO_TAN, 1, 1},
           {KW_asin, CO_ASIN, 1, 1},
           {KW_acos, CO_ACOS, 1, 1},
           {KW_atan, CO_ATAN, 1, 1},
           {KW_atan2, CO_ATAN2, 2, 2},
           {KW_pow, CO_POW, 2, 2},
           {KW_sqrt, CO_SQRT, 1, 1},
           {KW_hypot, CO_HYPOT, 1, 127},
           {KW_log, CO_LOG, 1, 2},
           {KW_exp, CO_EXP, 1, 1},
           {KW_progress, CO_PROGRESS, 3, 3},
           {KW_calc_mix, CO_MIX, 1, 127},
           {KW_random, CO_RANDOM, 2, 4},
           {KW_anchor, CO_ANCHOR, 1, 2},
           {KW_anchor_size, CO_ANCHOR_SIZE, 1, 2},
           {KW_sibling_index, CO_SIBLING_INDEX, 0, 0},
           {KW_sibling_count, CO_SIBLING_COUNT, 0, 0}};

/**
 * Return the index of a math function in `fns`, or -1.
 * @param kw (u16)
 * @return (int)
 */
static int fn_find(u16 kw) {
    for (int i = 0; kw && i < (int)ARRAY_LEN(fns); i++)
        if (fns[i].kw == kw)
            return i;
    return -1;
}

/**
 * Report whether a function name is a CSS math function such as calc() or clamp().
 * @param kw (u16)
 * @return (bool)
 */
bool calc_is_math_fn(u16 kw) { return fn_find(kw) >= 0; }

static const CalcNode* psum(CP* c, PS* p, Type* t);
static const CalcNode* pfunc(CP* c, PS* p, Type* t);
static const CalcNode* pvalue(CP* c, PS* p, Type* t);
static bool ev(const CalcNode* c, const CalcEnv* env, f64* out, u8* cat);
typedef VEC(const CalcNode*) Nodes;

/**
 * <percentage [0,100]> after a value of calc-mix()
 * @param c (CP*)
 * @param q (PS*)
 * @return (const CalcNode*)
 */
static const CalcNode* pweight(CP* c, PS* q) {
    const Tok* k = ps_peek(q);
    if (k && k->type == TK_PCT) {
        if (k->num < 0 || k->num > 100)
            return NULL;
        q->i++;
        return leaf(c->a, k->num, U_PCT);
    }
    if (!k || k->type != TK_FUNC || !calc_is_math_fn(k->kw))
        return NULL;
    CP w              = {.p = q, .a = c->a, .cat = CAT_PCT};
    Type t            = {{0}};
    const CalcNode* n = pfunc(&w, q, &t);
    if (!n || !type_is(t, CAT_PCT))
        return NULL;
    CalcNode* r = cnew(c->a, CO_SUM, 1);
    r->k[0]     = n;
    return r;
}

/**
 * Report whether the parser is at a comma or at the end of the arguments.
 * @param q (const PS*)
 * @return (bool)
 */
static bool ends_arg(const PS* q) {
    const Tok* k = q->i < q->n ? &q->t[q->i] : NULL;
    return !k || k->type == TK_COMMA;
}

/**
 * Parse the arguments of calc-mix(): values of one type with weights on either side.
 * @param c (CP*)
 * @param q (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* pmix(CP* c, PS* q, Type* t) {
    Nodes v = {0};
    bool ok = true;
    for (int n = 0; ok; n++) {
        Type tk           = {{0}};
        const int at      = q->i;
        const CalcNode *k = psum(c, q, &tk), *w = NULL;
        if (k && !ends_arg(q))
            w = pweight(c, q);
        if (!k || !ends_arg(q)) {
            q->i = at;
            tk   = (Type){{0}};
            w    = pweight(c, q);
            k    = w ? psum(c, q, &tk) : NULL;
        }
        if (!n)
            *t = tk;
        ok = k && ends_arg(q) && type_eq(*t, tk);
        vec_push(&v, k);
        vec_push(&v, w ? w : cnew(c->a, CO_NONE, 0));
        if (q->i >= q->n)
            break;
        q->i++;
    }
    CalcNode* r = ok ? cnew(c->a, CO_MIX, (int)v.n) : NULL;
    if (r)
        memcpy(r->k, v.p, v.n * sizeof *v.p);
    vec_free(&v);
    return r;
}

/**
 * Return which random() of the whole value this is, from 1, for its automatic name.
 * @param p (const PS*)
 * @return (int)
 */
static int nth_random(const PS* p) {
    int n = 1;
    for (int i = 0; i < p->i; i++)
        n += p->t[i].type == TK_FUNC && p->t[i].kw == KW_random;
    return n;
}

/**
 * Parse the number of a `fixed` random key: a literal in [0, 1) or a function; NULL if invalid.
 * @param c (CP*)
 * @param q (PS*)
 * @return (const CalcNode*)
 */
static const CalcNode* random_fixed(CP* c, PS* q) {
    const Tok* k = ps_peek(q);
    if (k && k->type == TK_NUM) {
        if (k->num < 0 || k->num >= 1)
            return NULL;
        q->i++;
        return leaf(c->a, k->num, U_NUM);
    }
    CP w              = {.p = q, .a = c->a, .cat = CAT_NUM};
    Type u            = {{0}};
    const CalcNode* n = k && k->type == TK_FUNC ? pfunc(&w, q, &u) : NULL;
    if (!n || !type_is(u, CAT_NUM))
        return NULL;
    CalcNode* r = cnew(c->a, CO_SUM, 1);
    r->k[0]     = n;
    return r;
}

/**
 * Test whether a token starts a random key made of names, and not a sum with a constant.
 * @param k (const Tok*)
 * @return (bool)
 */
static bool is_random_name(const Tok* k) {
    if (!k || k->type != TK_IDENT || k->kw == KW_e || k->kw == KW_pi || k->kw == KW_infinity ||
        k->kw == KW__infinity || k->kw == KW_nan)
        return false;
    return str_starts(k->s, S("--")) || str_starts(k->s, S("ua-")) ||
           str_ieq(k->s, S("element-scoped")) || str_ieq(k->s, S("property-scoped")) ||
           str_ieq(k->s, S("property-index-scoped"));
}

/**
 * Parse a random key made of names into the text that identifies it; false if invalid.
 * @param q (PS*)
 * @param prop (Str)
 * @param nth (int)
 * @param name (Buf*)
 * @param scoped (bool*)
 * @return (bool)
 */
static bool random_names(PS* q, Str prop, int nth, Buf* name, bool* scoped) {
    Str dashed = {0}, ua = {0};
    char made[160];
    bool ok = true;
    const Tok* k;
    for (int left = 3; ok && (k = ps_peek(q)) && k->type == TK_IDENT; q->i++) {
        if (!left--)
            ok = false;
        else if (str_starts(k->s, S("--"))) {
            ok     = !dashed.n && left == 2;
            dashed = k->s;
        } else if (str_ieq(k->s, S("element-scoped"))) {
            ok      = !*scoped;
            *scoped = true;
        } else if (ua.n)
            ok = false;
        else if (str_starts(k->s, S("ua-")))
            ua = k->s;
        else if (str_ieq(k->s, S("property-scoped"))) {
            snprintf(made, sizeof made, "ua-" STR_FMT, STR_ARG(prop));
            ua = str_c(made);
        } else if (str_ieq(k->s, S("property-index-scoped"))) {
            snprintf(made, sizeof made, "ua-" STR_FMT "-%d", STR_ARG(prop), nth);
            ua = str_c(made);
        } else
            ok = false;
    }
    buf_puts(name, dashed);
    if (dashed.n && ua.n)
        buf_putc(name, ' ');
    buf_puts(name, ua);
    return ok;
}

/**
 * Parse random( <key>? , <min>, <max>, <step>? ), where the key is auto, fixed <number>, or
 * <dashed-ident> || element-scoped || [ property-scoped | property-index-scoped | <ua-ident> ]
 * @param c (CP*)
 * @param p (PS*)
 * @param q (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* prandom(CP* c, PS* p, PS* q, Type* t) {
    const int nth = nth_random(p);
    Buf name      = {0};
    bool scoped = false, keyed = false, ok = true;
    const Tok* k         = ps_peek(q);
    const CalcNode* base = NULL;
    const Str prop       = p->prop ? atom_str(p->prop) : S("");
    if (k && k->type == TK_IDENT && str_ieq(k->s, S("fixed"))) {
        q->i++;
        keyed = true;
        base  = random_fixed(c, q);
        if (!base)
            return NULL;
    } else if (is_random_name(k)) {
        keyed = true;
        ok    = random_names(q, prop, nth, &name, &scoped);
    } else {
        keyed  = k && k->type == TK_IDENT && k->kw == KW_auto;
        scoped = true;
        q->i += keyed;
        buf_printf(&name, "ua-" STR_FMT "-%d", STR_ARG(prop), nth);
    }
    if (ok && keyed) {
        ok = ps_peek(q) && ps_peek(q)->type == TK_COMMA;
        q->i++;
    }
    CalcNode* r = cnew(c->a, CO_RANDOM, 4);
    r->v        = base ? 0 : (f64)atom(name.n ? buf_str(&name) : S("")) * 2 + scoped;
    r->k[2]     = cnew(c->a, CO_NONE, 0);
    r->k[3]     = base ? base : r->k[2];
    buf_free(&name);
    int n = 0;
    for (; ok; n++) {
        Type u = {{0}};
        ok     = n < 3 && (r->k[n] = psum(c, q, &u)) && (!n || type_eq(*t, u));
        if (!n)
            *t = u;
        if (!ok || q->i >= q->n) {
            n++;
            break;
        }
        ok = q->t[q->i++].type == TK_COMMA;
    }
    return ok && n >= 2 ? r : NULL;
}

/**
 * Map a base in [0, 1) to a random() result between `lo` and `hi`, in steps when given.
 * @param base (f64)
 * @param lo (f64)
 * @param hi (f64)
 * @param step (f64)
 * @param has_step (bool)
 * @return (f64)
 */
static f64 random_in(f64 base, f64 lo, f64 hi, f64 step, bool has_step) {
    if (isnan(base) || isnan(lo) || isnan(hi) || (has_step && isnan(step)))
        return NAN;
    if (hi <= lo)
        return lo;
    if (isinf(hi - lo))
        return NAN;
    if (!has_step || step <= 0)
        return lo + base * (hi - lo);
    if (isinf(step))
        return lo;
    const f64 n = floor((hi - lo) / step + 1e-9);
    return lo + MIN(floor(base * (n + 1)), n) * step;
}

/**
 * Evaluate the base value of a random() node; false while it cannot be known.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param out (f64*)
 * @return (bool)
 */
static bool random_base(const CalcNode* c, const CalcEnv* env, f64* out) {
    if (c->k[3]->op != CO_NONE) {
        u8 cat;
        const bool ok = ev(c->k[3], env, out, &cat);
        *out          = CLAMP(*out, 0, 1 - 1e-9);
        return ok && !isnan(*out);
    }
    *out = c->v;
    return env && env->unit && env->unit(env->ud, UX_RANDOM, out);
}

/**
 * Consume the keyword that may open the arguments of round() or progress(); 0 when none does.
 * @param q (PS*)
 * @param op (u8)
 * @return (u16)
 */
static u16 pstrategy(PS* q, u8 op) {
    if (q->i >= q->n || q->t[q->i].type != TK_IDENT)
        return 0;
    const u16 kw = q->t[q->i].kw;
    if (op == CO_PROGRESS && kw == KW_no_clamp) {
        q->i++;
        return kw;
    }
    if (op == CO_ROUND && q->i + 1 < q->n && q->t[q->i + 1].type == TK_COMMA &&
        (kw == KW_nearest || kw == KW_up || kw == KW_down || kw == KW_to_zero)) {
        q->i += 2;
        return kw;
    }
    return 0;
}

/**
 * Parse comma-separated arguments that must agree in type; false when they do not.
 * @param c (CP*)
 * @param q (PS*)
 * @param op (u8)
 * @param v (Nodes*)
 * @param t (Type*)
 * @return (bool)
 */
static bool pargs(CP* c, PS* q, u8 op, Nodes* v, Type* t) {
    bool have = false;
    for (;;) {
        Type tk        = {{0}};
        const Tok* tok = ps_peek(q);
        if (op == CO_CLAMP && tok && tok->type == TK_IDENT && tok->kw == KW_none && v->n != 1) {
            q->i++;
            vec_push(v, cnew(c->a, CO_NONE, 0));
        } else {
            const CalcNode* k = psum(c, q, &tk);
            if (!k || (have && !type_eq(*t, tk)))
                return false;
            *t   = tk;
            have = true;
            vec_push(v, k);
        }
        tok = ps_peek(q);
        if (!tok)
            return true;
        if (tok->type != TK_COMMA)
            return false;
        q->i++;
    }
}

/**
 * Replace the argument type `*t` by the type a function returns; false when it does not take it.
 * @param op (u8)
 * @param nargs (size_t)
 * @param t (Type*)
 * @return (bool)
 */
static bool result_type(u8 op, size_t nargs, Type* t) {
    const Type arg = *t;
    switch (op) {
    case CO_SIN:
    case CO_COS:
    case CO_TAN:
        *t = (Type){{0}};
        return type_is(arg, CAT_NUM) || type_is(arg, CAT_ANGLE);
    case CO_ASIN:
    case CO_ACOS:
    case CO_ATAN:
        *t = (Type){.e = {[CAT_ANGLE] = 1}};
        return type_is(arg, CAT_NUM);
    case CO_ATAN2:
        *t = (Type){.e = {[CAT_ANGLE] = 1}};
        return true;
    case CO_POW:
    case CO_SQRT:
    case CO_LOG:
    case CO_EXP:
        *t = (Type){{0}};
        return type_is(arg, CAT_NUM);
    case CO_SIGN:
        *t = (Type){{0}};
        return true;
    case CO_PROGRESS: {
        int e = 0;
        for (int i = 1; i < CAT_COUNT; i++)
            e += abs(arg.e[i]) * (arg.e[i] < 0 ? 2 : 1);
        *t = (Type){{0}};
        return e <= 1;
    }
    case CO_ROUND:
        return nargs > 1 || type_is(arg, CAT_NUM);
    default:
        return true;
    }
}

/**
 * Make the node of a function; clamp() with one `none` becomes min() or max().
 * @param a (Arena*)
 * @param op (u8)
 * @param strat (u16)
 * @param v (const CalcNode* const*)
 * @param n (size_t)
 * @return (const CalcNode*)
 */
static const CalcNode* function_node(Arena* a, u8 op, u16 strat, const CalcNode* const* v,
                                     size_t n) {
    if (op == CO_CLAMP && (v[0]->op == CO_NONE || v[2]->op == CO_NONE)) {
        if (v[0]->op == v[2]->op)
            return v[1];
        if (v[0]->op == CO_NONE) {
            op = CO_MIN;
            v++;
        } else
            op = CO_MAX;
        n = 2;
    }
    CalcNode* r = cnew(a, op, (int)n);
    memcpy(r->k, v, n * sizeof *v);
    r->kw = strat;
    return r;
}

/**
 * Tell whether an anchor function may stand in the property being parsed.
 * @param prop (Str) its name
 * @param size (bool) anchor-size(), which sizes and margins take as well
 * @return (bool)
 */
static bool takes_anchor(Str prop, bool size) {
    static const char* const sides[] = {"left", "right", "top", "bottom"};
    for (size_t i = 0; i < ARRAY_LEN(sides); i++)
        if (str_ieq(prop, str_c(sides[i])))
            return true;
    if (str_starts(prop, S("inset")))
        return true;
    if (!size)
        return false;
    if (str_starts(prop, S("min-")) || str_starts(prop, S("max-")))
        prop = str_sub(prop, 4, prop.n);
    return str_starts(prop, S("margin")) || str_ieq(prop, S("width")) ||
           str_ieq(prop, S("height")) || str_ieq(prop, S("block-size")) ||
           str_ieq(prop, S("inline-size")) || str_ieq(prop, S("size"));
}

/**
 * Parse what an anchor function asks for: a name, and a side or dimension, in either order.
 * @param q (PS*)
 * @param n (CalcNode*) gets them
 * @param pct (const CalcNode**) out: a side given as a percentage
 * @return (bool)
 */
static bool pasked(PS* q, CalcNode* n, const CalcNode** pct) {
    static const u16 sides[] = {KW_inside, KW_outside,    KW_left,     KW_right,
                                KW_top,    KW_bottom,     KW_start,    KW_end,
                                KW_center, KW_self_start, KW_self_end, 0},
                     dims[]  = {KW_width,      KW_height,      KW_block, KW_inline,
                                KW_self_block, KW_self_inline, 0};
    bool what                = false;
    for (int k = 0; k < 2; k++) {
        const Tok* t = ps_peek(q);
        if (!t || t->type == TK_COMMA)
            break;
        const Val* v;
        if (t->type == TK_IDENT && str_starts(t->s, S("--")) && n->v == 0) {
            n->v = (f64)atom(t->s);
            q->i++;
            continue;
        }
        if (what)
            return false;
        what = true;
        if (t->type == TK_IDENT) {
            const u16* of = n->op == CO_ANCHOR ? sides : dims;
            while (*of && *of != t->kw)
                of++;
            if (!*of)
                return false;
            n->kw = t->kw;
            q->i++;
        } else if (n->op != CO_ANCHOR)
            return false;
        else if (t->type == TK_PCT) {
            *pct = leaf(q->a, t->num, U_PCT);
            q->i++;
        } else if (t->type != TK_FUNC || !parse_math(q, CAT_PCT, false, CR_ANY, &v))
            return false;
        else {
            CalcNode* in = cnew(q->a, CO_SUM, 1);
            in->k[0]     = v->calc;
            *pct         = in;
        }
    }
    return what || n->op == CO_ANCHOR_SIZE;
}

/**
 * Parse anchor() or anchor-size() from the token after the parenthesis on.
 * @param c (CP*)
 * @param q (PS*)
 * @param op (u8)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* panchor(CP* c, PS* q, u8 op, Type* t) {
    if (c->cat != CAT_LEN || !takes_anchor(q->prop ? atom_str(q->prop) : S(""), op != CO_ANCHOR))
        return NULL;
    CalcNode* n         = cnew(c->a, op, 2);
    const CalcNode* pct = NULL;
    n->n                = 0;
    if (!pasked(q, n, &pct))
        return NULL;
    if (pct)
        n->k[n->n++] = pct;
    const Tok* k = ps_peek(q);
    if (k) {
        const bool alone = !q->i || q->t[q->i - 1].type == TK_FUNC;
        if ((k->type == TK_COMMA) == alone)
            return NULL;
        q->i += !alone;
        k                     = ps_peek(q);
        const bool zero       = k && k->type == TK_NUM && k->num == 0;
        const CalcNode* other = pvalue(c, q, t);
        if (zero && other) {
            other         = leaf(c->a, 0, U_px);
            t->e[CAT_LEN] = 1;
        }
        if (!other || q->i != q->n || !type_is(*t, CAT_LEN))
            return NULL;
        n->k[n->n++] = other;
    }
    *t            = (Type){{0}};
    t->e[CAT_LEN] = 1;
    return n;
}

/**
 * Parse the math function at p; its type goes to `*t`. NULL when it is invalid.
 * @param c (CP*)
 * @param p (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* pfunc(CP* c, PS* p, Type* t) {
    *t    = (Type){{0}};
    int f = fn_find(p->t[p->i].kw);
    if (f < 0 || p->depth > MAX_CALC_DEPTH)
        return NULL;
    const PS at = *p;
    PS q        = ps_enter(p);
    u8 op       = fns[f].op;
    if (fns[f].kw == KW_calc || fns[f].kw == KW__webkit_calc) {
        const CalcNode* k = psum(c, &q, t);
        return k && q.i == q.n ? k : NULL;
    }
    if (!fns[f].max && p->flags & PF_NO_TREE)
        return NULL;
    if (!fns[f].max)
        return q.n == q.i ? cnew(c->a, op, 0) : NULL;
    if (op == CO_MIX)
        return pmix(c, &q, t);
    if (op == CO_ANCHOR || op == CO_ANCHOR_SIZE)
        return panchor(c, &q, op, t);
    if (op == CO_RANDOM)
        return p->flags & PF_NO_TREE ? NULL : prandom(c, (PS*)(uintptr_t)&at, &q, t);
    const u16 strat   = pstrategy(&q, op);
    Nodes v           = {0};
    const CalcNode* r = NULL;
    if (pargs(c, &q, op, &v, t) && (int)v.n >= fns[f].min &&
        (fns[f].max == 127 || (int)v.n <= fns[f].max) && result_type(op, v.n, t))
        r = function_node(c->a, op, strat, v.p, v.n);
    vec_free(&v);
    return r;
}

/**
 * Parse a <calc-value> and set its type; NULL on a syntax or type error.
 * @param c (CP*)
 * @param p (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* pvalue(CP* c, PS* p, Type* t) {
    const Tok* k = ps_peek(p);
    if (!k || ++c->nodes > MAX_CALC_NODES)
        return NULL;
    *t = (Type){{0}};
    switch (k->type) {
    case TK_NUM:
        p->i++;
        return leaf(c->a, k->num, U_NUM);
    case TK_PCT:
        if (!c->pct && c->cat >= CAT_ANGLE)
            return NULL;
        p->i++;
        t->e[c->pct ? c->cat : CAT_PCT] = 1;
        if (c->pct && c->cat == CAT_NUM)
            *t = (Type){{0}};
        return leaf(c->a, k->num, U_PCT);
    case TK_DIM: {
        int u = unit_id(k->s);
        if (u < 0)
            return NULL;
        p->i++;
        t->e[css_units[u].cat] = 1;
        return leaf(c->a, k->num, (u8)u);
    }
    case TK_IDENT:
        if (k->kw == KW_e || k->kw == KW_pi || k->kw == KW_infinity || k->kw == KW__infinity ||
            k->kw == KW_nan) {
            p->i++;
            return leaf(c->a,
                        k->kw == KW_e          ? 2.718281828459045
                        : k->kw == KW_pi       ? PI
                        : k->kw == KW_infinity ? INFINITY
                        : k->kw == KW_nan      ? NAN
                                               : -INFINITY,
                        U_NUM);
        }
        for (int i = 0; i < c->nch; i++)
            if (k->kw && c->ch[i] == k->kw) {
                p->i++;
                CalcNode* r = cnew(c->a, CO_CHANNEL, 0);
                r->kw       = k->kw;
                if (k->kw == KW_size)
                    t->e[CAT_LEN] = 1;
                return r;
            }
        return NULL;
    case TK_LPAREN: {
        if (p->depth > MAX_CALC_DEPTH)
            return NULL;
        PS q              = ps_enter(p);
        const CalcNode* r = psum(c, &q, t);
        return r && q.i == q.n ? r : NULL;
    }
    case TK_FUNC:
        return pfunc(c, p, t);
    default:
        return NULL;
    }
}

/**
 * Join operands into one node; a single operand is returned as it is.
 * @param c (CP*)
 * @param op (u8)
 * @param v (const CalcNode**)
 * @param n (int)
 * @return (const CalcNode*)
 */
static const CalcNode* plist(CP* c, u8 op, const CalcNode** v, int n) {
    if (n == 1)
        return v[0];
    CalcNode* r = cnew(c->a, op, n);
    memcpy(r->k, v, (size_t)n * sizeof *v);
    return r;
}

/**
 * Parse a <calc-product>, adding up unit powers; NULL on an error.
 * @param c (CP*)
 * @param p (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* pproduct(CP* c, PS* p, Type* t) {
    const CalcNode* k = pvalue(c, p, t);
    if (!k)
        return NULL;
    Nodes v = {0};
    vec_push(&v, k);
    for (;;) {
        const Tok* o = ps_peek(p);
        if (!o || o->type != TK_DELIM || (o->s.p[0] != '*' && o->s.p[0] != '/'))
            break;
        bool div = o->s.p[0] == '/';
        p->i++;
        Type u;
        k = pvalue(c, p, &u);
        if (!k) {
            vec_free(&v);
            return NULL;
        }
        for (int i = 1; i < CAT_COUNT; i++) {
            int e = t->e[i] + (div ? -u.e[i] : u.e[i]);
            if (e > 60 || e < -60) {
                vec_free(&v);
                return NULL;
            }
            t->e[i] = (i8)e;
        }
        if (div) {
            CalcNode* r = cnew(c->a, CO_INVERT, 1);
            r->k[0]     = k;
            k           = r;
        }
        vec_push(&v, k);
    }
    const CalcNode* r = plist(c, CO_PRODUCT, v.p, (int)v.n);
    vec_free(&v);
    return r;
}

/**
 * Parse a <calc-sum> whose terms all have one type; NULL on an error.
 * @param c (CP*)
 * @param p (PS*)
 * @param t (Type*)
 * @return (const CalcNode*)
 */
static const CalcNode* psum(CP* c, PS* p, Type* t) {
    const CalcNode* k = pproduct(c, p, t);
    if (!k)
        return NULL;
    Nodes v = {0};
    vec_push(&v, k);
    for (;;) {
        const Tok* o = ps_peek(p);
        if (!o || o->type != TK_DELIM || (o->s.p[0] != '+' && o->s.p[0] != '-'))
            break;
        if (!(o->flags & TF_WS_BEFORE) || p->i + 1 >= p->n ||
            !(p->t[p->i + 1].flags & TF_WS_BEFORE)) {
            vec_free(&v);
            return NULL;
        }
        bool neg = o->s.p[0] == '-';
        p->i++;
        Type u;
        k = pproduct(c, p, &u);
        if (!k || !type_eq(*t, u)) {
            vec_free(&v);
            return NULL;
        }
        if (neg) {
            CalcNode* r = cnew(c->a, CO_NEGATE, 1);
            r->k[0]     = k;
            k           = r;
        }
        vec_push(&v, k);
    }
    const CalcNode* r = plist(c, CO_SUM, v.p, (int)v.n);
    vec_free(&v);
    return r;
}

/**
 * Parse a math function that yields `cat` into a VT_CALC; on failure p does not move.
 * @param p (PS*)
 * @param cat (u8)
 * @param pct (bool)
 * @param range (u16)
 * @param out (const Val**)
 * @return (bool)
 */
bool parse_math(PS* p, u8 cat, bool pct, u16 range, const Val** out) {
    CP c = {.p = p, .a = p->a, .cat = cat, .pct = pct};
    Type t;
    int s             = p->i;
    const CalcNode* n = pfunc(&c, p, &t);
    if (!n || !type_is(t, cat)) {
        p->i = s;
        return false;
    }
    Val* v  = arena_new(p->a, Val);
    v->t    = VT_CALC;
    v->unit = cat;
    v->kw   = range;
    v->calc = calc_simplify(n, NULL, p->a);
    *out    = v;
    return true;
}

/**
 * Parse the calculation of calc-size(), to the end of p; `size` counts if size_ok.
 * @param p (PS*)
 * @param size_ok (bool)
 * @param out (const CalcNode**)
 * @return (bool)
 */
bool parse_calc_size_sum(PS* p, bool size_ok, const CalcNode** out) {
    static const u16 size[] = {KW_size};
    CP c = {.p = p, .a = p->a, .cat = CAT_LEN, .pct = true, .ch = size, .nch = size_ok};
    Type t;
    const CalcNode* n = psum(&c, p, &t);
    if (!n || p->i != p->n || !type_is(t, CAT_LEN))
        return false;
    *out = calc_simplify(n, NULL, p->a);
    return true;
}

/**
 * Make the node of the `size` keyword of calc-size().
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
const CalcNode* calc_size_node(Arena* a) {
    CalcNode* r = cnew(a, CO_CHANNEL, 0);
    r->kw       = KW_size;
    return r;
}

/**
 * Report whether a calculation contains the `size` keyword.
 * @param c (const CalcNode*)
 * @return (bool)
 */
bool calc_has_size(const CalcNode* c) {
    if (c->op == CO_CHANNEL && c->kw == KW_size)
        return true;
    for (int i = 0; i < c->n; i++)
        if (calc_has_size(c->k[i]))
            return true;
    return false;
}

/**
 * Report whether a calculation asks for an anchor.
 * @param c (const CalcNode*)
 * @return (bool)
 */
bool calc_has_anchor(const CalcNode* c) {
    if (c->op == CO_ANCHOR || c->op == CO_ANCHOR_SIZE)
        return true;
    for (int i = 0; i < c->n; i++)
        if (calc_has_anchor(c->k[i]))
            return true;
    return false;
}

/**
 * Return what an anchor function gives without its anchor, or NULL.
 * @param c (const CalcNode*)
 * @return (const CalcNode*)
 */
static const CalcNode* anchor_fallback(const CalcNode* c) {
    const int at = c->op == CO_ANCHOR && !c->kw;
    return c->n > at ? c->k[at] : NULL;
}

/**
 * Report whether a calculation has no value where there are no anchors.
 * @param c (const CalcNode*)
 * @return (bool)
 */
bool calc_needs_anchor(const CalcNode* c) {
    if (c->op == CO_ANCHOR || c->op == CO_ANCHOR_SIZE) {
        const CalcNode* other = anchor_fallback(c);
        return !other || calc_needs_anchor(other);
    }
    for (int i = 0; i < c->n; i++)
        if (calc_needs_anchor(c->k[i]))
            return true;
    return false;
}

/**
 * Replace `size` in a calculation by `by`; the parts without it are shared.
 * @param c (const CalcNode*)
 * @param by (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
const CalcNode* calc_subst_size(const CalcNode* c, const CalcNode* by, Arena* a) {
    if (c->op == CO_CHANNEL && c->kw == KW_size)
        return by;
    if (!c->n)
        return c;
    CalcNode* r = cnew(a, c->op, c->n);
    r->kw       = c->kw;
    for (int i = 0; i < c->n; i++)
        r->k[i] = calc_subst_size(c->k[i], by, a);
    return r;
}

/**
 * c as v[0] * size + v[1] px + v[2] %. false: not of that form.
 * @param c (const CalcNode*)
 * @param v (f64[3])
 * @return (bool)
 */
static bool linear(const CalcNode* c, f64 v[3]) {
    v[0] = v[1] = v[2] = 0;
    f64 k[3];
    switch (c->op) {
    case CO_CHANNEL:
        v[0] = 1;
        return c->kw == KW_size;
    case CO_LEAF:
        if (c->unit != U_px && c->unit != U_PCT)
            return false;
        v[c->unit == U_px ? 1 : 2] = c->v;
        return true;
    case CO_NEGATE:
        if (!linear(c->k[0], v))
            return false;
        for (int i = 0; i < 3; i++)
            v[i] = -v[i];
        return true;
    case CO_SUM:
        for (int j = 0; j < c->n; j++) {
            if (!linear(c->k[j], k))
                return false;
            for (int i = 0; i < 3; i++)
                v[i] += k[i];
        }
        return true;
    case CO_PRODUCT: {
        f64 f             = 1;
        const CalcNode* x = NULL;
        for (int j = 0; j < c->n; j++) {
            if (c->k[j]->op == CO_LEAF && c->k[j]->unit == U_NUM)
                f *= c->k[j]->v;
            else if (x)
                return false;
            else
                x = c->k[j];
        }
        if (!x || !linear(x, v))
            return false;
        for (int i = 0; i < 3; i++)
            v[i] *= f;
        return true;
    }
    default:
        return false;
    }
}

/**
 * Count the nodes of a calculation, giving up near `max`.
 * @param c (const CalcNode*)
 * @param max (int)
 * @return (int)
 */
static int count_nodes(const CalcNode* c, int max) {
    int n = 1;
    for (int i = 0; i < c->n && n < max; i++)
        n += count_nodes(c->k[i], max - n);
    return n;
}

/**
 * Nesting repeats the inner calculation as often as the outer one says `size`, which doubles with
 * every level. So like terms are put together.
 * @param c (const CalcNode*)
 * @param by (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
const CalcNode* calc_nest_size(const CalcNode* c, const CalcNode* by, Arena* a) {
    f64 x[3], y[3];
    if (linear(c, x) && linear(by, y)) {
        const f64 size = x[0] * y[0], px = x[0] * y[1] + x[1], pct = x[0] * y[2] + x[2];
        CalcNode *s = cnew(a, CO_SUM, 3), *p = cnew(a, CO_PRODUCT, 2);
        p->k[0] = leaf(a, size, U_NUM);
        p->k[1] = calc_size_node(a);
        s->n    = 0;
        if (size != 0)
            s->k[s->n++] = p;
        if (pct != 0)
            s->k[s->n++] = leaf(a, pct, U_PCT);
        if (px != 0 || !s->n)
            s->k[s->n++] = leaf(a, px, U_px);
        return calc_simplify(s, NULL, a);
    }
    if (count_nodes(c, MAX_CALC_NODES) >= MAX_CALC_NODES ||
        count_nodes(by, MAX_CALC_NODES) >= MAX_CALC_NODES)
        return NULL;
    const CalcNode* r = calc_simplify(calc_subst_size(c, by, a), NULL, a);
    return count_nodes(r, MAX_CALC_NODES) < MAX_CALC_NODES ? r : NULL;
}

/**
 * Parse a colour channel, which may name channels of the origin colour; NULL when invalid.
 * @param p (PS*)
 * @param ch (const u16*)
 * @param nch (int)
 * @param angle_ok (bool)
 * @param cat (Cat*)
 * @return (const CalcNode*)
 */
const CalcNode* parse_calc_channels(PS* p, const u16* ch, int nch, bool angle_ok, Cat* cat) {
    CP c = {.p = p, .a = p->a, .cat = CAT_NUM, .ch = ch, .nch = nch};
    Type t;
    int s             = p->i;
    const CalcNode* n = p->t[p->i].type == TK_FUNC ? pfunc(&c, p, &t) : pvalue(&c, p, &t);
    *cat              = CAT_NUM;
    if (n && (type_is(t, CAT_NUM) || (*cat = CAT_PCT, type_is(t, CAT_PCT)) ||
              (*cat = CAT_ANGLE, angle_ok && type_is(t, CAT_ANGLE))))
        return calc_simplify(n, NULL, p->a);
    p->i = s;
    return NULL;
}

/**
 * Round `a` to a multiple of `b` by a round() strategy, with the infinities of css-values-4.
 * @param how (u16)
 * @param a (f64)
 * @param b (f64)
 * @return (f64)
 */
static f64 do_round(u16 how, f64 a, f64 b) {
    if (b == 0)
        return NAN;
    if (isinf(a))
        return isinf(b) ? NAN : a;
    if (isinf(b)) {
        if (how == KW_up)
            return a > 0 ? INFINITY : a == 0 ? a : -0.0;
        if (how == KW_down)
            return a < 0 ? -INFINITY : a == 0 ? a : 0.0;
        return copysign(0.0, a);
    }
    f64 q = a / b, lo = floor(q) * b, hi = ceil(q) * b;
    if (lo > hi) {
        f64 t = lo;
        lo    = hi;
        hi    = t;
    }
    if (lo == a || hi == a)
        return a;
    f64 r;
    switch (how) {
    case KW_up:
        r = hi;
        break;
    case KW_down:
        r = lo;
        break;
    case KW_to_zero:
        r = fabs(lo) < fabs(hi) ? lo : hi;
        break;
    default:
        r = a - lo < hi - a ? lo : hi;
    }
    return r == 0 ? copysign(0.0, a) : r;
}

/**
 * op applied to canonical numbers. Angles in degrees.
 * @param c (const CalcNode*)
 * @param v (const f64*)
 * @param n (int)
 * @param cats (const u8*)
 * @param out (f64*)
 * @return (bool)
 */
static bool apply(const CalcNode* c, const f64* v, int n, const u8* cats, f64* out) {
    f64 r = n ? v[0] : 0;
    switch (c->op) {
    case CO_SUM:
        for (int i = 1; i < n; i++)
            r += v[i];
        break;
    case CO_PRODUCT:
        for (int i = 1; i < n; i++)
            r *= v[i];
        break;
    case CO_NEGATE:
        r = -r;
        break;
    case CO_INVERT:
        r = 1 / r;
        break;
    case CO_MIN:
        for (int i = 1; i < n; i++)
            r = isnan(r) || isnan(v[i]) ? NAN : MIN(r, v[i]);
        break;
    case CO_MAX:
        for (int i = 1; i < n; i++)
            r = isnan(r) || isnan(v[i]) ? NAN : MAX(r, v[i]);
        break;
    case CO_CLAMP: {
        bool nolo = c->k[0]->op == CO_NONE, nohi = c->k[2]->op == CO_NONE;
        r = v[1];
        if (isnan(r) || (!nolo && isnan(v[0])) || (!nohi && isnan(v[2]))) {
            r = NAN;
            break;
        }
        if (!nohi)
            r = MIN(r, v[2]);
        if (!nolo)
            r = MAX(r, v[0]);
        break;
    }
    case CO_ROUND:
        r = do_round(c->kw, v[0], n > 1 ? v[1] : 1);
        break;
    case CO_MOD:
    case CO_REM:
        if (v[1] == 0 || isinf(v[0]) || isnan(v[0]) || isnan(v[1])) {
            r = NAN;
            break;
        }
        if (isinf(v[1])) {
            r = c->op == CO_MOD && signbit(v[0]) != signbit(v[1]) ? NAN : v[0];
            break;
        }
        r = fmod(v[0], v[1]);
        if (c->op == CO_MOD) {
            if (r != 0 && (r < 0) != (v[1] < 0))
                r += v[1];
            if (r == 0)
                r = copysign(0.0, v[1]);
        }
        break;
    case CO_ABS:
        r = fabs(r);
        break;
    case CO_SIGN:
        r = isnan(r) ? NAN : r > 0 ? 1 : r < 0 ? -1 : r;
        break;
    case CO_SIN:
    case CO_COS:
    case CO_TAN: {
        f64 d = cats[0] == CAT_ANGLE ? r : r * 180 / PI, m = fmod(d, 360);
        if (c->op == CO_SIN)
            r = fmod(d, 180) == 0                 ? copysign(0.0, d)
                : m == 90 || m == -270            ? 1
                : m == -90 || m == 270            ? -1
                : fabs(m) == 30 || fabs(m) == 150 ? copysign(0.5, m)
                                                  : sin(d * PI / 180);
        else if (c->op == CO_COS)
            r = m == 0                            ? 1
                : fabs(m) == 180                  ? -1
                : fabs(m) == 90 || fabs(m) == 270 ? 0
                : fabs(m) == 60 || fabs(m) == 300 ? 0.5
                                                  : cos(d * PI / 180);
        else
            r = fmod(d, 180) == 0                               ? copysign(0.0, d)
                : m == 90 || m == -270                          ? INFINITY
                : m == -90 || m == 270                          ? -INFINITY
                : m == 45 || m == 225 || m == -135 || m == -315 ? 1
                : m == -45 || m == -225 || m == 135 || m == 315 ? -1
                                                                : tan(d * PI / 180);
        break;
    }
    case CO_ASIN:
        r = asin(r) * 180 / PI;
        break;
    case CO_ACOS:
        r = acos(r) * 180 / PI;
        break;
    case CO_ATAN:
        r = atan(r) * 180 / PI;
        break;
    case CO_ATAN2:
        r = atan2(v[0], v[1]) * 180 / PI;
        break;
    case CO_POW:
        r = fabs(v[0]) == 1 && isinf(v[1]) ? NAN : pow(v[0], v[1]);
        break;
    case CO_SQRT:
        r = sqrt(r);
        break;
    case CO_HYPOT: {
        f64 s = 0;
        for (int i = 0; i < n; i++)
            s = hypot(s, v[i]);
        r = s;
        break;
    }
    case CO_LOG:
        r = n > 1 ? log(v[0]) / log(v[1]) : log(r);
        break;
    case CO_EXP:
        r = exp(r);
        break;
    case CO_PROGRESS:
        r = v[0] == v[1] ? 0 : (v[0] - v[1]) / (v[2] - v[1]);
        if (v[1] == v[2])
            r = c->kw != KW_no_clamp || v[0] == v[1] ? 0 : v[0] > v[1] ? INFINITY : -INFINITY;
        else if (c->kw != KW_no_clamp)
            r = CLAMP(r, 0, 1);
        break;
    default:
        return false;
    }
    *out = r;
    return true;
}

/**
 * Weights in percent, NAN where there is none: these share what is left, and more than 100 in all
 * is scaled down.
 * @param w (f64*)
 * @param n (int)
 * @return (void)
 */
static void mix_weights(f64* w, int n) {
    f64 sum  = 0;
    int none = 0;
    for (int i = 0; i < n; i++)
        if (isnan(w[i]))
            none++;
        else
            sum += w[i] = CLAMP(w[i], 0, 100);
    for (int i = 0; i < n; i++)
        if (isnan(w[i]))
            w[i] = MAX(100 - sum, 0) / none;
        else if (sum > 100)
            w[i] *= 100 / sum;
}

/**
 * Evaluate an anchor function, or its fallback where there is no anchor.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param out (f64*)
 * @return (bool)
 */
static bool ev_anchor(const CalcNode* c, const CalcEnv* env, f64* out) {
    if (env && env->anchor && env->anchor(env->ud, c, out))
        return true;
    u8 cat;
    const CalcNode* other = anchor_fallback(c);
    return other && ev(other, env, out, &cat);
}

/**
 * Evaluate a function whose value comes from the page.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param out (f64*)
 * @param cat (u8*) CAT_NUM so far
 * @return (bool)
 */
static bool ev_asked(const CalcNode* c, const CalcEnv* env, f64* out, u8* cat) {
    if (c->op != CO_ANCHOR && c->op != CO_ANCHOR_SIZE)
        return env && env->unit &&
               env->unit(env->ud, (u8)(UX_SIBLING_INDEX + c->op - CO_SIBLING_INDEX), out);
    *cat = CAT_LEN;
    return ev_anchor(c, env, out);
}

/**
 * Evaluate a calculation in canonical units and tell its category; false when it stays symbolic.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param out (f64*)
 * @param cat (u8*)
 * @return (bool)
 */
static bool ev(const CalcNode* c, const CalcEnv* env, f64* out, u8* cat) {
    *cat = CAT_NUM;
    switch (c->op) {
    case CO_LEAF: {
        const UnitDef* u = &css_units[c->unit];
        *cat             = u->cat;
        if (c->unit == U_PCT) {
            if (env && env->raw_pct) {
                *out = c->v;
                return true;
            }
            if (!env || !env->has_basis)
                return false;
            *out = c->v / 100 * env->basis;
            return true;
        }
        if (u->factor != 0) {
            *out = c->v * u->factor * (env && env->zoom > 0 && u->cat == CAT_LEN ? env->zoom : 1);
            return true;
        }
        f64 px;
        if (!env || !env->unit || !env->unit(env->ud, c->unit, &px))
            return false;
        *out = c->v * px;
        return true;
    }
    case CO_CHANNEL:
        if (c->kw == KW_size)
            *cat = CAT_LEN;
        return env && env->channel && env->channel(env->ud, c->kw, out);
    case CO_NONE:
        *out = 0;
        return true;
    case CO_RANDOM: {
        f64 b, lo, hi, step = 0;
        u8 k;
        const bool has = c->k[2]->op != CO_NONE;
        if (!random_base(c, env, &b) || !ev(c->k[0], env, &lo, cat) || !ev(c->k[1], env, &hi, &k) ||
            (has && !ev(c->k[2], env, &step, &k)))
            return false;
        *out = random_in(b, lo, hi, step, has);
        return true;
    }
    case CO_MIX: {
        const int n = c->n / 2;
        f64 *w = xreallocarray(NULL, (size_t)n, sizeof *w), sum = 0;
        CalcEnv pe = env ? *env : (CalcEnv){0};
        pe.raw_pct = true;
        bool ok    = true;
        u8 k;
        for (int i = 0; i < n && ok; i++)
            if (c->k[2 * i + 1]->op == CO_NONE)
                w[i] = NAN;
            else
                ok = ev(c->k[2 * i + 1], &pe, &w[i], &k) && !isnan(w[i]);
        if (ok)
            mix_weights(w, n);
        for (int i = 0; i < n && ok; i++) {
            f64 x = 0;
            ok    = ev(c->k[2 * i], env, &x, i ? &k : cat);
            if (w[i] != 0)
                sum += x * w[i] / 100;
        }
        free(w);
        *out = sum;
        return ok;
    }
    case CO_ANCHOR:
    case CO_ANCHOR_SIZE:
    case CO_SIBLING_INDEX:
    case CO_SIBLING_COUNT:
        return ev_asked(c, env, out, cat);
    default: {
        f64 sv[16], *v   = c->n > 16 ? xreallocarray(NULL, (size_t)c->n, sizeof *v) : sv;
        u8 sc[16], *cats = c->n > 16 ? xmalloc((size_t)c->n) : sc;
        bool ok = true;
        for (int i = 0; ok && i < c->n; i++)
            ok = ev(c->k[i], env, &v[i], &cats[i]);
        if (ok)
            ok = apply(c, v, c->n, cats, out);
        if (ok) {
            *cat = c->n ? cats[0] : CAT_NUM;
            if (c->op == CO_PRODUCT)
                for (int i = 0; i < c->n; i++)
                    if (cats[i] != CAT_NUM)
                        *cat = cats[i];
            if (c->op >= CO_ASIN && c->op <= CO_ATAN2)
                *cat = CAT_ANGLE;
            else if ((c->op >= CO_SIN && c->op <= CO_TAN) || c->op == CO_SIGN ||
                     (c->op >= CO_POW && c->op != CO_HYPOT))
                *cat = CAT_NUM;
        }
        if (v != sv)
            free(v);
        if (cats != sc)
            free(cats);
        return ok;
    }
    }
}

/**
 * Evaluate a calculation in canonical units; false when something in it cannot be resolved.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param out (f64*)
 * @return (bool)
 */
bool calc_eval(const CalcNode* c, const CalcEnv* env, f64* out) {
    u8 cat;
    return ev(c, env, out, &cat);
}

/**
 * Rank an operand for serialization: number, percentage, dimension, then anything else.
 * @param c (const CalcNode*)
 * @return (int)
 */
static int sort_rank(const CalcNode* c) {
    return c->op != CO_LEAF ? 3 : c->unit == U_NUM ? 0 : c->unit == U_PCT ? 1 : 2;
}

/**
 * Net category of a product of leaves; -1 when it is not a plain number or single dimension.
 * @param v (const CalcNode* const*)
 * @param n (int)
 * @return (int)
 */
static int product_cat(const CalcNode* const* v, int n) {
    int e[CAT_COUNT] = {0};
    for (int i = 0; i < n; i++) {
        const CalcNode* k = v[i];
        int s             = 1;
        if (k->op == CO_INVERT) {
            k = k->k[0];
            s = -1;
        }
        if (k->op != CO_LEAF || k->unit == U_PCT || css_units[k->unit].factor == 0)
            return -1;
        e[css_units[k->unit].cat] += s;
    }
    int cat = CAT_NUM;
    for (int i = 1; i < CAT_COUNT; i++)
        if (e[i]) {
            if (e[i] != 1 || cat)
                return -1;
            cat = i;
        }
    return cat;
}

/**
 * Return the canonical unit of a calculation's result, as far as a zero of that kind needs it.
 * @param c (const CalcNode*)
 * @return (u8)
 */
static u8 unit_of(const CalcNode* c) {
    if (c->op == CO_LEAF)
        return c->unit == U_PCT || c->unit == U_NUM ? c->unit : cat_unit(css_units[c->unit].cat);
    for (int i = 0; i < c->n; i++) {
        const u8 u = c->k[i]->op == CO_NONE ? U_NUM : unit_of(c->k[i]);
        if (u != U_NUM || c->op != CO_PRODUCT)
            return u;
    }
    return U_NUM;
}

static const CalcNode* simp(const CalcNode* c, const CalcEnv* env, Arena* a);

/**
 * Simplify calc-mix(): normalize known weights, drop zero ones, add up like leaves.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_mix(const CalcNode* c, const CalcEnv* env, Arena* a) {
    const int n = c->n / 2;
    CalcNode* r = cnew(a, CO_MIX, c->n);
    f64* w      = arena_array(a, f64, n);
    bool known = true, same = true;
    for (int i = 0; i < n; i++) {
        const CalcNode* x = c->k[2 * i + 1];
        r->k[2 * i]       = simp(c->k[2 * i], env, a);
        if (x->op == CO_SUM && env) {
            const CalcNode* y = simp(x->k[0], env, a);
            if (y->op == CO_LEAF)
                x = y;
            else {
                CalcNode* s = cnew(a, CO_SUM, 1);
                s->k[0]     = y;
                x           = s;
            }
        }
        r->k[2 * i + 1] = x;
        w[i]            = x->op == CO_LEAF ? x->v : NAN;
        known &= x->op == CO_LEAF || x->op == CO_NONE;
    }
    if (!known)
        return r;
    mix_weights(w, n);
    int m   = 0;
    f64 sum = 0;
    for (int i = 0; i < n; i++) {
        if (w[i] == 0)
            continue;
        r->k[2 * m]     = r->k[2 * i];
        r->k[2 * m + 1] = leaf(a, w[i], U_PCT);
        same &= r->k[2 * m]->op == CO_LEAF && r->k[2 * m]->unit == r->k[0]->unit;
        if (same)
            sum += r->k[2 * m]->v * w[i] / 100;
        w[m++] = w[i];
    }
    if (!m)
        return leaf(a, 0, unit_of(c->k[0]));
    if (same)
        return leaf(a, sum, r->k[0]->unit);
    if (m == 1 && w[0] == 100)
        return r->k[0];
    r->n = 2 * m;
    return r;
}

/**
 * Simplify random(); once its base is known the choice is fixed in the node.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_random(const CalcNode* c, const CalcEnv* env, Arena* a) {
    CalcNode* r = cnew(a, CO_RANDOM, 4);
    r->v        = c->v;
    bool leaves = true;
    for (int i = 0; i < 3; i++) {
        r->k[i] = simp(c->k[i], env, a);
        if (r->k[i]->op != CO_NONE)
            leaves &= r->k[i]->op == CO_LEAF && r->k[i]->unit == r->k[0]->unit;
    }
    r->k[3] = c->k[3];
    if (r->k[3]->op == CO_SUM) {
        CalcNode* s = cnew(a, CO_SUM, 1);
        s->k[0]     = simp(c->k[3]->k[0], env, a);
        r->k[3]     = s;
    }
    f64 b;
    if ((r->k[3]->op == CO_LEAF || env) && random_base(r, env, &b)) {
        r->k[3] = leaf(a, b, U_NUM);
        if (leaves && r->k[0]->unit != U_PCT)
            return leaf(a, random_in(b, r->k[0]->v, r->k[1]->v, r->k[2]->v, r->k[2]->op != CO_NONE),
                        r->k[0]->unit);
    }
    return r;
}

/**
 * Convert a leaf to its canonical unit where the environment allows, zooming lengths.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_leaf(const CalcNode* c, const CalcEnv* env, Arena* a) {
    const UnitDef* u = &css_units[c->unit];
    if (c->unit == U_NUM || c->unit == U_PCT)
        return c;
    if (env && env->zoom > 0 && env->zoom != 1 && u->factor != 0 && u->cat == CAT_LEN)
        return leaf(a, c->v * u->factor * env->zoom, U_px);
    if (u->factor != 0)
        return c->unit == cat_unit(u->cat) ? c : leaf(a, c->v * u->factor, cat_unit(u->cat));
    f64 px;
    return env && env->unit && env->unit(env->ud, c->unit, &px) ? leaf(a, c->v * px, U_px) : c;
}

/**
 * Negate a simplified node; a sum is negated term by term, so that nested sums flatten.
 * @param n (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_negate(const CalcNode* n, Arena* a) {
    const CalcNode* k = n->k[0];
    if (k->op == CO_LEAF)
        return leaf(a, -k->v, k->unit);
    if (k->op == CO_NEGATE)
        return k->k[0];
    if (k->op != CO_SUM)
        return n;
    CalcNode* s = cnew(a, CO_SUM, k->n);
    for (int i = 0; i < s->n; i++) {
        CalcNode* m = cnew(a, CO_NEGATE, 1);
        m->k[0]     = k->k[i];
        s->k[i]     = m->k[0]->op == CO_LEAF ? leaf(a, -m->k[0]->v, m->k[0]->unit) : m;
    }
    return s;
}

/**
 * Flatten a sum of simplified terms and add up the leaves of each unit.
 * @param n (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_sum(const CalcNode* n, Arena* a) {
    Nodes v = {0};
    for (int i = 0; i < n->n; i++) {
        const CalcNode* k = n->k[i];
        for (int j = 0; j < (k->op == CO_SUM ? k->n : 1); j++) {
            const CalcNode* x = k->op == CO_SUM ? k->k[j] : k;
            size_t m          = 0;
            if (x->op == CO_LEAF)
                for (; m < v.n; m++)
                    if (v.p[m]->op == CO_LEAF && v.p[m]->unit == x->unit)
                        break;
            if (x->op == CO_LEAF && m < v.n)
                v.p[m] = leaf(a, v.p[m]->v + x->v, x->unit);
            else
                vec_push(&v, x);
        }
    }
    const CalcNode* res = v.p[0];
    if (v.n > 1) {
        CalcNode* s = cnew(a, CO_SUM, (int)v.n);
        memcpy(s->k, v.p, v.n * sizeof *v.p);
        res = s;
    }
    vec_free(&v);
    return res;
}

/**
 * Multiply factors by a number where the result is a leaf or a sum of leaves; NULL otherwise.
 * @param v (const CalcNode**)
 * @param n (size_t)
 * @param num (f64)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* fold_product(const CalcNode** v, size_t n, f64 num, Arena* a) {
    if (!n)
        return leaf(a, num, U_NUM);
    if (n == 1 && v[0]->op == CO_LEAF)
        return leaf(a, v[0]->v * num, v[0]->unit);
    if (n == 1 && v[0]->op == CO_SUM) {
        bool all = true;
        for (int i = 0; i < v[0]->n; i++)
            all &= v[0]->k[i]->op == CO_LEAF;
        if (all) {
            CalcNode* s = cnew(a, CO_SUM, v[0]->n);
            for (int i = 0; i < s->n; i++)
                s->k[i] = leaf(a, v[0]->k[i]->v * num, v[0]->k[i]->unit);
            return s;
        }
    }
    int cat = product_cat(v, (int)n);
    if (cat < 0)
        return NULL;
    f64 x = num;
    for (size_t i = 0; i < n; i++) {
        if (v[i]->op == CO_INVERT)
            x /= v[i]->k[0]->v;
        else
            x *= v[i]->v;
    }
    return leaf(a, x, cat_unit((u8)cat));
}

/**
 * Flatten a product of simplified factors, its numbers multiplied into one in front.
 * @param n (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_product(const CalcNode* n, Arena* a) {
    Nodes v = {0};
    f64 num = 1;
    for (int i = 0; i < n->n; i++) {
        const CalcNode* k = n->k[i];
        for (int j = 0; j < (k->op == CO_PRODUCT ? k->n : 1); j++) {
            const CalcNode* x = k->op == CO_PRODUCT ? k->k[j] : k;
            if (x->op == CO_LEAF && x->unit == U_NUM)
                num *= x->v;
            else
                vec_push(&v, x);
        }
    }
    const CalcNode* res = fold_product(v.p, v.n, num, a);
    if (!res && num == 1 && v.n == 1)
        res = v.p[0];
    if (!res) {
        bool keep   = num != 1;
        CalcNode* s = cnew(a, CO_PRODUCT, (int)v.n + keep);
        if (keep)
            s->k[0] = leaf(a, num, U_NUM);
        memcpy(s->k + keep, v.p, v.n * sizeof *v.p);
        res = s;
    }
    vec_free(&v);
    return res;
}

/**
 * Test whether the result of a math function has the unit of its arguments.
 * @param op (u8)
 * @return (bool)
 */
static bool keeps_unit(u8 op) {
    return op == CO_MIN || op == CO_MAX || op == CO_CLAMP || op == CO_ROUND || op == CO_MOD ||
           op == CO_REM || op == CO_HYPOT || op == CO_ABS;
}

/**
 * Evaluate a function whose arguments are all known; NULL when their units are not. Arguments of
 * one relative unit suffice for functions that keep the unit, but not percentages, as the sign
 * of what they refer to could matter.
 * @param n (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* fold_function(const CalcNode* n, Arena* a) {
    if (!n->n)
        return NULL;
    const u8 op = n->op, unit = n->k[n->k[0]->op == CO_NONE ? 1 : 0]->unit;
    bool same = true, canon = true;
    for (int i = 0; i < n->n; i++) {
        const CalcNode* k = n->k[i];
        if (k->op == CO_NONE)
            continue;
        if (k->op != CO_LEAF)
            return NULL;
        canon &= css_units[k->unit].factor != 0 && k->unit != U_PCT;
        same &= k->unit == unit;
    }
    bool keeps = keeps_unit(op);
    if (!canon && !(same && unit != U_PCT && (keeps || op == CO_ATAN2 || op == CO_SIGN)))
        return NULL;
    f64 r, sv[16], *v = n->n > 16 ? xreallocarray(NULL, (size_t)n->n, sizeof *v) : sv;
    u8 cats[2] = {css_units[unit].cat, 0};
    for (int i = 0; i < n->n; i++)
        v[i] = n->k[i]->v;
    bool ok = apply(n, v, n->n, cats, &r);
    if (v != sv)
        free(v);
    if (!ok)
        return NULL;
    return leaf(a, r, keeps ? unit : op >= CO_ASIN && op <= CO_ATAN2 ? U_deg : U_NUM);
}

/**
 * Simplify the fallback of an anchor function.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_anchor(const CalcNode* c, const CalcEnv* env, Arena* a) {
    const CalcNode* other = anchor_fallback(c);
    if (!other)
        return c;
    CalcNode* n        = cnew(a, c->op, c->n);
    const CalcNode** k = n->k;
    memcpy(k, c->k, (size_t)c->n * sizeof *k);
    *n          = *c;
    n->k        = k;
    k[c->n - 1] = simp(other, env, a);
    return n;
}

/**
 * Simplify one of the functions whose arguments are not all calculations; NULL: it is another one.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp_special(const CalcNode* c, const CalcEnv* env, Arena* a) {
    switch (c->op) {
    case CO_MIX:
        return simp_mix(c, env, a);
    case CO_RANDOM:
        return simp_random(c, env, a);
    case CO_ANCHOR:
    case CO_ANCHOR_SIZE:
        return simp_anchor(c, env, a);
    default:
        return NULL;
    }
}

/**
 * Simplify a calculation as css-values-4 describes, with what `env` can resolve; it may be NULL.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
static const CalcNode* simp(const CalcNode* c, const CalcEnv* env, Arena* a) {
    f64 r;
    if (c->op == CO_LEAF)
        return simp_leaf(c, env, a);
    if (c->op == CO_CHANNEL)
        return env && env->channel && env->channel(env->ud, c->kw, &r)
                   ? leaf(a, r, c->kw == KW_size ? U_px : U_NUM)
                   : c;
    if (c->op == CO_NONE)
        return c;
    const CalcNode* own = simp_special(c, env, a);
    if (own)
        return own;
    if (c->op >= CO_SIBLING_INDEX)
        return env && env->unit &&
                       env->unit(env->ud, (u8)(UX_SIBLING_INDEX + c->op - CO_SIBLING_INDEX), &r)
                   ? leaf(a, r, U_NUM)
                   : c;
    CalcNode* n = cnew(a, c->op, c->n);
    n->kw       = c->kw;
    for (int i = 0; i < c->n; i++)
        n->k[i] = simp(c->k[i], env, a);
    switch (c->op) {
    case CO_NEGATE:
        return simp_negate(n, a);
    case CO_INVERT:
        if (n->k[0]->op == CO_LEAF && n->k[0]->unit == U_NUM)
            return leaf(a, 1 / n->k[0]->v, U_NUM);
        return n->k[0]->op == CO_INVERT ? n->k[0]->k[0] : n;
    case CO_SUM:
        return simp_sum(n, a);
    case CO_PRODUCT:
        return simp_product(n, a);
    default:
        break;
    }
    const CalcNode* f = fold_function(n, a);
    if (f)
        return f;
    return (c->op == CO_MIN || c->op == CO_MAX) && n->n == 1 ? n->k[0] : n;
}

/**
 * Simplify a calculation into arena `a`; it may share nodes. `env` may be NULL.
 * @param c (const CalcNode*)
 * @param env (const CalcEnv*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
const CalcNode* calc_simplify(const CalcNode* c, const CalcEnv* env, Arena* a) {
    return simp(c, env, a);
}

/**
 * Copy a calculation into arena `a`, sharing nothing.
 * @param c (const CalcNode*)
 * @param a (Arena*)
 * @return (const CalcNode*)
 */
const CalcNode* calc_copy(const CalcNode* c, Arena* a) {
    CalcNode* n        = cnew(a, c->op, c->n);
    const CalcNode** k = n->k;
    *n                 = *c;
    n->k               = k;
    for (int i = 0; i < c->n; i++)
        n->k[i] = calc_copy(c->k[i], a);
    return n;
}

/**
 * Append a number with its unit; infinities and NaN are written as products with 1 unit.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
static void put_leaf(Buf* b, const CalcNode* c) {
    if (isnan(c->v) || isinf(c->v)) {
        buf_puts(b, isnan(c->v) ? S("NaN") : c->v < 0 ? S("-infinity") : S("infinity"));
        if (c->unit != U_NUM) {
            buf_puts(b, S(" * 1"));
            buf_puts(b, str_c(css_units[c->unit].name));
        }
        return;
    }
    css_put_num(b, c->v);
    if (c->unit != U_NUM)
        buf_puts(b, str_c(css_units[c->unit].name));
}

static void put_node(Buf* b, const CalcNode* c, bool paren);

/**
 * Append the operands of a sum or product in canonical order: numbers, percentages, dimensions by
 * unit name, then the rest as written.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
static void put_operands(Buf* b, const CalcNode* c) {
    const CalcNode *sv[32], **v = c->n > 32 ? xreallocarray(NULL, (size_t)c->n, sizeof *v) : sv;
    memcpy(v, c->k, (size_t)c->n * sizeof *v);
    for (int i = 1; i < c->n; i++)
        for (int j = i; j > 0; j--) {
            int ra = sort_rank(v[j - 1]), rb = sort_rank(v[j]);
            if (ra < rb || (ra == rb && (ra != 2 || strcmp(css_units[v[j - 1]->unit].name,
                                                           css_units[v[j]->unit].name) <= 0)))
                break;
            const CalcNode* t = v[j];
            v[j]              = v[j - 1];
            v[j - 1]          = t;
        }
    for (int i = 0; i < c->n; i++) {
        const CalcNode* k = v[i];
        if (i && c->op == CO_SUM) {
            bool neg = k->op == CO_NEGATE || (k->op == CO_LEAF && k->v < 0 && !isinf(k->v));
            buf_puts(b, neg ? S(" - ") : S(" + "));
            if (neg && k->op == CO_NEGATE)
                k = k->k[0];
            else if (neg) {
                CalcNode m = *k;
                m.v        = -m.v;
                put_leaf(b, &m);
                continue;
            }
        } else if (i) {
            buf_puts(b, k->op == CO_INVERT ? S(" / ") : S(" * "));
            if (k->op == CO_INVERT)
                k = k->k[0];
        }
        put_node(b, k, true);
    }
    if (v != sv)
        free(v);
}

/**
 * Append what random() is keyed by: a fixed base, or a name, element-scoped and the default name.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
static void put_random_key(Buf* b, const CalcNode* c) {
    if (c->k[3]->op != CO_NONE) {
        buf_puts(b, S("fixed "));
        if (c->k[3]->op == CO_LEAF)
            put_leaf(b, c->k[3]);
        else
            calc_put(b, c->k[3]->k[0], false);
        return;
    }
    const Str name  = atom_str((Atom)(c->v / 2));
    const bool each = fmod(c->v, 2) != 0;
    Str own = S(""), ua = name;
    if (str_starts(name, S("--"))) {
        const ptrdiff_t sp = str_find(name, S(" ua-"));
        own                = sp < 0 ? name : str_sub(name, 0, (size_t)sp);
        ua                 = sp < 0 ? S("") : str_sub(name, (size_t)sp + 1, name.n);
    }
    if (own.n)
        css_put_ident(b, own);
    if (each) {
        if (own.n)
            buf_putc(b, ' ');
        buf_puts(b, S("element-scoped"));
    }
    if (ua.n) {
        if (own.n || each)
            buf_putc(b, ' ');
        css_put_ident(b, ua);
    }
}

/**
 * Append the arguments of an anchor function.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
static void put_anchor_args(Buf* b, const CalcNode* c) {
    const size_t from = b->n;
    if (c->v != 0)
        css_put_ident(b, atom_str((Atom)c->v));
    const bool pct = c->op == CO_ANCHOR && !c->kw;
    if (b->n > from && (pct || c->kw))
        buf_putc(b, ' ');
    if (pct)
        calc_put(b, c->k[0], c->k[0]->op == CO_LEAF);
    else if (c->kw)
        buf_puts(b, kw_str(c->kw));
    const CalcNode* other = anchor_fallback(c);
    if (!other)
        return;
    if (b->n > from)
        buf_puts(b, S(", "));
    calc_put(b, other, other->op == CO_LEAF);
}

/**
 * Append a math function with its arguments.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
static void put_function(Buf* b, const CalcNode* c) {
    for (size_t i = 0; i < ARRAY_LEN(fns); i++)
        if (fns[i].op == c->op && fns[i].kw != KW_calc) {
            buf_puts(b, kw_str(fns[i].kw));
            break;
        }
    buf_putc(b, '(');
    if (c->op == CO_RANDOM) {
        put_random_key(b, c);
        for (int i = 0; i < 3; i++)
            if (c->k[i]->op != CO_NONE) {
                buf_puts(b, S(", "));
                put_node(b, c->k[i], false);
            }
        buf_putc(b, ')');
        return;
    }
    if (c->op == CO_ANCHOR || c->op == CO_ANCHOR_SIZE) {
        put_anchor_args(b, c);
        buf_putc(b, ')');
        return;
    }
    if (c->kw && c->kw != KW_nearest) {
        buf_puts(b, kw_str(c->kw));
        buf_puts(b, c->kw == KW_no_clamp ? S(" ") : S(", "));
    }
    for (int i = 0; i < c->n; i++) {
        if (c->op == CO_MIX && i & 1) {
            const CalcNode* w = c->k[i];
            if (w->op == CO_NONE)
                continue;
            buf_putc(b, ' ');
            if (w->op == CO_LEAF)
                put_leaf(b, w);
            else
                calc_put(b, w->k[0], false);
            continue;
        }
        if (i)
            buf_puts(b, S(", "));
        put_node(b, c->k[i], false);
    }
    buf_putc(b, ')');
}

/**
 * Append a calculation without calc() around it; `paren` puts an operation in parentheses.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @param paren (bool)
 * @return (void)
 */
static void put_node(Buf* b, const CalcNode* c, bool paren) {
    switch (c->op) {
    case CO_LEAF:
        put_leaf(b, c);
        return;
    case CO_CHANNEL:
        buf_puts(b, kw_str(c->kw));
        return;
    case CO_NONE:
        buf_puts(b, S("none"));
        return;
    case CO_NEGATE:
    case CO_INVERT:
    case CO_SUM:
    case CO_PRODUCT:
        if (paren)
            buf_putc(b, '(');
        if (c->op == CO_NEGATE || c->op == CO_INVERT) {
            buf_puts(b, c->op == CO_NEGATE ? S("-1 * ") : S("1 / "));
            put_node(b, c->k[0], true);
        } else
            put_operands(b, c);
        if (paren)
            buf_putc(b, ')');
        return;
    default:
        put_function(b, c);
    }
}

/**
 * Append a calculation inside the math function it needs; computed plain leaves get none.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @param computed (bool)
 * @return (void)
 */
void calc_put(Buf* b, const CalcNode* c, bool computed) {
    if (computed && c->op == CO_LEAF && isfinite(c->v)) {
        put_leaf(b, c);
        return;
    }
    bool fn = c->op >= CO_MIN && c->op != CO_NONE;
    if (!fn)
        buf_puts(b, S("calc("));
    put_node(b, c, false);
    if (!fn)
        buf_putc(b, ')');
}

/**
 * Append a calculation without the calc() around it.
 * @param b (Buf*)
 * @param c (const CalcNode*)
 * @return (void)
 */
void calc_put_bare(Buf* b, const CalcNode* c) { put_node(b, c, false); }

/**
 * Resolve `size` to the f64 that `ud` points to; the CalcEnv.channel of len_calc_size().
 * @param ud (void*)
 * @param kw (u16)
 * @param v (f64*)
 * @return (bool)
 */
static bool size_channel(void* ud, u16 kw, f64* v) {
    *v = *(const f64*)ud;
    return kw == KW_size;
}

/**
 * Evaluate a calc-size() in px, `size` being the intrinsic size; NaN gives 0.
 * @param l (Len)
 * @param size (f32)
 * @param basis (f32)
 * @return (f32)
 */
f32 len_calc_size(Len l, f32 size, f32 basis) {
    f64 s = (f64)size, v = 0;
    CalcEnv env = {.ud        = &s,
                   .channel   = size_channel,
                   .has_basis = true,
                   .basis     = isfinite(basis) ? (f64)basis : 0};
    calc_eval(l.calc, &env, &v);
    return isnan(v) ? 0 : (f32)CLAMP(v, -33554428.0, 33554428.0);
}

/**
 * Evaluate a calculation in px against a percentage basis; NaN gives 0.
 * @param c (const CalcNode*)
 * @param basis (f64)
 * @return (f64)
 */
static f64 len_calc(const CalcNode* c, f64 basis) {
    CalcEnv env = {.has_basis = true, .basis = basis};
    f64 v       = 0;
    calc_eval(c, &env, &v);
    return isnan(v) ? 0 : v;
}

/**
 * Resolve a length in px against `basis`; keywords such as auto give 0.
 * @param l (Len)
 * @param basis (f32)
 * @return (f32)
 */
f32 len_resolve(Len l, f32 basis) {
    switch (l.kind) {
    case LEN_PX:
        return l.v;
    case LEN_PCT:
        return l.pct / 100 * basis;
    case LEN_CALC:
    case LEN_FIT_CONTENT:
    case LEN_STRETCH:
        return l.calc ? (f32)CLAMP(len_calc(l.calc, basis), -33554428.0, 33554428.0)
                      : l.v + l.pct / 100 * basis;
    default:
        return 0;
    }
}
