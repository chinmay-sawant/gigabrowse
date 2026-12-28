#include "print.h"
#include "far.h"
#include "css_props.h"
#include "input.h"
#include "pdf.h"
#include "pdf_view.h"

#define PAPER_DOTS (300 / 96.f)

enum { MAX_SHRINK = 2 };

typedef struct Link {
    int sheet, to;
    Rect r;
    f32 y;
    Str url;
} Link;

typedef struct Filing {
    struct Print* pr;
    int* number;
    int n;
    Arena mem;
    VEC(Link) links;
    Link one;
} Filing;

typedef struct Writing {
    Filing f;
    PdfDoc* d;
    size_t link;
    int next, left;
} Writing;

/**
 * Tell whether a document is laid out for paper: it is printed itself, or is in one that is.
 * @param v (const View*)
 * @return (bool)
 */
bool view_prints(const View* v) {
    const struct Print* pr = v->b->print;
    for (const Page* p = pr ? v->p : NULL; p; p = p->parent)
        if (p->v == pr->v)
            return true;
    return false;
}

/**
 * Tell whether a tab stands still because something of it is printed.
 * @param p (Page*)
 * @return (bool)
 */
bool print_holds(Page* p) {
    const struct Print* pr = p->b->print;
    return pr && pr->held && root_of(pr->v->p) == p;
}

/**
 * Let a page of the host run also while a script of another page waits for the user.
 * @param p (Page*)
 * @param on (bool)
 * @return (void)
 */
void page_set_beside(Page* p, bool on) { p->beside = on; }

/**
 * Store the size of the paper as a document sees it; false when it is not the one printed.
 * @param p (const Page*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
bool print_view_size(const Page* p, f32* w, f32* h) {
    const struct Print* pr = p->b->print;
    if (!pr || pr->v != p->v || pr->file)
        return false;
    if (w)
        *w = pr->w;
    if (h)
        *h = pr->h;
    return true;
}

/**
 * Forget the file that is being written.
 * @param pr (struct Print*)
 * @return (void)
 */
static void writing_free(struct Print* pr) {
    Writing* w = pr->writing;
    if (!w)
        return;
    pr->writing = NULL;
    pdf_free(w->d);
    vec_free(&w->f.links);
    arena_free(&w->f.mem);
    free(w->f.number);
    free(w);
}

/**
 * Forget the printing at hand.
 * @param b (Browser*)
 * @return (void)
 */
void print_drop(Browser* b) {
    struct Print* pr = b->print;
    if (!pr)
        return;
    b->print = NULL;
    writing_free(pr);
    print_sheets_free(pr);
    drop_own(&pr->date);
    free(pr);
}

/**
 * Return the printing of a page, or NULL.
 * @param p (Page*)
 * @return (struct Print*)
 */
static struct Print* print_of(Page* p) {
    struct Print* pr = p && !p->dead ? p->b->print : NULL;
    return pr && pr->v == p->v && live(pr->v) ? pr : NULL;
}

/**
 * Fire an event at the windows of a document and those in it.
 * @param p (Page*)
 * @param type (Str)
 * @return (void)
 */
static void tell(Page* p, Str type) {
    ViewList vs = {0};
    engine_enter(p->b);
    views_of(p, &vs);
    for (size_t i = 0; i < vs.n; i++)
        if (live(vs.p[i]) && vs.p[i]->web)
            web_dispatch_simple(vs.p[i]->web, NULL, type, (EventInit){0});
    vec_free(&vs);
    engine_leave(p->b);
}

/**
 * Give a document and those in it the environment that holds now, and lay them out.
 * @param v (View*)
 * @return (void)
 */
static void refit(View* v) {
    ViewList vs = {0};
    engine_enter(v->b);
    views_of(v->p, &vs);
    for (size_t i = 0; i < vs.n; i++)
        if (live(vs.p[i]))
            view_env(vs.p[i]);
    for (size_t i = 0; i < vs.n; i++)
        if (live(vs.p[i]))
            view_update(vs.p[i]);
    vec_free(&vs);
    engine_leave(v->b);
}

/**
 * Layout's question: how much of the document a page holds.
 * @param ud (void*) the struct Print
 * @param i (int)
 * @param name (Atom)
 * @param blank (bool)
 * @param w (f32*)
 * @return (f32) the height
 */
static f32 page_size(void* ud, int i, Atom name, bool blank, f32* w) {
    struct Print* pr = ud;
    const Rect r     = print_sheet(pr, i, name, blank)->area;
    *w               = r.w / pr->scale;
    return r.h / pr->scale;
}

/**
 * Tell whether the lines of a document run down, so that its pages follow each other sideways.
 * @param v (const View*)
 * @return (bool)
 */
static bool vertical(const View* v) {
    const Element* e = doc_element(v->doc);
    const Box* b     = e ? box_of((Node*)&e->n) : NULL;
    return b && b->cs->writing_mode;
}

/**
 * Lay the document out at a scale.
 * @param pr (struct Print*)
 * @param scale (f32)
 * @return (f32) how much wider than the page the content is, in its own pixels
 */
static f32 lay(struct Print* pr, f32 scale) {
    View* v              = pr->v;
    const Element* e     = doc_element(v->doc);
    const bool rtl       = e && e->style && ((ComputedStyle*)e->style)->direction;
    const LayoutPages of = {.ud = pr, .size = page_size, .rtl = rtl};
    pr->scale            = scale;
    for (int i = 0; i < 2 && live(v); i++) {
        const Rect r = print_sheet(pr, 0, pr->first, false)->area;
        pr->w        = r.w / scale;
        pr->h        = r.h / scale;
        layout_set_pages(v->l, &of);
        refit(v);
        const Atom name = live(v) ? layout_page(v->l, 0).name : pr->first;
        if (name == pr->first)
            break;
        pr->first = name;
    }
    Box* r = live(v) ? layout_root(v->l) : NULL;
    f32 mx = 0, my = 0;
    if (r)
        box_overflow_range(r, &mx, &my);
    return vertical(v) ? my : mx;
}

/**
 * Lay the document out for paper; what is too wide is made smaller when that is wanted.
 * @param pr (struct Print*)
 * @return (void)
 */
static void lay_out(struct Print* pr) {
    writing_free(pr);
    if (pr->file) {
        print_file_lay(pr);
        return;
    }
    const f32 k    = CLAMP(pr->set.scale > 0 ? pr->set.scale : 1, 0.1f, 5);
    View* v        = pr->v;
    const bool was = v->doc_scrolled;
    print_sheets_free(pr);
    v->sx = v->sy = 0;
    refit(v);
    const f32 more = lay(pr, k);
    if (pr->set.fit && more > 1 && live(v)) {
        const f32 side = vertical(v) ? pr->h : pr->w;
        const f32 by   = MIN((side + more) / side, MAX_SHRINK);
        print_sheets_free(pr);
        lay(pr, k / by);
    }
    v->doc_scrolled = was;
    print_count(pr, live(v) ? layout_page_count(v->l) : 0);
    pr->laid = true;
}

/**
 * Take over the wishes of the user.
 * @param pr (struct Print*)
 * @param set (const PrintSetup*)
 * @return (void)
 */
static void take(struct Print* pr, const PrintSetup* set) {
    pr->set = *set;
    set_own(&pr->date, set->date);
    pr->set.w = CLAMP(set->w, 48, 20000);
    pr->set.h = CLAMP(set->h, 48, 20000);
}

/**
 * Draw the margins of the first sheets nowhere: what only they show starts to load.
 * @param pr (struct Print*)
 * @return (void)
 */
static void try_margins(struct Print* pr) {
    enum { SHEETS = 4, SIDE = 64 };

    Surface* s = surface_new(SIDE, SIDE);
    for (int i = 0; s && i < SHEETS && i < (int)pr->sheets.n; i++) {
        const PrintSheet* p = &pr->sheets.p[i];
        const f32 k         = SIDE / MAX(p->w, p->h);
        Canvas* c           = canvas_new(s);
        canvas_concat(c, (Mat){k, 0, 0, k, 0, 0});
        print_furniture(pr, i, c);
        canvas_free(c);
    }
    if (s)
        surface_free(s);
}

/**
 * Begin to print a page, which may be a frame: its scripts are told, and pictures that were not
 * wanted yet start to load.
 * @param p (Page*)
 * @param set (const PrintSetup*)
 * @return (bool) false: it is gone, or something else is being printed
 */
bool page_print_begin(Page* p, const PrintSetup* set) {
    if (p && !p->dead && p->far)
        return far_print_begin(p, set);
    if (!p || p->dead || !live(p->v) || p->b->print || p->v->updating)
        return false;
    Browser* b = p->b;
    View* v    = p->v;
    engine_enter(b);
    tell(p, S("beforeprint"));
    const bool ok = !p->dead && p->v == v && live(v) && !b->print;
    if (ok) {
        struct Print* pr = xcalloc(1, sizeof *pr);
        *pr      = (struct Print){.v = v, .sx = v->sx, .sy = v->sy, .file = pdf_view_sheets(v) > 0};
        b->print = pr;
        take(pr, set);
        pr->w = pr->set.w;
        pr->h = pr->set.h;
        lay_out(pr);
        if (!pr->file) {
            try_margins(pr);
            images_flush(v);
        }
    }
    engine_leave(b);
    return ok && print_of(p);
}

/**
 * Tell whether something the printed page needs is still on its way.
 * @param p (Page*)
 * @return (bool)
 */
bool page_print_loading(Page* p) {
    if (p && !p->dead && p->far)
        return far_print_loading(p);
    const struct Print* pr = print_of(p);
    return pr && (pr->v->reqs || pr->v->ndecode || pr->v->img_q.n);
}

/**
 * Return how many sheets there are.
 * @param pr (const struct Print*) laid out
 * @return (int)
 */
static int sheet_count(const struct Print* pr) {
    return pr->file ? (int)pr->sheets.n : MIN(layout_page_count(pr->v->l), (int)pr->sheets.n);
}

/**
 * Lay the page out for paper and hold it still.
 * @param p (Page*)
 * @param set (const PrintSetup*)
 * @return (int) the number of sheets, 0 on failure
 */
int page_print_layout(Page* p, const PrintSetup* set) {
    if (p && !p->dead && p->far)
        return far_print_layout(p, set);
    struct Print* pr = print_of(p);
    if (!pr)
        return 0;
    pr->held = true;
    take(pr, set);
    lay_out(pr);
    pr = print_of(p);
    return pr ? sheet_count(pr) : 0;
}

/**
 * End the printing of a page: it looks as before, runs again, and is told.
 * @param p (Page*)
 * @return (void)
 */
void page_print_end(Page* p) {
    if (p && !p->dead && p->far) {
        far_print_end(p);
        return;
    }
    struct Print* pr = print_of(p);
    if (!pr)
        return;
    View* v     = pr->v;
    const f32 x = pr->sx, y = pr->sy;
    const bool scrolled = v->doc_scrolled;
    engine_enter(p->b);
    print_drop(p->b);
    layout_set_pages(v->l, NULL);
    v->sx = x;
    v->sy = y;
    refit(v);
    v->doc_scrolled = scrolled;
    v->print_end    = now_ms();
    page_mark_dirty(p);
    tell(p, S("afterprint"));
    engine_leave(p->b);
}

/**
 * Paint hook: nothing scrolls on paper.
 * @param ud (void*)
 * @param b (Box*)
 * @param axis (int)
 * @param hot (bool*)
 * @return (f32)
 */
f32 print_no_scrollbar(void* ud, Box* b, int axis, bool* hot) {
    UNUSED(ud);
    UNUSED(b);
    UNUSED(axis);
    *hot = false;
    return 0;
}

/**
 * Return a sheet that is there, or NULL.
 * @param pr (const struct Print*)
 * @param i (int)
 * @return (const PrintSheet*)
 */
static const PrintSheet* sheet_at(const struct Print* pr, int i) {
    return pr && pr->laid && i >= 0 && i < sheet_count(pr) ? &pr->sheets.p[i] : NULL;
}

/**
 * Return the transform from a sheet as it was filled to the sheet as it is turned.
 * @param s (const PrintSheet*)
 * @return (Mat)
 */
static Mat turn_of(const PrintSheet* s) {
    return s->st.turn == 90    ? (Mat){0, 1, -1, 0, s->h, 0}
           : s->st.turn == 270 ? (Mat){0, -1, 1, 0, 0, s->w}
                               : MAT_ID;
}

/**
 * Paint a piece of the document.
 * @param pr (struct Print*)
 * @param c (Canvas*)
 * @param s (const PrintSheet*)
 * @param piece (Rect) of the document
 * @param at (Point) where it goes from the corner of the page area, in the document's pixels
 * @return (void)
 */
static void paint_piece(struct Print* pr, Canvas* c, const PrintSheet* s, Rect piece, Point at) {
    PaintHooks h;
    render_hooks(pr->v, NULL, &h);
    h.selection       = NULL;
    h.scrollbar       = print_no_scrollbar;
    const f32 k       = pr->scale;
    const PaintOpts o = {.hooks    = &h,
                         .scale    = k,
                         .clip     = piece,
                         .scroll_x = piece.x,
                         .scroll_y = piece.y,
                         .paged    = true,
                         .spare    = !pr->set.backgrounds};
    canvas_save(c);
    canvas_concat(c, (Mat){1, 0, 0, 1, s->area.x + at.x * k, s->area.y + at.y * k});
    canvas_clip_rect(c, (Rect){0, 0, piece.w * k, piece.h * k});
    paint_page(pr->v->l, c, &o);
    canvas_restore(c);
}

/**
 * Paint a sheet.
 * @param pr (struct Print*)
 * @param i (int)
 * @param s (const PrintSheet*)
 * @param c (Canvas*) in CSS pixels of the paper
 * @return (void)
 */
static void paint_sheet(struct Print* pr, int i, const PrintSheet* s, Canvas* c) {
    const Rect g = layout_page_rect(pr->v->l, i);
    PageCopy copy[8];
    canvas_save(c);
    canvas_concat(c, turn_of(s));
    print_furniture(pr, i, c);
    if (!s->blank) {
        const Rect page = {g.x, g.y, MIN(g.w, s->area.w / pr->scale),
                           MIN(g.h, s->area.h / pr->scale)};
        paint_piece(pr, c, s, page, (Point){0, 0});
        const int n = layout_page_copies(pr->v->l, i, copy, ARRAY_LEN(copy));
        for (int k = 0; k < n; k++)
            paint_piece(pr, c, s, copy[k].from,
                        (Point){copy[k].from.x - g.x, copy[k].from.y + copy[k].down - g.y});
    }
    canvas_restore(c);
}

/**
 * Store the size of a sheet as it comes out, in CSS pixels.
 * @param p (Page*)
 * @param i (int)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool) false: there is no such sheet
 */
bool page_print_sheet(Page* p, int i, f32* w, f32* h) {
    if (p && !p->dead && p->far)
        return far_print_sheet(p, i, w, h);
    const PrintSheet* s = sheet_at(print_of(p), i);
    if (!s)
        return false;
    *w = s->st.turn ? s->h : s->w;
    *h = s->st.turn ? s->w : s->h;
    return true;
}

/**
 * Paint a sheet on a surface that is as wide as the sheet is to look.
 * @param p (Page*)
 * @param i (int)
 * @param target (Surface*)
 * @return (void)
 */
void page_print_paint(Page* p, int i, Surface* target) {
    if (p && !p->dead && p->far) {
        far_print_paint(p, i, target);
        return;
    }
    struct Print* pr    = print_of(p);
    const PrintSheet* s = sheet_at(pr, i);
    f32 w, h;
    if (!s || !target || !page_print_sheet(p, i, &w, &h))
        return;
    Canvas* c = canvas_new(target);
    canvas_clear(c, (Color){1, 1, 1, 1});
    canvas_concat(c, (Mat){(f32)target->w / w, 0, 0, (f32)target->w / w, 0, 0});
    engine_enter(p->b);
    if (pr->file)
        print_file_paint(pr, i, c, (f32)target->w / w);
    else {
        highlights_collect(pr->v);
        paint_sheet(pr, i, s, c);
    }
    engine_leave(p->b);
    canvas_free(c);
}

/**
 * Return the page of the strip a place is on.
 * @param l (const Layout*)
 * @param n (int) pages
 * @param y (f32)
 * @return (int)
 */
static int page_at(const Layout* l, int n, f32 y) {
    int a = 0, b = n;
    while (b - a > 1) {
        const int m = (a + b) / 2;
        if (layout_page(l, m).top <= y + 0.01f)
            a = m;
        else
            b = m;
    }
    return a;
}

/**
 * Move a rectangle of the document to its place on a sheet.
 * @param pr (const struct Print*)
 * @param i (int)
 * @param r (Rect)
 * @return (Rect)
 */
static Rect on_sheet(const struct Print* pr, int i, Rect r) {
    const PrintSheet* s = &pr->sheets.p[i];
    const f32 k         = pr->scale;
    const Rect g        = layout_page_rect(pr->v->l, i);
    return mat_rect(turn_of(s), (Rect){s->area.x + (r.x - g.x) * k, s->area.y + (r.y - g.y) * k,
                                       r.w * k, r.h * k});
}

/**
 * Note a rectangle of the link at hand, on every sheet that shows a part of it.
 * @param ud (void*) a Filing
 * @param r (Rect)
 * @return (void)
 */
static void add_link(void* ud, Rect r) {
    Filing* f       = ud;
    const Layout* l = f->pr->v->l;
    if (rect_empty(r))
        return;
    const f32 end = layout_block_end(l, r);
    for (int i = page_at(l, f->n, layout_block_start(l, r)); i < f->n; i++) {
        const LayoutPage g = layout_page(l, i);
        if (g.top >= end)
            break;
        const Rect in = rect_intersect(r, layout_page_rect(l, i));
        if (g.blank || rect_empty(in) || f->number[i] < 0)
            continue;
        Link k  = f->one;
        k.sheet = i;
        k.r     = on_sheet(f->pr, i, in);
        vec_push(&f->links, k);
    }
}

/**
 * Find where a link leads: a sheet of this file, or an address other programs can open.
 * @param f (Filing*)
 * @param a (Element*)
 * @return (bool)
 */
static bool link_place(Filing* f, Element* a) {
    static const char* const open[] = {"http://", "https://", "mailto:", "tel:", "ftp://"};
    View* v                         = f->pr->v;
    const Str url = link_url(v, a, &f->mem), here = v->url.href;
    const ptrdiff_t cut = str_find_ch(url, '#'), mine = str_find_ch(here, '#');
    f->one = (Link){.to = -1, .url = url};
    if (cut >= 0 &&
        str_eq(str_sub(url, 0, (size_t)cut), mine < 0 ? here : str_sub(here, 0, (size_t)mine))) {
        const Element* e = view_find_fragment(v, str_sub(url, (size_t)cut + 1, url.n));
        Box* b           = e ? box_of((Node*)&e->n) : NULL;
        if (!b)
            return false;
        const Rect r = box_page_rect(b, true);
        const int i  = page_at(v->l, f->n, layout_block_start(v->l, r));
        f->one.to    = f->number[i];
        f->one.y     = MAX(on_sheet(f->pr, i, r).y, 0);
        return f->one.to >= 0;
    }
    for (size_t i = 0; i < ARRAY_LEN(open); i++)
        if (str_starts(url, str_c(open[i])))
            return true;
    return false;
}

/**
 * Order links by their sheet, else as they come in the document.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_sheet(const void* a, const void* b) {
    const Link *x = a, *y = b;
    return x->sheet != y->sheet ? (x->sheet < y->sheet ? -1 : 1) : (x > y) - (x < y);
}

/**
 * Collect the links of the document.
 * @param f (Filing*)
 * @return (void)
 */
static void find_links(Filing* f) {
    View* v = f->pr->v;
    for (Node* n = &v->doc->n; n; n = node_next(n, &v->doc->n)) {
        if (!el_is(n, T_a) || !box_of(n) || !link_place(f, (Element*)n))
            continue;
        node_client_rects(v->l, n, add_link, f);
    }
    if (f->links.n > 1)
        qsort(f->links.p, f->links.n, sizeof *f->links.p, by_sheet);
}

/**
 * Append the text of a node with every run of white space made one space.
 * @param n (const Node*)
 * @param out (Buf*)
 * @return (void)
 */
static void plain_text(const Node* n, Buf* out) {
    Buf raw = {0};
    node_text_content(n, &raw);
    for (size_t i = 0; i < raw.n; i++)
        if (!ch_ws((u8)raw.p[i]))
            buf_putc(out, raw.p[i]);
        else if (out->n && out->p[out->n - 1] != ' ')
            buf_putc(out, ' ');
    buf_free(&raw);
}

/**
 * Add the headings of the document to the outline of the file.
 * @param f (Filing*)
 * @param d (PdfDoc*)
 * @return (void)
 */
static void add_outline(Filing* f, PdfDoc* d) {
    enum { LONGEST = 300 };

    static const Atom tag[6] = {T_h1, T_h2, T_h3, T_h4, T_h5, T_h6};
    View* v                  = f->pr->v;
    for (Node* n = &v->doc->n; n; n = node_next(n, &v->doc->n)) {
        int level = 0;
        while (level < 6 && !el_is(n, tag[level]))
            level++;
        Box* b = level < 6 ? box_of(n) : NULL;
        if (!b || b->cs->visibility)
            continue;
        const Rect r = box_page_rect(b, true);
        const int i  = page_at(v->l, f->n, layout_block_start(v->l, r));
        Buf text     = {0};
        plain_text(n, &text);
        if (text.n && text.n < LONGEST * 4 && f->number[i] >= 0 && !rect_empty(r))
            pdf_outline(d, level + 1, buf_str(&text), f->number[i],
                        MAX(on_sheet(f->pr, i, r).y, 0));
        buf_free(&text);
    }
}

/**
 * Set up the file that the wanted sheets go into.
 * @param p (Page*)
 * @param pr (struct Print*) laid out
 * @param wanted (const bool*) for each sheet, NULL: all
 * @return (bool) false: none is wanted
 */
static bool writing_begin(Page* p, struct Print* pr, const bool* wanted) {
    Writing* w  = xcalloc(1, sizeof *w);
    w->f        = (Filing){.pr = pr, .n = sheet_count(pr)};
    w->f.number = xcalloc((size_t)w->f.n + 1, sizeof *w->f.number);
    pr->writing = w;
    for (int i = 0; i < w->f.n; i++)
        w->f.number[i] = !wanted || wanted[i] ? w->left++ : -1;
    if (!w->left) {
        writing_free(pr);
        return false;
    }
    const Element* html = pr->file ? NULL : doc_element(pr->v->doc);
    const PdfInfo info  = {.title   = page_title(pr->file ? pr->v->p : p),
                           .lang    = html ? el_get(html, A_lang) : S(""),
                           .created = wall_ms(),
                           .jpeg    = pr->file ? NULL : image_jpeg,
                           .lossy   = pr->file ? NULL : image_lossy,
                           .ud      = pr->v};
    if (!pr->file) {
        highlights_collect(pr->v);
        find_links(&w->f);
    }
    w->d = pdf_new(&info);
    return true;
}

/**
 * Write the next wanted sheet, with its links.
 * @param p (Page*)
 * @param w (Writing*) with sheets left
 * @return (void)
 */
static void write_sheet(Page* p, Writing* w) {
    Filing* f        = &w->f;
    struct Print* pr = f->pr;
    f32 width, height = 0;
    while (w->next < f->n && f->number[w->next] < 0)
        w->next++;
    const int i = w->next++;
    w->left--;
    if (i >= f->n || !page_print_sheet(p, i, &width, &height))
        return;
    Canvas* c = pdf_page(w->d, width, height);
    if (pr->file) {
        print_file_paint(pr, i, c, PAPER_DOTS);
        return;
    }
    paint_sheet(pr, i, &pr->sheets.p[i], c);
    for (; w->link < f->links.n && f->links.p[w->link].sheet <= i; w->link++) {
        const Link* k = &f->links.p[w->link];
        if (k->to >= 0)
            pdf_link_to(w->d, k->r, k->to, k->y);
        else
            pdf_link(w->d, k->r, k->url);
    }
}

/**
 * Go on writing the sheets as a PDF file for a while; the first call starts it.
 * @param p (Page*)
 * @param wanted (const bool*) for each sheet, NULL: all; read by the first call only
 * @param budget (f64) ms; one sheet is written however small it is
 * @param out (Buf*) gets the file with the last step
 * @return (int) the sheets still to be written, 0: the file is done, -1: it failed
 */
int page_print_pdf_step(Page* p, const bool* wanted, f64 budget, Buf* out) {
    if (p && !p->dead && p->far)
        return far_print_pdf_step(p, wanted, budget, out);
    struct Print* pr = print_of(p);
    if (!pr || !pr->laid)
        return -1;
    const f64 until = now_ms() + budget;
    int left        = -1;
    engine_enter(p->b);
    if (pr->writing || writing_begin(p, pr, wanted)) {
        Writing* w = pr->writing;
        if (!pr->file)
            highlights_collect(pr->v);
        do
            write_sheet(p, w);
        while (w->left && now_ms() < until);
        left = w->left;
        if (!left) {
            if (!pr->file)
                add_outline(&w->f, w->d);
            pdf_finish(w->d, out);
            w->d = NULL;
            writing_free(pr);
        }
    }
    engine_leave(p->b);
    return left;
}

/**
 * Drop the file that is being written, if there is one.
 * @param p (Page*)
 * @return (void)
 */
void page_print_pdf_stop(Page* p) {
    if (p && !p->dead && p->far) {
        far_print_pdf_stop(p);
        return;
    }
    struct Print* pr = print_of(p);
    if (pr)
        writing_free(pr);
}

/**
 * Append the sheets as a PDF file, all at once.
 * @param p (Page*)
 * @param wanted (const bool*) for each sheet, NULL: all
 * @param out (Buf*)
 * @return (bool)
 */
bool page_print_pdf(Page* p, const bool* wanted, Buf* out) {
    int left;
    page_print_pdf_stop(p);
    do
        left = page_print_pdf_step(p, wanted, 1000, out);
    while (left > 0);
    return !left && out->n;
}

/**
 * Do what window.print() asks: at once, or when the document has loaded.
 * @param p (Page*)
 * @return (void)
 */
void page_print(Page* p) {
    View* v = p->v;
    Page* t = root_of(p);
    if (t->dead || !live(v) || v->in_unload || sandboxed(p, SB_MODALS) || p->b->print)
        return;
    if (v->stage != ST_LOADED) {
        v->print_due = true;
        return;
    }
    if (page_hidden(p) || (v->print_end > 0 && page_last_activation(p) <= v->print_end))
        return;
    if (t->h.print) {
        t->h.print(t->h.ud, p);
    } else {
        tell(p, S("beforeprint"));
        tell(p, S("afterprint"));
    }
    v->print_end     = now_ms();
    t->b->task_start = now_ms();
}
