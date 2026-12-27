#include "engine.h"
#include <math.h>

static const char* const range_names[] = {"cover",          "contain",       "entry", "exit",
                                          "entry-crossing", "exit-crossing", "scroll"};

/**
 * Take the next part of a text off its front, up to a separator that is not in parentheses.
 * @param s (Str*) becomes what is behind the separator
 * @param sep (char)
 * @return (Str)
 */
static Str cut(Str* s, char sep) {
    size_t i  = 0;
    int depth = 0;
    for (; i < s->n && (depth || s->p[i] != sep); i++)
        depth += s->p[i] == '(' ? 1 : s->p[i] == ')' ? -1 : 0;
    const Str part = str_trim(str_sub(*s, 0, i));
    *s             = i < s->n ? str_trim(str_sub(*s, i + 1, s->n)) : (Str){0};
    return part;
}

/**
 * Return an item of a comma-separated list, which repeats when it is too short.
 * @param list (Str)
 * @param i (int)
 * @return (Str)
 */
static Str item(Str list, int i) {
    int n = 0;
    for (Str s = list; s.n; n++)
        cut(&s, ',');
    if (!n)
        return (Str){0};
    Str got = {0};
    for (i %= n; i >= 0; i--)
        got = cut(&list, ',');
    return got;
}

/**
 * Return where a name is in a comma-separated list, or -1.
 * @param list (Str)
 * @param name (Str)
 * @return (int)
 */
static int index_in(Str list, Str name) {
    for (int i = 0; list.n; i++)
        if (str_eq(cut(&list, ','), name))
            return i;
    return -1;
}

/**
 * Return the number of the timeline range a word names, or -1.
 * @param s (Str)
 * @return (int)
 */
int css_range_named(Str s) {
    for (int i = 0; i < (int)ARRAY_LEN(range_names); i++)
        if (str_ieq(s, str_c(range_names[i])))
            return i;
    return -1;
}

/**
 * Return the word for a timeline range.
 * @param range (int)
 * @return (Str)
 */
Str css_range_name(int range) { return str_c(range_names[range]); }

/**
 * Read a computed <length-percentage>.
 * @param s (Str)
 * @param a (Arena*)
 * @param out (ScrollLen*)
 * @return (bool)
 */
static bool read_len(Str s, Arena* a, ScrollLen* out) {
    static const G* g;
    if (!g)
        g = grammar_compile(S("<lp>"));
    *out   = (ScrollLen){0};
    Toks t = {0};
    toks_collect(arena_str(a, s), a, false, &t);
    PS p = {.t = t.p, .n = (int)t.n, .a = a};
    const Val* v;
    const bool ok = grammar_match_all(g, &p, &v);
    if (ok && v->t == VT_CALC)
        out->calc = v->calc;
    else if (ok && v->t == VT_PCT)
        out->share = v->num / 100;
    else if (ok)
        out->px = v->num;
    vec_free(&t);
    return ok;
}

/**
 * Return how long a length is.
 * @param l (const ScrollLen*)
 * @param whole (f64) what percentages are of
 * @return (f64)
 */
static f64 long_as(const ScrollLen* l, f64 whole) {
    f64 v = 0;
    if (!l->calc)
        return l->px + l->share * whole;
    return calc_eval(l->calc, &(CalcEnv){.has_basis = true, .basis = whole}, &v) ? v : 0;
}

/**
 * Read one end of an animation-range.
 * @param s (Str) empty: normal
 * @param end (bool)
 * @param a (Arena*)
 * @return (ScrollPoint)
 */
static ScrollPoint read_point(Str s, bool end, Arena* a) {
    ScrollPoint p = {.at.share = end ? 1 : 0};
    if (!s.n || str_eq(s, S("normal")))
        return p;
    Str rest        = s;
    const int range = css_range_named(cut(&rest, ' '));
    if (range >= 0) {
        p.range = (u8)range;
        s       = rest;
    }
    if (s.n)
        read_len(s, a, &p.at);
    return p;
}

/**
 * Read the insets of a view timeline: one or two of auto and lengths.
 * @param s (Str)
 * @param a (Arena*)
 * @param c (ScrollClock*) gets them; the text stays the caller's
 * @return (void)
 */
static void read_insets(Str s, Arena* a, ScrollClock* c) {
    ScrollLen* out = c->inset;
    c->words       = s;
    out[0] = out[1] = (ScrollLen){.automatic = true};
    for (int i = 0; i < 2 && s.n; i++) {
        const Str one = cut(&s, ' ');
        if (!str_eq(one, S("auto")))
            read_len(one, a, &out[i]);
        else
            out[i] = (ScrollLen){.automatic = true};
        if (!i)
            out[1] = out[0];
    }
}

/**
 * Return the axis a word names, or -1.
 * @param s (Str)
 * @return (int) SCROLL_BLOCK to SCROLL_Y
 */
static int axis_named(Str s) {
    static const char* const names[] = {"block", "inline", "x", "y"};
    for (int i = 0; i < 4; i++)
        if (str_eq(s, str_c(names[i])))
            return i;
    return -1;
}

/**
 * Return one end of the animation-range of an animation, as computed.
 * @param cs (const ComputedStyle*)
 * @param i (int) the number of the animation in it
 * @param end (bool)
 * @return (Str)
 */
Str clock_range_text(const ComputedStyle* cs, int i, bool end) {
    return item(style_text(cs, end ? PROP_animation_range_end : PROP_animation_range_start), i);
}

/**
 * Read one end of a range that script gives.
 * @param s (Str)
 * @param end (bool)
 * @param em (f32)
 * @param a (Arena*)
 * @param out (ScrollPoint*)
 * @return (bool) false: that is none
 */
bool clock_point(Str s, bool end, f32 em, Arena* a, ScrollPoint* out) {
    Str list = s;
    s        = cut(&list, ',');
    if (list.n || !s.n ||
        !css_supports(end ? S("animation-range-end") : S("animation-range-start"), s))
        return false;
    Buf low = {0};
    for (size_t i = 0; i < s.n; i++)
        buf_putc(&low, ch_lower(s.p[i]));
    s            = arena_str(a, buf_str(&low));
    Str rest     = s;
    const Str w  = cut(&rest, ' ');
    const bool r = css_range_named(w) >= 0;
    ScrollLen at;
    f32 px;
    *out = read_point(r ? w : S("normal"), end, a);
    buf_free(&low);
    if ((r && !rest.n) || str_eq(s, S("normal")))
        return true;
    if (css_parse_length(r ? rest : s, em, &px))
        at = (ScrollLen){.px = (f64)px};
    else if (!read_len(r ? rest : s, a, &at))
        return false;
    out->at = at;
    return true;
}

/**
 * Tell whether a text is what view-timeline-inset takes for one timeline.
 * @param text (Str)
 * @return (bool)
 */
bool style_inset_ok(Str text) {
    Arena a = {0};
    ScrollLen one;
    Str list = text;
    cut(&list, ',');
    bool ok = !list.n && css_supports(S("view-timeline-inset"), text);
    for (Str s = text; ok && s.n;) {
        const Str w = cut(&s, ' ');
        ok          = str_ieq(w, S("auto")) || read_len(w, &a, &one);
    }
    arena_free(&a);
    return ok;
}

/**
 * Return the clock of a timeline that script made.
 * @param d (const AnimDriver*)
 * @param a (Arena*) for what the result points to
 * @return (ScrollClock)
 */
ScrollClock clock_from(const AnimDriver* d, Arena* a) {
    ScrollClock c = {.kind     = !d->e     ? CLOCK_NONE
                                 : d->view ? CLOCK_VIEW
                                           : CLOCK_SCROLL,
                     .scroller = d->view ? SCROLLER_NEAREST : SCROLLER_SELF,
                     .axis     = d->axis,
                     .own      = true,
                     .of       = d->e,
                     .to       = read_point((Str){0}, true, a)};
    read_insets(d->inset, a, &c);
    c.words = (Str){0};
    return c;
}

/**
 * Read what drives an animation of a style.
 * @param cs (const ComputedStyle*)
 * @param i (int) the number of the animation in it
 * @param a (Arena*) for what the result points to
 * @return (ScrollClock)
 */
ScrollClock clock_of(const ComputedStyle* cs, int i, Arena* a) {
    const Str s   = item(style_text(cs, PROP_animation_timeline), i);
    ScrollClock c = {.from = read_point(clock_range_text(cs, i, false), false, a),
                     .to   = read_point(clock_range_text(cs, i, true), true, a)};
    if (!s.n || str_eq(s, S("auto")))
        return c;
    const bool view = str_starts(s, S("view("));
    read_insets((Str){0}, a, &c);
    c.kind = view ? CLOCK_VIEW : str_starts(s, S("scroll(")) ? CLOCK_SCROLL : CLOCK_NONE;
    if (str_starts(s, S("--"))) {
        c.kind = CLOCK_NAMED;
        c.name = atom(s);
    }
    if (c.kind != CLOCK_VIEW && c.kind != CLOCK_SCROLL)
        return c;
    const size_t open = (size_t)str_find_ch(s, '(') + 1;
    Str in = str_trim(str_sub(s, open, s.n - 1)), left = in;
    while (left.n) {
        const Str w    = cut(&left, ' ');
        const int axis = axis_named(w);
        if (axis >= 0)
            c.axis = (u8)axis;
        else if (view) {
            Buf b = {0};
            buf_puts(&b, w);
            if (left.n && axis_named(left) < 0) {
                buf_putc(&b, ' ');
                buf_puts(&b, cut(&left, ' '));
            }
            read_insets(arena_str(a, buf_str(&b)), a, &c);
            buf_free(&b);
        } else
            c.scroller = str_eq(w, S("root"))   ? SCROLLER_ROOT
                         : str_eq(w, S("self")) ? SCROLLER_SELF
                                                : SCROLLER_NEAREST;
    }
    return c;
}

/**
 * Tell whether an element declares a timeline, and which.
 * @param e (Element*)
 * @param name (Str)
 * @param a (Arena*)
 * @param c (ScrollClock*) becomes that one
 * @return (bool)
 */
static bool declares(Element* e, Str name, Arena* a, ScrollClock* c) {
    const ComputedStyle* cs = e->style;
    if (!cs)
        return false;
    int i = index_in(style_text(cs, PROP_scroll_timeline_name), name);
    if (i >= 0) {
        c->kind     = CLOCK_SCROLL;
        c->scroller = SCROLLER_SELF;
        c->axis     = (u8)MAX(axis_named(item(style_text(cs, PROP_scroll_timeline_axis), i)), 0);
        return true;
    }
    i = index_in(style_text(cs, PROP_view_timeline_name), name);
    if (i < 0)
        return false;
    c->kind = CLOCK_VIEW;
    c->axis = (u8)MAX(axis_named(item(style_text(cs, PROP_view_timeline_axis), i)), 0);
    read_insets(item(style_text(cs, PROP_view_timeline_inset), i), a, c);
    return true;
}

/**
 * Find the element whose timeline an animation names: itself or one around it, or, where
 * timeline-scope opens a subtree for the name, the last one in there.
 * @param e (Element*)
 * @param a (Arena*)
 * @param c (ScrollClock*) becomes that timeline
 * @return (Element*) or NULL
 */
static Element* find_timeline(Element* e, Arena* a, ScrollClock* c) {
    const Str name = atom_str(c->name);
    for (; e; e = as_el(flat_parent(&e->n))) {
        if (declares(e, name, a, c))
            return e;
        const Str scope = e->style ? style_text(e->style, PROP_timeline_scope) : (Str){0};
        if (!str_eq(scope, S("all")) && index_in(scope, name) < 0)
            continue;
        Element* found = NULL;
        for (Node* n = e->n.first; n; n = node_next(n, &e->n))
            if (is_el(n) && declares((Element*)n, name, a, c))
                found = (Element*)n;
        return found;
    }
    return NULL;
}

typedef struct Look {
    StyleEngine* se;
    TimelineQuery q;
    ScrollSpan s;
} Look;

/**
 * Return the scroll offset at which an edge of a subject that sticks meets one of the view. While
 * it is stuck there, that is the first such offset or the last one.
 * @param l (const Look*)
 * @param at (f64) where they would meet if nothing were sticky
 * @param last (bool)
 * @return (f64)
 */
static f64 meets(const Look* l, f64 at, bool last) {
    const StyleHooks* h = &l->se->hooks;
    if (!l->s.sticky || !h->timeline_shift)
        return at;
    const f64 far = 1e6, near = 0.01;
    f64 lo = at + h->timeline_shift(h->ud, &l->q, -far) - 1,
        hi = at + h->timeline_shift(h->ud, &l->q, far) + 1;
    for (int i = 0; i < 40 && hi - lo > near; i++) {
        const f64 mid  = (lo + hi) / 2;
        const f64 left = at + h->timeline_shift(h->ud, &l->q, mid) - mid;
        if (last ? left > -near : left > near)
            lo = mid;
        else
            hi = mid;
    }
    return at + h->timeline_shift(h->ud, &l->q, (lo + hi) / 2);
}

/**
 * Work out from which scroll offset to which each named range goes.
 * @param l (const Look*)
 * @param c (const ScrollClock*)
 * @param r (ClockReading*)
 * @return (void)
 */
static void name_ranges(const Look* l, const ScrollClock* c, ClockReading* r) {
    const ScrollSpan* s = &l->s;
    if (c->kind == CLOCK_SCROLL) {
        for (size_t i = 0; i < ARRAY_LEN(range_names); i++) {
            r->from[i] = 0;
            r->to[i]   = s->max;
        }
        return;
    }
    f64 in[2];
    for (int i = 0; i < 2; i++)
        in[i] = c->inset[i].automatic ? s->pad[i] : long_as(&c->inset[i], s->port);
    const f64 low = in[0], high = s->port - in[1];

    const f64 at         = s->from;
    const f64 start_high = meets(l, at - high, false),
              end_high = meets(l, at + s->size - high, false), start_low = meets(l, at - low, true),
              end_low = meets(l, at + s->size - low, true);
    const f64 from[]  = {start_high, MIN(end_high, start_low),
                         start_high, MAX(end_high, start_low),
                         start_high, start_low,
                         0},
              to[]    = {end_low,
                         MAX(end_high, start_low),
                         MIN(end_high, start_low),
                         end_low,
                         end_high,
                         end_low,
                         s->max};
    memcpy(r->from, from, sizeof from);
    memcpy(r->to, to, sizeof to);
}

/**
 * Return the scroll offset of a point in a named range.
 * @param r (const ClockReading*)
 * @param p (const ScrollPoint*)
 * @return (f64)
 */
static f64 offset_of(const ClockReading* r, const ScrollPoint* p) {
    return r->from[p->range] + long_as(&p->at, r->to[p->range] - r->from[p->range]);
}

/**
 * Follow a name to its timeline, and one of script to its element.
 * @param e (Element**) the animated one; becomes the scroll container or the subject
 * @param pseudo (int*) PSEUDO_* of it, or -1
 * @param k (ScrollClock*)
 * @param a (Arena*)
 * @return (void)
 */
static void follow(Element** e, int* pseudo, ScrollClock* k, Arena* a) {
    if (k->own)
        *e = k->of;
    else if (k->kind == CLOCK_NAMED)
        *e = find_timeline(*e, a, k);
    else
        return;
    *pseudo = -1;
}

/**
 * Ask layout where everything is.
 * @param se (StyleEngine*)
 * @param e (Element*) or NULL
 * @param pseudo (int)
 * @param k (const ScrollClock*) followed
 * @param l (Look*)
 * @return (bool) false: nothing can be scrolled there
 */
static bool span_of(StyleEngine* se, Element* e, int pseudo, const ScrollClock* k, Look* l) {
    *l = (Look){.se = se,
                .q  = {.e        = e,
                       .pseudo   = pseudo,
                       .scroller = k->scroller,
                       .axis     = k->axis,
                       .view     = k->kind == CLOCK_VIEW}};
    return e && (k->kind == CLOCK_VIEW || k->kind == CLOCK_SCROLL) && se->hooks.timeline &&
           se->hooks.timeline(se->hooks.ud, &l->q, &l->s) && (l->s.max > 0 || l->q.view);
}

/**
 * Say what drives an animation, as script is told.
 * @param se (StyleEngine*)
 * @param e (Element*) the animated one
 * @param pseudo (int)
 * @param c (const ScrollClock*)
 * @param out (AnimDriver*) its text is that of the style
 * @return (bool) false: nothing does
 */
bool clock_driver(StyleEngine* se, Element* e, int pseudo, const ScrollClock* c, AnimDriver* out) {
    Arena a       = {0};
    ScrollClock k = *c;
    Look l;
    follow(&e, &pseudo, &k, &a);
    span_of(se, e, pseudo, &k, &l);
    const bool view = k.kind == CLOCK_VIEW;
    *out = (AnimDriver){.e = view ? e : l.s.source, .view = view, .axis = k.axis, .inset = k.words};
    arena_free(&a);
    return out->e && (view || k.kind == CLOCK_SCROLL);
}

/**
 * Read a timeline that script made.
 * @param se (StyleEngine*)
 * @param d (const AnimDriver*)
 * @return (DriverReading)
 */
DriverReading style_driver_read(StyleEngine* se, const AnimDriver* d) {
    Arena a             = {0};
    const ScrollClock c = clock_from(d, &a);
    ClockReading r      = {0};
    Look l;
    DriverReading out = {.at = NAN};
    if (span_of(se, d->e, -1, &c, &l)) {
        name_ranges(&l, &c, &r);
        out.from = r.from[0];
        out.to   = r.to[0];
        out.at   = out.to > out.from ? (l.s.at - out.from) / (out.to - out.from) : NAN;
    }
    out.source = l.s.source;
    arena_free(&a);
    return out;
}

/**
 * Read how far along an animation is.
 * @param se (StyleEngine*)
 * @param e (Element*) the animated one
 * @param pseudo (int) PSEUDO_*, or -1
 * @param c (const ScrollClock*)
 * @param r (ClockReading*) out; `at` is NAN when nothing drives it
 * @return (void)
 */
void clock_read(StyleEngine* se, Element* e, int pseudo, const ScrollClock* c, ClockReading* r) {
    *r            = (ClockReading){.at = c->kind == CLOCK_NONE ? 0 : NAN};
    Arena a       = {0};
    ScrollClock k = *c;
    Look l;
    follow(&e, &pseudo, &k, &a);
    if (span_of(se, e, pseudo, &k, &l)) {
        name_ranges(&l, &k, r);
        r->start = offset_of(r, &k.from);
        r->end   = offset_of(r, &k.to);

        r->edge = l.s.at <= 0 || l.s.at >= l.s.max ||
                  (!c->own && (l.s.at == r->from[0] || l.s.at == r->to[0]));
        r->at = r->end > r->start   ? (l.s.at - r->start) / (r->end - r->start)
                : l.s.at < r->start ? -1
                                    : 2;
    }
    arena_free(&a);
}

/**
 * Return the offset, from 0 to 1 inside of the animation, of a keyframe that names a range.
 * @param r (const ClockReading*)
 * @param range (int)
 * @param off (f64) in the range
 * @return (f64) NAN: there is none now
 */
f64 clock_key(const ClockReading* r, int range, f64 off) {
    if (isnan(r->at) || r->end <= r->start)
        return NAN;
    const f64 at = r->from[range] + off * (r->to[range] - r->from[range]);
    return (at - r->start) / (r->end - r->start);
}
