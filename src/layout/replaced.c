#include "internal.h"
#include "image.h"

/**
 * Parse an attribute as an absolute length in px; false for percentages and garbage.
 * @param e (const Element*)
 * @param name (Atom)
 * @param out (f32*)
 * @return (bool)
 */
static bool px_attr(const Element* e, Atom name, f32* out) {
    Str v = str_trim(el_get(e, name));
    return v.n && !str_ends(v, S("%")) && css_parse_length(v, 16, out);
}

/**
 * Parse viewBox into x, y, width and height; false when it is missing or empty.
 * @param e (const Element*)
 * @param v (f32[4])
 * @return (bool)
 */
bool svg_view_box(const Element* e, f32 v[4]) {
    Str vb = el_get(e, A_viewBox);
    int n  = 0;
    for (size_t i = 0; i < vb.n && n < 4;) {
        while (i < vb.n && (ch_ws((u8)vb.p[i]) || vb.p[i] == ','))
            i++;
        size_t j = i;
        while (j < vb.n && !ch_ws((u8)vb.p[j]) && vb.p[j] != ',')
            j++;
        char z[40];
        if (j == i || j - i >= sizeof z)
            break;
        memcpy(z, vb.p + i, j - i);
        z[j - i] = 0;
        v[n++]   = strtof(z, NULL);
        i        = j;
    }
    return n == 4 && v[2] > 0 && v[3] > 0;
}

/**
 * Used when the engine has nothing to say about an inline <svg>.
 * @param e (const Element*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
static bool svg_info(const Element* e, ReplacedInfo* o) {
    *o       = (ReplacedInfo){0};
    o->has_w = px_attr(e, A_width, &o->w);
    o->has_h = px_attr(e, A_height, &o->h);
    f32 v[4];
    if (svg_view_box(e, v))
        o->ratio = v[2] / v[3];
    else if (o->has_w && o->has_h && o->w > 0 && o->h > 0)
        o->ratio = o->w / o->h;
    return true;
}

/**
 * Limit a size to 0..1e7; 0 for NAN and infinity.
 * @param v (f32)
 * @return (f32)
 */
static f32 sane(f32 v) { return isfinite(v) ? CLAMP(v, 0, 1e7f) : 0; }

/**
 * Return the natural size of a url() in px, by density and orientation: nothing by nothing until it
 * is there.
 * @param img (const CssImage*)
 * @return (ReplacedInfo)
 */
ReplacedInfo ly_url_size(const CssImage* img) {
    const f32 density = img->density > 0 ? img->density : 1;
    if (img->vector) {
        ReplacedInfo i = *img->vector;
        i.w /= density;
        i.h /= density;
        return i;
    }
    const Image* im = img->res;
    if (!im || im->w <= 0 || im->h <= 0)
        return (ReplacedInfo){.has_w = !im, .has_h = !im};
    const f32 d       = (im->density > 0 ? im->density : 1) * density;
    const bool turned = img->as_stored && im->orientation > 4;
    return (ReplacedInfo){.has_w = true,
                          .has_h = true,
                          .w     = (f32)(turned ? im->h : im->w) / d,
                          .h     = (f32)(turned ? im->w : im->h) / d};
}

/**
 * Store the natural size and ratio of a replaced box; false when nobody knows them.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (bool)
 */
bool ly_replaced_info(Layout* L, LBox* b) {
    ReplacedInfo i = {0};
    Element* e     = as_el(b->b.node);
    const CssImage* img =
        e && !b->b.pseudo && b->b.cs->content.n == 1 && b->b.cs->content.items[0].kind == CT_IMAGE
            ? &b->b.cs->content.items[0].img
            : NULL;
    bool ok = img != NULL;
    if (ok && img->kind == IMG_URL)
        i = ly_url_size(img);
    if (!ok)
        ok = e && !b->b.pseudo && L->hooks.replaced && L->hooks.replaced(L->hooks.ud, e, &i);
    if (!ok && b->b.kind == BOX_SVG_ROOT && e)
        ok = svg_info(e, &i);
    if (!ok && (b->b.pseudo || b->b.anonymous)) {
        i  = b->ri;
        ok = true;
    }
    if (!ok && el_is(b->b.node, T_img))
        i.has_w = i.has_h = ok = true;
    i.w     = sane(i.w);
    i.h     = sane(i.h);
    i.ratio = sane(i.ratio);
    if (!i.ratio && i.has_w && i.has_h && i.w > 0 && i.h > 0)
        i.ratio = i.w / i.h;
    b->ri                = i;
    b->b.has_iw          = i.has_w;
    b->b.has_ih          = i.has_h;
    b->b.intrinsic_w     = i.w;
    b->b.intrinsic_h     = i.h;
    b->b.intrinsic_ratio = i.ratio;
    return ok;
}

typedef struct Lim {
    f32 lo, hi;
} Lim;

/**
 * Clamp a size to limits.
 * @param v (f32)
 * @param m (Lim)
 * @return (f32)
 */
static f32 cl(f32 v, Lim m) { return MAX(MIN(v, m.hi), m.lo); }

/**
 * Turn border box limits, INDEF for none, into limits of the content box.
 * @param lo (f32)
 * @param hi (f32)
 * @param edges (f32)
 * @return (Lim)
 */
static Lim limits(f32 lo, f32 hi, f32 edges) {
    return (Lim){is_def(lo) ? MAX(0, lo - edges) : 0, is_def(hi) ? MAX(0, hi - edges) : INFINITY};
}

/**
 * Tell whether a size property is a keyword or function that goes by the size without it.
 * @param l (Len)
 * @return (bool)
 */
static bool goes_by_size(Len l) { return l.kind != LEN_PX && len_sized(l); }

/**
 * Tell whether a size is min-content, max-content or fit-content.
 * @param l (Len)
 * @return (bool)
 */
static bool by_content(Len l) { return l.kind >= LEN_MIN_CONTENT && l.kind <= LEN_FIT_CONTENT; }

/**
 * Return the natural size of a replaced box along its own axes, zoomed and with size containment.
 * @param b (const LBox*)
 * @return (ReplacedInfo)
 */
static ReplacedInfo natural_size(const LBox* b) {
    const ComputedStyle* s = b->ls;
    ReplacedInfo i         = b->ri;
    if (s->contain & 1)
        return (ReplacedInfo){.has_w = true,
                              .has_h = true,
                              .w     = def_or(ly_contain_intrinsic(b, true), 0),
                              .h     = def_or(ly_contain_intrinsic(b, false), 0)};
    if (s->zoom != 1 && s->zoom > 0) {
        i.w *= s->zoom;
        i.h *= s->zoom;
    }
    if (!b->wm)
        return i;
    const ReplacedInfo k = i;
    i.has_w              = k.has_h;
    i.has_h              = k.has_w;
    i.w                  = k.h;
    i.h                  = k.w;
    if (i.ratio > 0)
        i.ratio = 1 / i.ratio;
    return i;
}

typedef struct RatioBox {
    f32 r, ew, eh;
    bool border;
} RatioBox;

/**
 * Return the content width that belongs to a content height.
 * @param q (const RatioBox*)
 * @param h (f32)
 * @return (f32)
 */
static f32 w_of(const RatioBox* q, f32 h) {
    return q->border ? MAX(0, (h + q->eh) * q->r - q->ew) : h * q->r;
}

/**
 * Return the content height that belongs to a content width.
 * @param q (const RatioBox*)
 * @param w (f32)
 * @return (f32)
 */
static f32 h_of(const RatioBox* q, f32 w) {
    return q->border ? MAX(0, (w + q->ew) / q->r - q->eh) : w / q->r;
}

/**
 * Bring a size with a ratio within its limits, by the table of CSS 2.2 10.4.
 * @param w (f32*)
 * @param h (f32*)
 * @param lw (Lim)
 * @param lh (Lim)
 * @return (void)
 */
static void constrain(f32* w, f32* h, Lim lw, Lim lh) {
    const f32 W = *w, H = *h;
    if (W > lw.hi && H > lh.hi) {
        if (lw.hi / W <= lh.hi / H) {
            *w = lw.hi;
            *h = MAX(lh.lo, *w * H / W);
        } else {
            *h = lh.hi;
            *w = MAX(lw.lo, *h * W / H);
        }
    } else if (W < lw.lo && H < lh.lo) {
        if (lw.lo / W <= lh.lo / H) {
            *h = lh.lo;
            *w = MIN(lw.hi, *h * W / H);
        } else {
            *w = lw.lo;
            *h = MIN(lh.hi, *w * H / W);
        }
    } else if (W < lw.lo && H > lh.hi) {
        *w = lw.lo;
        *h = lh.hi;
    } else if (W > lw.hi && H < lh.lo) {
        *w = lw.hi;
        *h = lh.lo;
    } else if (W > lw.hi) {
        *w = lw.hi;
        *h = MAX(lw.hi * H / W, lh.lo);
    } else if (W < lw.lo) {
        *w = lw.lo;
        *h = MIN(lw.lo * H / W, lh.hi);
    } else if (H > lh.hi) {
        *w = MAX(lh.hi * W / H, lw.lo);
        *h = lh.hi;
    } else if (H < lh.lo) {
        *w = MIN(lh.lo * W / H, lw.hi);
        *h = lh.lo;
    }
}

/**
 * Compute the content size of a replaced box whose width and height are both auto. One with nothing
 * but a ratio fills the room there is, and adds nothing to the width of what goes by its content.
 * @param i (const ReplacedInfo*)
 * @param q (const RatioBox*)
 * @param room (f32)
 * @param lw (Lim)
 * @param lh (Lim)
 * @param ow (f32*)
 * @param oh (f32*)
 * @return (void)
 */
static void auto_size(const ReplacedInfo* i, const RatioBox* q, f32 room, Lim lw, Lim lh, f32* ow,
                      f32* oh) {
    const bool ratio = q->r > 0;
    f32 w            = i->has_w             ? i->w
                       : i->has_h && ratio  ? w_of(q, i->h)
                       : ratio && !i->has_h ? MAX(0, room)
                                            : 300;
    f32 h            = i->has_h ? i->h : ratio ? h_of(q, w) : 150;
    if (ratio && w > 0 && h > 0 && !q->border)
        constrain(&w, &h, lw, lh);
    else {
        w = cl(w, lw);
        if (ratio && !i->has_h)
            h = h_of(q, w);
        h = cl(h, lh);
        if (ratio && !i->has_w && is_def(h))
            w = cl(w_of(q, h), lw);
    }
    *ow = w;
    *oh = h;
}

/**
 * Make a picture that no page has room for smaller.
 * @param L (const Layout*)
 * @param b (const LBox*)
 * @param sp (const Space*)
 * @param edges (f32) the height of its padding and borders
 * @param ratio (bool) it keeps its proportions
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
static void fit_page(const Layout* L, const LBox* b, const Space* sp, f32 edges, bool ratio, f32* w,
                     f32* h) {
    if (!L->pages || b->b.oof || is_def(sp->fix_h))
        return;
    const f32 page = ly_page_room(L->pages) - edges;
    if (*h <= page || page <= 0)
        return;
    *w *= ratio ? page / *h : 1;
    *h = page;
}

/**
 * Return the content width that a replaced box with nothing but a ratio fills.
 * @param b (const LBox*)
 * @param sp (const Space*)
 * @return (f32)
 */
static f32 own_room(const LBox* b, const Space* sp) {
    if (!isfinite(sp->avail_w))
        return len_has_pct(b->ls->width) ? 300 : 0;
    return sp->avail_w - (b->orth ? b->m.t + b->m.b : b->m.l + b->m.r) - ly_edge_w(b);
}

/**
 * Return the used border box size of a replaced box, by its ratio and limits (CSS 2 10.4).
 * @param L (Layout*)
 * @param b (LBox*)
 * @param sp (const Space*)
 * @param ow (f32*)
 * @param oh (f32*)
 * @return (void)
 */
void ly_replaced_size(Layout* L, LBox* b, const Space* sp, f32* ow, f32* oh) {
    const ComputedStyle* s = b->ls;
    const bool no_w = sp->flags & SP_IGNORE_W, no_h = sp->flags & SP_IGNORE_H;
    const bool wide = !no_w && !is_def(sp->fix_w) && goes_by_size(s->width);
    if (wide || (!no_h && !is_def(sp->fix_h) && goes_by_size(s->height))) {
        Space t = *sp;
        f32 w, h;
        t.flags |= wide ? SP_IGNORE_W : SP_IGNORE_H;
        ly_replaced_size(L, b, &t, &w, &h);
        t = *sp;
        if (wide)
            t.fix_w = ly_clamp_w(L, b, sp, ly_sized(b, s->width, w, ly_edge_w(b), sp->cbw));
        else
            t.fix_h = ly_clamp_h(L, b, sp, ly_sized(b, s->height, h, ly_edge_h(b), sp->cbh), INDEF);
        ly_replaced_size(L, b, &t, ow, oh);
        return;
    }
    ReplacedInfo i = natural_size(b);
    const f32 own = ly_ratio(b), ew = ly_edge_w(b), eh = ly_edge_h(b);
    RatioBox q = {.r      = i.ratio,
                  .ew     = ew,
                  .eh     = eh,
                  .border = s->box_sizing == 1 && own > 0 && !s->aspect_auto};
    if (own > 0 && !(s->aspect_auto && i.ratio > 0)) {
        q.r = own;
        if (i.has_w && i.has_h)
            i.has_h = false;
    }
    f32 w = is_def(sp->fix_w)              ? MAX(sp->fix_w, ew)
            : no_w || by_content(s->width) ? INDEF
                                           : ly_len_w(L, b, s->width, sp);
    f32 h = is_def(sp->fix_h) ? MAX(sp->fix_h, eh)
            : no_h            ? INDEF
                              : ly_len_h(L, b, s->height, sp, INDEF);
    if (is_def(w))
        w -= ew;
    if (is_def(h))
        h -= eh;

    const f32 kh = is_def(w) && q.r > 0 ? h_of(&q, w)
                   : i.has_h            ? i.h
                   : q.r > 0 && i.has_w ? h_of(&q, i.w)
                                        : 150;
#define LIMIT_W(len) (no_w ? INDEF : by_content(len) ? kw + ew : ly_len_w(L, b, (len), sp))
#define LIMIT_H(len) (by_content(len) ? kh + eh : ly_len_h(L, b, (len), sp, INDEF))
    Lim lh       = is_def(sp->fix_h) || no_h ? (Lim){0, INFINITY}
                                             : limits(LIMIT_H(s->min_h), LIMIT_H(s->max_h), eh);
    lh.hi        = MAX(lh.hi, lh.lo);
    const f32 kw = q.r > 0 && (is_def(h) || i.has_h) ? w_of(&q, cl(is_def(h) ? h : i.h, lh))
                   : i.has_w                         ? i.w
                                                     : 300;
    Lim lw =
        is_def(sp->fix_w) ? (Lim){0, INFINITY} : limits(LIMIT_W(s->min_w), LIMIT_W(s->max_w), ew);
    lw.hi = MAX(lw.hi, lw.lo);
#undef LIMIT_W
#undef LIMIT_H
    if (is_def(w)) {
        w = cl(w, lw);
        h = cl(is_def(h) ? h : q.r > 0 ? h_of(&q, w) : i.has_h ? i.h : 150, lh);
    } else if (is_def(h)) {
        h = cl(h, lh);
        w = cl(q.r > 0 ? w_of(&q, h) : i.has_w ? i.w : 300, lw);
    } else
        auto_size(&i, &q, own_room(b, sp), lw, lh, &w, &h);
    fit_page(L, b, sp, eh, q.r > 0, &w, &h);
    *ow = sane(w) + ew;
    *oh = sane(h) + eh;
}

/**
 * Parse an attribute as an integer of 1..max; dflt when it is missing or 0.
 * @param e (const Element*)
 * @param name (Atom)
 * @param dflt (i64)
 * @param max (i64)
 * @return (i64)
 */
static i64 int_attr(const Element* e, Atom name, i64 dflt, i64 max) {
    Str v = str_trim(el_get(e, name));
    i64 n = 0;
    if (!v.n || !ch_digit(v.p[0]))
        return dflt;
    for (size_t i = 0; i < v.n && ch_digit(v.p[i]) && n <= max; i++)
        n = n * 10 + v.p[i] - '0';
    return n > 0 ? MIN(n, max) : dflt;
}

/**
 * The width of `cols` average characters. Browsers take the width of an x for the average, rounded
 * when that makes it wider, and make a text field a little wider still, as if its last character
 * were a wide one. Some old system fonts say nothing about their average: there it is a zero.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param cols (i64)
 * @param field (bool)
 * @return (f32)
 */
static f32 columns_width(Layout* L, const ComputedStyle* cs, i64 cols, bool field) {
    static const char* const silent[] = {"Helvetica", "Times",         "Courier", "Geneva",
                                         "Monaco",    "Lucida Grande", "Symbol"};
    const FontInfo* fi                = ly_font(L, cs);
    Str family                        = cs->nfamilies ? atom_str(cs->families[0]) : S("");
    for (size_t i = 0; i < ARRAY_LEN(silent); i++)
        if (str_ieq(family, str_c(silent[i])))
            return ceilf(fi->zero * (f32)cols);
    ShapeOpts o = {0};
    f32 x = text_width(fi->st, S("x"), &o), avg = MAX(x, roundf(x));
    return ceilf(avg * (f32)cols + (field ? MAX(0, fi->asc - avg) : 0) - 1e-3f);
}

/**
 * Return the width of the widest option label of a select in px.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param sel (Element*)
 * @return (f32)
 */
static f32 option_width(Layout* L, LBox* b, Element* sel) {
    const FontInfo* fi = ly_font(L, b->b.cs);
    ShapeOpts o;
    ly_shape_opts(b->b.cs, false, &o);
    f32 w = 0;
    Buf t = {0}, s = {0};
    for (Node* n = sel->n.first; n; n = node_next(n, &sel->n)) {
        if (!el_is(n, T_option))
            continue;
        Str label = el_get((Element*)n, A_label);
        t.n = s.n = 0;
        if (label.n)
            buf_puts(&t, label);
        else
            node_text_content(n, &t);
        bool sp = true;
        for (size_t i = 0; i < t.n; i++) {
            if (ch_ws((u8)t.p[i])) {
                if (!sp)
                    buf_putc(&s, ' ');
                sp = true;
            } else {
                buf_putc(&s, t.p[i]);
                sp = false;
            }
        }
        if (s.n && s.p[s.n - 1] == ' ')
            s.n--;
        w = MAX(w, text_width(fi->st, ly_cased(L, buf_str(&s), b->b.cs), &o));
    }
    buf_free(&t);
    buf_free(&s);
    return w;
}

/**
 * Tell whether a select shows as a list instead of a drop-down menu.
 * @param e (const Element*)
 * @return (bool)
 */
bool ly_is_listbox(const Element* e) {
    return e->tag == T_select && (el_has(e, A_multiple) || int_attr(e, A_size, 1, 10000) > 1);
}

/**
 * Between the padding of a drop-down menu and its text; the arrow is at the end.
 * @param b (const LBox*)
 * @return (Edges)
 */
Edges ly_menu_padding(const LBox* b) {
    if (!b->b.cs->appearance)
        return (Edges){0};
    return ly_rtl(b) ? (Edges){.t = 1, .b = 1, .l = 12, .r = 4}
                     : (Edges){.t = 1, .b = 1, .l = 4, .r = 12};
}

/**
 * Tell whether a select has an option, in a group or not.
 * @param sel (const Element*)
 * @return (bool)
 */
static bool has_option(const Element* sel) {
    for (Node* n = sel->n.first; n; n = node_next(n, &sel->n))
        if (el_is(n, T_option))
            return true;
    return false;
}

/**
 * Return the default content size of a select; a list is as wide as its content.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param e (Element*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
static void select_size(Layout* L, LBox* b, Element* e, f32* w, f32* h) {
    const FontInfo* fi = ly_font(L, b->b.cs);
    if (ly_is_listbox(e)) {
        f32 row = fi->size * 1.2f;
        if (!ly_size_contained(b, false) && has_option(e))
            row = MAX(row, ly_line_height(L, b->b.cs)) + 1;
        *h = (f32)int_attr(e, A_size, 4, 10000) * row;
    } else {
        const Edges in = ly_menu_padding(b);
        *w = (ly_size_contained(b, true) ? 0 : ceilf(option_width(L, b, e))) + in.l + in.r;
        *h = fi->asc + fi->desc + in.t + in.b;
        if (ly_size_contained(b, true))
            *w = def_or(ly_contain_intrinsic(b, true), *w);
    }
    if (ly_size_contained(b, false))
        *h = def_or(ly_contain_intrinsic(b, false), *h);
}

/**
 * Return the default content size of a form control, INDEF where the content decides.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
bool ly_control_size(Layout* L, LBox* b, f32* w, f32* h) {
    *w = *h    = INDEF;
    Element* e = as_el(b->b.node);
    if (!e)
        return false;
    const FontInfo* fi = ly_font(L, b->b.cs);
    f32 line           = ly_line_height(L, b->b.cs);
    if (e->tag == T_textarea) {
        *w = columns_width(L, b->b.cs, int_attr(e, A_cols, 20, 100000), false) +
             (L->classic_sb ? L->sb_size : 0);
        *h = line * (f32)int_attr(e, A_rows, 2, 100000);
    } else if (e->tag == T_select) {
        select_size(L, b, e, w, h);
    } else if (e->tag == T_input) {
        Str t                            = el_get(e, A_type);
        static const char* const boxes[] = {"checkbox", "radio",  "range", "color",  "image",
                                            "hidden",   "submit", "reset", "button", "file"};
        for (size_t i = 0; i < ARRAY_LEN(boxes); i++)
            if (str_ieq(t, str_c(boxes[i]))) {
                const f32 z = b->b.cs->zoom > 0 ? b->b.cs->zoom : 1;
                if (i < 2 && b->b.cs->appearance)
                    *w = *h = 13 * z;
                if (i == 2)
                    *w = 129 * z;
                if (i >= 6)
                    *h = MAX(line, b->content_h);
                if (i == 9)
                    *w = ceilf(34 * fi->zero);
                return i >= 6;
            }
        *w = columns_width(L, b->b.cs, int_attr(e, A_size, 20, 100000), true);

        static const struct {
            const char* t;
            f32 em, px;
        } k[] = {{"date", 7.75f, 14},
                 {"time", 5.25f, 26},
                 {"month", 9.55f, 13},
                 {"week", 8.8f, 14},
                 {"datetime-local", 12.55f, 21}};

        for (size_t i = 0; i < ARRAY_LEN(k); i++)
            if (str_ieq(t, str_c(k[i].t)))
                *w = k[i].em * fi->size + k[i].px;
        *h = line;
    }
    return true;
}
