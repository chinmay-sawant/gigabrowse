#include "css_int.h"
#include "engine.h"
#include "syntax.h"

static const char* const box_names[PAGE_BOXES] = {
    "top-left-corner",     "top-left",     "top-center",    "top-right",
    "top-right-corner",    "right-top",    "right-middle",  "right-bottom",
    "bottom-right-corner", "bottom-right", "bottom-center", "bottom-left",
    "bottom-left-corner",  "left-bottom",  "left-middle",   "left-top"};

/**
 * Return which box in the margins an at-rule in @page is for, -1: none.
 * @param name (Str)
 * @return (int)
 */
int css_page_box(Str name) {
    for (int i = 0; i < PAGE_BOXES; i++)
        if (str_ieq(name, str_c(box_names[i])))
            return i;
    return -1;
}

/**
 * Tell whether one selector of a page rule is that of a page.
 * @param s (Str) as page_selector() of sheet.c writes it
 * @param q (const PageQuery*)
 * @param spec (u32*) gets its specificity
 * @return (bool)
 */
static bool selects(Str s, const PageQuery* q, u32* spec) {
    ptrdiff_t at   = str_find_ch(s, ':');
    const Str name = at < 0 ? s : str_sub(s, 0, (size_t)at);
    *spec          = name.n ? 1u << 20 : 0;
    if (name.n && (!q->name || !str_eq(name, atom_str(q->name))))
        return false;
    while (at >= 0) {
        s              = str_sub(s, (size_t)at + 1, s.n);
        at             = str_find_ch(s, ':');
        const Str kind = at < 0 ? s : str_sub(s, 0, (size_t)at);
        const bool one = str_eq(kind, S("first")), blank = str_eq(kind, S("blank"));
        if (one ? !q->first : blank ? !q->blank : q->left != str_eq(kind, S("left")))
            return false;
        *spec += one || blank ? 1u << 10 : 1;
    }
    return true;
}

/**
 * Tell whether a page rule is for a page, and with which specificity.
 * @param r (const Rule*)
 * @param q (const PageQuery*)
 * @param spec (u32*)
 * @return (bool)
 */
static bool applies(const Rule* r, const PageQuery* q, u32* spec) {
    Str rest = r->prelude;
    bool any = !rest.n;
    *spec    = 0;
    while (rest.n) {
        const ptrdiff_t at = str_find(rest, S(", "));
        const Str one      = at < 0 ? rest : str_sub(rest, 0, (size_t)at);
        u32 v;
        if (selects(one, q, &v)) {
            *spec = MAX(*spec, v);
            any   = true;
        }
        rest = at < 0 ? S("") : str_sub(rest, (size_t)at + 2, rest.n);
    }
    return any;
}

typedef VEC(Match) Matches;

/**
 * Add the declarations of a rule in their place.
 * @param m (Matches*)
 * @param d (const Decls*)
 * @param layer (u16)
 * @param spec (u32)
 * @return (void)
 */
static void add(Matches* m, const Decls* d, u16 layer, u32 spec) {
    const Match x = {.k1 = (u64)LV_AUTHOR << 55 | (u64)layer << 30 | spec, .k2 = m->n, .d = d};
    size_t i      = m->n;
    vec_push(m, x);
    for (; i && m->p[i - 1].k1 > x.k1; i--)
        m->p[i] = m->p[i - 1];
    m->p[i] = x;
}

/**
 * Return the value of a descriptor from the rule that wins, NULL: nowhere.
 * @param m (const Matches*)
 * @param name (Str)
 * @return (const Val*)
 */
static const Val* desc_of(const Matches* m, Str name) {
    const Atom a   = atom(name);
    const Val* out = NULL;
    for (int strong = 0; strong < 2; strong++)
        for (size_t i = 0; i < m->n; i++) {
            const Decl* d = decls_find(m->p[i].d, PROP_CUSTOM, a);
            if (d && d->important == strong)
                out = d->v;
        }
    return out;
}

/**
 * Work out lengths as a page has them.
 * @param se (StyleEngine*)
 * @param root (const ComputedStyle*)
 * @param w (const Val*)
 * @param h (const Val*)
 * @param out (PageStyle*) gets w and h
 * @return (void)
 */
static void lengths(StyleEngine* se, const ComputedStyle* root, const Val* w, const Val* h,
                    PageStyle* out) {
    Arena a  = {0};
    Decls* d = decls_new(&a, S(""), 0);
    vec_push(&d->d, (Decl){.prop = PROP_width, .v = w});
    vec_push(&d->d, (Decl){.prop = PROP_height, .v = h});
    vec_push(&d->d, (Decl){.prop = PROP_box_sizing, .v = val_new_kw(&a, KW_content_box)});
    decls_finish(d);
    Match all[] = {{.k1 = (u64)LV_AUTHOR << 55 | (u64)255 << 47, .d = d}};
    ComputedStyle* cs =
        engine_cascade(se, doc_element(se->doc), -1, all, 1, root, true, NULL, NULL);
    if (cs->width.kind == LEN_PX && cs->height.kind == LEN_PX) {
        out->w = cs->width.v;
        out->h = cs->height.v;
    }
    style_unref(cs);
    decls_free(d);
    arena_free(&a);
}

/**
 * Read `size`: lengths, or the name of a size of paper and how it lies.
 * @param se (StyleEngine*)
 * @param m (Matches*)
 * @param root (const ComputedStyle*)
 * @param out (PageStyle*)
 * @return (void)
 */
static void read_size(StyleEngine* se, Matches* m, const ComputedStyle* root, PageStyle* out) {
    static const struct {
        const char* name;
        f32 w, h;
    } paper[] = {{"a5", 559.37f, 793.70f},      {"a4", 793.70f, 1122.52f},
                 {"a3", 1122.52f, 1587.40f},    {"b5", 665.20f, 944.88f},
                 {"b4", 944.88f, 1334.17f},     {"jis-b5", 687.87f, 971.34f},
                 {"jis-b4", 971.34f, 1375.75f}, {"letter", 816, 1056},
                 {"legal", 816, 1344},          {"ledger", 1056, 1632}};

    const Val* v = desc_of(m, S("size"));
    if (!v)
        return;
    const Val* const* part = VT_IS_LIST(v->t) && v->t != VT_FN ? v->v : &v;
    const int n            = part == &v ? 1 : (int)v->n;
    const Val* len[2]      = {NULL, NULL};
    int nlen               = 0;
    for (int i = 0; i < n; i++) {
        if (!part[i])
            continue;
        if (part[i]->t != VT_KW) {
            if (nlen < 2)
                len[nlen++] = part[i];
            continue;
        }
        const Str kw = kw_str(part[i]->kw);
        if (str_eq(kw, S("portrait")) || str_eq(kw, S("landscape")))
            out->lies = kw.p[0] == 'p' ? PAGE_PORTRAIT : PAGE_LANDSCAPE;
        for (size_t k = 0; k < ARRAY_LEN(paper); k++)
            if (str_eq(kw, str_c(paper[k].name))) {
                out->w = paper[k].w;
                out->h = paper[k].h;
            }
    }
    if (nlen)
        lengths(se, root, len[0], len[nlen - 1], out);
    if (out->w > 0 && out->lies == PAGE_LANDSCAPE) {
        const f32 w = out->w;
        out->w      = out->h;
        out->h      = w;
    }
}

/**
 * Tell which margins of a page the rules speak of.
 * @param m (const Matches*)
 * @return (u8) a bit for each side
 */
static u8 margins_said(const Matches* m) {
    static const u16 side[4] = {PROP_margin_top, PROP_margin_right, PROP_margin_bottom,
                                PROP_margin_left};
    u8 out                   = 0;
    for (size_t i = 0; i < m->n; i++)
        for (int k = 0; k < 4; k++)
            if (decls_find(m->p[i].d, side[k], 0))
                out |= (u8)(1 << k);
    return out;
}

/**
 * Work out the style of a box in the margins. Text stands where css-page-3 6.4 puts it: at the
 * outer ends of an edge, in its middle, and in the corners close to the page area.
 * @param se (StyleEngine*)
 * @param b (int)
 * @param m (Matches*) its rules
 * @param page (const ComputedStyle*)
 * @return (ComputedStyle*) NULL: it is not made
 */
static ComputedStyle* margin_box(StyleEngine* se, int b, Matches* m, const ComputedStyle* page) {
    static const u16 across[PAGE_BOXES] = {
        KW_right, KW_left,  KW_center, KW_right, KW_left,  KW_center, KW_center, KW_center,
        KW_left,  KW_right, KW_center, KW_left,  KW_right, KW_center, KW_center, KW_center};
    static const u16 down[PAGE_BOXES] = {
        [5] = KW_top, [7] = KW_bottom, [13] = KW_bottom, [15] = KW_top};

    Arena a  = {0};
    Decls* d = decls_new(&a, S(""), 0);
    vec_push(&d->d, (Decl){.prop = PROP_text_align, .v = val_new_kw(&a, across[b])});
    vec_push(&d->d, (Decl){.prop = PROP_vertical_align,
                           .v    = val_new_kw(&a, down[b] ? down[b] : KW_middle)});
    decls_finish(d);
    vec_insert(m, 0, ((Match){.k1 = (u64)LV_UA << 55, .d = d}));
    ComputedStyle* cs =
        engine_cascade(se, doc_element(se->doc), -1, m->p, m->n, page, true, NULL, NULL);
    decls_free(d);
    arena_free(&a);
    if (cs->content.n && !cs->content.none)
        return cs;
    style_unref(cs);
    return NULL;
}

/**
 * Work out the style of a page from the @page rules of the document.
 * @param se (StyleEngine*)
 * @param q (const PageQuery*)
 * @param out (PageStyle*) free it with style_page_free()
 * @return (void)
 */
void style_page(StyleEngine* se, const PageQuery* q, PageStyle* out) {
    Element* html             = doc_element(se->doc);
    const ComputedStyle* root = html ? style_of(se, html) : NULL;
    const RuleIndex* ix       = se->tree ? se->tree->ix : NULL;
    Matches m = {0}, box[PAGE_BOXES] = {0};
    *out = (PageStyle){0};
    if (!html)
        return;
    for (size_t i = 0; ix && i < ix->pages.n; i++) {
        const NamedRule* n = &ix->pages.p[i];
        u32 spec;
        if (!applies(n->rule, q, &spec))
            continue;
        add(&m, n->rule->decls, n->layer, spec);
        for (size_t k = 0; k < n->rule->kids.n; k++) {
            const Rule* r = n->rule->kids.p[k];
            const int b   = css_page_box(atom_str(r->name));
            if (b >= 0 && r->decls)
                add(&box[b], r->decls, n->layer, spec);
        }
    }
    out->cs      = engine_cascade(se, html, -1, m.p, m.n, root, true, NULL, NULL);
    out->margins = margins_said(&m);
    read_size(se, &m, root, out);
    const Val* turn = desc_of(&m, S("page-orientation"));
    if (turn && turn->t == VT_KW)
        out->turn = str_eq(kw_str(turn->kw), S("rotate-left"))    ? 270
                    : str_eq(kw_str(turn->kw), S("rotate-right")) ? 90
                                                                  : 0;
    for (int i = 0; i < PAGE_BOXES; i++) {
        if (box[i].n)
            out->boxes[i] = margin_box(se, i, &box[i], out->cs);
        vec_free(&box[i]);
    }
    vec_free(&m);
}

/**
 * Free what a page's style holds.
 * @param p (PageStyle*)
 * @return (void)
 */
void style_page_free(PageStyle* p) {
    if (p->cs)
        style_unref(p->cs);
    for (int i = 0; i < PAGE_BOXES; i++)
        if (p->boxes[i])
            style_unref(p->boxes[i]);
    *p = (PageStyle){0};
}

/**
 * Return the style of a box that is no element, with initial values where nothing is inherited.
 * @param se (StyleEngine*)
 * @param parent (const ComputedStyle*)
 * @return (ComputedStyle*) owned by the caller, who may change it
 */
ComputedStyle* style_blank(StyleEngine* se, const ComputedStyle* parent) {
    return engine_cascade(se, doc_element(se->doc), -1, NULL, 0, parent, true, NULL, NULL);
}
