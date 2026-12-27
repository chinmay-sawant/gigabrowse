#include "far.h"
#include "flat.h"

#define SPELL_PAUSE 350
#define SPELL_WAIT 5000
#define TEXT_MAX (256u << 10)
#define ASK_MAX (16u << 10)
#define LINES_KEPT 4000
#define MARKS_MAX 2000

typedef struct Mark {
    DomPoint a, b;
} Mark;

typedef struct Verdict {
    u32 n;
    SpellSpan bad[];
} Verdict;

typedef struct AskedLine {
    u64 sum;
    u32 at, n;
} AskedLine;

struct Speller {
    View* v;
    Element* in;
    VEC(Mark) marks;
    Map known;
    VEC(AskedLine) asked;
    Buf ask, text;
    u32 ticket;
    f64 due, asked_t;
    DomPoint typed;
};

/**
 * Tell whether the text of an element is checked: a script or the user's page may say no, and
 * single lines hold names and codes, so those are checked only when asked for.
 * @param e (Element*)
 * @param dflt (bool)
 * @return (bool)
 */
static bool wanted(Element* e, bool dflt) {
    const Atom name = ATOM("spellcheck");
    for (Node* n = &e->n; n && is_el(n); n = n->parent) {
        Str v = el_get((Element*)n, name);
        if (v.p && str_ieq(v, S("false")))
            return false;
        if (v.p && (!v.n || str_ieq(v, S("true"))))
            return true;
    }
    return dflt;
}

/**
 * Return the control or editing host whose text is checked now, or NULL.
 * @param v (View*)
 * @return (Element*)
 */
static Element* checked(View* v) {
    Element *f = NULL, *h = NULL;
    if (!typing_in(v, &f, &h) || (f && !control_mutable(f)))
        return NULL;
    if (h)
        return wanted(h, true) ? h : NULL;
    const ControlType t = f ? control_type(f) : CTL_NONE;
    const bool line     = t == CTL_TEXT || t == CTL_SEARCH;
    return (t == CTL_TEXTAREA || line) && wanted(f, !line) ? f : NULL;
}

/**
 * Move the marks of a node after a change of its text; a word that was touched loses its mark.
 * @param s (Speller*)
 * @param n (const Node*)
 * @param off (u32) in UTF-16 units, as the others
 * @param removed (u32)
 * @param added (u32)
 * @return (void)
 */
static void shift(Speller* s, const Node* n, u32 off, u32 removed, u32 added) {
    size_t kept = 0;
    for (size_t i = 0; i < s->marks.n; i++) {
        Mark m = s->marks.p[i];
        if (m.a.node == n && m.b.node == n && m.b.off >= off) {
            if (m.a.off <= off + removed)
                continue;
            m.a.off = m.a.off - removed + added;
            m.b.off = m.b.off - removed + added;
        } else if ((m.a.node == n) != (m.b.node == n))
            continue;
        s->marks.p[kept++] = m;
    }
    s->marks.n = kept;
}

/**
 * DOM observer: move the marks in a text node that changes.
 * @param ud (void*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void on_text(void* ud, Text* t, u32 off, u32 removed, u32 added, Str old) {
    shift(ud, &t->n, off, removed, added);
}

/**
 * DOM observer: drop the marks in a node that is taken away.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_gone(void* ud, Node* n) {
    Speller* s  = ud;
    size_t kept = 0;
    for (size_t i = 0; i < s->marks.n; i++)
        if (s->marks.p[i].a.node != n && s->marks.p[i].b.node != n)
            s->marks.p[kept++] = s->marks.p[i];
    s->marks.n = kept;
    if (s->typed.node == n)
        s->typed = (DomPoint){0};
    if (s->in && &s->in->n == n)
        s->in = NULL;
}

/**
 * Forget what is known about lines.
 * @param s (Speller*)
 * @return (void)
 */
static void known_free(Speller* s) {
    for (size_t i = 0; i < s->known.cap; i++)
        if (s->known.ents[i].used)
            free(s->known.ents[i].val);
    map_free(&s->known);
    s->known = (Map){0};
}

/**
 * Free the spelling state of a document.
 * @param v (View*)
 * @return (void)
 */
void spell_free(View* v) {
    Speller* s = ui_of(v)->spell;
    if (!s)
        return;
    doc_unobserve(v->doc, s);
    known_free(s);
    vec_free(&s->marks);
    vec_free(&s->asked);
    buf_free(&s->ask);
    buf_free(&s->text);
    free(s);
    ui_of(v)->spell = NULL;
}

/**
 * Return the spelling state of a document, created on first use.
 * @param v (View*)
 * @return (Speller*)
 */
static Speller* speller_of(View* v) {
    Ui* u = ui_of(v);
    if (!u->spell) {
        u->spell    = xcalloc(1, sizeof *u->spell);
        u->spell->v = v;
        doc_observe(v->doc, (DomObserver){.ud           = u->spell,
                                          .text_changed = on_text,
                                          .node_freed   = on_gone,
                                          .moved_out    = on_gone});
    }
    return u->spell;
}

/**
 * Return where the caret is: in a control the node is the control.
 * @param v (View*)
 * @param e (Element*) the control or the editing host
 * @return (DomPoint)
 */
static DomPoint caret_in(View* v, Element* e) {
    u32 a, b;
    int d;
    if (!control_is_text(control_type(e)))
        return v->caret;
    control_range(e, &a, &b, &d);
    return (DomPoint){&e->n, d == 2 ? a : b};
}

/**
 * Follow a change of the text of a control: move its marks along.
 * @param s (Speller*)
 * @param e (Element*)
 * @return (void)
 */
static void follow_control(Speller* s, Element* e) {
    Str was = buf_str(&s->text), now = control_shown(e);
    size_t a = 0, b = 0, most = MIN(was.n, now.n);
    if (now.n > TEXT_MAX) {
        s->marks.n = s->text.n = 0;
        return;
    }
    while (a < most && was.p[a] == now.p[a])
        a++;
    while (a && a < now.n && ((u8)now.p[a] & 0xC0) == 0x80)
        a--;
    while (b < most - a && was.p[was.n - 1 - b] == now.p[now.n - 1 - b])
        b++;
    while (b && ((u8)now.p[now.n - b] & 0xC0) == 0x80)
        b--;
    if (s->marks.n)
        shift(s, &e->n, (u32)utf8_to_utf16_len(str_sub(was, 0, a)),
              (u32)utf8_to_utf16_len(str_sub(was, a, was.n - b)),
              (u32)utf8_to_utf16_len(str_sub(now, a, now.n - b)));
    s->text.n = 0;
    buf_puts(&s->text, now);
}

/**
 * Note that the text of an element has changed, by the user or by a script.
 * @param v (View*)
 * @param e (Element*)
 * @param by_user (bool)
 * @return (void)
 */
void spell_edited(View* v, Element* e, bool by_user) {
    if (!in_view(v, e) || !root_of(v->p)->h.spell || checked(v) != e)
        return;
    Speller* s = speller_of(v);
    if (s->in == e && control_is_text(control_type(e)))
        follow_control(s, e);
    s->due   = now_ms() + SPELL_PAUSE;
    s->typed = by_user ? caret_in(v, e) : (DomPoint){0};
}

/**
 * Tell whether a run without spaces is written by rules of its own: addresses, names of files,
 * codes, hashtags.
 * @param run (Str)
 * @return (bool)
 */
static bool is_code(Str run) {
    for (size_t i = 0; i < run.n; i++) {
        const u8 c = (u8)run.p[i];
        if (ch_digit(c) || strchr("@/\\_#<>{}=", c) ||
            (c == '.' && i + 1 < run.n && ch_alpha((u8)run.p[i + 1])))
            return true;
    }
    return false;
}

/**
 * Return the run without white space around a word of a line.
 * @param line (Str)
 * @param w (SpellSpan)
 * @return (Str)
 */
static Str run_around(Str line, SpellSpan w) {
    size_t a = w.a, b = w.b;
    while (a && !ch_ws((u8)line.p[a - 1]))
        a--;
    while (b < line.n && !ch_ws((u8)line.p[b]))
        b++;
    return str_sub(line, a, b);
}

/**
 * Keep the answer for one line.
 * @param s (Speller*)
 * @param l (AskedLine)
 * @param bad (const SpellSpan*) in the text that was asked about, in order
 * @param n (size_t)
 * @return (void)
 */
static void learn_line(Speller* s, AskedLine l, const SpellSpan* bad, size_t n) {
    Str line    = str_sub(buf_str(&s->ask), l.at, l.at + l.n);
    size_t many = 0;
    for (size_t i = 0; i < n; i++)
        many += bad[i].a >= l.at && bad[i].b <= l.at + l.n;
    Verdict* w = xcalloc(1, sizeof *w + many * sizeof *w->bad);
    for (size_t i = 0; i < n; i++) {
        SpellSpan x = {bad[i].a - l.at, bad[i].b - l.at};
        if (bad[i].a >= l.at && bad[i].b <= l.at + l.n && x.a < x.b &&
            !is_code(run_around(line, x)))
            w->bad[w->n++] = x;
    }
    Str key = {(const char*)&l.sum, sizeof l.sum};
    free(map_get(&s->known, key));
    map_set(&s->known, key, w);
}

/**
 * Take the answer of the host about the words of a text; false when no document of the tab waits
 * for it.
 * @param p (Page*)
 * @param ticket (u32) as given to PageHost.spell
 * @param bad (const SpellSpan*) bytes of the text, in order
 * @param n (size_t)
 * @return (bool)
 */
bool page_spelled(Page* p, u32 ticket, const SpellSpan* bad, size_t n) {
    if (!p || p->dead || is_inner(p))
        return false;
    if (p->far)
        return far_spelled(p, ticket, bad, n);
    ViewList vs = {0};
    bool found  = false;
    views_of(p, &vs);
    for (size_t i = 0; i < vs.n && !found; i++) {
        Speller* s = live(vs.p[i]) ? ui_of(vs.p[i])->spell : NULL;
        if (!s || !ticket || s->ticket != ticket)
            continue;
        if (s->known.n > LINES_KEPT)
            known_free(s);
        for (size_t k = 0; k < s->asked.n; k++)
            learn_line(s, s->asked.p[k], bad, n);
        s->ticket = 0;
        s->due    = s->due ? s->due : now_ms();
        found     = true;
    }
    vec_free(&vs);
    if (found)
        page_mark_dirty(p);
    return found;
}

/**
 * Forget all answers and ask again: the user has learned a word or changed the settings.
 * @param p (Page*)
 * @return (void)
 */
void page_spell_again(Page* p) {
    if (!p || p->dead || is_inner(p))
        return;
    if (p->far)
        far_post_all(p, (FmCall){.what = FAR_SPELL_AGAIN});
    ViewList vs = {0};
    views_of(p, &vs);
    for (size_t i = 0; i < vs.n; i++) {
        Speller* s = live(vs.p[i]) ? ui_of(vs.p[i])->spell : NULL;
        if (!s)
            continue;
        known_free(s);
        s->ticket = 0;
        s->in     = NULL;
        s->due    = now_ms();
    }
    vec_free(&vs);
    page_mark_dirty(p);
}

/**
 * Mark the words of a line that are known to be wrong.
 * @param s (Speller*)
 * @param f (const Flat*) or NULL in a control
 * @param text (Str) of the whole element
 * @param at (size_t) of the line in the text
 * @param w (const Verdict*)
 * @param count (u32*) UTF-16 units before `from`, which it moves along
 * @param from (size_t*)
 * @return (void)
 */
static void mark_line(Speller* s, const Flat* f, Str text, size_t at, const Verdict* w, u32* count,
                      size_t* from) {
    for (u32 i = 0; i < w->n && s->marks.n < MARKS_MAX; i++) {
        const size_t a = at + w->bad[i].a, b = at + w->bad[i].b;
        Mark m;
        if (f) {
            m = (Mark){flat_point(f, (u32)a, false), flat_point(f, (u32)b, true)};
            if (!m.a.node || !m.b.node || !is_text(m.a.node) || !is_text(m.b.node) ||
                !wanted(event_element(m.a.node), true))
                continue;
        } else {
            *count += (u32)utf8_to_utf16_len(str_sub(text, *from, a));
            m.a = (DomPoint){&s->in->n, *count};
            *count += (u32)utf8_to_utf16_len(str_sub(text, a, b));
            m.b   = (DomPoint){&s->in->n, *count};
            *from = b;
        }
        vec_push(&s->marks, m);
    }
}

/**
 * Look at every line of a text: mark what is known, and collect what has to be asked about.
 * @param s (Speller*)
 * @param f (const Flat*) or NULL in a control
 * @param text (Str)
 * @return (void)
 */
static void look(Speller* s, const Flat* f, Str text) {
    u32 count   = 0;
    size_t from = 0;
    bool waits  = s->ticket && now_ms() - s->asked_t < SPELL_WAIT;
    s->marks.n  = 0;
    if (!waits)
        s->ask.n = s->asked.n = 0;
    for (size_t at = 0, end; at < text.n; at = end + 1) {
        for (end = at; end < text.n && text.p[end] != '\n'; end++)
            ;
        Str line = str_sub(text, at, end);
        if (!str_trim(line).n)
            continue;
        const u64 sum    = str_hash(line);
        const Verdict* w = map_get(&s->known, (Str){(const char*)&sum, sizeof sum});
        if (w)
            mark_line(s, f, text, at, w, &count, &from);
        else if (!waits && (!s->ask.n || s->ask.n + line.n < ASK_MAX)) {
            vec_push(&s->asked, (AskedLine){sum, (u32)s->ask.n, (u32)line.n});
            buf_puts(&s->ask, line);
            buf_putc(&s->ask, '\n');
        }
    }
    if (waits || !s->ask.n)
        return;
    static u32 tickets;
    Page* top  = root_of(s->v->p);
    s->ticket  = ++tickets ? tickets : ++tickets;
    s->asked_t = now_ms();
    top->h.spell(top->h.ud, s->ticket, buf_str(&s->ask));
}

/**
 * Check the text that has the focus when it is new or a pause in typing has come.
 * @param top (Page*)
 * @param now (f64)
 * @return (void)
 */
void spell_tick(Page* top, f64 now) {
    View* v = top->h.spell ? focused_view(top) : NULL;
    if (!live(v))
        return;
    Element* e = checked(v);
    Speller* s = ui_of(v)->spell;
    if (!e) {
        if (s && s->marks.n) {
            s->marks.n = 0;
            page_mark_dirty(top);
        }
        if (s) {
            s->in  = NULL;
            s->due = 0;
        }
        return;
    }
    if (!s)
        s = speller_of(v);
    if (s->in != e) {
        s->in      = e;
        s->marks.n = 0;
        s->typed   = (DomPoint){0};
        s->due     = now;
    }
    if (!s->due || now < s->due)
        return;
    s->due             = 0;
    const size_t marks = s->marks.n;
    if (control_is_text(control_type(e))) {
        s->text.n = 0;
        if (control_shown(e).n <= TEXT_MAX) {
            buf_puts(&s->text, control_shown(e));
            look(s, NULL, buf_str(&s->text));
        }
    } else {
        Flat f = {0};
        view_update(v);
        flat_build(v, &e->n, FLAT_EDIT, &f);
        if (f.text.n <= TEXT_MAX)
            look(s, &f, buf_str(&f.text));
        flat_free(&f);
    }
    if (marks || s->marks.n)
        page_mark_dirty(top);
}

/**
 * Return when spell_tick has something to do, or INFINITY.
 * @param top (Page*)
 * @return (f64)
 */
f64 spell_wake(Page* top) {
    View* v    = top->h.spell ? focused_view(top) : NULL;
    Speller* s = live(v) ? ui_of(v)->spell : NULL;
    return s && s->due ? s->due : INFINITY;
}

/**
 * Tell whether the user is still writing the word of a mark.
 * @param s (const Speller*)
 * @param m (const Mark*)
 * @return (bool)
 */
static bool in_work(const Speller* s, const Mark* m) {
    const DomPoint c = caret_in(s->v, s->in), t = s->typed;
    return t.node && c.node == t.node && c.off == t.off && c.node == m->b.node &&
           c.off <= m->b.off && (m->a.node != c.node || c.off > m->a.off);
}

/**
 * Draw a dotted red line at the bottom of a rectangle.
 * @param ud (void*) Canvas
 * @param r (Rect)
 * @return (void)
 */
static void dots(void* ud, Rect r) {
    const Paint p = paint_color((Color){0.93f, 0.2f, 0.2f, 1});
    const f32 y = floorf(r.y + r.h) - 1, gap = 4;
    Path path    = {0};
    const int n  = CLAMP((int)(r.w / gap), 1, 200);
    const f32 x0 = r.x + (r.w - (f32)(n - 1) * gap) / 2;
    for (int i = 0; i < n; i++)
        path_arc(&path, x0 + (f32)i * gap, y, 1.1f, 1.1f, 0, 0, 2 * (f32)M_PI, false);
    canvas_fill_path(ud, &path, false, &p);
    path_free(&path);
}

/**
 * Return the part of a control in which its text shows, in page units.
 * @param e (Element*)
 * @return (Rect)
 */
static Rect text_window(Element* e) {
    Box* b = box_of(&e->n);
    Rect c;
    if (!b)
        return (Rect){0};
    const Rect o = box_page_rect(b, true);
    Rect p       = box_padding_rect(b);
    p.x += o.x;
    p.y += o.y;
    return scroller_clip(&e->n, &c) ? rect_intersect(p, c) : p;
}

/**
 * Draw the marks of a control that can be seen. To find a place in a text costs more the longer it
 * is, so the first of them is searched for, by halves.
 * @param s (const Speller*)
 * @param c (Canvas*)
 * @param seen (Rect) of the page
 * @return (void)
 */
static void paint_words(const Speller* s, Canvas* c, Rect seen) {
    Layout* l       = s->v->l;
    const Rect clip = rect_intersect(text_window(s->in), seen);
    size_t from = 0, to = s->marks.n;
    if (rect_empty(clip))
        return;
    while (from < to) {
        const size_t half = (from + to) / 2;
        const Rect r      = layout_caret_rect(l, &s->in->n, s->marks.p[half].a.off);
        if (r.y + r.h <= clip.y)
            from = half + 1;
        else
            to = half;
    }
    for (size_t i = from; i < s->marks.n; i++) {
        const Mark* m = &s->marks.p[i];
        const Rect a  = layout_caret_rect(l, &s->in->n, m->a.off);
        if (a.y >= clip.y + clip.h)
            break;
        const Rect b    = layout_caret_rect(l, &s->in->n, m->b.off);
        const Rect word = {MIN(a.x, b.x), a.y, fabsf(b.x - a.x), a.h},
                   r    = rect_intersect(word, clip);
        if (fabsf(a.y - b.y) < 1 && !rect_empty(r) && !in_work(s, m))
            dots(c, r);
    }
}

/**
 * Draw the marks over the finished page.
 * @param v (View*)
 * @param c (Canvas*)
 * @return (void)
 */
void spell_paint(View* v, Canvas* c) {
    const Speller* s = ui_of(v)->spell;
    f32 w, h;
    if (!s || !s->marks.n || !in_view(v, s->in))
        return;
    page_view_size(v->p, &w, &h);
    if (control_is_text(control_type(s->in))) {
        paint_words(s, c, (Rect){v->sx, v->sy, w, h});
        return;
    }
    for (size_t i = 0; i < s->marks.n; i++) {
        const Mark* m = &s->marks.p[i];
        if (m->a.node->in_document && m->b.node->in_document && !in_work(s, m))
            range_rects(v, m->a, m->b, dots, c);
    }
}

/**
 * Select the misspelled word that the selection touches and append it to out; false when there is
 * none.
 * @param v (View*)
 * @param out (Buf*)
 * @return (bool)
 */
bool spell_select(View* v, Buf* out) {
    Speller* s = ui_of(v)->spell;
    if (!s || !in_view(v, s->in) || checked(v) != s->in)
        return false;
    const bool field = control_is_text(control_type(s->in));
    u32 a = 0, b = 0;
    if (field)
        control_range(s->in, &a, &b, NULL);
    for (size_t i = 0; i < s->marks.n; i++) {
        const Mark m = s->marks.p[i];
        if (field && a >= m.a.off && b <= m.b.off) {
            control_set_range(s->in, m.a.off, m.b.off, 1);
            buf_puts(out, field_selected(s->in));
            return true;
        }
        if (!field && m.a.node == m.b.node && v->anchor.node == m.a.node &&
            v->caret.node == m.a.node && MIN(v->anchor.off, v->caret.off) >= m.a.off &&
            MAX(v->anchor.off, v->caret.off) <= m.b.off) {
            sel_set(v, m.a, m.b);
            sel_text(v, out);
            return true;
        }
    }
    return false;
}

/**
 * Put a word in the place of the misspelled one that is selected, as if the user had typed it.
 * @param p (Page*)
 * @param word (Str)
 * @return (void)
 */
void page_spell_fix(Page* p, Str word) {
    if (!p || p->dead || is_inner(p) || !word.n)
        return;
    if (p->far) {
        far_call(far_typing(p), (FmCall){.what = FAR_SPELL_FIX, .text = word}, NULL, NULL, 0);
        return;
    }
    engine_enter(p->b);
    View* v = focused_view(p);
    Buf was = {0};
    if (live(v) && spell_select(v, &was)) {
        Element* e = ui_of(v)->spell->in;
        if (control_is_text(control_type(e)))
            edit_field_insert(v, e, word, "insertReplacementText");
        else
            rich_insert(v, e, word, "insertReplacementText");
        if (live(v) && ui_of(v)->spell)
            ui_of(v)->spell->due = now_ms();
    }
    buf_free(&was);
    engine_leave(p->b);
}
