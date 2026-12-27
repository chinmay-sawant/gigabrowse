#include "export.h"
#include "net.h"
#include <stdio.h>

enum {
    DEPTH_MOST = 300,
    NEST_MOST  = 12,
    URL_MOST   = 8192,
    ALT_MOST   = 1000,
    NOTES_MOST = 5000,
    NOTE_SIGN  = 24,
    PROSE_CELL = 1500,
    ICON_PX    = 32,
    AWAY_PX    = 900
};

typedef enum { ALL_IN, AHEAD, INSIDE, OVER } Phase;

typedef struct Note {
    Element* e;
    bool done;
} Note;

typedef struct Md {
    Document* d;
    Buf out, prefix;
    MdLine line;
    Arena mem;
    Str base, here;
    u8 style;
    u32 link;
    bool fresh;
    bool cell;
    bool plain;
    bool heading;
    bool in_note;
    bool full;
    int nest;
    size_t list_end;
    char list_sign;
    size_t urls;
    bool tight;
    VEC(Note) notes;
    Map note_of;
    Phase phase;
    Node *begin, *stop;
    u32 begin_at, stop_at;
    bool stop_in;
} Md;

static void walk(Md* m, Node* n, int depth);

/**
 * Tell whether an element is moved out of sight or made too small to see, as is done with text that
 * only programs are to find.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool out_of_sight(const Element* e, const ComputedStyle* cs) {
    const Box* b = e->n.box;
    if (!b || !e->n.first || (cs->position != POS_ABSOLUTE && cs->position != POS_FIXED))
        return false;
    return (b->w <= 1 && b->h <= 1) || b->x <= -AWAY_PX || b->y <= -AWAY_PX;
}

static bool g_no_fields;

/**
 * From now on leave out what the person can write in, which is not the page's; or no longer. That
 * goes for places in a page that are edited: fields are never taken along.
 * @param on (bool)
 * @return (void)
 */
void export_without_fields(bool on) { g_no_fields = on; }

/**
 * Tell whether the person writes in an element.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_field(const Element* e) {
    const Str edit = el_get(e, A_contenteditable), role = el_get(e, A_role);
    return (edit.p && !str_ieq(edit, S("false"))) || str_ieq(role, S("textbox")) ||
           str_ieq(role, S("searchbox"));
}

/**
 * Tell whether the page hides an element with all that is in it.
 * @param e (const Element*)
 * @return (bool) false when it has no style, as in a copy that has only what was shown
 */
bool export_hidden(const Element* e) {
    const ComputedStyle* cs = e->style;
    const Node* up          = e->n.parent;
    if (el_is(up, T_details) && !el_has((const Element*)up, A_open)) {
        const Element* first = el_first_child(up);
        while (first && !el_is(&first->n, T_summary))
            first = el_next_sibling(first);
        if (first != e)
            return true;
    }
    if (g_no_fields && is_field(e))
        return true;
    if (!cs)
        return el_has(e, A_hidden);
    const bool row = cs->display >= DISP_TABLE_ROW_GROUP && cs->display <= DISP_TABLE_ROW;
    return cs->display == DISP_NONE || (row && cs->visibility == VIS_COLLAPSE) ||
           out_of_sight(e, cs);
}

/**
 * Tell whether an element of code only numbers its lines.
 * @param e (Element*)
 * @return (bool)
 */
static bool is_line_number(Element* e) {
    static const char* const words[] = {"=gutter", "lineno", "linenumber", "=ln", NULL};
    return art_words(e, words);
}

/**
 * Tell whether an element never has text for people in it.
 * @param m (const Md*)
 * @param e (Element*)
 * @return (bool)
 */
static bool is_machine(const Md* m, Element* e) {
    static const u16 tags[] = {T_script,   T_style,    T_noscript, T_template, T_input,    T_select,
                               T_object,   T_textarea, T_embed,    T_canvas,   T_audio,    T_link,
                               T_meta,     T_title,    T_head,     T_iframe,   T_datalist, T_map,
                               T_progress, T_meter,    T_video,    T_applet,   T_rp};
    if (e->ns != NS_HTML)
        return true;
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        if (e->tag == tags[i])
            return true;
    if (e->tag == T_button)
        return !m->heading;
    return e->tag == T_td && is_line_number(e);
}

/**
 * Tell whether a node is in another one, as the page shows them.
 * @param n (Node*)
 * @param in (const Node*)
 * @return (bool)
 */
static bool is_in(Node* n, const Node* in) {
    while (n && n != in)
        n = flat_parent(n);
    return n != NULL;
}

/**
 * Tell whether a node, or something in it, is wanted. Nodes come in the order of the document.
 * @param m (Md*)
 * @param n (Node*)
 * @return (bool)
 */
static bool wanted(Md* m, Node* n) {
    if (m->full || m->phase == OVER)
        return false;
    if (m->phase == ALL_IN)
        return true;
    if (n == m->stop && !m->stop_in) {
        m->phase = OVER;
        return false;
    }
    if (m->phase == INSIDE)
        return true;
    if (n == m->begin && !is_text(n))
        m->phase = INSIDE;
    return m->phase == INSIDE || is_in(m->begin, n);
}

/**
 * Go on behind a node that was walked through or left out.
 * @param m (Md*)
 * @param n (Node*)
 * @return (void)
 */
static void leave(Md* m, Node* n) {
    if (m->phase == AHEAD && is_in(m->begin, n))
        m->phase = INSIDE;
    if (m->phase == INSIDE && m->stop && is_in(m->stop, n))
        m->phase = OVER;
}

/**
 * Return the first wanted node from here on, among those beside each other.
 * @param m (Md*)
 * @param n (Node*) or NULL
 * @return (Node*) or NULL
 */
static Node* kid(Md* m, Node* n) {
    while (n && !wanted(m, n))
        n = m->phase == OVER || m->full ? NULL : flat_next(n);
    return n;
}

/**
 * Begin a line of the output.
 * @param m (Md*)
 * @param blank (bool) it is empty
 * @return (void)
 */
static void new_line(Md* m, bool blank) {
    Str p = buf_str(&m->prefix);
    buf_putc(&m->out, '\n');
    while (blank && p.n && p.p[p.n - 1] == ' ')
        p.n--;
    buf_puts(&m->out, p);
}

/**
 * Begin a block: right behind the marker of an item, or after an empty line.
 * @param m (Md*)
 * @param tight (bool) without the empty line
 * @return (void)
 */
static void open_block(Md* m, bool tight) {
    m->full = m->full || m->out.n > EXPORT_TEXT_MOST;
    if (m->fresh || !m->out.n) {
        m->fresh = false;
        return;
    }
    if (!tight)
        new_line(m, true);
    m->tight = m->tight && tight;
    new_line(m, false);
}

/**
 * Write several lines, each with what lines begin with here.
 * @param m (Md*)
 * @param s (Str)
 * @return (void)
 */
static void put_lines(Md* m, Str s) {
    for (size_t i = 0; i < s.n;) {
        const char* nl   = memchr(s.p + i, '\n', s.n - i);
        const size_t end = nl ? (size_t)(nl - s.p) : s.n;
        buf_puts(&m->out, str_sub(s, i, end));
        if (nl)
            new_line(m, end + 1 < s.n && s.p[end + 1] == '\n');
        i = end + 1;
    }
}

/**
 * Write what is collected. The numbers of its addresses end with it.
 * @param m (Md*)
 * @param form (LineForm)
 * @param out (Buf*)
 * @return (void)
 */
static void flush(Md* m, LineForm form, Buf* out) {
    line_put(&m->line, form, out);
    m->link = 0;
}

/**
 * End the paragraph that is being collected, if there is one.
 * @param m (Md*)
 * @return (void)
 */
static void end_para(Md* m) {
    if (m->cell) {
        if (m->line.v.n && vec_last(&m->line.v).kind != PIECE_BREAK)
            line_break(&m->line);
        return;
    }
    if (line_empty(&m->line)) {
        m->line.v.n   = 0;
        m->line.space = false;
        return;
    }
    Buf b = {0};
    flush(m, LINE_PARA, &b);
    open_block(m, false);
    put_lines(m, buf_str(&b));
    buf_free(&b);
}

/**
 * Walk through what is in a node.
 * @param m (Md*)
 * @param n (Node*)
 * @param depth (int)
 * @return (void)
 */
static void inside(Md* m, Node* n, int depth) {
    for (Node* c = kid(m, flat_first(n)); c; c = kid(m, flat_next(c)))
        walk(m, c, depth + 1);
}

/**
 * Make an address absolute, if it is of a kind that is safe to hand on.
 * @param m (Md*)
 * @param raw (Str)
 * @return (Str) empty when it is not; lives as long as m
 */
static Str address(Md* m, Str raw) {
    static const char* const kinds[] = {"https://", "http://", "mailto:", "tel:", "ftp://"};
    raw                              = str_trim(raw);
    if (!raw.n || raw.n > URL_MOST)
        return S("");
    const Str u = url_resolve(&m->mem, m->base, raw);
    m->urls += u.n;
    m->full = m->full || m->urls > EXPORT_TEXT_MOST;
    if (u.n > URL_MOST)
        return S("");
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        if (str_starts(u, str_c(kinds[i])))
            return u;
    return str_starts(u, S("file:///")) && str_starts(m->here, S("file:///")) ? u : S("");
}

/**
 * Return the part of the document that a link leads to.
 * @param m (const Md*)
 * @param a (const Element*)
 * @return (Str) its id, percent-encoded; empty when it leads elsewhere
 */
static Str fragment(const Md* m, const Element* a) {
    Str h = str_trim(el_get(a, A_href));
    if (h.n > m->here.n && str_starts(h, m->here))
        h = str_sub(h, m->here.n, h.n);
    return h.n > 1 && h.p[0] == '#' ? str_sub(h, 1, h.n) : S("");
}

/**
 * Tell whether a link has only a sign in it, such as the one beside a heading that leads to it.
 * @param e (Element*)
 * @param signs (const char* const*) ends with NULL
 * @return (bool)
 */
static bool is_sign(Element* e, const char* const* signs) {
    Buf t = {0};
    node_text_content(&e->n, &t);
    const Str s = str_trim(buf_str(&t));
    bool is     = false;
    for (; *signs && !is; signs++)
        is = str_ieq(s, str_c(*signs));
    buf_free(&t);
    return is;
}

/**
 * Return the number of the footnote that an element is.
 * @param m (const Md*)
 * @param e (const Element*)
 * @return (size_t) from 1, or 0
 */
static size_t note_number(const Md* m, const Element* e) {
    return m->notes.n ? (size_t)(uintptr_t)map_get(&m->note_of, str_n((const char*)&e, sizeof e))
                      : 0;
}

/**
 * Find the footnote that a link leads to, if it is the sign of one.
 * @param m (Md*)
 * @param a (Element*)
 * @return (Element*) or NULL
 */
static Element* note_at(Md* m, Element* a) {
    static const char* const names[] = {"footnote", "noteref", "fnref", NULL};
    const Str to                     = el_is(&a->n, T_a) ? fragment(m, a) : S("");
    const Element* up                = as_el(a->n.parent);
    if (!to.n || !(el_is(&up->n, T_sup) || str_eq(el_get(a, A_role), S("doc-noteref")) ||
                   el_has(a, ATOM("data-footnote-ref")) || art_words(a, names) ||
                   (el_is(a->n.first, T_sup) && a->n.first == a->n.last)))
        return NULL;
    Buf id = {0}, sign = {0};
    url_percent_decode(to, &id);
    node_text_content(&a->n, &sign);
    Element* e     = doc_by_id(m->d, atom(buf_str(&id)));
    const bool fit = sign.n && sign.n <= NOTE_SIGN;
    buf_free(&id);
    buf_free(&sign);
    const bool holds = e && (e->tag == T_li || e->tag == T_p || e->tag == T_div ||
                             e->tag == T_aside || e->tag == T_dd);
    return fit && holds && !node_contains(&e->n, &a->n) ? e : NULL;
}

/**
 * Tell whether an element and all around it are shown.
 * @param e (Element*)
 * @return (bool)
 */
static bool is_shown(Element* e) {
    for (Node* n = &e->n; n; n = flat_parent(n))
        if (is_el(n) && export_hidden((Element*)n))
            return false;
    return true;
}

/**
 * Find the footnotes of a part of the document, in the order in which the text names them.
 * @param m (Md*)
 * @param root (Node*)
 * @return (void)
 */
static void find_notes(Md* m, Node* root) {
    for (Node* n = root; n && m->notes.n < NOTES_MOST; n = node_next(n, root)) {
        Element* e = el_is(n, T_a) ? note_at(m, (Element*)n) : NULL;
        if (!e || !node_contains(root, &e->n) || note_number(m, e) || !is_shown(e) ||
            !is_shown((Element*)n))
            continue;
        vec_push(&m->notes, (Note){.e = e});
        map_set(&m->note_of, str_n((const char*)&e, sizeof e), (void*)(uintptr_t)m->notes.n);
    }
}

/**
 * Write a footnote, once.
 * @param m (Md*) at the level of the document
 * @param at (size_t) its number
 * @return (void)
 */
static void put_note(Md* m, size_t at) {
    char mark[32];
    Note* note = &m->notes.p[at - 1];
    if (note->done)
        return;
    note->done         = true;
    const size_t begin = m->out.n;
    open_block(m, false);
    buf_puts(&m->out, str_n(mark, (size_t)snprintf(mark, sizeof mark, "[^%zu]: ", at)));
    buf_puts(&m->prefix, S("    "));
    m->fresh = m->in_note = true;
    m->nest++;
    inside(m, &note->e->n, 0);
    end_para(m);
    m->nest--;
    m->in_note = false;
    m->prefix.n -= 4;
    if (m->fresh)
        buf_putc(&m->out, '-');
    if (m->full)
        m->out.n = begin;
    m->fresh = false;
}

/**
 * Tell whether an element of a footnote only leads back to the text.
 * @param m (const Md*)
 * @param e (Element*)
 * @return (bool)
 */
static bool leads_back(const Md* m, Element* e) {
    static const char* const back[]  = {"backlink", "backref", "footback", NULL};
    static const char* const signs[] = {"^",
                                        "\xE2\x86\x91",
                                        "\xE2\x86\xA9",
                                        "\xE2\x86\xA9\xEF\xB8\x8E",
                                        "\xE2\x86\xA9\xEF\xB8\x8F",
                                        "\xE2\xA4\xB4",
                                        "a",
                                        "b",
                                        "c",
                                        "d",
                                        "e",
                                        "f",
                                        NULL};
    if (!m->in_note)
        return false;
    return art_words(e, back) || el_has(e, ATOM("data-footnote-backref")) ||
           (el_is(&e->n, T_a) && fragment(m, e).n && is_sign(e, signs));
}

/**
 * Return the part of a text node that is wanted, and go on behind it.
 * @param m (Md*)
 * @param n (Node*)
 * @return (Str)
 */
static Str wanted_text(Md* m, Node* n) {
    const Str s = buf_str(&as_text(n)->data);
    if (m->phase == INSIDE && n == m->stop) {
        m->phase = OVER;
        return str_sub(s, 0, m->stop_at);
    }
    if (m->phase != AHEAD || n != m->begin)
        return s;
    m->phase = n == m->stop ? OVER : INSIDE;
    return str_sub(s, m->begin_at, n == m->stop ? m->stop_at : s.n);
}

/**
 * Append a text node.
 * @param m (Md*)
 * @param n (Node*)
 * @param kind (PieceKind)
 * @return (void)
 */
static void put_text(Md* m, Node* n, PieceKind kind) {
    const Element* up       = as_el(flat_parent(n));
    const ComputedStyle* cs = up ? up->style : NULL;
    Str s                   = wanted_text(m, n);
    if (el_is(&up->n, T_details) && !el_has(up, A_open))
        return;
    if (cs && (cs->visibility != VIS_VISIBLE || cs->font_size < 1 ||
               (m->phase != ALL_IN && cs->user_select == 2)))
        return;
    const bool keeps = cs && (cs->white_space == WS_PRE || cs->white_space == WS_PRE_WRAP ||
                              cs->white_space == WS_PRE_LINE);
    while (keeps && s.n) {
        const char* nl = memchr(s.p, '\n', s.n);
        const size_t k = nl ? (size_t)(nl - s.p) : s.n;
        line_text(&m->line, kind, str_sub(s, 0, k), m->style, m->link);
        if (nl)
            line_break(&m->line);
        s = str_sub(s, k + 1, s.n);
    }
    line_text(&m->line, kind, s, m->style, m->link);
}

/**
 * Append a formula: its TeX in dollar signs, or its letters. Programs that know no formulas read
 * it as text, so nothing in it may look like a link or HTML; TeX does not mind the spaces.
 * @param m (Md*)
 * @param tex (Str)
 * @param block (bool)
 * @return (void)
 */
static void put_tex(Md* m, Str tex, bool block) {
    const Str sign = block ? S("$$") : S("$");
    Buf b          = {0};
    if (m->plain) {
        line_text(&m->line, PIECE_TEXT, tex, 0, 0);
        return;
    }
    buf_puts(&b, sign);
    for (size_t i = 0; i < tex.n; i++) {
        const char c = tex.p[i], next = i + 1 < tex.n ? tex.p[i + 1] : ' ';
        if (c == '`' || (u8)c < ' ')
            continue;
        if ((c == '$' || (c == '|' && m->cell)) && (!i || tex.p[i - 1] != '\\'))
            buf_putc(&b, '\\');
        buf_putc(&b, c);
        if ((c == ']' && strchr("([:", next)) || (c == '<' && next != ' ') ||
            (c == ':' && next == '/') || (c == '.' && i >= 3 && !memcmp(tex.p + i - 3, "www", 3)))
            buf_putc(&b, ' ');
    }
    buf_puts(&b, sign);
    if (block)
        end_para(m);
    line_raw(&m->line, buf_str(&b), m->style, m->link);
    if (block)
        end_para(m);
    buf_free(&b);
}

/**
 * Append a formula of the page.
 * @param m (Md*)
 * @param e (Element*)
 * @return (void)
 */
static void put_formula(Md* m, Element* e) {
    Buf tex    = {0};
    bool block = false;
    if (art_tex(e, &block, &tex))
        put_tex(m, buf_str(&tex), block);
    else {
        node_text_content(&e->n, &tex);
        line_text(&m->line, PIECE_TEXT, buf_str(&tex), m->style, m->link);
    }
    buf_free(&tex);
}

/**
 * Append a picture. One whose address is of no use to others leaves its description.
 * @param m (Md*)
 * @param e (Element*)
 * @return (void)
 */
static void put_pic(Md* m, Element* e) {
    const Str alt = str_cut(str_trim(el_get(e, A_alt)), ALT_MOST);
    int w = 0, h = 0;
    Buf tex    = {0};
    bool block = false;
    if (art_tex(e, &block, &tex)) {
        put_tex(m, buf_str(&tex), block);
        buf_free(&tex);
        return;
    }
    const bool sized = art_pic_size(e, &w, &h);
    if (m->plain || (sized && (w <= 2 || h <= 2)) || (!alt.n && sized && w <= ICON_PX))
        return;
    Str u = address(m, art_pic_url(e, m->base, &m->mem));
    if (!u.n && str_starts(m->here, S("file:///")))
        u = address(m, el_get(e, A_src));
    if (u.n)
        line_pic(&m->line, alt, line_url(&m->line, u), m->link);
    else
        line_text(&m->line, PIECE_TEXT, alt, m->style, m->link);
}

/**
 * Tell what emphasis an element adds: by its style where it has one, as pages take the bold from
 * <b> and give it to <span>.
 * @param e (const Element*)
 * @return (u8) MD_
 */
static u8 emphasis(const Element* e) {
    static const struct {
        u16 tag;
        u8 is;
    } tags[] = {{T_b, MD_BOLD},   {T_strong, MD_BOLD},   {T_i, MD_ITALIC},   {T_em, MD_ITALIC},
                {T_s, MD_STRIKE}, {T_strike, MD_STRIKE}, {T_del, MD_STRIKE}, {T_sub, MD_SUB},
                {T_sup, MD_SUP},  {T_cite, MD_ITALIC},   {T_var, MD_ITALIC}, {T_dfn, MD_ITALIC}};

    u8 is = 0;
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        is |= e->tag == tags[i].tag ? tags[i].is : 0;
    const Element* up       = as_el(flat_parent((Node*)&e->n));
    const ComputedStyle *cs = e->style, *ps = up ? up->style : NULL;
    if (!cs || !ps)
        return is;
    is &= (u8) ~(MD_BOLD | MD_ITALIC);
    if (cs->font_weight >= 600 && ps->font_weight < 600)
        is |= MD_BOLD;
    if (cs->font_style && !ps->font_style)
        is |= MD_ITALIC;
    return is;
}

/**
 * Append a link with what is in it.
 * @param m (Md*)
 * @param e (Element*) an <a>
 * @param depth (int)
 * @return (void)
 */
static void put_link(Md* m, Element* e, int depth) {
    static const char* const signs[] = {"#",         "\xC2\xB6", "\xC2\xA7", "\xF0\x9F\x94\x97",
                                        "permalink", NULL};
    const u32 was                    = m->link;
    const Str to                     = fragment(m, e);
    if ((to.n || m->heading) && is_sign(e, signs))
        return;
    if (!was && !m->plain && !(m->heading && to.n)) {
        const Str h = str_trim(el_get(e, A_href));
        const Str u = str_eq(h, S("#")) ? S("") : address(m, h);
        m->link     = u.n ? line_url(&m->line, u) : 0;
    }
    inside(m, &e->n, depth);
    if (!was)
        m->link = 0;
}

/**
 * Append a footnote's sign, if an element is one or has nothing else in it.
 * @param m (Md*)
 * @param e (Element*)
 * @return (bool)
 */
static bool put_note_sign(Md* m, Element* e) {
    Element* a = e;
    if (el_is(&e->n, T_sup)) {
        a = el_first_child(&e->n);
        a = a && !el_is(&a->n, T_a) ? el_first_child(&a->n) : a;
        if (!a || el_next_sibling(a))
            return false;
    }
    Element* note = a && el_is(&a->n, T_a) && (m->notes.n || m->plain) ? note_at(m, a) : NULL;
    if (note && m->plain)
        return true;
    const size_t at = note ? note_number(m, note) : 0;
    if (!at)
        return false;
    char mark[32];
    line_raw(&m->line, str_n(mark, (size_t)snprintf(mark, sizeof mark, "[^%zu]", at)), 0, 0);
    return true;
}

/**
 * Tell whether an element of a copy holds TeX: article.c marks it so.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_marked_tex(const Element* e) {
    return !e->style && e->tag == T_code &&
           (el_has_class(e, ATOM("tex")) || el_has_class(e, ATOM("texblock")));
}

/**
 * Append an element that is part of a line.
 * @param m (Md*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void put_inline(Md* m, Element* e, int depth) {
    const u8 was = m->style;
    if ((e->tag == T_sup || e->tag == T_a) && put_note_sign(m, e))
        return;
    m->style |= m->heading ? emphasis(e) & (u8)~MD_BOLD : emphasis(e);
    if (e->tag == T_br)
        line_break(&m->line);
    else if (e->tag == T_img)
        put_pic(m, e);
    else if (is_marked_tex(e)) {
        Buf t = {0};
        node_text_content(&e->n, &t);
        put_tex(m, buf_str(&t), el_has_class(e, ATOM("texblock")));
        buf_free(&t);
    } else if (e->tag == T_a && el_has(e, A_href))
        put_link(m, e, depth);
    else if (e->tag == T_code || e->tag == T_kbd || e->tag == T_samp || e->tag == T_tt)
        for (Node* c = kid(m, flat_first(&e->n)); c; c = kid(m, flat_next(c)))
            if (is_text(c) && !m->plain)
                put_text(m, c, PIECE_CODE);
            else
                walk(m, c, depth + 1);
    else if (e->tag == T_q || e->tag == T_rt) {
        const bool q = e->tag == T_q;
        line_text(&m->line, PIECE_TEXT, q ? S("\xE2\x80\x9C") : S("("), m->style, m->link);
        inside(m, &e->n, depth);
        m->line.space = false;
        line_text(&m->line, PIECE_TEXT, q ? S("\xE2\x80\x9D") : S(")"), m->style, m->link);
    } else
        inside(m, &e->n, depth);
    m->style = was;
}

/**
 * Append text of code, without what shows nothing: no compiler takes that.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_raw(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        if (i + 2 < s.n &&
            (!memcmp(s.p + i, "\xE2\x80\x8B", 3) || !memcmp(s.p + i, "\xEF\xBB\xBF", 3)))
            i += 2;
        else if ((u8)s.p[i] >= ' ' || s.p[i] == '\n' || s.p[i] == '\t')
            buf_putc(out, s.p[i]);
}

/**
 * Append the text of preformatted code, with the line breaks that its elements make.
 * @param m (Md*)
 * @param n (Node*)
 * @param out (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void code_text(Md* m, Node* n, Buf* out, int depth) {
    for (Node* c = kid(m, flat_first(n)); c && depth < DEPTH_MOST; c = kid(m, flat_next(c))) {
        Element* e = as_el(c);
        if (!e) {
            if (is_text(c))
                put_raw(wanted_text(m, c), out);
            continue;
        }
        const ComputedStyle* cs = e->style;
        const bool block        = !art_in_line(e) || (cs && cs->display == DISP_BLOCK);
        if (!is_machine(m, e) && !is_line_number(e) && !export_hidden(e) &&
            !(cs && cs->user_select == 2)) {
            if (e->tag == T_br || (block && out->n && out->p[out->n - 1] != '\n'))
                buf_putc(out, '\n');
            code_text(m, c, out, depth + 1);
            if (block && out->n && out->p[out->n - 1] != '\n')
                buf_putc(out, '\n');
        }
        leave(m, c);
    }
}

/**
 * Write a block of code in a fence that nothing in it can end.
 * @param m (Md*)
 * @param e (Element*)
 * @return (void)
 */
static void put_code(Md* m, Element* e) {
    Buf t = {0};
    code_text(m, &e->n, &t, 0);
    while (t.n && ch_ws(t.p[t.n - 1]))
        t.n--;
    Str s = buf_str(&t);
    while (s.n && s.p[0] == '\n')
        s = str_sub(s, 1, s.n);
    const bool part = m->phase != ALL_IN && memchr(s.p ? s.p : "", '\n', s.n) == NULL;
    if (m->cell || (part && s.n)) {
        for (size_t i = 0; i < s.n; i++) {
            const char* nl   = memchr(s.p + i, '\n', s.n - i);
            const size_t end = nl ? (size_t)(nl - s.p) : s.n;
            line_text(&m->line, m->plain ? PIECE_TEXT : PIECE_CODE, str_sub(s, i, end), 0, 0);
            if (nl)
                line_break(&m->line);
            i = end;
        }
    } else if (s.n) {
        size_t fence = 3, run = 0;
        for (size_t i = 0; i < s.n; i++) {
            run   = s.p[i] == '`' ? run + 1 : 0;
            fence = MAX(fence, run + 1);
        }
        open_block(m, false);
        for (size_t i = 0; i < fence; i++)
            buf_putc(&m->out, '`');
        buf_puts(&m->out, art_language(e));
        new_line(m, s.p[0] == '\n');
        put_lines(m, s);
        new_line(m, false);
        for (size_t i = 0; i < fence; i++)
            buf_putc(&m->out, '`');
    }
    buf_free(&t);
}

/**
 * Tell whether a list item has a box to tick, and whether it is ticked.
 * @param li (Element*)
 * @param on (bool*)
 * @return (bool)
 */
static bool has_box(Element* li, bool* on) {
    Node* n = li->n.first;
    for (int steps = 0; n && steps < 6; n = node_next(n, &li->n), steps++) {
        if (is_text(n) && str_trim(buf_str(&as_text(n)->data)).n)
            return false;
        if (!el_is(n, T_input))
            continue;
        const Element* e = (const Element*)n;
        *on              = e->style ? control_checked((Element*)n) : el_has(e, A_checked);
        return str_ieq(el_get(e, A_type), S("checkbox"));
    }
    return false;
}

typedef struct List {
    int next;
    char sign;
    int items;
    size_t indent;
    bool loose;
} List;

/**
 * Begin a list. Two beside each other have different markers, or they would become one.
 * @param m (const Md*)
 * @param e (const Element*)
 * @return (List)
 */
static List list_begin(const Md* m, const Element* e) {
    const bool numbers = el_is(&e->n, T_ol);
    List l             = {.next = 1, .sign = numbers ? '.' : '-'};
    const Str start    = numbers ? str_trim(el_get(e, A_start)) : S("");
    if (start.n && start.n < 9 && ch_digit(start.p[0]))
        l.next = atoi(start.p);
    if (m->list_end == m->out.n && m->list_sign == l.sign && m->out.n)
        l.sign = numbers ? ')' : '*';
    return l;
}

/**
 * Tell whether a text that was written has an empty line in it, which may be one of a quote.
 * @param s (Str)
 * @return (bool)
 */
static bool has_blank(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        size_t k = i + 1;
        while (s.p[i] == '\n' && k < s.n && (s.p[k] == ' ' || s.p[k] == '>'))
            k++;
        if (s.p[i] == '\n' && k < s.n && s.p[k] == '\n')
            return true;
    }
    return false;
}

/**
 * Write one item of a list, or go on with the last one.
 * @param m (Md*)
 * @param l (List*)
 * @param n (Node*) what is in it; for an <li>, its children
 * @param on (bool) it belongs to the last item
 * @param depth (int)
 * @return (void)
 */
static void put_item(Md* m, List* l, Node* n, bool on, int depth) {
    char mark[24];
    Element* li        = el_is(n, T_li) ? (Element*)n : NULL;
    const size_t begin = m->out.n, prefix = m->prefix.n;
    const bool fresh = m->fresh;
    int len          = (int)l->indent;
    bool ticked      = false;
    const Str value  = li ? str_trim(el_get(li, A_value)) : S("");
    if (value.n && ch_digit(value.p[0]))
        l->next = CLAMP(atoi(value.p), 0, 999999999);
    if (!on) {
        len              = l->sign == '-' || l->sign == '*'
                               ? snprintf(mark, sizeof mark, "%c ", l->sign)
                               : snprintf(mark, sizeof mark, "%d%c ", l->next, l->sign);
        const bool first = m->tight && (l->next == 1 || l->sign == '-' || l->sign == '*');
        open_block(m, l->items ? !l->loose : first);
        buf_puts(&m->out, str_n(mark, (size_t)len));
        m->fresh = m->tight = true;
    }
    for (int i = 0; i < len; i++)
        buf_putc(&m->prefix, ' ');
    if (!m->cell && li && has_box(li, &ticked))
        line_box(&m->line, ticked);
    const size_t body = m->out.n;
    if (li)
        inside(m, n, depth);
    else
        walk(m, n, depth + 1);
    end_para(m);
    m->prefix.n = prefix;
    m->tight    = false;
    if (m->fresh && !on) {
        m->out.n = begin;
        m->fresh = fresh;
        return;
    }
    l->loose  = l->loose || has_blank(str_sub(buf_str(&m->out), MIN(body, m->out.n), m->out.n));
    l->indent = (size_t)len;
    if (!on) {
        l->items++;
        l->next = MIN(l->next + 1, 999999999);
    }
}

/**
 * Write a list. What stands in it between the items goes to the item before.
 * @param m (Md*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void put_list(Md* m, Element* e, int depth) {
    List l = list_begin(m, e);
    m->nest++;
    for (Node* c = kid(m, flat_first(&e->n)); c; c = kid(m, flat_next(c))) {
        const Element* k = as_el(c);
        const size_t at  = k ? note_number(m, k) : 0;
        if ((is_text(c) && !str_trim(buf_str(&as_text(c)->data)).n) || (!k && !is_text(c)))
            continue;
        if (k && (is_machine(m, (Element*)k) || export_hidden(k)))
            leave(m, c);
        else if (at && m->nest == 1)
            put_note(m, at);
        else if (!at) {
            put_item(m, &l, c, !el_is(c, T_li) && l.items, depth);
            leave(m, c);
        }
    }
    m->nest--;
    if (l.items) {
        m->list_end  = m->out.n;
        m->list_sign = l.sign;
    }
}

/**
 * Write a quote.
 * @param m (Md*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void put_quote(Md* m, Element* e, int depth) {
    const size_t begin = m->out.n;
    const bool fresh   = m->fresh;
    open_block(m, false);
    buf_puts(&m->out, S("> "));
    buf_puts(&m->prefix, S("> "));
    m->fresh = true;
    m->tight = false;
    m->nest++;
    inside(m, &e->n, depth);
    end_para(m);
    m->nest--;
    m->prefix.n -= 2;
    if (m->fresh) {
        m->out.n = begin;
        m->fresh = fresh;
    }
}

/**
 * Tell whether something in a cell needs lines of its own, or the cell is a text: then the table
 * only puts things into place.
 * @param cell (Element*)
 * @return (bool)
 */
static bool holds_blocks(Element* cell) {
    static const u16 tags[] = {T_pre, T_blockquote, T_table, T_h1, T_h2,   T_h3,
                               T_h4,  T_h5,         T_h6,    T_hr, T_form, T_article};
    size_t text             = 0;
    for (Node* n = cell->n.first; n; n = node_next(n, &cell->n)) {
        for (size_t i = 0; is_el(n) && i < ARRAY_LEN(tags); i++)
            if (el_is(n, tags[i]))
                return true;
        text += is_text(n) ? str_trim(buf_str(&as_text(n)->data)).n : 0;
    }
    return text > PROSE_CELL;
}

/**
 * Tell whether a table is one of data that Markdown can show as such.
 * @param g (const Grid*)
 * @param e (Element*)
 * @return (bool)
 */
static bool is_data(const Grid* g, Element* e) {
    const Str role = el_get(e, A_role);
    if (str_eq(role, S("presentation")) || str_eq(role, S("none")) || g->cols < 2 || g->much)
        return false;
    bool heads = g->heads > 0;
    for (size_t i = 0; i < g->v.n; i++) {
        if (holds_blocks(g->v.p[i].e))
            return false;
        heads = heads || g->v.p[i].head;
    }
    return heads || g->rows > 1;
}

/**
 * Write what tells the columns from the headings: how each is aligned.
 * @param m (Md*)
 * @param g (const Grid*)
 * @return (void)
 */
static void put_rule(Md* m, const Grid* g) {
    u8* align = xcalloc(g->cols, 1);
    for (size_t i = 0; i < g->v.n; i++) {
        const GridCell* c       = &g->v.p[i];
        const ComputedStyle* cs = c->e->style;
        if (c->row != MIN(g->heads, g->rows - 1) || c->cols > 1)
            continue;
        const Str said = el_get(c->e, A_align);
        cs             = c->head ? NULL : cs;
        align[c->col]  = (cs && cs->text_align == TA_RIGHT) || str_ieq(said, S("right"))     ? 2
                         : (cs && cs->text_align == TA_CENTER) || str_ieq(said, S("center")) ? 1
                                                                                             : 0;
    }
    buf_putc(&m->out, '|');
    for (u32 i = 0; i < g->cols; i++)
        buf_puts(&m->out, align[i] == 2   ? S(" ---: |")
                          : align[i] == 1 ? S(" :---: |")
                                          : S(" --- |"));
    free(align);
}

/**
 * Write a cell on one line.
 * @param m (Md*)
 * @param c (const GridCell*)
 * @param head (bool) it is in the row of headings
 * @param depth (int)
 * @return (void)
 */
static void put_cell(Md* m, const GridCell* c, bool head, int depth) {
    const u8 style = m->style;
    m->cell        = true;
    m->heading     = head;
    m->style       = c->head && !head ? MD_BOLD : 0;
    if (wanted(m, &c->e->n)) {
        inside(m, &c->e->n, depth);
        leave(m, &c->e->n);
    }
    m->cell = m->heading = false;
    m->style             = style;
    flush(m, LINE_CELL, &m->out);
}

/**
 * Write a table of data.
 * @param m (Md*)
 * @param g (const Grid*)
 * @param depth (int)
 * @return (void)
 */
static void put_grid(Md* m, const Grid* g, int depth) {
    GridWalk w;
    grid_walk(&w, g);
    bool ruled = false;
    for (u32 row = 0; row < g->rows && !m->full && m->phase != OVER; row++) {
        const bool ahead   = m->phase == AHEAD;
        const size_t begin = m->out.n;
        const bool fresh   = m->fresh;
        grid_row(&w, row);
        if (!ruled && (row || !g->heads)) {
            open_block(m, false);
            buf_putc(&m->out, '|');
            for (u32 i = 0; i < g->cols; i++)
                buf_puts(&m->out, S("  |"));
            new_line(m, false);
            put_rule(m, g);
            ruled = true;
        }
        open_block(m, ruled);
        buf_putc(&m->out, '|');
        for (u32 col = 0; col < g->cols; col++) {
            const GridCell* c = w.at[col] < 0 ? NULL : &g->v.p[w.at[col]];
            buf_putc(&m->out, ' ');
            if (c && c->row == row && c->col == col)
                put_cell(m, c, row < g->heads && !ruled, depth);
            buf_puts(&m->out, S(" |"));
        }
        if (ahead && m->phase == AHEAD) {
            m->out.n = begin;
            m->fresh = fresh;
            ruled    = false;
            continue;
        }
        if (!ruled) {
            new_line(m, false);
            put_rule(m, g);
            ruled = true;
        }
    }
    grid_walk_free(&w);
}

/**
 * Write a table, or what is in the cells of one that only puts things into place.
 * @param m (Md*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void put_table(Md* m, Element* e, int depth) {
    Grid g = {0};
    grid_read(&g, e);
    if (m->cell || !is_data(&g, e)) {
        inside(m, &e->n, depth);
        end_para(m);
        grid_free(&g);
        return;
    }
    for (Node* c = flat_first(&e->n); c && m->phase == ALL_IN; c = flat_next(c))
        if (el_is(c, T_caption) && !export_hidden((Element*)c)) {
            inside(m, c, depth);
            end_para(m);
        }
    put_grid(m, &g, depth);
    grid_free(&g);
}

/**
 * Tell how large a heading is.
 * @param e (const Element*)
 * @return (int) 1 to 6, or 0 for something else
 */
static int heading_level(const Element* e) {
    if (e->tag >= T_h1 && e->tag <= T_h6)
        return (int)(e->tag - T_h1) + 1;
    if (!str_eq(el_get(e, A_role), S("heading")))
        return 0;
    const Str level = el_get(e, ATOM("aria-level"));
    return level.n == 1 && level.p[0] >= '1' && level.p[0] <= '6' ? level.p[0] - '0' : 2;
}

/**
 * Write a heading.
 * @param m (Md*)
 * @param e (Element*)
 * @param level (int)
 * @param depth (int)
 * @return (void)
 */
static void put_heading(Md* m, Element* e, int level, int depth) {
    const bool was = m->heading, cell = m->cell;
    m->heading = m->cell = true;
    inside(m, &e->n, depth);
    m->heading = was;
    m->cell    = cell;
    if (cell || line_empty(&m->line))
        return;
    open_block(m, false);
    buf_puts(&m->out, str_n(&"###### "[6 - level], (size_t)level + 1));
    flush(m, LINE_HEAD, &m->out);
}

/**
 * Tell whether an element is code of several lines, though it is no <pre>.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_code_block(const Element* e) {
    const ComputedStyle* cs = e->style;
    if (e->tag == T_pre || e->tag == T_listing || e->tag == T_xmp)
        return true;
    return e->tag == T_code && cs && cs->display == DISP_BLOCK &&
           (cs->white_space == WS_PRE || cs->white_space == WS_PRE_WRAP);
}

/**
 * Write a block.
 * @param m (Md*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void put_block(Md* m, Element* e, int depth) {
    const int level = heading_level(e);
    const u8 style  = m->style;
    const u32 link  = m->link;
    const Str url   = link ? m->line.urls.p[link - 1] : S("");
    end_para(m);
    if (link && !m->cell)
        m->link = line_url(&m->line, url);
    const bool deep = m->cell || m->nest >= NEST_MOST;
    if (level)
        put_heading(m, e, level, depth);
    else if (is_code_block(e))
        put_code(m, e);
    else if (e->tag == T_hr && !m->cell) {
        const bool dash = m->fresh && m->out.n > 1 && m->out.p[m->out.n - 2] == '-';
        open_block(m, false);
        buf_puts(&m->out, dash ? S("***") : S("---"));
    } else if (grid_is_table(e))
        put_table(m, e, depth);
    else if (!deep && (e->tag == T_ul || e->tag == T_ol || e->tag == T_menu))
        put_list(m, e, depth);
    else if (!deep && e->tag == T_blockquote)
        put_quote(m, e, depth);
    else {
        if ((e->tag == T_dt || e->tag == T_summary) && !m->heading)
            m->style |= MD_BOLD;
        inside(m, &e->n, depth);
    }
    end_para(m);
    m->style = style;
    m->link  = link && !m->cell && !m->plain ? line_url(&m->line, url) : link;
}

/**
 * Take only the text of what is nested too deep.
 * @param m (Md*)
 * @param root (Node*)
 * @return (void)
 */
static void flatten(Md* m, Node* root) {
    for (Node* n = root; n;) {
        if (is_el(n) && (is_machine(m, (Element*)n) || export_hidden((Element*)n))) {
            n = node_next_skip(n, root);
            continue;
        }
        if (is_text(n) && wanted(m, n))
            put_text(m, n, PIECE_TEXT);
        n = node_next(n, root);
    }
}

/**
 * Take over a node with all that is in it.
 * @param m (Md*)
 * @param n (Node*)
 * @param depth (int)
 * @return (void)
 */
static void walk(Md* m, Node* n, int depth) {
    if (is_text(n)) {
        put_text(m, n, PIECE_TEXT);
        return;
    }
    Element* e = as_el(n);
    if (!e)
        return;
    if (depth > DEPTH_MOST)
        flatten(m, n);
    else if (export_hidden(e) || leads_back(m, e))
        ;
    else if (art_is_formula(e))
        put_formula(m, e);
    else if (is_machine(m, e))
        ;
    else if (note_number(m, e) && !m->in_note) {
        if (!m->nest && !m->cell) {
            end_para(m);
            put_note(m, note_number(m, e));
        }
    } else if (art_in_line(e))
        put_inline(m, e, depth);
    else
        put_block(m, e, depth);
    leave(m, n);
}

/**
 * Begin with a document.
 * @param d (Document*)
 * @return (Md)
 */
static Md begin(Document* d) {
    const ptrdiff_t h = str_find_ch(d->url, '#');
    return (Md){.d    = d,
                .base = d->base_url.n ? d->base_url : d->url,
                .here = h < 0 ? d->url : str_sub(d->url, 0, (size_t)h)};
}

/**
 * Write the footnotes that were not among the text, give out what was written, and free the rest.
 * @param m (Md*)
 * @param out (Buf*)
 * @param much (bool*)
 * @return (bool) false when it is nothing, or too much
 */
static bool finish(Md* m, Buf* out, bool* much) {
    end_para(m);
    for (size_t i = 0; i < m->notes.n && !m->full; i++)
        put_note(m, i + 1);
    *much         = m->full || m->out.n > EXPORT_TEXT_MOST;
    const bool ok = m->out.n && !*much;

    for (size_t i = 0; i + 2 < m->out.n; i++)
        if ((u8)m->out.p[i] == 0xED && (u8)m->out.p[i + 1] >= 0xA0)
            memcpy(m->out.p + i, "\xEF\xBF\xBD", 3);
    if (ok) {
        buf_puts(out, buf_str(&m->out));
        buf_putc(out, '\n');
    }
    buf_free(&m->out);
    buf_free(&m->prefix);
    line_free(&m->line);
    arena_free(&m->mem);
    vec_free(&m->notes);
    map_free(&m->note_of);
    return ok;
}

/**
 * Write the article of a document, as the reader finds it, without its title.
 * @param d (Document*)
 * @param asked (bool) the user reads it, however short it is
 * @param info (ArtInfo*) empty; gets what stands above it
 * @param out (Buf*)
 * @param much (bool*)
 * @return (bool) false when there is none
 */
bool export_article(Document* d, bool asked, ArtInfo* info, Buf* out, bool* much) {
    ArtScan s = {.as_text = true, .hides = export_hidden};
    *much     = false;
    art_scan(&s, d);
    if (s.v.n >= ART_ELEMENTS || !(asked ? art_worth(&s) : art_is_article(&s))) {
        art_scan_free(&s);
        return false;
    }
    Document* copy = doc_new(true);
    Element *html = el_new(copy, NS_HTML, T_html), *body = el_new(copy, NS_HTML, T_body);
    free((char*)copy->url.p);
    free((char*)copy->base_url.p);
    copy->url      = str_n(str_dupz(d->url), d->url.n);
    copy->base_url = str_n(str_dupz(d->base_url), d->base_url.n);
    node_append(&copy->n, &html->n);
    node_append(&html->n, &body->n);
    art_info(&s, d, info);
    art_copy(&s, info, body, NULL);
    Md m = begin(copy);
    find_notes(&m, &body->n);
    inside(&m, &body->n, 0);
    const bool ok = finish(&m, out, much);
    doc_free(copy);
    art_scan_free(&s);
    return ok;
}

/**
 * Write all that a document shows.
 * @param d (Document*)
 * @param out (Buf*)
 * @param much (bool*)
 * @return (bool)
 */
bool export_whole(Document* d, Buf* out, bool* much) {
    Element* body = doc_body(d);
    *much         = false;
    if (!body)
        return false;
    Md m = begin(d);
    find_notes(&m, &body->n);
    inside(&m, &body->n, 0);
    return finish(&m, out, much);
}

/**
 * Return where a place in the document comes in the order of its nodes.
 * @param p (DomPoint)
 * @return (Node*) p.node when it is a text, else the node that begins there; NULL: the end
 */
static Node* node_from(DomPoint p) {
    if (is_text(p.node))
        return p.node;
    Node* n = p.node->first;
    for (u32 i = 0; n && i < p.off; i++)
        n = n->next;
    for (Node* up = p.node; !n && up; up = flat_parent(up))
        n = flat_next(up);
    return n;
}

/**
 * Turn an offset in UTF-16 into one in bytes.
 * @param n (Node*) a text
 * @param off (u32)
 * @return (u32)
 */
static u32 byte_at(Node* n, u32 off) {
    const Str s   = buf_str(&as_text(n)->data);
    const char *p = s.p, *end = s.p + s.n;
    for (u32 k = 0; p < end && k < off;)
        k += utf8_next(&p, end) > 0xFFFF ? 2 : 1;
    return (u32)(p - s.p);
}

/**
 * Find the block that a range is in. Its text keeps the emphasis and the link that it has there.
 * @param r (const ExportRange*)
 * @return (Node*) or NULL
 */
static Node* range_root(const ExportRange* r) {
    Node* root = r->a.node;
    while (root && (is_text(root) || !is_in(r->b.node, root)))
        root = flat_parent(root);
    while (is_el(root) && art_in_line((Element*)root) && is_el(flat_parent(root)))
        root = flat_parent(root);
    while ((el_is(root, T_tr) || el_is(root, T_tbody) || el_is(root, T_thead) ||
            el_is(root, T_tfoot)) &&
           is_el(flat_parent(root)))
        root = flat_parent(root);
    for (Node* up = root; up; up = flat_parent(up))
        if (el_is(up, T_pre))
            return up;
    return root;
}

/**
 * Write a part of a document.
 * @param d (Document*)
 * @param r (const ExportRange*)
 * @param out (Buf*)
 * @param much (bool*)
 * @return (bool)
 */
bool export_range(Document* d, const ExportRange* r, Buf* out, bool* much) {
    Node* root       = range_root(r);
    const Element* e = as_el(root);
    *much            = false;
    if (!root)
        return false;
    Md m       = begin(d);
    m.phase    = AHEAD;
    m.begin    = node_from(r->a);
    m.stop     = node_from(r->b);
    m.begin_at = is_text(r->a.node) ? byte_at(r->a.node, r->a.off) : 0;
    m.stop_at  = is_text(r->b.node) ? byte_at(r->b.node, r->b.off) : 0;
    m.stop_in  = is_text(r->b.node);
    if (m.begin && e && (e->tag == T_ul || e->tag == T_ol || e->tag == T_pre || grid_is_table(e)))
        walk(&m, root, 0);
    else if (m.begin)
        inside(&m, root, 0);
    return finish(&m, out, much);
}

/**
 * Append the letters of a cell, with \n between its lines.
 * @param d (Document*)
 * @param cell (Element*)
 * @param out (Buf*)
 * @return (void)
 */
void cell_text(Document* d, Element* cell, Buf* out) {
    Md m   = begin(d);
    m.cell = m.plain = true;
    inside(&m, &cell->n, 0);
    line_plain(&m.line, out);
    finish(&m, &(Buf){0}, &(bool){false});
}
