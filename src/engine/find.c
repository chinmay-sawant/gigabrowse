#include "flat.h"
#include "far.h"

#define MAX_HITS 100000

typedef struct Match {
    FlatPlace a, b;
} Match;

struct Finder {
    VEC(Match) hits;
    int cur;
    Buf text;
    bool match_case;
};

/**
 * End the search in a view and forget its matches.
 * @param v (View*)
 * @return (void)
 */
void find_free(View* v) {
    Ui* u = ui_of(v);
    if (!u->find)
        return;
    vec_free(&u->find->hits);
    buf_free(&u->find->text);
    free(u->find);
    u->find = NULL;
}

/**
 * Forget all matches when a text node that one of them starts or ends in is removed.
 * @param v (View*)
 * @param n (Node*)
 * @return (void)
 */
void find_node_gone(View* v, Node* n) {
    Finder* f = ui_of(v)->find;
    if (!f || !is_text(n))
        return;
    for (size_t i = 0; i < f->hits.n; i++)
        if (f->hits.p[i].a.n == n || f->hits.p[i].b.n == n) {
            f->hits.n = 0;
            f->cur    = -1;
            return;
        }
}

typedef VEC(u32) Cps;

/**
 * Return the letter below the accents of a letter of Latin, Greek or Cyrillic, or cp.
 * @param cp (u32)
 * @return (u32)
 */
static u32 bare_letter(u32 cp) {
    u32 parts[4];
    if (cp < 0xC0 || (cp > 0x52F && cp < 0x1E00) || cp > 0x1FFF)
        return cp;
    while (uc_decompose(cp, parts) > 1)
        cp = parts[0];
    return cp;
}

/**
 * Return the form of a code point that is compared: spaces unified and, unless the case matters,
 * case and accents left out.
 * @param c (u32)
 * @param match_case (bool)
 * @return (u32)
 */
static u32 fold(u32 c, bool match_case) {
    if (c == 0xA0 || c == '\n' || c == '\t' || c == '\r')
        c = ' ';
    if (c == 0x2019)
        c = '\'';
    return match_case ? c : uc_simple_fold(bare_letter(c));
}

/**
 * Tell whether a character does not get in the way: a soft hyphen, or an accent of its own.
 * @param c (u32)
 * @param match_case (bool)
 * @return (bool)
 */
static bool unheard(u32 c, bool match_case) {
    return c == 0xAD || (!match_case && c >= 0x300 && c <= 0x36F);
}

/**
 * Append every match of `what` in the text of a view, without overlaps, up to MAX_HITS.
 * @param v (View*)
 * @param what (Str)
 * @param match_case (bool)
 * @param f (Finder*)
 * @return (void)
 */
static void search(View* v, Str what, bool match_case, Finder* f) {
    Flat t  = {0};
    Cps hay = {0}, at = {0}, pin = {0};
    for (const char *p = what.p, *e = p + what.n; p < e;) {
        u32 c = utf8_next(&p, e);
        if (!unheard(c, match_case))
            vec_push(&pin, fold(c, match_case));
    }
    flat_build(v, &v->doc->n, FLAT_FIND, &t);
    vec_reserve(&hay, t.text.n);
    vec_reserve(&at, t.text.n + 1);
    for (const char *p = t.text.p, *e = p + t.text.n; p < e;) {
        vec_push(&at, (u32)(p - t.text.p));
        u32 c = utf8_next(&p, e);
        if (unheard(c, match_case)) {
            at.n--;
            continue;
        }
        vec_push(&hay, fold(c, match_case));
    }
    vec_push(&at, (u32)t.text.n);
    for (size_t i = 0; pin.n && i + pin.n <= hay.n && f->hits.n < MAX_HITS;) {
        if (hay.p[i] != pin.p[0] || memcmp(hay.p + i, pin.p, pin.n * sizeof *pin.p)) {
            i++;
            continue;
        }
        FlatPlace a = flat_place(&t, at.p[i], false), b = flat_place(&t, at.p[i + pin.n], true);
        if (a.n && b.n)
            vec_push(&f->hits, (Match){.a = a, .b = b});
        i += pin.n;
    }
    vec_free(&hay);
    vec_free(&at);
    vec_free(&pin);
    flat_free(&t);
}

typedef struct Clip {
    Rect clip;
    bool on;
    void (*cb)(void*, Rect);
    void* ud;
} Clip;

/**
 * Pass on the part of a rectangle that the scrollers around the text let show.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void clipped(void* ud, Rect r) {
    Clip* c = ud;
    if (c->on)
        r = rect_intersect(r, c->clip);
    if (!rect_empty(r))
        c->cb(c->ud, r);
}

/**
 * Intersect the scrollers around n into *out, in page units; false when there are none.
 * @param n (Node*)
 * @param out (Rect*)
 * @return (bool)
 */
bool scroller_clip(Node* n, Rect* out) {
    bool on = false;
    Box* b  = n->box;
    for (b = b ? b->parent : NULL; b && b->kind != BOX_VIEWPORT; b = b->parent)
        if (box_is_scroller(b)) {
            Rect o = box_page_rect(b, true), p = box_padding_rect(b);
            p.x += o.x;
            p.y += o.y;
            *out = on ? rect_intersect(*out, p) : p;
            on   = true;
        }
    return on;
}

/**
 * Report the visible rectangles of the text between two places, in page units.
 * @param v (View*)
 * @param a (FlatPlace)
 * @param b (FlatPlace)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
static void place_rects(View* v, FlatPlace a, FlatPlace b, void (*cb)(void*, Rect), void* ud) {
    for (Node* n = a.n; n; n = node_next(n, NULL)) {
        if (is_text(n) && n->box) {
            Clip c      = {.cb = cb, .ud = ud};
            c.on        = scroller_clip(n, &c.clip);
            size_t from = n == a.n ? a.at : 0, to = n == b.n ? b.at : as_text(n)->data.n;
            if (to > from)
                text_byte_rects(v->l, as_text(n), from, to, clipped, &c);
        }
        if (n == b.n)
            break;
    }
}

/**
 * Turn a DOM point into a place.
 * @param p (DomPoint)
 * @return (FlatPlace)
 */
static FlatPlace place_of(DomPoint p) {
    if (!p.node || !is_text(p.node))
        return (FlatPlace){p.node, p.off, true};
    return (FlatPlace){p.node, (u32)utf16_to_bytes(buf_str(&as_text(p.node)->data), p.off), false};
}

/**
 * Report the visible rectangles of the text between two points, in page units.
 * @param v (View*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
void range_rects(View* v, DomPoint a, DomPoint b, void (*cb)(void*, Rect), void* ud) {
    place_rects(v, place_of(a), place_of(b), cb, ud);
}

/**
 * Grow the rectangle ud points to until it covers r.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void unite(void* ud, Rect r) {
    Rect* u = ud;
    *u      = rect_empty(*u) ? r : rect_union(*u, r);
}

/**
 * Find the matches with something in a part of the page, starting with one of them. A text node is
 * asked only once what it shows, however many matches it has: there may be 100,000.
 * @param v (View*)
 * @param f (const Finder*)
 * @param seen (Rect)
 * @param i (size_t) the match to begin with
 * @param to (size_t*) the matches from the returned one up to this show something, or may
 * @return (size_t) the number of matches when there are none any more
 */
static size_t next_seen(View* v, const Finder* f, Rect seen, size_t i, size_t* to) {
    while (i < f->hits.n) {
        Node* n    = f->hits.p[i].a.n;
        size_t end = i + 1, a, b;
        while (end < f->hits.n && f->hits.p[end].a.n == n)
            end++;
        *to = end;
        if (!n->in_document || !is_text(n))
            i = end;
        else if (f->hits.p[end - 1].b.n != n)
            return i;
        else if (!text_seen(v->l, as_text(n), seen, &a, &b))
            i = end;
        else {
            while (i < end && f->hits.p[i].b.at <= a)
                i++;
            while (*to > i && f->hits.p[*to - 1].a.at >= b)
                --*to;
            if (i < *to)
                return i;
            i = end;
        }
    }
    return *to = i;
}

/**
 * The marks go over the finished page. Dark text stays as crisp as it was when they multiply; under
 * light text they have to be thin.
 * @param n (Node*)
 * @return (bool)
 */
static bool light_text(Node* n) {
    n                       = flat_parent(n);
    const ComputedStyle* cs = is_el(n) ? ((Element*)n)->style : NULL;
    return cs && cs->color.r * .3f + cs->color.g * .59f + cs->color.b * .11f > .5f;
}

typedef struct Mark {
    Canvas* c;
    Paint p;
} Mark;

/**
 * Fill one rectangle of a match with the paint of the Mark ud points to.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void mark(void* ud, Rect r) {
    Mark* m = ud;
    canvas_fill_rect(m->c, r, &m->p);
}

/**
 * Draw the marks of all matches in sight over the finished page.
 * @param v (View*)
 * @param c (Canvas*)
 * @return (void)
 */
void find_paint(View* v, Canvas* c) {
    Finder* f = ui_of(v)->find;
    if (!f || !f->hits.n)
        return;
    f32 w, h;
    page_view_size(v->p, &w, &h);
    Rect seen = {v->sx, v->sy, w, h};
    size_t to = 0;
    for (size_t i = next_seen(v, f, seen, 0, &to); i < f->hits.n;
         i        = i + 1 < to ? i + 1 : next_seen(v, f, seen, i + 1, &to)) {
        const Match* m = &f->hits.p[i];
        if (!m->a.n->in_document || !m->b.n->in_document)
            continue;
        bool light  = light_text(m->a.n);
        Color now   = light ? (Color){1, .55f, 0, .6f} : (Color){1, .66f, .2f, 1},
              other = light ? (Color){1, .86f, 0, .36f} : (Color){1, .93f, .45f, 1};
        Mark k      = {c, paint_color((int)i == f->cur ? now : other)};
        canvas_save(c);
        canvas_set_blend(c, light ? BLEND_SRC_OVER : BLEND_MULTIPLY);
        place_rects(v, m->a, m->b, mark, &k);
        canvas_restore(c);
    }
}

typedef struct {
    View* v;
    Match m;
    bool again;
} Previous;

typedef struct {
    View* v;
    int i;
} Found;

typedef VEC(Found) FoundList;

/**
 * Get the current match of a tab.
 * @param vs (const ViewList*)
 * @param text (Str)
 * @param match_case (bool)
 * @return (Previous)
 */
static Previous previous_match(const ViewList* vs, Str text, bool match_case) {
    Previous had = {0};
    for (size_t i = 0; i < vs->n; i++) {
        const Finder* f = ui_of(vs->p[i])->find;
        if (f && f->cur >= 0 && (size_t)f->cur < f->hits.n) {
            had.v     = vs->p[i];
            had.m     = f->hits.p[f->cur];
            had.again = str_eq(buf_str(&f->text), text) && f->match_case == match_case;
        }
    }
    return had;
}

/**
 * Order two places in the text.
 * @param a (FlatPlace)
 * @param b (FlatPlace)
 * @return (int) as strcmp
 */
static int place_cmp(FlatPlace a, FlatPlace b) {
    if (a.n == b.n)
        return a.at < b.at ? -1 : a.at > b.at;
    return point_cmp((DomPoint){a.n, a.child ? a.at : 0}, (DomPoint){b.n, b.child ? b.at : 0});
}

/**
 * Find the match of a view where the search goes on: the first at or after the previous one, or the
 * first in sight or below when there was none.
 * @param p (Page*)
 * @param v (View*)
 * @param had (const Previous*)
 * @return (int) or -1
 */
static int goes_on_at(Page* p, View* v, const Previous* had) {
    const Finder* f = ui_of(v)->find;
    size_t i = 0, end = f->hits.n;
    if (had->v == v && had->m.a.n && had->m.a.n->in_document) {
        while (i < end) {
            size_t mid = (i + end) / 2;
            if (place_cmp(f->hits.p[mid].a, had->m.a) < 0)
                i = mid + 1;
            else
                end = mid;
        }
    } else if (had->v)
        return -1;
    else if (v == p->v)
        i = next_seen(v, f, (Rect){-1e7f, v->sy, 2e7f, 1e9f}, 0, &end);
    return i < f->hits.n ? (int)i : -1;
}

/**
 * Search the views of a tab anew, as the page may have changed.
 * @param p (Page*)
 * @param vs (const ViewList*)
 * @param text (Str)
 * @param match_case (bool)
 * @param had (const Previous*)
 * @param all (FoundList*) gets the matches in order
 * @return (int) index of the match the search goes on at, or -1
 */
static int search_all(Page* p, const ViewList* vs, Str text, bool match_case, const Previous* had,
                      FoundList* all) {
    int next = -1;
    for (size_t i = 0; i < vs->n; i++) {
        View* v = vs->p[i];
        view_update(v);
        find_free(v);
        if (!layout_root(v->l) || (is_inner(v->p) && v->p->frame_el && !box_of(&v->p->frame_el->n)))
            continue;
        Finder* f = ui_of(v)->find = xcalloc(1, sizeof *f);
        f->cur                     = -1;
        f->match_case              = match_case;
        buf_puts(&f->text, text);
        search(v, text, match_case, f);
        int at = next < 0 ? goes_on_at(p, v, had) : -1;
        if (at >= 0)
            next = (int)all->n + at;
        for (size_t k = 0; k < f->hits.n; k++)
            vec_push(all, (Found){v, (int)k});
    }
    return next;
}

/**
 * Choose the match to show next.
 * @param all (const FoundList*) not empty
 * @param next (int) as search_all gives it
 * @param had (const Previous*)
 * @param forward (bool)
 * @return (int) index in all
 */
static int choose_match(const FoundList* all, int next, const Previous* had, bool forward) {
    int total = (int)all->n;
    if (next < 0)
        return forward ? 0 : total - 1;
    if (!had->again)
        return next;
    if (!forward)
        return (next + total - 1) % total;
    if (had->v != all->p[next].v)
        return next;
    const Match* m = &ui_of(had->v)->find->hits.p[all->p[next].i];
    bool same      = m->a.n == had->m.a.n && m->a.at == had->m.a.at;
    return same ? (next + 1) % total : next;
}

/**
 * Scroll a match into sight, to the middle when it was out of sight, and its frame too.
 * @param v (View*)
 * @param m (const Match*)
 * @return (void)
 */
static void reveal_match(View* v, const Match* m) {
    Node* n = m->a.n;
    Rect r  = {0};
    if (is_text(n))
        text_byte_rects(v->l, as_text(n), m->a.at, n == m->b.n ? m->b.at : as_text(n)->data.n,
                        unite, &r);
    if (rect_empty(r))
        return;
    f32 h;
    page_view_size(v->p, NULL, &h);
    if (r.y < v->sy || r.y + r.h > v->sy + h) {
        f32 pad = MAX(0, h / 2 - r.h);
        r.y -= pad / 2;
        r.h += pad;
    }
    reveal_rect(v, event_element(n), r);
    if (is_inner(v->p) && v->p->frame_el)
        page_scroll_into_view(v->p->parent, v->p->frame_el, S("nearest"), S("nearest"), false);
    away_reveal(root_of(v->p));
}

/**
 * Search a tab and its frames, reveal the next match and return the count; *index is 1-based.
 * @param p (Page*)
 * @param text (Str)
 * @param forward (bool)
 * @param match_case (bool)
 * @param index (int*)
 * @return (int)
 */
int page_find(Page* p, Str text, bool forward, bool match_case, int* index) {
    if (p && !p->dead && p->far) {
        return far_find(p, text, forward | match_case << 1, index);
    }
    if (index)
        *index = 0;
    if (!p || p->dead || is_inner(p))
        return 0;
    if (!text.n) {
        page_find_clear(p);
        return 0;
    }
    engine_enter(p->b);
    if (p->v->kind == DOC_PDF) {
        int n = pdf_view_find(p->v, text, forward, match_case, index);
        page_mark_dirty(p);
        engine_leave(p->b);
        return n;
    }
    ViewList vs   = {0};
    FoundList all = {0};
    views_of(p, &vs);
    Previous had = previous_match(&vs, text, match_case);
    int next     = search_all(p, &vs, text, match_case, &had, &all);
    int total = (int)all.n, pick = -1;
    if (total) {
        pick      = choose_match(&all, next, &had, forward);
        View* v   = all.p[pick].v;
        Finder* f = ui_of(v)->find;
        f->cur    = all.p[pick].i;
        reveal_match(v, &f->hits.p[f->cur]);
    }
    if (index)
        *index = pick + 1;
    vec_free(&all);
    vec_free(&vs);
    page_mark_dirty(p);
    engine_leave(p->b);
    return total;
}

/**
 * Count the matches in a page and its frames, and stay at the current one.
 * @param p (Page*)
 * @param text (Str)
 * @param match_case (bool)
 * @param index (int*) which one that is, from 1 on, or 0
 * @return (int)
 */
int page_find_look(Page* p, Str text, bool match_case, int* index) {
    *index = 0;
    if (!p || p->dead || is_inner(p) || !text.n || p->v->kind == DOC_PDF)
        return 0;
    engine_enter(p->b);
    ViewList vs   = {0};
    FoundList all = {0};
    views_of(p, &vs);
    Previous had = previous_match(&vs, text, match_case);
    int at       = search_all(p, &vs, text, match_case, &had, &all);
    int total    = (int)all.n;
    if (at >= 0 && had.v == all.p[at].v && had.again) {
        Finder* f = ui_of(had.v)->find;
        f->cur    = all.p[at].i;
        *index    = at + 1;
    }
    vec_free(&all);
    vec_free(&vs);
    engine_leave(p->b);
    return total;
}

/**
 * Tell where a search in a PDF file stands; -1 for other pages.
 * @param p (Page*)
 * @param index (int*)
 * @param busy (bool*)
 * @return (int)
 */
int page_find_count(Page* p, int* index, bool* busy) {
    return p && !p->dead && p->v->pdf ? pdf_view_find_count(p->v, index, busy) : -1;
}

/**
 * End the search in a tab; the current match stays as the selection.
 * @param p (Page*)
 * @return (void)
 */
void page_find_clear(Page* p) {
    if (p && !p->dead && p->far) {
        far_each(p, far_find_clear, NULL);
        return;
    }
    if (!p || p->dead || is_inner(p))
        return;
    engine_enter(p->b);
    pdf_view_find_clear(p->v);
    ViewList vs = {0};
    views_of(p, &vs);
    for (size_t i = 0; i < vs.n; i++) {
        View* v   = vs.p[i];
        Finder* f = live(v) ? ui_of(v)->find : NULL;
        if (!f)
            continue;
        Match m = f->cur >= 0 && (size_t)f->cur < f->hits.n ? f->hits.p[f->cur] : (Match){0};
        find_free(v);
        if (!m.a.n || !m.a.n->in_document || !m.b.n->in_document)
            continue;
        DomPoint a = flat_place_point(m.a), b = flat_place_point(m.b);
        if (a.off <= node_len(a.node) && b.off <= node_len(b.node))
            sel_set(v, a, b);
    }
    vec_free(&vs);
    if (!p->dead)
        page_mark_dirty(p);
    engine_leave(p->b);
}

enum { MARK_CONTEXT = 200, MARK_ENDS = 24 };

typedef struct KeptMark {
    Match m;
    u32 which;
} KeptMark;

struct Kept {
    VEC(KeptMark) v;
};

typedef struct Heard {
    Flat t;
    Cps hay, at;
} Heard;

/**
 * Forget the marks of a view.
 * @param v (View*)
 * @return (void)
 */
void person_marks_free(View* v) {
    Ui* u = ui_of(v);
    if (!u->kept)
        return;
    vec_free(&u->kept->v);
    free(u->kept);
    u->kept = NULL;
}

/**
 * Forget the marks that start or end in a text node that is removed.
 * @param v (View*)
 * @param n (const Node*)
 * @return (void)
 */
void person_marks_node_gone(View* v, const Node* n) {
    Kept* k = ui_of(v)->kept;
    for (size_t i = k ? k->v.n : 0; i-- > 0;)
        if (k->v.p[i].m.a.n == n || k->v.p[i].m.b.n == n)
            vec_remove(&k->v, i);
}

/**
 * Bring a text into the form that is compared.
 * @param s (Str)
 * @param out (Cps*)
 * @param at (Cps*) gets the byte of each letter; may be NULL
 * @return (void)
 */
static void hear(Str s, Cps* out, Cps* at) {
    for (const char *p = s.p, *e = p + s.n; p < e;) {
        const u32 from = (u32)(p - s.p), c = utf8_next(&p, e);
        if (unheard(c, true))
            continue;
        const u32 f = fold(c, true);
        if (f == ' ' && out->n && vec_last(out) == ' ')
            continue;
        vec_push(out, f);
        if (at)
            vec_push(at, from);
    }
}

/**
 * Count the letters that two texts have in common from a place on, one way or the other.
 * @param hay (const Cps*)
 * @param i (size_t) the first in hay
 * @param c (const Cps*)
 * @param back (bool) towards the beginning, from the end of c
 * @return (size_t)
 */
static size_t alike(const Cps* hay, size_t i, const Cps* c, bool back) {
    size_t n = 0;
    while (n < c->n && n < MARK_CONTEXT) {
        const size_t at = back ? i - 1 - n : i + n;
        if ((back && n >= i) || at >= hay->n || hay->p[at] != c->p[back ? c->n - 1 - n : n])
            break;
        n++;
    }
    return n;
}

/**
 * Tell whether a text stands at a place.
 * @param hay (const Cps*)
 * @param i (size_t)
 * @param what (const u32*)
 * @param n (size_t)
 * @return (bool)
 */
static bool stands(const Cps* hay, size_t i, const u32* what, size_t n) {
    return i + n <= hay->n && hay->p[i] == what[0] && !memcmp(hay->p + i, what, n * sizeof *what);
}

/**
 * Find a marked text: the place where most of what stood around it still does. If the text itself
 * was changed, the stretch from its first letters to its last ones, unless that is much longer or
 * shorter than it was.
 * @param h (const Heard*)
 * @param m (const PageMark*)
 * @param from (size_t*)
 * @param to (size_t*)
 * @return (bool)
 */
static bool find_mark(const Heard* h, const PageMark* m, size_t* from, size_t* to) {
    Cps text = {0}, before = {0}, after = {0};
    size_t best = 0;
    bool found  = false;
    hear(m->text, &text, NULL);
    hear(m->before, &before, NULL);
    hear(m->after, &after, NULL);
    const size_t n = text.n;
    for (size_t i = 0; n && i + n <= h->hay.n; i++) {
        if (!stands(&h->hay, i, text.p, n))
            continue;
        const size_t fits =
            1 + alike(&h->hay, i, &before, true) + alike(&h->hay, i + n, &after, false);
        if (fits > best) {
            best  = fits;
            *from = i;
            *to   = i + n;
            found = true;
        }
    }
    for (size_t i = 0; !found && n > 3 * MARK_ENDS && i + MARK_ENDS < h->hay.n; i++) {
        if (!stands(&h->hay, i, text.p, MARK_ENDS))
            continue;
        for (size_t k = i + n / 2; k < i + 2 * n && !found; k++)
            if (stands(&h->hay, k, text.p + n - MARK_ENDS, MARK_ENDS)) {
                *from = i;
                *to   = k + MARK_ENDS;
                found = true;
            }
    }
    vec_free(&text);
    vec_free(&before);
    vec_free(&after);
    return found;
}

/**
 * Show marks in the text of a page, in the place of those it had.
 * @param p (Page*) of a tab, not far
 * @param m (const PageMark*)
 * @param n (size_t)
 * @param show (int) the one to scroll to, or -1
 * @return (int) how many were found
 */
int page_marks_set(Page* p, const PageMark* m, size_t n, int show) {
    if (!p || p->dead || p->far || p->parent || p->v->kind == DOC_PDF)
        return 0;
    engine_enter(p->b);
    View* v = p->v;
    Heard h = {0};
    view_update(v);
    person_marks_free(v);
    int found = 0;
    if (n && layout_root(v->l)) {
        Kept* k = ui_of(v)->kept = xcalloc(1, sizeof *k);
        flat_build(v, &v->doc->n, FLAT_FIND, &h.t);
        hear(buf_str(&h.t.text), &h.hay, &h.at);
        vec_push(&h.at, (u32)h.t.text.n);
        for (size_t i = 0; i < n; i++) {
            size_t from, to;
            if (!find_mark(&h, &m[i], &from, &to))
                continue;
            const Match hit = {flat_place(&h.t, h.at.p[from], false),
                               flat_place(&h.t, h.at.p[to], true)};
            if (!hit.a.n || !hit.b.n)
                continue;
            vec_push(&k->v, ((KeptMark){hit, (u32)i}));
            found++;
            if ((int)i == show)
                reveal_match(v, &hit);
        }
    }
    vec_free(&h.hay);
    vec_free(&h.at);
    flat_free(&h.t);
    page_mark_dirty(p);
    engine_leave(p->b);
    return found;
}

/**
 * Give the selected text of a page with what stands around it. Nothing of a field, whose text is
 * the person's and not the page's.
 * @param p (Page*) of a tab, not far
 * @param text (Buf*)
 * @param before (Buf*)
 * @param after (Buf*)
 * @return (bool) false: nothing is selected in it
 */
bool page_mark_selection(Page* p, Buf* text, Buf* before, Buf* after) {
    if (!p || p->dead || p->far || p->parent || p->v->kind == DOC_PDF)
        return false;
    engine_enter(p->b);
    View* v = p->v;
    DomPoint a, b;
    Flat t  = {0};
    bool ok = false;
    page_selection(p, &a, &b);
    if (a.node && b.node && a.node->doc == v->doc && b.node->doc == v->doc &&
        node_root(a.node) == &v->doc->n && node_root(b.node) == &v->doc->n) {
        if (point_cmp(a, b) > 0) {
            const DomPoint c = a;
            a                = b;
            b                = c;
        }
        view_update(v);
        flat_build(v, &v->doc->n, FLAT_FIND, &t);
        const Str all = buf_str(&t.text);
        u32 from = flat_of(&t, a, false), to = flat_of(&t, b, true);
        while (from < to && ch_ws(all.p[from]))
            from++;
        while (from < to && ch_ws(all.p[to - 1]))
            to--;
        ok = from < to && to <= all.n;
        if (ok) {
            size_t first = from > MARK_CONTEXT / 2 ? from - MARK_CONTEXT / 2 : 0;
            while (first < from && (all.p[first] & 0xc0) == 0x80)
                first++;
            buf_puts(text, str_sub(all, from, to));
            buf_puts(before, str_sub(all, first, from));
            buf_puts(after, str_cut(str_sub(all, to, all.n), MARK_CONTEXT / 2));
            sel_set(v, b, b);
        }
    }
    flat_free(&t);
    engine_leave(p->b);
    return ok;
}

/**
 * Draw the marks over the finished page.
 * @param v (View*)
 * @param c (Canvas*)
 * @return (void)
 */
void person_marks_paint(View* v, Canvas* c) {
    const Kept* k = ui_of(v)->kept;
    for (size_t i = 0; k && i < k->v.n; i++) {
        const Match* m = &k->v.p[i].m;
        if (!m->a.n->in_document || !m->b.n->in_document)
            continue;
        const bool light = light_text(m->a.n);
        Mark paint       = {
            c, paint_color(light ? (Color){1, .80f, .25f, .34f} : (Color){1, .90f, .52f, 1})};
        canvas_save(c);
        canvas_set_blend(c, light ? BLEND_SRC_OVER : BLEND_MULTIPLY);
        place_rects(v, m->a, m->b, mark, &paint);
        canvas_restore(c);
    }
}
