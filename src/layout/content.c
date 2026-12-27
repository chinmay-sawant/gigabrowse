#include "internal.h"
#include "image.h"
#include "unicode.h"

enum { MARKER_ITEM = 0xFFFF };

/**
 * Append an empty box for generated text of this GEN_* kind to a box.
 * @param L (Layout*)
 * @param into (LBox*)
 * @param e (Element*)
 * @param gen (u8)
 * @return (LBox*)
 */
static LBox* gen_box(Layout* L, LBox* into, Element* e, u8 gen) {
    LBox* t        = ly_box_new(L, BOX_TEXT, into->b.cs, &e->n);
    t->b.anonymous = t->b.is_inline_level = true;
    t->b.pseudo                           = into->b.pseudo;
    t->gen                                = gen;
    ly_append(into, t);
    ly_set_style(L, t, into->b.cs);
    into->b.has_inline_children = true;
    if (gen == GEN_COUNTED)
        L->has_counted = true;
    return t;
}

/**
 * Append a replaced box for a generated image; false when the image is none.
 * @param L (Layout*)
 * @param into (LBox*)
 * @param img (const CssImage*)
 * @param owner (ComputedStyle*)
 * @return (bool)
 */
static bool image_box(Layout* L, LBox* into, const CssImage* img, ComputedStyle* owner) {
    if (img->kind == IMG_NONE)
        return false;
    const ComputedStyle* s = into->b.cs;
    LBox* b                = ly_box_new(L, BOX_REPLACED, ly_anon_style(L, into, DISP_INLINE), NULL);
    b->b.is_inline_level = b->b.is_replaced = true;
    b->b.ext                                = xmalloc(sizeof *img);
    memcpy(b->b.ext, img, sizeof *img);
    style_ref(b->img_cs = owner);
    if (img->kind == IMG_URL)
        b->ri = ly_url_size(img);
    if (img->kind != IMG_URL ||
        (into->b.pseudo == PSEUDO_MARKER + 1 && !b->ri.has_w && !b->ri.has_h)) {
        b->ri.has_w = b->ri.has_h = true;
        b->ri.w                   = s->width.kind == LEN_PX ? s->width.v : s->font_size;
        b->ri.h                   = s->height.kind == LEN_PX ? s->height.v : s->font_size;
    }
    ly_append(into, b);
    ly_set_style(L, b, b->b.cs);
    ly_replaced_info(L, b);
    into->b.has_inline_children = true;
    return true;
}

/**
 * Append the boxes for the items of the content property; always true.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (int)
 * @return (bool)
 */
bool ly_make_content(Layout* L, LBox* b, Element* e, const ComputedStyle* cs, int pseudo) {
    (void)pseudo;
    Buf run = {0};
    for (int i = 0; i <= cs->content.n; i++) {
        bool text = i < cs->content.n && cs->content.items[i].kind == CT_STR;
        if (text) {
            buf_puts(&run, cs->content.items[i].s);
            continue;
        }
        if (run.n) {
            ly_set_text(gen_box(L, b, e, GEN_TEXT), buf_str(&run), GEN_TEXT);
            run.n = 0;
        }
        if (i == cs->content.n)
            break;
        if (cs->content.items[i].kind == CT_IMAGE)
            image_box(L, b, &cs->content.items[i].img, (ComputedStyle*)(uintptr_t)cs);
        else
            gen_box(L, b, e, GEN_COUNTED)->gen_item = (u16)MIN(i, MARKER_ITEM - 1);
    }
    buf_free(&run);
    return true;
}

/**
 * Return the unlinked marker box of a list item with its content, or NULL when it has none.
 * @param L (Layout*)
 * @param e (Element*)
 * @param li (LBox*)
 * @return (LBox*)
 */
LBox* ly_make_marker(Layout* L, Element* e, LBox* li) {
    ComputedStyle *own = li->b.cs, *cs = li->b.pseudo ? ly_anon_style(L, li, DISP_INLINE)
                                                      : style_of_pseudo(L->se, e, PSEUDO_MARKER);
    if (!cs || li->b.is_replaced)
        return NULL;
    bool content = cs->content.n > 0,
         image   = own->list_image.kind != IMG_NONE &&
                 (own->list_image.kind != IMG_URL || own->list_image.res || own->list_image.vector),
         string = own->list_str.p != NULL;
    if (cs->content.none && !content)
        return NULL;
    if (!content && !image && !string && own->list_type == ATOM("none"))
        return NULL;
    bool inside =
        own->list_position == 1 || (li->b.kind != BOX_BLOCK && li->b.kind != BOX_TABLE_CELL);
    LBox* m              = ly_box_new(L, inside ? BOX_INLINE : BOX_MARKER, cs, &e->n);
    m->nested_marker     = li->b.pseudo != 0;
    m->b.pseudo          = m->nested_marker ? li->b.pseudo : PSEUDO_MARKER + 1;
    m->b.is_inline_level = inside;
    m->is_block_level    = !inside;
    m->b.establishes_bfc = !inside;
    if (content)
        ly_make_content(L, m, e, cs, PSEUDO_MARKER);
    else if (image)
        image_box(L, m, &own->list_image, own);
    else if (string)
        ly_set_text(gen_box(L, m, e, GEN_TEXT), own->list_str, GEN_TEXT);
    else
        gen_box(L, m, e, GEN_COUNTED)->gen_item = MARKER_ITEM;
    EACH_CHILD (t, m)
        t->force_pre = true;
    return m;
}

typedef struct Counter {
    Atom name;
    i64 v;
    int depth;
    bool reversed;
} Counter;

typedef struct Slot {
    const Node* n;
    u8 pseudo;
    int first;
} Slot;

typedef struct Scope {
    size_t from;
    int depth, quote;
} Scope;

typedef struct Count {
    Layout* L;
    VEC(Counter) st;
    VEC(Scope) scopes;
    VEC(LBox*) texts;
    Slot* slots;
    u32 mask;
    int quote, budget;
    Atom list_item, ident;
} Count;

/**
 * Return the hash slot of a box's generated texts, or the free one where they would go.
 * @param c (const Count*)
 * @param n (const Node*)
 * @param pseudo (u8)
 * @return (u32)
 */
static u32 slot_of(const Count* c, const Node* n, u8 pseudo) {
    u32 i = ((u32)((uintptr_t)n >> 5) * 2654435761u + pseudo * 97u) & c->mask;
    while (c->slots[i].n && !(c->slots[i].n == n && c->slots[i].pseudo == pseudo))
        i = (i + 1) & c->mask;
    return i;
}

/**
 * Return the innermost counter of a name, or NULL.
 * @param c (Count*)
 * @param name (Atom)
 * @return (Counter*)
 */
static Counter* top_counter(Count* c, Atom name) {
    for (size_t i = c->st.n; i-- > 0;)
        if (c->st.p[i].name == name)
            return &c->st.p[i];
    return NULL;
}

/**
 * Tell whether counters and quotes inside an element stay inside (style containment).
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool contains_style(const ComputedStyle* cs) {
    return cs->display != DISP_CONTENTS &&
           (cs->contain & 8 || cs->content_visibility || cs->container_type);
}

/**
 * The counter that content here changes.
 * @param c (Count*)
 * @param name (Atom)
 * @return (Counter*)
 */
static Counter* own_counter(Count* c, Atom name) {
    Counter* t = top_counter(c, name);
    return t && c->scopes.n && (size_t)(t - c->st.p) < vec_last(&c->scopes).from ? NULL : t;
}

/**
 * Create a counter for the element at depth, replacing one made by a sibling.
 * @param c (Count*)
 * @param name (Atom)
 * @param v (i64)
 * @param depth (int)
 * @param reversed (bool)
 * @return (void)
 */
static void instantiate(Count* c, Atom name, i64 v, int depth, bool reversed) {
    Counter* t = own_counter(c, name);
    if (t && t->depth == depth) {
        t->v        = v;
        t->reversed = reversed;
        return;
    }
    vec_push(&c->st, (Counter){name, v, depth, reversed});
}

/**
 * Increment or set a counter, creating it when there is none; overflow leaves it alone.
 * @param c (Count*)
 * @param name (Atom)
 * @param by (i64)
 * @param depth (int)
 * @param set (bool)
 * @return (void)
 */
static void bump(Count* c, Atom name, i64 by, int depth, bool set) {
    Counter* t = own_counter(c, name);
    if (!t) {
        instantiate(c, name, 0, c->scopes.n ? vec_last(&c->scopes).depth + 1 : depth, false);
        t = &vec_last(&c->st);
    }
    i64 v = set ? by : t->v + by;
    if (v >= INT32_MIN && v <= INT32_MAX)
        t->v = v;
}

/**
 * Tell whether one of n counter operations is about counter a.
 * @param o (const CounterOp*)
 * @param n (int)
 * @param a (Atom)
 * @return (bool)
 */
static bool names(const CounterOp* o, int n, Atom a) {
    for (int i = 0; i < n; i++)
        if (o[i].name == a)
            return true;
    return false;
}

/**
 * Parse an integer attribute; false when it is missing, malformed or out of range.
 * @param e (const Element*)
 * @param attr (Atom)
 * @param out (i64*)
 * @return (bool)
 */
static bool int_value(const Element* e, Atom attr, i64* out) {
    Str s    = str_trim(el_get(e, attr));
    size_t i = s.n && (s.p[0] == '-' || s.p[0] == '+');
    i64 v    = 0;
    if (i >= s.n || !ch_digit(s.p[i]))
        return false;
    for (; i < s.n && ch_digit(s.p[i]); i++) {
        v = v * 10 + s.p[i] - '0';
        if (v > INT32_MAX)
            return false;
    }
    *out = s.p[0] == '-' ? -v : v;
    return true;
}

enum { C_INC = 1, C_SET = 2 };

/**
 * Tell what a box does to a counter, as C_* bits with the sum in inc and the value in set.
 * @param c (const Count*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (bool)
 * @param name (Atom)
 * @param inc (i64*)
 * @param set (i64*)
 * @return (int)
 */
static int counter_ops(const Count* c, const Element* e, const ComputedStyle* cs, bool pseudo,
                       Atom name, i64* inc, i64* set) {
    int r = 0;
    *inc  = 0;
    for (int i = 0; i < cs->ncnt_inc; i++)
        if (cs->cnt_inc[i].name == name) {
            *inc += cs->cnt_inc[i].v;
            r |= C_INC;
        }
    if (name == c->list_item && cs->display == DISP_LIST_ITEM && !r) {
        *inc = -1;
        r |= C_INC;
    }
    if (name == c->list_item && !pseudo && el_is(&e->n, T_li) && int_value(e, A_value, set))
        r |= C_SET;
    for (int i = 0; i < cs->ncnt_set; i++)
        if (cs->cnt_set[i].name == name) {
            *set = cs->cnt_set[i].v;
            r |= C_SET;
        }
    return r;
}

/**
 * The UA sheet's counter-reset: list-item, which any other counter-reset replaces.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool makes_list_counter(const Element* e, const ComputedStyle* cs) {
    return !cs->ncnt_reset && e->ns == NS_HTML &&
           (e->tag == T_ol || e->tag == T_ul || e->tag == T_menu || e->tag == T_dir);
}

/**
 * Tell whether a box creates a counter of this name.
 * @param c (const Count*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (bool)
 * @param name (Atom)
 * @return (bool)
 */
static bool resets(const Count* c, const Element* e, const ComputedStyle* cs, bool pseudo,
                   Atom name) {
    return names(cs->cnt_reset, cs->ncnt_reset, name) ||
           (!pseudo && name == c->list_item && makes_list_counter(e, cs));
}

typedef struct Scan {
    Count* c;
    Atom name;
    i64 sum, last;
    bool done;
} Scan;

/**
 * Add what one box does to the counter to a scan; setting it ends the scan.
 * @param s (Scan*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (bool)
 * @return (void)
 */
static void count_box(Scan* s, const Element* e, const ComputedStyle* cs, bool pseudo) {
    i64 inc, set = 0;
    int r = counter_ops(s->c, e, cs, pseudo, s->name, &inc, &set);
    if (inc)
        s->last = -inc;
    s->sum += r & C_SET ? set : -inc;
    s->done = r & C_SET;
}

/**
 * false: a counter of the same name made there hides this one from the siblings that follow.
 * @param s (Scan*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (bool)
 * @return (bool)
 */
static bool scan_box(Scan* s, const Element* e, const ComputedStyle* cs, bool pseudo) {
    if (s->done || !cs || cs->display == DISP_NONE)
        return true;
    if (resets(s->c, e, cs, pseudo, s->name))
        return false;
    count_box(s, e, cs, pseudo);
    return true;
}

static void scan_inside(Scan* s, Element* e, int after, int depth);

/**
 * Add a node and its content to a scan; false when it hides the counter from later siblings.
 * @param s (Scan*)
 * @param n (Node*)
 * @param depth (int)
 * @return (bool)
 */
static bool scan_node(Scan* s, Node* n, int depth) {
    Element* e              = is_el(n) ? (Element*)n : NULL;
    const ComputedStyle* cs = e ? e->style : NULL;
    if (!cs || cs->display == DISP_NONE)
        return true;
    if (cs->display != DISP_CONTENTS && !scan_box(s, e, cs, false))
        return false;
    if (!contains_style(cs))
        scan_inside(s, e, -1, depth + 1);
    return true;
}

/**
 * Scan what e contains after its pseudo-element after, or all of it for -1.
 * @param s (Scan*)
 * @param e (Element*)
 * @param after (int)
 * @param depth (int)
 * @return (void)
 */
static void scan_inside(Scan* s, Element* e, int after, int depth) {
    if (depth > MAX_BOX_DEPTH || after == PSEUDO_AFTER)
        return;
    if (after < 0 && !scan_box(s, e, e->pseudo_style[PSEUDO_MARKER], true))
        return;
    if (after != PSEUDO_BEFORE && !scan_box(s, e, e->pseudo_style[PSEUDO_BEFORE], true))
        return;
    for (Node* k = flat_first(&e->n); k; k = flat_next(k))
        if (s->done || s->c->budget-- <= 0 || !scan_node(s, k, depth))
            return;
    scan_box(s, e, e->pseudo_style[PSEUDO_AFTER], true);
}

/**
 * Return the start value of a reversed counter without one (css-lists-3 4.4).
 * @param c (Count*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param pseudo (int)
 * @param name (Atom)
 * @return (i64)
 */
static i64 reversed_start(Count* c, Element* e, const ComputedStyle* cs, int pseudo, Atom name) {
    Scan s = {.c = c, .name = name};
    count_box(&s, e, cs, pseudo >= 0);
    if (!s.done)
        scan_inside(&s, e, pseudo, 0);
    if (pseudo < 0)
        for (Node* n = flat_next(&e->n); n && !s.done && c->budget-- > 0; n = flat_next(n))
            if (!scan_node(&s, n, 0))
                break;
    return CLAMP(s.sum + s.last, INT32_MIN, INT32_MAX);
}

/**
 * Apply counter-reset, -increment and -set of a box, with what lists do by themselves.
 * @param c (Count*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param depth (int)
 * @param which (int)
 * @return (void)
 */
static void apply_ops(Count* c, Element* e, const ComputedStyle* cs, int depth, int which) {
    Atom li     = c->list_item;
    bool pseudo = which >= 0;
    if (!pseudo && makes_list_counter(e, cs)) {
        i64 v      = 0;
        bool rev   = e->tag == T_ol && el_has(e, A_reversed),
             given = e->tag == T_ol && int_value(e, A_start, &v);
        instantiate(c, li,
                    rev     ? (given ? v + 1 : reversed_start(c, e, cs, -1, li))
                    : given ? v - 1
                            : 0,
                    depth, rev);
    }
    for (int i = 0; i < cs->ncnt_reset; i++) {
        const CounterOp* o = &cs->cnt_reset[i];
        instantiate(c, o->name, o->rev == 2 ? reversed_start(c, e, cs, which, o->name) : o->v,
                    depth, o->rev);
    }
    for (int i = 0; i < cs->ncnt_inc; i++)
        bump(c, cs->cnt_inc[i].name, cs->cnt_inc[i].v, depth, false);
    if (cs->display == DISP_LIST_ITEM && !names(cs->cnt_inc, cs->ncnt_inc, li)) {
        const Counter* t = own_counter(c, li);
        bump(c, li, t && t->reversed ? -1 : 1, depth, false);
    }
    i64 v;
    if (!pseudo && el_is(&e->n, T_li) && int_value(e, A_value, &v))
        bump(c, li, v, depth, true);
    for (int i = 0; i < cs->ncnt_set; i++)
        bump(c, cs->cnt_set[i].name, cs->cnt_set[i].v, depth, true);
}

/**
 * quotes: auto - the marks of the language, after CLDR: open, close, inner open, inner close.
 * Regions come before the bare language.
 * @param lang (Atom)
 * @param level (int)
 * @param close (bool)
 * @return (Str)
 */
static Str auto_quote(Atom lang, int level, bool close) {
    static const struct {
        const char *langs, *q[4];
    } t[] = {{" de-ch de-li it-ch fr-ch fa am ps ", {"«", "»", "‹", "›"}},
             {" fr hy ", {"«", "»", "«", "»"}},
             {" pt-pt it es ca eu el sq kk uz az ", {"«", "»", "“", "”"}},
             {" ru uk be hy tt ky ", {"«", "»", "„", "“"}},
             {" no nb nn ", {"«", "»", "‘", "’"}},
             {" de cs sk sl lb is et lt bg mk ka sr bs ", {"„", "“", "‚", "‘"}},
             {" pl ro mo ", {"„", "”", "«", "»"}},
             {" hu ", {"„", "”", "»", "«"}},
             {" hr ", {"„", "”", "‚", "’"}},
             {" fi sv se ", {"”", "”", "’", "’"}},
             {" he iw yi ", {"”", "”", "’", "’"}},
             {" ar ur ", {"”", "“", "’", "‘"}},
             {" nl af ", {"‘", "’", "‘", "’"}},
             {" ja zh-hant zh-tw zh-hk zh-mo ", {"「", "」", "『", "』"}},
             {NULL, {"“", "”", "‘", "’"}}};

    Str l = atom_str(lang);
    char key[24];
    size_t i = 0;
    for (size_t n = l.n; n; n--) {
        if ((n < l.n && l.p[n] != '-') || n > sizeof key - 3)
            continue;
        key[0] = ' ';
        for (size_t k = 0; k < n; k++)
            key[k + 1] = (char)ch_lower(l.p[k]);
        memcpy(key + n + 1, " ", 2);
        for (i = 0; t[i].langs && !strstr(t[i].langs, key); i++) {
        }
        if (t[i].langs || n <= 2)
            break;
    }
    while (!l.n && t[i].langs)
        i++;
    return str_c(t[i].q[(level ? 2 : 0) + close]);
}

/**
 * Return the quotation mark for a nesting level, from quotes or by language.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param level (int)
 * @param close (bool)
 * @return (Str)
 */
static Str quote_text(const Element* e, const ComputedStyle* cs, int level, bool close) {
    if (cs->quotes_auto) {
        Node* p                 = flat_parent((Node*)(uintptr_t)&e->n);
        const ComputedStyle* ps = p && is_el(p) ? ((const Element*)p)->style : NULL;
        return auto_quote(ps ? ps->lang : cs->lang, level, close);
    }
    int pairs = cs->nquotes / 2;
    return pairs ? cs->quotes[MIN(level, pairs - 1) * 2 + close] : S("");
}

/**
 * Write the texts of a box that depend on counters and quotes, marking changed ones.
 * @param c (Count*)
 * @param e (Element*)
 * @param pseudo (u8)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void fill_texts(Count* c, Element* e, u8 pseudo, const ComputedStyle* cs) {
    const Slot* s = &c->slots[slot_of(c, &e->n, pseudo)];
    if (!s->n)
        return;
    Layout* L = c->L;
    for (size_t i = (size_t)s->first; i < c->texts.n; i++) {
        LBox* t = c->texts.p[i];
        if (t->b.node != &e->n || t->b.pseudo != pseudo)
            break;
        Buf b = {0};
        if (t->gen_item == MARKER_ITEM) {
            const Counter* k         = top_counter(c, c->list_item);
            const ComputedStyle* own = pseudo == PSEUDO_MARKER + 1 ? e->style : cs;
            Atom type                = own ? own->list_type : c->ident;
            ly_parent(t)->symbol =
                type == ATOM("disc") || type == ATOM("circle") || type == ATOM("square") ? 1
                : type == ATOM("disclosure-open") || type == ATOM("disclosure-closed")   ? 2
                                                                                         : 0;
            style_counter(L->se, e, type, k ? (i32)k->v : 0, true, &b);
        } else if (t->gen_item < cs->content.n) {
            const typeof(cs->content.items[0])* it = &cs->content.items[t->gen_item];
            Atom style                             = it->list_style ? it->list_style : c->ident;
            switch (it->kind) {
            case CT_COUNTER: {
                const Counter* k = top_counter(c, it->name);
                if (style != ATOM("none"))
                    style_counter(L->se, e, style, k ? (i32)k->v : 0, false, &b);
                break;
            }
            case CT_COUNTERS: {
                bool any = false;
                for (size_t q = 0; q < c->st.n && style != ATOM("none"); q++)
                    if (c->st.p[q].name == it->name) {
                        if (any)
                            buf_puts(&b, it->sep);
                        any = true;
                        style_counter(L->se, e, style, (i32)c->st.p[q].v, false, &b);
                    }
                if (!any && style != ATOM("none"))
                    style_counter(L->se, e, style, 0, false, &b);
                break;
            }
            case CT_OPEN_QUOTE:
                buf_puts(&b, quote_text(e, cs, c->quote, false));
                c->quote++;
                break;
            case CT_NO_OPEN_QUOTE:
                c->quote++;
                break;
            case CT_CLOSE_QUOTE:
                if (c->quote > 0) {
                    c->quote--;
                    buf_puts(&b, quote_text(e, cs, c->quote, true));
                }
                break;
            case CT_NO_CLOSE_QUOTE:
                c->quote -= c->quote > 0;
                break;
            default:
                break;
            }
        }
        if (!str_eq(buf_str(&b), t->gen_text)) {
            ly_set_text(t, buf_str(&b), GEN_COUNTED);
            ly_dirty_inline(L, t);
        }
        buf_free(&b);
    }
}

/**
 * Drop the counters made inside the element at this depth and restore the quote level.
 * @param c (Count*)
 * @param depth (int)
 * @return (void)
 */
static void leave(Count* c, int depth) {
    while (c->st.n && vec_last(&c->st).depth > depth)
        c->st.n--;
    if (c->scopes.n && vec_last(&c->scopes).depth == depth)
        c->quote = vec_pop(&c->scopes).quote;
}

/**
 * Apply the counter operations of a pseudo-element, then fill its texts.
 * @param c (Count*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param depth (int)
 * @return (void)
 */
static void visit_pseudo(Count* c, Element* e, int pseudo, int depth) {
    const ComputedStyle* cs = e->pseudo_style[pseudo];
    if (!cs)
        return;
    apply_ops(c, e, cs, depth, pseudo);
    fill_texts(c, e, (u8)(pseudo + 1), cs);
}

/**
 * End the counters that the children of an element at depth made; box: it has a box of its own.
 * @param c (Count*)
 * @param depth (int)
 * @param box (bool)
 * @return (void)
 */
static void leave_element(Count* c, int depth, bool box) {
    if (box)
        leave(c, depth);
    while (!box && c->st.n && vec_last(&c->st).depth > depth)
        c->st.n--;
}

/**
 * Walk the document in order and update all generated texts that show counters or quotes.
 * @param L (Layout*)
 * @return (void)
 */
void ly_counters(Layout* L) {
    if (!L->has_counted)
        return;
    Count c = {.L = L, .list_item = ATOM("list-item"), .ident = ATOM("decimal"), .budget = 1000000};
    ly_order(L);
    for (size_t i = 0; i < L->order.n; i++)
        if (L->order.p[i]->gen == GEN_COUNTED)
            vec_push(&c.texts, L->order.p[i]);
    if (!c.texts.n) {
        L->has_counted = false;
        return;
    }
    u32 cap = 16;
    while (cap < c.texts.n * 2)
        cap *= 2;
    c.slots = xcalloc(cap, sizeof *c.slots);
    c.mask  = cap - 1;
    for (size_t i = c.texts.n; i-- > 0;) {
        LBox* t = c.texts.p[i];
        Slot* s = &c.slots[slot_of(&c, t->b.node, t->b.pseudo)];
        *s      = (Slot){t->b.node, t->b.pseudo, (int)i};
    }
    int depth  = 0;
    Node* root = &doc_element(L->doc)->n;
    for (Node* n = root; n;) {
        const ComputedStyle* cs = is_el(n) ? ((Element*)n)->style : NULL;
        if (cs && cs->display != DISP_NONE && (n->box || cs->display == DISP_CONTENTS)) {
            Element* e = (Element*)n;

            int in = cs->display != DISP_CONTENTS;
            if (in)
                apply_ops(&c, e, cs, depth, -1);
            if (contains_style(cs))
                vec_push(&c.scopes, (Scope){c.st.n, depth, c.quote});
            visit_pseudo(&c, e, PSEUDO_MARKER, depth + in);
            visit_pseudo(&c, e, PSEUDO_BEFORE, depth + in);
            Node* k = flat_first(n);
            if (k) {
                n = k;
                depth += in;
                continue;
            }
            visit_pseudo(&c, e, PSEUDO_AFTER, depth + in);
            leave_element(&c, depth, in);
        }
        for (;;) {
            Node* nx = n == root ? NULL : flat_next(n);
            if (nx) {
                n = nx;
                break;
            }
            if (n == root) {
                n = NULL;
                break;
            }
            n = flat_parent(n);
            if (!n)
                break;
            visit_pseudo(&c, (Element*)n, PSEUDO_AFTER, depth);
            const ComputedStyle* up = ((Element*)n)->style;
            const bool box          = !(up && up->display == DISP_CONTENTS);
            depth -= box;
            leave_element(&c, depth, box);
        }
    }
    free(c.slots);
    vec_free(&c.st);
    vec_free(&c.scopes);
    vec_free(&c.texts);
}

enum { CL_PUNCT, CL_OPEN, CL_DASH };

/**
 * Tell whether a character is punctuation of the class CL_*.
 * @param cp (u32)
 * @param cl (int)
 * @return (bool)
 */
static bool in_class(u32 cp, int cl) {
    static struct {
        const u32* r;
        size_t n;
    } memo[3];

    static const char* const names_[] = {"P", "Ps", "Pd"};
    if (!memo[cl].r)
        memo[cl].r = uc_property_ranges(str_c(names_[cl]), &memo[cl].n);
    size_t lo = 0, hi = memo[cl].r ? memo[cl].n : 0;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (cp < memo[cl].r[m * 2])
            hi = m;
        else if (cp > memo[cl].r[m * 2 + 1])
            lo = m + 1;
        else
            return true;
    }
    return false;
}

/**
 * Spaces that may stand between the letter and its punctuation.
 * @param cp (u32)
 * @param after (bool)
 * @return (bool)
 */
static bool thin_space(u32 cp, bool after) {
    return cp == 0xA0
               ? !after
               : cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F;
}

/**
 * Bytes of s that ::first-letter covers (css-pseudo-4 2.2). *letter: whether the letter itself has
 * been seen, before and after.
 * @param s (Str)
 * @param lang (Atom)
 * @param letter (bool*)
 * @return (size_t)
 */
static size_t letter_end(Str s, Atom lang, bool* letter) {
    size_t i = 0, end = 0;
    while (i < s.n) {
        const char* p = s.p + i;
        u32 cp        = utf8_next(&p, s.p + s.n);
        if (thin_space(cp, *letter)) {
            i = (size_t)(p - s.p);
            continue;
        }
        bool punct = in_class(cp, CL_PUNCT);
        if (*letter ? !punct || in_class(cp, CL_OPEN) || in_class(cp, CL_DASH)
                    : !punct && ch_ws((int)cp))
            break;
        i = end = uc_next_grapheme(s, i);
        if (punct)
            continue;
        *letter = true;
        Str l   = atom_str(lang);
        if (i < s.n && l.n >= 2 && str_ieq(str_n(l.p, 2), S("nl")) && (l.n == 2 || l.p[2] == '-') &&
            ((cp == 'I' && s.p[i] == 'J') || (cp == 'i' && s.p[i] == 'j')))
            i = end = i + 1;
    }
    return end;
}

/**
 * Return the text of a text box before white-space processing, generated or from the DOM.
 * @param t (const LBox*)
 * @return (Str)
 */
static Str text_of(const LBox* t) {
    return t->gen ? t->gen_text : buf_str(&as_text(t->b.node)->data);
}

/**
 * An inline box with nothing but white space in it.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool blank(const LBox* b) {
    EACH_CHILD (c, b) {
        if (c->b.kind == BOX_INLINE ? !blank(c) : c->b.kind != BOX_TEXT)
            return false;
        if (c->b.kind != BOX_TEXT)
            continue;
        Str s = text_of(c);
        if (c->gen >= GEN_COUNTED || str_trim(s).n)
            return false;
    }
    return true;
}

/**
 * Return the text box that starts the first line of a block, or NULL when something else does.
 * @param b (LBox*)
 * @return (LBox*)
 */
static LBox* first_text(LBox* b) {
    EACH_CHILD (c, b) {
        if (c->b.kind == BOX_MARKER || c->b.oof || c->b.is_float ||
            c->b.pseudo == PSEUDO_MARKER + 1 || c->nested_marker)
            continue;
        if (c->b.kind == BOX_TEXT) {
            Str s = c->gen ? c->gen_text : buf_str(&as_text(c->b.node)->data);
            if (c->gen == GEN_COUNTED || c->gen == GEN_CONTROL)
                return NULL;
            size_t i = 0;
            while (i < s.n && ch_ws((u8)s.p[i]))
                i++;
            if (i < s.n)
                return c;
            continue;
        }
        if (c->b.kind == BOX_INLINE || (c->b.kind == BOX_BLOCK && c->is_block_level)) {
            LBox* t = first_text(c);
            if (t)
                return t;
            if (c->b.kind == BOX_INLINE && blank(c))
                continue;
            if (c->b.kind == BOX_BLOCK && !c->b.first)
                continue;
        }
        return NULL;
    }
    return NULL;
}

/**
 * The letter inherits from the inline box that it is in, not from the block.
 * @param L (Layout*)
 * @param f (LBox*)
 * @param cs (ComputedStyle*)
 * @return (ComputedStyle*)
 */
ComputedStyle* ly_letter_style(Layout* L, LBox* f, ComputedStyle* cs) {
    LBox *p = ly_parent(f), *b = p;
    while (b->b.kind == BOX_INLINE)
        b = ly_parent(b);
    return b != p && b->b.node ? ly_merge_style(L, cs, b->b.cs, p->b.cs) : cs;
}

/**
 * Wraps the first n bytes of the text t.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param t (LBox*)
 * @param cs (ComputedStyle*)
 * @param n (size_t)
 * @return (void)
 */
static void wrap_letter(Layout* L, LBox* b, LBox* t, ComputedStyle* cs, size_t n) {
    bool fl       = cs->float_ != FLOAT_NONE;
    Str s         = text_of(t);
    LBox* f       = ly_box_new(L, fl ? BOX_BLOCK : BOX_INLINE, cs, b->b.node);
    f->b.pseudo   = PSEUDO_FIRST_LETTER + 1;
    f->b.is_float = f->is_block_level = f->b.has_inline_children = f->b.establishes_bfc = fl;
    f->b.is_inline_level                                                                = !fl;
    ly_insert(ly_parent(t), f, t);
    cs = ly_letter_style(L, f, cs);
    ly_set_style(L, f, cs);
    LBox* a              = ly_box_new(L, BOX_TEXT, cs, t->b.node);
    a->b.is_inline_level = true;
    ly_append(f, a);
    ly_set_style(L, a, cs);
    if (t->gen) {
        a->b.anonymous = true;
        a->b.pseudo    = t->b.pseudo;
        ly_set_text(a, str_sub(s, 0, n), t->gen);
        char* copy = str_dupz(str_sub(s, n, s.n));
        ly_set_text(t, str_n(copy, s.n - n), t->gen);
        free(copy);
        return;
    }
    a->src_b       = (u32)n;
    t->src_a       = (u32)n;
    a->next_piece  = t;
    t->b.node->box = a;
}

/**
 * The text that follows t directly, in the same inline content.
 * @param t (const LBox*)
 * @param b (const LBox*)
 * @return (LBox*)
 */
static LBox* next_text(const LBox* t, const LBox* b) {
    for (LBox* n = ly_walk_skip((LBox*)(uintptr_t)t, b); n; n = ly_walk(n, b)) {
        if (n->b.kind == BOX_TEXT) {
            if (text_of(n).n)
                return n->gen == GEN_CONTROL || n->next_piece || n->src_a ? NULL : n;
            continue;
        }
        if (n->b.kind != BOX_INLINE || n->b.oof || n->b.is_float)
            return NULL;
    }
    return NULL;
}

/**
 * Give the first letter of a block, with its punctuation, the boxes of ::first-letter.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
void ly_first_letter(Layout* L, LBox* b) {
    ComputedStyle* cs = style_of_pseudo(L->se, (Element*)b->b.node, PSEUDO_FIRST_LETTER);
    LBox* t           = cs ? first_text(b) : NULL;
    bool letter       = false;
    for (int i = 0; t && i < 4 && !t->next_piece && !t->src_a; i++) {
        Str s     = text_of(t);
        size_t sp = 0;
        u8 ws     = ly_parent(t)->b.cs->white_space;
        while (sp < s.n && ch_ws((u8)s.p[sp]))
            if (s.p[sp++] == '\n' && ws != WS_NORMAL && ws != WS_NOWRAP)
                return;
        if (i && sp)
            return;
        size_t n = letter_end(str_sub(s, sp, s.n), t->b.cs->lang, &letter);
        if (!n)
            return;
        LBox* nx = n + sp == s.n && !letter ? next_text(t, b) : NULL;
        wrap_letter(L, b, t, cs, n + sp);
        t = nx;
    }
}
