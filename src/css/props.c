#include "css_int.h"
#include <math.h>
#include <stddef.h>

#define FLD(f) {offsetof(ComputedStyle, f), sizeof(((ComputedStyle*)0)->f)}
#define F0 {{0, 0}}
#define F1(a) {FLD(a)}
#define F2(a, b) {FLD(a), FLD(b)}
#define F3(a, b, c) {FLD(a), FLD(b), FLD(c)}
#define F4(a, b, c, d) {FLD(a), FLD(b), FLD(c), FLD(d)}

enum {
    I  = PI_INHERITED,
    N  = 0,
    Pp = PI_POINTER,
    Q  = PI_QUIRK_LEN,
    A  = DAMAGE_PAINT,
    L  = DAMAGE_LAYOUT,
    T  = DAMAGE_TREE
};

#define P Pp
#define X(id, nm, fl, dmg, kd, flds, gr, ini)                                                      \
    [PROP_##id] = {.name    = nm,                                                                  \
                   .grammar = gr,                                                                  \
                   .initial = ini,                                                                 \
                   .kind    = PK_##kd,                                                             \
                   .flags   = fl,                                                                  \
                   .damage  = dmg,                                                                 \
                   .f       = flds},
#define Y(id, nm, grp, idx) [PROP_##id] = {.name = nm, .flags = PI_LOGICAL, .kind = PK_CUSTOM},
const PropDef css_props[PROP_LONGHANDS] = {CSS_LONGHANDS(X) CSS_LOGICALS(Y)};
#undef X
#undef Y
#undef P

static const struct {
    u16 group;
    u8 idx;
} logicals[] = {

#define Y(id, nm, grp, idx) {PROP_##grp, idx},
    CSS_LOGICALS(Y)
#undef Y
};

typedef enum { SH_BOX4, SH_PAIR, SH_ANY, SH_SPEC } ShKind;

typedef struct ShDef {
    const char* name;
    u8 kind;
    const u16* longs;
    int n;
} ShDef;

#define X(id, nm, kd, ...) static const u16 longs_##id[] = {__VA_ARGS__};
CSS_SHORTHANDS(X)
#undef X
static const ShDef shorts[] = {
#define X(id, nm, kd, ...) {nm, SH_##kd, longs_##id, (int)ARRAY_LEN(longs_##id)},
    CSS_SHORTHANDS(X)
#undef X
};

static const struct {
    const char* name;
    u16 prop;
} aliases[] = {

#define X(nm, id) {nm, PROP_##id},
    CSS_ALIASES(X)
#undef X
};
static const G* grammars[PROP_LONGHANDS];
const Val* css_initial_val[PROP_LONGHANDS];
static Arena props_arena;

static struct {
    u16 slot[2048];
} names;

/**
 * Return a name by table position: longhands, then shorthands, then aliases.
 * @param i (int)
 * @return (Str)
 */
static Str name_at(int i) {
    return str_c(i < PROP_LONGHANDS ? css_props[i].name
                 : i < PROP_COUNT   ? shorts[i - PROP_LONGHANDS].name
                                    : aliases[i - PROP_COUNT].name);
}

/**
 * Hash a property name ignoring case to a slot of the name table.
 * @param s (Str)
 * @return (u32)
 */
static u32 name_hash(Str s) {
    u32 h = 5381;
    for (size_t i = 0; i < s.n; i++)
        h = h * 33 ^ (u32)ch_lower((u8)s.p[i]);
    return (h ^ h >> 11) & 2047;
}

/**
 * Return the id of a property name or alias, ignoring case, or -1.
 * @param s (Str)
 * @return (int)
 */
int css_prop_id(Str s) {
    css_init();
    if (!s.n || s.n > 48)
        return -1;
    for (u32 h = name_hash(s); names.slot[h]; h = (h + 1) & 2047) {
        int i = names.slot[h] - 1;
        if (str_ieq(name_at(i), s))
            return i < PROP_COUNT ? i : aliases[i - PROP_COUNT].prop;
    }
    return -1;
}

/**
 * Return the canonical name of a property, or an empty string for an invalid id.
 * @param id (int)
 * @return (Str)
 */
Str css_prop_name(int id) { return id >= 0 && id < PROP_COUNT ? name_at(id) : (Str){"", 0}; }

/**
 * Return the number of properties, shorthands included.
 * @return (int)
 */
int css_prop_count(void) { return PROP_COUNT; }

/**
 * Return the number of longhands; ids from there on are shorthands.
 * @return (int)
 */
int css_prop_longhands(void) { return PROP_LONGHANDS; }

/**
 * Return the i-th alias name; a NULL string past the end.
 * @param i (int)
 * @return (Str)
 */
Str css_prop_alias(int i) {
    return i >= 0 && (size_t)i < ARRAY_LEN(aliases) ? str_c(aliases[i].name) : (Str){NULL, 0};
}

/**
 * Return the compiled grammar of a physical longhand.
 * @param p (int)
 * @return (const G*)
 */
const G* prop_grammar(int p) { return grammars[p]; }

/**
 * Return the number of longhands of a shorthand, their ids in `*out`.
 * @param sh (int)
 * @param out (const u16**)
 * @return (int)
 */
int shorthand_longhands(int sh, const u16** out) {
    if (sh == PROP_all) {
        static u16 all[PROP_FIRST_LOGICAL];
        static int n;
        if (!n)
            for (u16 i = 0; i < PROP_FIRST_LOGICAL; i++)
                if (i != PROP_direction && i != PROP_unicode_bidi)
                    all[n++] = i;
        *out = all;
        return n;
    }
    *out = shorts[sh - PROP_LONGHANDS].longs;
    return shorts[sh - PROP_LONGHANDS].n;
}

/**
 * Map a flow-relative longhand to the physical one; other ids stay as they are.
 * @param prop (int)
 * @param wm (u8)
 * @param dir (u8)
 * @return (int)
 */
int logical_to_physical(int prop, u8 wm, u8 dir) {
    if (prop < PROP_FIRST_LOGICAL || prop >= PROP_LONGHANDS)
        return prop;
    int g = logicals[prop - PROP_FIRST_LOGICAL].group, i = logicals[prop - PROP_FIRST_LOGICAL].idx;

    enum { TT, RR, BB, LL };

    static const u8 side[4][2][4] = {{{TT, RR, BB, LL}, {TT, LL, BB, RR}},
                                     {{RR, BB, LL, TT}, {RR, TT, LL, BB}},
                                     {{LL, BB, RR, TT}, {LL, TT, RR, BB}},
                                     {{LL, TT, RR, BB}, {LL, BB, RR, TT}}};
    wm                            = wm > 2 ? wm == 3 ? 1 : 3 : wm;
    switch (g) {
    case PROP_contain_intrinsic_width:
    case PROP_width:
    case PROP_min_width:
    case PROP_max_width:
        return g + (wm ? 1 - i : i);
    case PROP_overflow_x:
    case PROP_overscroll_behavior_x:
        return g + (wm ? 1 - i : i);
    case PROP_border_top_left_radius:
    case PROP_corner_top_left_shape: {
        u8 b = side[wm][dir & 1][i < 2 ? 0 : 2], n = side[wm][dir & 1][i == 0 || i == 3 ? 3 : 1];
        bool top = b == TT || n == TT, left = b == LL || n == LL;
        return g + (top ? (left ? 0 : 1) : (left ? 3 : 2));
    }
    default:
        return g + side[wm][dir & 1][i];
    }
}

static const struct {
    u16 from, to;
} kw_alias[] = {{KW__webkit_fill_available, KW_stretch},
                {KW__webkit_max_content, KW_max_content},
                {KW__webkit_min_content, KW_min_content},
                {KW__webkit_fit_content, KW_fit_content},
                {KW__webkit_sticky, KW_sticky},
                {KW__webkit_flex, KW_flex},
                {KW__webkit_inline_flex, KW_inline_flex},
                {KW__webkit_grab, KW_grab},
                {KW__webkit_grabbing, KW_grabbing},
                {KW__webkit_zoom_in, KW_zoom_in},
                {KW__webkit_zoom_out, KW_zoom_out},
                {KW__webkit_optimize_contrast, KW_crisp_edges},
                {KW__webkit_isolate, KW_isolate},
                {KW__webkit_plaintext, KW_plaintext},
                {KW__webkit_text, KW_text},
                {KW__webkit_match_parent, KW_match_parent}};

/**
 * Match a longhand's grammar at p, taking a flow-relative one's from its physical twin.
 * @param prop (int)
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
static bool prop_match(int prop, PS* p, const Val** out) {
    int g = prop < PROP_FIRST_LOGICAL ? prop : logicals[prop - PROP_FIRST_LOGICAL].group;
    return grammar_match(grammars[g], p, out);
}

/**
 * Shorten a pair of equal values to one.
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* pair_reduce(PS* p, const Val* v) {
    return v && v->t == VT_LIST && v->n == 2 && val_eq(v->v[0], v->v[1])
               ? val_new_list(p->a, VT_LIST, 0, v->v, 1)
               : v;
}

/**
 * Shorten a four-sided value by dropping sides that equal their opposite.
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* box_reduce(PS* p, const Val* v) {
    if (!v || v->t != VT_LIST)
        return v;
    u32 n = v->n;
    if (n == 4 && val_eq(v->v[3], v->v[1]))
        n = 3;
    if (n == 3 && val_eq(v->v[2], v->v[0]))
        n = 2;
    if (n == 2 && val_eq(v->v[1], v->v[0]))
        n = 1;
    return n == v->n ? v : val_new_list(p->a, VT_LIST, 0, v->v, (int)n);
}

static bool areas_ok(const Val* v);
static bool template_ok(const Val* v);

/**
 * SVG path data in canonical spelling: "M 20 20 h 60". False when it does not follow the grammar.
 * @param s (Str)
 * @param b (Buf*)
 * @return (bool)
 */
static bool path_normal(Str s, Buf* b) {
    static const char cmds[] = "mzlhvcsqta";
    static const u8 args[]   = {2, 0, 2, 1, 1, 6, 4, 4, 2, 7};
    char *z = str_dupz(s), *p = z;
    bool ok = true, comma = false;
    int cmd = -1, k = 0;
    while (ok) {
        while (ch_ws((u8)*p) || (*p == ',' && k + (cmd >= 0) > 0 && !comma)) {
            comma |= *p == ',';
            p++;
        }
        const char* c = *p ? strchr(cmds, ch_lower((u8)*p)) : NULL;
        if (!*p) {
            ok = !comma && (cmd < 0 || k == 0);
            break;
        }
        if (c) {
            if (k || comma || (cmd < 0 && *c != 'm')) {
                ok = false;
                break;
            }
            cmd = (int)(c - cmds);
            if (b->n)
                buf_putc(b, ' ');
            buf_putc(b, *c == 'z' ? 'Z' : *p);
            p++;
            while (ch_ws((u8)*p))
                p++;
            if (args[cmd] && (!*p || ch_alpha((u8)*p) || *p == ','))
                ok = false;
            continue;
        }
        if (cmd < 0 || !args[cmd]) {
            ok = false;
            break;
        }
        char* e = p;
        f64 v;
        if (cmd == 9 && (k == 3 || k == 4)) {
            ok = *p == '0' || *p == '1';
            v  = *p - '0';
            e  = p + 1;
        } else {
            const char* q = p + (*p == '-' || *p == '+');
            ok            = ch_digit((u8)*q) || (*q == '.' && ch_digit((u8)q[1]));
            if (ok && q[0] == '0' && (q[1] | 32) == 'x') {
                v = 0;
                e = (char*)(uintptr_t)q + 1;
            } else
                v = ok ? strtod(p, &e) : 0;
        }
        if (!ok)
            break;
        buf_putc(b, ' ');
        css_put_num(b, v);
        p     = e;
        comma = false;
        k     = (k + 1) % args[cmd];
    }
    free(z);
    return ok && b->n;
}

/**
 * radial-gradient(): a circle has one length, an ellipse two; the defaults (ellipse,
 * farthest-corner) are left out.
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* radial_canon(PS* p, const Val* v) {
    if (!v || v->t == VT_KW || v->t == VT_URL)
        return v;
    if (v->t == VT_COMMA) {
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++)
            if (!(k[i] = radial_canon(p, v->v[i])))
                return NULL;
        return val_new_list(p->a, VT_COMMA, 0, k, (int)v->n);
    }
    if (v->t == VT_FN && v->kw == KW_light_dark) {
        const Val* k[3] = {radial_canon(p, v->v[0]), v->v[1], radial_canon(p, v->v[2])};
        return k[0] && k[2] ? val_new_list(p->a, VT_FN, v->kw, k, 3) : NULL;
    }
    if (v->t != VT_FN || !(v->kw == KW_radial_gradient || v->kw == KW_repeating_radial_gradient))
        return v;
    const Val *pre = v->v[0] ? v->v[0]->v[0] : NULL, *g = pre ? pre->v[0] : NULL,
              *ss = g ? g->v[0] : NULL;
    if (!ss)
        return v;
    const Val *sh = ss->v[0], *sz = ss->v[1];
    bool two = sz && sz->t == VT_LIST, one = sz && !two && sz->t != VT_KW;
    if (val_kw(sh, KW_circle) ? two : val_kw(sh, KW_ellipse) && one)
        return NULL;
    if (one && sz->t == VT_PCT)
        return NULL;
    if (val_kw(sh, KW_ellipse) || one)
        sh = NULL;
    if (val_kw(sz, KW_farthest_corner))
        sz = NULL;
    const Val *a[2] = {sh, sz},
              *b[2] = {sh || sz ? val_new_list(p->a, VT_SEQ, 0, a, 2) : NULL, g->v[1]};
    const Val* c[2] = {b[0] || b[1] ? val_new_list(p->a, VT_SEQ, 0, b, 2) : NULL, pre->v[1]};
    const Val *d[2] = {val_new_list(p->a, VT_SEQ, 0, c, 2), v->v[0]->v[1]},
              *e[2] = {c[0] || c[1] ? val_new_list(p->a, VT_SEQ, 0, d, 2) : NULL, v->v[1]};
    return val_new_list(p->a, VT_FN, v->kw, e, 2);
}

/**
 * Reduce display to its shortest keywords (css-display-3, 2); NULL for a bad mix with list-item.
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* canon_display(PS* p, const Val* v) {
    if (v->t != VT_SEQ)
        return v;
    const Val *o = v->v[0], *in = v->v[1], *li = v->v[2];
    bool inl = val_kw(o, KW_inline);
    if (li) {
        if (in && !val_kw(in, KW_flow) && !val_kw(in, KW_flow_root))
            return NULL;
        const Val* k[3] = {inl ? o : NULL, val_kw(in, KW_flow_root) ? in : NULL, li};
        return !k[0] && !k[1] ? li : val_new_list(p->a, VT_SEQ, 0, k, 3);
    }
    if (!in)
        return o;
    switch (in->kw) {
    case KW_flow:
        return o ? o : val_new_kw(p->a, KW_block);
    case KW_flow_root:
        return inl ? val_new_kw(p->a, KW_inline_block) : in;
    case KW_flex:
        return inl ? val_new_kw(p->a, KW_inline_flex) : in;
    case KW_grid:
        return inl ? val_new_kw(p->a, KW_inline_grid) : in;
    case KW_grid_lanes:
        return inl ? val_new_kw(p->a, KW_inline_grid_lanes) : in;
    case KW_table:
        return inl ? val_new_kw(p->a, KW_inline_table) : in;
    default:
        return val_kw(o, KW_block) ? val_new_list(p->a, VT_SEQ, 0, v->v, 2) : in;
    }
}

/**
 * Normalise the strings of grid-template-areas; NULL when the areas are not rectangles.
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* canon_areas(PS* p, const Val* v) {
    if (v->t != VT_LIST)
        return v;
    if (!areas_ok(v))
        return NULL;
    const Val** k = arena_array(p->a, const Val*, v->n);
    for (u32 i = 0; i < v->n; i++) {
        Buf b = {0};
        Str s = val_str(v->v[i]);
        for (size_t j = 0; j < s.n;) {
            if (ch_ws((u8)s.p[j])) {
                j++;
                continue;
            }
            if (b.n)
                buf_putc(&b, ' ');
            if (s.p[j] == '.') {
                buf_putc(&b, '.');
                while (j < s.n && s.p[j] == '.')
                    j++;
            } else
                while (j < s.n && !ch_ws((u8)s.p[j]) && s.p[j] != '.')
                    buf_putc(&b, s.p[j++]);
        }
        Val* x = arena_new(p->a, Val);
        Str t  = arena_str(p->a, buf_str(&b));
        *x     = (Val){.t = VT_STR, .s = t.p, .n = (u32)t.n};
        buf_free(&b);
        k[i] = x;
    }
    return val_new_list(p->a, VT_LIST, 0, k, (int)v->n);
}

/**
 * Per-property checks and canonical forms the grammar cannot express. NULL = invalid.
 * @param prop (int)
 * @param p (PS*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* canon(int prop, PS* p, const Val* v) {
    switch (prop) {
    case PROP_background_image:
    case PROP_mask_image:
    case PROP_border_image_source:
    case PROP_list_style_image:
        return radial_canon(p, v);
    case PROP_text_box_edge: {
        if (v->t != VT_SEQ && v->t != VT_LIST)
            return v;
        const Val *a = v->v[0], *b = v->n > 1 ? v->v[1] : NULL;
        if (!b || val_eq(a, b) || (val_kw(b, KW_text) && (val_kw(a, KW_cap) || val_kw(a, KW_ex))))
            return a;
        return val_kw(a, KW_text) && val_kw(b, KW_alphabetic) ? b : v;
    }
    case PROP_cursor: {
        const Val* l = v->v[0];
        for (u32 i = 0; l && i < l->n; i++) {
            const Val* m = l->v[i]->v[0];
            if (m->t == VT_FN && m->kw != KW_image_set && m->kw != KW__webkit_image_set)
                return NULL;
            if (m->t == VT_FN)
                for (u32 k = 0; k < m->v[0]->n; k++)
                    if (m->v[0]->v[k]->v[0]->t != VT_URL)
                        return NULL;
        }
        return v;
    }
    case PROP_display:
        return canon_display(p, v);
    case PROP_background_repeat:
    case PROP_mask_repeat: {
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            const Val* x = pair_reduce(p, v->v[i]);
            if (x->t == VT_LIST && x->n == 2) {
                if (val_kw(x->v[0], KW_repeat) && val_kw(x->v[1], KW_no_repeat))
                    x = val_new_kw(p->a, KW_repeat_x);
                else if (val_kw(x->v[0], KW_no_repeat) && val_kw(x->v[1], KW_repeat))
                    x = val_new_kw(p->a, KW_repeat_y);
            }
            k[i] = x;
        }
        return val_new_list(p->a, VT_COMMA, 0, k, (int)v->n);
    }
    case PROP_border_top_left_radius:
    case PROP_border_top_right_radius:
    case PROP_border_bottom_right_radius:
    case PROP_border_bottom_left_radius:
    case PROP_border_start_start_radius:
    case PROP_border_start_end_radius:
    case PROP_border_end_start_radius:
    case PROP_border_end_end_radius:
    case PROP_border_spacing:
    case PROP_scroll_snap_align:
    case PROP_border_image_repeat:
        return pair_reduce(p, v);
    case PROP_background_size:
    case PROP_mask_size: {
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            k[i] = v->v[i];
            if (k[i]->t != VT_LIST)
                continue;
            bool a0           = val_kw(k[i]->v[0], KW_auto);
            const Val* two[2] = {k[i]->v[0], val_new_kw(p->a, KW_auto)};
            if (k[i]->n == 2 && a0 && val_kw(k[i]->v[1], KW_auto))
                k[i] = val_new_list(p->a, VT_LIST, 0, two, 1);
            else if (k[i]->n == 1 && !a0)
                k[i] = val_new_list(p->a, VT_LIST, 0, two, 2);
        }
        return val_new_list(p->a, VT_COMMA, 0, k, (int)v->n);
    }
    case PROP_border_image_width:
    case PROP_border_image_outset:
        return box_reduce(p, v);
    case PROP_border_image_slice: {
        const Val* k[2] = {box_reduce(p, v->v[0]), v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_align_items:
    case PROP_align_self:
    case PROP_align_content:
    case PROP_justify_items:
    case PROP_justify_self:
        if (v->t == VT_SEQ && v->n == 2 && val_kw(v->v[1], KW_baseline) &&
            val_kw(v->v[0], KW_first))
            return v->v[1];
        if (prop == PROP_justify_items && v->t == VT_SEQ && val_kw(v->v[0], KW_legacy) && !v->v[1])
            return v->v[0];
        return v;
    case PROP_aspect_ratio: {
        const Val* r = v->v[1];
        if (!r || r->v[1])
            return v;
        Val *one = val_new_num(p->a, 1), *sl = arena_new(p->a, Val);
        sl->t            = VT_DELIM;
        sl->kw           = '/';
        const Val *s2[2] = {sl, one}, *ss[2] = {r->v[0], val_new_list(p->a, VT_SEQ, 0, s2, 2)},
                  *k[2] = {v->v[0], val_new_list(p->a, VT_SEQ, 0, ss, 2)};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_flex_wrap:
        return v->t == VT_SEQ && v->v[1] && val_kw(v->v[0], KW_wrap) ? v->v[1] : v;
    case PROP_grid_auto_flow: {
        const Val* k[2] = {v->v[1] && val_kw(v->v[0], KW_row) ? NULL : v->v[0], v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_grid_template_areas:
        return canon_areas(p, v);
    case PROP_grid_template_rows:
    case PROP_grid_template_columns:
        return template_ok(v) ? v : NULL;
    case PROP_grid_row_start:
    case PROP_grid_row_end:
    case PROP_grid_column_start:
    case PROP_grid_column_end: {
        if (v->t != VT_SEQ)
            return v;
        if (val_kw(v->v[0], KW_span)) {
            const Val* b = v->v[1];
            if (b->v[1] && b->v[0] && b->v[0]->t == VT_NUM && b->v[0]->num == 1) {
                const Val* k[2] = {v->v[0], b->v[1]};
                return val_new_list(p->a, VT_SEQ, 0, k, 2);
            }
            return v;
        }
        return v->v[0]->t == VT_NUM && v->v[0]->num == 0 ? NULL : v;
    }
    case PROP_font_style: {
        if (v->t != VT_SEQ)
            return v;
        const Val* a = v->v[1];
        if (!a)
            return v->v[0];
        if (a->t == VT_DIM) {
            f64 d = a->num * css_units[a->unit].factor;
            if (d < -90 || d > 90)
                return NULL;
            if (d == 0)
                return val_new_kw(p->a, KW_normal);
        }
        return v;
    }
    case PROP_font_feature_settings:
    case PROP_font_variation_settings:
        if (v->t != VT_COMMA)
            return v;
        const Val** fk = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            const Val *t = v->v[i]->v[0], *n = v->v[i]->v[1];
            if (t->n != 4)
                return NULL;
            for (int j = 0; j < 4; j++)
                if ((u8)t->s[j] < 0x20 || (u8)t->s[j] > 0x7E)
                    return NULL;
            fk[i] = v->v[i];
            if (prop == PROP_font_feature_settings &&
                (val_kw(n, KW_on) || (n && n->t == VT_NUM && n->num == 1)))
                fk[i] = val_new_list(p->a, VT_SEQ, 0, v->v[i]->v, 1);
            else if (val_kw(n, KW_off)) {
                const Val* k[2] = {t, val_new_num(p->a, 0)};
                fk[i]           = val_new_list(p->a, VT_SEQ, 0, k, 2);
            }
        }
        return val_new_list(p->a, VT_COMMA, 0, fk, (int)v->n);
    case PROP_will_change:
        if (v->t == VT_COMMA)
            for (u32 i = 0; i < v->n; i++) {
                u16 k = kw_id(val_str(v->v[i]));
                if (k == KW_auto || k == KW_none || k == KW_all || k == KW_will_change)
                    return NULL;
            }
        return v;
    case PROP_box_shadow:
    case PROP_text_shadow:
        return v;
    case PROP_scale: {
        if (v->t != VT_LIST)
            return v;
        u32 n = v->n;
        if (n == 3 && v->v[2]->t == VT_NUM && v->v[2]->num == 1)
            n = 2;
        if (n == 2 && val_eq(v->v[0], v->v[1]))
            n = 1;
        return n == v->n ? v : val_new_list(p->a, VT_LIST, 0, v->v, (int)n);
    }
    case PROP_translate: {
        if (v->t != VT_SEQ || !v->v[1])
            return v;
        const Val *y = v->v[1]->v[0], *z = v->v[1]->v[1];
        bool z0 = !z || (z->t == VT_DIM && z->num == 0), y0 = y->t == VT_DIM && y->num == 0;
        const Val *yz[2] = {y, NULL}, *k[2] = {v->v[0], z0 && y0 ? NULL
                                                        : z0 ? val_new_list(p->a, VT_SEQ, 0, yz, 2)
                                                             : v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_scroll_snap_type:
        if (v->t == VT_SEQ && val_kw(v->v[1], KW_proximity))
            return v->v[0];
        return v;
    case PROP_contain:
        return v;
    case PROP_color_scheme:
        if (v->t != VT_SEQ)
            return v;
        else {
            const Val *l = v->v[0], **k = arena_array(p->a, const Val*, l->n), *only = v->v[1];
            int n = 0;
            for (u32 i = 0; i < l->n; i++) {
                const Val* x = l->v[i];
                u16 id       = x->t == VT_IDENT ? kw_id(val_str(x)) : 0;
                if (id == KW_normal)
                    return NULL;
                if (id != KW_only) {
                    k[n++] = x;
                    continue;
                }
                if (only || (i && i + 1 < l->n))
                    return NULL;
                only = val_new_kw(p->a, KW_only);
            }
            const Val* two[2] = {val_new_list(p->a, VT_LIST, 0, k, n), only};
            return n ? val_new_list(p->a, VT_SEQ, 0, two, 2) : NULL;
        }
    case PROP_filter:
    case PROP_backdrop_filter: {
        if (v->t != VT_LIST)
            return v;
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            const Val *f = k[i] = v->v[i], *x = f->n ? f->v[0] : NULL;
            if (!x || !(f->kw == KW_grayscale || f->kw == KW_invert || f->kw == KW_opacity ||
                        f->kw == KW_sepia))
                continue;
            const Val* one = x->t == VT_PCT && x->num > 100 ? val_new_dim(p->a, 100, U_PCT)
                             : x->t == VT_NUM && x->num > 1 ? val_new_num(p->a, 1)
                                                            : NULL;
            if (one)
                k[i] = val_new_list(p->a, VT_FN, f->kw, &one, 1);
        }
        return val_new_list(p->a, VT_LIST, 0, k, (int)v->n);
    }
    case PROP_animation_name: {
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            k[i] = v->v[i];
            if (k[i]->t != VT_STR)
                continue;
            if (!k[i]->n)
                return NULL;
            u16 id = kw_id(val_str(k[i]));
            if (id == KW_none || css_is_wide(id) || id == KW_default)
                continue;
            Val* x = arena_new(p->a, Val);
            *x     = *k[i];
            x->t   = VT_IDENT;
            k[i]   = x;
        }
        return val_new_list(p->a, VT_COMMA, 0, k, (int)v->n);
    }
    case PROP_transition_property:
        if (v->t == VT_COMMA && v->n > 1)
            for (u32 i = 0; i < v->n; i++)
                if (v->v[i]->t == VT_IDENT && kw_id(val_str(v->v[i])) == KW_none)
                    return NULL;
        return v;
    case PROP_counter_reset:
    case PROP_counter_increment:
    case PROP_counter_set: {
        if (v->t != VT_LIST)
            return v;
        const Val** k = arena_array(p->a, const Val*, v->n);
        for (u32 i = 0; i < v->n; i++) {
            const Val* two[2] = {v->v[i]->v[0],
                                 v->v[i]->v[1] ? v->v[i]->v[1]
                                 : v->v[i]->v[0]->t == VT_FN
                                     ? NULL
                                     : val_new_num(p->a, prop == PROP_counter_increment)};
            k[i]              = val_new_list(p->a, VT_SEQ, 0, two, 2);
        }
        return val_new_list(p->a, VT_LIST, 0, k, (int)v->n);
    }
    case PROP_rotate: {
        if (v->t != VT_SEQ || !v->v[0])
            return v;
        const Val *ax = v->v[0], *an = v->v[1];
        if (val_kw(ax, KW_z)) {
            const Val* k[2] = {NULL, an};
            return val_new_list(p->a, VT_SEQ, 0, k, 2);
        }
        if (ax->t != VT_LIST)
            return v;
        f64 e[3];
        for (int i = 0; i < 3; i++) {
            if (ax->v[i]->t != VT_NUM)
                return v;
            e[i] = ax->v[i]->num;
        }
        int nz = (e[0] != 0) + (e[1] != 0) + (e[2] != 0), at = e[0] != 0 ? 0 : e[1] != 0 ? 1 : 2;
        if (nz != 1 || (e[at] < 0 && an->t != VT_DIM))
            return v;
        if (e[at] < 0)
            an = val_new_dim(p->a, -an->num, an->unit);
        const Val* k[2] = {at == 2 ? NULL : val_new_kw(p->a, at ? KW_y : KW_x), an};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_svg_d:
        if (v->t == VT_FN && !str_trim(val_str(v->v[0])).n)
            return val_new_kw(p->a, KW_none);
        return v;
    case PROP_text_emphasis_position: {
        if (v->t != VT_SEQ)
            return v;
        const Val* k[2] = {v->v[0], val_kw(v->v[1], KW_right) ? NULL : v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_text_emphasis_style: {
        if (v->t != VT_SEQ || !v->v[1])
            return v;
        const Val* k[2] = {val_kw(v->v[0], KW_filled) ? NULL : v->v[0], v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_offset_rotate: {
        if (v->t != VT_SEQ || !v->v[0] || !v->v[1] || v->v[1]->t != VT_DIM || v->v[1]->num != 0 ||
            val_kw(v->v[0], KW_reverse))
            return v;
        const Val* k[2] = {v->v[0], NULL};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_shape_outside:
    case PROP_clip_path:
    case PROP_offset_path: {
        if (v->t != VT_SEQ || !v->v[0])
            return v;
        const Val* sh = v->v[0];
        if (sh->kw == KW_path) {
            if (prop == PROP_offset_path && sh->v[0])
                return NULL;
            Buf b   = {0};
            bool ok = path_normal(val_str(sh->v[1]), &b);
            Val* d  = arena_new(p->a, Val);
            if (ok) {
                Str t = arena_str(p->a, buf_str(&b));
                *d    = (Val){.t = VT_STR, .s = t.p, .n = (u32)t.n};
            }
            buf_free(&b);
            if (!ok)
                return NULL;
            const Val* k[2] = {sh->v[0], d};
            sh              = val_new_list(p->a, VT_FN, KW_path, k, 2);
        }
        if ((sh->kw == KW_path || sh->kw == KW_polygon) && sh->v[0] &&
            val_kw(sh->v[0]->v[0], KW_nonzero)) {
            const Val* k[2] = {NULL, sh->v[1]};
            sh              = val_new_list(p->a, VT_FN, sh->kw, k, 2);
        }
        if ((sh->kw == KW_circle || sh->kw == KW_ellipse) && sh->n && sh->v[0]) {
            const Val *r = sh->v[0], *k[2] = {NULL, sh->n > 1 ? sh->v[1] : NULL};
            bool dflt = val_kw(r, KW_closest_side) ||
                        (r->t == VT_LIST && val_kw(r->v[0], KW_closest_side) &&
                         val_kw(r->v[r->n - 1], KW_closest_side));
            if (dflt)
                sh = val_new_list(p->a, VT_FN, sh->kw, k, 2);
        }
        if (sh->kw == KW_ray && val_kw(sh->v[1], KW_closest_side)) {
            const Val* k[4] = {sh->v[0], NULL, sh->v[2], sh->v[3]};
            sh              = val_new_list(p->a, VT_FN, KW_ray, k, 4);
        }
        const Val* k[2] = {
            sh, val_kw(v->v[1], prop != PROP_shape_outside ? KW_border_box : KW_margin_box)
                    ? NULL
                    : v->v[1]};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_border_shape: {
        if (v->t != VT_SEQ || !v->v[0])
            return v;
        const Val *half = val_new_kw(p->a, KW_half_border_box), *k[2] = {NULL, NULL},
                  *shape[2] = {NULL, NULL}, *box[2] = {NULL, NULL};
        const int n = v->n > 1 && v->v[1] ? 2 : 1;
        for (int i = 0; i < n; i++) {
            const Val *in[2] = {v->v[i]->v[0], NULL},
                      *o     = canon(PROP_clip_path, p, val_new_list(p->a, VT_SEQ, 0, in, 2));
            if (!o)
                return NULL;
            shape[i] = o->v[0];
            box[i]   = v->v[i]->v[1] ? v->v[i]->v[1]
                       : n == 1      ? half
                                     : val_new_kw(p->a, i ? KW_padding_box : KW_border_box);
        }
        const bool one = n == 1 || (val_eq(shape[0], shape[1]) && val_eq(box[0], box[1]));
        for (int i = 0; i < (one ? 1 : 2); i++) {
            const Val* x[2] = {shape[i], val_kw(box[i], one ? KW_half_border_box
                                                        : i ? KW_padding_box
                                                            : KW_border_box)
                                             ? NULL
                                             : box[i]};
            k[i]            = val_new_list(p->a, VT_SEQ, 0, x, 2);
        }
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    case PROP_clip: {
        if (v->t != VT_FN || v->n != 4)
            return v;
        Val* cm         = arena_new(p->a, Val);
        cm->t           = VT_DELIM;
        cm->kw          = ',';
        const Val* k[7] = {v->v[0], cm, v->v[1], cm, v->v[2], cm, v->v[3]};
        return val_new_list(p->a, VT_FN, KW_rect, k, 7);
    }
    case PROP_font_size_adjust: {
        const Val* k[2] = {val_kw(v->t == VT_SEQ ? v->v[0] : NULL, KW_ex_height) ? NULL
                           : v->t == VT_SEQ ? v->v[0]
                                            : NULL,
                           v->t == VT_SEQ ? v->v[1] : NULL};
        return v->t == VT_SEQ ? val_new_list(p->a, VT_SEQ, 0, k, 2) : v;
    }
    case PROP_font_language_override: {
        if (v->t != VT_STR)
            return v;
        u32 n = v->n;
        if (!n || n > 4)
            return NULL;
        while (n && v->s[n - 1] == ' ')
            n--;
        if (!n)
            return NULL;
        for (u32 i = 0; i < n; i++)
            if ((u8)v->s[i] < 0x20 || (u8)v->s[i] > 0x7E)
                return NULL;
        Val* x = arena_new(p->a, Val);
        *x     = (Val){.t = VT_STR, .s = v->s, .n = n};
        return x;
    }
    case PROP_hyphenate_limit_chars: {
        u32 n = v->n;
        if (n == 3 && val_eq(v->v[2], v->v[1]))
            n = 2;
        if (n == 2 && val_kw(v->v[0], KW_auto) && val_kw(v->v[1], KW_auto))
            n = 1;
        return n == v->n ? v : val_new_list(p->a, VT_LIST, 0, v->v, (int)n);
    }
    case PROP_overflow_clip_margin: {
        const Val *b = val_kw(v->v[0], KW_padding_box) ? NULL : v->v[0], *l = v->v[1];
        if (b && l && l->t == VT_DIM && l->num == 0)
            l = NULL;
        const Val* k[2] = {b, b || l ? l : val_new_dim(p->a, 0, U_px)};
        return val_new_list(p->a, VT_SEQ, 0, k, 2);
    }
    default:
        return v;
    }
}

static struct {
    u16 slot[256];
} alias_seen;

/**
 * Replace legacy keywords by their modern equivalents in a copy of the tokens.
 * @param prop (int)
 * @param p (PS*)
 * @return (void)
 */
static void map_keywords(int prop, PS* p) {
    Tok* copy = NULL;
    for (int i = p->i; i < p->n; i++) {
        u16 k = p->t[i].kw, to = 0;
        if (p->t[i].type != TK_IDENT || !k || !alias_seen.slot[k & 255])
            continue;
        for (size_t j = 0; j < ARRAY_LEN(kw_alias); j++)
            if (kw_alias[j].from == k)
                to = kw_alias[j].to;
        if (k == KW_overlay &&
            (prop == PROP_overflow || prop == PROP_overflow_x || prop == PROP_overflow_y))
            to = KW_auto;
        if (k == KW_always && (prop == PROP_break_before || prop == PROP_break_after))
            to = KW_page;
        if (!to)
            continue;
        if (!copy) {
            copy = arena_array(p->a, Tok, p->n);
            memcpy(copy, p->t, sizeof *copy * (size_t)p->n);
            p->t = copy;
        }
        copy[i].kw = to;
        copy[i].s  = kw_str(to);
    }
}

static int sh_parse(int sh, PS* p, DeclOut* out);

/**
 * Parse the value of one longhand in canonical form; NULL when it does not match.
 * @param prop (int)
 * @param p (PS*)
 * @return (const Val*)
 */
static const Val* longhand(int prop, PS* p) {
    const Val* v;
    if (!prop_match(prop, p, &v))
        return NULL;
    return canon(prop, p, v);
}

/**
 * Parse a whole property value into longhands; returns how many, 0 when invalid.
 * @param prop (int)
 * @param p (PS*)
 * @param out (DeclOut*)
 * @return (int)
 */
int prop_parse(int prop, PS* p, DeclOut* out) {
    if (p->i >= p->n)
        return 0;
    map_keywords(prop, p);
    if (!p->prop)
        for (int i = p->i; i < p->n; i++)
            if (p->t[i].type == TK_FUNC && (p->t[i].kw == KW_random || p->t[i].kw == KW_anchor ||
                                            p->t[i].kw == KW_anchor_size)) {
                p->prop = atom(css_prop_name(prop));
                break;
            }
    u8 fl = p->flags;
    if (prop < PROP_LONGHANDS) {
        int g = prop < PROP_FIRST_LOGICAL ? prop : -1;
        if (g < 0 || !(css_props[g].flags & PI_QUIRK_LEN))
            p->flags &= (u8)~PF_QUIRK_LEN;
        if (!(prop == PROP_color || prop == PROP_background_color ||
              (prop >= PROP_border_top_color && prop <= PROP_border_left_color)))
            p->flags &= (u8)~PF_QUIRK_COLOR;
        out->prop = (u16)prop;
        out->v    = longhand(prop, p);
        p->flags  = fl;
        return out->v && p->i == p->n;
    }
    if (prop != PROP_margin && prop != PROP_padding && prop != PROP_border_width &&
        prop != PROP_border_spacing && prop != PROP_background_position && prop != PROP_font)
        p->flags &= (u8)~PF_QUIRK_LEN;
    if (prop != PROP_border_color)
        p->flags &= (u8)~PF_QUIRK_COLOR;
    int n    = sh_parse(prop, p, out);
    p->flags = fl;
    return p->i == p->n ? n : 0;
}

/**
 * Splits one row string into cells. Returns the count, -1 on a bad token.
 * @param s (Str)
 * @param out (Str*)
 * @param max (int)
 * @return (int)
 */
static int area_cells(Str s, Str* out, int max) {
    int n = 0;
    for (size_t i = 0; i < s.n;) {
        if (ch_ws((u8)s.p[i])) {
            i++;
            continue;
        }
        size_t j = i;
        if (s.p[i] == '.')
            while (j < s.n && s.p[j] == '.')
                j++;
        else {
            while (j < s.n && css_ident_char((u8)s.p[j]))
                j++;
            if (j == i)
                return -1;
        }
        if (n == max)
            return -1;
        out[n++] = s.p[i] == '.' ? (Str){"", 0} : str_sub(s, i, j);
        i        = j;
    }
    return n;
}

enum { MAX_AREA_COLS = 1000 };

/**
 * Report whether grid-template-areas has equal rows and only rectangular areas.
 * @param v (const Val*)
 * @return (bool)
 */
static bool areas_ok(const Val* v) {
    int cols = -1, rows = (int)v->n;
    Str* cell = NULL;
    bool ok   = true;
    for (int r = 0; ok && r < rows; r++) {
        Str tmp[MAX_AREA_COLS];
        int n = area_cells(val_str(v->v[r]), tmp, MAX_AREA_COLS);
        if (n <= 0 || (cols >= 0 && n != cols)) {
            ok = false;
            break;
        }
        if (cols < 0) {
            cols = n;
            if ((size_t)rows * (size_t)cols > 1000000) {
                ok = false;
                break;
            }
            cell = xcalloc((size_t)rows * (size_t)cols, sizeof(Str));
        }
        memcpy(cell + r * cols, tmp, sizeof(Str) * (size_t)n);
    }
    Map seen = {0};
    for (int i = 0; ok && i < rows * cols; i++) {
        if (!cell[i].n)
            continue;
        void* known = map_get(&seen, cell[i]);
        if (known) {
            u64 k  = (u64)(uintptr_t)known;
            int r0 = (int)(k >> 44 & 0x7FFFF), c0 = (int)(k >> 32 & 0xFFF),
                r1 = (int)(k >> 12 & 0xFFFFF), c1 = (int)(k & 0xFFF), r = i / cols, c = i % cols;
            if (r < r0 || r > r1 || c < c0 || c > c1)
                ok = false;
            continue;
        }
        int r0 = i / cols, c0 = i % cols, r1 = r0, c1 = c0;
        while (c1 + 1 < cols && str_eq(cell[r0 * cols + c1 + 1], cell[i]))
            c1++;
        while (r1 + 1 < rows && str_eq(cell[(r1 + 1) * cols + c0], cell[i]))
            r1++;
        for (int r = r0; ok && r <= r1; r++)
            for (int c = c0; c <= c1; c++)
                if (!str_eq(cell[r * cols + c], cell[i])) {
                    ok = false;
                    break;
                }
        map_set(&seen, cell[i],
                (void*)(uintptr_t)(1ull << 63 | (u64)r0 << 44 | (u64)c0 << 32 | (u64)r1 << 12 |
                                   (u64)c1));
    }
    map_free(&seen);
    free(cell);
    return ok;
}

/**
 * At most one auto-repeat; its tracks need not be fixed (css-grid-3).
 * @param v (const Val*)
 * @return (bool)
 */
static bool template_ok(const Val* v) {
    if (v->t != VT_SEQ)
        return true;
    int autos       = 0;
    bool sub        = val_kw(v->v[0], KW_subgrid);
    const Val* list = sub ? v->v[1] : v->v[0];
    for (u32 i = 0; list && i < list->n; i++) {
        const Val* t = sub ? list->v[i] : list->v[i]->v[1];
        autos += t->t == VT_FN && t->kw == KW_repeat && t->v[0]->t == VT_KW;
    }
    return autos <= 1;
}

/**
 * Return the initial value of a longhand.
 * @param prop (int)
 * @return (const Val*)
 */
static const Val* ini(int prop) { return css_initial_val[prop]; }

/**
 * Consume a token of a type; for a delimiter, the character `c`. False when it is another.
 * @param p (PS*)
 * @param type (u8)
 * @param c (char)
 * @return (bool)
 */
static bool take(PS* p, u8 type, char c) {
    const Tok* t = ps_peek(p);
    if (!t || t->type != type || (type == TK_DELIM && t->s.p[0] != c))
        return false;
    p->i++;
    return true;
}

#define SLASH(p) take(p, TK_DELIM, '/')
#define GRAM(str)                                                                                  \
    ({                                                                                             \
        static const G* _Atomic g_;                                                                \
        const G* k_ = g_;                                                                          \
        if (!k_)                                                                                   \
            g_ = k_ = grammar_compile(S(str));                                                     \
        k_;                                                                                        \
    })

/**
 * Return the shared value of a keyword.
 * @param k (u16)
 * @return (const Val*)
 */
static const Val* kwv(u16 k) { return val_new_kw(NULL, k); }

/**
 * Report whether the next token is this keyword.
 * @param p (const PS*)
 * @param k (u16)
 * @return (bool)
 */
static bool at_kw(const PS* p, u16 k) {
    const Tok* t = ps_peek(p);
    return t && t->type == TK_IDENT && t->kw == k;
}

/**
 * Splits {xe, xo, ye, yo} into background-position-x / -y items.
 * @param a (Arena*)
 * @param pos (const Val*)
 * @param k (int)
 * @return (const Val*)
 */
static const Val* pos_half(Arena* a, const Val* pos, int k) {
    const Val *e = pos->v[k * 2], *o = pos->v[k * 2 + 1];
    if (!e)
        return o;
    if (!o)
        return e;
    const Val* v[2] = {e, o};
    return val_new_list(a, VT_SEQ, 0, v, 2);
}

typedef struct Layers {
    const Val** v[12];
    int n;
} Layers;

/**
 * Count the comma-separated items left in p, ignoring commas in nested blocks.
 * @param p (const PS*)
 * @return (int)
 */
static int count_layers(const PS* p) {
    int n = 1;
    for (int i = p->i; i < p->n; i++) {
        const Tok* t = &p->t[i];
        if (t->type == TK_FUNC || t->type == TK_LPAREN || t->type == TK_LBRACK ||
            t->type == TK_LBRACE)
            i = (int)MIN(t->match, (u32)p->n);
        else if (t->type == TK_COMMA)
            n++;
    }
    return n;
}

/**
 * Parse a shorthand of comma-separated layers, `fill` sorting an item into longhand slots.
 * @param p (PS*)
 * @param out (DeclOut*)
 * @param sh (int)
 * @param g (const G*)
 * @param fill (void (*)(PS*, const Val* item, const Val** slots))
 * @param nl (int)
 * @return (int)
 */
static int layered(PS* p, DeclOut* out, int sh, const G* g,
                   void (*fill)(PS*, const Val* item, const Val** slots), int nl) {
    const u16* l;
    shorthand_longhands(sh, &l);
    int n          = count_layers(p);
    const Val*** v = arena_array(p->a, const Val**, nl);
    for (int i = 0; i < nl; i++)
        v[i] = arena_array(p->a, const Val*, n);
    for (int i = 0; i < n; i++) {
        const Val *it, *slots[12] = {0};
        if (i && !take(p, TK_COMMA, 0))
            return 0;
        if (!grammar_match(g, p, &it))
            return 0;
        fill(p, it, slots);
        for (int j = 0; j < nl; j++)
            v[j][i] = slots[j] ? slots[j] : ini(l[j])->t == VT_COMMA ? ini(l[j])->v[0] : ini(l[j]);
    }
    for (int j = 0; j < nl; j++) {
        out[j].prop = l[j];
        out[j].v    = val_new_list(p->a, VT_COMMA, 0, v[j], n);
    }
    return nl;
}

/**
 * Sort a matched background layer into the longhand slots.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_bg(PS* p, const Val* it, const Val** s) {
    s[0] = it->v[0];
    s[0] = s[0] ? radial_canon(p, s[0]) : NULL;
    if (it->v[1]) {
        s[1] = pos_half(p->a, it->v[1]->v[0], 0);
        s[2] = pos_half(p->a, it->v[1]->v[0], 1);
        if (it->v[1]->v[1])
            s[3] = it->v[1]->v[1]->v[1];
    }
    s[4] = it->v[2];
    s[5] = it->v[3];
    s[6] = it->v[4];
    s[7] = it->v[5] ? it->v[5] : it->v[4];
}

/**
 * Sort a matched mask layer into the longhand slots.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_mask(PS* p, const Val* it, const Val** s) {
    UNUSED(p);
    s[0] = it->v[0];
    if (it->v[1]) {
        s[1] = it->v[1]->v[0];
        if (it->v[1]->v[1])
            s[2] = it->v[1]->v[1]->v[1];
    }
    s[3] = it->v[2];
    s[4] = it->v[3];
    s[5] = it->v[4] ? it->v[4] : it->v[3];
    s[6] = it->v[5];
    s[7] = it->v[6];
}

/**
 * Sort a matched single transition into the longhand slots.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_transition(PS* p, const Val* it, const Val** s) {
    UNUSED(p);
    for (int i = 0; i < 4; i++)
        s[i + 1] = it->v[i];
    s[0] = it->v[4];
}

/**
 * Sort a matched single animation into the longhand slots.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_animation(PS* p, const Val* it, const Val** s) {
    UNUSED(p);
    for (int i = 0; i < 8; i++)
        s[i] = it->v[i];
}

/**
 * Sort the parts of a matched item into the longhand slots as they come.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_in_order(PS* p, const Val* it, const Val** s) {
    UNUSED(p);
    for (u32 i = 0; i < it->n; i++)
        s[i] = it->v[i];
}

/**
 * Sort a matched view-timeline item into the longhand slots.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_view_timeline(PS* p, const Val* it, const Val** s) {
    UNUSED(p);
    s[0]            = it->v[0];
    const Val* more = it->n > 1 ? it->v[1] : NULL;
    for (u32 i = 0; more && i < more->n; i++)
        s[1 + i] = more->v[i];
}

#define RANGE_POINT                                                                                \
    "[ normal | <lp> | [ cover | contain | entry | exit | entry-crossing | exit-crossing | "       \
    "scroll "                                                                                      \
    "] <lp>? ]"

/**
 * Sort a matched animation-range item into the longhand slots. A name alone is the whole range.
 * @param p (PS*)
 * @param it (const Val*)
 * @param s (const Val**)
 * @return (void)
 */
static void fill_range(PS* p, const Val* it, const Val** s) {
    s[0] = it->v[0];
    s[1] = it->n > 1 ? it->v[1] : NULL;
    if (s[1])
        return;
    const Val* name = VT_IS_LIST(s[0]->t) && s[0]->n ? s[0]->v[0] : s[0];
    if (name && name->t == VT_KW && name->kw != KW_normal) {
        const Val** v = arena_array(p->a, const Val*, 1);
        v[0]          = name;
        s[1]          = name;
    }
}

/**
 * Re-run a list property's canonicalization on the assembled list.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (void)
 */
static void recanon(PS* p, DeclOut* o) {
    const Val* v = canon(o->prop, p, o->v);
    if (v)
        o->v = v;
}

/**
 * Parse the font shorthand or a system font; returns the longhand count, 0 when invalid.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_font(PS* p, DeclOut* o) {
    static const u16 sysfonts[] = {KW_caption,     KW_icon,          KW_menu,
                                   KW_message_box, KW_small_caption, KW_status_bar};
    for (int i = 0; i < (int)ARRAY_LEN(longs_font); i++) {
        o[i].prop = longs_font[i];
        o[i].v    = ini(longs_font[i]);
    }
    if (p->i + 1 == p->n)
        for (size_t i = 0; i < ARRAY_LEN(sysfonts); i++)
            if (at_kw(p, sysfonts[i])) {
                p->i++;
                const Val* f = val_new_list(p->a, VT_COMMA, 0, &(const Val*){kwv(KW_system_ui)}, 1);
                Val* id      = arena_new(p->a, Val);
                *id          = (Val){.t = VT_IDENT, .s = "system-ui", .n = 9};
                ((const Val**)f->v)[0] = id;
                o[6].v                 = f;
                o[4].v                 = val_new_dim(
                    p->a, sysfonts[i] == KW_small_caption || sysfonts[i] == KW_status_bar ? 11 : 13,
                    U_px);
                return (int)ARRAY_LEN(longs_font);
            }
    bool set[4] = {0};
    for (int k = 0; k < 4; k++) {
        if (at_kw(p, KW_normal)) {
            p->i++;
            continue;
        }
        const Val* v = NULL;
        int s        = p->i;
        if (!set[0] && (v = longhand(PROP_font_style, p))) {
            set[0] = true;
            o[0].v = v;
            continue;
        }
        p->i = s;
        if (!set[1] && at_kw(p, KW_small_caps)) {
            p->i++;
            set[1] = true;
            o[1].v = kwv(KW_small_caps);
            continue;
        }
        if (!set[2] && grammar_match(prop_grammar(PROP_font_weight), p, &v)) {
            set[2] = true;
            o[2].v = v;
            continue;
        }
        p->i = s;
        if (!set[3] &&
            grammar_match(GRAM("ultra-condensed|extra-condensed|condensed|semi-condensed|semi-"
                               "expanded|expanded|extra-expanded|ultra-expanded"),
                          p, &v)) {
            set[3] = true;
            o[3].v = v;
            continue;
        }
        p->i = s;
        break;
    }
    if (!(o[4].v = longhand(PROP_font_size, p)))
        return 0;
    if (SLASH(p) && !(o[5].v = longhand(PROP_line_height, p)))
        return 0;
    if (!(o[6].v = longhand(PROP_font_family, p)))
        return 0;
    return (int)ARRAY_LEN(longs_font);
}

/**
 * Parse grid-template to rows, columns and areas; returns 3, or 0 when invalid.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_grid_template(PS* p, DeclOut* o) {
    o[0].prop = PROP_grid_template_rows;
    o[1].prop = PROP_grid_template_columns;
    o[2].prop = PROP_grid_template_areas;
    for (int i = 0; i < 3; i++)
        o[i].v = ini(o[i].prop);
    if (at_kw(p, KW_none) && p->i + 1 == p->n) {
        p->i++;
        return 3;
    }
    bool strings = false;
    for (int i = p->i; i < p->n; i++) {
        const Tok* t = &p->t[i];
        if (t->type == TK_STR) {
            strings = true;
            break;
        }
        if (t->type == TK_FUNC || t->type == TK_LBRACK)
            i = (int)MIN(t->match, (u32)p->n);
        else if (t->type == TK_DELIM)
            break;
    }
    if (!strings) {
        if (!(o[0].v = longhand(PROP_grid_template_rows, p)) || !SLASH(p))
            return 0;
        return (o[1].v = longhand(PROP_grid_template_columns, p)) ? 3 : 0;
    }
    const Val* l;
    if (!grammar_match(GRAM("[ <lines>? <string> <track-size>? <lines>? ]+"), p, &l))
        return 0;
    int n            = (int)l->n;
    const Val **strs = arena_array(p->a, const Val*, n), **rows = arena_array(p->a, const Val*, n);
    const Val* pending = NULL;
    for (int i = 0; i < n; i++) {
        const Val *it = l->v[i], *names_ = it->v[0];
        strs[i] = it->v[1];
        if (pending && names_) {
            const Val** k = arena_array(p->a, const Val*, pending->n + names_->n);
            if (pending->n)
                memcpy(k, pending->v, pending->n * sizeof *k);
            if (names_->n)
                memcpy(k + pending->n, names_->v, names_->n * sizeof *k);
            names_ = val_new_list(p->a, VT_FN, 0, k, (int)(pending->n + names_->n));
        } else if (pending)
            names_ = pending;
        const Val* k[2] = {names_, it->v[2] ? it->v[2] : kwv(KW_auto)};
        rows[i]         = val_new_list(p->a, VT_SEQ, 0, k, 2);
        pending         = it->v[3];
    }
    const Val* k[2] = {val_new_list(p->a, VT_LIST, 0, rows, n), pending};
    o[0].v          = val_new_list(p->a, VT_SEQ, 0, k, 2);
    o[2].v          = val_new_list(p->a, VT_LIST, 0, strs, n);
    if (!(o[2].v = canon(PROP_grid_template_areas, p, o[2].v)))
        return 0;
    if (SLASH(p)) {
        if (!grammar_match(GRAM("[ <lines>? <track-size> ]+ <lines>?"), p, &o[1].v))
            return 0;
    }
    return 3;
}

/**
 * Parse the grid shorthand; returns 6, or 0 when invalid.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_grid(PS* p, DeclOut* o) {
    int s = p->i;
    if (parse_grid_template(p, o) && p->i == p->n) {
        for (int i = 3; i < 6; i++) {
            o[i].prop = longs_grid[i];
            o[i].v    = ini(longs_grid[i]);
        }
        return 6;
    }
    p->i = s;
    for (int i = 0; i < 6; i++) {
        o[i].prop = longs_grid[i];
        o[i].v    = ini(longs_grid[i]);
    }
    const Val* f;
    const G* flow = GRAM("auto-flow && dense?");
    if (grammar_match(flow, p, &f)) {
        if (p->i < p->n && !SLASH(p)) {
            if (!(o[3].v = longhand(PROP_grid_auto_rows, p)) || !SLASH(p))
                return 0;
        }
        if (!(o[1].v = longhand(PROP_grid_template_columns, p)))
            return 0;
        const Val* k[2] = {f->v[1] ? NULL : kwv(KW_row), f->v[1]};
        o[5].v          = val_new_list(p->a, VT_SEQ, 0, k, 2);
        return 6;
    }
    p->i = s;
    if (!(o[0].v = longhand(PROP_grid_template_rows, p)) || !SLASH(p) ||
        !grammar_match(flow, p, &f))
        return 0;
    if (p->i < p->n && !(o[4].v = longhand(PROP_grid_auto_columns, p)))
        return 0;
    const Val* k[2] = {kwv(KW_column), f->v[1]};
    o[5].v          = val_new_list(p->a, VT_SEQ, 0, k, 2);
    return 6;
}

/**
 * css-grid-3: "areas" && tracks && direction, for the one axis that has tracks.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_grid_lanes(PS* p, DeclOut* o) {
    static const u16 l[] = {PROP_grid_template_rows, PROP_grid_template_columns,
                            PROP_grid_template_areas, PROP_grid_lanes_direction};
    for (int i = 0; i < 4; i++) {
        o[i].prop = l[i];
        o[i].v    = ini(l[i]);
    }
    const Val *areas = NULL, *tracks = NULL, *dir = NULL;
    const int from = p->i;
    while (p->i < p->n) {
        const Tok* t = ps_peek(p);
        if (!t)
            return 0;
        if (t->type == TK_STR) {
            if (areas || !grammar_match(GRAM("<string>"), p, &areas))
                return 0;
        } else if (at_kw(p, KW_row) || at_kw(p, KW_column) || at_kw(p, KW_normal)) {
            if (dir || !(dir = longhand(PROP_grid_lanes_direction, p)))
                return 0;
        } else if (tracks || !(tracks = longhand(PROP_grid_template_columns, p)))
            return 0;
    }
    if (p->i == from)
        return 0;
    const bool row = dir && dir->t == VT_SEQ && val_kw(dir->v[0], KW_row);
    if (tracks)
        o[row ? 0 : 1].v = tracks;
    o[3].v = dir ? dir : kwv(KW_column);
    if (!areas)
        return 4;
    const Val* one = areas;
    if (!(areas = canon(PROP_grid_template_areas, p, val_new_list(p->a, VT_LIST, 0, &one, 1))))
        return 0;
    if (row) {
        const Str s   = val_str(areas->v[0]);
        const Val** k = arena_array(p->a, const Val*, s.n / 2 + 1);
        int n         = 0;
        for (size_t i = 0, j; i < s.n; i = j + 1) {
            for (j = i; j < s.n && s.p[j] != ' '; j++) {
            }
            Val* x = arena_new(p->a, Val);
            *x     = (Val){.t = VT_STR, .s = s.p + i, .n = (u32)(j - i)};
            k[n++] = x;
        }
        if (!(areas = canon(PROP_grid_template_areas, p, val_new_list(p->a, VT_LIST, 0, k, n))))
            return 0;
    }
    o[2].v = areas;
    return 4;
}

/**
 * Report whether a value is a custom identifier.
 * @param v (const Val*)
 * @return (bool)
 */
static bool is_custom_ident(const Val* v) { return v->t == VT_IDENT; }

#define SIDE4(x, i) ((x)->v[(u32)(i) < (x)->n ? (i) : (i) == 3 && (x)->n > 1 ? 1 : 0])

/**
 * Parse border-radius into its four corners; false when invalid.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (bool)
 */
static bool parse_shorthand_radii(PS* p, DeclOut* o) {
    const Val* v;
    if (!grammar_match(GRAM("<radii>"), p, &v))
        return false;
    const Val *h = v->v[0], *w = v->v[1] ? v->v[1]->v[1] : h;
    for (int i = 0; i < 4; i++) {
        const Val* k[2] = {SIDE4(h, i), SIDE4(w, i)};
        o[i].v          = pair_reduce(p, val_new_list(p->a, VT_LIST, 0, k, 2));
    }
    return true;
}

/**
 * Parse the shorthand for the two corners of one side; false when invalid.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (bool)
 */
static bool side_radii(PS* p, DeclOut* o) {
    const Val* v;
    if (!grammar_match(GRAM("<lp+>{1,2} [ / <lp+>{1,2} ]?"), p, &v))
        return false;
    const Val *h = v->v[0], *w = v->v[1] ? v->v[1]->v[1] : h;
    for (u32 i = 0; i < 2; i++) {
        const Val* k[2] = {h->v[MIN(i, h->n - 1)], w->v[MIN(i, w->n - 1)]};
        o[i].v          = pair_reduce(p, val_new_list(p->a, VT_LIST, 0, k, 2));
    }
    return true;
}

/**
 * Parse the animation shorthand, which also resets what drives the animations.
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_animation(PS* p, DeclOut* o) {
    const int sh = PROP_animation;
    const u16* l;
    shorthand_longhands(sh, &l);
    for (int i = 8; i < 11; i++)
        o[i] = (DeclOut){.prop = l[i], .v = ini(l[i])};
    return layered(p, o, sh,
                   GRAM("[ auto | <time+> ] || <easing> || <time> || [ infinite | <num+> ] || "
                        "[ normal | "
                        "reverse | alternate | alternate-reverse ] || [ none | forwards | "
                        "backwards | "
                        "both ] || [ running | paused ] || [ none | <string> | <ident> ]"),
                   fill_animation, 8)
               ? 11
               : 0;
}

/**
 * Parse the shorthands of scroll timelines and anchor positioning, as sh_parse().
 * @param sh (int)
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int parse_newer(int sh, PS* p, DeclOut* o) {
    const u16* l;
    shorthand_longhands(sh, &l);
    switch (sh) {
    case PROP_position_try:
        o[0].v = longhand(l[0], p);
        if (!o[0].v)
            o[0].v = ini(l[0]);
        return (o[1].v = longhand(l[1], p)) ? 2 : 0;
    case PROP_animation_range:
        return layered(p, o, sh, GRAM(RANGE_POINT " " RANGE_POINT "?"), fill_range, 2);
    case PROP_scroll_timeline:
        return layered(p, o, sh, GRAM("[ none | <dashed> ] [ block | inline | x | y ]?"),
                       fill_in_order, 2);
    case PROP_view_timeline:
        return layered(p, o, sh,
                       GRAM("[ none | <dashed> ] [ [ block | inline | x | y ] || [ auto | <lp> "
                            "]{1,2} ]?"),
                       fill_view_timeline, 3);
    default:
        return 0;
    }
}

/**
 * Parse a shorthand into its longhands; returns the count, or 0 when invalid.
 * @param sh (int)
 * @param p (PS*)
 * @param o (DeclOut*)
 * @return (int)
 */
static int sh_parse(int sh, PS* p, DeclOut* o) {
    const ShDef* d = &shorts[sh - PROP_LONGHANDS];
    const u16* l   = d->longs;
    const Val* v;
    if (sh == PROP_all)
        return 0;
    for (int i = 0; i < d->n; i++)
        o[i].prop = l[i];
    switch (d->kind) {
    case SH_BOX4:
    case SH_PAIR: {
        int max = d->kind == SH_BOX4 ? 4 : 2, n = 0;
        const Val* k[4];
        while (n < max && p->i < p->n)
            if (!(k[n++] = longhand(l[0], p)))
                return 0;
        if (!n)
            return 0;
        for (int i = 0; i < max; i++)
            o[i].v = i < n ? k[i] : i == 3 ? k[1 < n ? 1 : 0] : i == 2 ? k[0] : k[0];
        return max;
    }
    case SH_ANY: {
        for (int i = 0; i < d->n; i++)
            o[i].v = NULL;
        for (;;) {
            bool hit = false;
            for (int i = 0; i < d->n; i++) {
                int s = p->i;
                if (o[i].v || !(v = p->i < p->n ? longhand(l[i], p) : NULL)) {
                    p->i = s;
                    continue;
                }
                o[i].v = v;
                hit    = true;
                break;
            }
            if (!hit)
                break;
        }
        if (sh == PROP_columns && p->i < p->n && !o[1].v && val_kw(o[0].v, KW_auto)) {
            o[1].v = o[0].v;
            if (!(o[0].v = longhand(l[0], p)))
                return 0;
        }
        for (int i = 0; i < d->n; i++)
            if (!o[i].v)
                o[i].v = ini(l[i]);
        return d->n;
    }
    default:
        break;
    }
    switch (sh) {
    case PROP_border_block:
    case PROP_border_inline: {
        if (!grammar_match(GRAM("<line-width> || "
                                "[ " CSS_BORDER_STYLES " ]"
                                " || <color>"),
                           p, &v))
            return 0;
        for (int i = 0; i < 6; i++)
            o[i].v = v->v[i % 3] ? v->v[i % 3]
                                 : ini(i % 3 == 0   ? PROP_border_top_width
                                       : i % 3 == 1 ? PROP_border_top_style
                                                    : PROP_border_top_color);
        return 6;
    }
    case PROP_border: {
        if (!grammar_match(GRAM("<line-width> || "
                                "[ " CSS_BORDER_STYLES " ]"
                                " || <color>"),
                           p, &v))
            return 0;
        for (int i = 0; i < 12; i++)
            o[i].v = v->v[i / 4] ? v->v[i / 4] : ini(l[i]);
        for (int i = 12; i < 17; i++)
            o[i].v = ini(l[i]);
        return 17;
    }
    case PROP_border_radius:
        return parse_shorthand_radii(p, o) ? 4 : 0;
    case PROP_border_top_radius:
    case PROP_border_right_radius:
    case PROP_border_bottom_radius:
    case PROP_border_left_radius:
    case PROP_border_block_start_radius:
    case PROP_border_block_end_radius:
    case PROP_border_inline_start_radius:
    case PROP_border_inline_end_radius:
        return side_radii(p, o) ? 2 : 0;
    case PROP_corner_top:
    case PROP_corner_right:
    case PROP_corner_bottom:
    case PROP_corner_left:
    case PROP_corner_block_start:
    case PROP_corner_block_end:
    case PROP_corner_inline_start:
    case PROP_corner_inline_end:
    case PROP_corner: {
        const int n = sh == PROP_corner ? 4 : 2, from = p->i;
        bool shapes = false, radii = false;
        for (int i = 0; i < 2 * n; i++)
            o[i].v = ini(l[i]);
        for (int k = 0; k < 2; k++) {
            const int at = p->i;
            const Val *s[4], *x;
            int m = 0;
            while (!shapes && m < n && (x = longhand(PROP_corner_top_left_shape, p)))
                s[m++] = x;
            if (m) {
                shapes = true;
                for (int i = 0; i < n; i++)
                    o[i].v = s[i < m ? i : i == 3 && m > 1 ? 1 : 0];
                continue;
            }
            p->i = at;
            if (!radii && p->i < p->n &&
                (n == 4 ? parse_shorthand_radii(p, o + 4) : side_radii(p, o + 2))) {
                radii = true;
                continue;
            }
            p->i = at;
            break;
        }
        return p->i > from ? 2 * n : 0;
    }
    case PROP_border_image: {
        if (!grammar_match(
                GRAM("[ none | <image> ] || [ [ <numpct+>{1,4} && fill? ] [ / [ <num+> | <lp+> | "
                     "auto ]{1,4} [ / [ <num+> | <length+> ]{1,4} ]? | / / [ <num+> | <length+> "
                     "]{1,4} ]? ] || [ stretch | repeat | round | space ]{1,2}"),
                p, &v))
            return 0;
        for (int i = 0; i < 5; i++)
            o[i].v = ini(l[i]);
        if (v->v[0])
            o[0].v = v->v[0];
        if (v->v[2])
            o[4].v = v->v[2];
        if (v->v[1]) {
            o[1].v       = v->v[1]->v[0];
            const Val* w = v->v[1]->v[1];
            if (w && w->v[1]->t == VT_DELIM)
                o[3].v = w->v[2];
            else if (w) {
                o[2].v = w->v[1];
                if (w->v[2])
                    o[3].v = w->v[2]->v[1];
            }
        }
        for (int i = 1; i < 5; i++)
            recanon(p, &o[i]);
        return 5;
    }
    case PROP_background: {
        const G* g =
            GRAM("[ none | <image> ] || [ <bgpos> [ / [ cover | contain | [ <lp+> | auto ]{1,2} ] "
                 "]? ] || [ repeat-x | repeat-y | [ repeat | no-repeat | space | round ]{1,2} ] || "
                 "[ scroll | fixed | local ] || [ border-box | padding-box | content-box ] || [ "
                 "border-box | padding-box | content-box | [ border-area || text ] ]");
        int n = count_layers(p), at = p->i, layer = 1;
        PS q   = *p;
        o[8].v = ini(PROP_background_color);
        for (int i = p->i; i < p->n; i++) {
            const Tok* t = &p->t[i];
            if (layer == n) {
                PS c = *p;
                c.i  = i;
                if (parse_color(&c, &v)) {
                    Tok* copy = arena_array(p->a, Tok, p->n);
                    int m = 0, w = c.i - i;
                    for (int j = at; j < p->n; j++)
                        if (j < i || j >= c.i) {
                            copy[m] = p->t[j];
                            if (copy[m].match >= (u32)c.i)
                                copy[m].match -= (u32)w;
                            m++;
                        }
                    if (at)
                        for (int j = 0; j < m; j++)
                            if (copy[j].match >= (u32)at)
                                copy[j].match -= (u32)at;
                    q.t    = copy;
                    q.i    = 0;
                    q.n    = m;
                    o[8].v = v;
                    break;
                }
            }
            if (t->type == TK_FUNC || t->type == TK_LPAREN)
                i = (int)MIN(t->match, (u32)p->n);
            else if (t->type == TK_COMMA)
                layer++;
        }
        const Val* color = o[8].v;
        if (q.i == q.n) {
            if (n != 1)
                return 0;
            for (int i = 0; i < 8; i++)
                o[i].v = ini(l[i]);
        } else {
            if (n > 1 && q.t[q.n - 1].type == TK_COMMA) {
                Tok* copy = arena_array(p->a, Tok, q.n + 1);
                memcpy(copy, q.t, sizeof(Tok) * (size_t)q.n);
                copy[q.n] = (Tok){.type = TK_IDENT, .kw = KW_none, .s = S("none")};
                q.t       = copy;
                q.n++;
            }
            if (!layered(&q, o, sh, g, fill_bg, 8) || q.i != q.n)
                return 0;
            recanon(p, &o[3]);
            recanon(p, &o[4]);
        }
        o[8].prop = PROP_background_color;
        o[8].v    = color;
        p->i      = p->n;
        return 9;
    }
    case PROP_background_position: {
        if (!grammar_match(GRAM("<bgpos>#"), p, &v))
            return 0;
        for (int k = 0; k < 2; k++) {
            const Val** x = arena_array(p->a, const Val*, v->n);
            for (u32 i = 0; i < v->n; i++)
                x[i] = pos_half(p->a, v->v[i], k);
            o[k].v = val_new_list(p->a, VT_COMMA, 0, x, (int)v->n);
        }
        return 2;
    }
    case PROP_mask: {
        int n = layered(
            p, o, sh,
            GRAM("[ none | <image> ] || [ <position> [ / [ cover | contain | [ <lp+> | auto ]{1,2} "
                 "] ]? ] || [ repeat-x | repeat-y | [ repeat | no-repeat | space | round ]{1,2} ] "
                 "|| [ border-box | padding-box | content-box | fill-box | stroke-box | view-box ] "
                 "|| [ border-box | padding-box | content-box | text | fill-box | stroke-box | "
                 "view-box | no-clip ] || [ add | subtract | intersect | exclude ] || [ "
                 "match-source | alpha | luminance ]"),
            fill_mask, 8);
        if (n) {
            recanon(p, &o[2]);
            recanon(p, &o[3]);
        }
        return n;
    }
    case PROP_transition: {
        int n = layered(p, o, sh,
                        GRAM("<time+> || <easing> || <time> || [ normal | allow-discrete ] || [ "
                             "none | all | <ident> ]"),
                        fill_transition, 5);
        if (!n)
            return 0;
        for (u32 i = 0; i < o[0].v->n; i++)
            if (val_kw(o[0].v->v[i], KW_none)) {
                if (o[0].v->n > 1)
                    return 0;
                o[0].v = kwv(KW_none);
                break;
            }
        return n;
    }
    case PROP_animation:
        return parse_animation(p, o);
    case PROP_marker:
        if (!(v = longhand(PROP_marker_start, p)))
            return 0;
        o[0].v = o[1].v = o[2].v = v;
        return 3;
    case PROP_font:
        return parse_font(p, o);
    case PROP_font_variant: {
        for (int i = 0; i < 7; i++)
            o[i].v = ini(l[i]);
        if (at_kw(p, KW_normal)) {
            p->i++;
            return 7;
        }
        if (at_kw(p, KW_none)) {
            p->i++;
            o[0].v = kwv(KW_none);
            return 7;
        }
        bool set[7] = {0};
        while (p->i < p->n) {
            bool hit = false;
            for (int i = 0; !hit && i < 7; i++) {
                int s = p->i;
                if (set[i] || at_kw(p, KW_normal) || at_kw(p, KW_none) ||
                    !grammar_match(prop_grammar(l[i]), p, &v)) {
                    p->i = s;
                    continue;
                }
                o[i].v = v;
                set[i] = hit = true;
            }
            if (!hit)
                return 0;
        }
        return 7;
    }
    case PROP_text_spacing: {
        o[0].v = o[1].v = NULL;
        int normals     = 0;
        if (at_kw(p, KW_none)) {
            p->i++;
            o[0].v = kwv(KW_space_all);
            o[1].v = kwv(KW_no_autospace);
            return 2;
        }
        if (at_kw(p, KW_auto) && p->i + 1 == p->n) {
            p->i++;
            o[0].v = o[1].v = kwv(KW_auto);
            return 2;
        }
        for (int k = 0; k < 2 && p->i < p->n; k++) {
            if (at_kw(p, KW_normal)) {
                p->i++;
                normals++;
                continue;
            }
            int s = p->i, i = 0;
            for (; i < 2; i++) {
                if (!o[i].v && !at_kw(p, KW_auto) && (v = longhand(l[i], p))) {
                    o[i].v = v;
                    break;
                }
                p->i = s;
            }
            if (i == 2)
                return 0;
        }
        if (!normals && !o[0].v && !o[1].v)
            return 0;
        for (int i = 0; i < 2; i++)
            if (!o[i].v)
                o[i].v = ini(l[i]);
        return 2;
    }
    case PROP_font_synthesis:
        if (at_kw(p, KW_none)) {
            p->i++;
            for (int i = 0; i < 4; i++)
                o[i].v = kwv(KW_none);
            return 4;
        }
        if (!grammar_match(GRAM("weight || [ style | oblique-only ] || small-caps || position"), p,
                           &v))
            return 0;
        for (int i = 0; i < 4; i++)
            o[i].v = kwv(!v->v[i]                         ? KW_none
                         : v->v[i]->kw == KW_oblique_only ? KW_oblique_only
                                                          : KW_auto);
        return 4;
    case PROP_list_style: {
        for (int i = 0; i < 3; i++)
            o[i].v = NULL;
        int nones = 0;
        while (p->i < p->n) {
            if (at_kw(p, KW_none)) {
                p->i++;
                if (++nones > 2)
                    return 0;
                continue;
            }
            int s = p->i;
            for (int i = 0;; i++) {
                if (i == 3)
                    return 0;
                if (!o[i].v && (v = longhand(l[i], p))) {
                    o[i].v = v;
                    break;
                }
                p->i = s;
            }
        }
        if (nones) {
            if (nones == 2 && (o[1].v || o[2].v))
                return 0;
            if (o[1].v && o[2].v)
                return 0;
            if (!o[1].v)
                o[1].v = kwv(KW_none);
            if (!o[2].v)
                o[2].v = kwv(KW_none);
        }
        for (int i = 0; i < 3; i++)
            if (!o[i].v)
                o[i].v = ini(l[i]);
        return 3;
    }
    case PROP_flex: {
        if (at_kw(p, KW_none)) {
            p->i++;
            o[0].v = val_new_num(p->a, 0);
            o[1].v = val_new_num(p->a, 0);
            o[2].v = kwv(KW_auto);
            return 3;
        }
        if (!grammar_match(GRAM("[ <num+> <num+>? ] || [ content | <size> ]"), p, &v))
            return 0;
        const Val* f = v->v[0];
        o[0].v       = f ? f->v[0] : val_new_num(p->a, 1);
        o[1].v       = f && f->v[1] ? f->v[1] : val_new_num(p->a, 1);
        o[2].v       = v->v[1] ? v->v[1] : val_new_dim(p->a, 0, U_PCT);
        return 3;
    }
    case PROP_place_content:
    case PROP_place_items:
    case PROP_place_self: {
        if (!(o[0].v = longhand(l[0], p)))
            return 0;
        if (p->i < p->n)
            return (o[1].v = longhand(l[1], p)) ? 2 : 0;
        bool base = val_kw(o[0].v, KW_baseline) ||
                    (o[0].v->t == VT_SEQ && val_kw(o[0].v->v[1], KW_baseline));
        o[1].v = sh == PROP_place_content && base ? kwv(KW_start) : o[0].v;
        return 2;
    }
    case PROP_grid_row:
    case PROP_grid_column:
        if (!(o[0].v = longhand(l[0], p)))
            return 0;
        if (SLASH(p))
            return (o[1].v = longhand(l[1], p)) ? 2 : 0;
        o[1].v = is_custom_ident(o[0].v) ? o[0].v : kwv(KW_auto);
        return 2;
    case PROP_grid_area: {
        int n = 0;
        do
            if (!(o[n].v = longhand(l[n], p)))
                return 0;
        while (++n < 4 && SLASH(p));
        for (; n < 4; n++) {
            const Val* from = o[n == 1 ? 0 : n - 2].v;
            o[n].v          = is_custom_ident(from) ? from : kwv(KW_auto);
        }
        return 4;
    }
    case PROP_grid_template:
        return parse_grid_template(p, o);
    case PROP_grid:
        return parse_grid(p, o);
    case PROP_grid_lanes:
        return parse_grid_lanes(p, o);
    case PROP_offset: {
        for (int i = 0; i < 5; i++)
            o[i].v = ini(l[i]);
        const int from = p->i;
        if ((v = longhand(l[0], p)))
            o[0].v = v;
        else
            p->i = from;
        const int at = p->i;
        if ((v = longhand(l[1], p))) {
            o[1].v = v;
            for (int k = 0, seen = 0; k < 2; k++)
                for (int i = 2; i < 4; i++) {
                    const int here = p->i;
                    if (seen & 1 << i)
                        continue;
                    if ((v = longhand(l[i], p))) {
                        o[i].v = v;
                        seen |= 1 << i;
                    } else
                        p->i = here;
                }
        } else
            p->i = at;
        if (p->i == from || (SLASH(p) && !(o[4].v = longhand(l[4], p))))
            return 0;
        return 5;
    }
    case PROP_container:
        if (!(o[0].v = longhand(l[0], p)))
            return 0;
        o[1].v = ini(l[1]);
        if (SLASH(p) && !(o[1].v = longhand(l[1], p)))
            return 0;
        return 2;
    case PROP_text_box:
        o[0].v = ini(l[0]);
        o[1].v = ini(l[1]);
        if (at_kw(p, KW_normal)) {
            p->i++;
            return 2;
        }
        for (int seen = 0; p->i < p->n;) {
            int k = 0;
            while (k < 2 && (seen >> k & 1 || !(v = longhand(l[k], p))))
                k++;
            if (k == 2)
                return 0;
            o[k].v = v;
            seen |= 1 << k;
            if (seen == 2)
                o[0].v = kwv(KW_trim_both);
        }
        return 2;
    case PROP_line_clamp_: {
        for (int i = 0; i < 3; i++)
            o[i].v = ini(l[i]);
        if (at_kw(p, KW_none)) {
            p->i++;
            return 3;
        }
        const Val* lines[2] = {0};
        bool mark           = false;
        const int from      = p->i;
        o[1].v              = kwv(KW_ellipsis);
        o[2].v              = NULL;
        while (p->i < p->n) {
            const int at = p->i;
            if (!lines[1] && at_kw(p, KW_auto)) {
                p->i++;
                lines[1] = kwv(KW_auto);
                continue;
            }
            if (!o[2].v && at_kw(p, KW__webkit_legacy)) {
                p->i++;
                o[2].v = kwv(KW__webkit_legacy);
                continue;
            }
            if (!lines[0] && !at_kw(p, KW_auto) && (v = longhand(l[0], p)) && v->t == VT_SEQ &&
                v->v[0]) {
                if (v->v[1]) {
                    if (lines[1])
                        return 0;
                    lines[1] = v->v[1];
                }
                lines[0] = v->v[0];
                continue;
            }
            p->i = at;
            if (mark || !(v = longhand(l[1], p)))
                return 0;
            o[1].v = v;
            mark   = true;
        }
        if (p->i == from || (o[2].v && p->i == from + 1))
            return 0;
        if (lines[0])
            o[0].v = val_new_list(p->a, VT_SEQ, 0, lines, 2);
        if (!o[2].v)
            o[2].v = kwv(KW_collapse);
        return 3;
    }
    case PROP_white_space: {
        static const struct {
            u16 kw, c, m;
        } ws[] = {{KW_normal, KW_collapse, KW_wrap},
                  {KW_pre, KW_preserve, KW_nowrap},
                  {KW_pre_wrap, KW_preserve, KW_wrap},
                  {KW_pre_line, KW_preserve_breaks, KW_wrap}};

        for (size_t i = 0; i < ARRAY_LEN(ws); i++)
            if (at_kw(p, ws[i].kw)) {
                p->i++;
                o[0].v = kwv(ws[i].c);
                o[1].v = kwv(ws[i].m);
                return 2;
            }
        o[0].v = o[1].v = NULL;
        for (int k = 0; k < 2 && p->i < p->n; k++)
            for (int i = 0; i < 2; i++) {
                int s = p->i;
                if (!o[i].v && (v = longhand(l[i], p))) {
                    o[i].v = v;
                    break;
                }
                p->i = s;
            }
        if (!o[0].v && !o[1].v)
            return 0;
        for (int i = 0; i < 2; i++)
            if (!o[i].v)
                o[i].v = ini(l[i]);
        return 2;
    }
    default:
        return parse_newer(sh, p, o);
    }
}

/**
 * Append a space unless nothing was written since position `from`.
 * @param b (Buf*)
 * @param from (size_t)
 * @return (void)
 */
static void sp(Buf* b, size_t from) {
    if (b->n > from)
        buf_putc(b, ' ');
}

/**
 * Report whether a value is the initial one of its longhand.
 * @param prop (int)
 * @param v (const Val*)
 * @return (bool)
 */
static bool is_ini(int prop, const Val* v) {
    return val_eq(
        v, ini(prop < PROP_FIRST_LOGICAL ? prop : logicals[prop - PROP_FIRST_LOGICAL].group));
}

/**
 * Return item `i` of a list value, repeating short lists; a single value is every item.
 * @param list (const Val*)
 * @param i (u32)
 * @return (const Val*)
 */
static const Val* nth(const Val* list, u32 i) {
    return list->t == VT_COMMA ? list->v[i % list->n] : list;
}

/**
 * Return the number of comma-separated items of a value.
 * @param v (const Val*)
 * @return (u32)
 */
static u32 len_of(const Val* v) { return v->t == VT_COMMA ? v->n : 1; }

/**
 * Report whether all values have the same number of items.
 * @param v (const Val* const*)
 * @param n (int)
 * @return (bool)
 */
static bool same_len(const Val* const* v, int n) {
    for (int i = 1; i < n; i++)
        if (len_of(v[i]) != len_of(v[0]))
            return false;
    return true;
}

/**
 * Return the initial value of one item of a layered longhand.
 * @param prop (int)
 * @return (const Val*)
 */
static const Val* layer_ini(int prop) {
    const Val* v = ini(prop);
    return v->t == VT_COMMA ? v->v[0] : v;
}

/**
 * Append grid-template from its longhands; false when it cannot express them.
 * @param rows (const Val*)
 * @param cols (const Val*)
 * @param areas (const Val*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_grid_template(const Val* rows, const Val* cols, const Val* areas, Buf* b) {
    bool rn = val_kw(rows, KW_none), cn = val_kw(cols, KW_none);
    if (areas->t != VT_LIST) {
        if (rn && cn) {
            buf_puts(b, S("none"));
            return true;
        }
        val_put(b, rows);
        buf_puts(b, S(" / "));
        val_put(b, cols);
        return true;
    }
    if (rn || rows->t != VT_SEQ || !rows->v[0] || rows->v[0]->t != VT_LIST ||
        rows->v[0]->n != areas->n)
        return false;
    if (!cn && (cols->t != VT_SEQ || !cols->v[0] || cols->v[0]->t != VT_LIST))
        return false;
    for (u32 i = 0; !cn && i < cols->v[0]->n; i++)
        if (cols->v[0]->v[i]->v[1]->t == VT_FN && cols->v[0]->v[i]->v[1]->kw == KW_repeat)
            return false;
    size_t s = b->n;
    for (u32 i = 0; i < areas->n; i++) {
        const Val* r = rows->v[0]->v[i];
        if (r->v[1]->t == VT_FN && r->v[1]->kw == KW_repeat)
            return false;
        if (r->v[0] && r->v[0]->n) {
            sp(b, s);
            val_put(b, r->v[0]);
        }
        sp(b, s);
        val_put(b, areas->v[i]);
        if (!val_kw(r->v[1], KW_auto)) {
            sp(b, s);
            val_put(b, r->v[1]);
        }
    }
    if (rows->v[1] && rows->v[1]->n) {
        sp(b, s);
        val_put(b, rows->v[1]);
    }
    if (!cn) {
        buf_puts(b, S(" / "));
        val_put(b, cols);
    }
    return true;
}

/**
 * Append grid-lanes from its longhands; false when it cannot express them.
 * @param rows (const Val*)
 * @param cols (const Val*)
 * @param areas (const Val*)
 * @param dir (const Val*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_grid_lanes(const Val* rows, const Val* cols, const Val* areas, const Val* dir,
                           Buf* b) {
    const bool row    = dir->t == VT_SEQ && val_kw(dir->v[0], KW_row);
    const Val* tracks = row ? rows : cols;
    if (areas->t == VT_LIST) {
        if (!row && areas->n != 1)
            return false;
        buf_putc(b, '"');
        for (u32 i = 0; i < areas->n; i++) {
            const Str s = val_str(areas->v[i]);
            for (size_t j = 0; row && j < s.n; j++)
                if (s.p[j] == ' ')
                    return false;
            if (i)
                buf_putc(b, ' ');
            buf_puts(b, s);
        }
        buf_puts(b, S("\" "));
    }
    if (!val_kw(tracks, KW_none)) {
        val_put(b, tracks);
        buf_putc(b, ' ');
    }
    val_put(b, dir);
    return true;
}

/**
 * Append a four-sided value, leaving out sides that follow from the others.
 * @param b (Buf*)
 * @param v (const Val* const*)
 * @return (void)
 */
static void put_box4(Buf* b, const Val* const* v) {
    int n = 4;
    if (val_eq(v[3], v[1]))
        n = 3;
    if (n == 3 && val_eq(v[2], v[0]))
        n = 2;
    if (n == 2 && val_eq(v[1], v[0]))
        n = 1;
    for (int i = 0; i < n; i++) {
        if (i)
            buf_putc(b, ' ');
        val_put(b, v[i]);
    }
}

static bool put_layers(int sh, const Val* const* v, int nl, Buf* b);

/**
 * A lone length next to an edge-offset pair needs its edge spelled out.
 * @param b (Buf*)
 * @param x (const Val*)
 * @param y (const Val*)
 * @return (void)
 */
static void put_position(Buf* b, const Val* x, const Val* y) {
    bool x2 = x->t == VT_SEQ, y2 = y->t == VT_SEQ;
    if (y2 && !x2 && x->t != VT_KW)
        buf_puts(b, S("left "));
    val_put(b, x);
    buf_putc(b, ' ');
    if (x2 && !y2 && y->t != VT_KW)
        buf_puts(b, S("top "));
    val_put(b, y);
}

/**
 * Append corner radii, with a slash when horizontal and vertical ones differ.
 * @param b (Buf*)
 * @param v (const Val* const*)
 * @param n (int)
 * @return (void)
 */
static void put_radii(Buf* b, const Val* const* v, int n) {
    const Val *h[4], *w[4];
    bool same = true;
    for (int i = 0; i < n; i++) {
        h[i] = v[i]->t == VT_LIST ? v[i]->v[0] : v[i];
        w[i] = v[i]->t == VT_LIST && v[i]->n > 1 ? v[i]->v[1] : h[i];
        same &= val_eq(h[i], w[i]);
    }
    for (int k = 0; k < (same ? 1 : 2); k++) {
        const Val** x = k ? w : h;
        if (k)
            buf_puts(b, S(" / "));
        if (n == 4)
            put_box4(b, x);
        else {
            val_put(b, x[0]);
            if (!val_eq(x[0], x[1])) {
                buf_putc(b, ' ');
                val_put(b, x[1]);
            }
        }
    }
}

/**
 * Report whether a corner shape is the initial one, round.
 * @param v (const Val*)
 * @return (bool)
 */
static bool round_corner(const Val* v) {
    return v->t == VT_FN && v->n && v->v[0]->t == VT_NUM && v->v[0]->num == 1;
}

/**
 * Append border, border-block or border-inline; false when the sides differ.
 * @param sh (int)
 * @param l (const u16*)
 * @param v (const Val* const*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_border(int sh, const u16* l, const Val* const* v, Buf* b) {
    size_t s = b->n;
    const Val *w, *st, *c;
    if (sh == PROP_border) {
        for (int i = 0; i < 12; i++)
            if (!val_eq(v[i], v[i / 4 * 4]))
                return false;
        for (int i = 12; i < 17; i++)
            if (!is_ini(l[i], v[i]))
                return false;
        w  = v[0];
        st = v[4];
        c  = v[8];
    } else {
        for (int i = 0; i < 3; i++)
            if (!val_eq(v[i], v[i + 3]))
                return false;
        w  = v[0];
        st = v[1];
        c  = v[2];
    }
    if (!is_ini(PROP_border_top_width, w))
        val_put(b, w);
    if (!is_ini(PROP_border_top_style, st)) {
        sp(b, s);
        val_put(b, st);
    }
    if (!is_ini(PROP_border_top_color, c)) {
        sp(b, s);
        val_put(b, c);
    }
    if (b->n == s)
        val_put(b, w);
    return true;
}

/**
 * Append a corner shorthand, shapes before radii, leaving out the part that is initial.
 * @param sh (int)
 * @param l (const u16*)
 * @param v (const Val* const*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_corner(int sh, const u16* l, const Val* const* v, Buf* b) {
    size_t s    = b->n;
    const int m = sh == PROP_corner ? 4 : 2;
    bool shapes = false, radii = false;
    for (int i = 0; i < m; i++) {
        shapes |= !is_ini(l[i], v[i]) && !round_corner(v[i]);
        radii |= !is_ini(l[m + i], v[m + i]);
    }
    if (shapes && m == 4)
        put_box4(b, v);
    else if (shapes) {
        val_put(b, v[0]);
        if (!val_eq(v[0], v[1])) {
            buf_putc(b, ' ');
            val_put(b, v[1]);
        }
    }
    if (radii || !shapes) {
        sp(b, s);
        put_radii(b, v + m, m);
    }
    return true;
}

/**
 * Append a shorthand of comma-separated items; false when it cannot say all that is set, such as
 * what drives an animation.
 * @param sh (int)
 * @param l (const u16*)
 * @param v (const Val* const*)
 * @param n (int)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_lists(int sh, const u16* l, const Val* const* v, int n, Buf* b) {
    for (int i = 8; sh == PROP_animation && i < n; i++)
        if (!is_ini(l[i], v[i]))
            return false;
    return put_layers(sh, v, sh == PROP_animation ? 8 : n, b);
}

/**
 * Append a shorthand of scroll timelines or anchor positioning, as shorthand_put().
 * @param sh (int)
 * @param l (const u16*)
 * @param v (const Val* const*)
 * @param n (int)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_newer(int sh, const u16* l, const Val* const* v, int n, Buf* b) {
    switch (sh) {
    case PROP_position_try:
        if (!is_ini(l[0], v[0])) {
            val_put(b, v[0]);
            buf_putc(b, ' ');
        }
        val_put(b, v[1]);
        return true;
    case PROP_animation_range:
    case PROP_scroll_timeline:
    case PROP_view_timeline:
        return put_layers(sh, v, n, b);
    default:
        return false;
    }
}

/**
 * Append a shorthand from its longhand values; false when it cannot express them.
 * @param sh (int)
 * @param v (const Val* const*)
 * @param b (Buf*)
 * @return (bool)
 */
bool shorthand_put(int sh, const Val* const* v, Buf* b) {
    const ShDef* d = &shorts[sh - PROP_LONGHANDS];
    const u16* l   = d->longs;
    size_t s       = b->n;
    if (sh == PROP_all)
        return false;
    switch (d->kind) {
    case SH_BOX4:
        put_box4(b, v);
        return true;
    case SH_PAIR:
        val_put(b, v[0]);
        if (!val_eq(v[0], v[1])) {
            buf_putc(b, ' ');
            val_put(b, v[1]);
        }
        return true;
    case SH_ANY:
        for (int i = 0; i < d->n; i++)
            if (!is_ini(l[i], v[i])) {
                sp(b, s);
                val_put(b, v[i]);
            }
        if (b->n == s)
            val_put(b, sh == PROP_columns || sh == PROP_column_rule ? v[0]
                       : sh == PROP_flex_flow || sh == PROP_text_wrap ||
                               sh == PROP_text_decoration || sh == PROP_text_emphasis
                           ? v[0]
                           : v[1]);
        return true;
    default:
        break;
    }
    switch (sh) {
    case PROP_border:
    case PROP_border_block:
    case PROP_border_inline:
        return put_border(sh, l, v, b);
    case PROP_border_radius:
        put_radii(b, v, 4);
        return true;
    case PROP_border_top_radius:
    case PROP_border_right_radius:
    case PROP_border_bottom_radius:
    case PROP_border_left_radius:
    case PROP_border_block_start_radius:
    case PROP_border_block_end_radius:
    case PROP_border_inline_start_radius:
    case PROP_border_inline_end_radius:
        put_radii(b, v, 2);
        return true;
    case PROP_corner_top:
    case PROP_corner_right:
    case PROP_corner_bottom:
    case PROP_corner_left:
    case PROP_corner_block_start:
    case PROP_corner_block_end:
    case PROP_corner_inline_start:
    case PROP_corner_inline_end:
    case PROP_corner:
        return put_corner(sh, l, v, b);
    case PROP_border_image: {
        bool sl = !is_ini(l[1], v[1]), wd = !is_ini(l[2], v[2]), os = !is_ini(l[3], v[3]);
        if (!is_ini(l[0], v[0]))
            val_put(b, v[0]);
        if (sl || wd || os) {
            sp(b, s);
            val_put(b, v[1]);
            if (wd || os) {
                buf_puts(b, S(" /"));
                if (wd) {
                    buf_putc(b, ' ');
                    val_put(b, v[2]);
                }
            }
            if (os) {
                buf_puts(b, S(" / "));
                val_put(b, v[3]);
            }
        }
        if (!is_ini(l[4], v[4])) {
            sp(b, s);
            val_put(b, v[4]);
        }
        if (b->n == s)
            buf_puts(b, S("none"));
        return true;
    }
    case PROP_background:
    case PROP_mask:
    case PROP_transition:
    case PROP_animation:
        return put_lists(sh, l, v, d->n, b);
    case PROP_background_position: {
        if (len_of(v[0]) != len_of(v[1]))
            return false;
        for (u32 i = 0; i < len_of(v[0]); i++) {
            if (i)
                buf_puts(b, S(", "));
            put_position(b, nth(v[0], i), nth(v[1], i));
        }
        return true;
    }
    case PROP_font: {
        for (int i = 7; i < d->n; i++)
            if (!is_ini(l[i], v[i]))
                return false;
        if (!is_ini(l[1], v[1]) && !val_kw(v[1], KW_small_caps))
            return false;
        if (v[3]->t != VT_KW)
            return false;
        for (int i = 0; i < 4; i++)
            if (!is_ini(l[i], v[i])) {
                sp(b, s);
                val_put(b, v[i]);
            }
        sp(b, s);
        val_put(b, v[4]);
        if (!is_ini(l[5], v[5])) {
            buf_puts(b, S(" / "));
            val_put(b, v[5]);
        }
        buf_putc(b, ' ');
        val_put(b, v[6]);
        return true;
    }
    case PROP_font_variant: {
        if (val_kw(v[0], KW_none)) {
            for (int i = 1; i < 7; i++)
                if (!is_ini(l[i], v[i]))
                    return false;
            buf_puts(b, S("none"));
            return true;
        }
        for (int i = 0; i < 7; i++)
            if (!is_ini(l[i], v[i])) {
                sp(b, s);
                val_put(b, v[i]);
            }
        if (b->n == s)
            buf_puts(b, S("normal"));
        return true;
    }
    case PROP_font_synthesis: {
        static const char* const nm[] = {"weight", "style", "small-caps", "position"};
        for (int i = 0; i < 4; i++)
            if (!val_kw(v[i], KW_none)) {
                sp(b, s);
                buf_puts(b, val_kw(v[i], KW_auto) ? str_c(nm[i]) : S("oblique-only"));
            }
        if (b->n == s)
            buf_puts(b, S("none"));
        return true;
    }
    case PROP_text_spacing:
        if (val_kw(v[0], KW_space_all) && val_kw(v[1], KW_no_autospace)) {
            buf_puts(b, S("none"));
            return true;
        }
        if (val_kw(v[0], KW_auto) && val_kw(v[1], KW_auto)) {
            buf_puts(b, S("auto"));
            return true;
        }
        if (val_kw(v[0], KW_auto) || val_kw(v[1], KW_auto))
            return false;
        for (int i = 0; i < 2; i++)
            if (!is_ini(l[i], v[i])) {
                sp(b, s);
                val_put(b, v[i]);
            }
        if (b->n == s)
            buf_puts(b, S("normal"));
        return true;
    case PROP_list_style:
        for (int i = 0; i < 3; i++)
            if (!is_ini(l[i], v[i])) {
                sp(b, s);
                val_put(b, v[i]);
            }
        if (b->n == s)
            val_put(b, v[0]);
        return true;
    case PROP_flex:
        val_put(b, v[0]);
        buf_putc(b, ' ');
        val_put(b, v[1]);
        buf_putc(b, ' ');
        val_put(b, v[2]);
        return true;
    case PROP_marker:
        if (!val_eq(v[0], v[1]) || !val_eq(v[0], v[2]))
            return false;
        val_put(b, v[0]);
        return true;
    case PROP_place_content:
    case PROP_place_items:
    case PROP_place_self:
        val_put(b, v[0]);
        if (!val_eq(v[0], v[1])) {
            buf_putc(b, ' ');
            val_put(b, v[1]);
        }
        return true;
    case PROP_grid_row:
    case PROP_grid_column:
        val_put(b, v[0]);
        if (is_custom_ident(v[0]) ? !val_eq(v[0], v[1]) : !val_kw(v[1], KW_auto)) {
            buf_puts(b, S(" / "));
            val_put(b, v[1]);
        }
        return true;
    case PROP_grid_area: {
        int n = 4;
#define OMIT(i, from) (is_custom_ident(v[from]) ? val_eq(v[from], v[i]) : val_kw(v[i], KW_auto))
        if (OMIT(3, 1)) {
            n = 3;
            if (OMIT(2, 0)) {
                n = 2;
                if (OMIT(1, 0))
                    n = 1;
            }
        }
        for (int i = 0; i < n; i++) {
            if (i)
                buf_puts(b, S(" / "));
            val_put(b, v[i]);
        }
        return true;
    }
    case PROP_grid_template:
        return put_grid_template(v[0], v[1], v[2], b);
    case PROP_grid_lanes:
        return put_grid_lanes(v[0], v[1], v[2], v[3], b);
    case PROP_grid: {
        bool ar = !is_ini(l[3], v[3]), ac = !is_ini(l[4], v[4]), fl = !is_ini(l[5], v[5]);
        if (!ar && !ac && !fl)
            return put_grid_template(v[0], v[1], v[2], b);
        if (v[2]->t == VT_LIST)
            return false;
        bool col   = v[5]->t == VT_SEQ && val_kw(v[5]->v[0], KW_column),
             dense = v[5]->t == VT_SEQ && v[5]->v[1];
        if (col) {
            if (ar || !val_kw(v[1], KW_none))
                return false;
            val_put(b, v[0]);
            buf_puts(b, dense ? S(" / auto-flow dense") : S(" / auto-flow"));
            if (ac) {
                buf_putc(b, ' ');
                val_put(b, v[4]);
            }
        } else {
            if (ac || !val_kw(v[0], KW_none))
                return false;
            buf_puts(b, dense ? S("auto-flow dense") : S("auto-flow"));
            if (ar) {
                buf_putc(b, ' ');
                val_put(b, v[3]);
            }
            buf_puts(b, S(" / "));
            val_put(b, v[1]);
        }
        return true;
    }
    case PROP_offset: {
        const bool path  = !is_ini(l[1], v[1]) || !is_ini(l[2], v[2]) || !is_ini(l[3], v[3]),
                   place = !is_ini(l[0], v[0]);
        if (place || !path)
            val_put(b, v[0]);
        if (path) {
            sp(b, s);
            val_put(b, v[1]);
        }
        for (int i = 2; i < 4; i++)
            if (!is_ini(l[i], v[i])) {
                buf_putc(b, ' ');
                val_put(b, v[i]);
            }
        if (!is_ini(l[4], v[4])) {
            buf_puts(b, S(" / "));
            val_put(b, v[4]);
        }
        return true;
    }
    case PROP_container:
        val_put(b, v[0]);
        if (!is_ini(l[1], v[1])) {
            buf_puts(b, S(" / "));
            val_put(b, v[1]);
        }
        return true;
    case PROP_text_box: {
        const bool edge = !is_ini(l[1], v[1]);
        if (is_ini(l[0], v[0]) && !edge) {
            buf_puts(b, S("normal"));
            return true;
        }
        if (!edge || !val_kw(v[0], KW_trim_both)) {
            val_put(b, v[0]);
            if (edge)
                buf_putc(b, ' ');
        }
        if (edge)
            val_put(b, v[1]);
        return true;
    }
    case PROP_line_clamp_:
        if (val_kw(v[2], KW_normal)) {
            if (!is_ini(l[0], v[0]) || !val_kw(v[1], KW_no_ellipsis))
                return false;
            buf_puts(b, S("none"));
            return true;
        }
        if (!val_kw(v[2], KW_collapse) && !val_kw(v[2], KW__webkit_legacy))
            return false;
        val_put(b, v[0]);
        if (!val_kw(v[1], KW_ellipsis)) {
            buf_putc(b, ' ');
            val_put(b, v[1]);
        }
        if (val_kw(v[2], KW__webkit_legacy))
            buf_puts(b, S(" -webkit-legacy"));
        return true;
    case PROP_white_space: {
        bool nowrap = val_kw(v[1], KW_nowrap);
        u16 c       = v[0]->kw;
        if (c == KW_collapse)
            buf_puts(b, nowrap ? S("nowrap") : S("normal"));
        else if (c == KW_preserve)
            buf_puts(b, nowrap ? S("pre") : S("pre-wrap"));
        else if (c == KW_preserve_breaks && !nowrap)
            buf_puts(b, S("pre-line"));
        else {
            val_put(b, v[0]);
            if (nowrap)
                buf_puts(b, S(" nowrap"));
        }
        return true;
    }
    default:
        return put_newer(sh, l, v, d->n, b);
    }
}

/**
 * Report whether an animation name reads as another part of the shorthand.
 * @param v (const Val*)
 * @return (bool)
 */
static bool ambiguous_name(const Val* v) {
    if (v->t != VT_IDENT)
        return false;
    u16 k                  = kw_id(val_str(v));
    static const u16 bad[] = {KW_auto,
                              KW_linear,
                              KW_ease,
                              KW_ease_in,
                              KW_ease_out,
                              KW_ease_in_out,
                              KW_step_start,
                              KW_step_end,
                              KW_infinite,
                              KW_normal,
                              KW_reverse,
                              KW_alternate,
                              KW_alternate_reverse,
                              KW_none,
                              KW_forwards,
                              KW_backwards,
                              KW_both,
                              KW_running,
                              KW_paused};
    for (size_t i = 0; k && i < ARRAY_LEN(bad); i++)
        if (bad[i] == k)
            return true;
    return false;
}

/**
 * Would slot j of the animation shorthand accept the name? Then the slot must be printed to keep
 * the name out of it.
 * @param name (const Val*)
 * @param j (int)
 * @return (bool)
 */
static bool ambiguous_with(const Val* name, int j) {
    Tok t   = {.type = TK_IDENT, .kw = kw_id(val_str(name)), .s = val_str(name)};
    Arena a = {0};
    PS p    = {.t = &t, .n = 1, .a = &a};
    const Val* v;
    bool r = grammar_match(prop_grammar(longs_animation[j]), &p, &v);
    arena_free(&a);
    return r;
}

/**
 * Append a value and, unless the text since `from` is empty, a space before it.
 * @param b (Buf*)
 * @param from (size_t)
 * @param v (const Val*)
 * @return (void)
 */
static void put_after(Buf* b, size_t from, const Val* v) {
    sp(b, from);
    val_put(b, v);
}

/**
 * Append one transition without its initial values; the duration stays when a delay follows.
 * @param b (Buf*)
 * @param x (const Val* const*)
 * @param def (const bool*)
 * @return (void)
 */
static void put_transition_layer(Buf* b, const Val* const* x, const bool* def) {
    size_t s = b->n;
    for (int j = 0; j < 5; j++)
        if (!def[j] || (j == 1 && !def[3]))
            put_after(b, s, x[j]);
    if (b->n == s)
        put_after(b, s, x[0]);
}

/**
 * Append the parts of an item, the first one always and the others where they say something.
 * @param b (Buf*)
 * @param x (const Val* const*)
 * @param def (const bool*)
 * @param n (int)
 * @return (void)
 */
static void put_leading(Buf* b, const Val* const* x, const bool* def, int n) {
    val_put(b, x[0]);
    for (int i = 1; i < n; i++)
        if (!def[i]) {
            buf_putc(b, ' ');
            val_put(b, x[i]);
        }
}

/**
 * Append one animation without its initial values, but with those that its name could be read as.
 * @param b (Buf*)
 * @param x (const Val* const*)
 * @param def (const bool*)
 * @return (void)
 */
static void put_animation_layer(Buf* b, const Val* const* x, const bool* def) {
    size_t s = b->n;
    bool amb = ambiguous_name(x[7]);
    if (!def[0] || !def[2])
        put_after(b, s, x[0]);
    for (int j = 1; j < 7; j++)
        if (!def[j] || (amb && j != 2 && ambiguous_with(x[7], j)))
            put_after(b, s, x[j]);
    if (!def[7] || b->n == s)
        put_after(b, s, x[7]);
}

/**
 * Append origin and clip of a layer, as one value where that sets both.
 * @param b (Buf*)
 * @param s (size_t)
 * @param org (const Val*)
 * @param clip (const Val*)
 * @param org_def (bool)
 * @return (void)
 */
static void put_layer_boxes(Buf* b, size_t s, const Val* org, const Val* clip, bool org_def) {
    if (val_eq(org, clip)) {
        put_after(b, s, org);
        return;
    }
    if (!org_def || !(clip->t == VT_SEQ || val_kw(clip, KW_no_clip)))
        put_after(b, s, org);
    put_after(b, s, clip);
}

/**
 * Append one background or mask layer; `color` is that of the last background layer, else NULL.
 * @param b (Buf*)
 * @param x (const Val* const*)
 * @param def (const bool*)
 * @param bg (bool)
 * @param color (const Val*)
 * @return (void)
 */
static void put_image_layer(Buf* b, const Val* const* x, const bool* def, bool bg,
                            const Val* color) {
    size_t s = b->n;
    int size = bg ? 3 : 2, rep = bg ? 4 : 3, org = bg ? 6 : 4, clip = bg ? 7 : 5;
    if (!def[0])
        put_after(b, s, x[0]);
    if (!def[1] || (bg && !def[2]) || !def[size]) {
        sp(b, s);
        if (bg)
            put_position(b, x[1], x[2]);
        else
            val_put(b, x[1]);
        if (!def[size]) {
            buf_puts(b, S(" / "));
            val_put(b, x[size]);
        }
    }
    if (!def[rep])
        put_after(b, s, x[rep]);
    if (bg && !def[5])
        put_after(b, s, x[5]);
    if (!def[org] || !def[clip])
        put_layer_boxes(b, s, x[org], x[clip], def[org]);
    for (int j = 6; !bg && j < 8; j++)
        if (!def[j])
            put_after(b, s, x[j]);
    if (color && !is_ini(PROP_background_color, color))
        put_after(b, s, color);
    if (b->n == s)
        buf_puts(b, S("none"));
}

/**
 * Append a layered shorthand from its longhands; false when their lists do not line up.
 * @param sh (int)
 * @param v (const Val* const*)
 * @param nl (int)
 * @param b (Buf*)
 * @return (bool)
 */
static bool put_layers(int sh, const Val* const* v, int nl, Buf* b) {
    int lists = sh == PROP_background ? 8 : nl;
    if (sh == PROP_transition && val_kw(v[0], KW_none)) {
        for (int i = 1; i < nl; i++)
            if (len_of(v[i]) != 1 || !val_eq(nth(v[i], 0), layer_ini(longs_transition[i])))
                return false;
        buf_puts(b, S("none"));
        return true;
    }
    if (!same_len(v, lists))
        return false;
    const u16* l;
    shorthand_longhands(sh, &l);
    u32 n = len_of(v[0]);
    for (u32 i = 0; i < n; i++) {
        if (i)
            buf_puts(b, S(", "));
        const Val* x[12];
        bool def[12];
        for (int j = 0; j < lists; j++) {
            x[j]   = nth(v[j], i);
            def[j] = val_eq(x[j], layer_ini(l[j]));
        }
        bool bg = sh == PROP_background;
        if (sh == PROP_transition)
            put_transition_layer(b, x, def);
        else if (sh == PROP_animation)
            put_animation_layer(b, x, def);
        else if (sh == PROP_animation_range || sh == PROP_scroll_timeline ||
                 sh == PROP_view_timeline)
            put_leading(b, x, def, lists);
        else
            put_image_layer(b, x, def, bg, bg && i + 1 == n ? v[8] : NULL);
    }
    return true;
}

void value_init(void);

/**
 * Prepare keywords, grammars and initial values; every entry point calls it, only once.
 * @return (void)
 */
void css_init(void) {
    static bool done;
    if (done)
        return;
    done = true;
    value_init();
    for (size_t i = 0; i < ARRAY_LEN(kw_alias); i++)
        alias_seen.slot[kw_alias[i].from & 255] = 1;
    alias_seen.slot[KW_overlay & 255] = alias_seen.slot[KW_always & 255] = 1;
    for (int i = 0; i < PROP_COUNT + (int)ARRAY_LEN(aliases); i++) {
        u32 h = name_hash(name_at(i));
        while (names.slot[h])
            h = (h + 1) & 2047;
        names.slot[h] = (u16)(i + 1);
    }
    for (int i = 0; i < PROP_FIRST_LOGICAL; i++) {
        if (css_props[i].kind == PK_ENUM && strstr(css_props[i].grammar, " "))
            panic("css: enum grammar of %s must be plain keywords", css_props[i].name);
        grammars[i] = grammar_compile(str_c(css_props[i].grammar));
    }
    for (int i = 0; i < PROP_LONGHANDS; i++) {
        if (i >= PROP_FIRST_LOGICAL) {
            css_initial_val[i] = css_initial_val[logicals[i - PROP_FIRST_LOGICAL].group];
            continue;
        }
        Toks t = {0};
        toks_collect(str_c(css_props[i].initial), &props_arena, false, &t);
        PS p = {.t = t.p, .n = (int)t.n, .a = &props_arena, .src = css_props[i].initial};
        DeclOut o;
        if (!prop_parse(i, &p, &o))
            panic("css: bad initial value of %s", css_props[i].name);
        css_initial_val[i] = o.v;
        vec_free(&t);
    }
    grammar_compile_rules();
    decls_init();
    if (!kw_id(S("auto-flow")))
        grammar_compile(S("auto-flow"));
}
