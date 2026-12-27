#include "internal.h"
#include "jsdebug.h"

enum {
    SPANS_MAX   = 200000,
    SAMPLES_MAX = 120000,
    FNS_MAX     = 20000,
    DEPTH_MAX   = 64,
    LOOK_MAX    = 20000,
    SEEN_LOG    = 15,
    CELLS       = 64,
    NEAR        = 3
};

#define SAMPLE_GAP 5.0
#define SPAN_LEAST 0.02
#define INPUT_CALM 500.0
#define BURST_GAP 1000.0
#define BURST_MOST 5000.0

typedef struct Seen {
    const Element* e;
    Rect at;
    bool shows;
} Seen;

static struct {
    Browser* b;
    u32 page;
    PageRecord r;
    VEC(RecordSpan) spans;
    VEC(RecordFn) fns;
    VEC(RecordSample) samples;
    Map by_name;
    u32 open[DEPTH_MAX];
    u32 now;
    u32 run;
    u32 doc;
    Seen *seen, *before;
    f64 largest, input, answered, burst, burst_from, burst_last;
    Point scroll;
} g;

/**
 * A section begins.
 * @param k (ProfKind)
 * @param depth (int)
 * @return (void)
 */
void record_enter(ProfKind k, int depth) {
    g.run = 0;
    if (depth >= DEPTH_MAX || k == PROF_WAIT)
        return;
    g.open[depth] = 0;
    if (g.spans.n >= SPANS_MAX) {
        g.r.cut = true;
        return;
    }
    vec_push(&g.spans, (RecordSpan){.kind = prof_name(k), .depth = depth, .from = now_ms()});
    g.open[depth] = (u32)g.spans.n;
}

static void look(void);

/**
 * The section at a depth is over. One that took no time is forgotten, unless others are in it.
 * @param depth (int)
 * @return (void)
 */
void record_leave(int depth) {
    g.run = 0;
    if (depth >= DEPTH_MAX || !g.open[depth])
        return;
    const u32 at      = g.open[depth] - 1;
    RecordSpan* s     = &g.spans.p[at];
    s->to             = now_ms();
    g.open[depth]     = 0;
    const bool paints = s->kind == prof_name(PROF_PAINT);
    if (s->to - s->from < SPAN_LEAST && at + 1 == g.spans.n)
        g.spans.n--;
    if (paints && !depth)
        look();
}

/**
 * Go one call further into the tree of functions.
 * @param ud (void*) unused
 * @param name (Str)
 * @param url (Str)
 * @param line (int)
 * @param col (int)
 * @return (void)
 */
static void deeper(void* ud, Str name, Str url, int line, int col) {
    Buf key = {0};
    UNUSED(ud);
    buf_printf(&key, "%u:%d:%d:" STR_FMT, g.now, line, col, STR_ARG(str_cut(url, 200)));
    uintptr_t at = (uintptr_t)map_get(&g.by_name, buf_str(&key));
    if (!at && g.fns.n < FNS_MAX) {
        vec_push(&g.fns, (RecordFn){.name   = str_dupz(str_cut(name, 200)),
                                    .url    = str_dupz(str_cut(url, 1000)),
                                    .line   = line,
                                    .col    = col,
                                    .caller = g.now});
        at = g.fns.n;
        map_set(&g.by_name, buf_str(&key), (void*)at);
    }
    g.r.cut |= !at;
    g.now = at ? (u32)at : g.now;
    buf_free(&key);
}

/**
 * A script runs outside of the sections that are about scripts, as listeners of clicks and what
 * waits for the network do: make a span of the samples.
 * @param depth (int) in how many sections it is
 * @param now (f64)
 * @return (void)
 */
static void script_runs(int depth, f64 now) {
    RecordSpan* s = g.run ? &g.spans.p[g.run - 1] : NULL;
    if (s && now - s->to < SAMPLE_GAP) {
        s->to = now;
        return;
    }
    if (g.spans.n >= SPANS_MAX)
        return;
    const f64 before = g.spans.n ? MAX(vec_last(&g.spans).to, vec_last(&g.spans).from) : 0;
    vec_push(&g.spans, (RecordSpan){.kind  = prof_name(PROF_SCRIPT),
                                    .depth = depth,
                                    .from  = MAX(now - 1, before),
                                    .to    = now});
    g.run = (u32)g.spans.n;
}

/**
 * Note which functions are at work.
 * @param rt (JSRuntime*)
 * @param in (ProfKind) the section they are in
 * @param depth (int) in how many sections
 * @return (void)
 */
void record_sample(JSRuntime* rt, ProfKind in, int depth) {
    if (g.samples.n >= SAMPLES_MAX) {
        g.r.cut = true;
        return;
    }
    if (in != PROF_SCRIPT && in != PROF_OBSERVERS)
        script_runs(depth, now_ms());
    g.now = 0;
    js_debug_stack(rt, deeper, NULL);
    vec_push(&g.samples, (RecordSample){now_ms(), g.now});
}

/**
 * Return the place where an element is remembered.
 * @param all_of (Seen*) a frame
 * @param e (const Element*)
 * @return (Seen*) empty when it is not there
 */
static Seen* seen_of(Seen* all_of, const Element* e) {
    const u32 all = 1u << SEEN_LOG;
    u32 i         = (u32)(((u64)(uintptr_t)e >> 4) * 0x9E3779B97F4A7C15ull >> (64 - SEEN_LOG));
    while (all_of[i].e && all_of[i].e != e)
        i = (i + 1) & (all - 1);
    return &all_of[i];
}

/**
 * Return the part of a rectangle that is in the view.
 * @param r (Rect)
 * @param w (f32)
 * @param h (f32)
 * @return (Rect)
 */
static Rect in_sight(Rect r, f32 w, f32 h) {
    const f32 x = MAX(r.x, 0), y = MAX(r.y, 0);
    return (Rect){x, y, MAX(0, MIN(r.x + r.w, w) - x), MAX(0, MIN(r.y + r.h, h) - y)};
}

/**
 * Mark the cells of the view that a rectangle covers.
 * @param cells (u64*) CELLS rows
 * @param r (Rect) in the view
 * @param w (f32)
 * @param h (f32)
 * @return (void)
 */
static void cover(u64* cells, Rect r, f32 w, f32 h) {
    r = in_sight(r, w, h);
    if (r.w <= 0 || r.h <= 0)
        return;
    const int left = (int)(r.x / w * CELLS), right = MIN((int)((r.x + r.w) / w * CELLS), CELLS - 1),
              top = (int)(r.y / h * CELLS), bottom = MIN((int)((r.y + r.h) / h * CELLS), CELLS - 1);
    for (int y = top; y <= bottom; y++)
        for (int x = left; x <= right; x++)
            cells[y] |= (u64)1 << x;
}

/**
 * Tell whether an element shows a picture that is there, or text of its own.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
static bool shows(View* v, Element* e) {
    if (el_is(&e->n, T_img))
        return img_there(v, e);
    for (Node* n = e->n.first; n; n = n->next)
        if (is_text(n) && str_trim(buf_str(&as_text(n)->data)).n)
            return true;
    return false;
}

/**
 * Add a line of text to the area that a text covers.
 * @param ud (void*) Rect
 * @param r (Rect)
 * @return (void)
 */
static void add_line(void* ud, Rect r) {
    Rect* all = ud;
    *all      = rect_empty(*all) ? r : rect_union(*all, r);
}

/**
 * Return how much of the view the text of an element covers, whose box may be a lot wider.
 * @param v (const View*)
 * @param e (const Element*)
 * @param size (Point) of the view
 * @return (f64)
 */
static f64 text_area(const View* v, const Element* e, Point size) {
    Rect all = {0};
    for (Node* n = e->n.first; n; n = n->next)
        if (is_text(n))
            text_range_rects(v->l, as_text(n), 0, (u32)as_text(n)->data.n, add_line, &all);
    all.x -= v->sx;
    all.y -= v->sy;
    all = in_sight(all, size.x, size.y);
    return (f64)all.w * all.h;
}

/**
 * Add a jump to the burst it belongs to.
 * @param score (f64)
 * @param now (f64)
 * @return (void)
 */
static void jumped(f64 score, f64 now) {
    if (now - g.burst_last > BURST_GAP || now - g.burst_from > BURST_MOST) {
        g.burst      = 0;
        g.burst_from = now;
    }
    g.burst += score;
    g.burst_last = now;
    g.r.shift    = MAX(g.r.shift, g.burst);
}

/**
 * Write the name of an element: "img#logo.big".
 * @param e (Element*)
 * @param out (char**) freed before
 * @return (void)
 */
static void name_of(Element* e, char** out) {
    Buf b          = {0};
    const Attr *id = el_attr(e, A_id), *class = el_attr(e, A_class);
    buf_puts(&b, atom_str(e->tag));
    if (id)
        buf_printf(&b, "#" STR_FMT, STR_ARG(str_cut(id->value, 60)));
    else if (class)
        buf_printf(&b, "." STR_FMT, STR_ARG(str_cut(class->value, 60)));
    free(*out);
    *out = str_dupz(buf_str(&b));
    buf_free(&b);
}

/**
 * Look at one element: has it jumped, and is it the largest thing so far?
 * @param v (View*)
 * @param e (Element*) with a box
 * @param cells (u64*) what moved covers these
 * @param size (Point) of the view
 * @param now (f64)
 * @return (f32) how far it jumped, or 0
 */
static f32 look_at(View* v, Element* e, u64* cells, Point size, f64 now) {
    Rect at = box_page_rect(box_of(&e->n), false);
    at.x -= v->sx;
    at.y -= v->sy;
    const Seen* s  = seen_of(g.before, e);
    const bool old = s->e != NULL;
    const Rect was = s->at, sight = in_sight(at, size.x, size.y);
    const f32 dx = fabsf(at.x - was.x), dy = fabsf(at.y - was.y);
    const f32 sx       = fabsf(at.x + v->sx - was.x - g.scroll.x),
              sy       = fabsf(at.y + v->sy - was.y - g.scroll.y);
    const bool content = shows(v, e);
    f32 far            = 0;
    if (old && MAX(dx, dy) >= NEAR && MAX(sx, sy) >= NEAR && at.w > 0 && was.w > 0) {
        const Rect before = in_sight(was, size.x, size.y);
        if (sight.w * sight.h > 0 || before.w * before.h > 0) {
            cover(cells, was, size.x, size.y);
            cover(cells, at, size.x, size.y);
            far = MAX(MIN(dx, sx), MIN(dy, sy));
        }
    }
    f64 area = (f64)sight.w * sight.h;
    if (content && !(old && s->shows) && area > g.largest && !g.input && !el_is(&e->n, T_img))
        area = text_area(v, e, size);
    if (content && !(old && s->shows) && area > g.largest && !g.input) {
        g.largest   = area;
        g.r.largest = now;
        name_of(e, &g.r.largest_name);
    }
    *seen_of(g.seen, e) = (Seen){e, at, content};
    return far;
}

/**
 * The document is another one: begin anew with what is seen.
 * @param v (const View*)
 * @return (void)
 */
static void begin_document(const View* v) {
    memset(g.seen, 0, sizeof *g.seen << SEEN_LOG);
    free(g.r.largest_name);
    g.r.largest_name = NULL;
    g.r.largest = g.r.shift = g.r.reply = 0;
    g.r.document                        = v->t0;
    g.doc                               = v->id;
    g.largest = g.input = g.answered = g.burst = 0;
    g.burst_from = g.burst_last = -INFINITY;
}

/**
 * A frame has been painted: see what is new in it.
 * @return (void)
 */
static void look(void) {
    Page* p = browser_page(g.b, g.page);
    View* v = p ? p->v : NULL;
    if (!live(v) || v->initial || !layout_root(v->l) || p->hidden)
        return;
    const f64 now = now_ms();
    if (g.doc != page_document_id(p))
        begin_document(v);
    if (v->activation > g.answered && v->activation > g.r.from) {
        g.input = g.answered = v->activation;
        g.r.reply            = MAX(g.r.reply, now - v->activation);
    }
    u64 cells[CELLS] = {0};
    Point size;
    f32 far = 0;
    int n   = 0;
    page_view_size(p, &size.x, &size.y);
    Seen* const old = g.before;
    g.before        = g.seen;
    g.seen          = old;
    memset(g.seen, 0, sizeof *g.seen << SEEN_LOG);
    for (Node* e = v->doc->n.first; e && n < LOOK_MAX && size.x > 0 && size.y > 0;
         e       = node_next(e, NULL))
        if (is_el(e) && box_of(e)) {
            far = MAX(far, look_at(v, as_el(e), cells, size, now));
            n++;
        }
    g.scroll = (Point){v->sx, v->sy};
    if (far <= 0 || (g.input && now - g.input < INPUT_CALM))
        return;
    int covered = 0;
    for (int i = 0; i < CELLS; i++)
        covered += __builtin_popcountll(cells[i]);
    jumped((f64)covered / (CELLS * CELLS) * MIN(far / MAX(size.x, size.y), 1), now);
}

/**
 * Forget a recording.
 * @return (void)
 */
static void forget(void) {
    for (size_t i = 0; i < g.fns.n; i++) {
        free(g.fns.p[i].name);
        free(g.fns.p[i].url);
    }
    vec_free(&g.fns);
    vec_free(&g.spans);
    vec_free(&g.samples);
    map_free(&g.by_name);
    free(g.seen);
    free(g.before);
    free(g.r.largest_name);
    memset(&g, 0, sizeof g);
}

/**
 * Begin to record what the process of a page does.
 * @param p (Page*) of a tab
 * @return (bool) false: something is recorded already
 */
bool page_profile(Page* p) {
    if (g.b || prof_scripts())
        return false;
    g.b      = p->b;
    g.page   = p->serial;
    g.seen   = xcalloc(1u << SEEN_LOG, sizeof *g.seen);
    g.before = xcalloc(1u << SEEN_LOG, sizeof *g.before);
    g.r.from = now_ms();
    prof_record(true);
    prof_script_start(p->b->rt);
    return true;
}

/**
 * Look at another page from now on, as that has taken the place of the one before.
 * @param p (const Page*) of the same process
 * @return (void)
 */
void page_profile_follow(const Page* p) {
    if (g.b == p->b)
        g.page = p->serial;
}

/**
 * End the recording.
 * @param fn (void (*)(void* ud, const PageRecord* r)) gets it before it is forgotten, or NULL
 * @param ud (void*)
 * @return (bool) false: there was none
 */
bool page_profile_end(void (*fn)(void* ud, const PageRecord* r), void* ud) {
    if (!g.b)
        return false;
    prof_record(false);
    prof_script_stop();
    g.r.to = now_ms();
    for (size_t i = 0; i < g.spans.n; i++)
        if (!g.spans.p[i].to)
            g.spans.p[i].to = g.r.to;
    g.r.spans    = g.spans.p;
    g.r.nspans   = g.spans.n;
    g.r.fns      = g.fns.p;
    g.r.nfns     = g.fns.n;
    g.r.samples  = g.samples.p;
    g.r.nsamples = g.samples.n;
    if (fn)
        fn(ud, &g.r);
    forget();
    return true;
}
