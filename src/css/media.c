#include "css_int.h"
#include "cssc.h"
#include "selector.h"
#include <math.h>

typedef enum {
    CD_AND,
    CD_OR,
    CD_NOT,
    CD_BOOL,
    CD_UNKNOWN,
    CD_FEATURE,
    CD_QUERY,
    CD_LIST,
    CD_STYLE,
    CD_MEDIA
} CondOp;

typedef enum { FT_LENGTH, FT_RATIO, FT_NUMBER, FT_INT, FT_RES, FT_KW } FeatType;

enum { OP_NONE, OP_EQ, OP_LT, OP_LE, OP_GT, OP_GE };

struct Cond {
    u8 op, feat, cmp[2], qual;
    bool value, prefixed, paren;
    u16 kw;
    const Val* v[2];
    Atom name;
    const RawVal* raw[3];
    const char* fn;
    Str text;
    int n;
    const Cond** k;
};

typedef enum {
    MF_WIDTH,
    MF_HEIGHT,
    MF_INLINE_SIZE,
    MF_BLOCK_SIZE,
    MF_ASPECT,
    MF_ORIENTATION,
    MF_DEVICE_WIDTH,
    MF_DEVICE_HEIGHT,
    MF_DEVICE_ASPECT,
    MF_RESOLUTION,
    MF_DPR,
    MF_COLOR,
    MF_COLOR_INDEX,
    MF_MONO,
    MF_GRID,
    MF_HOVER,
    MF_ANY_HOVER,
    MF_POINTER,
    MF_ANY_POINTER,
    MF_SCHEME,
    MF_MOTION,
    MF_CONTRAST,
    MF_TRANSPARENCY,
    MF_DATA,
    MF_FORCED,
    MF_INVERTED,
    MF_SCRIPTING,
    MF_UPDATE,
    MF_OVF_BLOCK,
    MF_OVF_INLINE,
    MF_GAMUT,
    MF_RANGE,
    MF_VIDEO_RANGE,
    MF_DISPLAY,
    MF_SCAN,
    MF_TRANSFORM3D,
    MF_STUCK,
    MF_SNAPPED,
    MF_SCROLLABLE,
    MF_SCROLLED
} Feat;

enum { IN_MEDIA = 1, IN_CONTAINER = 2, IN_SCROLL_STATE = 4 };

#define SIDES "none|top|right|bottom|left|block-start|inline-start|block-end|inline-end"

static const struct {
    const char* name;
    u8 feat, type, where;
    const char* kws;
} feats[] = {
    {"width", MF_WIDTH, FT_LENGTH, 3, 0},
    {"height", MF_HEIGHT, FT_LENGTH, 3, 0},
    {"inline-size", MF_INLINE_SIZE, FT_LENGTH, 2, 0},
    {"block-size", MF_BLOCK_SIZE, FT_LENGTH, 2, 0},
    {"aspect-ratio", MF_ASPECT, FT_RATIO, 3, 0},
    {"orientation", MF_ORIENTATION, FT_KW, 3, "portrait|landscape"},
    {"device-width", MF_DEVICE_WIDTH, FT_LENGTH, 1, 0},
    {"device-height", MF_DEVICE_HEIGHT, FT_LENGTH, 1, 0},
    {"device-aspect-ratio", MF_DEVICE_ASPECT, FT_RATIO, 1, 0},
    {"resolution", MF_RESOLUTION, FT_RES, 1, 0},
    {"-webkit-device-pixel-ratio", MF_DPR, FT_NUMBER, 1, 0},
    {"color", MF_COLOR, FT_INT, 1, 0},
    {"color-index", MF_COLOR_INDEX, FT_INT, 1, 0},
    {"monochrome", MF_MONO, FT_INT, 1, 0},
    {"grid", MF_GRID, FT_INT, 1, 0},
    {"hover", MF_HOVER, FT_KW, 1, "none|hover"},
    {"any-hover", MF_ANY_HOVER, FT_KW, 1, "none|hover"},
    {"pointer", MF_POINTER, FT_KW, 1, "none|coarse|fine"},
    {"any-pointer", MF_ANY_POINTER, FT_KW, 1, "none|coarse|fine"},
    {"prefers-color-scheme", MF_SCHEME, FT_KW, 1, "light|dark"},
    {"prefers-reduced-motion", MF_MOTION, FT_KW, 1, "no-preference|reduce"},
    {"prefers-contrast", MF_CONTRAST, FT_KW, 1, "no-preference|more|less|custom"},
    {"prefers-reduced-transparency", MF_TRANSPARENCY, FT_KW, 1, "no-preference|reduce"},
    {"prefers-reduced-data", MF_DATA, FT_KW, 1, "no-preference|reduce"},
    {"forced-colors", MF_FORCED, FT_KW, 1, "none|active"},
    {"inverted-colors", MF_INVERTED, FT_KW, 1, "none|inverted"},
    {"scripting", MF_SCRIPTING, FT_KW, 1, "none|initial-only|enabled"},
    {"update", MF_UPDATE, FT_KW, 1, "none|slow|fast"},
    {"overflow-block", MF_OVF_BLOCK, FT_KW, 1, "none|scroll|paged"},
    {"overflow-inline", MF_OVF_INLINE, FT_KW, 1, "none|scroll"},
    {"color-gamut", MF_GAMUT, FT_KW, 1, "srgb|p3|rec2020"},
    {"dynamic-range", MF_RANGE, FT_KW, 1, "standard|high"},
    {"video-dynamic-range", MF_VIDEO_RANGE, FT_KW, 1, "standard|high"},
    {"display-mode", MF_DISPLAY, FT_KW, 1,
     "fullscreen|standalone|minimal-ui|browser|picture-in-picture|window-controls-overlay"},
    {"scan", MF_SCAN, FT_KW, 1, "interlace|progressive"},
    {"-webkit-transform-3d", MF_TRANSFORM3D, FT_INT, 1, 0},
    {"stuck", MF_STUCK, FT_KW, IN_SCROLL_STATE, SIDES},
    {"snapped", MF_SNAPPED, FT_KW, IN_SCROLL_STATE, "none|x|y|block|inline|both"},
    {"scrollable", MF_SCROLLABLE, FT_KW, IN_SCROLL_STATE, SIDES "|x|y|block|inline"},
    {"scrolled", MF_SCROLLED, FT_KW, IN_SCROLL_STATE, SIDES "|x|y|block|inline"},
};

/**
 * Return the index in `feats` of a feature id.
 * @param feat (u8)
 * @return (int)
 */
static int feat_index(u8 feat) {
    for (int i = 0; i < (int)ARRAY_LEN(feats); i++)
        if (feats[i].feat == feat)
            return i;
    return 0;
}

typedef enum { M_MEDIA, M_SUPPORTS, M_CONTAINER, M_STYLE, M_SCROLL, M_IF } Mode;

/**
 * Allocate a condition node with room for `n` children.
 * @param a (Arena*)
 * @param op (u8)
 * @param n (int)
 * @return (Cond*)
 */
static Cond* cn(Arena* a, u8 op, int n) {
    Cond* c = arena_new(a, Cond);
    c->op   = op;
    c->n    = n;
    if (n)
        c->k = arena_array(a, const Cond*, n);
    return c;
}

/**
 * Return the source text of the tokens [i, e).
 * @param p (const PS*)
 * @param i (int)
 * @param e (int)
 * @return (Str)
 */
static Str src_range(const PS* p, int i, int e) {
    return i < e ? str_n(p->src + p->t[i].start, p->t[e - 1].end - p->t[i].start) : (Str){"", 0};
}

/**
 * Parse a feature value of type FT_*; false for keyword features and on a mismatch.
 * @param p (PS*)
 * @param type (u8)
 * @param v (const Val**)
 * @return (bool)
 */
static bool feat_value(PS* p, u8 type, const Val** v) {
    static const G* g[6];
    static const char* const gr[] = {"<length>", "<num+> [ / <num+> ]?", "<num>",
                                     "<int>",    "<res> | infinite",     NULL};
    if (type == FT_KW)
        return false;
    if (!g[type])
        g[type] = grammar_compile(str_c(gr[type]));
    return grammar_match(g[type], p, v);
}

/**
 * Consume a comparison operator and return OP_*, or OP_NONE when there is none.
 * @param p (PS*)
 * @return (int)
 */
static int take_cmp(PS* p) {
    const Tok* t = ps_peek(p);
    if (!t || t->type != TK_DELIM)
        return OP_NONE;
    char c = t->s.p[0];
    if (c != '<' && c != '>' && c != '=')
        return OP_NONE;
    p->i++;
    const Tok* u = ps_peek(p);
    if (c != '=' && u && u->type == TK_DELIM && u->s.p[0] == '=' && !(u->flags & TF_WS_BEFORE)) {
        p->i++;
        return c == '<' ? OP_LE : OP_GE;
    }
    return c == '<' ? OP_LT : c == '>' ? OP_GT : OP_EQ;
}

/**
 * Find a feature by name for a mode, or -1; `*pfx` is 1 for min-, 2 for max-.
 * @param s (Str)
 * @param m (Mode)
 * @param pfx (int*)
 * @return (int)
 */
static int feat_find(Str s, Mode m, int* pfx) {
    *pfx = 0;
    char t[48];
    if (s.n >= sizeof t)
        return -1;
    for (size_t i = 0; i < s.n; i++)
        t[i] = (char)ch_lower((u8)s.p[i]);
    Str n        = str_n(t, s.n);
    const int w0 = m == M_MEDIA ? IN_MEDIA : m == M_SCROLL ? IN_SCROLL_STATE : IN_CONTAINER;
    for (int k = 0; k < 3; k++) {
        Str w = n;
        if (k == 1) {
            if (str_starts(n, S("min-")))
                w = str_sub(n, 4, n.n);
            else if (str_starts(n, S("-webkit-min-"))) {
                memmove(t + 8, t + 12, n.n - 12);
                w = str_n(t, n.n - 4);
            } else
                continue;
        }
        if (k == 2) {
            if (str_starts(n, S("max-")))
                w = str_sub(n, 4, n.n);
            else if (str_starts(n, S("-webkit-max-"))) {
                memmove(t + 8, t + 12, n.n - 12);
                w = str_n(t, n.n - 4);
            } else
                continue;
        }
        for (int i = 0; i < (int)ARRAY_LEN(feats); i++)
            if ((feats[i].where & w0) && str_eq(w, str_c(feats[i].name)) &&
                (!k || feats[i].type != FT_KW)) {
                *pfx = k;
                return i;
            }
    }
    return -1;
}

/**
 * The contents of ( ... ) as a media or container feature. NULL when it is not one.
 * @param p (PS*)
 * @param m (Mode)
 * @return (Cond*)
 */
static Cond* parse_feature(PS* p, Mode m) {
    Cond* c      = cn(p->a, CD_FEATURE, 0);
    const Tok* t = ps_peek(p);
    int pfx, f;
    if (!t)
        return NULL;
    if (t->type == TK_IDENT && (f = feat_find(t->s, m, &pfx)) >= 0) {
        p->i++;
        c->feat = feats[f].feat;
        t       = ps_peek(p);
        if (!t)
            return pfx ? NULL : c;
        if (t->type == TK_COLON) {
            p->i++;
            c->prefixed = pfx != 0;
            c->cmp[1]   = pfx == 1 ? OP_GE : pfx == 2 ? OP_LE : OP_EQ;
            if (feats[f].type == FT_KW) {
                t = ps_peek(p);
                if (!t || t->type != TK_IDENT || p->i + 1 != p->n)
                    return NULL;
                const char* k = feats[f].kws;
                for (; k; k = strchr(k, '|') ? strchr(k, '|') + 1 : NULL) {
                    Str w = str_n(k, strcspn(k, "|"));
                    if (str_ieq(w, t->s)) {
                        c->kw   = t->kw;
                        c->text = w;
                        p->i++;
                        return c;
                    }
                }
                return NULL;
            }
            return feat_value(p, feats[f].type, &c->v[1]) && p->i == p->n ? c : NULL;
        }
        if (pfx || feats[f].type == FT_KW || feats[f].feat == MF_GRID ||
            !(c->cmp[1] = (u8)take_cmp(p)))
            return NULL;
        c->value = true;
        return feat_value(p, feats[f].type, &c->v[1]) && p->i == p->n ? c : NULL;
    }
    int at = -1;
    for (int i = p->i; i < p->n; i++) {
        if (p->t[i].type == TK_FUNC) {
            i = (int)MIN(p->t[i].match, (u32)p->n);
            continue;
        }
        if (p->t[i].type == TK_IDENT && (f = feat_find(p->t[i].s, m, &pfx)) >= 0 && !pfx) {
            at = i;
            break;
        }
    }
    if (at < 0)
        return NULL;
    c->feat = feats[f].feat;
    if (feats[f].type == FT_KW || c->feat == MF_GRID)
        return NULL;
    if (!feat_value(p, feats[f].type, &c->v[0]) || !(c->cmp[0] = (u8)take_cmp(p)) || p->i != at)
        return NULL;
    p->i++;
    if (p->i == p->n)
        return c;
    if (!(c->cmp[1] = (u8)take_cmp(p)) || !feat_value(p, feats[f].type, &c->v[1]) || p->i != p->n)
        return NULL;
    bool lt0 = c->cmp[0] == OP_LT || c->cmp[0] == OP_LE,
         lt1 = c->cmp[1] == OP_LT || c->cmp[1] == OP_LE;
    return c->cmp[0] == OP_EQ || c->cmp[1] == OP_EQ || lt0 != lt1 ? NULL : c;
}

static Cond* parse_cond(PS* p, Mode m, bool allow_or);

/**
 * Return the index of the first comma outside nested blocks, or the end.
 * @param q (const PS*)
 * @return (int)
 */
static int find_top_comma(const PS* q) {
    int i = q->i;
    for (; i < q->n; i++) {
        u8 k = q->t[i].type;
        if (k == TK_COMMA)
            break;
        if (k == TK_FUNC || k == TK_LPAREN || k == TK_LBRACK)
            i = (int)MIN(q->t[i].match, (u32)q->n);
    }
    return MIN(i, q->n);
}

/**
 * Is [i, e) a <declaration-value>, with no `;` or `!` at the top?
 * @param q (const PS*)
 * @param i (int)
 * @param e (int)
 * @return (bool)
 */
static bool decl_value(const PS* q, int i, int e) {
    for (; i < e; i++) {
        u8 k = q->t[i].type;
        if (k == TK_SEMI || k == TK_BADSTR || k == TK_BADURL || k == TK_RPAREN || k == TK_RBRACK ||
            k == TK_RBRACE || (k == TK_DELIM && q->t[i].s.p[0] == '!'))
            return false;
        if (k == TK_FUNC || k == TK_LPAREN || k == TK_LBRACK || k == TK_LBRACE)
            i = (int)MIN(q->t[i].match, (u32)e);
    }
    return true;
}

/**
 * The contents of style( ... ) or of parentheses in it, when that is one feature.
 * @param q (PS*)
 * @return (Cond*)
 */
static Cond* style_feature(PS* q) {
    const Tok* f = ps_peek(q);
    if (!f)
        return NULL;
    Cond* c   = cn(q->a, CD_STYLE, 0);
    bool prop = f->type == TK_IDENT && f->s.n > 2 && str_starts(f->s, S("--"));
    if (prop && q->i + 1 == q->n) {
        c->name = atom(f->s);
        q->i    = q->n;
        return c;
    }
    if (prop && q->t[q->i + 1].type == TK_COLON) {
        int e = q->n;
        if (e - q->i > 3 && q->t[e - 1].kw == KW_important && q->t[e - 2].type == TK_DELIM &&
            q->t[e - 2].s.p[0] == '!')
            e -= 2;
        if (!decl_value(q, q->i + 2, e))
            return NULL;
        c->name   = atom(f->s);
        c->raw[0] = raw_parse(q->a, src_range(q, q->i + 2, e), q->base_url);
        q->i      = q->n;
        return raw_syntax_ok(c->raw[0]->toks, c->raw[0]->n) ? c : NULL;
    }
    for (int k = 0; k < 3; k++) {
        int s = q->i;
        for (; q->i < q->n; q->i++) {
            const Tok* t = &q->t[q->i];
            if (t->type == TK_DELIM && strchr("<>=", t->s.p[0]))
                break;
            if (t->type == TK_FUNC || t->type == TK_LPAREN || t->type == TK_LBRACK ||
                t->type == TK_LBRACE)
                q->i = (int)MIN(t->match, (u32)q->n);
        }
        if (q->i == s || !decl_value(q, s, q->i))
            return NULL;
        c->raw[k] = raw_parse(q->a, src_range(q, s, q->i), q->base_url);
        if (!raw_syntax_ok(c->raw[k]->toks, c->raw[k]->n))
            return NULL;
        if (q->i >= q->n)
            break;
        if (k == 2 || !(c->cmp[k] = (u8)take_cmp(q)))
            return NULL;
    }
    if (!c->cmp[0] || !c->raw[1] || (c->cmp[1] && !c->raw[2]))
        return NULL;
    bool lt0 = c->cmp[0] == OP_LT || c->cmp[0] == OP_LE,
         lt1 = c->cmp[1] == OP_LT || c->cmp[1] == OP_LE;
    return c->cmp[1] && (c->cmp[0] == OP_EQ || c->cmp[1] == OP_EQ || lt0 != lt1) ? NULL : c;
}

/**
 * Put a condition in parentheses, after function name `fn` if not NULL.
 * @param p (PS*)
 * @param c (Cond*)
 * @param fn (const char*)
 * @return (Cond*)
 */
static Cond* wrap(PS* p, Cond* c, const char* fn) {
    Cond* w  = cn(p->a, CD_AND, 1);
    w->k[0]  = c;
    w->paren = true;
    w->fn    = fn;
    return w;
}

/**
 * Test whether a declaration in parentheses, name at the cursor, is supported.
 * @param q (const PS*)
 * @param name (Str)
 * @return (bool)
 */
static bool supports_decl(const PS* q, Str name) {
    Str val = src_range(q, q->i + 2, q->n);
    Toks tk = {0};
    Arena a = {0};
    toks_collect(val, &a, false, &tk);
    if (tk.n >= 2 && tk.p[tk.n - 1].kw == KW_important && tk.p[tk.n - 2].type == TK_DELIM &&
        tk.p[tk.n - 2].s.p[0] == '!')
        val = str_trim(str_sub(val, 0, tk.p[tk.n - 2].start));
    bool ok = css_supports(name, val);
    vec_free(&tk);
    arena_free(&a);
    return ok;
}

/**
 * Test whether the argument of selector() is one complex selector that parses strictly.
 * @param q (PS*)
 * @return (bool)
 */
static bool supports_selector(PS* q) {
    if (q->i >= q->n)
        return false;
    Selector* sel = sel_parse(src_range(q, q->i, q->n), &(SelParseOpts){.strict = true});
    if (!sel)
        return false;
    selector_free(sel);
    return find_top_comma(q) == q->n;
}

/**
 * Set the value of an at-rule() condition, and its text in serialized form when it is valid.
 * @param p (PS*)
 * @param q (PS*)
 * @param c (Cond*)
 * @return (void)
 */
static void supports_at_rule(PS* p, PS* q, Cond* c) {
    static const u16 known[] = {KW_media,
                                KW_supports,
                                KW_import,
                                KW_namespace,
                                KW_font_face,
                                KW_keyframes,
                                KW__webkit_keyframes,
                                KW_page,
                                KW_layer,
                                KW_container,
                                KW_property,
                                KW_scope,
                                KW_starting_style,
                                KW_counter_style};
    const Tok* f             = ps_peek(q);
    if (!f || f->type != TK_AT || q->i + 1 != q->n)
        return;
    u16 kw = kw_id(f->s);
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        c->value |= known[i] == kw;
    Buf b = {0};
    buf_puts(&b, S("at-rule(@"));
    css_put_ident(&b, f->s);
    buf_putc(&b, ')');
    c->text = arena_str(p->a, buf_str(&b));
    buf_free(&b);
}

/**
 * Test whether the argument of font-format() or font-tech() is one that src/text can load.
 * @param q (PS*)
 * @param format (bool)
 * @return (bool)
 */
static bool supports_font(PS* q, bool format) {
    static const u16 fmt[]  = {KW_opentype, KW_truetype, KW_woff, KW_woff2, KW_collection},
                     tech[] = {KW_features_opentype, KW_variations, KW_color_colrv0, KW_color_sbix};
    const Tok* f            = ps_peek(q);
    if (!f || f->type != TK_IDENT || q->i + 1 != q->n)
        return false;
    const u16* k = format ? fmt : tech;
    size_t n     = format ? ARRAY_LEN(fmt) : ARRAY_LEN(tech);
    for (size_t i = 0; i < n; i++)
        if (k[i] == f->kw)
            return true;
    return false;
}

/**
 * Parse a function of @supports, evaluated at once; NULL when the function is not one of them.
 * @param p (PS*)
 * @param q (PS*)
 * @param fn (u16)
 * @param text (Str)
 * @return (Cond*)
 */
static Cond* leaf_supports(PS* p, PS* q, u16 fn, Str text) {
    if (fn != KW_selector && fn != KW_at_rule && fn != KW_font_format && fn != KW_font_tech)
        return NULL;
    Cond* c = cn(p->a, CD_BOOL, 0);
    c->text = text;
    if (fn == KW_selector)
        c->value = supports_selector(q);
    else if (fn == KW_at_rule)
        supports_at_rule(p, q, c);
    else
        c->value = supports_font(q, fn == KW_font_format);
    return c;
}

/**
 * Parse the inside of parentheses as a feature, a declaration or a condition; NULL if it is none.
 * @param p (PS*)
 * @param q (PS*)
 * @param m (Mode)
 * @param text (Str)
 * @return (Cond*)
 */
static Cond* leaf_paren(PS* p, PS* q, Mode m, Str text) {
    PS r         = *q;
    const Tok* f = ps_peek(q);
    Cond* c;
    if (m == M_SUPPORTS) {
        if (f && f->type == TK_IDENT && q->i + 1 < q->n && q->t[q->i + 1].type == TK_COLON) {
            c        = cn(p->a, CD_BOOL, 0);
            c->value = supports_decl(q, f->s);
            c->text  = text;
            return c;
        }
    } else if (m == M_STYLE) {
        if ((c = style_feature(&r)))
            return wrap(p, c, "");
    } else if (m != M_IF && (c = parse_feature(&r, m))) {
        c->paren = true;
        return c;
    }
    if (!f || (f->type != TK_LPAREN && f->type != TK_FUNC && f->kw != KW_not))
        return NULL;
    r = *q;
    c = parse_cond(&r, m, true);
    return c && r.i == r.n ? wrap(p, c, "") : NULL;
}

/**
 * Parse the inside of style() as one feature or a condition; NULL if it is neither.
 * @param p (PS*)
 * @param q (const PS*)
 * @return (Cond*)
 */
static Cond* leaf_style(PS* p, const PS* q) {
    PS r    = *q;
    Cond* c = style_feature(&r);
    if (c)
        return wrap(p, c, "style");
    r = *q;
    c = parse_cond(&r, M_STYLE, true);
    return c && r.i == r.n ? wrap(p, c, "style") : NULL;
}

/**
 * Parse the inside of scroll-state() as one feature or a condition; NULL if it is neither.
 * @param p (PS*)
 * @param q (const PS*)
 * @return (Cond*)
 */
static Cond* leaf_scroll(PS* p, const PS* q) {
    PS r    = *q;
    Cond* c = parse_feature(&r, M_SCROLL);
    if (c) {
        c->fn = "scroll-state";
        return c;
    }
    r = *q;
    c = parse_cond(&r, M_SCROLL, true);
    return c && r.i == r.n ? wrap(p, c, "scroll-state") : NULL;
}

/**
 * Parse the inside of media() or supports() in if(); supports() is evaluated at once.
 * @param p (PS*)
 * @param q (const PS*)
 * @param media (bool)
 * @return (Cond*)
 */
static Cond* leaf_if(PS* p, const PS* q, bool media) {
    Cond* c = cn(p->a, media ? CD_MEDIA : CD_BOOL, 1);
    Str in  = src_range(q, q->i, q->n);
    if (!media) {
        c->n     = 0;
        c->value = css_supports_condition(in);
        return c;
    }
    PS r = *q;
    if (!(c->k[0] = parse_feature(&r, M_MEDIA)))
        c->k[0] = cond_parse_media(in, p->a);
    return c;
}

/**
 * Parse a condition in parentheses or a function; NULL on an error, CD_UNKNOWN if not understood.
 * @param p (PS*)
 * @param m (Mode)
 * @return (Cond*)
 */
static Cond* leaf(PS* p, Mode m) {
    int s        = p->i;
    const Tok* t = ps_peek(p);
    if (!t || (t->type != TK_LPAREN && t->type != TK_FUNC) || p->depth > 60)
        return NULL;
    PS q     = ps_enter(p);
    Str text = src_range(p, s, p->i);
    Cond* c  = NULL;
    if (t->type == TK_LPAREN)
        c = leaf_paren(p, &q, m, text);
    else if (m == M_SUPPORTS)
        c = leaf_supports(p, &q, t->kw, text);
    else if ((m == M_CONTAINER || m == M_IF) && t->kw == KW_style)
        c = leaf_style(p, &q);
    else if (m == M_CONTAINER && t->kw == KW_scroll_state)
        c = leaf_scroll(p, &q);
    else if (m == M_IF && (t->kw == KW_media || t->kw == KW_supports))
        c = leaf_if(p, &q, t->kw == KW_media);
    if (c)
        return c;
    if (t->type == TK_LPAREN && q.i == q.n)
        return NULL;
    c       = cn(p->a, m == M_SUPPORTS ? CD_BOOL : CD_UNKNOWN, 0);
    c->text = text;
    return c;
}

/**
 * Parse a condition with not, and, or; mixing and with or is an error, giving NULL.
 * @param p (PS*)
 * @param m (Mode)
 * @param allow_or (bool)
 * @return (Cond*)
 */
static Cond* parse_cond(PS* p, Mode m, bool allow_or) {
    const Tok* t = ps_peek(p);
    if (t && t->type == TK_IDENT && t->kw == KW_not) {
        p->i++;
        Cond *k = leaf(p, m), *c;
        if (!k)
            return NULL;
        c       = cn(p->a, CD_NOT, 1);
        c->k[0] = k;
        return c;
    }
    VEC(const Cond*) v = {0};
    Cond* c            = leaf(p, m);
    if (!c)
        return NULL;
    vec_push(&v, c);
    u16 joint = 0;
    while ((t = ps_peek(p)) && t->type == TK_IDENT &&
           (t->kw == KW_and || (allow_or && t->kw == KW_or))) {
        if (joint && joint != t->kw) {
            vec_free(&v);
            return NULL;
        }
        joint = t->kw;
        p->i++;
        c = leaf(p, m);
        if (!c) {
            vec_free(&v);
            return NULL;
        }
        vec_push(&v, c);
    }
    if (joint) {
        c = cn(p->a, joint == KW_and ? CD_AND : CD_OR, (int)v.n);
        memcpy(c->k, v.p, v.n * sizeof *v.p);
    }
    vec_free(&v);
    return c;
}

/**
 * Parse one media query to the end of p; NULL when it is invalid.
 * @param p (PS*)
 * @return (Cond*)
 */
static Cond* parse_query(PS* p) {
    Cond* q      = cn(p->a, CD_QUERY, 1);
    const Tok* t = ps_peek(p);
    if (t && t->type == TK_IDENT) {
        int s = p->i;
        if (t->kw == KW_not || t->kw == KW_only) {
            q->qual = t->kw == KW_not ? 1 : 2;
            p->i++;
            t = ps_peek(p);
        }
        if (t && t->type == TK_IDENT) {
            if (t->kw == KW_and || t->kw == KW_or || t->kw == KW_not || t->kw == KW_only ||
                t->kw == KW_layer)
                return NULL;
            q->name = atom_lower(t->s);
            p->i++;
            t = ps_peek(p);
            if (!t)
                return q;
            if (t->type != TK_IDENT || t->kw != KW_and)
                return NULL;
            p->i++;
            t = ps_peek(p);
            if (!(q->k[0] = parse_cond(p, M_MEDIA, false)))
                return NULL;
            return p->i == p->n ? q : NULL;
        }
        if (q->qual == 2)
            return NULL;
        p->i    = s;
        q->qual = 0;
    }
    return (q->k[0] = parse_cond(p, M_MEDIA, true)) && p->i == p->n ? q : NULL;
}

/**
 * Parse a media query list into arena `a`; an invalid query becomes `not all`.
 * @param s (Str)
 * @param a (Arena*)
 * @return (Cond*)
 */
Cond* cond_parse_media(Str s, Arena* a) {
    css_init();
    s      = arena_str(a, s);
    Toks t = {0};
    toks_collect(s, a, false, &t);
    VEC(const Cond*) v = {0};
    for (size_t i = 0; t.n && i <= t.n;) {
        size_t j = i;
        while (j < t.n && t.p[j].type != TK_COMMA)
            j = t.p[j].type == TK_FUNC || t.p[j].type == TK_LPAREN || t.p[j].type == TK_LBRACK ||
                        t.p[j].type == TK_LBRACE
                    ? MIN((size_t)t.p[j].match + 1, t.n)
                    : j + 1;
        PS p    = {.t = t.p, .i = (int)i, .n = (int)j, .a = a, .src = s.p, .flags = PF_NO_TREE};
        Cond* q = parse_query(&p);
        if (!q) {
            q       = cn(a, CD_QUERY, 1);
            q->qual = 1;
            q->name = ATOM("all");
        }
        vec_push(&v, q);
        i = j + 1;
    }
    Cond* l = cn(a, CD_LIST, (int)v.n);
    if (v.n)
        memcpy(l->k, v.p, v.n * sizeof *v.p);
    vec_free(&v);
    vec_free(&t);
    return l;
}

/**
 * Build the media condition of a C rule table from its CM_* bits.
 * @param a (Arena*)
 * @param m (u32)
 * @return (Cond*)
 */
Cond* cond_of_table(Arena* a, u32 m) {
    Cond *l = cn(a, CD_LIST, 1), *q = cn(a, CD_QUERY, 1), *all = cn(a, CD_AND, 5);
    l->k[0] = q;
    if (m & (CM_PRINT | CM_SCREEN))
        q->name = m & CM_PRINT ? ATOM("print") : ATOM("screen");
    all->n = 0;
    for (int i = 0; i < 5; i++) {
        u32 w = i > 2 ? m >> (i == 3 ? 8 : 20) & 4095 : 0;
        if (i > 2 ? !w : !(m & (u32[]){CM_DARK, CM_LIGHT, CM_REDUCED_MOTION}[i]))
            continue;
        Cond* c   = cn(a, CD_FEATURE, 0);
        c->cmp[1] = i == 3 ? OP_GE : i == 4 ? OP_LE : OP_EQ;
        if (w) {
            c->feat     = MF_WIDTH;
            c->prefixed = true;
            c->v[1]     = val_new_dim(a, w, U_px);
        } else {
            c->feat = i == 2 ? MF_MOTION : MF_SCHEME;
            c->text = i == 0 ? S("dark") : i == 1 ? S("light") : S("reduce");
            c->kw   = kw_id(c->text);
        }
        all->k[all->n++] = c;
    }
    q->k[0] = all->n > 1 ? all : all->n ? all->k[0] : NULL;
    return l;
}

/**
 * Parse a whole string as a condition, after a container name if asked; NULL when invalid.
 * @param s (Str)
 * @param a (Arena*)
 * @param m (Mode)
 * @param name (Atom*)
 * @return (Cond*)
 */
static Cond* parse_whole(Str s, Arena* a, Mode m, Atom* name) {
    css_init();
    s      = arena_str(a, s);
    Toks t = {0};
    toks_collect(s, a, false, &t);
    PS p = {.t = t.p, .n = (int)t.n, .a = a, .src = s.p};
    if (name) {
        *name        = 0;
        const Tok* f = ps_peek(&p);
        if (f && f->type == TK_IDENT && f->kw != KW_not && f->kw != KW_and && f->kw != KW_or &&
            f->kw != KW_none && css_valid_custom_ident(f->kw)) {
            *name = atom(f->s);
            p.i++;
        }
    }
    Cond* c;
    if (name && *name && p.i == p.n) {
        c        = cn(a, CD_BOOL, 0);
        c->value = true;
    } else {
        c = parse_cond(&p, m, true);
        if (p.i != p.n)
            c = NULL;
    }
    vec_free(&t);
    return c;
}

/**
 * Parse the condition of @supports; NULL when invalid.
 * @param s (Str)
 * @param a (Arena*)
 * @return (Cond*)
 */
Cond* cond_parse_supports(Str s, Arena* a) { return parse_whole(s, a, M_SUPPORTS, NULL); }

/**
 * Parse the condition of an if() branch; NULL when invalid.
 * @param s (Str)
 * @param a (Arena*)
 * @return (Cond*)
 */
Cond* cond_parse_if(Str s, Arena* a) { return parse_whole(s, a, M_IF, NULL); }

/**
 * Parse a container name and condition; NULL when invalid, `*name` 0 when not given.
 * @param s (Str)
 * @param a (Arena*)
 * @param name (Atom*)
 * @return (Cond*)
 */
Cond* cond_parse_container(Str s, Arena* a, Atom* name) {
    return parse_whole(s, a, M_CONTAINER, name);
}

typedef struct Ev {
    const MediaEnv* m;
    const ContainerInfo* c;
    const CalcEnv* env;
} Ev;

/**
 * Resolve a unit in a media query, against the initial font and the viewport.
 * @param ud (void*)
 * @param u (u8)
 * @param px (f64*)
 * @return (bool)
 */
static bool media_unit(void* ud, u8 u, f64* px) {
    const MediaEnv* m = ud;
    f64 w = m->width / 100, h = m->height / 100;
    switch (u) {
    case U_em:
    case U_rem:
    case U_ic:
    case U_ric:
        *px = 16;
        return true;
    case U_ex:
    case U_rex:
    case U_ch:
    case U_rch:
        *px = 8;
        return true;
    case U_cap:
    case U_rcap:
        *px = 11.5;
        return true;
    case U_lh:
    case U_rlh:
        *px = 18.4;
        return true;
    case U_vw:
    case U_svw:
    case U_lvw:
    case U_dvw:
    case U_vi:
    case U_svi:
    case U_lvi:
    case U_dvi:
    case U_cqw:
    case U_cqi:
        *px = w;
        return true;
    case U_vh:
    case U_svh:
    case U_lvh:
    case U_dvh:
    case U_vb:
    case U_svb:
    case U_lvb:
    case U_dvb:
    case U_cqh:
    case U_cqb:
        *px = h;
        return true;
    case U_vmin:
    case U_svmin:
    case U_lvmin:
    case U_dvmin:
    case U_cqmin:
        *px = MIN(w, h);
        return true;
    case U_vmax:
    case U_svmax:
    case U_lvmax:
    case U_dvmax:
    case U_cqmax:
        *px = MAX(w, h);
        return true;
    default:
        return false;
    }
}

/**
 * Evaluate a feature value; a ratio gives its quotient and a keyword infinity.
 * @param v (const Val*)
 * @param env (const CalcEnv*)
 * @return (f64)
 */
static f64 num_of(const Val* v, const CalcEnv* env) {
    if (!v)
        return 0;
    if (v->t == VT_KW)
        return INFINITY;
    if (v->t == VT_SEQ) {
        f64 a = num_of(v->v[0], env), b = v->v[1] ? num_of(v->v[1]->v[1], env) : 1;
        return b == 0 ? (a == 0 ? NAN : INFINITY) : a / b;
    }
    CalcNode l = {.op = CO_LEAF, .unit = v->t == VT_NUM ? U_NUM : v->unit, .v = v->num};
    f64 r      = 0;
    calc_eval(v->t == VT_CALC ? v->calc : &l, env, &r);
    if (v->t == VT_CALC && v->kw == CR_INT)
        r = floor(r + 0.5);
    return r;
}

/**
 * Compare two numbers by OP_* with a tolerance for rounding.
 * @param a (f64)
 * @param op (u8)
 * @param b (f64)
 * @param ratio (bool)
 * @return (bool)
 */
static bool cmp(f64 a, u8 op, f64 b, bool ratio) {
    f64 eps = ratio ? 1e-6 * fabs(b) : 1e-6;
    switch (op) {
    case OP_LT:
        return a < b - eps;
    case OP_LE:
        return a <= b + eps;
    case OP_GT:
        return a > b + eps;
    case OP_GE:
        return a >= b - eps;
    default:
        return fabs(a - b) <= eps || a == b;
    }
}

/**
 * Evaluate a feature that asks whether the user prefers something.
 * @param on (bool) they do
 * @param yes (const char*) the keyword for that
 * @param w (Str) the keyword asked for
 * @param boolean (bool) none was given
 * @return (bool)
 */
static bool wish(bool on, const char* yes, Str w, bool boolean) {
    return boolean || str_eq(w, str_c(yes)) ? on : !on && str_eq(w, S("no-preference"));
}

/**
 * Evaluate a feature with keyword values; -1 when it is unknown.
 * @param e (const Ev*)
 * @param c (const Cond*)
 * @return (int)
 */
static int kw_feature(const Ev* e, const Cond* c) {
    const MediaEnv* m = e->m;
    Str w             = c->text;
#undef IS
#define IS(lit) str_eq(w, S(lit))
    bool boolean = !c->cmp[1];
    switch (c->feat) {
    case MF_HOVER:
    case MF_ANY_HOVER:
        return boolean ? m->hover : IS("hover") ? m->hover : !m->hover;
    case MF_POINTER:
    case MF_ANY_POINTER:
        return boolean ? 1 : IS("fine") ? m->fine_pointer : IS("coarse") ? !m->fine_pointer : 0;
    case MF_SCHEME:
        return boolean ? 1 : IS("dark") ? m->dark : !m->dark;
    case MF_MOTION:
        return wish(m->reduced_motion, "reduce", w, boolean);
    case MF_CONTRAST:
        return wish(m->more_contrast, "more", w, boolean);
    case MF_TRANSPARENCY:
    case MF_DATA:
        return boolean ? 0 : IS("no-preference");
    case MF_FORCED:
        return boolean ? m->forced : IS("none") ? !m->forced : m->forced;
    case MF_INVERTED:
        return boolean ? 0 : IS("none");
    case MF_SCRIPTING:
        return boolean || IS("enabled");
    case MF_UPDATE:
        return m->print ? !boolean && IS("none") : boolean || IS("fast");
    case MF_OVF_BLOCK:
        return boolean || (m->print ? IS("paged") : IS("scroll"));
    case MF_OVF_INLINE:
        return boolean || IS("scroll");
    case MF_GAMUT:
        return boolean || IS("srgb");
    case MF_RANGE:
    case MF_VIDEO_RANGE:
        return boolean || IS("standard");
    case MF_DISPLAY:
        return boolean || IS("browser");
    case MF_SCAN:
        return boolean || IS("progressive");
    default:
        return -1;
    }
}

/**
 * Return the sides of a box that a keyword of scroll-state() is about, as bits 1 << SIDE_*.
 * @param w (Str)
 * @param wm (u8) the value of writing-mode
 * @param rtl (bool)
 * @return (u8)
 */
static u8 scroll_sides(Str w, u8 wm, bool rtl) {
    enum { T = 1 << SIDE_TOP, R = 1 << SIDE_RIGHT, B = 1 << SIDE_BOTTOM, L = 1 << SIDE_LEFT };

    static const u8 flow[][4] = {
        {T, B, L, R}, {R, L, T, B}, {L, R, T, B}, {R, L, T, B}, {L, R, B, T}};

    static const struct {
        const char* name;
        u8 sides;
    } fixed[] = {{"top", T}, {"right", R}, {"bottom", B}, {"left", L}, {"x", L | R}, {"y", T | B}};

    for (size_t i = 0; i < ARRAY_LEN(fixed); i++)
        if (str_eq(w, str_c(fixed[i].name)))
            return fixed[i].sides;
    const u8* f     = flow[MIN(wm, 4)];
    const bool line = str_starts(w, S("inline"));
    if (!str_ends(w, S("-start")) && !str_ends(w, S("-end")))
        return line ? f[2] | f[3] : f[0] | f[1];
    return f[line * 2 + (str_ends(w, S("-end")) != (line && rtl))];
}

/**
 * Evaluate a feature of scroll-state(): 1, 0, or -1 when the container does not answer it.
 * @param ci (const ContainerInfo*) may be NULL
 * @param c (const Cond*)
 * @return (int)
 */
static int scroll_feature(const ContainerInfo* ci, const Cond* c) {
    if (!ci || !ci->has_scroll)
        return -1;
    const ScrollState* s = &ci->scroll;
    const u8 has         = c->feat == MF_STUCK        ? s->stuck
                           : c->feat == MF_SNAPPED    ? s->snapped
                           : c->feat == MF_SCROLLABLE ? s->scrollable
                                                      : s->scrolled;
    if (!c->cmp[1])
        return has != 0;
    if (str_eq(c->text, S("none")))
        return !has;
    if (c->feat != MF_SNAPPED)
        return (has & scroll_sides(c->text, ci->wm, ci->rtl)) != 0;
    if (str_eq(c->text, S("both")))
        return has == 3;
    const bool x = scroll_sides(c->text, ci->wm, false) & 1 << SIDE_LEFT;
    return (has & (x ? 1 : 2)) != 0;
}

/**
 * Evaluate a size or numeric feature: 1, 0, or -1 when it cannot be known.
 * @param e (const Ev*)
 * @param c (const Cond*)
 * @return (int)
 */
static int eval_feature(const Ev* e, const Cond* c) {
    const MediaEnv* m = e->m;
    int f             = feat_index(c->feat);
    f64 a = 0, w = m ? m->width : e->c->w, h = m ? m->height : e->c->h;
    bool hw = m || e->c->has_w, hh = m || e->c->has_h;
    switch (c->feat) {
    case MF_INLINE_SIZE:
    case MF_BLOCK_SIZE: {
        bool wide = (c->feat == MF_INLINE_SIZE) == !e->c->wm;
        if (!(wide ? hw : hh))
            return -1;
        a = wide ? w : h;
        break;
    }
    case MF_DEVICE_WIDTH:
        a = m->device_w ? m->device_w : w;
        break;
    case MF_DEVICE_HEIGHT:
        a = m->device_h ? m->device_h : h;
        break;
    case MF_WIDTH:
        if (!hw)
            return -1;
        a = w;
        break;
    case MF_HEIGHT:
        if (!hh)
            return -1;
        a = h;
        break;
    case MF_DEVICE_ASPECT:
        if (m && m->device_h) {
            a = m->device_w / m->device_h;
            break;
        }
    case MF_ASPECT:
        if (!hw || !hh)
            return -1;
        a = h > 0 ? w / h : INFINITY;
        break;
    case MF_ORIENTATION:
        if (!hw || !hh)
            return -1;
        return !c->cmp[1] || (str_eq(c->text, S("portrait")) ? h >= w : w > h);
    case MF_RESOLUTION:
    case MF_DPR:
        a = m->dpr;
        break;
    case MF_COLOR:
        a = 8;
        break;
    case MF_TRANSFORM3D:
        a = 1;
        break;
    case MF_COLOR_INDEX:
    case MF_MONO:
    case MF_GRID:
        a = 0;
        break;
    default:
        return kw_feature(e, c);
    }
    if (!c->cmp[0] && !c->cmp[1])
        return a != 0;
    bool ratio = feats[f].type == FT_RATIO, ok = true;
    if (c->cmp[0])
        ok = cmp(num_of(c->v[0], e->env), c->cmp[0], a, ratio);
    if (c->cmp[1])
        ok = ok && cmp(a, c->cmp[1], num_of(c->v[1], e->env), ratio);
    return ok;
}

/**
 * Evaluate a feature of @media or @container: 1 true, 0 false, -1 unknown.
 * @param e (const Ev*)
 * @param c (const Cond*)
 * @return (int)
 */
static int any_feature(const Ev* e, const Cond* c) {
    return feats[feat_index(c->feat)].where == IN_SCROLL_STATE ? scroll_feature(e->c, c)
                                                               : eval_feature(e, c);
}

/**
 * Evaluate a condition in three-valued logic: 1, 0, or -1 for unknown.
 * @param e (const Ev*)
 * @param c (const Cond*)
 * @return (int)
 */
static int ev(const Ev* e, const Cond* c) {
    switch (c->op) {
    case CD_AND:
    case CD_OR: {
        int r = c->op == CD_AND;
        for (int i = 0; i < c->n; i++) {
            int k = ev(e, c->k[i]);
            if (c->op == CD_AND) {
                if (k == 0)
                    return 0;
                if (k < 0)
                    r = -1;
            } else {
                if (k == 1)
                    return 1;
                if (k < 0)
                    r = -1;
            }
        }
        return r;
    }
    case CD_NOT: {
        int k = ev(e, c->k[0]);
        return k < 0 ? k : !k;
    }
    case CD_BOOL:
        return c->value;
    case CD_FEATURE:
        return any_feature(e, c);
    case CD_STYLE: {
        SubstCtx* sx = e->c ? e->c->sx : NULL;
        if (!sx)
            return -1;
        if (!c->cmp[0])
            return style_query_prop(sx, c->name, c->raw[0]);
        for (int i = 0; i < 2 && c->cmp[i]; i++) {
            int r = style_query_cmp(sx, c->raw[i], c->raw[i + 1]);
            u8 op = c->cmp[i];
            if (r == -2 || !(op == OP_EQ   ? r == 0
                             : op == OP_LT ? r < 0
                             : op == OP_LE ? r <= 0
                             : op == OP_GT ? r > 0
                                           : r >= 0))
                return 0;
        }
        return 1;
    }
    case CD_MEDIA: {
        const SubstCtx* sx = e->c ? e->c->sx : NULL;
        if (!sx || !sx->se)
            return 0;
        if (sx->uses)
            *sx->uses |= SU_VIEWPORT;
        return cond_media(c->k[0], engine_env(sx->se));
    }
    case CD_QUERY: {
        int k = !c->name || c->name == ATOM("all") ||
                c->name == (e->m->print ? ATOM("print") : ATOM("screen"));
        if (k && c->k[0])
            k = ev(e, c->k[0]) == 1 ? 1 : ev(e, c->k[0]);
        if (k < 0)
            return 0;
        return c->qual == 1 ? !k : k;
    }
    case CD_LIST:
        if (!c->n)
            return 1;
        for (int i = 0; i < c->n; i++)
            if (ev(e, c->k[i]) == 1)
                return 1;
        return 0;
    default:
        return -1;
    }
}

/**
 * Report whether a media query list matches; NULL always does.
 * @param c (const Cond*)
 * @param m (const MediaEnv*)
 * @return (bool)
 */
bool cond_media(const Cond* c, const MediaEnv* m) {
    CalcEnv env = {.ud = (void*)m, .unit = media_unit};
    Ev e        = {.m = m, .env = &env};
    return !c || ev(&e, c) == 1;
}

/**
 * Report whether a supports condition holds; NULL does not.
 * @param c (const Cond*)
 * @return (bool)
 */
bool cond_supports(const Cond* c) {
    Ev e = {0};
    return c && ev(&e, c) == 1;
}

/**
 * Report whether a container meets a condition; unknown counts as no.
 * @param c (const Cond*)
 * @param ci (const ContainerInfo*)
 * @return (bool)
 */
bool cond_container(const Cond* c, const ContainerInfo* ci) {
    Ev e = {.c = ci, .env = &ci->env};
    return ev(&e, c) == 1;
}

/**
 * Report whether some part of a condition is not understood.
 * @param c (const Cond*)
 * @return (bool)
 */
bool cond_unknown(const Cond* c) {
    if (c->op == CD_UNKNOWN)
        return true;
    for (int i = 0; i < c->n; i++)
        if (c->k[i] && cond_unknown(c->k[i]))
            return true;
    return false;
}

/**
 * Return the CN_* a container must offer to answer a condition.
 * @param c (const Cond*)
 * @return (int)
 */
int cond_container_needs(const Cond* c) {
    int r = 0;
    if (c->op == CD_STYLE)
        return CN_STYLE;
    if (c->op == CD_FEATURE && feats[feat_index(c->feat)].where == IN_SCROLL_STATE)
        return CN_SCROLL;
    if (c->op == CD_FEATURE)
        return c->feat == MF_WIDTH || c->feat == MF_INLINE_SIZE   ? CN_INLINE
               : c->feat == MF_HEIGHT || c->feat == MF_BLOCK_SIZE ? CN_BLOCK
                                                                  : CN_INLINE | CN_BLOCK;
    for (int i = 0; i < c->n; i++)
        if (c->k[i])
            r |= cond_container_needs(c->k[i]);
    return r;
}

/**
 * Append a comparison operator with spaces around it.
 * @param b (Buf*)
 * @param op (u8)
 * @return (void)
 */
static void put_cmp(Buf* b, u8 op) {
    static const char* const s[] = {"", " = ", " < ", " <= ", " > ", " >= "};
    buf_puts(b, str_c(s[op]));
}

/**
 * Append the parenthesis that a condition starts with, and the name of its function if it has one.
 * @param b (Buf*)
 * @param c (const Cond*)
 * @return (void)
 */
static void open_paren(Buf* b, const Cond* c) {
    if (c->fn)
        buf_puts(b, str_c(c->fn));
    buf_putc(b, '(');
}

/**
 * Append the serialization of a condition.
 * @param b (Buf*)
 * @param c (const Cond*)
 * @return (void)
 */
void cond_put(Buf* b, const Cond* c) {
    switch (c->op) {
    case CD_LIST:
        for (int i = 0; i < c->n; i++) {
            if (i)
                buf_puts(b, S(", "));
            cond_put(b, c->k[i]);
        }
        break;
    case CD_QUERY:
        if (c->qual)
            buf_puts(b, c->qual == 1 ? S("not ") : S("only "));
        if (c->name && !(c->k[0] && !c->qual && c->name == ATOM("all"))) {
            css_put_ident(b, atom_str(c->name));
            if (c->k[0])
                buf_puts(b, S(" and "));
        }
        if (c->k[0])
            cond_put(b, c->k[0]);
        break;
    case CD_AND:
    case CD_OR:
        if (c->paren)
            open_paren(b, c);
        for (int i = 0; i < c->n; i++) {
            if (i)
                buf_puts(b, c->op == CD_AND ? S(" and ") : S(" or "));
            cond_put(b, c->k[i]);
        }
        if (c->paren)
            buf_putc(b, ')');
        break;
    case CD_NOT:
        buf_puts(b, S("not "));
        cond_put(b, c->k[0]);
        break;
    case CD_STYLE:
        if (c->name) {
            css_put_ident(b, atom_str(c->name));
            if (c->raw[0]) {
                buf_puts(b, S(": "));
                buf_puts(b, c->raw[0]->text);
            }
            break;
        }
        for (int i = 0; i < 3 && c->raw[i]; i++) {
            if (i)
                put_cmp(b, c->cmp[i - 1]);
            buf_puts(b, c->raw[i]->text);
        }
        break;
    case CD_FEATURE: {
        Str name = str_c(feats[feat_index(c->feat)].name);
        open_paren(b, c);
        if (c->cmp[0]) {
            val_put(b, c->v[0]);
            put_cmp(b, c->cmp[0]);
        }
        if (c->prefixed) {
            Str p = c->cmp[1] == OP_GE ? S("min-") : S("max-");
            if (str_starts(name, S("-webkit-"))) {
                buf_puts(b, S("-webkit-"));
                name = str_sub(name, 8, name.n);
            }
            buf_puts(b, p);
        }
        buf_puts(b, name);
        if (c->text.n) {
            buf_puts(b, S(": "));
            buf_puts(b, c->text);
        } else if (c->cmp[1]) {
            if (c->prefixed || (c->cmp[1] == OP_EQ && !c->cmp[0] && !c->value))
                buf_puts(b, S(": "));
            else
                put_cmp(b, c->cmp[1]);
            const Val* v = c->v[1];
            val_put(b, v);
            if (v->t == VT_SEQ && !v->v[1])
                buf_puts(b, S(" / 1"));
        }
        buf_putc(b, ')');
        break;
    }
    default:
        buf_puts(b, c->text);
    }
}

/**
 * Parse a length and evaluate it to px, at least 0; false when there is none.
 * @param p (PS*)
 * @param env (const CalcEnv*)
 * @param out (f32*)
 * @return (bool)
 */
static bool size_of(PS* p, const CalcEnv* env, f32* out) {
    static const G* g;
    const Val* v = NULL;
    if (!g)
        g = grammar_compile(S("<length+>"));
    if (!grammar_match(g, p, &v) || !v)
        return false;
    f64 x = num_of(v, env);
    *out  = (f32)MAX(x, 0);
    return true;
}

/**
 * Pick the size of a `sizes` attribute that applies; false when none does.
 * @param s (Str)
 * @param env (const MediaEnv*)
 * @param auto_ok (bool)
 * @param out (SourceSize*)
 * @return (bool)
 */
bool css_source_size(Str s, const MediaEnv* env, bool auto_ok, SourceSize* out) {
    css_init();
    Arena a    = {0};
    Toks t     = {0};
    bool found = false;
    s          = arena_str(&a, s);
    toks_collect(s, &a, false, &t);
    CalcEnv ce = {.ud = (void*)env, .unit = media_unit};
    for (size_t i = 0; !found && i < t.n;) {
        size_t j = i, last[3] = {i, i, i};
        int n = 0;
        while (j < t.n && t.p[j].type != TK_COMMA) {
            last[2] = last[1];
            last[1] = last[0];
            last[0] = j;
            n++;
            j = t.p[j].type == TK_FUNC || t.p[j].type == TK_LPAREN || t.p[j].type == TK_LBRACK ||
                        t.p[j].type == TK_LBRACE
                    ? MIN((size_t)t.p[j].match + 1, t.n)
                    : j + 1;
        }
        PS p         = {.t = t.p, .n = (int)j, .a = &a, .src = s.p, .flags = PF_NO_TREE};
        const Tok* f = n > 2 ? &t.p[last[2]] : NULL;
        size_t from = i, to = last[0];
        i = j + 1;
        if (!n)
            continue;
        if (n == 1 && t.p[to].type == TK_IDENT && t.p[to].kw == KW_auto) {
            if (auto_ok) {
                *out  = (SourceSize){.fit = 3};
                found = true;
            }
            continue;
        }
        *out = (SourceSize){0};
        if (f && f->type == TK_IDENT && (f->kw == KW_contain || f->kw == KW_cover)) {
            to       = last[2];
            p.i      = (int)to + 1;
            out->fit = f->kw == KW_cover ? 2 : 1;
            if (!size_of(&p, &ce, &out->w) || !size_of(&p, &ce, &out->h) || p.i != p.n)
                continue;
        } else {
            p.i = (int)to;
            if (!size_of(&p, &ce, &out->w) || p.i != p.n)
                continue;
        }
        if (to > from) {
            p.i           = (int)from;
            p.n           = (int)to;
            const Cond* c = parse_cond(&p, M_MEDIA, true);
            if (!c || p.i != p.n || !cond_media(c, env))
                continue;
        }
        found = true;
    }
    vec_free(&t);
    arena_free(&a);
    return found;
}

/**
 * Report whether a media query list matches, as matchMedia() does.
 * @param q (Str)
 * @param env (const MediaEnv*)
 * @return (bool)
 */
bool media_matches(Str q, const MediaEnv* env) {
    Arena a = {0};
    bool r  = cond_media(cond_parse_media(q, &a), env);
    arena_free(&a);
    return r;
}

/**
 * Append the canonical form of a media query list.
 * @param q (Str)
 * @param out (Buf*)
 * @return (void)
 */
void media_serialize(Str q, Buf* out) {
    Arena a = {0};
    cond_put(out, cond_parse_media(q, &a));
    arena_free(&a);
}

/**
 * Evaluate a supports condition, with or without its outer parentheses.
 * @param s (Str)
 * @return (bool)
 */
bool css_supports_condition(Str s) {
    Arena a = {0};
    Cond* c = cond_parse_supports(s, &a);
    if (!c) {
        Buf b = {0};
        buf_putc(&b, '(');
        buf_puts(&b, s);
        buf_putc(&b, ')');
        c = cond_parse_supports(buf_str(&b), &a);
        buf_free(&b);
    }
    bool r = c && cond_supports(c);
    arena_free(&a);
    return r;
}
