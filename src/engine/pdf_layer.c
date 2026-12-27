#include "pdf_view.h"
#include "cssc.h"
#include "unicode.h"

enum { MAX_LINES = 4000, MAX_LINKS = 2000, MAX_INPUTS = 2000, MAX_MARKS = 2000 };

enum { MAX_COPY = 64 << 20, COPY_MS = 10000 };

/**
 * Appends characters a to b of a page as one line of text.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @param a (int)
 * @param b (int)
 * @param r (Rect)
 * @return (void)
 */
static void line(View* v, PdfSlot* s, int a, int b, Rect r) {
    const PdfText* t = s->text;
    u32 end          = b < t->n ? t->c[b].off : (u32)t->text.n;
    Str text         = str_trim(str_sub(buf_str(&t->text), t->c[a].off, end));
    if (!text.n || !(r.w > 0) || !(r.h > 0))
        return;
    f32 size    = CLAMP(r.h * 0.85f, 1, 400);
    Atom family = ATOM("sans-serif");
    FontStack* fs =
        fontstack_get(v->fs, &(FontDesc){&family, 1, .size = size, .weight = 400, .stretch = 100});
    f32 w      = text_width(fs, text, &(ShapeOpts){0});
    Element* e = pdf_add(v, s->layer, T_div, "line");
    node_append(&e->n, text_new(v->doc, text));
    style_inline_table(
        v->se, e,
        (const CDecl[]){D(left, PX(r.x)),
                        D(top, PX(r.y)),
                        D(font_size, PX(size)),
                        D(line_height, PX(r.h)),
                        D(transform, FN(scale, NUM(w > 0 ? r.w / w : 1), COMMA, NUM(1))),
                        {0}});
}

/**
 * Appends the text of a page, a line at a time; wide gaps, as between columns, end a line too.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
static void fill_text(View* v, PdfSlot* s) {
    const PdfText* t = s->text;
    int from = 0, lines = 0;
    Rect box = {0};
    for (int i = 0; i < t->n && lines < MAX_LINES; i++) {
        const PdfChar* c = &t->c[i];
        bool ends        = c->off < t->text.n && t->text.p[c->off] == '\n';
        bool gap         = !rect_empty(box) && !ends && c->r.h > 0.02f &&
                   (c->r.x > box.x + box.w + 1.5f * box.h || c->r.x + c->r.w < box.x);
        if (ends || gap) {
            line(v, s, from, i, box);
            lines++;
            from = ends ? i + 1 : i;
            box  = (Rect){0};
        }
        if (!ends && c->r.h > 0.02f)
            box = rect_empty(box) ? c->r : rect_union(box, c->r);
    }
    if (from < t->n)
        line(v, s, from, t->n, box);
}

/**
 * Appends the text of the whole file, of which only the pages near the window have nodes, when
 * all of the document is selected; false when it is not.
 * @param v (View*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param out (Buf*)
 * @return (bool)
 */
bool pdf_all_text(View* v, DomPoint a, DomPoint b, Buf* out) {
    const PdfView* o = v->pdf;
    if (o->status != PDF_OK)
        return false;
    const Node* body = &o->body->n;
    if (a.node != body || b.node != body || a.off || b.off < node_len(body))
        return false;
    const f64 until = now_ms() + COPY_MS;
    for (int i = 0; i < o->n && out->n < MAX_COPY && now_ms() < until; i++) {
        PdfText* t = pdf_text(o->doc, i);
        Str s      = str_trim(buf_str(&t->text));
        if (out->n && s.n)
            buf_puts(out, S("\n\n"));
        buf_puts(out, s);
        pdf_text_free(t);
    }
    return true;
}

/**
 * Writes the address of a destination: a fragment of this document or a web address.
 * @param to (const PdfDest*)
 * @param out (Buf*)
 * @return (void)
 */
void pdf_href(const PdfDest* to, Buf* out) {
    if (to->uri.n)
        buf_puts(out, to->uri);
    else if (to->page >= 0) {
        buf_printf(out, "#page=%d", to->page + 1);
        if (isfinite(to->x) && isfinite(to->y))
            buf_printf(out, "&x=%.1f", to->x);
        if (isfinite(to->y))
            buf_printf(out, "&y=%.1f", to->y);
    }
}

/**
 * Appends the links of a page.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
static void fill_links(View* v, PdfSlot* s) {
    PdfLink* l = xcalloc(MAX_LINKS, sizeof *l);
    int n      = pdf_links(v->pdf->doc, s->page, l, MAX_LINKS);
    for (int i = 0; i < n; i++) {
        Buf to = {0};
        pdf_href(&l[i].to, &to);
        if (to.n) {
            Element* a = pdf_add(v, s->layer, T_a, "link");
            el_set(a, A_href, buf_str(&to));
            if (l[i].to.uri.n)
                el_set(a, A_title, l[i].to.uri);
            pdf_place(v, a, l[i].r);
        }
        buf_free(&to);
    }
    free(l);
}

/**
 * Makes the control for a field.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @param f (const PdfField*)
 * @return (Element*)
 */
static Element* make_input(View* v, PdfSlot* s, const PdfField* f) {
    Element* e;
    if (f->kind == PDF_FIELD_CHOICE && !f->editable) {
        e          = pdf_add(v, s->layer, T_select, "field");
        bool there = false;
        for (int i = 0; i < f->noptions; i++)
            there |= str_eq(f->options[i], f->value);
        if (!there)
            pdf_add(v, e, T_option, NULL);
        for (int i = 0; i < f->noptions; i++)
            node_append(&pdf_add(v, e, T_option, NULL)->n, text_new(v->doc, f->options[i]));
        if (f->list)
            el_set(e, A_size, S("2"));
    } else if (f->kind == PDF_FIELD_TEXT && f->multiline)
        e = pdf_add(v, s->layer, T_textarea, "field");
    else {
        e = pdf_add(v, s->layer, T_input, "field");
        el_set(e, A_type,
               f->kind == PDF_FIELD_CHECK   ? S("checkbox")
               : f->kind == PDF_FIELD_RADIO ? S("radio")
               : f->password                ? S("password")
                                            : S("text"));
    }
    el_set(e, ATOM("autocomplete"), S("off"));
    char name[24];
    snprintf(name, sizeof name, "%u", f->id);
    el_set(e, A_name, str_c(name));
    if (f->max_len > 0) {
        snprintf(name, sizeof name, "%d", f->max_len);
        el_set(e, ATOM("maxlength"), str_c(name));
    }
    return e;
}

/**
 * Tells whether a button of a form is on.
 * @param k (PdfFieldKind)
 * @return (bool)
 */
static bool is_toggle(PdfFieldKind k) { return k == PDF_FIELD_CHECK || k == PDF_FIELD_RADIO; }

/**
 * Puts a value of the file into a control.
 * @param in (PdfInput*)
 * @param value (Str)
 * @return (void)
 */
static void set_input(PdfInput* in, Str value) {
    if (is_toggle(in->kind))
        control_set_checked(in->e, value.n && str_eq(value, in->on), true);
    else
        control_set_value(in->e, value);
    free((char*)in->was.p);
    in->was = (Str){str_dupz(value), value.n};
}

/**
 * Appends the fields of a page that can be filled in.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
static void fill_fields(View* v, PdfSlot* s) {
    PdfField* f = xcalloc(MAX_INPUTS, sizeof *f);
    int n       = pdf_fields(v->pdf->doc, s->page, f, MAX_INPUTS);
    for (int i = 0; i < n; i++) {
        if (f[i].read_only)
            continue;
        Element* e   = make_input(v, s, &f[i]);
        f32 size     = f[i].size > 0                     ? f[i].size
                       : f[i].multiline || f[i].r.h > 40 ? 12
                                                         : CLAMP(f[i].r.h * 0.68f, 4, 14);
        const f32 in = is_toggle(f[i].kind) || MIN(f[i].r.w, f[i].r.h) < 6 ? 0 : 1;
        const Rect r = {f[i].r.x + in, f[i].r.y + in, f[i].r.w - 2 * in, f[i].r.h - 2 * in};
        el_set(e, A_class,
               f[i].align == 1   ? S("field middle")
               : f[i].align == 2 ? S("field right")
                                 : S("field"));
        style_inline_table(v->se, e,
                           (const CDecl[]){D(left, PX(r.x)),
                                           D(top, PX(r.y)),
                                           D(width, PX(r.w)),
                                           D(height, PX(r.h)),
                                           D(font_size, PX(size)),
                                           {0}});
        vec_push(&s->inputs, (PdfInput){.e    = e,
                                        .kind = f[i].kind,
                                        .id   = f[i].id,
                                        .on   = {str_dupz(f[i].on), f[i].on.n}});
        set_input(&vec_last(&s->inputs), f[i].value);
    }
    free(f);
}

/**
 * Gives the value of a field to its other places on the pages with nodes.
 * @param o (PdfView*)
 * @param from (const PdfInput*)
 * @return (void)
 */
static void spread(PdfView* o, const PdfInput* from) {
    Str value = {str_dupz(from->was), from->was.n};
    for (size_t i = 0; i < o->slots.n; i++)
        for (size_t k = 0; k < o->slots.p[i]->inputs.n; k++) {
            PdfInput* in = &o->slots.p[i]->inputs.p[k];
            if (in->id == from->id && in != from && !str_eq(in->was, value))
                set_input(in, value);
        }
    free((char*)value.p);
}

/**
 * Puts what the fields hold into the file.
 * @param v (View*)
 * @return (void)
 */
void pdf_poll(View* v) {
    PdfView* o = v->pdf;
    for (size_t i = 0; i < o->slots.n; i++)
        for (size_t k = 0; k < o->slots.p[i]->inputs.n; k++) {
            PdfInput* in = &o->slots.p[i]->inputs.p[k];
            Str now;
            if (is_toggle(in->kind)) {
                bool on = control_checked(in->e), was = in->was.n && str_eq(in->was, in->on);
                if (on == was)
                    continue;
                if (!on && in->kind == PDF_FIELD_RADIO)
                    continue;
                now = on ? in->on : S("Off");
            } else
                now = control_value(in->e);
            if (str_eq(now, in->was))
                continue;
            char* p = str_dupz(now);
            free((char*)in->was.p);
            in->was = (Str){p, now.n};
            pdf_set_field(o->doc, in->id, in->was);
            spread(o, in);
        }
}

/**
 * Fills the layer of a page.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
void pdf_fill(View* v, PdfSlot* s) {
    s->filled = true;
    s->text   = pdf_text(v->pdf->doc, s->page);
    fill_text(v, s);
    fill_links(v, s);
    fill_fields(v, s);
    pdf_marks(v, s);
    v->force = true;
}

/**
 * Forgets a search.
 * @param o (PdfView*)
 * @return (void)
 */
void pdf_find_free(PdfView* o) {
    PdfFind* f = &o->find;
    for (int i = 0; f->pages && i < o->n; i++) {
        vec_free(&f->pages[i].v);
        free((char*)f->pages[i].text.p);
    }
    free(f->pages);
    buf_free(&f->text);
    *f = (PdfFind){0};
}

/**
 * Reads a character to compare: folded unless case counts, all white space the same.
 * @param p (const char**)
 * @param end (const char*)
 * @param match_case (bool)
 * @return (u32)
 */
static u32 next_cp(const char** p, const char* end, bool match_case) {
    u32 cp = utf8_next(p, end);
    if (cp == '\n' || cp == 0xa0 || cp == '\t')
        return ' ';
    return match_case ? cp : uc_simple_fold(cp);
}

/**
 * Tells where a match that begins at p ends, or returns NULL.
 * @param p (const char*)
 * @param end (const char*)
 * @param want (Str)
 * @param match_case (bool)
 * @return (const char*)
 */
static const char* match_at(const char* p, const char* end, Str want, bool match_case) {
    const char *w = want.p, *we = want.p + want.n;
    while (w < we) {
        if (p >= end || next_cp(&p, end, match_case) != next_cp(&w, we, match_case))
            return NULL;
    }
    return p;
}

/**
 * Returns the box around the characters of a match on one line, from *i on, which it moves.
 * @param t (const PdfText*)
 * @param h (const PdfHit*)
 * @param i (int*)
 * @return (Rect)
 */
static Rect hit_box(const PdfText* t, const PdfHit* h, int* i) {
    Rect r = {0};
    for (; *i < t->n && t->c[*i].off < h->to; (*i)++) {
        const PdfChar* c = &t->c[*i];
        if (c->off < h->from || c->r.h < 0.02f)
            continue;
        if (!rect_empty(r) &&
            (c->r.y > r.y + r.h * 0.7f || c->r.y + c->r.h * 0.7f < r.y || c->r.x < r.x))
            break;
        r = rect_empty(r) ? c->r : rect_union(r, c->r);
    }
    return r;
}

/**
 * Marks what the search found on a page.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
void pdf_marks(View* v, PdfSlot* s) {
    PdfFind* f = &v->pdf->find;
    if (s->marks)
        pdf_take(v, &s->marks->n);
    s->marks = NULL;
    if (!f->pages || !s->text || !f->pages[s->page].v.n)
        return;
    const PdfHits* h = &f->pages[s->page];
    s->marks         = pdf_add(v, NULL, T_div, NULL);
    node_insert(&s->layer->n, &s->marks->n, s->layer->n.first);
    int made = 0;
    for (size_t k = 0, i = 0; k < h->v.n && made < MAX_MARKS; k++) {
        int at = (int)i;
        for (;;) {
            Rect r = hit_box(s->text, &h->v.p[k], &at);
            if (rect_empty(r))
                break;
            bool now = f->page == s->page && f->i == (int)k;
            pdf_place(v, pdf_add(v, s->marks, T_div, now ? "mark now" : "mark"), r);
            made++;
        }
        i = (size_t)at;
    }
}

/**
 * Counts the matches of all pages before one.
 * @param o (const PdfView*)
 * @param page (int)
 * @return (int)
 */
static int count_before(const PdfView* o, int page) {
    int n = 0;
    for (int i = 0; i < page; i++)
        n += (int)o->find.pages[i].v.n;
    return n;
}

/**
 * Scrolls to the current match unless it is in the window.
 * @param v (View*)
 * @return (void)
 */
static void reveal(View* v) {
    PdfView* o = v->pdf;
    PdfFind* f = &o->find;
    PdfText* t = pdf_text(o->doc, f->page);
    int i      = 0;
    Rect r     = hit_box(t, &f->pages[f->page].v.p[f->i], &i);
    Mat m      = pdf_page_mat(o, f->page, o->zoom);
    Rect c     = mat_rect(m, r);
    PdfSlot at = {.page = f->page};
    Rect see   = pdf_window(v, &at);
    bool in    = !rect_empty(see) && c.y >= see.y && c.y + c.h <= see.y + see.h && c.x >= see.x &&
              c.x + c.w <= see.x + see.w;
    pdf_text_free(t);
    if (!in)
        view_scroll(v, MAX(c.x + c.w - o->w * 0.7f, 0),
                    MAX((f32)o->top[f->page] + c.y - o->h * 0.35f, 0));
}

/**
 * Shows the current match, and the marks of the pages around it anew.
 * @param v (View*)
 * @return (void)
 */
static void land(View* v) {
    reveal(v);
    for (size_t i = 0; i < v->pdf->slots.n; i++)
        pdf_marks(v, v->pdf->slots.p[i]);
    v->force = true;
}

/**
 * Searches one page and marks what it finds there.
 * @param v (View*)
 * @param page (int)
 * @return (void)
 */
static void search_page(View* v, int page) {
    PdfView* o = v->pdf;
    PdfFind* f = &o->find;
    PdfHits* h = &f->pages[page];
    if (h->seen)
        return;
    h->seen = true;
    f->left--;
    if (!h->text.p) {
        PdfText* t = pdf_text(o->doc, page);
        h->text    = (Str){str_dupz(buf_str(&t->text)), t->text.n};
        pdf_text_free(t);
    }
    Str want      = buf_str(&f->text);
    const char *p = h->text.p, *end = p + h->text.n, *w = want.p;
    u32 first = next_cp(&w, want.p + want.n, f->match_case);
    while (p < end) {
        const char *at = p, *to;
        if (next_cp(&p, end, f->match_case) == first &&
            (to = match_at(at, end, want, f->match_case))) {
            vec_push(&h->v, (PdfHit){(u32)(at - h->text.p), (u32)(to - h->text.p)});
            p = to;
        }
    }
    for (size_t i = 0; i < o->slots.n && h->v.n; i++)
        if (o->slots.p[i]->page == page) {
            pdf_marks(v, o->slots.p[i]);
            v->force = true;
        }
}

/**
 * Goes on to the page with the next match, which becomes the current one; false: time was up.
 * @param v (View*)
 * @param until (f64)
 * @return (bool)
 */
static bool seek(View* v, f64 until) {
    PdfView* o = v->pdf;
    PdfFind* f = &o->find;
    int step   = f->seek;
    for (int k = 0; k < o->n && f->seek; k++) {
        int i = ((f->from + k * step) % o->n + o->n) % o->n;
        if (!f->pages[i].seen && now_ms() > until)
            return false;
        search_page(v, i);
        if (f->pages[i].v.n) {
            f->seek = 0;
            f->page = i;
            f->i    = step > 0 ? 0 : (int)f->pages[i].v.n - 1;
            land(v);
        }
    }
    f->seek = 0;
    return true;
}

/**
 * Searches more pages; false when all are searched.
 * @param v (View*)
 * @param until (f64)
 * @return (bool)
 */
bool pdf_find_step(View* v, f64 until) {
    PdfView* o = v->pdf;
    if (o->find.seek && !seek(v, until))
        return true;
    if (!o->find.left)
        return false;
    for (int i = 0; i < o->n && o->find.left && now_ms() < until; i++)
        search_page(v, (o->current + i) % o->n);
    return o->find.left > 0;
}

/**
 * Tells how many matches are known; busy: there may be more.
 * @param v (const View*)
 * @param index (int*)
 * @param busy (bool*)
 * @return (int)
 */
int pdf_view_find_count(const View* v, int* index, bool* busy) {
    const PdfView* o = v->pdf;
    const PdfFind* f = &o->find;
    *index           = f->pages && f->i >= 0 ? count_before(o, f->page) + f->i + 1 : 0;
    *busy            = f->pages && f->left > 0;
    return f->pages ? count_before(o, o->n) : 0;
}

/**
 * Searches the file, goes to the next match and returns how many are known. What takes longer
 * goes on in pdf_find_step.
 * @param v (View*)
 * @param text (Str)
 * @param forward (bool)
 * @param match_case (bool)
 * @param index (int*)
 * @return (int)
 */
int pdf_view_find(View* v, Str text, bool forward, bool match_case, int* index) {
    PdfView* o = v->pdf;
    PdfFind* f = &o->find;
    if (!o->n || o->status != PDF_OK)
        return 0;
    bool same = f->pages && f->match_case == match_case && str_eq(buf_str(&f->text), text);
    if (!f->pages)
        f->pages = xcalloc((size_t)o->n, sizeof *f->pages);
    int from = o->current;
    if (!same) {
        if (f->text.n && f->i >= 0)
            from = f->page;
        f->text.n = 0;
        buf_puts(&f->text, text);
        f->match_case = match_case;
        f->left       = o->n;
        f->i          = -1;
        for (int i = 0; i < o->n; i++) {
            f->pages[i].v.n  = 0;
            f->pages[i].seen = false;
        }
    }
    bool more = same && f->i >= 0;
    int step = forward ? 1 : -1, i = f->i + step;
    f->seek = 0;
    if (more && i >= 0 && i < (int)f->pages[f->page].v.n) {
        f->i = i;
        land(v);
    } else {
        f->seek = step;
        f->from = more ? f->page + step : from;
    }
    pdf_find_step(v, now_ms() + 60);
    for (size_t k = 0; k < o->slots.n; k++)
        pdf_marks(v, o->slots.p[k]);
    v->force = true;
    pdf_wake(v);
    bool busy;
    int at, n = pdf_view_find_count(v, &at, &busy);
    if (index)
        *index = at;
    return n;
}

/**
 * Ends the search and takes its marks away.
 * @param v (View*)
 * @return (void)
 */
void pdf_view_find_clear(View* v) {
    PdfView* o = v->pdf;
    if (!o || !o->find.pages)
        return;
    pdf_find_free(o);
    for (size_t i = 0; i < o->slots.n; i++)
        pdf_marks(v, o->slots.p[i]);
    v->force = true;
}
