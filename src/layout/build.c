#include "internal.h"

typedef struct Kind {
    u8 kind;
    bool none, contents, inl, oof, flt, replaced, control;
} Kind;

/**
 * Tell whether the type attribute of an input is in a NULL-terminated list, case ignored.
 * @param e (const Element*)
 * @param types (const char* const*)
 * @return (bool)
 */
static bool input_is(const Element* e, const char* const* types) {
    Str t = el_get(e, A_type);
    for (; *types; types++)
        if (str_ieq(t, str_c(*types)))
            return true;
    return false;
}

static const char *const button_types[]        = {"submit", "reset", "button", NULL},
                         *const check_types[]  = {"checkbox", "radio", NULL},
                         *const slider_types[] = {"range", NULL},
                         *const drawn_types[]  = {"checkbox", "radio", "range", "color", NULL};

/**
 * Tell whether an element is replaced and its size, where no hook says so (tests and tools).
 * @param e (const Element*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
static bool builtin_replaced(const Element* e, ReplacedInfo* o) {
    *o = (ReplacedInfo){0};
    if (e->ns != NS_HTML)
        return false;
    if (e->tag == T_canvas) {
        f32 v;
        *o = (ReplacedInfo){.has_w = true, .has_h = true, .w = 300, .h = 150};
        if (css_parse_length(el_get(e, A_width), 16, &v))
            o->w = v;
        if (css_parse_length(el_get(e, A_height), 16, &v))
            o->h = v;
        return true;
    }
    return e->tag == T_video || e->tag == T_iframe || e->tag == T_embed ||
           (e->tag == T_object && el_has(e, A_data)) || (e->tag == T_img && el_has(e, A_src));
}

/**
 * Tell whether an element is replaced: by content: url(), an svg root, or the hook's answer.
 * @param L (Layout*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool is_replaced(Layout* L, Element* e, const ComputedStyle* cs) {
    if (cs->content.n == 1 && cs->content.items[0].kind == CT_IMAGE &&
        cs->content.items[0].img.kind != IMG_NONE)
        return true;
    if (el_is_svg(&e->n, T_svg))
        return true;
    ReplacedInfo i;
    if (el_is(&e->n, T_img) && !el_has(e, A_alt))
        return true;
    if (L->hooks.replaced) {
        i = (ReplacedInfo){0};
        return L->hooks.replaced(L->hooks.ud, e, &i);
    }
    return builtin_replaced(e, &i);
}

/**
 * Tell whether an element is a form control with content of its own making.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_control(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_input || e->tag == T_textarea || e->tag == T_select);
}

/**
 * Return what kind of box a style asks for, by display, position and float.
 * @param cs (const ComputedStyle*)
 * @return (Kind)
 */
static Kind display_kind(const ComputedStyle* cs) {
    Kind k = {.kind = BOX_BLOCK,
              .oof  = cs->position == POS_ABSOLUTE || cs->position == POS_FIXED,
              .flt  = cs->float_ != FLOAT_NONE};
    switch (cs->display) {
    case DISP_NONE:
        k.none = true;
        break;
    case DISP_CONTENTS:
        k.contents = true;
        break;
    case DISP_INLINE:
    case DISP_RUBY:
        k.kind = BOX_INLINE;
        k.inl  = true;
        break;
    case DISP_INLINE_BLOCK:
    case DISP_RUBY_TEXT:
        k.inl = true;
        break;
    case DISP_FLEX:
        k.kind = BOX_FLEX;
        break;
    case DISP_INLINE_FLEX:
        k.kind = BOX_FLEX;
        k.inl  = true;
        break;
    case DISP_GRID:
        k.kind = BOX_GRID;
        break;
    case DISP_INLINE_GRID:
        k.kind = BOX_GRID;
        k.inl  = true;
        break;
    case DISP_TABLE:
        k.kind = BOX_TABLE_WRAPPER;
        break;
    case DISP_INLINE_TABLE:
        k.kind = BOX_TABLE_WRAPPER;
        k.inl  = true;
        break;
    case DISP_TABLE_ROW_GROUP:
    case DISP_TABLE_HEADER_GROUP:
    case DISP_TABLE_FOOTER_GROUP:
        k.kind = BOX_TABLE_SECTION;
        break;
    case DISP_TABLE_ROW:
        k.kind = BOX_TABLE_ROW;
        break;
    case DISP_TABLE_CELL:
        k.kind = BOX_TABLE_CELL;
        break;
    case DISP_TABLE_COLUMN:
    case DISP_TABLE_COLUMN_GROUP:
        k.kind = BOX_TABLE_COL;
        break;
    case DISP_TABLE_CAPTION:
        k.kind = BOX_TABLE_CAPTION;
        break;
    default:
        break;
    }
    return k;
}

/**
 * Return what kind of box an element gets, by its style and what the element is.
 * @param L (Layout*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (Kind)
 */
static Kind kind_of(Layout* L, Element* e, const ComputedStyle* cs) {
    Kind k = display_kind(cs);
    if (k.none)
        return k;
    bool html = e->ns == NS_HTML;
    if (html && e->tag == T_br && !k.contents)
        return (Kind){.kind = BOX_BR, .inl = true};
    bool ctl = is_control(e);
    if (k.contents) {
        if (ctl || el_is_svg(&e->n, T_svg) ||
            (html &&
             (e->tag == T_meter || e->tag == T_progress || e->tag == T_wbr || e->tag == T_br ||
              e->tag == T_img || e->tag == T_canvas || e->tag == T_video || e->tag == T_iframe ||
              e->tag == T_object || e->tag == T_embed || e->tag == T_audio))) {
            k.contents = false;
            k.none     = true;
        }
        return k;
    }
    if (is_replaced(L, e, cs)) {
        k.replaced = true;
        k.kind     = el_is_svg(&e->n, T_svg) ? BOX_SVG_ROOT : BOX_REPLACED;
        return k;
    }
    k.control = ctl;
    if (ctl)
        k.kind = BOX_BLOCK;
    if (html && (e->tag == T_button || e->tag == T_meter || e->tag == T_progress) &&
        k.kind == BOX_INLINE)
        k.kind = BOX_BLOCK;
    if (ctl || (html && e->tag == T_button)) {
        if (k.kind == BOX_INLINE)
            k.kind = BOX_BLOCK;
    }
    if (html && e->tag == T_fieldset && k.kind == BOX_INLINE)
        k.kind = BOX_BLOCK;
    return k;
}

/**
 * Tell whether a box kind only makes sense inside a table.
 * @param k (u8)
 * @return (bool)
 */
static bool internal_table(u8 k) { return k >= BOX_TABLE_SECTION && k <= BOX_TABLE_CAPTION; }

/**
 * Tell whether a style alone makes a block start a new formatting context.
 * @param s (const ComputedStyle*)
 * @return (bool)
 */
static bool style_isolates(const ComputedStyle* s) {
    return s->display == DISP_FLOW_ROOT || s->contain & (1 | 4 | 16) || s->content_visibility ||
           s->col_count > 0 || s->col_width.kind == LEN_PX || s->clamps || s->container_type ||
           (s->align_content.kind != AL_NORMAL && s->align_content.kind != AL_AUTO);
}

/**
 * Tell whether a box starts a new formatting context (CSS 2 9.4.1 and later modules).
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_establishes_bfc(const LBox* b) {
    const ComputedStyle* s = b->b.cs;
    u8 k                   = b->b.kind;
    if (k == BOX_INLINE || k == BOX_TEXT || k == BOX_BR)
        return false;
    if (k != BOX_BLOCK || b->b.oof || b->b.is_float || b->b.is_inline_level || b->is_control ||
        b->shrinks || b->orth)
        return true;
    if (style_isolates(s))
        return true;
    if (b->ovf_x != OVF_VISIBLE && b->ovf_x != OVF_CLIP)
        return true;
    const LBox* p = ly_parent(b);
    if (!p || p->b.kind == BOX_VIEWPORT || p->b.kind == BOX_FLEX || p->b.kind == BOX_GRID)
        return true;
    return b->b.node && !b->b.pseudo && el_is(b->b.node, T_fieldset);
}

/**
 * Facts that follow from the style and may change without a rebuild.
 * @param b (LBox*)
 * @return (void)
 */
void ly_refresh(LBox* b) {
    b->ovf_x = b->b.kind == BOX_INLINE || b->b.kind == BOX_TEXT || b->b.kind == BOX_TABLE_WRAPPER
                   ? OVF_VISIBLE
                   : b->ls->overflow_x;
    b->ovf_y = b->b.kind == BOX_INLINE || b->b.kind == BOX_TEXT || b->b.kind == BOX_TABLE_WRAPPER
                   ? OVF_VISIBLE
                   : b->ls->overflow_y;
    if (b->b.kind == BOX_TABLE_SECTION || b->b.kind == BOX_TABLE_ROW || b->b.kind == BOX_TABLE_COL)
        b->ovf_x = b->ovf_y = OVF_VISIBLE;
    else if (b->b.is_replaced || b->b.kind == BOX_TABLE) {
        b->ovf_x = b->ls->overflow_x == OVF_VISIBLE ? OVF_VISIBLE : OVF_CLIP;
        b->ovf_y = b->ls->overflow_y == OVF_VISIBLE ? OVF_VISIBLE : OVF_CLIP;
    }
    if (b->is_control && b->b.node && el_is(b->b.node, T_input) && !b->b.pseudo &&
        b->ovf_x == OVF_VISIBLE && !input_is((Element*)b->b.node, button_types) &&
        !input_is((Element*)b->b.node, drawn_types) &&
        !str_ieq(el_get((Element*)b->b.node, A_type), S("file")))
        b->ovf_x = b->ovf_y = OVF_HIDDEN;
    b->b.establishes_bfc = ly_establishes_bfc(b);
}

/**
 * Move a box into another parent, before a child or to the end; its axes may turn.
 * @param L (Layout*)
 * @param p (LBox*)
 * @param c (LBox*)
 * @param before (LBox*)
 * @return (void)
 */
static void adopt(Layout* L, LBox* p, LBox* c, LBox* before) {
    ly_insert(p, c, before);
    ly_set_style(L, c, c->b.cs);
    ly_refresh(c);
}

typedef struct Gen {
    Layout* L;
    LBox* into;
    bool inline_run;
} Gen;

static void generate(Gen* g, Node* p, ComputedStyle* tcs);
static void fixup(Layout* L, LBox* b);
static void update(Layout* L, Element* e);
static void rebuild(Layout* L, Element* e, bool reuse);
static bool no_reuse;

/**
 * Tell whether a string holds nothing but white space.
 * @param s (Str)
 * @return (bool)
 */
static bool all_space(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_ws((u8)s.p[i]))
            return false;
    return true;
}

/**
 * Tell whether white-space keeps spaces or line feeds.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool keeps_space(const ComputedStyle* cs) {
    return cs->white_space == WS_PRE || cs->white_space == WS_PRE_WRAP ||
           cs->white_space == WS_BREAK_SPACES || cs->white_space == WS_PRE_LINE;
}

static LBox* inner_of(LBox* b);

/**
 * Tell whether a box is block-level and in flow.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool blocky(const LBox* b) { return b->is_block_level && !b->b.oof && !b->b.is_float; }

/**
 * Append a box to the one being filled and set what depends on its new parent.
 * @param g (Gen*)
 * @param b (LBox*)
 * @return (void)
 */
static void add(Gen* g, LBox* b) {
    ly_append(g->into, b);
    b->depth           = (u16)(g->into->depth +
                     (b->b.kind == BOX_TABLE_WRAPPER || internal_table(b->b.kind) ? 5 : 1));
    inner_of(b)->depth = b->depth;
    if (!b->b.oof && !b->b.is_float)
        g->inline_run = b->b.is_inline_level;
    ly_set_style(g->L, b, b->b.cs);
    ly_refresh(b);
}

/**
 * Correct the depths below b by an offset; false when the subtree is too deep now.
 * @param b (LBox*)
 * @param by (int)
 * @return (bool)
 */
static bool redepth(LBox* b, int by) {
    bool ok = true;
    for (LBox* c = ly_walk(b, b); c; c = ly_walk(c, b)) {
        int d    = c->depth + by;
        c->depth = (u16)CLAMP(d, 0, UINT16_MAX);
        ok       = ok && d <= MAX_BOX_DEPTH + 5;
    }
    return ok;
}

/**
 * Return the box that holds an element's children: the table inside a wrapper, else b.
 * @param b (LBox*)
 * @return (LBox*)
 */
static LBox* inner_of(LBox* b) {
    if (b->b.kind != BOX_TABLE_WRAPPER)
        return b;
    EACH_CHILD (c, b)
        if (c->b.kind == BOX_TABLE)
            return c;
    return b;
}

/**
 * Create the box of an element or pseudo-element, a table inside its wrapper included.
 * @param L (Layout*)
 * @param k (Kind)
 * @param cs (ComputedStyle*)
 * @param n (Node*)
 * @return (LBox*)
 */
static LBox* make_box(Layout* L, Kind k, ComputedStyle* cs, Node* n) {
    LBox* b              = ly_box_new(L, k.kind, cs, n);
    b->b.is_inline_level = k.inl && !k.oof && !k.flt;
    b->is_block_level    = !b->b.is_inline_level;
    b->b.oof             = k.oof;
    b->b.is_float        = k.flt && !k.oof;
    b->b.is_replaced     = k.replaced;
    b->is_control        = k.control;
    if (k.kind == BOX_TABLE_WRAPPER) {
        LBox* t           = ly_box_new(L, BOX_TABLE, cs, n);
        t->is_block_level = true;
        t->b.pseudo       = b->b.pseudo;
        ly_append(b, t);
        ly_set_style(L, t, cs);
        ly_refresh(t);
        b->shrinks = true;
    }
    return b;
}

/**
 * Create an unlinked anonymous block-level box that takes its style from parent.
 * @param L (Layout*)
 * @param parent (LBox*)
 * @param k (BoxKind)
 * @param d (Display)
 * @return (LBox*)
 */
static LBox* anon(Layout* L, LBox* parent, BoxKind k, Display d) {
    LBox* b           = ly_box_new(L, k, ly_anon_style(L, parent, d), NULL);
    b->is_block_level = true;
    b->depth          = parent->depth;
    return b;
}

/**
 * Create an unlinked text box for a node.
 * @param L (Layout*)
 * @param cs (ComputedStyle*)
 * @param n (Node*)
 * @return (LBox*)
 */
static LBox* text_box(Layout* L, ComputedStyle* cs, Node* n) {
    LBox* t              = ly_box_new(L, BOX_TEXT, cs, n);
    t->b.is_inline_level = true;
    return t;
}

/**
 * Give a text box a copy of generated text, replacing the former one.
 * @param t (LBox*)
 * @param s (Str)
 * @param gen (u8)
 * @return (void)
 */
void ly_set_text(LBox* t, Str s, u8 gen) {
    if (t->gen_text.n)
        free((void*)(uintptr_t)t->gen_text.p);
    t->gen_text = (Str){s.n ? str_dupz(s) : "", s.n};
    t->gen      = gen;
}

/**
 * Append a box of generated text to a box.
 * @param L (Layout*)
 * @param into (LBox*)
 * @param e (Element*)
 * @param s (Str)
 * @param gen (u8)
 * @return (void)
 */
static void add_gen_text(Layout* L, LBox* into, Element* e, Str s, u8 gen) {
    LBox* t        = text_box(L, into->b.cs, &e->n);
    t->b.anonymous = true;
    t->b.pseudo    = into->b.pseudo;
    ly_set_text(t, s, gen);
    ly_append(into, t);
    into->b.has_inline_children = true;
}

/**
 * Put the list marker in front of an item's content, if it has one.
 * @param L (Layout*)
 * @param e (Element*)
 * @param b (LBox*)
 * @return (void)
 */
static void add_marker(Layout* L, Element* e, LBox* b) {
    LBox* m = ly_make_marker(L, e, b);
    if (!m)
        return;
    ly_insert(b, m, LB(b->b.first));
    ly_set_style(L, m, m->b.cs);
    b->outside_marker = m->b.kind == BOX_MARKER;
}

/**
 * Append the box of a pseudo-element with its generated content, if it has one.
 * @param g (Gen*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (void)
 */
static void add_pseudo(Gen* g, Element* e, int pseudo) {
    Layout* L         = g->L;
    ComputedStyle* cs = style_of_pseudo(L->se, e, pseudo);
    if (!cs || g->into->depth >= MAX_BOX_DEPTH)
        return;
    Kind k = display_kind(cs);
    if (k.none)
        return;
    if (k.contents) {
        ly_make_content(L, g->into, e, cs, pseudo);
        g->inline_run = true;
        return;
    }
    LBox* b     = make_box(L, k, cs, &e->n);
    b->b.pseudo = (u8)(pseudo + 1);
    add(g, b);
    LBox* in     = inner_of(b);
    in->b.pseudo = b->b.pseudo;
    if (pseudo != PSEUDO_BACKDROP)
        ly_make_content(L, in, e, cs, pseudo);
    if (cs->display == DISP_LIST_ITEM && pseudo != PSEUDO_BACKDROP)
        add_marker(L, e, b);
    fixup(L, in);
}

/**
 * Return the label a drop-down select shows; b is storage that the result may point into.
 * @param sel (Element*)
 * @param b (Buf*)
 * @return (Str)
 */
static Str selected_label(Element* sel, Buf* b) {
    Element *first = NULL, *pick = NULL;
    for (Node* n = sel->n.first; n; n = node_next(n, &sel->n))
        if (el_is(n, T_option)) {
            Element* o = (Element*)n;
            if (!first)
                first = o;
            if (el_has(o, A_selected))
                pick = o;
        }
    if (!pick)
        pick = first;
    if (!pick)
        return S("");
    Str l = el_get(pick, A_label);
    if (l.n)
        return l;
    node_text_content(&pick->n, b);
    return str_trim(buf_str(b));
}

/**
 * Make a box for a part of a control that a pseudo-element styles.
 * @param L (Layout*)
 * @param into (LBox*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (LBox*) or NULL: it is not displayed
 */
static LBox* part_box(Layout* L, LBox* into, Element* e, int pseudo) {
    ComputedStyle* cs = style_of_pseudo(L->se, e, pseudo);
    if (!cs || cs->display == DISP_NONE)
        return NULL;
    LBox* b           = ly_box_new(L, BOX_BLOCK, cs, &e->n);
    b->b.pseudo       = (u8)(pseudo + 1);
    b->is_block_level = true;
    ly_append(into, b);
    ly_set_style(L, b, b->b.cs);
    ly_refresh(b);
    return b;
}

/**
 * Make the text, placeholder and file button boxes inside a form control.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param e (Element*)
 * @return (void)
 */
static void fill_control(Layout* L, LBox* b, Element* e) {
    Buf tmp          = {0};
    Str text         = {0};
    bool placeholder = false;
    bool known =
        L->hooks.control_text && L->hooks.control_text(L->hooks.ud, e, &text, &placeholder);
    bool input = e->tag == T_input, button = input && input_is(e, button_types),
         file = input && str_ieq(el_get(e, A_type), S("file"));
    if (input && (input_is(e, drawn_types) || str_ieq(el_get(e, A_type), S("image"))))
        return;
    if (!known) {
        text = e->tag == T_select ? selected_label(e, &tmp)
               : input            ? el_get(e, A_value)
                                  : (node_text_content(&e->n, &tmp), buf_str(&tmp));
        if (button && !el_has(e, A_value))
            text = str_ieq(el_get(e, A_type), S("submit"))  ? S("Submit")
                   : str_ieq(el_get(e, A_type), S("reset")) ? S("Reset")
                                                            : S("");
        if (file)
            text = S("No file chosen");
        if (!button && !file && !text.n && e->tag != T_select) {
            text        = el_get(e, A_placeholder);
            placeholder = text.n > 0;
        }
    }
    ComputedStyle* cs = placeholder ? style_of_pseudo(L->se, e, PSEUDO_PLACEHOLDER) : NULL;
    LBox* box         = b;
    if (e->tag != T_textarea || cs) {
        box =
            ly_box_new(L, BOX_BLOCK, cs ? cs : ly_anon_style(L, b, DISP_BLOCK), cs ? &e->n : NULL);
        if (cs) {
            box->b.pseudo    = PSEUDO_PLACEHOLDER + 1;
            box->b.anonymous = true;
        }
        box->is_block_level = true;
        ly_append(b, box);
        ly_set_style(L, box, box->b.cs);
        ly_refresh(box);
    }
    if (file) {
        ComputedStyle* fs = style_of_pseudo(L->se, e, PSEUDO_FILE_BUTTON);
        LBox* f =
            ly_box_new(L, BOX_BLOCK, fs ? fs : ly_anon_style(L, box, DISP_INLINE_BLOCK), &e->n);
        f->b.pseudo          = PSEUDO_FILE_BUTTON + 1;
        f->b.is_inline_level = true;
        ly_append(box, f);
        ly_set_style(L, f, f->b.cs);
        ly_refresh(f);
        add_gen_text(L, f, e, S("Choose File"), GEN_CONTROL);
        LB(f->b.first)->force_pre = true;
    }
    Buf t = {0};
    buf_puts(&t, text);
    if (!t.n || (e->tag == T_textarea && t.p[t.n - 1] == '\n'))
        buf_puts(&t, S("\xE2\x80\x8B"));
    add_gen_text(L, box, e, buf_str(&t), GEN_CONTROL);
    LB(box->b.last)->force_pre = input || e->tag == T_select;
    buf_free(&t);
    buf_free(&tmp);
}

/**
 * Tell whether an element is painted as a whole and gets no child boxes: meter, progress.
 * @param e (const Element*)
 * @return (bool)
 */
static bool draws_itself(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_meter || e->tag == T_progress);
}

/**
 * Tell whether a box can hold lines and has ::first-line and ::first-letter.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool block_container(const LBox* b) {
    return b->b.kind == BOX_BLOCK || b->b.kind == BOX_TABLE_CELL || b->b.kind == BOX_TABLE_CAPTION;
}

static void fill(Layout* L, LBox* b, Element* e);

/**
 * Make or update the boxes of the foreignObject elements in a drawing.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param svg (Element*)
 * @return (void)
 */
static void foreign_objects(Layout* L, LBox* b, Element* svg) {
    if (!svg->n.first)
        return;
    Gen g = {.L = L, .into = b};
    for (Node *n = node_next(&svg->n, &svg->n), *next; n; n = next) {
        next = node_next(n, &svg->n);
        if (!el_is_svg(n, T_foreignObject))
            continue;
        while (next && node_contains(n, next))
            next = node_next(next, &svg->n);
        Element* e        = (Element*)n;
        ComputedStyle* cs = style_of(L->se, e);
        if (!cs || cs->display == DISP_NONE || b->depth >= MAX_BOX_DEPTH) {
            if (n->box)
                ly_box_free(L, n->box);
            continue;
        }
        LBox* f = n->box;
        if (f && !no_reuse && ly_is_foreign(f)) {
            add(&g, f);
            if (n->dirty_tree || n->dirty_child_tree)
                update(L, e);
            continue;
        }
        if (f)
            ly_box_free(L, f);
        f      = make_box(L, (Kind){.kind = BOX_BLOCK, .oof = true}, cs, n);
        n->box = f;
        add(&g, f);
        fill(L, f, e);
    }
}

/**
 * Tell whether a box is a check box or a radio button.
 * @param b (const LBox*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_check(const LBox* b, const Element* e) {
    return b->is_control && e->tag == T_input && input_is(e, check_types);
}

/**
 * Tell whether a box is as wide as its content when its width is auto.
 * @param b (const LBox*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool shrinks(const LBox* b, const Element* e) {
    if (b->b.kind == BOX_TABLE_WRAPPER || is_check(b, e))
        return true;
    if (e->ns == NS_HTML && (e->tag == T_button || e->tag == T_legend))
        return true;
    return b->is_control && (ly_is_listbox(e) || (e->tag == T_input && input_is(e, button_types)));
}

/**
 * Make the content of an empty box, reusing the boxes of clean children.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param e (Element*)
 * @return (void)
 */
static void fill(Layout* L, LBox* b, Element* e) {
    LBox* in                  = inner_of(b);
    ComputedStyle* cs         = b->b.cs;
    in->b.has_inline_children = false;
    b->outside_marker         = false;
    if (b->b.is_replaced) {
        ly_replaced_info(L, b);
        if (b->b.kind == BOX_SVG_ROOT && !b->b.pseudo)
            foreign_objects(L, b, e);
        return;
    }
    if (b->b.kind == BOX_BR || draws_itself(e))
        return;
    bool outer          = no_reuse;
    b->center_y         = false;
    b->has_first_letter = false;
    if (block_container(b)) {
        b->has_first_letter = style_of_pseudo(L->se, e, PSEUDO_FIRST_LETTER) != NULL;
        if (b->has_first_letter)
            no_reuse = true;
    }
    if (is_check(b, e)) {
        Gen g = {.L = L, .into = in};
        add_pseudo(&g, e, PSEUDO_BEFORE);
        add_pseudo(&g, e, PSEUDO_AFTER);
    } else if (b->is_control && !ly_is_listbox(e)) {
        if (el_is(&e->n, T_input) && input_is(e, slider_types)) {
            LBox* track = part_box(L, b, e, PSEUDO_SLIDER_TRACK);
            if (track)
                part_box(L, track, e, PSEUDO_SLIDER_THUMB);
        } else
            fill_control(L, b, e);
        b->center_y = e->tag != T_textarea;
    } else {
        Gen g = {.L = L, .into = in};
        add_pseudo(&g, e, PSEUDO_BEFORE);
        if (el_is(&e->n, T_img)) {
            Str alt = el_get(e, A_alt);
            if (alt.n) {
                add_gen_text(L, in, e, alt, GEN_TEXT);
                g.inline_run = true;
            }
        } else
            generate(&g, &e->n, cs);
        add_pseudo(&g, e, PSEUDO_AFTER);
        if (el_is(&e->n, T_button))
            b->center_y = true;
    }
    b->shrinks = shrinks(b, e);
    if (cs->display == DISP_LIST_ITEM)
        add_marker(L, e, b);
    fixup(L, in);
    if (b->has_first_letter)
        ly_first_letter(L, b);
    no_reuse = outer;
    ly_refresh(b);
}

/**
 * Tell whether an existing box is of the kind asked for and can be kept.
 * @param b (const LBox*)
 * @param k (Kind)
 * @return (bool)
 */
static bool same_box(const LBox* b, Kind k) {
    return b->b.kind == k.kind && b->b.oof == k.oof && b->b.is_float == (k.flt && !k.oof) &&
           b->b.is_replaced == k.replaced && b->is_control == k.control &&
           b->b.is_inline_level == (k.inl && !k.oof && !k.flt);
}

/**
 * Free the box of a node, if it has one.
 * @param L (Layout*)
 * @param n (Node*)
 * @return (void)
 */
static void drop_box(Layout* L, Node* n) {
    if (n->box)
        ly_box_free(L, n->box);
}

/**
 * Make or reuse the boxes of all flat-tree children of p; tcs is the style of its text.
 * @param g (Gen*)
 * @param p (Node*)
 * @param tcs (ComputedStyle*)
 * @return (void)
 */
static void generate(Gen* g, Node* p, ComputedStyle* tcs) {
    Layout* L = g->L;
    u8 pk     = g->into->b.kind;
    for (Node* n = flat_first(p); n; n = flat_next(n)) {
        if (is_text(n)) {
            Str s = buf_str(&as_text(n)->data);
            if (el_is(p, T_details) && !el_has((Element*)p, A_open)) {
                drop_box(L, n);
                continue;
            }
            if (!s.n || g->into->depth >= MAX_BOX_DEPTH) {
                drop_box(L, n);
                continue;
            }
            if (pk != BOX_INLINE && !g->inline_run && all_space(s) &&
                (!keeps_space(tcs) || pk == BOX_FLEX || pk == BOX_GRID ||
                 (pk >= BOX_TABLE && pk <= BOX_TABLE_ROW))) {
                drop_box(L, n);
                continue;
            }
            LBox* t = n->box;
            if (t && (no_reuse || n->dirty_tree)) {
                drop_box(L, n);
                t = NULL;
            }
            if (!t) {
                t      = text_box(L, tcs, n);
                n->box = t;
            } else {
                t->b.text = (Str){0};
                ly_set_style(L, t, tcs);
            }
            add(g, t);
            continue;
        }
        if (!is_el(n))
            continue;
        Element* e        = (Element*)n;
        ComputedStyle* cs = style_of(L->se, e);
        Kind k            = cs ? kind_of(L, e, cs) : (Kind){.none = true};
        if (k.none || g->into->depth >= MAX_BOX_DEPTH) {
            drop_box(L, n);
            continue;
        }
        if (k.contents) {
            drop_box(L, n);
            add_pseudo(g, e, PSEUDO_BEFORE);
            generate(g, n, cs);
            add_pseudo(g, e, PSEUDO_AFTER);
            continue;
        }
        if (e->state & EL_ON_TOP)
            add_pseudo(g, e, PSEUDO_BACKDROP);
        LBox* b = n->box;
        if (b && !no_reuse && same_box(b, k)) {
            int was = b->depth;
            add(g, b);
            if (b->depth != was && !redepth(b, b->depth - was))
                goto fresh;
            if (n->dirty_tree || n->dirty_child_tree)
                update(L, e);
            continue;
        }
    fresh:
        drop_box(L, n);
        b      = make_box(L, k, cs, n);
        n->box = b;
        add(g, b);
        fill(L, b, e);
    }
}

/**
 * Make the child list of an element's box again; its child boxes are reused if reuse is set.
 * @param L (Layout*)
 * @param e (Element*)
 * @param reuse (bool)
 * @return (void)
 */
static void rebuild(Layout* L, Element* e, bool reuse) {
    LBox *b = LB(e->n.box), *in = inner_of(b), trash = {0};
    for (Node* k = flat_first(&e->n); k && !L->recount; k = flat_next(k))
        L->recount = is_el(k);
    if (e->n.dirty_tree || e->tag == T_li || e->tag == T_ol)
        L->recount = true;
    in->remade = b->remade = L->update_no;
    ly_regraft(L, in);
    ly_regraft(L, b);
    L->rebordered = true;
    bool outer    = no_reuse;
    if (!reuse)
        no_reuse = true;
    trash.b.kind = BOX_BLOCK;
    trash.b.cs   = b->b.cs;
    while (in->b.first)
        ly_append(&trash, LB(in->b.first));
    if (in != b)
        for (LBox *c = LB(b->b.first), *nx; c; c = nx) {
            nx = ly_next(c);
            if (c != in)
                ly_append(&trash, c);
        }
    ly_lines_drop(in);
    ly_ifc_free(in);
    fill(L, b, e);
    while (trash.b.first)
        ly_box_free(L, LB(trash.b.first));
    no_reuse = outer;
    ly_dirty_inline(L, in);
    ly_dirty_inline(L, b);
    if (b->b.is_replaced || b->is_control)
        ly_dirty(L, b);
}

/**
 * Tell whether b still sits where its node was before, outside the element box own.
 * @param b (const LBox*)
 * @param own (LBox*)
 * @return (bool)
 */
static bool moved_in(const LBox* b, LBox* own) {
    const LBox* p = ly_parent(b);
    while (p && p->b.anonymous)
        p = ly_parent(p);
    return p != own && p != inner_of(own);
}

/**
 * Tell whether a node without a box has boxes below it, as after display: contents.
 * @param L (const Layout*)
 * @param p (Node*)
 * @return (bool)
 */
static bool holds_boxes(const Layout* L, Node* p) {
    for (size_t i = 0; i < L->loose.n; i++)
        if (node_contains(p, L->loose.p[i]))
            return true;
    for (Node* n = flat_first(p); n;) {
        if (n->box)
            return true;
        Node* k = flat_first(n);
        while (!k && n != p) {
            k = flat_next(n);
            if (!k)
                n = flat_parent(n);
            if (!n)
                return false;
        }
        n = k;
    }
    return false;
}

/**
 * Tell whether a dirty child needs the child list of own rebuilt; changed text is only marked.
 * @param L (Layout*)
 * @param p (Node*)
 * @param own (LBox*)
 * @return (bool)
 */
static bool list_changed(Layout* L, Node* p, LBox* own) {
    for (Node* n = flat_first(p); n; n = flat_next(n)) {
        if (!n->dirty_tree && !n->dirty_child_tree)
            continue;
        if (is_text(n)) {
            if (!n->dirty_tree)
                continue;
            LBox* t = n->box;
            Str s   = buf_str(&as_text(n)->data);
            if (!t || t->next_piece || all_space(s) || moved_in(t, own))
                return true;
            ly_dirty_inline(L, t);
            continue;
        }
        if (!is_el(n))
            continue;
        Element* e        = (Element*)n;
        ComputedStyle* cs = style_of(L->se, e);
        Kind k            = cs ? kind_of(L, e, cs) : (Kind){.none = true};
        LBox* b           = n->box;
        if (k.none) {
            if (b || holds_boxes(L, n))
                return true;
            continue;
        }
        if (k.contents) {
            if (b || n->dirty_tree || list_changed(L, n, own))
                return true;
            continue;
        }
        if (!b || !same_box(b, k) || moved_in(b, own) || e->state & EL_ON_TOP)
            return true;
        if (b->b.prev && b->b.prev->node == n && b->b.prev->pseudo == PSEUDO_BACKDROP + 1)
            return true;
    }
    return false;
}

/**
 * Update the dirty children of a node whose child list stays as it is.
 * @param L (Layout*)
 * @param p (Node*)
 * @return (void)
 */
static void update_kids(Layout* L, Node* p) {
    for (Node* n = flat_first(p); n; n = flat_next(n)) {
        if (!is_el(n) || (!n->dirty_tree && !n->dirty_child_tree))
            continue;
        if (n->box)
            update(L, (Element*)n);
        else if (((Element*)n)->style &&
                 ((ComputedStyle*)((Element*)n)->style)->display == DISP_CONTENTS)
            update_kids(L, n);
    }
}

/**
 * Bring the box of an element and what is below it up to date with the DOM.
 * @param L (Layout*)
 * @param e (Element*)
 * @return (void)
 */
static void update(Layout* L, Element* e) {
    LBox* b           = e->n.box;
    ComputedStyle* cs = style_of(L->se, e);
    if (e->n.dirty_tree)
        b->b.colspan = 0;
    if (b->b.cs != cs) {
        ly_set_style(L, b, cs);
        LBox* in = inner_of(b);
        if (in != b) {
            ly_set_style(L, in, cs);
            ly_refresh(in);
        }
        ly_refresh(b);
        L->relinked = true;
    }
    if (e->n.dirty_tree || b->has_first_letter || b->b.is_replaced || b->is_control ||
        list_changed(L, &e->n, b))
        rebuild(L, e, !b->has_first_letter);
    else
        update_kids(L, &e->n);
}

/**
 * Tell whether the boxes from a up to end hold nothing in flow but white space.
 * @param a (const LBox*)
 * @param end (const LBox*)
 * @return (bool)
 */
static bool only_space(const LBox* a, const LBox* end) {
    for (const LBox* c = a; c != end; c = ly_next(c)) {
        if (c->b.oof)
            continue;
        if (c->b.kind != BOX_TEXT || c->gen)
            return false;
        if (!all_space(buf_str(&as_text(c->b.node)->data)))
            return false;
    }
    return true;
}

/**
 * Wraps every run of children for which `ok` is false. Runs of white space vanish.
 * @param L (Layout*)
 * @param p (LBox*)
 * @param ok (bool (*)(const LBox*))
 * @param k (BoxKind)
 * @param d (Display)
 * @return (void)
 */
static void wrap_runs(Layout* L, LBox* p, bool (*ok)(const LBox*), BoxKind k, Display d) {
    for (LBox* c = LB(p->b.first); c;) {
        if (ok(c) || c->b.oof) {
            c = ly_next(c);
            continue;
        }
        LBox* end = c;
        while (end && !ok(end))
            end = ly_next(end);
        if (only_space(c, end)) {
            while (c != end) {
                LBox* nx = ly_next(c);
                if (!c->b.oof)
                    ly_box_free(L, c);
                c = nx;
            }
            continue;
        }
        LBox* w = anon(L, p, k, d);
        ly_insert(p, w, c);
        ly_set_style(L, w, w->b.cs);
        while (c != end) {
            LBox* nx = ly_next(c);
            adopt(L, w, c, NULL);
            c = nx;
        }
        fixup(L, w);
        ly_refresh(w);
    }
}

/**
 * Tell whether a box can be a child of a table before rows get their sections.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool ok_table(const LBox* c) {
    return c->b.kind == BOX_TABLE_SECTION || c->b.kind == BOX_TABLE_ROW ||
           c->b.kind == BOX_TABLE_COL || c->b.kind == BOX_TABLE_CAPTION;
}

/**
 * Tell whether a box can be a child of a table in the end.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool ok_table2(const LBox* c) { return ok_table(c) && c->b.kind != BOX_TABLE_ROW; }

/**
 * Tell whether a box can be a child of a table section.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool ok_section(const LBox* c) { return c->b.kind == BOX_TABLE_ROW; }

/**
 * Tell whether a box can be a child of a table row.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool ok_row(const LBox* c) { return c->b.kind == BOX_TABLE_CELL; }

/**
 * Tell whether a box can be a flex or grid item as it is.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool ok_item(const LBox* c) { return c->is_block_level; }

/**
 * Wrap runs of table parts that stand outside a table in an anonymous table (CSS 2 17.2.1).
 * @param L (Layout*)
 * @param p (LBox*)
 * @return (void)
 */
static void wrap_tables(Layout* L, LBox* p) {
    for (LBox* c = LB(p->b.first); c;) {
        if (!internal_table(c->b.kind) || c->b.oof || c->b.is_float) {
            c = ly_next(c);
            continue;
        }
        LBox *last = c, *end;
        for (LBox* n = c; n; n = ly_next(n)) {
            if (internal_table(n->b.kind))
                last = n;
            else if (!only_space(n, ly_next(n)))
                break;
        }
        end                  = ly_next(last);
        bool inl             = p->b.kind == BOX_INLINE;
        LBox* w              = anon(L, p, BOX_TABLE_WRAPPER, inl ? DISP_INLINE_TABLE : DISP_TABLE);
        w->b.is_inline_level = inl;
        w->is_block_level    = !inl;
        w->shrinks           = true;
        ly_insert(p, w, c);
        LBox* t = anon(L, w, BOX_TABLE, DISP_TABLE);
        ly_append(w, t);
        ly_set_style(L, w, w->b.cs);
        ly_set_style(L, t, t->b.cs);
        while (c != end) {
            LBox* nx = ly_next(c);
            adopt(L, t, c, NULL);
            c = nx;
        }
        fixup(L, t);
        ly_refresh(t);
        ly_refresh(w);
    }
}

/**
 * Add the anonymous boxes that the kind of b demands between it and its children.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
static void fixup(Layout* L, LBox* b) {
    switch (b->b.kind) {
    case BOX_TABLE:
        wrap_runs(L, b, ok_table, BOX_TABLE_ROW, DISP_TABLE_ROW);
        wrap_runs(L, b, ok_table2, BOX_TABLE_SECTION, DISP_TABLE_ROW_GROUP);
        for (LBox *c = LB(b->b.first), *nx, *w = ly_parent(b);
             c && w && w->b.kind == BOX_TABLE_WRAPPER; c = nx) {
            nx = ly_next(c);
            if (c->b.kind == BOX_TABLE_CAPTION || c->b.oof)
                adopt(L, w, c, b);
        }
        return;
    case BOX_TABLE_SECTION:
        wrap_runs(L, b, ok_section, BOX_TABLE_ROW, DISP_TABLE_ROW);
        return;
    case BOX_TABLE_ROW:
        wrap_runs(L, b, ok_row, BOX_TABLE_CELL, DISP_TABLE_CELL);
        return;
    case BOX_TABLE_COL:
        for (LBox *c = LB(b->b.first), *nx; c; c = nx) {
            nx = ly_next(c);
            if (c->b.kind != BOX_TABLE_COL)
                ly_box_free(L, c);
        }
        return;
    case BOX_INLINE:
        wrap_tables(L, b);
        return;
    case BOX_REPLACED:
    case BOX_SVG_ROOT:
    case BOX_TEXT:
    case BOX_BR:
    case BOX_TABLE_WRAPPER:
        return;
    case BOX_FLEX:
    case BOX_GRID:
        wrap_tables(L, b);
        wrap_runs(L, b, ok_item, BOX_BLOCK, DISP_BLOCK);
        return;
    default:
        break;
    }
    wrap_tables(L, b);
    bool blocks = false, inlines = false;
    EACH_CHILD (c, b)
        if (blocky(c) && c->b.kind != BOX_MARKER)
            blocks = true;
        else if (c->b.is_inline_level)
            inlines = true;
    b->b.has_inline_children = inlines && !blocks;
    if (!inlines || !blocks)
        return;
    for (LBox* c = LB(b->b.first); c;) {
        if (!c->b.is_inline_level) {
            c = ly_next(c);
            continue;
        }
        LBox *end = c, *last = c;
        while (end && (!blocky(end) || end->b.kind == BOX_MARKER)) {
            last = end;
            end  = ly_next(end);
        }
        (void)last;
        if (only_space(c, end) && !keeps_space(c->b.cs)) {
            while (c != end) {
                LBox* nx = ly_next(c);
                if (!c->b.oof)
                    ly_box_free(L, c);
                c = nx;
            }
            continue;
        }
        LBox* w = anon(L, b, BOX_BLOCK, DISP_BLOCK);
        ly_insert(b, w, c);
        ly_set_style(L, w, w->b.cs);
        while (c != end) {
            LBox* nx = ly_next(c);
            if (c->b.kind != BOX_MARKER)
                adopt(L, w, c, NULL);
            c = nx;
        }
        w->b.has_inline_children = true;
        ly_refresh(w);
    }
}

/**
 * Return the style a box should have now; relayout says whether its change needs layout.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param relayout (bool*)
 * @return (ComputedStyle*)
 */
static ComputedStyle* wanted_style(Layout* L, LBox* b, bool* relayout) {
    LBox* p = ly_parent(b);
    Node* n = b->b.node;
    if (b->b.kind == BOX_TEXT) {
        if (b->gen || b->b.anonymous) {
            *relayout = p->b.needs_layout;
            return p->b.cs;
        }
        if (p->b.pseudo) {
            *relayout = p->b.needs_layout;
            return p->b.cs;
        }
        Element* e = as_el(flat_parent(n));
        *relayout  = n->dirty_layout || (e && e->n.dirty_layout);
        return e && e->style ? e->style : b->b.cs;
    }
    if (b->nested_marker) {
        *relayout = p->b.needs_layout;
        return ly_anon_style(L, p, DISP_INLINE);
    }
    if (b->b.pseudo) {
        *relayout         = n && n->dirty_layout;
        ComputedStyle* cs = n ? style_of_pseudo(L->se, (Element*)n, b->b.pseudo - 1) : NULL;
        if (cs && b->b.pseudo == PSEUDO_FIRST_LETTER + 1)
            cs = ly_letter_style(L, b, cs);
        return cs ? cs : b->b.cs;
    }
    if (n) {
        *relayout         = n->dirty_layout;
        ComputedStyle* cs = ((Element*)n)->style;
        return cs ? cs : b->b.cs;
    }
    *relayout = p->b.needs_layout;
    return ly_anon_style(L, p, b->b.cs->display);
}

/**
 * ::first-line of a block without lines of its own is about the first line in its first block.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
static void sync_first_line(Layout* L, LBox* b) {
    LBox* p = ly_parent(b);
    if (!block_container(b))
        return;
    ComputedStyle *own = is_el(b->b.node) && !b->b.pseudo
                             ? style_of_pseudo(L->se, (Element*)b->b.node, PSEUDO_FIRST_LINE)
                             : NULL,
                  *s   = own;
    if (!own && p->first_line && b->b.kind == BOX_BLOCK && !b->b.is_float && !b->b.oof &&
        !p->b.has_inline_children) {
        LBox* q = LB(b->b.prev);
        while (q && (q->b.is_float || q->b.oof || q->b.kind == BOX_MARKER))
            q = LB(q->b.prev);
        if (!q)
            s = ly_merge_style(L, p->first_line, p->b.cs, b->b.cs);
    }
    if (s == b->first_line)
        return;
    style_ref(s);
    style_unref(b->first_line);
    b->first_line = s;
    if (b->b.has_inline_children) {
        b->ifc_dirty = true;
        ly_dirty(L, b);
    }
}

/**
 * Give the items of kept inline content the styles its boxes have now.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
static void sync_items(Layout* L, LBox* b) {
    if (!b->ifc || b->ifc_dirty)
        return;
    bool any = false;
    for (int k = 0; k < b->ifc->n; k++) {
        Item* it = &b->ifc->items[k];
        if (it->cs != it->box->b.cs) {
            it->cs = it->box->b.cs;
            any    = true;
        }
    }
    if (any && b->ifc1)
        ly_dirty_inline(L, b);
}

/**
 * Note the inline content that b, which got another style, is in or holds.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
static void note_items(Layout* L, LBox* b) {
    for (LBox* p = b; p; p = ly_parent(p)) {
        if (p->ifc && !p->ifc->stale) {
            vec_push(&L->stale, p);
            p->ifc->stale = true;
        }
        if (p != b && p->b.kind != BOX_INLINE)
            return;
    }
}

/**
 * Bring the items of all inline content up to date after some boxes got another style.
 * @param L (Layout*)
 * @param all (bool): any box may have, not just the noted ones
 * @return (void)
 */
static void sync_all_items(Layout* L, bool all) {
    for (size_t i = 0; i < L->stale.n; i++) {
        L->stale.p[i]->ifc->stale = false;
        sync_items(L, L->stale.p[i]);
    }
    L->stale.n = 0;
    for (LBox* b = all ? L->root : NULL; b; b = ly_walk(b, L->root))
        sync_items(L, b);
    L->restyled = false;
}

/**
 * What ly_survey() goes by.
 * @param b (const LBox*)
 * @return (u32)
 */
static u32 facts(const LBox* b) {
    const ComputedStyle* s = b->b.cs;
    bool tf = s->motion || s->ntransform || s->indiv_transform[0] || s->indiv_transform[1] ||
              s->indiv_transform[2];
    return (u32)(b->b.establishes_bfc | ly_is_abs_cb(b) << 1 | ly_is_fixed_cb(b) << 2 |
                 (s->position == POS_STICKY) << 3 | tf << 4);
}

/**
 * Tell whether nothing in the subtree of a node has another style or is marked for layout.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_clean(const Node* n) {
    return !(n->restyled | n->child_restyled | n->dirty_layout | n->dirty_child_layout |
             n->dirty_tree | n->dirty_child_tree);
}

/**
 * Nothing in the subtree of b, the box of an element, can have another style or be marked for
 * layout.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool untouched(const LBox* b) {
    const Node* n = b->b.node;
    return b->synced && is_el(n) && n->box == b && is_clean(n) && b->pwm == ly_parent(b)->wm;
}

/**
 * Give a box another style, and note what of its surroundings has to be looked at for that.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param cs (ComputedStyle*)
 * @param relayout (bool)
 * @return (void)
 */
static void give_style(Layout* L, LBox* b, ComputedStyle* cs, bool relayout) {
    const u32 was = facts(b);
    if (cs != b->b.cs)
        note_items(L, b);
    ly_set_style(L, b, cs);
    if (relayout)
        ly_refresh(b);
    const u32 now = facts(b);
    if (was != now || el_is(b->b.node, T_html) || el_is(b->b.node, T_body)) {
        L->relinked = L->moved = true;
        ly_touch(b);
    }
    if ((was | now) & 16)
        vec_push(&L->turned, b);
}

/**
 * Tell whether the elements among the children of p have boxes in the order of the document, and
 * the other boxes in there need no work either.
 * @param L (const Layout*)
 * @param p (const LBox*)
 * @return (bool)
 */
static bool goes_by_nodes(const Layout* L, const LBox* p) {
    const Node* n = p->b.node;
    return p->remade != L->update_no && is_el(n) && n->box == p && !((const Element*)n)->shadow &&
           !(n->doc->transition && n->doc->transition->n.parent == n) &&
           !(n->restyled | n->dirty_layout | n->dirty_tree) && !el_is(n, T_fieldset) &&
           (p->b.kind == BOX_BLOCK || p->b.kind == BOX_TABLE_SECTION);
}

/**
 * Return the next box after b, which is untouched, that may need work; NULL when none does. Going
 * by the nodes leaves the boxes of many siblings out of the cache.
 * @param L (const Layout*)
 * @param b (LBox*)
 * @return (LBox*)
 */
static LBox* next_touched(const Layout* L, LBox* b) {
    LBox* p = ly_parent(b);
    if (!L->first_lines && b->b.node->parent == p->b.node && goes_by_nodes(L, p)) {
        const Node* n = b->b.node->next;
        while (n && is_clean(n))
            n = n->next;
        if (!n)
            return ly_walk_skip(p, L->root);
        LBox* to = n->box;
        if (to && is_el(n) && ly_parent(to) == p && to->order > b->order)
            return to;
    }
    while (b->b.next && !L->first_lines && untouched(LB(b->b.next)))
        b = LB(b->b.next);
    return ly_walk_skip(b, L->root);
}

/**
 * Give all boxes their current styles and mark what has to be laid out again.
 * @param L (Layout*)
 * @return (void)
 */
static void sync_styles(Layout* L) {
    bool any         = L->doc->n.dirty_child_layout || L->doc->n.dirty_layout;
    const bool built = L->restyled;
    const bool lines = style_uses_pseudo(L->se, PSEUDO_FIRST_LINE);
    L->first_lines |= lines;
    for (LBox *b = ly_walk(L->root, L->root), *next; b; b = next) {
        if (!L->order_old)
            ly_ahead(L->order.p, L->order.n, b->order / L->stride + 7);
        if (!L->all && untouched(b)) {
            ComputedStyle* was = b->first_line;
            if (L->first_lines)
                sync_first_line(L, b);
            if (b->first_line == was) {
                next = next_touched(L, b);
                continue;
            }
        }
        bool relayout     = false;
        ComputedStyle* cs = wanted_style(L, b, &relayout);
        bool turned       = b->pwm != ly_parent(b)->wm;
        if (turned)
            relayout = any = true;
        if (cs->direction != b->b.cs->direction || cs->writing_mode != b->b.cs->writing_mode)
            L->recount = true;
        if (cs != b->b.cs || turned)
            give_style(L, b, cs, relayout);
        if (any && relayout) {
            if (b->b.is_replaced)
                ly_replaced_info(L, b);
            ly_dirty_inline(L, b);
            if (b->b.kind != BOX_TEXT && b->b.kind != BOX_INLINE) {
                b->ifc_dirty = true;
                ly_dirty(L, b);
            }
        }
        if (L->first_lines)
            sync_first_line(L, b);
        b->synced = true;
        next      = ly_walk(b, L->root);
    }
    L->first_lines = lines;
    sync_all_items(L, built);
    for (LBox* b = L->rooms ? L->root : NULL; b; b = ly_walk(b, L->root))
        if (b->orth)
            ly_dirty(L, b);
    L->rooms = false;
    ly_survey(L);
    if (L->recount)
        ly_counters(L);
}

/**
 * Clear the dirty bits of a document, going only where some are set.
 * @param doc (Node*)
 * @return (void)
 */
static void clear_bits(Node* doc) {
    Node* apart = ((Document*)doc)->transition ? &((Document*)doc)->transition->n : NULL;
    for (Node* n = apart; n; n = node_next(n, apart))
        n->dirty_layout = n->dirty_child_layout = n->dirty_tree = n->dirty_child_tree =
            n->restyled = n->child_restyled = 0;
    for (Node* n = doc; n;) {
        bool in = n->dirty_child_layout || n->dirty_child_tree || n->dirty_layout ||
                  n->dirty_tree || n->child_restyled || n->is_shadow_root;
        n->dirty_layout = n->dirty_child_layout = n->dirty_tree = n->dirty_child_tree =
            n->restyled = n->child_restyled = 0;
        if (in && is_el(n) && ((Element*)n)->shadow) {
            n = ((Element*)n)->shadow;
            continue;
        }
        if (in && n->first) {
            n = n->first;
            continue;
        }
        while (n && n != doc) {
            if (n->is_shadow_root) {
                Node* h = &((ShadowRoot*)n)->host->n;
                if (h->first) {
                    n = h->first;
                    break;
                }
                n = h;
            }
            if (n->next) {
                n = n->next;
                break;
            }
            n = n->parent;
        }
        if (n == doc)
            return;
    }
}

/**
 * White space alone has a box only where it is preserved, so a new `white-space` may mean new
 * boxes.
 * @param L (Layout*)
 * @param doc (Node*)
 * @return (void)
 */
static void mark_kept_space(Layout* L, Node* doc) {
    for (Node* n = doc; n;) {
        if (is_el(n) && n->dirty_layout && !n->dirty_tree) {
            const ComputedStyle* cs = style_of(L->se, (Element*)n);
            const LBox* b           = n->box;
            if (cs &&
                (b ? keeps_space(cs) != keeps_space(b->b.cs) : cs->display == DISP_CONTENTS)) {
                n->dirty_tree = 1;
                for (Node* p = flat_parent(n); p && !p->dirty_child_tree; p = flat_parent(p))
                    p->dirty_child_tree = 1;
                doc->dirty_child_tree = 1;
            }
        }
        Node* k = n->dirty_child_layout || n == doc ? flat_first(n) : NULL;
        while (!k && n && n != doc) {
            k = flat_next(n);
            if (!k)
                n = flat_parent(n);
        }
        n = k;
    }
}

/**
 * The viewport box outlives its content: with `display: contents` on the root it has lines and
 * inline items of its own, and they point to the boxes.
 * @param L (Layout*)
 * @return (void)
 */
static void empty_root(Layout* L) {
    L->relinked = true;
    while (L->root->b.first)
        ly_box_free(L, LB(L->root->b.first));
    ly_lines_drop(L->root);
    ly_ifc_free(L->root);
}

/**
 * Bring the box tree up to date with the DOM and styles, and clear the dirty bits.
 * @param L (Layout*)
 * @return (void)
 */
void ly_build(Layout* L) {
    Document* d   = L->doc;
    Element* root = doc_element(d);
    L->update_no++;
    L->quirks         = d->quirks == QUIRKS_YES;
    L->limited_quirks = d->quirks == QUIRKS_LIMITED;
    ComputedStyle* rs = root ? style_of(L->se, root) : NULL;
    if (L->merged.n > 500 + 2 * L->merged_live && L->root) {
        empty_root(L);
        ly_merged_free(L);
        L->merged_live = 0;
        L->all         = true;
    }
    if (!L->root) {
        ComputedStyle* vs =
            rs ? style_anonymous(rs, DISP_BLOCK) : style_anonymous(NULL, DISP_BLOCK);
        L->root = ly_box_new(L, BOX_VIEWPORT, vs, &d->n);
        style_unref(vs);
        L->root->b.establishes_bfc = true;
        L->root->is_block_level    = true;
        L->root->priv              = xmalloc(sizeof(Layout*));
        *(Layout**)L->root->priv   = L;
        L->all                     = true;
    }
    Element* body     = doc_body(d);
    ComputedStyle* ws = body && style_of(L->se, body) &&
                                ((ComputedStyle*)style_of(L->se, body))->display != DISP_NONE
                            ? style_of(L->se, body)
                            : rs;
    if (ws && rs && (rs->contain || ws->contain))
        ws = rs;
    u8 wm = ws ? ly_wm(ws) : 0;
    if (L->root->wm != wm) {
        L->root->wm = wm;
        L->all      = true;
    }
    if (d->n.dirty_child_layout && !L->all)
        mark_kept_space(L, &d->n);
    bool changed = L->all || L->tree_changed || d->n.dirty_tree || d->n.dirty_child_tree;
    no_reuse     = false;
    if (L->all)
        empty_root(L);
    if (changed) {
        Gen g     = {.L = L, .into = L->root};
        Kind k    = rs ? kind_of(L, root, rs) : (Kind){.none = true};
        LBox* b   = root ? LB(root->n.box) : NULL;
        bool keep = b && !k.none && !k.contents && same_box(b, k) && L->root->b.first == &b->b &&
                    !(root->state & EL_ON_TOP);
        if (keep)
            update(L, root);
        else {
            empty_root(L);
            if (root)
                generate(&g, &d->n, L->root->b.cs);
            fixup(L, L->root);
            ly_dirty_inline(L, L->root);
        }
        ly_survey(L);
        if (L->recount || L->all || L->tree_changed)
            ly_counters(L);
        L->recount = false;
    }
    sync_styles(L);
    ly_rot_sweep(L);
    clear_bits(&d->n);
    L->all = L->tree_changed = L->recount = false;
}
