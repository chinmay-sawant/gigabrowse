#include "css_int.h"

/**
 * Make an unparsed value in arena `a`; the tokens are copied, `text` and `base` are borrowed.
 * @param a (Arena*)
 * @param text (Str)
 * @param toks (const Tok*)
 * @param n (int)
 * @param has_var (bool)
 * @param base (Str)
 * @return (RawVal*)
 */
RawVal* raw_new(Arena* a, Str text, const Tok* toks, int n, bool has_var, Str base) {
    RawVal* r = arena_new(a, RawVal);
    Tok* t    = NULL;
    if (n) {
        t = arena_array(a, Tok, n);
        memcpy(t, toks, sizeof *t * (size_t)n);
    }
    *r = (RawVal){.text = text, .toks = t, .n = n, .has_var = has_var, .base_url = base};
    return r;
}

static Str token_span(Str text, const Toks* t);

/**
 * Tokenize a copy of `text` as an unparsed value, noting whether it needs substitution.
 * @param a (Arena*)
 * @param text (Str)
 * @param base (Str)
 * @return (RawVal*)
 */
RawVal* raw_parse(Arena* a, Str text, Str base) {
    text   = arena_str(a, str_trim(text));
    Toks t = {0};
    toks_collect(text, a, false, &t);
    bool hv = false;
    for (size_t i = 0; i < t.n; i++)
        hv |= is_subst(&t.p[i]);
    RawVal* r = raw_new(a, token_span(text, &t), t.p, (int)t.n, hv, base);
    vec_free(&t);
    return r;
}

/**
 * Can it be the whole of a value: <declaration-value>?
 * @param t (const Tok*)
 * @param n (int)
 * @return (bool)
 */
bool css_raw_ok(const Tok* t, int n) {
    VEC(u8) st = {0};
    bool ok    = true;
    for (int i = 0; i < n && ok; i++) {
        const u8 k = t[i].type;
        if (k == TK_FUNC || k == TK_LPAREN)
            vec_push(&st, TK_RPAREN);
        else if (k == TK_LBRACK)
            vec_push(&st, TK_RBRACK);
        else if (k == TK_LBRACE)
            vec_push(&st, TK_RBRACE);
        else if (k == TK_RPAREN || k == TK_RBRACK || k == TK_RBRACE) {
            ok = st.n && vec_last(&st) == k;
            if (ok)
                st.n--;
        } else if (k == TK_BADSTR || k == TK_BADURL)
            ok = false;
        else if (!st.n)
            ok = k != TK_SEMI && !(k == TK_DELIM && t[i].s.p[0] == '!');
    }
    vec_free(&st);
    return ok;
}

/**
 * The span from the first to the last token: token offsets in a RawVal are relative to it.
 * @param text (Str)
 * @param t (const Toks*)
 * @return (Str)
 */
static Str token_span(Str text, const Toks* t) {
    return t->n ? str_sub(text, t->p[0].start, t->p[t->n - 1].end) : (Str){text.p, 0};
}

/**
 * Make an empty declaration block that allocates in `a`, or in its own arena when NULL.
 * @param a (Arena*)
 * @param base (Str)
 * @param flags (u8)
 * @return (Decls*)
 */
Decls* decls_new(Arena* a, Str base, u8 flags) {
    Decls* d    = xcalloc(1, sizeof *d);
    d->a        = a ? a : &d->own;
    d->base_url = base;
    d->flags    = flags;
    return d;
}

/**
 * Free a declaration block; NULL is allowed.
 * @param d (Decls*)
 * @return (void)
 */
void decls_free(Decls* d) {
    if (!d)
        return;
    vec_free(&d->d);
    arena_free(&d->own);
    free(d);
}

/**
 * Return the index of the last declaration of a property, or -1.
 * @param d (const Decls*)
 * @param prop (int)
 * @param custom (Atom)
 * @return (int)
 */
static int find(const Decls* d, int prop, Atom custom) {
    for (size_t i = d->d.n; i-- > 0;)
        if (d->d.p[i].prop == prop && d->d.p[i].custom == custom)
            return (int)i;
    return -1;
}

/**
 * Find the last declaration of a longhand or custom property; NULL when there is none.
 * @param d (const Decls*)
 * @param prop (int)
 * @param custom (Atom)
 * @return (const Decl*)
 */
const Decl* decls_find(const Decls* d, int prop, Atom custom) {
    int i = find(d, prop, custom);
    return i < 0 ? NULL : &d->d.p[i];
}

/**
 * Return the arena that new values of the block are allocated in.
 * @param d (Decls*)
 * @return (Arena*)
 */
static Arena* alloc_of(Decls* d) { return d->a; }

/**
 * Return the shared value of a CSS-wide keyword; NULL when `kw` is not one.
 * @param kw (u16)
 * @return (const Val*)
 */
static const Val* wide_val(u16 kw) {
    static const u16 k[] = {KW_inherit, KW_initial,      KW_unset,
                            KW_revert,  KW_revert_layer, KW_revert_rule};
    static Val v[ARRAY_LEN(k)];
    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (k[i] == kw) {
            v[i] = (Val){.t = VT_WIDE, .kw = kw};
            return &v[i];
        }
    return NULL;
}

static const struct {
    u8 rule;
    const char *name, *grammar;
} descs[] = {
    {RULE_FONT_FACE, "font-family", "<family>"},
    {RULE_FONT_FACE, "src", NULL},
    {RULE_FONT_FACE, "font-style", "auto | normal | italic | oblique [ <angle>{1,2} ]?"},
    {RULE_FONT_FACE, "font-weight", "auto | [ normal | bold | <weight> ]{1,2}"},
    {RULE_FONT_FACE, "font-stretch",
     "auto | [ normal | ultra-condensed | extra-condensed | condensed | semi-condensed | "
     "semi-expanded | expanded | extra-expanded | ultra-expanded | <pct+> ]{1,2}"},
    {RULE_FONT_FACE, "unicode-range", NULL},
    {RULE_FONT_FACE, "font-display", "auto | block | swap | fallback | optional"},
    {RULE_FONT_FACE, "font-feature-settings", "normal | [ <string> [ <int0> | on | off ]? ]#"},
    {RULE_FONT_FACE, "font-variation-settings", "normal | [ <string> <num> ]#"},
    {RULE_FONT_FACE, "ascent-override", "normal | <pct+>"},
    {RULE_FONT_FACE, "descent-override", "normal | <pct+>"},
    {RULE_FONT_FACE, "line-gap-override", "normal | <pct+>"},
    {RULE_FONT_FACE, "size-adjust", "<pct+>"},
    {RULE_FONT_PALETTE_VALUES, "font-family", "<family>#"},
    {RULE_FONT_PALETTE_VALUES, "base-palette", "light | dark | <int0>"},
    {RULE_FONT_PALETTE_VALUES, "override-colors", "[ <int0> <color> ]#"},
    {RULE_VIEW_TRANSITION, "navigation", "auto | none"},
    {RULE_VIEW_TRANSITION, "types", "none | <ident-not-none>+"},
    {RULE_FONT_FEATURE_VALUES, "font-display", "auto | block | swap | fallback | optional"},
    {RULE_COUNTER_STYLE, "system",
     "cyclic | numeric | alphabetic | symbolic | additive | fixed <int>? | extends <ident>"},
    {RULE_COUNTER_STYLE, "symbols", "[ <string> | <ident> ]+"},
    {RULE_COUNTER_STYLE, "additive-symbols", "[ <int0> && [ <string> | <ident> ] ]#"},
    {RULE_COUNTER_STYLE, "negative", "[ <string> | <ident> ]{1,2}"},
    {RULE_COUNTER_STYLE, "prefix", "<string> | <ident>"},
    {RULE_COUNTER_STYLE, "suffix", "<string> | <ident>"},
    {RULE_COUNTER_STYLE, "range", "auto | [ [ infinite | <int> ]{2} ]#"},
    {RULE_COUNTER_STYLE, "pad", "<int0> && [ <string> | <ident> ]"},
    {RULE_COUNTER_STYLE, "fallback", "<ident>"},
    {RULE_COUNTER_STYLE, "speak-as", "auto | bullets | numbers | words | spell-out | <ident>"},
    {RULE_PAGE, "size",
     "<length+>{1,2} | auto | [ a5 | a4 | a3 | b5 | b4 | jis-b5 | jis-b4 | letter | legal | ledger "
     "] || [ portrait | landscape ]"},
    {RULE_PAGE, "page-orientation", "upright | rotate-left | rotate-right"},
    {RULE_PROPERTY, "syntax", "<string>"},
    {RULE_PROPERTY, "inherits", "true | false"},
    {RULE_PROPERTY, "initial-value", NULL},
};

static const G *src_g, *desc_g[ARRAY_LEN(descs)];

/**
 * Compile the grammars of all descriptors; css_init() calls it once.
 * @return (void)
 */
void decls_init(void) {
    src_g = grammar_compile(
        S("<url> [ format( [ <string> | <ident> ] ) ]? [ tech( <ident># ) ]? | local( <family> )"));
    for (size_t i = 0; i < ARRAY_LEN(descs); i++)
        if (descs[i].grammar)
            desc_g[i] = grammar_compile(str_c(descs[i].grammar));
}

static bool src_known(const Val* v);

/**
 * Parse the src descriptor of @font-face, dropping unsupported items; NULL when none is left.
 * @param p (PS*)
 * @return (const Val*)
 */
static const Val* parse_src(PS* p) {
    VEC(const Val*) v = {0};
    for (int i = p->i; i < p->n;) {
        int j = i;
        while (j < p->n && p->t[j].type != TK_COMMA)
            j = p->t[j].type == TK_FUNC || p->t[j].type == TK_LPAREN
                    ? MIN((int)p->t[j].match + 1, p->n)
                    : j + 1;
        PS q = *p;
        const Val* x;
        q.i = i;
        q.n = j;
        if (grammar_match_all(src_g, &q, &x) && src_known(x))
            vec_push(&v, x);
        i = j + 1;
    }
    const Val* r = v.n ? val_new_list(p->a, VT_COMMA, 0, v.p, (int)v.n) : NULL;
    vec_free(&v);
    p->i = p->n;
    return r;
}

/**
 * Parse a unicode-range descriptor from its text; NULL when any range is invalid.
 * @param a (Arena*)
 * @param text (Str)
 * @return (const Val*)
 */
static const Val* parse_urange(Arena* a, Str text) {
    Lex l             = lex_new(text, a);
    l.urange          = true;
    VEC(const Val*) v = {0};
    bool ok = true, want = true;
    for (Tok t; ok;) {
        css_lex_next(&l, &t);
        if (t.type == TK_EOF)
            break;
        if (t.type == TK_WS)
            continue;
        if (want) {
            ok     = t.type == TK_URANGE && t.match <= 0x10FFFF && t.num <= t.match;
            Val* x = arena_new(a, Val);
            x->t   = VT_URANGE;
            x->n   = t.match;
            x->num = t.num;
            vec_push(&v, x);
        } else
            ok = t.type == TK_COMMA;
        want = !want;
    }
    const Val* r = ok && !want ? val_new_list(a, VT_COMMA, 0, v.p, (int)v.n) : NULL;
    vec_free(&v);
    return r;
}

typedef void (*Emit)(Decls* d, int prop, Atom custom, const Val* v, bool important);

/**
 * Report whether an unquoted family name is a generic one such as serif.
 * @param v (const Val*)
 * @return (bool)
 */
static bool generic_name(const Val* v) {
    static const u16 g[] = {KW_serif,         KW_sans_serif,   KW_monospace, KW_cursive,
                            KW_fantasy,       KW_system_ui,    KW_math,      KW_ui_serif,
                            KW_ui_sans_serif, KW_ui_monospace, KW_ui_rounded};
    for (size_t i = 0; v->t == VT_IDENT && i < ARRAY_LEN(g); i++)
        if (str_ieq(val_str(v), kw_str(g[i])))
            return true;
    return false;
}

/**
 * What depends on the page has no place in a palette.
 * @param c (const ColorVal*)
 * @param depth (int)
 * @return (bool)
 */
static bool fixed_color(const ColorVal* c, int depth) {
    if (!c)
        return true;
    if (depth > 24 || c->kind == CK_CURRENT || c->kind == CK_SYSTEM || c->kind == CK_LIGHT_DARK ||
        c->kind == CK_EXPR)
        return false;
    for (int i = 0; i < c->nmix; i++)
        if (!fixed_color(c->mix[i], depth + 1))
            return false;
    return fixed_color(c->a, depth + 1) && fixed_color(c->b, depth + 1);
}

/**
 * Report whether a @font-palette-values descriptor avoids generic names and context colours.
 * @param name (const char*)
 * @param v (const Val*)
 * @return (bool)
 */
static bool palette_desc_ok(const char* name, const Val* v) {
    for (u32 i = 0; i < (v->t == VT_COMMA ? v->n : 1); i++) {
        const Val* x = v->t == VT_COMMA ? v->v[i] : v;
        if (!strcmp(name, "font-family")
                ? generic_name(x)
                : !strcmp(name, "override-colors") && !fixed_color(x->v[1]->col, 0))
            return false;
    }
    return true;
}

/**
 * Parse a list of family names into arena `a`; NULL when invalid, generic or dashed.
 * @param text (Str)
 * @param a (Arena*)
 * @return (const Val*)
 */
const Val* css_parse_families(Str text, Arena* a) {
    static const G* g;
    if (!g)
        g = grammar_compile(S("<family>#"));
    Toks t = {0};
    toks_collect(text, a, false, &t);
    for (size_t i = 0; i < t.n; i++)
        if (t.p[i].type == TK_IDENT || t.p[i].type == TK_FUNC)
            t.p[i].kw = kw_id(t.p[i].s);
    PS p         = {.t = t.p, .n = (int)t.n, .a = a, .src = text.p};
    const Val* v = NULL;
    if (!t.n || !grammar_match_all(g, &p, &v) || !palette_desc_ok("font-family", v))
        v = NULL;
    for (u32 i = 0; v && i < (v->t == VT_COMMA ? v->n : 1); i++) {
        const Val* x = v->t == VT_COMMA ? v->v[i] : v;
        if (x->t == VT_IDENT && str_starts(val_str(x), S("--")))
            v = NULL;
    }
    vec_free(&t);
    return v;
}

/**
 * An unknown format() or tech() makes its entry useless.
 * @param v (const Val*)
 * @return (bool)
 */
static bool src_known(const Val* v) {
    static const char* const tech[] = {
        "features-opentype", "features-aat",      "features-graphite",
        "variations",        "color-colrv0",      "color-colrv1",
        "color-svg",         "variations-avarv2", "color-sbix",
        "color-cbdt",        "palettes",          "incremental-patch",
        "incremental-range", "incremental-auto",  "avar2"};
    if (!v)
        return true;
    if (v->t == VT_FN && v->kw == KW_format)
        return css_font_format_ok(v);
    if (v->t == VT_FN && v->kw == KW_tech) {
        const Val* l = v->n ? v->v[0] : NULL;
        for (u32 i = 0; l && i < (VT_IS_LIST(l->t) ? l->n : 1); i++) {
            Val* x      = (Val*)(uintptr_t)(VT_IS_LIST(l->t) ? l->v[i] : l);
            const Str s = x->t == VT_KW ? kw_str(x->kw) : val_str(x);
            size_t k    = 0;
            while (k < ARRAY_LEN(tech) && !str_ieq(s, str_c(tech[k])))
                k++;
            if (k == ARRAY_LEN(tech))
                return false;
            *x = (Val){.t = VT_IDENT, .s = tech[k], .n = (u32)strlen(tech[k])};
        }
        return true;
    }
    if (v->t == VT_SEQ || v->t == VT_LIST)
        for (u32 i = 0; i < v->n; i++)
            if (!src_known(v->v[i]))
                return false;
    return true;
}

/**
 * A range from a value to itself is that value, and oblique by nothing is upright.
 * @param a (Arena*)
 * @param name (const char*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* one_value(Arena* a, const char* name, const Val* v) {
    if (!strcmp(name, "font-weight") || !strcmp(name, "font-stretch"))
        return VT_IS_LIST(v->t) && v->n == 2 && v->v[0] && v->v[1] && val_eq(v->v[0], v->v[1])
                   ? v->v[0]
                   : v;
    if (strcmp(name, "font-style") || !VT_IS_LIST(v->t) || v->n != 2 || !v->v[1])
        return v;
    const Val *x = v->v[1], *u = x;
    if (VT_IS_LIST(x->t)) {
        if (x->n == 2 && x->v[1]) {
            if (!val_eq(x->v[0], x->v[1]))
                return v;
        }
        u = x->v[0];
    }
    if (u->t == VT_DIM && u->num == 0)
        return val_new_kw(a, KW_normal);
    if (u == x || x->n == 1)
        return v;
    const Val* k[2] = {v->v[0], u};
    return val_new_list(a, v->t, v->kw, k, 2);
}

/**
 * Bounds in order, weights strictly descending.
 * @param name (const char*)
 * @param v (const Val*)
 * @return (bool)
 */
static bool counter_desc_ok(const char* name, const Val* v) {
    if (v->t != VT_COMMA)
        return true;
    bool range = !strcmp(name, "range"), add = !strcmp(name, "additive-symbols");
    for (u32 i = 0; i < v->n; i++) {
        const Val* const* k = v->v[i]->v;
        if (range && k[0]->t != VT_KW && k[1]->t != VT_KW && val_int(k[0]) > val_int(k[1]))
            return false;
        if (add && i && val_int(k[0]) >= val_int(v->v[i - 1]->v[0]))
            return false;
    }
    return true;
}

/**
 * Parse one descriptor of the block's rule type and emit it; false when it is not valid.
 * @param d (Decls*)
 * @param name (Str)
 * @param t (const Tok*)
 * @param n (int)
 * @param text (Str)
 * @param emit (Emit)
 * @return (bool)
 */
static bool parse_descriptor(Decls* d, Str name, const Tok* t, int n, Str text, Emit emit) {
    if (str_ieq(name, S("font-width")))
        name = S("font-stretch");
    for (size_t i = 0; i < ARRAY_LEN(descs); i++) {
        if (descs[i].rule != (d->kind ? d->kind : d->takes) || !str_ieq(name, str_c(descs[i].name)))
            continue;
        PS p         = {.t = t, .n = n, .a = d->a, .base_url = d->base_url, .flags = PF_NO_TREE};
        const Val* v = NULL;
        if (descs[i].grammar) {
            if (!grammar_match_all(desc_g[i], &p, &v) ||
                (d->kind == RULE_PROPERTY && !strcmp(descs[i].name, "syntax") &&
                 !css_syntax_ok(val_str(v))) ||
                (d->kind == RULE_COUNTER_STYLE && !counter_desc_ok(descs[i].name, v)))
                return false;
        } else if (!strcmp(descs[i].name, "src"))
            v = parse_src(&p);
        else if (!strcmp(descs[i].name, "unicode-range"))
            v = parse_urange(d->a, text);
        else {
            Val* r = arena_new(d->a, Val);
            r->t   = VT_RAW;
            r->raw = raw_new(d->a, text, t, n, false, d->base_url);
            v      = r;
        }
        if (!v || (d->kind == RULE_FONT_PALETTE_VALUES && !palette_desc_ok(descs[i].name, v)))
            return false;
        if (d->kind == RULE_FONT_FACE && !strcmp(descs[i].name, "font-family") && generic_name(v))
            return false;
        if (d->kind == RULE_FONT_FACE)
            v = one_value(d->a, descs[i].name, v);
        emit(d, PROP_CUSTOM, atom_lower(name), v, false);
        return true;
    }
    return false;
}

/**
 * size and page-orientation in @page are descriptors among properties.
 * @param d (const Decls*)
 * @param name (Str)
 * @return (bool)
 */
static bool page_desc(const Decls* d, Str name) {
    return d->takes == RULE_PAGE &&
           (str_ieq(name, S("size")) || str_ieq(name, S("page-orientation")));
}

/**
 * Report whether @position-try takes a property: those that say where a box is and how large.
 * @param name (Str)
 * @return (bool)
 */
bool css_prop_places(Str name) {
    static const char* const others[] = {
        "top",          "right",           "bottom",       "left",       "width",
        "height",       "block-size",      "inline-size",  "place-self", "align-self",
        "justify-self", "position-anchor", "position-area"};
    if (str_starts(name, S("margin")) || str_starts(name, S("inset")))
        return !str_starts(name, S("margin-trim"));
    if (str_starts(name, S("min-")) || str_starts(name, S("max-")))
        name = str_sub(name, 4, name.n);
    for (size_t i = 0; i < ARRAY_LEN(others); i++)
        if (str_ieq(name, str_c(others[i])))
            return true;
    return false;
}

/**
 * Report whether the block's rule accepts a property: @keyframes and @page restrict them.
 * @param d (const Decls*)
 * @param prop (int)
 * @return (bool)
 */
static bool taken(const Decls* d, int prop) {
    static const struct {
        u16 a, b;
    } page[] = {{PROP_margin_top, PROP_margin_left},
                {PROP_padding_top, PROP_padding_left},
                {PROP_border_top_width, PROP_border_left_width},
                {PROP_border_top_style, PROP_border_left_style},
                {PROP_border_top_color, PROP_border_left_color},
                {PROP_width, PROP_width},
                {PROP_height, PROP_height},
                {PROP_min_width, PROP_min_width},
                {PROP_min_height, PROP_min_height},
                {PROP_max_width, PROP_max_width},
                {PROP_max_height, PROP_max_height},
                {PROP_color, PROP_color},
                {PROP_direction, PROP_direction},
                {PROP_letter_spacing, PROP_letter_spacing},
                {PROP_word_spacing, PROP_word_spacing},
                {PROP_line_height, PROP_line_height},
                {PROP_visibility, PROP_visibility},
                {PROP_text_align, PROP_text_align},
                {PROP_text_indent, PROP_text_indent},
                {PROP_text_transform, PROP_text_transform},
                {PROP_outline_width, PROP_outline_width},
                {PROP_outline_style, PROP_outline_style},
                {PROP_outline_color, PROP_outline_color},
                {PROP_outline_offset, PROP_outline_offset},
                {PROP_quotes, PROP_quotes},
                {PROP_counter_reset, PROP_counter_reset},
                {PROP_counter_increment, PROP_counter_increment},
                {PROP_counter_set, PROP_counter_set}};

    if (d->takes == RULE_KEYFRAME)
        return prop == PROP_animation_timing_function || prop == PROP_animation_composition ||
               !str_starts(css_prop_name(prop), S("animation-"));
    if (d->takes == RULE_POSITION_TRY)
        return css_prop_places(css_prop_name(prop));
    if (d->takes != RULE_PAGE)
        return true;
    for (size_t i = 0; i < ARRAY_LEN(page); i++)
        if (prop >= page[i].a && prop <= page[i].b)
            return true;
    Str n = css_prop_name(prop);
    return prop < PROP_LONGHANDS &&
           (str_starts(n, S("background-")) || str_starts(n, S("font-")) ||
            str_starts(n, S("text-decoration-")) || str_starts(n, S("border-")) ||
            str_starts(n, S("margin-")) || str_starts(n, S("padding-")));
}

/**
 * The same for a property, whatever its name was.
 * @param d (Decls*)
 * @param prop (int)
 * @param t (const Tok*)
 * @param n (int)
 * @param text (Str)
 * @param has_var (bool)
 * @param important (bool)
 * @param emit (Emit)
 * @return (bool)
 */
static bool parse_prop(Decls* d, int prop, const Tok* t, int n, Str text, bool has_var,
                       bool important, Emit emit) {
    Arena* a = alloc_of(d);
    const u16* longs;
    if (d->takes) {
        int first = prop;
        if (prop_is_shorthand(prop)) {
            if (prop == PROP_all || prop == PROP_animation)
                return false;
            shorthand_longhands(prop, &longs);
            first = longs[0];
        }
        if (!taken(d, first))
            return false;
    }
    if (n == 1 && t[0].type == TK_IDENT && css_is_wide(t[0].kw)) {
        const Val* w = wide_val(t[0].kw);
        if (!prop_is_shorthand(prop))
            emit(d, prop, 0, w, important);
        else
            for (int k = shorthand_longhands(prop, &longs), i = 0; i < k; i++)
                emit(d, longs[i], 0, w, important);
        return true;
    }
    if (has_var) {
        if (!raw_syntax_ok(t, n))
            return false;
        Val* v = arena_new(a, Val);
        v->t   = prop_is_shorthand(prop) ? VT_PENDING : VT_RAW;
        v->kw  = (u16)prop;
        v->raw = raw_new(a, text, t, n, true, d->base_url);
        if (!prop_is_shorthand(prop))
            emit(d, prop, 0, v, important);
        else
            for (int k = shorthand_longhands(prop, &longs), i = 0; i < k; i++)
                emit(d, longs[i], 0, v, important);
        return true;
    }
    PS p = {.t        = t,
            .n        = n,
            .a        = a,
            .base_url = d->base_url,
            .flags    = d->kind || d->takes == RULE_PAGE ? d->flags | PF_NO_TREE : d->flags};
    DeclOut out[MAX_LONGHANDS];
    int k = prop_parse(prop, &p, out);
    for (int i = 0; i < k; i++)
        emit(d, out[i].prop, 0, out[i].v, important);
    return k > 0;
}

/**
 * Tell whether the block's rule takes no such declaration, whatever the value is.
 * @param d (const Decls*)
 * @param name (Str)
 * @param important (bool)
 * @return (bool)
 */
static bool bars(const Decls* d, Str name, bool important) {
    return (d->takes == RULE_KEYFRAME && important) ||
           (d->takes == RULE_POSITION_TRY && (important || str_starts(name, S("--"))));
}

/**
 * Parses one declaration's tokens and emits its longhands. False when invalid.
 * @param d (Decls*)
 * @param name (Str)
 * @param t (const Tok*)
 * @param n (int)
 * @param text (Str)
 * @param has_var (bool)
 * @param important (bool)
 * @param emit (Emit)
 * @return (bool)
 */
static bool parse_decl(Decls* d, Str name, const Tok* t, int n, Str text, bool has_var,
                       bool important, Emit emit) {
    Arena* a = alloc_of(d);
    if (d->kind || page_desc(d, name))
        return (!important || !d->kind) && parse_descriptor(d, name, t, n, text, emit);
    if (bars(d, name, important))
        return false;
    if (name.n >= 2 && name.p[0] == '-' && name.p[1] == '-') {
        if (name.n == 2)
            return false;
        int depth_end = -1;
        for (int i = 0; i < n; i++) {
            if (i <= depth_end)
                continue;
            if (t[i].type == TK_SEMI || (t[i].type == TK_DELIM && t[i].s.p[0] == '!'))
                return false;
            if (t[i].type == TK_FUNC || t[i].type == TK_LPAREN || t[i].type == TK_LBRACK ||
                t[i].type == TK_LBRACE)
                depth_end = (int)t[i].match;
        }
        const Val* w =
            n == 1 && t[0].type == TK_IDENT && css_is_wide(t[0].kw) ? wide_val(t[0].kw) : NULL;
        if (!w) {
            if (has_var && !raw_syntax_ok(t, n))
                return false;
            Val* v = arena_new(a, Val);
            v->t   = VT_RAW;
            v->raw = raw_new(a, text, has_var ? t : NULL, has_var ? n : 0, has_var, d->base_url);
            w      = v;
        }
        emit(d, PROP_CUSTOM, atom(name), w, important);
        return true;
    }
    int prop = css_prop_id(name);
    return prop >= 0 && n && parse_prop(d, prop, t, n, text, has_var, important, emit);
}

static _Thread_local struct {
    u32 *gen, *idx;
    size_t cap;
    u32 now, twin;
    const Decls* owner;
    u32 pgen[PROP_LONGHANDS], pidx[PROP_LONGHANDS];
} seen;

/**
 * Index the declarations already in a block, so that emit_block finds duplicates in O(1).
 * @param d (const Decls*)
 * @return (void)
 */
static void seen_begin(const Decls* d) {
    seen.now++;
    seen.owner = d;
    seen.twin  = 0;
    for (size_t i = 0; i < d->d.n; i++) {
        const Decl* x = &d->d.p[i];
        if (x->prop >= PROP_FIRST_LOGICAL && x->prop < PROP_LONGHANDS)
            seen.twin = (u32)i + 1;
        if (x->prop < PROP_LONGHANDS) {
            seen.pgen[x->prop] = seen.now;
            seen.pidx[x->prop] = (u32)i;
        } else if (x->custom < seen.cap) {
            seen.gen[x->custom] = seen.now;
            seen.idx[x->custom] = (u32)i;
        }
    }
}

enum { DEAD_PROP = 0xFFFF };

/**
 * Append a declaration while parsing a block, replacing the earlier one it overrides.
 * @param d (Decls*)
 * @param prop (int)
 * @param custom (Atom)
 * @param v (const Val*)
 * @param important (bool)
 * @return (void)
 */
static void emit_block(Decls* d, int prop, Atom custom, const Val* v, bool important) {
    if (seen.owner != d)
        seen_begin(d);
    u32 *g, *ix;
    if (prop == PROP_CUSTOM) {
        if (custom >= seen.cap) {
            size_t cap = MAX(seen.cap * 2, (size_t)custom + 1024);
            seen.gen   = xreallocarray(seen.gen, cap, sizeof(u32));
            seen.idx   = xreallocarray(seen.idx, cap, sizeof(u32));
            memset(seen.gen + seen.cap, 0, (cap - seen.cap) * sizeof(u32));
            seen.cap = cap;
        }
        g             = &seen.gen[custom];
        ix            = &seen.idx[custom];
        d->has_custom = true;
    } else {
        g  = &seen.pgen[prop];
        ix = &seen.pidx[prop];
    }
    if (*g == seen.now) {
        Decl* old = &d->d.p[*ix];
        if (old->important && !important)
            return;
        if (old->important == important && v->t == VT_WIDE && old->v->t == VT_WIDE &&
            v->kw == old->v->kw && seen.twin <= *ix)
            return;
        if (*ix + 1 == d->d.n) {
            old->v         = v;
            old->important = important;
            d->has_important |= important;
            return;
        }
        old->prop = DEAD_PROP;
        d->live++;
    }
    *g  = seen.now;
    *ix = (u32)d->d.n;
    if (prop >= PROP_FIRST_LOGICAL && prop < PROP_LONGHANDS)
        seen.twin = *ix + 1;
    vec_push(&d->d, (Decl){.prop = (u16)prop, .important = important, .custom = custom, .v = v});
    d->has_important |= important;
}

/**
 * Squeeze out the declarations that later ones replaced while the block was parsed.
 * @param d (Decls*)
 * @return (void)
 */
static void finish_block(Decls* d) {
    seen.owner = NULL;
    if (!d->live)
        return;
    size_t k = 0;
    for (size_t i = 0; i < d->d.n; i++)
        if (d->d.p[i].prop != DEAD_PROP)
            d->d.p[k++] = d->d.p[i];
    d->d.n  = k;
    d->live = 0;
}

/**
 * Add the declaration the parser is at; an invalid one is dropped.
 * @param d (Decls*)
 * @param s (Syn*)
 * @return (void)
 */
void decls_add_parsed(Decls* d, Syn* s) {
    if (s->bad)
        return;
    parse_decl(d, s->name, s->value.p, (int)s->value.n, s->value_text, s->has_var, s->important,
               emit_block);
}

/**
 * Append a property given as tokens to a block being built; false when it is invalid.
 * @param d (Decls*)
 * @param prop (int)
 * @param t (const Tok*)
 * @param n (int)
 * @param important (bool)
 * @return (bool)
 */
bool decls_add_toks(Decls* d, int prop, const Tok* t, int n, bool important) {
    return n && parse_prop(d, prop, t, n, (Str){"", 0}, false, important, emit_block);
}

/**
 * End a run of decls_add_parsed() or decls_add_toks(); needed before the block is read.
 * @param d (Decls*)
 * @return (void)
 */
void decls_finish(Decls* d) { finish_block(d); }

/**
 * Append the declarations in `css`, skipping nested rules, to an empty block.
 * @param d (Decls*)
 * @param css (Str)
 * @return (void)
 */
static void parse_into(Decls* d, Str css) {
    css    = arena_str(alloc_of(d), css);
    Syn s  = syn_new(css, alloc_of(d));
    s.bare = true;
    for (SynItem it; (it = syn_next(&s, SYN_BLOCK_DECLS)) != SYN_END;) {
        if (it == SYN_DECL)
            decls_add_parsed(d, &s);
        else if (it == SYN_RULE || (it == SYN_AT && s.has_block))
            syn_skip_block(&s);
    }
    syn_free(&s);
    finish_block(d);
}

/**
 * Parse a style attribute with PF_* flags; the caller frees the block with decls_free().
 * @param css (Str)
 * @param base (Str)
 * @param flags (u8)
 * @return (Decls*)
 */
Decls* decls_parse_flags(Str css, Str base, u8 flags) {
    css_init();
    Decls* d = decls_new(NULL, (Str){0}, flags);
    arena_start(&d->own, 480);
    d->base_url = arena_str(&d->own, base);
    parse_into(d, css);
    return d;
}

/**
 * Parse the text of a style attribute; the caller frees the block with decls_free().
 * @param css (Str)
 * @param base (Str)
 * @return (Decls*)
 */
Decls* decls_parse(Str css, Str base) { return decls_parse_flags(css, base, 0); }

/**
 * Note a change of the block, so that the engines using its sheet restyle.
 * @param d (Decls*)
 * @return (void)
 */
static void changed(Decls* d) {
    d->version++;
    if (d->rule && d->rule->sheet)
        sheet_changed(d->rule->sheet);
}

/**
 * Return a number that is another one after each change of the block.
 * @param d (const Decls*)
 * @return (u32)
 */
u32 decls_version(const Decls* d) { return d->version; }

/**
 * Recompute has_important and has_custom from the declarations.
 * @param d (Decls*)
 * @return (void)
 */
static void refresh_flags(Decls* d) {
    d->has_important = d->has_custom = false;
    for (size_t i = 0; i < d->d.n; i++) {
        d->has_important |= d->d.p[i].important;
        d->has_custom |= d->d.p[i].prop == PROP_CUSTOM;
    }
}

/**
 * Return the number of declarations, shorthands counted by their longhands.
 * @param d (const Decls*)
 * @return (int)
 */
int decls_count(const Decls* d) { return (int)d->d.n; }

/**
 * Return the property name of declaration `i`, or an empty string past the end.
 * @param d (const Decls*)
 * @param i (int)
 * @return (Str)
 */
Str decls_name(const Decls* d, int i) {
    if (i < 0 || (size_t)i >= d->d.n)
        return (Str){"", 0};
    return d->d.p[i].prop == PROP_CUSTOM ? atom_str(d->d.p[i].custom)
                                         : css_prop_name(d->d.p[i].prop);
}

/**
 * Append a longhand's value; one that waits for its shorthand's var() gives nothing.
 * @param b (Buf*)
 * @param x (const Decl*)
 * @return (void)
 */
static void put_decl_value(Buf* b, const Decl* x) {
    if (x->v->t != VT_PENDING)
        val_put(b, x->v);
}

/**
 * Values of a shorthand's longhands, when all are present with one importance.
 * @param d (const Decls*)
 * @param sh (int)
 * @param v (const Val**)
 * @param n (int*)
 * @param important (bool*)
 * @return (bool)
 */
static bool gather(const Decls* d, int sh, const Val** v, int* n, bool* important) {
    const u16* l;
    *n = shorthand_longhands(sh, &l);
    for (int i = 0; i < *n; i++) {
        const Decl* x = decls_find(d, l[i], 0);
        if (!x || (i && x->important != *important))
            return false;
        v[i]       = x->v;
        *important = x->important;
    }
    return true;
}

/**
 * Append a shorthand's value from its longhands; false when they cannot be expressed as one.
 * @param sh (int)
 * @param v (const Val**)
 * @param n (int)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_shorthand(int sh, const Val** v, int n, Buf* b) {
    if (v[0]->t == VT_PENDING && v[0]->kw == sh) {
        for (int i = 1; i < n; i++)
            if (!val_eq(v[i], v[0]))
                return false;
        val_put(b, v[0]);
        return true;
    }
    if (v[0]->t == VT_WIDE) {
        for (int i = 1; i < n; i++)
            if (v[i]->t != VT_WIDE || v[i]->kw != v[0]->kw)
                return false;
        val_put(b, v[0]);
        return true;
    }
    for (int i = 0; i < n; i++)
        if (v[i]->t == VT_WIDE || v[i]->t == VT_PENDING || v[i]->t == VT_RAW)
            return false;
    size_t s = b->n;
    if (shorthand_put(sh, v, b))
        return true;
    b->n = s;
    return false;
}

/**
 * Append the value of a longhand or shorthand by id; false when it is not fully set.
 * @param d (const Decls*)
 * @param prop (int)
 * @param b (Buf*)
 * @return (bool)
 */
bool decls_put_prop(const Decls* d, int prop, Buf* b) {
    if (!prop_is_shorthand(prop)) {
        const Decl* x = decls_find(d, prop, 0);
        if (x)
            put_decl_value(b, x);
        return x != NULL;
    }
    const Val* v[PROP_LONGHANDS];
    int n;
    bool imp = false;
    return gather(d, prop, v, &n, &imp) && put_shorthand(prop, v, n, b);
}

/**
 * Find the declaration of a name; `*prop` is its id, or -1 for custom names and descriptors.
 * @param d (const Decls*)
 * @param name (Str)
 * @param prop (int*)
 * @return (const Decl*)
 */
static const Decl* lookup(const Decls* d, Str name, int* prop) {
    *prop = -1;
    if (d->kind || page_desc(d, name))
        return decls_find(d, PROP_CUSTOM, atom_lower(name));
    if (str_starts(name, S("--"))) {
        Atom a = atom_find(name);
        return a ? decls_find(d, PROP_CUSTOM, a) : NULL;
    }
    *prop = css_prop_id(name);
    return *prop >= 0 && *prop < PROP_LONGHANDS ? decls_find(d, *prop, 0) : NULL;
}

/**
 * Append the value of a property as getPropertyValue() gives it; nothing when it is not set.
 * @param d (const Decls*)
 * @param name (Str)
 * @param out (Buf*)
 * @return (void)
 */
void decls_get(const Decls* d, Str name, Buf* out) {
    int prop;
    const Decl* x    = lookup(d, name, &prop);
    const size_t was = out->n;
    if (x)
        put_decl_value(out, x);
    if (x && x->prop == PROP_CUSTOM && !d->kind && out->n == was)
        buf_putc(out, ' ');
    if (!x && prop >= PROP_LONGHANDS)
        decls_put_prop(d, prop, out);
}

/**
 * Report whether a property, or every longhand of a shorthand, is set with !important.
 * @param d (const Decls*)
 * @param name (Str)
 * @return (bool)
 */
bool decls_important(const Decls* d, Str name) {
    int prop, n;
    const Decl* x = lookup(d, name, &prop);
    if (x)
        return x->important;
    const Val* v[PROP_LONGHANDS];
    bool imp = false;
    return prop >= PROP_LONGHANDS && gather(d, prop, v, &n, &imp) && imp;
}

/**
 * Does the relative order of these matter? Yes when a flow-relative twin may be in the block.
 * @param prop (int)
 * @return (bool)
 */
static bool order_matters(int prop) {
    return (prop >= PROP_width && prop <= PROP_border_bottom_left_radius) ||
           prop == PROP_overflow_x || prop == PROP_overflow_y ||
           (prop >= PROP_FIRST_LOGICAL && prop < PROP_LONGHANDS) ||
           (prop >= PROP_overscroll_behavior_x && prop <= PROP_scroll_padding_left);
}

/**
 * Tell whether a declaration comes after all that say the same thing in the other way, by a side
 * or by the flow, so that it need not move to the end when it is set again.
 * @param d (const Decls*)
 * @param i (size_t)
 * @return (bool)
 */
static bool is_after_twins(const Decls* d, size_t i) {
    const bool flow = d->d.p[i].prop >= PROP_FIRST_LOGICAL;
    for (size_t k = i + 1; k < d->d.n; k++)
        if (order_matters(d->d.p[k].prop) && (d->d.p[k].prop >= PROP_FIRST_LOGICAL) != flow)
            return false;
    return true;
}

/**
 * Set a declaration in place, or move it to the end where its position could matter.
 * @param d (Decls*)
 * @param prop (int)
 * @param custom (Atom)
 * @param v (const Val*)
 * @param important (bool)
 * @return (void)
 */
static void emit_set(Decls* d, int prop, Atom custom, const Val* v, bool important) {
    int i = find(d, prop, custom);
    if (i >= 0 && d->d.p[i].important == important && val_eq(d->d.p[i].v, v) &&
        (!order_matters(prop) || is_after_twins(d, (size_t)i)))
        return;
    d->touched = true;
    if (i >= 0 && order_matters(prop) && (size_t)i + 1 < d->d.n) {
        vec_remove(&d->d, (size_t)i);
        i = -1;
    }
    if (i >= 0) {
        d->d.p[i].v         = v;
        d->d.p[i].important = important;
    } else
        vec_push(&d->d,
                 (Decl){.prop = (u16)prop, .important = important, .custom = custom, .v = v});
}

/**
 * Repeated writes (el.style in an animation loop) leave dead values in the arena: rebuild once they
 * dominate.
 * @param d (Decls*)
 * @return (void)
 */
static void collect_garbage(Decls* d) {
    if (d->a != &d->own || d->own.total < 1 << 16 || d->own.total < 2 * (size_t)d->live)
        return;
    Buf t = {0};
    decls_text(d, &t);
    Arena old   = d->own;
    d->own      = (Arena){0};
    d->base_url = arena_str(&d->own, d->base_url);
    d->d.n      = 0;
    d->live     = 0;
    parse_into(d, buf_str(&t));
    d->live = (u32)MIN(d->own.total, UINT32_MAX / 4);
    buf_free(&t);
    arena_free(&old);
}

/**
 * Set a property as setProperty() does; an empty value removes it. False when invalid.
 * @param d (Decls*)
 * @param name (Str)
 * @param value (Str)
 * @param important (bool)
 * @return (bool)
 */
bool decls_set(Decls* d, Str name, Str value, bool important) {
    css_init();
    if (!str_trim(value).n && !str_starts(name, S("--"))) {
        decls_remove(d, name);
        return true;
    }
    if (!value.n) {
        decls_remove(d, name);
        return true;
    }
    if (d->a != &d->own)
        d->a = &d->own;
    u32 keep   = d->live;
    d->live    = 0;
    d->touched = false;
    Str text   = arena_str(d->a, str_trim(value));
    Toks t     = {0};
    toks_collect(text, d->a, false, &t);
    bool hv = false, ok = css_raw_ok(t.p, (int)t.n);
    for (size_t i = 0; i < t.n; i++)
        hv |= is_subst(&t.p[i]);
    ok = ok && parse_decl(d, name, t.p, (int)t.n, token_span(text, &t), hv, important, emit_set);
    vec_free(&t);
    d->live = keep;
    if (ok && d->touched) {
        refresh_flags(d);
        changed(d);
    }
    if (ok)
        collect_garbage(d);
    return ok;
}

/**
 * Set a property from tokens with the effect of decls_set(); false when invalid.
 * @param d (Decls*)
 * @param prop (int)
 * @param t (const Tok*)
 * @param n (int)
 * @param important (bool)
 * @return (bool)
 */
bool decls_set_toks(Decls* d, int prop, const Tok* t, int n, bool important) {
    u32 keep = d->live;
    d->live  = 0;
    bool ok  = n && parse_prop(d, prop, t, n, (Str){"", 0}, false, important, emit_set);
    d->live  = keep;
    if (ok) {
        refresh_flags(d);
        changed(d);
        collect_garbage(d);
    }
    return ok;
}

/**
 * Remove a property, for a shorthand all of its longhands; false when none was set.
 * @param d (Decls*)
 * @param name (Str)
 * @return (bool)
 */
bool decls_remove(Decls* d, Str name) {
    int prop     = -1;
    const u16* l = NULL;
    int n        = 0;
    Atom c       = 0;
    if (d->kind || page_desc(d, name))
        c = atom_lower(name);
    else if (str_starts(name, S("--"))) {
        c = atom_find(name);
        if (!c)
            return false;
    } else {
        prop = css_prop_id(name);
        if (prop < 0)
            return false;
    }
    if (prop >= PROP_LONGHANDS)
        n = shorthand_longhands(prop, &l);
    bool hit = false;
    for (int k = 0; k < MAX(n, 1); k++) {
        int i = find(d, c ? PROP_CUSTOM : l ? l[k] : prop, c);
        if (i >= 0) {
            vec_remove(&d->d, (size_t)i);
            hit = true;
        }
    }
    if (hit) {
        refresh_flags(d);
        changed(d);
    }
    return hit;
}

/**
 * Replace all declarations with those in `css`, as the cssText setter does.
 * @param d (Decls*)
 * @param css (Str)
 * @return (void)
 */
void decls_set_text(Decls* d, Str css) {
    d->d.n  = 0;
    d->live = 0;
    if (d->a == &d->own) {
        Str base    = d->base_url;
        Arena old   = d->own;
        d->own      = (Arena){0};
        d->base_url = arena_str(&d->own, base);
        parse_into(d, css);
        arena_free(&old);
    } else {
        d->a = &d->own;
        parse_into(d, css);
    }
    refresh_flags(d);
    changed(d);
}

/**
 * Shorthands holding a longhand, most longhands first.
 * @param prop (int)
 * @param n (int*)
 * @return (const u16*)
 */
static const u16* shorthands_of(int prop, int* n) {
    static u16 list[PROP_LONGHANDS][8];
    static u8 cnt[PROP_LONGHANDS];
    static bool done;
    if (!done) {
        done = true;
        for (int sh = PROP_LONGHANDS; sh < PROP_COUNT; sh++) {
            const u16 *l, *m;
            if (sh == PROP_all || sh == PROP_size || sh == PROP_min_size || sh == PROP_max_size)
                continue;
            int k = shorthand_longhands(sh, &l);
            for (int i = 0; i < k; i++) {
                int p = l[i], at = cnt[p];
                if (at == 8)
                    panic("css: too many shorthands for %s", css_props[p].name);
                while (at > 0 && shorthand_longhands(list[p][at - 1], &m) < k) {
                    list[p][at] = list[p][at - 1];
                    at--;
                }
                list[p][at] = (u16)sh;
                cnt[p]++;
            }
        }
    }
    *n = cnt[prop];
    return list[prop];
}

/**
 * Append "name: value;" with its priority, after a space unless it is first in the text.
 * @param b (Buf*)
 * @param name (Str)
 * @param value (Str)
 * @param important (bool)
 * @param start (size_t)
 * @return (void)
 */
static void put_one(Buf* b, Str name, Str value, bool important, size_t start) {
    if (b->n > start)
        buf_putc(b, ' ');
    buf_puts(b, name);
    buf_puts(b, S(": "));
    buf_puts(b, value);
    buf_puts(b, important ? S(" !important;") : S(";"));
}

/**
 * From i on, a whole `all`: every longhand it sets, side by side, with one value. Returns their
 * number, or 0.
 * @param d (const Decls*)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t all_run(const Decls* d, size_t i) {
    const u16* l;
    size_t n      = (size_t)shorthand_longhands(PROP_all, &l);
    const Decl* x = &d->d.p[i];
    if (d->d.n - i < n || (x->v->t != VT_WIDE && !(x->v->t == VT_PENDING && x->v->kw == PROP_all)))
        return 0;
    for (size_t k = i; k < i + n; k++) {
        const Decl* y = &d->d.p[k];
        if (y->prop >= PROP_FIRST_LOGICAL || y->prop == PROP_direction ||
            y->prop == PROP_unicode_bidi || y->important != x->important || !val_eq(y->v, x->v))
            return 0;
    }
    return n;
}

/**
 * Append the serialization of the block (CSSOM), using shorthands where they fit.
 * @param d (const Decls*)
 * @param out (Buf*)
 * @return (void)
 */
void decls_text(const Decls* d, Buf* out) {
    size_t start                                                                    = out->n;
    u64 done[(PROP_LONGHANDS + 63) / 64]                                            = {0},
                                     tried[(PROP_COUNT - PROP_LONGHANDS + 63) / 64] = {0};
    Buf t                                                                           = {0};
    for (size_t i = 0; i < d->d.n; i++) {
        const Decl* x = &d->d.p[i];
        t.n           = 0;
        if (x->prop == PROP_CUSTOM) {
            put_decl_value(&t, x);
            Buf nm = {0};
            css_put_ident(&nm, atom_str(x->custom));
            put_one(out, buf_str(&nm), buf_str(&t), x->important, start);
            buf_free(&nm);
            continue;
        }
        if (done[x->prop / 64] >> (x->prop % 64) & 1)
            continue;
        size_t run = all_run(d, i);
        if (run) {
            put_decl_value(&t, x);
            if (x->v->t == VT_PENDING)
                val_put(&t, x->v);
            put_one(out, S("all"), buf_str(&t), x->important, start);
            i += run - 1;
            continue;
        }
        int ns;
        const u16* sh = shorthands_of(x->prop, &ns);
        bool hit      = false;
        for (int k = 0; k < ns && !hit; k++) {
            int id = sh[k] - PROP_LONGHANDS, n;
            if (tried[id / 64] >> (id % 64) & 1)
                continue;
            tried[id / 64] |= 1ull << (id % 64);
            const Val* v[MAX_LONGHANDS];
            bool imp = false;
            if (!gather(d, sh[k], v, &n, &imp))
                continue;
            const u16* l;
            shorthand_longhands(sh[k], &l);
            bool fresh = true;
            for (int j = 0; j < n; j++)
                fresh &= !(done[l[j] / 64] >> (l[j] % 64) & 1);
            t.n = 0;
            if (!fresh || !put_shorthand(sh[k], v, n, &t))
                continue;
            put_one(out, css_prop_name(sh[k]), buf_str(&t), imp, start);
            for (int j = 0; j < n; j++)
                done[l[j] / 64] |= 1ull << (l[j] % 64);
            hit = true;
        }
        if (hit)
            continue;
        t.n = 0;
        put_decl_value(&t, x);
        put_one(out, css_prop_name(x->prop), buf_str(&t), x->important, start);
    }
    buf_free(&t);
}

/**
 * Report whether the declaration would be accepted, as CSS.supports(property, value).
 * @param prop (Str)
 * @param value (Str)
 * @return (bool)
 */
bool css_supports(Str prop, Str value) {
    css_init();
    if (!str_trim(value).n && !str_starts(prop, S("--")))
        return false;
    Decls* d = decls_new(NULL, (Str){0}, 0);
    bool ok  = decls_set(d, prop, value, false);
    if (!value.n)
        ok = true;
    decls_free(d);
    return ok;
}
