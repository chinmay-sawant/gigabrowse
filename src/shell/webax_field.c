#include "shell.h"
#include "webax_far.h"
#include <math.h>
#define MAX_LINED 20000

/**
 * Return the control that an item stands for, when it is one with a caret.
 * @param l (const WebAx*) of the page as it is now
 * @param i (int)
 * @return (Element*) or NULL
 */
Element* webax_field(const WebAx* l, int i) {
    const WebAxItem* it = &l->p[i];
    const bool typed    = !l->far && (it->role == WAX_FIELD || it->role == WAX_AREA);
    Element* e          = typed ? as_el((Node*)it->node) : NULL;
    return e && control_has_range(control_type(e)) ? e : NULL;
}

/**
 * Tell whether an item is an editable part of a page.
 * @param l (const WebAx*) of the page as it is now
 * @param i (int)
 * @return (Element*) or NULL
 */
static Element* editable(const WebAx* l, int i) {
    Element* e = !l->far && l->p[i].role == WAX_AREA ? as_el((Node*)l->p[i].node) : NULL;
    return e && webax_editable(e) ? e : NULL;
}

/**
 * Return the selection of an item, equal ends being a caret.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param from (u32*)
 * @param to (u32*)
 * @return (bool) false when it is not in this item
 */
bool webax_field_range(const WebAx* l, Page* p, int i, u32* from, u32* to) {
    if (page_is_far(p))
        return webax_far_span(l, p, (WebAxAsk){.what = WEBAX_ASK_FIELD_RANGE, .item = (u32)i}, from,
                              to);
    Element *e = webax_field(l, i), *part = e ? NULL : editable(l, i);
    Element* of = e ? e : part;
    Page* f     = of ? webax_page_of(p, of->n.doc) : NULL;
    u32 lo = l->p[i].at, n = l->p[i].n;
    int dir;
    if (!f || page_focused(f) != of)
        return false;
    if (e)
        control_range(e, from, to, &dir);
    else if (n && webax_selection(l, f, from, to)) {
        *from = CLAMP(*from, lo, lo + n) - lo;
        *to   = CLAMP(*to, lo, lo + n) - lo;
    } else
        *from = *to = 0;
    *from = MIN(*from, n);
    *to   = MIN(*to, n);
    return true;
}

/**
 * Select in an item, or put the caret there.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param from (u32)
 * @param to (u32)
 * @return (bool)
 */
bool webax_field_select(const WebAx* l, Page* p, int i, u32 from, u32 to) {
    const WebAxAsk q = {.what = WEBAX_ASK_FIELD_SELECT, .item = (u32)i, .a = from, .b = to};
    WebAxAnswer done;
    if (page_is_far(p))
        return webax_far_ask(l, p, q, &done);
    Element* e = webax_field(l, i);
    u32 lo = l->p[i].at, n = l->p[i].n;
    to   = MIN(to, n);
    from = MIN(from, to);
    if (!e)
        return editable(l, i) && n && webax_select(l, p, lo + from, lo + to);
    control_set_range(e, from, to, 0);
    Page* f = webax_page_of(p, e->n.doc);
    if (f)
        page_mark_dirty(f);
    return true;
}

/**
 * Return where a stretch of an item is; of more than one line, all of their width.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param from (u32)
 * @param to (u32)
 * @return (Rect) CSS px of the top document, also of what is scrolled out of the field
 */
Rect webax_field_rect(const WebAx* l, Page* p, int i, u32 from, u32 to) {
    const WebAxAsk q = {.what = WEBAX_ASK_FIELD_RECT, .item = (u32)i, .a = from, .b = to};
    WebAxAnswer far;
    if (page_is_far(p))
        return webax_far_ask(l, p, q, &far) ? far.r : l->p[i].r;
    const WebAxItem* it = &l->p[i];
    Element* e          = webax_field(l, i);
    Page* f             = e ? webax_page_of(p, e->n.doc) : NULL;
    if (!e)
        return webax_bounds(l, p, it->at + from, it->at + to);
    if (!f || !page_layout(f))
        return it->r;
    Rect a = layout_caret_rect(page_layout(f), &e->n, from),
         b = to > from ? layout_caret_rect(page_layout(f), &e->n, to) : a;
    if (a.h <= 0)
        return it->r;
    f32 dx, dy;
    webax_frame_offset(f, p, &dx, &dy);
    a.x += dx;
    a.y += dy;
    b.x += dx;
    b.y += dy;
    if (b.y < a.y + a.h / 2)
        return (Rect){MIN(a.x, b.x), a.y, MAX(1, fabsf(b.x - a.x)), a.h};
    if (to - from < 3)
        return (Rect){a.x, a.y, MAX(1, it->r.x + it->r.w - a.x), a.h};
    return (Rect){it->r.x, a.y, it->r.w, b.y + b.h - a.y};
}

/**
 * Go through the lines of an item up to one of them.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param line (int) the one to stop at, or -1
 * @param at (u32) the offset to stop at
 * @param from (u32*) set to the start of the line, behind the end of the one before
 * @param to (u32*) its end, the line feed included
 * @return (int) its number, or -1 when there are fewer
 */
static int to_line(const WebAx* l, Page* p, int i, int line, u32 at, u32* from, u32* to) {
    u32 lo = l->p[i].at, n = l->p[i].n;
    WebAxUnit unit = n > MAX_LINED ? WEBAX_PARAGRAPH : WEBAX_LINE;
    *from          = 0;
    for (int k = 0;; k++) {
        u32 a, z;
        webax_around(l, p, lo + *from, unit, &a, &z);
        *to      = CLAMP(z, lo + *from, lo + n) - lo;
        bool end = *to < n && l->text.p[lo + *to] == '\n';
        *to += end;
        if (k == line || (line < 0 && (at < *to || (*to >= n && !end))))
            return k;
        if ((*to >= n && !end) || (*to == *from))
            return line < 0 ? k : -1;
        *from = *to;
        if (*from >= n) {
            k++;
            return line < 0 || line == k ? k : -1;
        }
    }
}

/**
 * Return the number of the line that an offset is in.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param at (u32)
 * @return (int) from 0
 */
int webax_field_line(const WebAx* l, Page* p, int i, u32 at) {
    u32 from, to;
    return l->p[i].n ? to_line(l, p, i, -1, MIN(at, l->p[i].n), &from, &to) : 0;
}

/**
 * Return where a line starts and ends.
 * @param l (const WebAx*) of the page as it is now
 * @param p (Page*)
 * @param i (int)
 * @param line (int)
 * @param from (u32*)
 * @param to (u32*) behind its line feed
 * @return (bool) false when there are fewer
 */
bool webax_field_line_range(const WebAx* l, Page* p, int i, int line, u32* from, u32* to) {
    *from = *to = 0;
    if (!l->p[i].n || line < 0)
        return line == 0;
    return to_line(l, p, i, line, 0, from, to) == line;
}
