#include "shell.h"
#include "webax_far.h"
#include "js.h"
#include "unicode.h"
#include <math.h>

/**
 * Append a part of the text.
 * @param l (const WebAx*)
 * @param from (u32)
 * @param to (u32)
 * @param out (Buf*)
 * @return (void)
 */
void webax_string(const WebAx* l, u32 from, u32 to, Buf* out) {
    to = MIN(to, (u32)l->text.n);
    if (from < to)
        utf16_to_utf8(l->text.p + from, to - from, out);
}

/**
 * Return the item whose text has an offset: the innermost one.
 * @param l (const WebAx*)
 * @param at (u32)
 * @return (int) -1 when there is none
 */
int webax_item_at(const WebAx* l, u32 at) {
    int best = -1;
    for (int i = 0; (size_t)i < l->n; i++) {
        const WebAxItem* it = &l->p[i];
        if (it->n && it->end == i + 1 && it->at <= at)
            best = i;
        if (it->n && it->at > at)
            break;
    }
    return best;
}

/**
 * Return the first run that ends behind an offset.
 * @param l (const WebAx*)
 * @param at (u32)
 * @return (size_t) l->runs.n when there is none
 */
static size_t run_from(const WebAx* l, u32 at) {
    size_t lo = 0, hi = l->runs.n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (l->runs.p[mid].at + l->runs.p[mid].n > at)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

typedef struct Bounds {
    Rect all;
    f32 dx, dy;
} Bounds;

/**
 * Rect callback: extend the bounds ud by r.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void grow(void* ud, Rect r) {
    Bounds* b = ud;
    if (r.w <= 0 || r.h <= 0)
        return;
    r.x += b->dx;
    r.y += b->dy;
    b->all = b->all.h > 0 ? rect_union(b->all, r) : r;
}

/**
 * Find where the document of a frame lies in the top page.
 * @param f (Page*)
 * @param top (const Page*)
 * @param dx (f32*)
 * @param dy (f32*)
 * @return (void)
 */
void webax_frame_offset(Page* f, const Page* top, f32* dx, f32* dy) {
    *dx = *dy = 0;
    for (; f && f != top; f = page_parent(f)) {
        Element* e = page_frame_element(f);
        Box* box   = e ? box_of(&e->n) : NULL;
        if (!box)
            return;
        Rect r = box_page_rect(box, true), in = box_content_rect(box);
        f32 sx, sy;
        page_scroll_pos(f, &sx, &sy);
        *dx += r.x + in.x - sx;
        *dy += r.y + in.y - sy;
    }
}

/**
 * Return the rectangle around a stretch of text; of what has no text, the item's.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param from (u32)
 * @param to (u32)
 * @return (Rect) CSS px of the top document
 */
Rect webax_bounds(const WebAx* l, Page* p, u32 from, u32 to) {
    WebAxAnswer far;
    if (page_is_far(p))
        return webax_far_ask(l, p, (WebAxAsk){.what = WEBAX_ASK_BOUNDS, .a = from, .b = to}, &far)
                   ? far.r
                   : (Rect){0};
    Bounds b            = {0};
    const Document* doc = NULL;
    Page* f             = p;
    for (size_t i = run_from(l, from); i < l->runs.n && l->runs.p[i].at < MAX(to, from + 1); i++) {
        const WebAxRun* r = &l->runs.p[i];
        u32 a = MAX(from, r->at) - r->at, z = MIN(MAX(to, from + 1), r->at + r->n) - r->at;
        if (r->text->n.doc != doc) {
            doc = r->text->n.doc;
            f   = webax_page_of(p, doc);
            webax_frame_offset(f, p, &b.dx, &b.dy);
        }
        if (f && page_layout(f))
            text_range_rects(page_layout(f), (Text*)r->text, r->off + a, r->off + z, grow, &b);
    }
    if (b.all.h > 0) {
        if (to <= from)
            b.all.w = 1;
        return b.all;
    }
    int i = webax_item_at(l, from);
    if (i >= 0 && webax_field(l, i))
        return webax_field_rect(l, p, i, from - l->p[i].at, MAX(to, from) - l->p[i].at);
    return i >= 0 ? l->p[i].r : (Rect){0};
}

/**
 * Turn an offset into a place in the document.
 * @param l (const WebAx*) of the page as it is now
 * @param at (u32)
 * @param end (bool) prefer the end of what comes before
 * @param out (DomPoint*)
 * @return (bool) false when no text is there
 */
bool webax_point(const WebAx* l, u32 at, bool end, DomPoint* out) {
    if (!l->runs.n)
        return false;
    size_t i = run_from(l, end && at ? at - 1 : at);
    if (i == l->runs.n || (end && l->runs.p[i].at >= at && i))
        i--;
    const WebAxRun* r = &l->runs.p[i];
    *out = (DomPoint){(Node*)&r->text->n, r->off + (at > r->at ? MIN(at - r->at, r->n) : 0)};
    return true;
}

/**
 * Turn a place in the document into an offset: that of the next text when none is there.
 * @param l (const WebAx*) of the page as it is now
 * @param at (DomPoint)
 * @param out (u32*)
 * @return (bool) false when there is no text
 */
bool webax_offset(const WebAx* l, DomPoint at, u32* out) {
    if (!at.node || !l->runs.n)
        return false;
    if (is_text(at.node)) {
        const WebAxRun* last = NULL;
        for (size_t i = 0; i < l->runs.n; i++) {
            const WebAxRun* r = &l->runs.p[i];
            if (&r->text->n != at.node)
                continue;
            if (at.off < r->off) {
                *out = r->at;
                return true;
            }
            last = r;
            if (at.off <= r->off + r->n)
                break;
        }
        if (last)
            *out = last->at + MIN(at.off - last->off, last->n);
        if (last)
            return true;
    }
    const Node* child = is_text(at.node) ? NULL : at.node->first;
    for (u32 i = 0; child && i < at.off; i++)
        child = child->next;
    for (size_t i = 0; i < l->runs.n; i++) {
        const Node* t = &l->runs.p[i].text->n;
        if (t->doc != at.node->doc)
            continue;
        bool inside = child && (t == child || node_contains(child, t)),
             after  = node_compare_position(child ? child : at.node, t) & 4 &&
                     (child || !node_contains(at.node, t));
        if (inside || after) {
            *out = l->runs.p[i].at;
            return true;
        }
    }
    *out = (u32)l->text.n;
    return true;
}

/**
 * Return the offset of the character at a point.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param x (f32) CSS px of the top document
 * @param y (f32)
 * @param out (u32*)
 * @return (bool)
 */
bool webax_offset_at(const WebAx* l, Page* p, f32 x, f32 y, u32* out) {
    if (page_is_far(p)) {
        WebAxAnswer a;
        const bool ok =
            webax_far_ask(l, p, (WebAxAsk){.what = WEBAX_ASK_POINT, .x = x, .y = y}, &a);
        *out = MIN(a.a, (u32)l->text.n);
        return ok;
    }
    Text* t = NULL;
    u32 off = 0;
    if (page_layout(p) && layout_caret_from_point(page_layout(p), x, y, &t, &off) && t)
        return webax_offset(l, (DomPoint){&t->n, off}, out);
    return false;
}

/**
 * Tell where the selection is.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param from (u32*) equal to *to for a caret
 * @param to (u32*)
 * @return (bool) false when there is none
 */
bool webax_selection(const WebAx* l, Page* p, u32* from, u32* to) {
    if (page_is_far(p))
        return webax_far_span(l, p, (WebAxAsk){.what = WEBAX_ASK_SELECTION}, from, to);
    DomPoint anchor = {0}, focus = {0};
    Page* f    = page_with_focus(p);
    Element* e = f ? page_focused(f) : NULL;
    for (int i = 0; e && (size_t)i < l->n; i++)
        if (l->p[i].node == &e->n && webax_field(l, i) && webax_field_range(l, p, i, from, to)) {
            *from += l->p[i].at;
            *to += l->p[i].at;
            return true;
        }
    page_selection(p, &anchor, &focus);
    u32 a, b;
    if (!webax_offset(l, anchor, &a) || !webax_offset(l, focus, &b)) {
        for (int i = 0, n = page_nframes(p); i < n; i++)
            if (webax_selection(l, page_frame(p, i), from, to))
                return true;
        return false;
    }
    *from = MIN(a, b);
    *to   = MAX(a, b);
    return true;
}

/**
 * Select a stretch of text.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param from (u32)
 * @param to (u32)
 * @return (bool) false when no text is there, or it is in two documents
 */
bool webax_select(const WebAx* l, Page* p, u32 from, u32 to) {
    WebAxAnswer done;
    if (page_is_far(p))
        return webax_far_ask(l, p, (WebAxAsk){.what = WEBAX_ASK_SELECT, .a = from, .b = to}, &done);
    DomPoint a, b;
    int i = webax_item_at(l, from);
    if (i >= 0 && webax_field(l, i) && to >= from && to <= l->p[i].at + l->p[i].n)
        return webax_field_select(l, p, i, from - MIN(from, l->p[i].at), to - l->p[i].at);
    if (!webax_point(l, from, false, &a) || !webax_point(l, to, to > from, &b) ||
        a.node->doc != b.node->doc)
        return false;
    Page* f = webax_page_of(p, a.node->doc);
    if (!f)
        return false;
    page_set_selection(f, a, b);
    return true;
}

/**
 * Tell whether a character ends a paragraph.
 * @param l (const WebAx*)
 * @param at (u32)
 * @return (bool)
 */
static bool breaks(const WebAx* l, u32 at) { return l->text.p[at] == '\n'; }

/**
 * Return the paragraph around an offset, without its end.
 * @param l (const WebAx*)
 * @param at (u32)
 * @param from (u32*)
 * @param to (u32*)
 * @return (void)
 */
static void paragraph(const WebAx* l, u32 at, u32* from, u32* to) {
    u32 n = (u32)l->text.n, a = MIN(at, n), z = a;
    while (a > 0 && !breaks(l, a - 1))
        a--;
    while (z < n && !breaks(l, z))
        z++;
    *from = a;
    *to   = z;
}

/**
 * Return the word around an offset in a paragraph, or the space between two.
 * @param l (const WebAx*)
 * @param at (u32)
 * @param from (u32*) the paragraph; set to the word
 * @param to (u32*)
 * @return (void)
 */
static void word(const WebAx* l, u32 at, u32* from, u32* to) {
    Buf b = {0};
    webax_string(l, *from, *to, &b);
    u32 a = *from, end = *to;
    for (size_t i = 0; i < b.n;) {
        size_t next = uc_next_word(buf_str(&b), i);
        if (next <= i)
            break;
        u32 z = a + (u32)utf8_to_utf16_len(str_sub(buf_str(&b), i, next));
        if (z > at || z >= end) {
            *from = a;
            *to   = z;
            break;
        }
        a = z;
        i = next;
    }
    buf_free(&b);
}

/**
 * Narrow a paragraph down to the sentence that has an offset in it.
 * @param l (const WebAx*)
 * @param at (u32)
 * @param from (u32*) the paragraph; set to the sentence
 * @param to (u32*)
 * @return (void)
 */
static void sentence(const WebAx* l, u32 at, u32* from, u32* to) {
    Buf b = {0};
    webax_string(l, *from, *to, &b);
    u32 *end = xmalloc((b.n + 1) * sizeof *end), a = *from, z = *to;
    size_t n = js_sentences(buf_str(&b), end);
    for (size_t i = 0; i < n; i++)
        if (a + end[i] <= at)
            *from = a + end[i];
        else {
            *to = MIN(z, a + end[i]);
            break;
        }
    free(end);
    buf_free(&b);
}

/**
 * Tell whether two characters are on one line of the screen.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool same_line(Rect a, Rect b) {
    f32 over = MIN(a.y + a.h, b.y + b.h) - MAX(a.y, b.y);
    return over > MIN(a.h, b.h) / 2;
}

/**
 * Return where a character is; one that is not in the document, as a space beside a link, is where
 * the next one is.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param at (u32)
 * @param end (u32) of the paragraph
 * @return (Rect)
 */
static Rect char_rect(const WebAx* l, Page* p, u32 at, u32 end) {
    size_t i = run_from(l, at);
    if (i < l->runs.n && l->runs.p[i].at > at && l->runs.p[i].at < end)
        at = l->runs.p[i].at;
    return webax_bounds(l, p, at, at + 1);
}

/**
 * Narrow a paragraph down to the line of the screen that has an offset in it.
 * @param l (const WebAx*)
 * @param p (Page*) NULL: leave the paragraph
 * @param at (u32)
 * @param from (u32*)
 * @param to (u32*)
 * @return (void)
 */
static void line(const WebAx* l, Page* p, u32 at, u32* from, u32* to) {
    if (!p || *from >= *to)
        return;
    at     = MIN(at, *to - 1);
    Rect r = char_rect(l, p, at, *to);
    u32 lo = *from, hi = at;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (same_line(char_rect(l, p, mid, *to), r))
            hi = mid;
        else
            lo = mid + 1;
    }
    u32 first = lo;
    lo        = at;
    hi        = *to;
    while (lo + 1 < hi) {
        u32 mid = (lo + hi) / 2;
        if (same_line(char_rect(l, p, mid, *to), r))
            lo = mid;
        else
            hi = mid;
    }
    *from = first;
    *to   = lo + 1;
}

/**
 * Return the unit of text that has an offset in it.
 * @param l (const WebAx*)
 * @param p (Page*) for lines only
 * @param at (u32)
 * @param unit (WebAxUnit)
 * @param from (u32*)
 * @param to (u32*)
 * @return (void)
 */
void webax_around(const WebAx* l, Page* p, u32 at, WebAxUnit unit, u32* from, u32* to) {
    u32 n = (u32)l->text.n;
    at    = MIN(at, n);
    if (unit == WEBAX_LINE && page_is_far(p) &&
        webax_far_span(l, p, (WebAxAsk){.what = WEBAX_ASK_LINE, .a = at}, from, to))
        return;
    if (unit == WEBAX_CHAR) {
        const u16* t = l->text.p;
        u32 a        = at && at < n && (t[at] & 0xFC00) == 0xDC00 ? at - 1 : at;
        *from        = a;
        *to          = MIN(
            n,
            a + (a + 1 < n && (t[a] & 0xFC00) == 0xD800 && (t[a + 1] & 0xFC00) == 0xDC00 ? 2 : 1));
        return;
    }
    paragraph(l, at, from, to);
    if (unit == WEBAX_WORD)
        word(l, at, from, to);
    else if (unit == WEBAX_SENTENCE)
        sentence(l, at, from, to);
    else if (unit == WEBAX_LINE && !page_is_far(p))
        line(l, p, at, from, to);
}

/**
 * Tell whether there is nothing but white space between two offsets.
 * @param l (const WebAx*)
 * @param from (u32)
 * @param to (u32)
 * @return (bool)
 */
static bool only_space(const WebAx* l, u32 from, u32 to) {
    for (; from < to; from++)
        if (l->text.p[from] != ' ' && l->text.p[from] != 0xA0 && !breaks(l, from))
            return false;
    return true;
}

/**
 * Go to the end of this or the next unit, or to the start of this or the one before.
 * @param l (const WebAx*)
 * @param p (Page*) for lines only
 * @param at (u32)
 * @param unit (WebAxUnit)
 * @param forward (bool)
 * @return (u32)
 */
u32 webax_step(const WebAx* l, Page* p, u32 at, WebAxUnit unit, bool forward) {
    u32 n = (u32)l->text.n, from, to;
    at    = MIN(at, n);
    if (unit == WEBAX_CHAR) {
        if (!forward && !at)
            return 0;
        webax_around(l, p, forward ? at : at - 1, unit, &from, &to);
        return forward ? to : from;
    }
    u32 k = at;
    for (int left = 500; left && (forward ? k < n : k > 0); left--) {
        webax_around(l, p, forward ? k : k - 1, unit, &from, &to);
        if (forward && to > at && !only_space(l, from, to))
            return to;
        if (!forward && from < at && !only_space(l, from, to))
            return from;
        k = forward ? MAX(to, k + 1) : MIN(from, k - 1);
    }
    return k;
}
