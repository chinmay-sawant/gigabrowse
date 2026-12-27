#include "internal.h"
#include "cssc.h"

static const CDecl fill_height[] = {D(height, PCT(100)), {0}},
                   image_body[]  = {D(margin, NUM(0)),
                                    D(min_height, PCT(100)),
                                    D(display, KW(flex)),
                                    D(background, RGB(0x0e0e0e)),
                                    {0}},
                   image_img[]   = {D(margin, KW(auto)), D(max_width, PCT(100)), {0}},
                   text_pre[]    = {D(overflow_wrap, KW(break_word)),
                                    D(white_space, KW(pre_wrap)),
                                    {0}},
                   error_body[]  = {D(font, PX(14), KW(sans_serif)), D(color, KW(gray)), {0}};

/**
 * Append a new HTML element, with a text child when text is not empty, and return it.
 * @param v (View*)
 * @param parent (Node*)
 * @param tag (Atom)
 * @param text (Str)
 * @return (Element*)
 */
static Element* add(View* v, Node* parent, Atom tag, Str text) {
    Element* e = el_new(v->doc, NS_HTML, tag);
    if (text.n)
        node_append(&e->n, text_new(v->doc, text));
    node_append(parent, &e->n);
    return e;
}

/**
 * html, head with one <meta> and a title, and an empty body, which is returned.
 * @param v (View*)
 * @param meta (Str)
 * @param content (Str)
 * @param title (Str)
 * @return (Element*)
 */
static Element* skeleton(View* v, Str meta, Str content, Str title) {
    Element *html = el_new(v->doc, NS_HTML, T_html), *head = add(v, &html->n, T_head, (Str){0}),
            *body, *m                                      = add(v, &head->n, T_meta, (Str){0});
    el_set(m, A_name, meta);
    el_set(m, A_content, content);
    if (title.n)
        add(v, &head->n, T_title, title);
    body = add(v, &html->n, T_body, (Str){0});
    node_append(&v->doc->n, &html->n);
    return body;
}

/**
 * Fill the empty document of a view with the page that says loading failed.
 * @param v (View*)
 * @return (void)
 */
void view_doc_error(View* v) {
    Element* b = skeleton(v, S("color-scheme"), S("light dark"), S("Error"));
    style_inline_table(v->se, b, error_body);
    add(v, &b->n, T_p, S("This page could not be loaded."));
}

/**
 * Fill the empty document of a view with a viewer for the image at its own URL.
 * @param v (View*)
 * @return (void)
 */
void view_doc_image(View* v) {
    Element *b   = skeleton(v, S("viewport"), S("width=device-width"), (Str){0}),
            *img = el_new(v->doc, NS_HTML, T_img);
    style_inline_table(v->se, (Element*)b->n.parent, fill_height);
    style_inline_table(v->se, b, image_body);
    style_inline_table(v->se, img, image_img);
    el_set(img, A_src, v->url.href);
    node_append(&b->n, &img->n);
}

/**
 * `in` holds the names, each ended by a NUL: what net gives for a file: directory.
 * @param v (View*)
 * @return (void)
 */
static void listing(View* v) {
    Buf path = {0};
    url_percent_decode(v->url.path, &path);
    Element *b = skeleton(v, S("color-scheme"), S("light dark"), buf_str(&path)), *a;
    add(v, &b->n, T_h1, buf_str(&path));
    Element* ul = add(v, &b->n, T_ul, (Str){0});
    a           = add(v, &add(v, &ul->n, T_li, (Str){0})->n, T_a, S(".."));
    el_set(a, A_href, S("../"));
    for (Str s = buf_str(&v->in); s.n;) {
        ptrdiff_t e = str_find_ch(s, 0);
        Str name    = e < 0 ? s : str_sub(s, 0, (size_t)e);
        Buf h = {0}, shown = {0};
        buf_puts(&h, S("./"));
        url_percent_encode(name, "component", &h);
        decode_text(name, "UTF-8", &shown);
        a = add(v, &add(v, &ul->n, T_li, (Str){0})->n, T_a, buf_str(&shown));
        el_set(a, A_href, buf_str(&h));
        buf_free(&h);
        buf_free(&shown);
        s = str_sub(s, name.n + 1, s.n);
    }
    buf_free(&path);
}

/**
 * Puts the next part of `in` on the page. False: nothing to do until more comes.
 * @param v (View*)
 * @return (bool)
 */
bool view_doc_feed(View* v) {
    if (v->kind == DOC_DIR) {
        if (!v->eof)
            return false;
        listing(v);
    } else {
        if (!v->pre) {
            Element* b = skeleton(v, S("color-scheme"), S("light dark"), (Str){0});
            v->pre     = add(v, &b->n, T_pre, (Str){0});
            style_inline_table(v->se, v->pre, text_pre);
        }
        size_t from = v->at, to = MIN(v->in.n, from + (1u << 16));
        const char* p = v->in.p;
        if (to < v->in.n)
            while (to > from && ((u8)p[to] & 0xC0) == 0x80)
                to--;
        if (to > from && p[to - 1] == '\r' && !(v->eof && to == v->in.n))
            to--;
        if (to > from) {
            Buf t = {0};
            for (size_t i = from; i < to; i++) {
                if (p[i] == '\r') {
                    if (i + 1 >= v->in.n || p[i + 1] != '\n')
                        buf_putc(&t, '\n');
                } else if (!p[i])
                    buf_put_cp(&t, CP_BAD);
                else
                    buf_putc(&t, p[i]);
            }
            v->at   = to;
            Node* n = v->pre->n.last;
            if (n && n->type == NODE_TEXT)
                text_replace((Text*)n, SIZE_MAX, 0, buf_str(&t));
            else if (t.n)
                node_append(&v->pre->n, text_new(v->doc, buf_str(&t)));
            buf_free(&t);
            return true;
        }
        if (!v->eof)
            return false;
    }
    v->stage = ST_DEFER;
    view_set_ready(v, "interactive");
    return true;
}
