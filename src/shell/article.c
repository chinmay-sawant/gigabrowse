#include "article.h"
#include <stdio.h>

#define MAX_DEPTH 200

typedef struct Flow {
    Element *box, *para;
    Node* from;
    bool direct;
    int breaks;
    bool apart;
} Flow;

typedef struct Make {
    const ArtScan* s;
    const ArtInfo* info;
    Document* d;
    Str base;
    Arena a;
    Element* body;
    ArtPairs* pairs;
    Map targets;
    Map pics;
    Atom id;
    bool begun;
    bool opened;
    int early;
    VEC(ArtPair) held;
} Make;

static void copy_children(Make* m, Flow* f, Element* line, u32 at, int depth);

/**
 * Remember where an element of the copy comes from.
 * @param m (Make*)
 * @param from (Node*)
 * @param to (Element*)
 * @return (void)
 */
static void pair(Make* m, Node* from, Element* to) {
    if (!m->pairs || !from)
        return;
    from->pins++;
    vec_push(m->pairs, (ArtPair){from, to});
}

/**
 * Make an element, which gets the id that waits for one.
 * @param m (Make*)
 * @param tag (Atom)
 * @return (Element*)
 */
static Element* make(Make* m, Atom tag) {
    Element* e = el_new(m->d, NS_HTML, tag);
    if (m->id)
        el_set(e, A_id, atom_str(m->id));
    m->id = 0;
    return e;
}

/**
 * Tell whether an element has text or a picture in it.
 * @param e (Element*)
 * @return (bool)
 */
static bool has_content(Element* e) {
    for (Node* n = e->n.first; n; n = node_next(n, &e->n)) {
        if (el_is(n, T_img) || el_is(n, T_hr) || (is_el(n) && ((Element*)n)->ns == NS_SVG))
            return true;
        if (is_text(n) && str_trim(buf_str(&as_text(n)->data)).n)
            return true;
    }
    return false;
}

/**
 * Give a block of the article the direction and language that its source has from around it.
 * @param from (const Node*)
 * @param to (Element*)
 * @return (void)
 */
static void inherit_speech(const Node* from, Element* to) {
    static const u16 names[] = {A_dir, A_lang};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        for (const Node* n = from; n && !el_is(n, T_html) && !el_has(to, names[i]); n = n->parent)
            if (is_el(n) && el_has((const Element*)n, names[i]))
                el_set(to, names[i], el_get((const Element*)n, names[i]));
}

/**
 * Put a finished block into a flow; an empty one is dropped.
 * @param m (Make*)
 * @param f (Flow*)
 * @param e (Element*)
 * @param from (Node*)
 * @return (void)
 */
static void put(Make* m, Flow* f, Element* e, Node* from) {
    if (!has_content(e) && e->tag != T_hr)
        return;
    if (f->box == m->body)
        inherit_speech(from, e);
    if (e->tag == T_figure && f->box == m->body && !m->begun && m->early++) {
        vec_push(&m->held, (ArtPair){from, e});
        return;
    }
    node_append(&f->box->n, &e->n);
    pair(m, from, e);
}

/**
 * Put in the figures that were held back, now that the text has begun or is over.
 * @param m (Make*)
 * @return (void)
 */
static void put_held(Make* m) {
    for (size_t i = 0; i < m->held.n; i++) {
        node_append(&m->body->n, &m->held.p[i].to->n);
        pair(m, m->held.p[i].from, m->held.p[i].to);
    }
    m->held.n = 0;
}

/**
 * Tell whether a paragraph is only a label around the text, such as the word Advertisement.
 * @param s (Str) trimmed
 * @return (bool)
 */
static bool is_label(Str s) {
    static const char* const labels[] = {"advertisement",
                                         "ad",
                                         "sponsored",
                                         "share",
                                         "save",
                                         "share this article",
                                         "read more",
                                         "print",
                                         "copy link",
                                         "listen",
                                         "follow",
                                         "loading...",
                                         "skip advertisement",
                                         "story continues below advertisement",
                                         "copied!"};
    for (size_t i = 0; i < ARRAY_LEN(labels); i++)
        if (str_ieq(s, str_c(labels[i])))
            return true;
    return false;
}

/**
 * End the paragraph of a flow. Short lines before the first real paragraph (names, dates, times to
 * read) are dropped: the head of the reader has them.
 * @param m (Make*)
 * @param f (Flow*)
 * @return (void)
 */
static void end_para(Make* m, Flow* f) {
    Element* p = f->para;
    f->para    = NULL;
    f->breaks  = 0;
    if (!p)
        return;
    while (el_is(p->n.last, T_br))
        node_remove(p->n.last);
    Buf t = {0};
    node_text_content(&p->n, &t);
    Str s     = str_trim(buf_str(&t));
    bool top  = f->box == m->body;
    bool keep = !is_label(s) && (!top || m->begun || m->opened || s.n >= 60);
    m->begun  = m->begun || (top && s.n >= 60);
    buf_free(&t);
    if (keep)
        put(m, f, p, f->from);
    if (m->begun)
        put_held(m);
}

/**
 * Tell whether an element of the copy has lines of text right in it.
 * @param e (const Element*)
 * @return (bool)
 */
static bool has_lines(const Element* e) {
    return e->tag == T_li || e->tag == T_td || e->tag == T_th || e->tag == T_dd || e->tag == T_dt ||
           e->tag == T_figcaption || e->tag == T_caption || (e->tag >= T_h1 && e->tag <= T_h6);
}

/**
 * Tell whether an element ends with a block, or is empty.
 * @param e (const Element*)
 * @return (bool)
 */
static bool blocks_last(const Element* e) {
    static const u16 tags[] = {T_p,          T_ul,     T_ol,  T_dl, T_pre,
                               T_blockquote, T_figure, T_div, T_br, T_img};
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        if (el_is(e->n.last, tags[i]))
            return true;
    return !e->n.last;
}

/**
 * Return the element that text and parts of a line go into, beginning a paragraph if need be.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*) the innermost open part of the line, or NULL
 * @param from (Node*)
 * @return (Element*)
 */
static Element* into(Make* m, Flow* f, Element* line, Node* from) {
    bool apart = f->apart && !line && has_lines(f->box) && !blocks_last(f->box);
    if (!line)
        f->apart = false;
    if (apart && f->box->tag == T_figcaption)
        node_append(&f->box->n, text_new(m->d, S(" ")));
    else if (apart)
        node_append(&f->box->n, &make(m, T_br)->n);
    if (line || f->direct)
        return line ? line : f->box;
    if (!f->para) {
        f->para = make(m, T_p);
        f->from = from;
    }
    return f->para;
}

/**
 * Copy a text node.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*)
 * @param n (Node*)
 * @return (void)
 */
static void copy_text(Make* m, Flow* f, Element* line, Node* n) {
    Str s         = buf_str(&as_text(n)->data);
    bool blank    = !str_trim(s).n;
    Element* here = line ? line : f->direct ? f->box : f->para;
    if (blank && !line && (!here || !here->n.last || f->apart || (f->direct && !has_lines(here))))
        return;
    if (!blank)
        f->breaks = 0;
    if (s.n)
        node_append(&into(m, f, line, n)->n, text_new(m->d, s));
}

/**
 * Copy a <br>; two in a row end a paragraph.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*)
 * @param n (Node*)
 * @return (void)
 */
static void copy_break(Make* m, Flow* f, Element* line, Node* n) {
    if (!line && !f->direct && (!f->para || ++f->breaks > 1)) {
        end_para(m, f);
        return;
    }
    Element* to = into(m, f, line, n);
    if (to->n.last)
        node_append(&to->n, &make(m, T_br)->n);
}

/**
 * Return the tag that a part of a line gets in the copy, 0 for one that leaves no trace.
 * @param e (const Element*)
 * @return (Atom)
 */
static Atom line_tag(const Element* e) {
    static const u16 same[] = {T_a,    T_em,   T_strong, T_b,   T_i,    T_code, T_sub,
                               T_sup,  T_mark, T_kbd,    T_s,   T_del,  T_ins,  T_abbr,
                               T_cite, T_q,    T_small,  T_var, T_samp, T_u,    T_dfn,
                               T_ruby, T_rt,   T_rp,     T_rb,  T_wbr};
    if (e->ns != NS_HTML)
        return 0;
    for (size_t i = 0; i < ARRAY_LEN(same); i++)
        if (e->tag == same[i])
            return e->tag;
    if (e->tag == T_strike || e->tag == T_tt)
        return e->tag == T_tt ? T_code : T_s;
    const ComputedStyle* cs = e->style;
    const Element* up       = is_el(e->n.parent) ? (const Element*)e->n.parent : NULL;
    const ComputedStyle* ps = up ? up->style : NULL;
    if (e->tag != T_span || !cs || !ps)
        return 0;
    if (cs->font_weight >= 600 && ps->font_weight < 600)
        return T_strong;
    return cs->font_style && !ps->font_style ? T_em : 0;
}

/**
 * Give a link of the copy its address: the part of the article it leads to, or a page of the web.
 * @param m (Make*)
 * @param from (const Element*)
 * @param to (Element*)
 * @return (bool) false when it leads nowhere
 */
static bool copy_href(Make* m, const Element* from, Element* to) {
    Str h = str_trim(el_get(from, A_href));
    if (!h.n)
        return false;
    Str u      = url_resolve(&m->a, m->base, h);
    bool local = str_starts(u, S("file:///")) && str_starts(m->s->base, S("file:///"));
    if (!str_starts(u, S("https://")) && !str_starts(u, S("http://")) && !local)
        return false;
    bool here = str_starts(u, m->s->base) && u.n > m->s->base.n + 1 && u.p[m->s->base.n] == '#';
    el_set(to, A_href, here ? str_sub(u, m->s->base.n, u.n) : u);
    return true;
}

/**
 * Set one of the attributes that say something about a part of the text.
 * @param from (const Element*)
 * @param to (Element*)
 * @return (void)
 */
static void copy_attrs(const Element* from, Element* to) {
    static const u16 names[] = {A_dir, A_lang, A_title};
    static const u16 cells[] = {A_colspan, A_rowspan};
    static const u16 lists[] = {A_start, A_reversed, A_value, A_type};
    bool cell                = to->tag == T_td || to->tag == T_th;
    bool list                = to->tag == T_ol || to->tag == T_li;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (el_has(from, names[i]) && (names[i] != A_title || to->tag == T_abbr))
            el_set(to, names[i], el_get(from, names[i]));
    for (size_t i = 0; cell && i < ARRAY_LEN(cells); i++)
        if (el_has(from, cells[i]))
            el_set(to, cells[i], el_get(from, cells[i]));
    for (size_t i = 0; list && i < ARRAY_LEN(lists); i++)
        if (el_has(from, lists[i]))
            el_set(to, lists[i], el_get(from, lists[i]));
}

/**
 * Tell whether a link is only a sign beside a heading that leads to the heading.
 * @param n (const ArtNode*)
 * @return (bool)
 */
static bool is_anchor_sign(const ArtNode* n) {
    if (!el_is(&n->e->n, T_a) || n->pics || n->text > 4)
        return false;
    Buf t = {0};
    node_text_content(&n->e->n, &t);
    Str s     = str_trim(buf_str(&t));
    bool sign = str_eq(s, S("#")) || str_eq(s, S("\xC2\xB6")) || str_eq(s, S("\xC2\xA7")) ||
                str_eq(s, S("\xF0\x9F\x94\x97"));
    buf_free(&t);
    return sign;
}

/**
 * Make the copy of a formula that is to become text: its source, marked as such.
 * @param m (Make*)
 * @param e (Element*)
 * @return (Element*) or NULL
 */
static Element* formula_text(Make* m, Element* e) {
    Buf tex    = {0};
    bool block = false;
    Element* c = art_tex(e, &block, &tex) ? make(m, T_code) : NULL;
    if (c) {
        el_set(c, A_class, block ? S("texblock") : S("tex"));
        node_append(&c->n, text_new(m->d, buf_str(&tex)));
    }
    buf_free(&tex);
    return c;
}

/**
 * Copy a picture that stands in a line: one with letters for a description becomes these, a formula
 * stays a picture, and other small ones are left out.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*)
 * @param e (Element*)
 * @return (void)
 */
static void copy_small_pic(Make* m, Flow* f, Element* line, Element* e) {
    static const char* const math[] = {"mwe", "math", "latex", "tex", NULL};
    Str alt                         = el_get(e, A_alt);
    if (!art_words(e, math)) {
        if (alt.n && alt.n <= 24 && (u8)alt.p[0] >= 0x80)
            node_append(&into(m, f, line, &e->n)->n, text_new(m->d, alt));
        return;
    }
    Element* tex = m->s->as_text ? formula_text(m, e) : NULL;
    if (tex) {
        node_append(&into(m, f, line, &e->n)->n, &tex->n);
        return;
    }
    Str u                   = art_pic_url(e, m->base, &m->a);
    const ComputedStyle* cs = e->style;
    int w, h;
    if (!u.n || !cs || cs->font_size < 1 || !art_pic_size(e, &w, &h))
        return;
    Element* img = make(m, T_img);
    el_set(img, A_class, S("math"));
    el_set(img, A_alt, alt);
    el_set(img, A_src, u);
    char px[2][16];
    snprintf(px[0], sizeof px[0], "%d", w);
    snprintf(px[1], sizeof px[1], "%d", h);
    el_set(img, A_width, str_c(px[0]));
    el_set(img, A_height, str_c(px[1]));
    node_append(&into(m, f, line, &e->n)->n, &img->n);
}

/**
 * Make the copy of a picture, once per address.
 * @param m (Make*)
 * @param url (Str)
 * @param alt (Str)
 * @param w (int) 0 when unknown
 * @param h (int)
 * @return (Element*) NULL when it is in already
 */
static Element* make_pic(Make* m, Str url, Str alt, int w, int h) {
    if (!url.n || map_has(&m->pics, url))
        return NULL;
    map_set(&m->pics, url, m);
    Element* img = make(m, T_img);
    el_set(img, A_alt, alt);
    el_set(img, A_loading, S("lazy"));
    if (w > 0 && h > 0) {
        char px[2][16];
        snprintf(px[0], sizeof px[0], "%d", w);
        snprintf(px[1], sizeof px[1], "%d", h);
        el_set(img, A_width, str_c(px[0]));
        el_set(img, A_height, str_c(px[1]));
    }
    el_set(img, A_src, url);
    return img;
}

/**
 * Copy a picture as a figure, or into the one that is being made.
 * @param m (Make*)
 * @param f (Flow*)
 * @param e (Element*)
 * @return (void)
 */
static void copy_pic(Make* m, Flow* f, Element* e) {
    int w, h;
    page_image_surface(NULL, e, &w, &h, NULL, NULL);
    if (w < 3 || h < 3)
        art_pic_size(e, &w, &h);
    Element* img = make_pic(m, art_pic_url(e, m->base, &m->a), el_get(e, A_alt), w, h);
    if (!img)
        return;
    if (f->box->tag == T_figure || f->box->tag == T_td || f->box->tag == T_th) {
        node_append(&f->box->n, &img->n);
        return;
    }
    end_para(m, f);
    Element* fig = make(m, T_figure);
    node_append(&fig->n, &img->n);
    put(m, f, fig, &e->n);
}

/**
 * Copy a part of a line with what is in it; one with blocks or pictures in it leaves only these.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*)
 * @param at (u32)
 * @param depth (int)
 * @return (void)
 */
static void copy_inline(Make* m, Flow* f, Element* line, u32 at, int depth) {
    const ArtNode* n = &m->s->v.p[at];
    Element* e       = n->e;
    if (el_is(&e->n, T_br)) {
        copy_break(m, f, line, &e->n);
        return;
    }
    if (el_is(&e->n, T_img)) {
        if (n->pics)
            copy_pic(m, f, e);
        else
            copy_small_pic(m, f, line, e);
        return;
    }
    if (n->formula) {
        Element* c = m->s->as_text ? formula_text(m, e) : NULL;
        c          = c ? c : art_formula(m->d, e);
        if (c)
            node_append(&into(m, f, line, &e->n)->n, &c->n);
        return;
    }
    if (is_anchor_sign(n))
        return;
    Atom tag    = n->blocks || n->pics ? 0 : line_tag(e);
    Atom in_tag = f->box->tag;
    if (tag == T_a && in_tag >= T_h1 && in_tag <= T_h6 && !n->away)
        tag = 0;
    if (!tag) {
        if (!line && in_tag == T_figcaption && is_el(e->n.prev) && f->box->n.last)
            node_append(&f->box->n, text_new(m->d, S(" ")));
        copy_children(m, f, line, at, depth);
        return;
    }
    Element* to   = into(m, f, line, &e->n);
    Element* copy = make(m, tag);
    copy_attrs(e, copy);
    if (tag == T_a)
        copy_href(m, e, copy);
    copy_children(m, f, copy, at, depth);
    if (copy->n.first || tag == T_wbr)
        node_append(&to->n, &copy->n);
}

/**
 * Append the text of preformatted code, with the line breaks that its elements make.
 * @param m (Make*)
 * @param at (u32)
 * @param out (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void code_text(Make* m, u32 at, Buf* out, int depth) {
    const ArtNode* n = &m->s->v.p[at];
    u32 k            = at + 1;
    for (Node* c = flat_first(&n->e->n); c && depth < MAX_DEPTH; c = flat_next(c)) {
        if (is_text(c))
            buf_puts(out, buf_str(&as_text(c)->data));
        if (!is_el(c) || k >= n->end)
            continue;
        const ArtNode* cn       = &m->s->v.p[k];
        const ComputedStyle* cs = cn->e->style;
        bool block              = !cn->inl || (cs && cs->display == DISP_BLOCK);
        if (!cn->skip) {
            if (el_is(c, T_br) || (block && out->n && out->p[out->n - 1] != '\n'))
                buf_putc(out, '\n');
            code_text(m, k, out, depth + 1);
            if (block && out->n && out->p[out->n - 1] != '\n')
                buf_putc(out, '\n');
        }
        k = cn->end;
    }
}

/**
 * Copy a <pre> as plain text in one <code>.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @return (void)
 */
static void copy_pre(Make* m, Flow* f, u32 at) {
    Buf t = {0};
    code_text(m, at, &t, 0);
    while (t.n && ch_ws(t.p[t.n - 1]))
        t.n--;
    Str s = buf_str(&t);
    while (s.n && s.p[0] == '\n')
        s = str_sub(s, 1, s.n);
    Element *pre = make(m, T_pre), *code = make(m, T_code);
    if (m->s->as_text)
        el_set(pre, ATOM("data-lang"), art_language(m->s->v.p[at].e));
    node_append(&code->n, text_new(m->d, s));
    node_append(&pre->n, &code->n);
    put(m, f, pre, &m->s->v.p[at].e->n);
    m->begun = true;
    buf_free(&t);
}

/**
 * Copy an element that takes blocks of its own, such as a list, an item, a quote or a cell.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param tag (Atom)
 * @param depth (int)
 * @return (Element*) which may have been dropped as empty
 */
static Element* copy_box(Make* m, Flow* f, u32 at, Atom tag, int depth) {
    Element* e   = m->s->v.p[at].e;
    Element* box = make(m, tag);
    copy_attrs(e, box);
    Flow in = {.box = box, .direct = tag != T_blockquote};
    copy_children(m, &in, NULL, at, depth);
    end_para(m, &in);
    put(m, f, box, tag == T_blockquote || tag == T_table ? NULL : &e->n);
    return box;
}

/**
 * Tell whether a table has data in it, and is not only there to place things.
 * @param s (const ArtScan*)
 * @param at (u32)
 * @return (bool)
 */
static bool is_data(const ArtScan* s, u32 at) {
    const ArtNode* t = &s->v.p[at];
    Str role         = el_get(t->e, A_role);
    if (str_eq(role, S("presentation")) || str_eq(role, S("none")))
        return false;
    int rows = 0, cells = 0, heads = 0;
    for (u32 i = at + 1; i < t->end; i++) {
        const ArtNode* n = &s->v.p[i];
        if (n->skip) {
            i = n->end - 1;
            continue;
        }
        if (el_is(&n->e->n, T_table) || (el_is(&n->e->n, T_td) && n->good > 700))
            return false;
        rows += el_is(&n->e->n, T_tr);
        cells += el_is(&n->e->n, T_td);
        heads += el_is(&n->e->n, T_th) || el_is(&n->e->n, T_caption);
    }
    return rows >= 2 && (heads > 0 || cells >= rows * 2);
}

/**
 * Copy a table of data into a box that scrolls sideways when it is too wide.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param depth (int)
 * @return (void)
 */
static void copy_table(Make* m, Flow* f, u32 at, int depth) {
    Element* wrap = make(m, T_div);
    el_set(wrap, A_class, S("table"));
    Flow in = {.box = wrap, .direct = true};
    copy_box(m, &in, at, T_table, depth);
    put(m, f, wrap, &m->s->v.p[at].e->n);
}

/**
 * Copy a heading, unless it is the title once more; the largest is for the title alone.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param depth (int)
 * @return (void)
 */
static void copy_heading(Make* m, Flow* f, u32 at, int depth) {
    Element *e = m->s->v.p[at].e, *h = make(m, e->tag == T_h1 ? T_h2 : e->tag);
    Flow in = {.box = h, .direct = true};
    copy_attrs(e, h);
    copy_children(m, &in, NULL, at, depth);
    Buf t = {0};
    node_text_content(&h->n, &t);
    if (!art_same_title(buf_str(&t), buf_str(&m->info->title)))
        put(m, f, h, &e->n);
    m->opened = m->opened || h->n.parent;
    buf_free(&t);
}

/**
 * Copy the caption of a figure into it, or into the figure just before when it stands outside.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param depth (int)
 * @return (bool) false when there is no figure for it
 */
static bool copy_caption(Make* m, Flow* f, u32 at, int depth) {
    Element* fig = f->box->tag == T_figure ? f->box : as_el(f->box->n.last);
    if (!fig || fig->tag != T_figure || f->para || el_is(fig->n.last, T_figcaption))
        return false;
    Flow in = {.box = make(m, T_figcaption), .direct = true};
    copy_children(m, &in, NULL, at, depth);
    if (has_content(in.box))
        node_append(&fig->n, &in.box->n);
    return true;
}

/**
 * Move text that stands loose in a figure, such as the name of the photographer, to its caption.
 * @param m (Make*)
 * @param fig (Element*)
 * @return (void)
 */
static void tidy_figure(Make* m, Element* fig) {
    static const u16 stay[] = {T_img, T_figcaption, T_ul, T_ol, T_dl, T_div, T_pre, T_blockquote};
    Element* cap            = NULL;
    for (Node* n = fig->n.first; n && !cap; n = n->next)
        cap = el_is(n, T_figcaption) ? (Element*)n : NULL;
    for (Node *n = fig->n.first, *next; n; n = next) {
        next       = n->next;
        bool loose = true;
        for (size_t i = 0; i < ARRAY_LEN(stay); i++)
            loose = loose && !el_is(n, stay[i]);
        if (!loose)
            continue;
        node_remove(n);
        if (!cap)
            node_append(&fig->n, &(cap = make(m, T_figcaption))->n);
        if (cap->n.last)
            node_append(&cap->n, text_new(m->d, S(" ")));
        node_append(&cap->n, n);
    }
}

/**
 * Copy a figure with pictures; what is in others is copied as if it stood by itself.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param depth (int)
 * @return (void)
 */
static void copy_figure(Make* m, Flow* f, u32 at, int depth) {
    const ArtNode* n = &m->s->v.p[at];
    if (!n->pics || f->box->tag == T_figure) {
        copy_children(m, f, NULL, at, depth);
        end_para(m, f);
        return;
    }
    Flow in = {.box = make(m, T_figure), .direct = true};
    copy_children(m, &in, NULL, at, depth);
    tidy_figure(m, in.box);
    if (el_is(in.box->n.first, T_img) || el_is(in.box->n.first, T_figcaption))
        put(m, f, in.box, &n->e->n);
}

/**
 * Tell whether a list has nothing but links to other pages.
 * @param n (const ArtNode*)
 * @return (bool)
 */
static bool only_links(const ArtNode* n) { return n->link * (u64)10 >= n->text * (u64)8; }

/**
 * Tell whether an element of the copy can have a part of a list or table right in it.
 * @param box (Atom)
 * @param part (Atom)
 * @return (bool)
 */
static bool takes(Atom box, Atom part) {
    bool group = part == T_thead || part == T_tbody || part == T_tfoot;
    if (part == T_li)
        return box == T_ul || box == T_ol;
    if (part == T_dt || part == T_dd)
        return box == T_dl;
    if (part == T_td || part == T_th)
        return box == T_tr;
    if (part == T_tr)
        return box == T_table || box == T_thead || box == T_tbody || box == T_tfoot;
    return part == T_blockquote || ((group || part == T_caption) && box == T_table);
}

/**
 * Copy a block.
 * @param m (Make*)
 * @param f (Flow*)
 * @param at (u32)
 * @param depth (int)
 * @return (void)
 */
static void copy_block(Make* m, Flow* f, u32 at, int depth) {
    static const char* const captions[] = {"caption", NULL};
    const ArtNode* n                    = &m->s->v.p[at];
    Element* e                          = n->e;
    Atom tag                            = e->ns == NS_HTML ? e->tag : 0;
    end_para(m, f);
    f->apart = true;
    if (tag >= T_h1 && tag <= T_h6)
        copy_heading(m, f, at, depth);
    else if (tag == T_pre || tag == T_listing || tag == T_xmp)
        copy_pre(m, f, at);
    else if (tag == T_hr)
        put(m, f, make(m, T_hr), NULL);
    else if (tag == T_figure)
        copy_figure(m, f, at, depth);
    else if (tag == T_table && is_data(m->s, at))
        copy_table(m, f, at, depth);
    else if (tag == T_ul || tag == T_ol || tag == T_dl) {
        if (m->begun || !only_links(n))
            copy_box(m, f, at, tag, depth);
    } else if ((tag == T_figcaption || (art_words(e, captions) && n->text && !n->pics)) &&
               copy_caption(m, f, at, depth))
        return;
    else if (takes(f->box->tag, tag))
        copy_box(m, f, at, tag, depth);
    else {
        copy_children(m, f, NULL, at, depth);
        end_para(m, f);
        f->apart = true;
    }
}

/**
 * Copy what is in an element.
 * @param m (Make*)
 * @param f (Flow*)
 * @param line (Element*) the part of a line it goes into, or NULL
 * @param at (u32) index of the element
 * @param depth (int)
 * @return (void)
 */
static void copy_children(Make* m, Flow* f, Element* line, u32 at, int depth) {
    const ArtNode* n = &m->s->v.p[at];
    u32 k            = at + 1;
    for (Node* c = flat_first(&n->e->n); c && depth < MAX_DEPTH; c = flat_next(c)) {
        if (is_text(c)) {
            copy_text(m, f, line, c);
            continue;
        }
        if (!is_el(c) || k >= n->end)
            continue;
        const ArtNode* cn = &m->s->v.p[k];
        Atom id           = cn->e->id;
        if (id && map_has(&m->targets, atom_str(id)))
            m->id = id;
        if (!cn->skip && cn->inl)
            copy_inline(m, f, line, k, depth + 1);
        else if (!cn->skip)
            copy_block(m, f, k, depth + 1);
        k = cn->end;
    }
}

/**
 * Note the ids that links in the article lead to.
 * @param m (Make*)
 * @return (void)
 */
static void find_targets(Make* m) {
    const ArtScan* s = m->s;
    for (u32 i = (u32)s->root; i < s->v.p[s->root].end; i++) {
        if (!el_is(&s->v.p[i].e->n, T_a))
            continue;
        Str h = str_trim(el_get(s->v.p[i].e, A_href));
        if (str_starts(h, s->base))
            h = str_sub(h, s->base.n, h.n);
        if (h.n < 2 || h.p[0] != '#')
            continue;
        Buf id = {0};
        url_percent_decode(str_sub(h, 1, h.n), &id);
        map_set(&m->targets, buf_str(&id), m);
        buf_free(&id);
    }
}

/**
 * Drop what a page puts below its text: headings without text, lines and lists of links.
 * @param body (Element*)
 * @return (void)
 */
static void trim_end(Element* body) {
    for (Node* n = body->n.last; n; n = body->n.last) {
        Element* e = as_el(n);
        u64 all = 0, linked = 0;
        for (Node* c = n; c; c = node_next(c, n))
            if (is_text(c)) {
                size_t k = str_trim(buf_str(&as_text(c)->data)).n;
                bool in  = false;
                for (Node* up = c->parent; up && up != body->n.parent; up = up->parent)
                    in = in || (el_is(up, T_a) && el_get((Element*)up, A_href).n &&
                                el_get((Element*)up, A_href).p[0] != '#');
                all += k;
                linked += in ? k : 0;
            }
        bool head = e && e->tag >= T_h2 && e->tag <= T_h6;
        bool line = el_is(n, T_ul) || el_is(n, T_p);
        if (!head && !el_is(n, T_hr) && !(line && (linked * 10 > all * 7 || all < 3)))
            return;
        node_remove(n);
    }
}

/**
 * Forget where those blocks come from that did not get into the copy.
 * @param m (Make*)
 * @return (void)
 */
static void drop_lost(Make* m) {
    size_t n = 0;
    for (size_t i = 0; m->pairs && i < m->pairs->n; i++) {
        ArtPair p = m->pairs->p[i];
        if (node_contains(&m->body->n, &p.to->n))
            m->pairs->p[n++] = p;
        else
            p.from->pins--;
    }
    if (m->pairs)
        m->pairs->n = n;
}

/**
 * Copy the article of a document to the end of an element of another one.
 * @param s (const ArtScan*) not empty
 * @param info (const ArtInfo*)
 * @param to (Element*)
 * @param pairs (ArtPairs*) gets where each block comes from, in order; or NULL
 * @return (void)
 */
void art_copy(const ArtScan* s, const ArtInfo* info, Element* to, ArtPairs* pairs) {
    Document* src = s->v.p[0].e->n.doc;
    Make m        = {.s     = s,
                     .info  = info,
                     .d     = to->n.doc,
                     .base  = src->base_url.n ? src->base_url : src->url,
                     .body  = to,
                     .pairs = pairs};
    find_targets(&m);
    Element* lead = make_pic(&m, buf_str(&info->lead), S(""), info->lead_w, info->lead_h);
    if (lead) {
        Element* fig = make(&m, T_figure);
        node_append(&fig->n, &lead->n);
        node_append(&to->n, &fig->n);
        m.early = 1;
    }
    Flow f = {.box = to};
    copy_children(&m, &f, NULL, (u32)s->root, 0);
    end_para(&m, &f);
    put_held(&m);
    trim_end(to);
    drop_lost(&m);
    map_free(&m.targets);
    map_free(&m.pics);
    vec_free(&m.held);
    arena_free(&m.a);
}

/**
 * Free the list of where blocks come from.
 * @param p (ArtPairs*)
 * @return (void)
 */
void art_pairs_free(ArtPairs* p) {
    for (size_t i = 0; i < p->n; i++)
        p->p[i].from->pins--;
    vec_free(p);
}
