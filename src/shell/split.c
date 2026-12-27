#include "split.h"
#include "num.h"
#include <math.h>

#define EVEN .01f

/**
 * Tell whether an edge is above or below, not at the side.
 * @param e (PaneEdge)
 * @return (bool)
 */
static bool edge_down(PaneEdge e) { return e == EDGE_TOP || e == EDGE_BOTTOM; }

/**
 * Tell whether an edge comes after what it belongs to.
 * @param e (PaneEdge)
 * @return (bool)
 */
static bool edge_after(PaneEdge e) { return e == EDGE_RIGHT || e == EDGE_BOTTOM; }

/**
 * Give all parts of a line the same share.
 * @param l (SplitLine*)
 * @return (void)
 */
static void line_even(SplitLine* l) {
    for (int i = 0; i < l->n; i++)
        l->share[i] = 1 / (f32)l->n;
}

/**
 * Make the shares of a line add up to 1. Those that were rounded in a file stay as they are, or
 * they would change a little with every start.
 * @param l (SplitLine*)
 * @return (void)
 */
static void line_scale(SplitLine* l) {
    f32 sum = 0;
    for (int i = 0; i < l->n; i++)
        sum += l->share[i];
    for (int i = 0; fabsf(sum - 1) > .001f && i < l->n; i++)
        l->share[i] /= sum;
}

/**
 * Tell whether all parts of a line have the same share.
 * @param l (const SplitLine*)
 * @return (bool)
 */
static bool line_is_even(const SplitLine* l) {
    for (int i = 0; i < l->n; i++)
        if (fabsf(l->share[i] - 1 / (f32)l->n) > EVEN)
            return false;
    return true;
}

/**
 * Give all parts of a line, or of every line, the same share.
 * @param p (SplitPlan*)
 * @param line (int) -1 for every line
 * @return (void)
 */
void split_even(SplitPlan* p, int line) {
    for (int i = 0; i < p->lines; i++)
        if (line < 0 || line == i)
            line_even(&p->line[i]);
}

/**
 * Return the plan for a number of panes nobody has arranged.
 * @param panes (int) 1 to PANE_MAX
 * @return (SplitPlan)
 */
SplitPlan split_plan(int panes) {
    SplitPlan p = {.panes = 1};
    if (panes > 1)
        split_insert(&p, 0, EDGE_RIGHT);
    if (panes > 2)
        split_insert(&p, 1, EDGE_BOTTOM);
    if (panes > 3)
        split_insert(&p, 0, EDGE_BOTTOM);
    return p;
}

/**
 * Find the line and the part of it that a pane is.
 * @param p (const SplitPlan*) with more than one pane
 * @param i (int) the line to search with all in it
 * @param pane (int*) counted from the first in this line; what is left when it is not there
 * @param line (int*)
 * @param part (int*)
 * @return (bool)
 */
static bool find_pane(const SplitPlan* p, int i, int* pane, int* line, int* part) {
    const SplitLine* l = &p->line[i];
    for (int k = 0; k < l->n; k++) {
        if (l->part[k]) {
            if (find_pane(p, l->part[k], pane, line, part))
                return true;
        } else if (!(*pane)--) {
            *line = i;
            *part = k;
            return true;
        }
    }
    return false;
}

/**
 * Add a part to a line. It takes half of what the part beside it has; even lines stay even.
 * @param l (SplitLine*)
 * @param at (int) where it goes
 * @param from (int) the part that makes room, as numbered before
 * @return (void)
 */
static void line_add(SplitLine* l, int at, int from) {
    bool even = line_is_even(l);
    l->share[from] /= 2;
    f32 share = l->share[from];
    for (int i = l->n++; i > at; i--) {
        l->part[i]  = l->part[i - 1];
        l->share[i] = l->share[i - 1];
    }
    l->part[at]  = 0;
    l->share[at] = share;
    if (even)
        line_even(l);
}

/**
 * Add a pane beside another, or beside all of them.
 * @param p (SplitPlan*) with room for one more
 * @param beside (int) a pane, or -1 for all
 * @param edge (PaneEdge)
 * @return (int) its number; those from there on have moved up by one
 */
int split_insert(SplitPlan* p, int beside, PaneEdge edge) {
    bool down = edge_down(edge), after = edge_after(edge);
    int line = 0, part = 0, left = beside;
    if (p->panes < 2 || (beside < 0 && p->line[0].down != down)) {
        if (p->panes > 1)
            p->line[p->lines] = p->line[0];
        p->line[0]              = (SplitLine){.down = down, .n = 2, .share = {.5f, .5f}};
        p->line[0].part[!after] = p->panes > 1 ? p->lines : 0;
        p->lines++;
        return after ? p->panes++ : (p->panes++, 0);
    }
    if (beside < 0) {
        part = after ? p->line[0].n - 1 : 0;
        line_add(&p->line[0], after ? p->line[0].n : 0, part);
        return after ? p->panes++ : (p->panes++, 0);
    }
    find_pane(p, 0, &left, &line, &part);
    if (p->line[line].down == down)
        line_add(&p->line[line], part + after, part);
    else {
        p->line[p->lines]        = (SplitLine){.down = down, .n = 2, .share = {.5f, .5f}};
        p->line[line].part[part] = p->lines++;
    }
    p->panes++;
    return beside + after;
}

/**
 * Copy a line with all in it to a new plan. A line of one part becomes that part, and one that
 * runs the same way as the line around it becomes a piece of that.
 * @param from (const SplitPlan*)
 * @param i (int)
 * @param to (SplitPlan*)
 * @return (u8) its index there
 */
static u8 copy_line(const SplitPlan* from, int i, SplitPlan* to) {
    const SplitLine* l = &from->line[i];
    u8 at              = to->lines++;
    SplitLine out      = {.down = l->down};
    for (int k = 0; k < l->n; k++) {
        u8 part = l->part[k];
        while (part && from->line[part].n == 1)
            part = from->line[part].part[0];
        const SplitLine* in = part ? &from->line[part] : NULL;
        for (int j = 0; in && in->down == l->down && j < in->n; j++) {
            out.part[out.n]    = in->part[j] ? copy_line(from, in->part[j], to) : 0;
            out.share[out.n++] = l->share[k] * in->share[j];
        }
        if (in && in->down == l->down)
            continue;
        out.part[out.n]    = in ? copy_line(from, part, to) : 0;
        out.share[out.n++] = l->share[k];
    }
    line_scale(&out);
    to->line[at] = out;
    return at;
}

/**
 * Take a pane away; the others of its line share its room.
 * @param p (SplitPlan*) with more than one pane
 * @param pane (int) those after it move down by one
 * @return (void)
 */
void split_remove(SplitPlan* p, int pane) {
    int line = 0, part = 0, root = 0;
    find_pane(p, 0, &pane, &line, &part);
    SplitLine* l = &p->line[line];
    for (int i = part + 1; i < l->n; i++) {
        l->part[i - 1]  = l->part[i];
        l->share[i - 1] = l->share[i];
    }
    l->n--;
    SplitPlan out = {.panes = (u8)(p->panes - 1)};
    while (p->line[root].n == 1 && p->line[root].part[0])
        root = p->line[root].part[0];
    if (out.panes > 1)
        copy_line(p, root, &out);
    *p = out;
}

/**
 * Return the least that a part needs along an axis.
 * @param p (const SplitPlan*)
 * @param part (u8) 0 for a pane
 * @param down (bool) the axis
 * @param room (SplitRoom)
 * @return (f32)
 */
static f32 least(const SplitPlan* p, u8 part, bool down, SplitRoom room) {
    f32 sum = 0, most = 0;
    if (!part)
        return down ? room.min_h : room.min_w;
    const SplitLine* l = &p->line[part];
    for (int i = 0; i < l->n; i++) {
        f32 m = least(p, l->part[i], down, room);
        sum += m;
        most = MAX(most, m);
    }
    return l->down == down ? sum + room.gap * (f32)(l->n - 1) : most;
}

/**
 * Divide the room of a line by the shares of its parts, but give each what it needs at least. When
 * there is not enough for that, every part gets as much less.
 * @param p (const SplitPlan*)
 * @param i (int) the line
 * @param room (SplitRoom)
 * @param total (f32) without the gaps
 * @param out (f32*) sizes
 * @return (void)
 */
static void divide(const SplitPlan* p, int i, SplitRoom room, f32 total, f32* out) {
    const SplitLine* l = &p->line[i];
    f32 need[PANE_MAX], sum = 0;
    for (int k = 0; k < l->n; k++) {
        need[k] = least(p, l->part[k], l->down, room);
        out[k]  = 0;
        sum += need[k];
    }
    if (sum >= total) {
        for (int k = 0; k < l->n; k++)
            out[k] = sum > 0 ? total * need[k] / sum : total / (f32)l->n;
        return;
    }
    for (int round = 0; round < l->n; round++) {
        f32 left = total, shares = 0;
        bool settled = true;
        for (int k = 0; k < l->n; k++) {
            left -= out[k];
            shares += out[k] > 0 ? 0 : l->share[k];
        }
        for (int k = 0; k < l->n; k++)
            if (!(out[k] > 0) && left * l->share[k] / shares < need[k]) {
                out[k]  = need[k];
                settled = false;
            }
        for (int k = 0; settled && k < l->n; k++)
            out[k] = out[k] > 0 ? out[k] : left * l->share[k] / shares;
        if (settled)
            return;
    }
}

/**
 * Place the parts of a line and the bars between them, on whole points.
 * @param p (const SplitPlan*)
 * @param i (int)
 * @param r (Rect)
 * @param room (SplitRoom)
 * @param out (SplitPlaces*)
 * @return (void)
 */
static void place_line(const SplitPlan* p, int i, Rect r, SplitRoom room, SplitPlaces* out) {
    const SplitLine* l = &p->line[i];
    f32 size[PANE_MAX], length = l->down ? r.h : r.w, at = 0;
    divide(p, i, room, MAX(0, length - room.gap * (f32)(l->n - 1)), size);
    for (int k = 0; k < l->n; k++) {
        f32 a   = MIN(roundf(at), length);
        f32 end = k == l->n - 1 ? length : MIN(roundf(at + size[k]), length);
        Rect q  = l->down ? (Rect){r.x, r.y + a, r.w, MAX(0, end - a)}
                          : (Rect){r.x + a, r.y, MAX(0, end - a), r.h};
        if (l->part[k])
            place_line(p, l->part[k], q, room, out);
        else
            out->pane[out->npanes++] = q;
        at = end + room.gap;
        if (k == l->n - 1)
            continue;
        Rect bar =
            l->down ? (Rect){r.x, r.y + end, r.w, room.gap} : (Rect){r.x + end, r.y, room.gap, r.h};
        out->bar[out->nbars++] =
            (SplitBar){.r = bar, .around = r, .down = l->down, .line = (u8)i, .after = (u8)k};
    }
}

/**
 * Divide an area among the panes.
 * @param p (const SplitPlan*)
 * @param area (Rect)
 * @param room (SplitRoom)
 * @param out (SplitPlaces*)
 * @return (void)
 */
void split_place(const SplitPlan* p, Rect area, SplitRoom room, SplitPlaces* out) {
    *out = (SplitPlaces){0};
    if (p->panes > 1)
        place_line(p, 0, area, room, out);
    else
        out->pane[out->npanes++] = area;
}

/**
 * Move a bar as far as the parts at its sides allow; no other part changes.
 * @param p (SplitPlan*)
 * @param area (Rect) of all panes
 * @param room (SplitRoom)
 * @param bar (int) its number in split_place
 * @param to (f32) where its middle goes, on the axis it moves on
 * @return (void)
 */
void split_move(SplitPlan* p, Rect area, SplitRoom room, int bar, f32 to) {
    SplitPlaces was;
    split_place(p, area, room, &was);
    if (bar < 0 || bar >= was.nbars)
        return;
    const SplitBar b = was.bar[bar];
    SplitLine* l     = &p->line[b.line];
    f32 size[PANE_MAX], gaps = room.gap * (f32)(l->n - 1);
    f32 total = (b.down ? b.around.h : b.around.w) - gaps;
    if (!(total > 0))
        return;
    divide(p, b.line, room, total, size);
    f32 start = b.down ? b.around.y : b.around.x, both = size[b.after] + size[b.after + 1];
    for (int i = 0; i < b.after; i++)
        start += size[i] + room.gap;
    f32 low  = least(p, l->part[b.after], b.down, room);
    f32 high = both - least(p, l->part[b.after + 1], b.down, room);
    if (low > high)
        return;
    size[b.after]     = CLAMP(to - room.gap / 2 - start, low, high);
    size[b.after + 1] = both - size[b.after];
    for (int i = 0; i < l->n; i++)
        l->share[i] = size[i] / total;
    line_scale(l);
}

/**
 * Put side by side what was below each other, and the other way round.
 * @param p (SplitPlan*)
 * @return (void)
 */
void split_turn(SplitPlan* p) {
    for (int i = 0; i < p->lines; i++)
        p->line[i].down = !p->line[i].down;
}

/**
 * Append a line with all in it.
 * @param p (const SplitPlan*)
 * @param i (int)
 * @param out (Buf*)
 * @return (void)
 */
static void write_line(const SplitPlan* p, int i, Buf* out) {
    const SplitLine* l = &p->line[i];
    buf_puts(out, l->down ? S("c(") : S("r("));
    for (int k = 0; k < l->n; k++) {
        buf_printf(out, k ? " %.4f" : "%.4f", l->share[k]);
        if (l->part[k])
            write_line(p, l->part[k], out);
    }
    buf_putc(out, ')');
}

/**
 * Append a plan as text.
 * @param p (const SplitPlan*)
 * @param out (Buf*)
 * @return (void)
 */
void split_write(const SplitPlan* p, Buf* out) {
    if (p->panes > 1)
        write_line(p, 0, out);
}

/**
 * Read a line with all in it.
 * @param s (Str*) goes on to what follows
 * @param p (SplitPlan*)
 * @param around (const SplitLine*) or NULL
 * @return (int) its index, -1 when it is damaged or there are too many
 */
static int read_line(Str* s, SplitPlan* p, const SplitLine* around) {
    if (p->lines >= PANE_MAX - 1 || s->n < 2 || (s->p[0] != 'r' && s->p[0] != 'c') ||
        s->p[1] != '(')
        return -1;
    int at      = p->lines++;
    SplitLine l = {.down = s->p[0] == 'c'};
    if (around && around->down == l.down)
        return -1;
    *s = str_sub(*s, 2, s->n);
    for (;;) {
        size_t used = 0;
        f64 share   = num_parse(s->p, MIN(s->n, 20), false, &used);
        if (l.n >= PANE_MAX || !used || !(share >= .001 && share <= 1))
            return -1;
        *s         = str_sub(*s, used, s->n);
        int inside = s->n && s->p[0] != ' ' && s->p[0] != ')' ? read_line(s, p, &l) : 0;
        if (inside < 0 || !s->n)
            return -1;
        p->panes += !inside;
        l.part[l.n]    = (u8)inside;
        l.share[l.n++] = (f32)share;
        char c         = s->p[0];
        *s             = str_sub(*s, 1, s->n);
        if (c == ')')
            break;
        if (c != ' ')
            return -1;
    }
    line_scale(&l);
    p->line[at] = l;
    return l.n > 1 ? at : -1;
}

/**
 * Read a plan from text.
 * @param s (Str)
 * @param panes (int) more than one
 * @param out (SplitPlan*) unchanged when it is damaged
 * @return (bool)
 */
bool split_read(Str s, int panes, SplitPlan* out) {
    SplitPlan p = {0};
    if (read_line(&s, &p, NULL) < 0 || s.n || p.panes != panes)
        return false;
    *out = p;
    return true;
}
