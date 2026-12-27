#include "css_int.h"
#include "cssc.h"
#include "selector_impl.h"
#include <math.h>

/**
 * Convert one table value to the token the CSS lexer would produce; `a` holds its text.
 * @param v (const CVal*)
 * @param a (Arena*)
 * @return (Tok)
 */
static Tok token(const CVal* v, Arena* a) {
    static const u8 units[] = {
#define X(u) U_##u,
        CSSC_UNITS(X)
#undef X
    };
    Tok t = {.flags = TF_WS_BEFORE, .num = v->num};
    if (v->num == floor(v->num))
        t.flags |= TF_INT;
    if (v->num < 0)
        t.flags |= TF_SIGN;
    switch ((CValType)v->t) {
    case CV_KW:
        t.type = TK_IDENT;
        t.kw   = v->kw;
        t.s    = kw_str(v->kw);
        break;
    case CV_FN:
        t.type = TK_FUNC;
        t.kw   = v->kw;
        t.s    = kw_str(v->kw);
        break;
    case CV_IDENT:
        t.type = TK_IDENT;
        t.s    = str_c(v->s);
        t.kw   = kw_id(t.s);
        break;
    case CV_NUM:
        t.type = TK_NUM;
        break;
    case CV_PCT:
        t.type = TK_PCT;
        break;
    case CV_DIM:
        t.type = TK_DIM;
        t.s    = str_c(css_units[units[v->unit]].name);
        break;
    case CV_STR:
        t.type = TK_STR;
        t.s    = str_c(v->s);
        break;
    case CV_COMMA:
        t.type = TK_COMMA;
        break;
    case CV_DELIM:
        t.type = TK_DELIM;
        t.s    = str_c(v->s);
        break;
    case CV_URL:
        t.type = TK_URL;
        t.s    = str_c(v->s);
        break;
    case CV_HEX:
        t.type = TK_HASH;
        t.s    = arena_printf(a, "%06x", (u32)v->num);
        break;
    case CV_CLOSE:
    case CV_END:
        t.type = TK_RPAREN;
        break;
    }
    return t;
}

/**
 * With function calls linked to their ends, as toks_link does.
 * @param v (const CVal*)
 * @param a (Arena*)
 * @param t (Toks*)
 * @return (void)
 */
static void tokens(const CVal* v, Arena* a, Toks* t) {
    size_t open[8], depth = 0;
    t->n = 0;
    for (; v->t != CV_END; v++) {
        if (v->t == CV_FN) {
            if (depth == ARRAY_LEN(open))
                panic("css table: functions nested too deeply");
            open[depth++] = t->n;
        } else if (v->t == CV_CLOSE && depth)
            t->p[open[--depth]].match = (u32)t->n;
        vec_push(t, token(v, a));
    }
}

/**
 * Log a table entry the property parser rejected, which is a mistake in our own C tables.
 * @param prop (int)
 * @return (void)
 */
static void refused(int prop) {
    LOGE("css", "css table: invalid value for " STR_FMT, STR_ARG(css_prop_name(prop)));
}

/**
 * Append the declarations of a C table to an empty block; invalid entries are logged.
 * @param d (Decls*)
 * @param c (const CDecl*)
 * @return (void)
 */
void decls_of_table(Decls* d, const CDecl* c) {
    Toks t = {0};
    for (; c->v; c++) {
        tokens(c->v, d->a, &t);
        if (!decls_add_toks(d, c->prop, t.p, (int)t.n, c->important))
            refused(c->prop);
    }
    decls_finish(d);
    vec_free(&t);
}

/**
 * Set one property from table values, as decls_set() does; false when they are invalid.
 * @param d (Decls*)
 * @param prop (int)
 * @param v (const CVal*)
 * @return (bool)
 */
bool decls_put(Decls* d, int prop, const CVal* v) {
    Toks t = {0};
    d->a   = &d->own;
    tokens(v, d->a, &t);
    for (size_t i = 0; i < t.n; i++)
        if (v[i].t == CV_IDENT || v[i].t == CV_STR || v[i].t == CV_URL)
            t.p[i].s = arena_str(d->a, t.p[i].s);
    bool ok = decls_set_toks(d, prop, t.p, (int)t.n, false);
    if (!ok)
        refused(prop);
    vec_free(&t);
    return ok;
}

typedef struct Build {
    Arena* a;
    const Sheet* sheet;
} Build;

/**
 * Set the namespace a selector matches; URI 0 means elements in no namespace.
 * @param s (SelSimple*)
 * @param uri (Atom)
 * @return (void)
 */
static void set_uri(SelSimple* s, Atom uri) {
    s->nsm = uri ? NSM_URI : NSM_NULL;
    s->uri = uri;
}

/**
 * Give a type or universal selector its namespace and prefix; ns 0 is the sheet's default.
 * @param b (const Build*)
 * @param s (SelSimple*)
 * @param ns (u8)
 * @return (void)
 */
static void set_ns(const Build* b, SelSimple* s, u8 ns) {
    const Sheet* sh = b->sheet;
    if (!ns) {
        if (sh->ns.has_default)
            set_uri(s, sh->ns.default_uri);
        else
            s->nsm = NSM_ANY;
        return;
    }
    Atom uri = atom(ns_uri(ns));
    set_uri(s, uri);
    if (sh->ns.has_default && uri == sh->ns.default_uri)
        return;
    for (size_t i = 0; i < sh->ns.prefix.n; i++)
        if (sh->ns.uri.p[i] == uri)
            s->prefix = sh->ns.prefix.p[i];
}

static void build_list(const Build* b, const CSel* c, SelList* out, bool nested);

/**
 * Convert a table entry to a simple selector, building the argument list of :is() and others.
 * @param b (const Build*)
 * @param c (const CSel*)
 * @return (SelSimple)
 */
static SelSimple simple(const Build* b, const CSel* c) {
    static const u8 states[] = {
#define X(n, u) PC_##u,
        CSSC_STATES(X)
#undef X
    };
    SelSimple s = {0};
    s.name      = c->atom ? c->atom : c->name ? atom(str_c(c->name)) : 0;
    switch (c->t) {
    case CS_ANY:
        s.type = SS_ANY;
        set_ns(b, &s, c->ns);
        break;
    case CS_TAG:
        s.type = SS_TAG;
        set_ns(b, &s, c->ns);
        break;
    case CS_ID:
        s.type = SS_ID;
        break;
    case CS_NEST:
        s.type = SS_NEST;
        break;
    case CS_CLASS:
        s.type = SS_CLASS;
        break;
    case CS_ATTR: {
        static const char ops[] = "=~|^$*";
        s.type                  = SS_ATTR;
        s.nsm                   = NSM_NULL;
        s.fold                  = sel_folds_value(sel_lower(s.name));
        s.op                    = c->sub ? (u8)(OP_EQ + (strchr(ops, c->sub) - ops)) : OP_EXISTS;
        s.flag                  = c->flag;
        s.val                   = str_c(c->val);
        break;
    }
    default:
        s.type = SS_PSEUDO;
        s.pc   = c->t == CS_IS      ? PC_IS
                 : c->t == CS_WHERE ? PC_WHERE
                 : c->t == CS_NOT   ? PC_NOT
                 : c->t == CS_NTH   ? PC_NTH_CHILD
                                    : states[c->sub];
        s.name = atom(str_c(sel_state_name(s.pc)));
        s.a    = c->a;
        s.b    = c->b;
        if (c->list)
            build_list(b, c->list, &s.list, true);
    }
    s.low = sel_lower(s.name);
    return s;
}

/**
 * One compound out of items [c, e). In front goes the universal selector that a default namespace
 * implies when no type is named.
 * @param b (const Build*)
 * @param c (const CSel*)
 * @param e (const CSel*)
 * @param imply (bool)
 * @return (SelCompound)
 */
static SelCompound compound(const Build* b, const CSel* c, const CSel* e, bool imply) {
    SelCompound k = {0};
    bool state = false, other = false;
    bool type = c < e && (c->t == CS_ANY || c->t == CS_TAG);
    k.s       = arena_array(b->a, SelSimple, e - c + 1);
    if (imply && !type && b->sheet->ns.has_default) {
        k.s[0] = (SelSimple){.type = SS_ANY, .implied = true};
        set_uri(&k.s[0], b->sheet->ns.default_uri);
        k.n = 1;
    }
    for (; c < e; c++) {
        SelSimple s = simple(b, c);
        if (s.list.n || s.type == SS_NEST)
            k.heavy = true;
        if (s.type == SS_PSEUDO && (s.pc == PC_HOVER || s.pc == PC_ACTIVE))
            state = true;
        else if (s.type != SS_ANY)
            other = true;
        k.s[k.n++] = s;
    }
    k.bare_hover = state && !other;
    return k;
}

/**
 * Report whether a table entry is a combinator.
 * @param c (const CSel*)
 * @return (bool)
 */
static bool is_comb(const CSel* c) { return c->t >= CS_DESC && c->t <= CS_SIB; }

/**
 * Build the complex selector of entries [c, e), subject first, with its pseudo-element.
 * @param b (const Build*)
 * @param c (const CSel*)
 * @param e (const CSel*)
 * @param nested (bool)
 * @param out (SelComplex*)
 * @return (void)
 */
static void build_complex(const Build* b, const CSel* c, const CSel* e, bool nested,
                          SelComplex* out) {
    static const u8 pes
        [] =
            {
#define X(n, u) SPE_##u,
                CSSC_PSEUDO_ELEMENTS(X)
#undef X
            },
     combs[] = {
         [CS_DESC] = COMB_DESC, [CS_CHILD] = COMB_CHILD, [CS_ADJ] = COMB_ADJ, [CS_SIB] = COMB_SIB};
    const CSel* pe = c;
    while (pe < e && pe->t != CS_PE)
        pe++;
    out->pseudo_text = (Str){"", 0};
    if (pe < e) {
        out->pseudo      = pes[pe->sub];
        out->pseudo_text = arena_printf(b->a, "::%s", sel_pe_name(out->pseudo));
        if (pe + 1 < e) {
            out->pseudo_state  = arena_new(b->a, SelCompound);
            *out->pseudo_state = compound(b, pe + 1, e, false);
        }
    }
    int n = 1;
    for (const CSel* i = c; i < pe; i++)
        n += is_comb(i);
    out->ncomp = n;
    out->comp  = arena_array(b->a, SelCompound, n);
    for (int i = n - 1; i >= 0; i--) {
        const CSel* f = c;
        while (f < pe && !is_comb(f))
            f++;
        u8 before         = i == n - 1 ? COMB_NONE : combs[c[-1].t];
        out->comp[i]      = compound(b, c, f, i || !nested);
        out->comp[i].comb = before;
        c                 = f + 1;
    }
}

/**
 * Build a selector list up to the terminating entry; CS_TAGS adds one selector per tag.
 * @param b (const Build*)
 * @param c (const CSel*)
 * @param out (SelList*)
 * @param nested (bool)
 * @return (void)
 */
static void build_list(const Build* b, const CSel* c, SelList* out, bool nested) {
    int n = 1;
    for (const CSel* i = c; i->t; i++) {
        n += i->t == CS_OR;
        if (i->t == CS_TAGS)
            for (const u16* t = i->tags + 1; *t; t++)
                n++;
    }
    out->v = arena_array(b->a, SelComplex, n);
    for (;; c++) {
        const CSel* e = c;
        while (e->t && e->t != CS_OR)
            e++;
        if (c->t == CS_TAGS)
            for (const u16* t = c->tags; *t; t++) {
                CSel one = {.t = CS_TAG, .ns = c->ns, .atom = *t};
                build_complex(b, &one, &one + 1, nested, &out->v[out->n++]);
            }
        else
            build_complex(b, c, e, nested, &out->v[out->n++]);
        if (!e->t)
            return;
        c = e;
    }
}

/**
 * Build a selector from a C table; the caller owns the reference. `sh` may be NULL.
 * @param c (const CSel*)
 * @param sh (const Sheet*)
 * @param parent (Selector*)
 * @return (Selector*)
 */
Selector* sel_of_table(const CSel* c, const Sheet* sh, Selector* parent) {
    static const Sheet bare;
    Selector* s = xcalloc(1, sizeof *s);
    s->refs     = 1;
    build_list(&(Build){&s->a, sh ? sh : &bare}, c, &s->l, false);
    s->uses_nesting = parent != NULL;
    sel_set_parent(s, parent);
    return s;
}

/**
 * Replace an element's style attribute with the declarations of a C table.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param c (const CDecl*)
 * @return (void)
 */
void style_inline_table(StyleEngine* se, Element* e, const CDecl* c) {
    Decls* d = style_inline(se, e);
    decls_set_text(d, S(""));
    decls_of_table(d, c);
    style_inline_changed(se, e);
}
