#include "engine.h"
#include <math.h>

typedef enum {
    AREA_X,
    AREA_Y,
    AREA_BLOCK,
    AREA_INLINE,
    AREA_SELF_BLOCK,
    AREA_SELF_INLINE,
    AREA_FLOW,
    AREA_SELF,
    AREA_ANY
} AreaAxis;

typedef struct AreaWord {
    const char* name;
    u8 axis, by;
    bool end, span;
} AreaWord;

#define AREA_SIDES(name, axis, by)                                                                 \
    {name "start", axis, by, false, false}, {name "end", axis, by, true, false},                   \
        {"span-" name "start", axis, by, false, true}, {                                           \
        "span-" name "end", axis, by, true, true                                                   \
    }
static const AreaWord area_words[] = {{"left", AREA_X, 0, false, false},
                                      {"right", AREA_X, 0, true, false},
                                      {"span-left", AREA_X, 0, false, true},
                                      {"span-right", AREA_X, 0, true, true},
                                      {"top", AREA_Y, 0, false, false},
                                      {"bottom", AREA_Y, 0, true, false},
                                      {"span-top", AREA_Y, 0, false, true},
                                      {"span-bottom", AREA_Y, 0, true, true},
                                      AREA_SIDES("x-", AREA_X, 1),
                                      AREA_SIDES("y-", AREA_Y, 1),
                                      AREA_SIDES("self-x-", AREA_X, 2),
                                      AREA_SIDES("self-y-", AREA_Y, 2),
                                      AREA_SIDES("block-", AREA_BLOCK, 1),
                                      AREA_SIDES("inline-", AREA_INLINE, 1),
                                      AREA_SIDES("self-block-", AREA_SELF_BLOCK, 2),
                                      AREA_SIDES("self-inline-", AREA_SELF_INLINE, 2),
                                      AREA_SIDES("", AREA_FLOW, 1),
                                      AREA_SIDES("self-", AREA_SELF, 2),
                                      {"center", AREA_ANY, 0, false, false},
                                      {"span-all", AREA_ANY, 0, false, true}};

/**
 * Find a word of position-area.
 * @param s (Str)
 * @return (const AreaWord*) NULL: it is none
 */
static const AreaWord* area_word(Str s) {
    for (size_t i = 0; i < ARRAY_LEN(area_words); i++)
        if (str_ieq(s, str_c(area_words[i].name)))
            return &area_words[i];
    return NULL;
}

/**
 * Return the word for the same side on another axis.
 * @param w (const AreaWord*)
 * @param axis (AreaAxis)
 * @return (const AreaWord*)
 */
static const AreaWord* area_on(const AreaWord* w, AreaAxis axis) {
    for (size_t i = 0; i < ARRAY_LEN(area_words); i++)
        if (area_words[i].axis == axis && area_words[i].end == w->end &&
            area_words[i].span == w->span)
            return &area_words[i];
    return w;
}

/**
 * Tell whether two words can stand together, in either order.
 * @param a (const AreaWord*)
 * @param b (const AreaWord*)
 * @return (bool)
 */
static bool area_pair(const AreaWord* a, const AreaWord* b) {
    if (a->axis == AREA_ANY || b->axis == AREA_ANY)
        return true;
    if (a->axis >= AREA_FLOW || b->axis >= AREA_FLOW)
        return a->axis == b->axis;
    return a->axis / 2 == b->axis / 2 && a->axis != b->axis;
}

/**
 * Tell whether a word comes first by itself, whatever was written.
 * @param w (const AreaWord*)
 * @return (bool)
 */
static bool area_first(const AreaWord* w) { return w->axis < AREA_FLOW && !(w->axis & 1); }

/**
 * Make the value of one or two words, the shortest way to write them.
 * @param a (Arena*)
 * @param one (const AreaWord*)
 * @param two (const AreaWord*) or NULL
 * @return (const Val*)
 */
static const Val* area_val(Arena* a, const AreaWord* one, const AreaWord* two) {
    const AreaWord* w[2] = {one, two};
    if (two && (area_first(two) || (one->axis < AREA_FLOW && !area_first(one)))) {
        w[0] = two;
        w[1] = one;
    }
    const AreaWord* all = area_word(S("span-all"));
    if (two && w[0] == all && w[1]->axis < AREA_FLOW)
        w[0] = w[1];
    if (two && (w[0] == w[1] || (w[1] == all && w[0]->axis < AREA_FLOW)))
        two = NULL;
    const Val* v[2];
    for (int i = 0; i < (two ? 2 : 1); i++) {
        Val* x = arena_new(a, Val);
        *x     = (Val){.t = VT_IDENT, .s = w[i]->name, .n = (u32)strlen(w[i]->name)};
        v[i]   = x;
    }
    return two ? val_new_list(a, VT_LIST, 0, v, 2) : v[0];
}

/**
 * Parse a <position-area>.
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
bool css_parse_area(PS* p, const Val** out) {
    const Tok* t        = ps_peek(p);
    const AreaWord* one = t && t->type == TK_IDENT ? area_word(t->s) : NULL;
    if (!one)
        return false;
    p->i++;
    t                   = ps_peek(p);
    const AreaWord* two = t && t->type == TK_IDENT ? area_word(t->s) : NULL;
    if (two && (!area_pair(one, two) || (one == two && one->axis < AREA_FLOW)))
        return false;
    p->i += two != NULL;
    *out = area_val(p->a, one, two);
    return true;
}

/**
 * Split a text at its first space.
 * @param s (Str*) becomes what is behind it
 * @return (Str) what is before it
 */
static Str next_word(Str* s) {
    const ptrdiff_t at = str_find_ch(*s, ' ');
    const Str w        = at < 0 ? *s : str_sub(*s, 0, (size_t)at);
    *s                 = at < 0 ? (Str){0} : str_sub(*s, (size_t)at + 1, s->n);
    return w;
}

/**
 * Return the computed value of a position-area: pairs of flow-relative words in their short form.
 * @param v (const Val*)
 * @param a (Arena*)
 * @return (const Val*)
 */
const Val* css_area_computed(const Val* v, Arena* a) {
    if (v->t != VT_LIST)
        return v;
    const AreaWord *w[2] = {area_word(val_str(v->v[0])), area_word(val_str(v->v[1]))},
                   *all  = area_word(S("span-all"));
    for (int i = 0; i < 2; i++) {
        const bool alone = w[1 - i] == all, self = w[i]->by == 2;
        if (w[i]->axis >= AREA_FLOW && w[i]->axis < AREA_ANY && alone)
            return area_val(a, area_on(w[i], (AreaAxis)((self ? AREA_SELF_BLOCK : AREA_BLOCK) + i)),
                            NULL);
    }
    for (int i = 0; i < 2; i++)
        if (w[i]->axis >= AREA_BLOCK && w[i]->axis < AREA_FLOW)
            w[i] = area_on(w[i], w[i]->by == 2 ? AREA_SELF : AREA_FLOW);
    return area_val(a, w[0], w[1]);
}

/**
 * Return the physical side that starts or ends the block or inline axis.
 * @param f (AreaFlow)
 * @param inline_axis (bool)
 * @param end (bool)
 * @return (int) SIDE_*
 */
int css_flow_side(AreaFlow f, bool inline_axis, bool end) {
    int side;
    if (!inline_axis)
        side = !f.wm ? SIDE_TOP : f.wm & 1 ? SIDE_RIGHT : SIDE_LEFT;
    else if (!f.wm)
        side = f.rtl ? SIDE_RIGHT : SIDE_LEFT;
    else
        side = f.rtl != (f.wm == 4) ? SIDE_BOTTOM : SIDE_TOP;
    return end ? (side + 2) & 3 : side;
}

/**
 * Return the physical side a word of position-area names.
 * @param w (const AreaWord*)
 * @param second (bool) it is the second word
 * @param f (AreaFlow) whose directions count
 * @return (int) SIDE_*
 */
static int area_side(const AreaWord* w, bool second, AreaFlow f) {
    if (w->axis == AREA_X || w->axis == AREA_Y) {
        if (!w->by)
            return w->axis == AREA_X ? (w->end ? SIDE_RIGHT : SIDE_LEFT)
                                     : (w->end ? SIDE_BOTTOM : SIDE_TOP);
        return css_flow_side(f, (w->axis == AREA_X) == !f.wm, w->end);
    }
    const bool in =
        w->axis == AREA_INLINE || w->axis == AREA_SELF_INLINE || (w->axis >= AREA_FLOW && second);
    return css_flow_side(f, in, w->end);
}

/**
 * Work out which cells of the grid around an anchor a computed position-area names.
 * @param text (Str)
 * @param cb (AreaFlow) of the containing block
 * @param self (AreaFlow) of the box
 * @param out (AreaCells*)
 * @return (bool) false: none
 */
bool css_area_cells(Str text, AreaFlow cb, AreaFlow self, AreaCells* out) {
    const AreaWord *one = area_word(next_word(&text)), *two = text.n ? area_word(text) : NULL;
    if (!one)
        return false;
    *out = (AreaCells){{0, 0}, {2, 2}};
    if (!two && one->axis >= AREA_FLOW)
        two = one;
    const AreaWord* w[2] = {one, two};
    int taken            = -1;
    for (int i = 0; i < 2; i++) {
        if (!w[i] || w[i]->axis == AREA_ANY)
            continue;
        const int side = area_side(w[i], i, w[i]->by == 2 ? self : cb), axis = !(side & 1);
        const bool high = side == SIDE_RIGHT || side == SIDE_BOTTOM;
        out->lo[axis]   = high ? w[i]->span ? 1 : 2 : 0;
        out->hi[axis]   = high ? 2 : w[i]->span ? 1 : 0;
        taken           = axis;
    }
    for (int i = 0; i < 2; i++)
        if (w[i] && w[i]->axis == AREA_ANY && !w[i]->span) {
            const int axis = taken >= 0 ? 1 - taken : i;
            out->lo[axis] = out->hi[axis] = 1;
        }
    if (taken < 0 && one != two) {
        const int block  = !(css_flow_side(cb, false, false) & 1);
        const bool first = !one->span;
        out->lo[block] = out->hi[block] = first ? 1 : 0;
        out->hi[block]                  = first ? 1 : 2;
        out->lo[!block]                 = first ? 0 : 1;
        out->hi[!block]                 = first ? 2 : 1;
    }
    return true;
}

static const char* const tactics[] = {"flip-block", "flip-inline", "flip-start", "flip-x",
                                      "flip-y"};

/**
 * Return the number of a <try-tactic>, or -1.
 * @param s (Str)
 * @return (int)
 */
static int tactic(Str s) {
    for (int i = 0; i < (int)ARRAY_LEN(tactics); i++)
        if (str_ieq(s, str_c(tactics[i])))
            return i;
    return -1;
}

/**
 * Parse one option of position-try-fallbacks: a name and tactics, or a position-area.
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
bool css_parse_try(PS* p, const Val** out) {
    if (css_parse_area(p, out))
        return true;
    const Val *v[TRY_TACTICS + 1], *name = NULL;
    int n    = 1;
    u32 seen = 0;
    for (const Tok* t; (t = ps_peek(p)) && t->type == TK_IDENT; p->i++) {
        const int at = tactic(t->s);
        if (at >= 0 ? seen >> at & 1 || (name && seen >> TRY_TACTICS)
                    : name || !str_starts(t->s, S("--")))
            return false;
        const Str s = at >= 0 ? str_c(tactics[at]) : t->s;
        Val* x      = arena_new(p->a, Val);
        *x          = (Val){.t = VT_IDENT, .s = s.p, .n = (u32)s.n};
        if (at >= 0) {
            seen |= 1u << at;
            v[n++] = x;
        } else {
            name = x;
            seen |= n > 1 ? 1u << TRY_TACTICS : 0;
        }
    }
    v[0] = name;
    if (name || n > 1)
        *out = val_new_list(p->a, VT_LIST, 0, name ? v : v + 1, name ? n : n - 1);
    return name || n > 1;
}

/**
 * Take the options of a computed position-try-fallbacks apart.
 * @param text (Str)
 * @param out (PositionTry*)
 * @param cap (int)
 * @return (int) how many there are, at most cap
 */
int css_position_tries(Str text, PositionTry* out, int cap) {
    int n = 0;
    while (text.n && n < cap && !str_eq(text, S("none"))) {
        const ptrdiff_t comma = str_find_ch(text, ',');
        Str one               = comma < 0 ? text : str_sub(text, 0, (size_t)comma);
        text          = comma < 0 ? (Str){0} : str_trim(str_sub(text, (size_t)comma + 1, text.n));
        PositionTry t = {.area = one};
        while (one.n) {
            const Str w  = next_word(&one);
            const int at = tactic(w);
            if (at >= 0 && t.ntactics < TRY_TACTICS)
                t.tactics[t.ntactics++] = (u8)at;
            else if (str_starts(w, S("--")))
                t.name = w;
            else
                continue;
            t.area = (Str){0};
        }
        out[n++] = t;
    }
    return n;
}

/**
 * Compute the style an element has with the declarations of a @position-try rule.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int) PSEUDO_*, or -1 for the element
 * @param name (Str) as CSS writes it
 * @return (ComputedStyle*) a new reference; NULL: there is no such rule
 */
ComputedStyle* style_of_try(StyleEngine* se, Element* e, int pseudo, Str name) {
    const TreeStyles* trees[2] = {tree_at(se, host_of(node_root(&e->n))), se->tree};
    const Rule* rule           = NULL;
    for (int t = 0; t < 2 && !rule; t++)
        for (size_t i = trees[t] && trees[t]->ix ? trees[t]->ix->tries.n : 0; i-- > 0 && !rule;)
            if (str_eq(atom_str(trees[t]->ix->tries.p[i].rule->name), name))
                rule = trees[t]->ix->tries.p[i].rule;
    return rule ? engine_style_with(se, e, pseudo, rule->decls) : NULL;
}

/**
 * Return a number that is another one whenever @position-try rules may have changed.
 * @param se (const StyleEngine*)
 * @return (u32)
 */
u32 style_tries_version(const StyleEngine* se) { return se->tries_version; }

typedef struct Asked {
    AnchorAsk ask;
    void* ud;
} Asked;

/**
 * Pass a question of a calculation on to layout; the CalcEnv.anchor of len_with_anchors().
 * @param ud (void*)
 * @param c (const CalcNode*)
 * @param px (f64*)
 * @return (bool)
 */
static bool pass_on(void* ud, const CalcNode* c, f64* px) {
    static const u16 sides[] = {KW_inside,     KW_outside,  KW_left,   KW_right,
                                KW_top,        KW_bottom,   KW_start,  KW_end,
                                KW_self_start, KW_self_end, KW_center, 0},
                     dims[]  = {KW_width,      KW_height,      KW_block, KW_inline,
                                KW_self_block, KW_self_inline, 0};
    const Asked* a           = ud;
    AnchorQuery q            = {.size = c->op == CO_ANCHOR_SIZE, .name = (Atom)c->v};
    const u16* of            = q.size ? dims : sides;
    while (of[q.side] && of[q.side] != c->kw)
        q.side++;
    if (!q.size && !c->kw)
        q.pct = c->k[0]->op == CO_LEAF ? (f32)c->k[0]->v : (f32)c->k[0]->k[0]->v;
    f32 got;
    if (!a->ask(a->ud, &q, &got))
        return false;
    *px = (f64)got;
    return true;
}

/**
 * Tell whether a length asks for an anchor.
 * @param l (Len)
 * @return (bool)
 */
bool len_has_anchor(Len l) { return l.calc && calc_has_anchor(l.calc); }

/**
 * Resolve a length with anchor functions.
 * @param l (Len)
 * @param basis (f32) what percentages refer to
 * @param ask (AnchorAsk) false: there is no such anchor, or not on this axis
 * @param ud (void*)
 * @param px (f32*)
 * @return (bool) false: invalid, the property is as if it were not set
 */
bool len_with_anchors(Len l, f32 basis, AnchorAsk ask, void* ud, f32* px) {
    Asked a     = {ask, ud};
    CalcEnv env = {.ud = &a, .has_basis = true, .basis = (f64)basis, .anchor = pass_on};
    f64 v;
    if (!calc_eval(l.calc, &env, &v))
        return false;
    *px = isnan(v) ? 0 : (f32)CLAMP(v, -33554428.0, 33554428.0);
    return true;
}
