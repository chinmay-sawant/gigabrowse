#ifndef LAYOUT_TEST_PAGE_H
#define LAYOUT_TEST_PAGE_H
#include "../test.h"
#include "image.h"
#include "layout.h"
#include <math.h>

#define PG __attribute__((unused)) static
#define WPT "third_party/wpt"

typedef struct Page {
    Document* doc;
    StyleEngine* se;
    FontSet* fs;
    Layout* l;
    f32 vw, vh;
    bool scrollbars;
    Str dir;
    Font* ahem;
    VEC(Sheet*) sheets;
    VEC(Font*) fonts;
    VEC(struct PImg {
        Str url;
        Image* im;
    })
    imgs;
    Arena a;
} Page;

/**
 * Load a font file, owned by the caller; NULL when it cannot be read.
 * @param path (const char*)
 * @return (Font*)
 */
PG Font* page_font(const char* path) {
    Buf b   = {0};
    Font* f = file_read(path, &b) ? font_load(buf_str(&b), 0) : NULL;
    buf_free(&b);
    return f;
}

/**
 * URL of a test page to a path below third_party/wpt; "" when it is not a local file.
 * @param p (const Page*)
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
PG void page_path(const Page* p, Str url, Buf* out) {
    ptrdiff_t cut = str_find_ch(url, '#');
    if (cut >= 0)
        url.n = (size_t)cut;
    if ((cut = str_find_ch(url, '?')) >= 0)
        url.n = (size_t)cut;
    if (str_starts(url, S("http://wpt/")))
        url = str_sub(url, 10, url.n);
    if (!url.n || str_find(url, S(":")) >= 0 || str_starts(url, S("//")))
        return;
    if (url.p[0] == '/')
        buf_puts(out, S(WPT));
    else {
        buf_puts(out, p->dir);
        buf_putc(out, '/');
    }
    buf_puts(out, url);
    buf_putc(out, 0);
    out->n--;
}

/**
 * The bytes behind a URL: a local file or data:.
 * @param p (const Page*)
 * @param url (Str)
 * @param out (Buf*)
 * @return (bool)
 */
PG bool page_fetch(const Page* p, Str url, Buf* out) {
    url = str_trim(url);
    if (!str_ieq(str_sub(url, 0, MIN(url.n, 5)), S("data:"))) {
        Buf path = {0};
        page_path(p, url, &path);
        bool ok = path.n && file_read(path.p, out);
        buf_free(&path);
        return ok;
    }
    ptrdiff_t comma = str_find_ch(url, ',');
    if (comma < 0)
        return false;
    bool b64 = str_find(str_sub(url, 0, (size_t)comma), S(";base64")) >= 0;
    u32 bits = 0;
    int n    = 0;
    for (size_t i = (size_t)comma + 1; i < url.n; i++) {
        int c = (u8)url.p[i];
        if (c == '%' && i + 2 < url.n && ch_hex(url.p[i + 1]) >= 0 && ch_hex(url.p[i + 2]) >= 0) {
            char h[3] = {url.p[i + 1], url.p[i + 2], 0};
            c         = (int)strtol(h, NULL, 16);
            i += 2;
        }
        if (!b64) {
            buf_putc(out, (char)c);
            continue;
        }
        int v = c >= 'A' && c <= 'Z'   ? c - 'A'
                : c >= 'a' && c <= 'z' ? c - 'a' + 26
                : c >= '0' && c <= '9' ? c - '0' + 52
                : c == '+' || c == '-' ? 62
                : c == '/' || c == '_' ? 63
                                       : -1;
        if (v < 0)
            continue;
        bits = bits << 6 | (u32)v;
        if ((n = (n + 6) % 8) < 6)
            buf_putc(out, (char)(bits >> n));
    }
    return true;
}

PG bool (*page_more_replaced)(Page* p, Element* e, ReplacedInfo* out);
static bool (*page_float_shape)(void* ud, FloatShape* s) __attribute__((unused));

/**
 * Return the natural size of replaced elements (LayoutHooks.replaced).
 * @param ud (void*)
 * @param e (Element*)
 * @param out (ReplacedInfo*)
 * @return (bool)
 */
PG bool page_replaced(void* ud, Element* e, ReplacedInfo* out) {
    Page* p = ud;
    if (page_more_replaced && page_more_replaced(p, e, out))
        return true;
    *out = (ReplacedInfo){0};
    if (el_is(&e->n, T_canvas) || el_is(&e->n, T_video) || el_is(&e->n, T_iframe) ||
        el_is(&e->n, T_embed)) {
        f32 w = 300, h = 150;
        if (e->tag == T_canvas) {
            if (el_has(e, A_width))
                w = (f32)atoi(el_get(e, A_width).p);
            if (el_has(e, A_height))
                h = (f32)atoi(el_get(e, A_height).p);
            out->ratio = h > 0 ? w / h : 0;
        }
        out->has_w = out->has_h = true;
        out->w                  = w;
        out->h                  = h;
        return true;
    }
    Str src = el_is(&e->n, T_object)                         ? el_get(e, A_data)
              : el_is(&e->n, T_img) || el_is(&e->n, T_input) ? el_get(e, A_src)
                                                             : (Str){0};
    if (el_is(&e->n, T_input) && !str_ieq(el_get(e, A_type), S("image")))
        return false;
    Buf data = {0};
    int w = 0, h = 0;
    bool ok = src.n && page_fetch(p, src, &data) && image_size(buf_str(&data), &w, &h);
    if (ok)
        *out = (ReplacedInfo){.has_w = true,
                              .has_h = true,
                              .w     = (f32)w,
                              .h     = (f32)h,
                              .ratio = h ? (f32)w / (f32)h : 0};
    buf_free(&data);
    return ok;
}

/**
 * Return the text shown in a text control (LayoutHooks.control_text).
 * @param ud (void*)
 * @param e (Element*)
 * @param text (Str*)
 * @param placeholder (bool*)
 * @return (bool)
 */
PG bool page_control_text(void* ud, Element* e, Str* text, bool* placeholder) {
    if (!el_is(&e->n, T_input) && !el_is(&e->n, T_textarea))
        return false;
    static const char* const other[] = {"hidden", "checkbox", "radio",  "image", "range",
                                        "color",  "file",     "submit", "reset", "button"};
    Str t                            = el_get(e, A_type);
    if (e->tag == T_input)
        for (size_t i = 0; i < ARRAY_LEN(other); i++)
            if (str_ieq(t, str_c(other[i])))
                return false;
    static Buf area;
    *text = el_get(e, A_value);
    if (e->tag == T_textarea) {
        area.n = 0;
        node_text_content(&e->n, &area);
        *text = buf_str(&area);
    }
    if ((*placeholder = !text->n && el_has(e, A_placeholder)))
        *text = el_get(e, A_placeholder);
    return true;
}

/**
 * Bases for url(): a file below WPT becomes http://wpt/...
 * @param p (const Page*)
 * @param url (Str)
 * @param a (Arena*)
 * @return (Str)
 */
PG Str page_url(const Page* p, Str url, Arena* a) {
    if (str_ieq(str_sub(url, 0, MIN(url.n, 5)), S("data:")))
        return arena_str(a, url);
    Buf b = {0};
    page_path(p, url, &b);
    Str r = b.n ? arena_printf(
                      a, "http://wpt" STR_FMT,
                      STR_ARG(str_sub(buf_str(&b),
                                      str_starts(buf_str(&b), S(WPT)) ? sizeof WPT - 1 : 0, b.n)))
                : (Str){0};
    buf_free(&b);
    return r;
}

/**
 * Return s without a UTF-8 byte order mark.
 * @param s (Str)
 * @return (Str)
 */
static inline Str no_bom(Str s) {
    return str_starts(s, S("\xEF\xBB\xBF")) ? str_sub(s, 3, s.n) : s;
}

/**
 * Load the imports of a sheet from disk, at most 5 levels deep.
 * @param p (Page*)
 * @param s (Sheet*)
 * @param depth (int)
 * @return (void)
 */
PG void page_imports(Page* p, Sheet* s, int depth) {
    Str url, media;
    for (int i = 0; depth < 5 && sheet_next_import(s, i, &url, &media); i++) {
        Buf path = {0}, css = {0};
        page_path(p, url, &path);
        if (path.n && file_read(path.p, &css)) {
            Sheet* c = sheet_parse_q(no_bom(buf_str(&css)), page_url(p, url, &p->a), ORIGIN_AUTHOR,
                                     p->doc->quirks == QUIRKS_YES);
            page_imports(p, c, depth + 1);
            sheet_set_import(s, i, c);
            sheet_unref(c);
        }
        buf_free(&path);
        buf_free(&css);
    }
}

/**
 * Load the style and link elements of the document and install their sheets.
 * @param p (Page*)
 * @return (void)
 */
PG void page_sheets(Page* p) {
    Str here         = page_url(p, S("x"), &p->a);
    p->doc->base_url = str_c(str_dupz(here));
    for (Node* n = p->doc->n.first; n; n = node_next(n, &p->doc->n)) {
        if (!is_el(n))
            continue;
        Element* e = (Element*)n;
        Str base   = here;
        Buf css    = {0};
        if (e->tag == T_style)
            node_text_content(n, &css);
        else if (el_is(n, T_link) && str_find(el_get(e, A_rel), S("stylesheet")) >= 0) {
            Buf path = {0};
            page_path(p, el_get(e, A_href), &path);
            if (path.n)
                file_read(path.p, &css);
            buf_free(&path);
            base = page_url(p, el_get(e, A_href), &p->a);
        }
        if (css.n) {
            Sheet* s = sheet_parse_q(no_bom(buf_str(&css)), base, ORIGIN_AUTHOR,
                                     p->doc->quirks == QUIRKS_YES);
            if (el_has(e, A_media))
                sheet_set_media(s, el_get(e, A_media));
            sheet_set_owner(s, e);
            page_imports(p, s, 0);
            vec_push(&p->sheets, s);
        }
        buf_free(&css);
    }
    style_set_sheets(p->se, &p->doc->n, p->sheets.p, (int)p->sheets.n);
}

/**
 * Load the first available source of each @font-face rule.
 * @param p (Page*)
 * @return (void)
 */
PG void page_faces(Page* p) {
    int n;
    const FontFaceReq* f = style_font_faces(p->se, &n);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < f[i].n; k++) {
            Buf path = {0};
            page_path(p, f[i].urls[k], &path);
            Font* font = f[i].is_local[k] ? font_local(f[i].urls[k])
                         : path.n         ? page_font(path.p)
                                          : NULL;
            buf_free(&path);
            if (!font)
                continue;
            fontset_set_font(p->fs, f[i].id, font);
            vec_push(&p->fonts, font);
            break;
        }
}

/**
 * Return the decoded image of a URL, cached with the page; NULL when it fails.
 * @param p (Page*)
 * @param url (Str)
 * @return (Image*)
 */
PG Image* page_image(Page* p, Str url) {
    for (size_t i = 0; i < p->imgs.n; i++)
        if (str_eq(p->imgs.p[i].url, url))
            return p->imgs.p[i].im;
    Buf data  = {0};
    Image* im = page_fetch(p, url, &data) ? image_decode(buf_str(&data)) : NULL;
    vec_push(&p->imgs, (struct PImg){arena_str(&p->a, url), im});
    buf_free(&data);
    return im;
}

/**
 * What the engine does once images have arrived: styles point to them.
 * @param p (Page*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
PG void page_style_images(Page* p, const ComputedStyle* cs) {
    if (!cs)
        return;
    CssImage* li = (CssImage*)(uintptr_t)&cs->list_image;
    if (li->kind == IMG_URL)
        li->res = page_image(p, li->url);
    for (int i = 0; i < cs->content.n; i++)
        if (cs->content.items[i].kind == CT_IMAGE && cs->content.items[i].img.kind == IMG_URL)
            cs->content.items[i].img.res = page_image(p, cs->content.items[i].img.url);
}

/**
 * Load the images named by the styles of all elements and pseudo-elements.
 * @param p (Page*)
 * @return (void)
 */
PG void page_images(Page* p) {
    for (Node* n = p->doc->n.first; n; n = node_next(n, &p->doc->n)) {
        if (!is_el(n))
            continue;
        page_style_images(p, style_of(p->se, (Element*)n));
        for (int k = 0; k <= PSEUDO_MARKER; k++)
            page_style_images(p, style_of_pseudo(p->se, (Element*)n, k));
    }
}

/**
 * Update styles and layout until container queries settle; true when layout changed.
 * @param p (Page*)
 * @return (bool)
 */
PG bool page_update(Page* p) {
    bool changed = false;
    for (int i = 0; i < 4; i++) {
        style_update(p->se);
        page_images(p);
        changed |= layout_update(p->l);
        if (!style_containers_changed(p->se))
            break;
    }
    return changed;
}

/**
 * Return the content size of a query container (StyleHooks.container_size).
 * @param ud (void*)
 * @param e (Element*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
PG bool page_container(void* ud, Element* e, f32* w, f32* h) {
    Box* b = box_of(&e->n);
    if (!b)
        return false;
    Rect r = box_content_rect(b);
    *w     = r.w;
    *h     = r.h;
    return true;
}

/**
 * Load, style and lay out a document whose files are looked up in dir.
 * @param html (Str)
 * @param dir (const char*)
 * @param xml (bool)
 * @param vw (f32)
 * @param vh (f32)
 * @param scrollbars (bool)
 * @return (Page*)
 */
PG Page* page_open(Str html, const char* dir, bool xml, f32 vw, f32 vh, bool scrollbars) {
    text_init();
    Page* p       = xcalloc(1, sizeof *p);
    p->vw         = vw;
    p->vh         = vh;
    p->scrollbars = scrollbars;
    p->dir        = str_c(str_dupz(str_c(dir)));
    p->fs         = fontset_new();
    p->ahem       = page_font(WPT "/fonts/Ahem.ttf");
    if (p->ahem)
        fontset_add(p->fs, S("Ahem"), 1, 1000, 50, 200, 0, NULL, 0, p->ahem);
    p->doc  = doc_new(!xml);
    Str err = {0};
    if (xml)
        xml_parse(p->doc, html, &err);
    else
        html_parse(p->doc, html, true);
    free((char*)err.p);
    p->se =
        style_engine_new(p->doc, p->fs, &(StyleHooks){.ud = p, .container_size = page_container});
    style_set_env(p->se, &(MediaEnv){.width        = vw,
                                     .height       = vh,
                                     .dpr          = 1,
                                     .hover        = true,
                                     .fine_pointer = true,
                                     .page_zoom    = 1});
    page_sheets(p);
    style_update(p->se);
    page_faces(p);
    p->l = layout_new(p->doc, p->se, p->fs,
                      &(LayoutHooks){.ud           = p,
                                     .replaced     = page_replaced,
                                     .control_text = page_control_text,
                                     .float_shape  = page_float_shape});
    layout_set_viewport(p->l, vw, vh, scrollbars);
    page_update(p);
    return p;
}

/**
 * Free a page with its layout, styles, fonts and images.
 * @param p (Page*)
 * @return (void)
 */
PG void page_free(Page* p) {
    layout_free(p->l);
    style_engine_free(p->se);
    doc_free(p->doc);
    for (size_t i = 0; i < p->sheets.n; i++)
        sheet_unref(p->sheets.p[i]);
    fontset_free(p->fs);
    for (size_t i = 0; i < p->fonts.n; i++)
        font_unref(p->fonts.p[i]);
    if (p->ahem)
        font_unref(p->ahem);
    for (size_t i = 0; i < p->imgs.n; i++)
        if (p->imgs.p[i].im)
            image_free(p->imgs.p[i].im);
    vec_free(&p->sheets);
    vec_free(&p->fonts);
    vec_free(&p->imgs);
    arena_free(&p->a);
    free((char*)p->dir.p);
    free(p);
}

/**
 * Open a page from disk, as XML by its extension; NULL when it cannot be read.
 * @param path (const char*)
 * @param vw (f32)
 * @param vh (f32)
 * @param scrollbars (bool)
 * @return (Page*)
 */
PG Page* page_file(const char* path, f32 vw, f32 vh, bool scrollbars) {
    Buf b = {0};
    if (!file_read(path, &b))
        return NULL;
    Str dir = str_c(path);
    while (dir.n && dir.p[dir.n - 1] != '/')
        dir.n--;
    if (dir.n)
        dir.n--;
    char* d = str_dupz(dir);
    Str ps  = str_c(path);
    Page* p =
        page_open(no_bom(buf_str(&b)), d,
                  str_ends(ps, S(".xht")) || str_ends(ps, S(".xhtml")) || str_ends(ps, S(".xml")),
                  vw, vh, scrollbars);
    free(d);
    buf_free(&b);
    return p;
}

#define page_html(html) page_open(str_c(html), ".", false, 800, 600, false)

/**
 * Return the element with an id, or NULL.
 * @param p (Page*)
 * @param id (const char*)
 * @return (Element*)
 */
PG Element* page_id(Page* p, const char* id) { return doc_by_id(p->doc, atom(str_c(id))); }
#endif
