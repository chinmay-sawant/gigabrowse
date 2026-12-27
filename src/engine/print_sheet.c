#include "css_props.h"
#include "print.h"

enum { DEFAULT_MARGIN = 48, SMALL_MARGIN = 24, LEAST_MARGIN = 28 };

/**
 * Work out the size of a sheet: that of the page rules, or that of the paper.
 * @param set (const PrintSetup*)
 * @param s (PrintSheet*)
 * @return (void)
 */
static void sheet_size(const PrintSetup* set, PrintSheet* s) {
    s->w = set->landscape ? MAX(set->w, set->h) : set->w;
    s->h = set->landscape ? MIN(set->w, set->h) : set->h;
    if (s->st.w > 0 && s->st.h > 0) {
        s->w = s->st.w;
        s->h = s->st.h;
    } else if (s->st.lies) {
        const f32 a = MIN(s->w, s->h), b = MAX(s->w, s->h);
        s->w = s->st.lies == PAGE_LANDSCAPE ? b : a;
        s->h = s->st.lies == PAGE_LANDSCAPE ? a : b;
    }
}

/**
 * Work out one margin of a sheet.
 * @param pr (const struct Print*)
 * @param s (const PrintSheet*)
 * @param k (int) SIDE_*
 * @return (f32)
 */
static f32 margin_of(const struct Print* pr, const PrintSheet* s, int k) {
    switch (pr->set.margins) {
    case PRINT_MARGINS_NONE:
        return 0;
    case PRINT_MARGINS_SMALL:
        return SMALL_MARGIN;
    case PRINT_MARGINS_OWN:
        return MAX(pr->set.margin[k], 0);
    default:
        if (!s->st.cs || !(s->st.margins >> k & 1))
            return DEFAULT_MARGIN;
        return len_resolve(s->st.cs->margin[k], k & 1 ? s->w : s->h);
    }
}

/**
 * Fit the page area on an axis: a size the rules give it is kept, and the margins that are auto
 * share the rest.
 * @param s (const PrintSheet*)
 * @param size (Len)
 * @param k (int) SIDE_* of the near margin
 * @param from (f32*) near edge of the border box
 * @param len (f32*) its size
 * @param around (f32) borders and padding
 * @return (void)
 */
static void fit_axis(const PrintSheet* s, Len size, int k, f32* from, f32* len, f32 around) {
    const f32 all = k == SIDE_LEFT ? s->w : s->h;
    if (size.kind != LEN_PX && size.kind != LEN_PCT)
        return;
    const int far     = k == SIDE_LEFT ? SIDE_RIGHT : SIDE_BOTTOM;
    const f32 want    = len_resolve(size, all) + (s->st.cs->box_sizing ? 0 : around);
    const bool near_a = s->st.margins >> k & 1 && s->st.cs->margin[k].kind == LEN_AUTO,
               far_a  = s->st.margins >> far & 1 && s->st.cs->margin[far].kind == LEN_AUTO;
    const f32 rest    = *len - want;
    *from += near_a && far_a ? rest / 2 : near_a ? rest : 0;
    *len = want;
}

/**
 * Work out where the borders of a page and the document go.
 * @param pr (const struct Print*)
 * @param s (PrintSheet*)
 * @return (void)
 */
static void sheet_boxes(const struct Print* pr, PrintSheet* s) {
    f32 m[4], in[4] = {0};
    for (int k = 0; k < 4; k++)
        m[k] = margin_of(pr, s, k);
    const ComputedStyle* cs = s->st.cs;
    for (int k = 0; cs && k < 4; k++)
        in[k] = cs->border_w[k] + MAX(len_resolve(cs->padding[k], k & 1 ? s->w : s->h), 0);
    s->box = (Rect){m[3], m[0], s->w - m[1] - m[3], s->h - m[0] - m[2]};
    if (cs && pr->set.margins == PRINT_MARGINS_DEFAULT) {
        fit_axis(s, cs->width, SIDE_LEFT, &s->box.x, &s->box.w, in[1] + in[3]);
        fit_axis(s, cs->height, SIDE_TOP, &s->box.y, &s->box.h, in[0] + in[2]);
    }
    s->area   = (Rect){s->box.x + in[3], s->box.y + in[0], s->box.w - in[1] - in[3],
                       s->box.h - in[0] - in[2]};
    s->area.w = MAX(s->area.w, 8);
    s->area.h = MAX(s->area.h, 8);
}

/**
 * Return a sheet, working it out when it is new or has become another kind of page.
 * @param pr (struct Print*)
 * @param i (int)
 * @param name (Atom) of the page property, 0: none
 * @param blank (bool)
 * @return (PrintSheet*) borrowed, until the next call
 */
PrintSheet* print_sheet(struct Print* pr, int i, Atom name, bool blank) {
    while ((int)pr->sheets.n <= i)
        vec_push(&pr->sheets, (PrintSheet){0});
    PrintSheet* s = &pr->sheets.p[i];
    if (s->known && s->name == name && s->blank == blank)
        return s;
    style_page_free(&s->st);
    const Element* html = doc_element(pr->v->doc);
    const bool rtl      = html && html->style && ((const ComputedStyle*)html->style)->direction;
    const PageQuery q   = {.name = name, .first = i == 0, .left = (i & 1) != rtl, .blank = blank};
    *s                  = (PrintSheet){.known = true, .blank = blank, .name = name};
    style_page(pr->v->se, &q, &s->st);
    sheet_size(&pr->set, s);
    sheet_boxes(pr, s);
    return s;
}

/**
 * Free all sheets.
 * @param pr (struct Print*)
 * @return (void)
 */
void print_sheets_free(struct Print* pr) {
    for (size_t i = 0; i < pr->sheets.n; i++)
        style_page_free(&pr->sheets.p[i].st);
    vec_free(&pr->sheets);
    arena_free(&pr->mem);
}

typedef VEC(CounterOp) Counters;

/**
 * Apply the counter operations of a style: counters without scopes, as pages have them.
 * @param to (Counters*)
 * @param cs (const ComputedStyle*)
 * @param sheet (bool) it is that of a page: `page` goes up by one unless it says otherwise
 * @return (void)
 */
static void count_on(Counters* to, const ComputedStyle* cs, bool sheet) {
    const CounterOp one = {.name = ATOM("page"), .v = 1};

    const struct {
        const CounterOp* op;
        int n;
        bool add;
    } part[3] = {{cs->cnt_reset, cs->ncnt_reset, false},
                 {cs->cnt_inc, cs->ncnt_inc, true},
                 {cs->cnt_set, cs->ncnt_set, false}};

    for (int i = 0; i < cs->ncnt_inc; i++)
        sheet = sheet && cs->cnt_inc[i].name != one.name;
    for (int k = 0; k < 3; k++)
        for (int i = k == 1 && sheet ? -1 : 0; i < part[k].n; i++) {
            const CounterOp* op = i < 0 ? &one : &part[k].op[i];
            size_t at           = 0;
            while (at < to->n && to->p[at].name != op->name)
                at++;
            if (at == to->n)
                vec_push(to, ((CounterOp){.name = op->name}));
            to->p[at].v = CLAMP((part[k].add ? to->p[at].v : 0) + op->v, -1000000, 1000000);
        }
}

/**
 * Keep the counters of a sheet or a box.
 * @param pr (struct Print*)
 * @param from (const Counters*)
 * @return (const CounterOp*)
 */
static const CounterOp* keep_counts(struct Print* pr, const Counters* from) {
    CounterOp* out = arena_alloc(&pr->mem, (from->n + 1) * sizeof *out);
    memcpy(out, from->p, from->n * sizeof *out);
    return out;
}

/**
 * Number the sheets, and work out all other counters of the page rules. They go on from where the
 * root element left them.
 * @param pr (struct Print*)
 * @param n (int)
 * @return (void)
 */
void print_count(struct Print* pr, int n) {
    const Element* html = doc_element(pr->v->doc);
    Counters now        = {0};
    vec_push(&now, ((CounterOp){.name = ATOM("page")}));
    if (html && html->style)
        count_on(&now, html->style, false);
    arena_free(&pr->mem);
    for (int i = 0; i < n && i < (int)pr->sheets.n; i++) {
        PrintSheet* s = &pr->sheets.p[i];
        if (s->st.cs)
            count_on(&now, s->st.cs, true);
        s->page = now.p[0].v;
        vec_push(&now, ((CounterOp){.name = ATOM("pages"), .v = n}));
        s->pages  = n;
        s->ncount = (int)now.n;
        s->count  = keep_counts(pr, &now);
        now.n--;
    }
    vec_free(&now);
}

typedef struct Desk {
    struct Print* pr;
    const PrintSheet* s;
    Document* d;
    Element* root;
    Layout* l;
    Arena mem;
} Desk;

/**
 * Return a length in pixels.
 * @param v (f32)
 * @return (Len)
 */
static Len px(f32 v) { return (Len){.kind = LEN_PX, .v = v}; }

/**
 * Give a style a place of its own on the sheet.
 * @param cs (ComputedStyle*)
 * @param r (Rect) its border box
 * @return (void)
 */
static void put_at(ComputedStyle* cs, Rect r) {
    cs->position   = POS_ABSOLUTE;
    cs->display    = DISP_BLOCK;
    cs->box_sizing = 1;
    cs->inset[0]   = px(r.y);
    cs->inset[1]   = (Len){.kind = LEN_AUTO};
    cs->inset[2]   = (Len){.kind = LEN_AUTO};
    cs->inset[3]   = px(r.x);
    cs->width      = px(MAX(r.w, 0));
    cs->height     = px(MAX(r.h, 0));
    for (int k = 0; k < 4; k++)
        cs->margin[k] = px(0);
}

/**
 * Add a div with a style to the sheet.
 * @param k (Desk*)
 * @param cs (ComputedStyle*) the caller's reference is taken
 * @return (Element*)
 */
static Element* add_div(Desk* k, ComputedStyle* cs) {
    Element* e = el_new(k->d, NS_HTML, T_div);
    e->style   = cs;
    node_append(&k->root->n, &e->n);
    return e;
}

/**
 * Begin the document of a sheet: its root has the background of the page.
 * @param pr (struct Print*)
 * @param s (const PrintSheet*)
 * @return (Desk) end it with desk_free()
 */
static Desk desk_new(struct Print* pr, const PrintSheet* s) {
    StyleEngine* se = pr->v->se;
    Desk k          = {.pr = pr, .s = s, .d = doc_new(true)};
    k.root          = el_new(k.d, NS_HTML, T_html);
    node_append(&k.d->n, &k.root->n);
    ComputedStyle *cs = style_blank(se, s->st.cs), *pg = s->st.cs;
    cs->display = DISP_BLOCK;
    if (pg) {
        cs->bg_color           = pg->bg_color;
        cs->bg                 = pg->bg;
        cs->nbg                = pg->nbg;
        cs->print_color_adjust = pg->print_color_adjust;
        cs->height             = px(s->h);
    }
    k.root->style = cs;
    return k;
}

/**
 * Lay the document of a sheet out.
 * @param k (Desk*)
 * @return (void)
 */
static void desk_layout(Desk* k) {
    if (k->l)
        layout_free(k->l);
    k->l = layout_new(k->d, k->pr->v->se, k->pr->v->fs, NULL);
    layout_set_viewport(k->l, k->s->w, k->s->h, false);
    layout_update(k->l);
    fonts_scan_all(k->pr->v, k->l);
}

/**
 * Free the document of a sheet.
 * @param k (Desk*)
 * @return (void)
 */
static void desk_free(Desk* k) {
    if (k->l)
        layout_free(k->l);
    for (Node* n = &k->root->n; n; n = node_next(n, &k->root->n)) {
        Element* e = (Element*)n;
        if (n->type != NODE_ELEMENT)
            continue;
        if (e->pseudo_style[PSEUDO_BEFORE])
            style_unref(e->pseudo_style[PSEUDO_BEFORE]);
        style_unref(e->style);
        e->style = e->pseudo_style[PSEUDO_BEFORE] = NULL;
    }
    doc_free(k->d);
    arena_free(&k->mem);
}

/**
 * Give an element generated content.
 * @param k (Desk*)
 * @param e (Element*)
 * @param c (Content) it stays the caller's
 * @return (void)
 */
static void fill(Desk* k, Element* e, Content c) {
    ComputedStyle* cs              = style_blank(k->pr->v->se, e->style);
    cs->display                    = DISP_INLINE;
    cs->content                    = c;
    e->pseudo_style[PSEUDO_BEFORE] = cs;
}

/**
 * Give a margin box the counters of its page, changed as its own rules say.
 * @param pr (struct Print*)
 * @param s (const PrintSheet*)
 * @param of (const ComputedStyle*) the style the rules give it
 * @param cs (ComputedStyle*) the one it is laid out with
 * @return (void)
 */
static void count_box(struct Print* pr, const PrintSheet* s, const ComputedStyle* of,
                      ComputedStyle* cs) {
    Counters now = {0};
    for (int i = 0; i < s->ncount; i++)
        vec_push(&now, s->count[i]);
    count_on(&now, of, false);
    cs->cnt_reset  = keep_counts(pr, &now);
    cs->ncnt_reset = (int)now.n;
    vec_free(&now);
}

static const struct Edge {
    u8 box[3], side;
} edges[4] = {{{1, 2, 3}, SIDE_TOP},
              {{5, 6, 7}, SIDE_RIGHT},
              {{11, 10, 9}, SIDE_BOTTOM},
              {{15, 14, 13}, SIDE_LEFT}};

/**
 * Return where the boxes of a kind can go: a corner, or a whole edge.
 * @param s (const PrintSheet*)
 * @param b (int)
 * @return (Rect)
 */
static Rect room_of(const PrintSheet* s, int b) {
    const f32 x[4] = {0, s->box.x, s->box.x + s->box.w, s->w},
              y[4] = {0, s->box.y, s->box.y + s->box.h, s->h};
    int col = 1, row = 1;
    if (b <= 4)
        row = 0;
    else if (b >= 8 && b <= 12)
        row = 2;
    if (b == 0 || b >= 12)
        col = 0;
    else if (b >= 4 && b <= 8)
        col = 2;
    return (Rect){x[col], y[row], x[col + 1] - x[col], y[row + 1] - y[row]};
}

typedef struct Want {
    bool there, given;
    f32 least, most, size;
} Want;

/**
 * Share the room on an edge between two boxes by what is in them.
 * @param a (Want*)
 * @param b (Want*)
 * @param room (f32)
 * @return (void)
 */
static void share(Want* a, Want* b, f32 room) {
    Want* w[2] = {a, b};
    for (int i = 0; i < 2; i++)
        if (w[i]->given || !w[i]->there) {
            w[i]->size = w[i]->there ? w[i]->most : 0;
            if (!w[!i]->given)
                w[!i]->size = MAX(room - w[i]->size, 0);
            return;
        }
    const f32 most = a->most + b->most, least = a->least + b->least;
    f32 base[2] = {a->most, b->most}, part[2] = {a->most, b->most}, rest = room - most;
    if (most > room) {
        for (int i = 0; i < 2; i++) {
            base[i] = w[i]->least;
            part[i] = least < room ? w[i]->most - w[i]->least : w[i]->least;
        }
        rest = room - least;
    }
    const f32 parts = part[0] + part[1];
    for (int i = 0; i < 2; i++)
        w[i]->size = MAX(base[i] + (parts > 0 ? rest * part[i] / parts : rest / 2), 0);
}

/**
 * Divide an edge between its three boxes: the middle one stays in the middle.
 * @param w (Want[3]) three
 * @param room (f32)
 * @return (void)
 */
static void divide(Want w[3], f32 room) {
    if (!w[1].there) {
        share(&w[0], &w[2], room);
        return;
    }
    if (w[1].most <= 0 && w[0].most <= 0 && w[2].most <= 0 && w[0].there && w[2].there) {
        w[0].size = w[1].size = w[2].size = room / 3;
        return;
    }
    Want sides = {.there = true,
                  .given = (w[0].given || !w[0].there) && (w[2].given || !w[2].there),
                  .least = 2 * MAX(w[0].least, w[2].least),
                  .most  = 2 * MAX(w[0].most, w[2].most)};
    if (!w[0].there && !w[2].there)
        w[1].size = w[1].given ? w[1].most : room;
    else
        share(&w[1], &sides, room);
    for (int i = 0; i < 3; i += 2)
        w[i].size = w[i].given ? w[i].most : MAX((room - w[1].size) / 2, 0);
}

/**
 * Work out where a margin box is between its margins, along or across its edge.
 * @param cs (const ComputedStyle*)
 * @param k (int) SIDE_* of the near one
 * @param room (f32)
 * @param size (f32) of the border box, < 0: it takes what the margins leave
 * @param end (bool) margins and size do not add up: it stays at the far end, close to the page
 * @param from (f32*) moved by the near margin
 * @return (f32) the border box
 */
static f32 inside(const ComputedStyle* cs, int k, f32 room, f32 size, bool end, f32* from) {
    const Len near_m = cs->margin[k], far_m = cs->margin[k == SIDE_LEFT ? SIDE_RIGHT : SIDE_BOTTOM];
    const f32 a = len_resolve(near_m, room), b = len_resolve(far_m, room);
    if (size < 0)
        size = room - a - b;
    const f32 rest = room - a - b - size;
    if (near_m.kind == LEN_AUTO && far_m.kind == LEN_AUTO && rest > 0)
        *from += rest / 2;
    else if (near_m.kind == LEN_AUTO || (end && far_m.kind != LEN_AUTO))
        *from += rest;
    *from += a;
    return MAX(size, 0);
}

/**
 * Return the size a margin box's rules give it along an axis, < 0: none.
 * @param cs (const ComputedStyle*)
 * @param tall (bool)
 * @param room (f32)
 * @return (f32) of the border box
 */
static f32 given(const ComputedStyle* cs, bool tall, f32 room) {
    const Len l = tall ? cs->height : cs->width;
    if (l.kind != LEN_PX && l.kind != LEN_PCT && l.kind != LEN_CALC)
        return -1;
    f32 v       = len_resolve(l, room);
    const int k = tall ? SIDE_TOP : SIDE_LEFT;
    for (int i = 0; !cs->box_sizing && i < 4; i++)
        if ((i & 1) == (k & 1))
            v += cs->border_w[i] + len_resolve(cs->padding[i], room);
    return v;
}

/**
 * Lay the boxes of an edge out by themselves to learn how much room their content takes.
 * @param pr (struct Print*)
 * @param s (const PrintSheet*)
 * @param e (const struct Edge*)
 * @param min (bool) as little as they can, else as much as they like
 * @param out (f32[3]) three
 * @return (void)
 */
static void measure(struct Print* pr, const PrintSheet* s, const struct Edge* e, bool min,
                    f32 out[3]) {
    Desk k             = desk_new(pr, s);
    const bool upright = e->side & 1;
    Element* el[3]     = {0};
    for (int i = 0; i < 3; i++) {
        ComputedStyle* of = s->st.boxes[e->box[i]];
        if (!of)
            continue;
        ComputedStyle* cs = style_blank(pr->v->se, of);
        put_at(cs, (Rect){0, 0, s->w, s->h});
        cs->width  = upright ? px(room_of(s, e->box[i]).w)
                             : (Len){.kind = min ? LEN_MIN_CONTENT : LEN_MAX_CONTENT};
        cs->height = (Len){.kind = LEN_AUTO};
        for (int j = 0; j < 4; j++) {
            cs->padding[j]  = of->padding[j];
            cs->border_w[j] = of->border_w[j];
        }
        count_box(pr, s, of, cs);
        el[i] = add_div(&k, cs);
        fill(&k, el[i], of->content);
    }
    desk_layout(&k);
    for (int i = 0; i < 3; i++) {
        const Box* b = el[i] ? box_of(&el[i]->n) : NULL;
        out[i]       = b ? (upright ? b->h : b->w) : 0;
    }
    desk_free(&k);
}

/**
 * Work out the places of the boxes along an edge.
 * @param pr (struct Print*)
 * @param s (const PrintSheet*)
 * @param e (const struct Edge*)
 * @param at (Rect[PAGE_BOXES]) of all boxes
 * @return (void)
 */
static void place_edge(struct Print* pr, const PrintSheet* s, const struct Edge* e,
                       Rect at[PAGE_BOXES]) {
    const bool upright = e->side & 1;
    const Rect room    = room_of(s, e->box[0]);
    const f32 all      = upright ? room.h : room.w;
    const int near_k   = upright ? SIDE_TOP : SIDE_LEFT;
    Want w[3]          = {0};
    f32 least[3], most[3];
    int n = 0;
    for (int i = 0; i < 3; i++)
        n += s->st.boxes[e->box[i]] != NULL;
    if (!n)
        return;
    measure(pr, s, e, false, most);
    memcpy(least, most, sizeof least);
    if (!upright && most[0] + most[1] + most[2] > all / 2)
        measure(pr, s, e, true, least);
    for (int i = 0; i < 3; i++) {
        const ComputedStyle* cs = s->st.boxes[e->box[i]];
        if (!cs)
            continue;
        const f32 own = given(cs, upright, all),
                  around =
                      len_resolve(cs->margin[near_k], all) +
                      len_resolve(cs->margin[near_k == SIDE_LEFT ? SIDE_RIGHT : SIDE_BOTTOM], all);
        w[i] = (Want){.there = true,
                      .given = own >= 0,
                      .least = (own >= 0 ? own : least[i]) + around,
                      .most  = (own >= 0 ? own : most[i]) + around};
    }
    divide(w, all);
    const f32 start[3] = {0, (all - w[1].size) / 2, all - w[2].size};
    for (int i = 0; i < 3; i++)
        at[e->box[i]] = upright ? (Rect){room.x, room.y + start[i], room.w, w[i].size}
                                : (Rect){room.x + start[i], room.y, w[i].size, room.h};
}

/**
 * Tell how content stands in a margin box, from its vertical-align.
 * @param cs (const ComputedStyle*)
 * @return (Align)
 */
static Align stands(const ComputedStyle* cs) {
    return (Align){.kind = cs->vertical_align == VA_TOP      ? AL_START
                           : cs->vertical_align == VA_BOTTOM ? AL_END
                                                             : AL_CENTER};
}

/**
 * Add the boxes the page rules make in the margins.
 * @param k (Desk*)
 * @return (void)
 */
static void add_boxes(Desk* k) {
    const PrintSheet* s = k->s;
    Rect at[PAGE_BOXES];
    for (int b = 0; b < PAGE_BOXES; b++)
        at[b] = room_of(s, b);
    for (int i = 0; i < 4; i++)
        place_edge(k->pr, s, &edges[i], at);
    for (int b = 0; b < PAGE_BOXES; b++) {
        ComputedStyle* of = s->st.boxes[b];
        if (!of)
            continue;
        ComputedStyle* cs = style_blank(k->pr->v->se, of);
        const Rect r      = at[b];
        Rect in           = r;

        const bool corner = b % 4 == 0, upright = !corner && (b & 7) >= 5;
        in.w = inside(of, SIDE_LEFT, r.w, corner || upright ? given(of, false, r.w) : -1,
                      b == 0 || b >= 12, &in.x);
        in.h = inside(of, SIDE_TOP, r.h, corner || !upright ? given(of, true, r.h) : -1, b <= 4,
                      &in.y);
        put_at(cs, in);
        for (int j = 0; j < 4; j++) {
            cs->padding[j]  = of->padding[j];
            cs->border_w[j] = of->border_w[j];
            cs->border_s[j] = of->border_s[j];
            cs->border_c[j] = of->border_c[j];
        }
        memcpy(cs->radius, of->radius, sizeof cs->radius);
        cs->bg_color      = of->bg_color;
        cs->bg            = of->bg;
        cs->nbg           = of->nbg;
        cs->overflow_x    = of->overflow_x;
        cs->overflow_y    = of->overflow_y;
        cs->align_content = stands(of);
        cs->z_auto        = of->z_auto;
        cs->z_index       = of->z_index;
        count_box(k->pr, s, of, cs);
        fill(k, add_div(k, cs), of->content);
    }
}

/**
 * Add one of the browser's own texts, on one line and cut where the room ends.
 * @param k (Desk*)
 * @param r (Rect)
 * @param text (Str)
 * @param right (bool) it stands at the right
 * @return (void)
 */
static void add_line(Desk* k, Rect r, Str text, bool right) {
    enum { LEFT = 2, RIGHT = 3, NOWRAP = 1, ELLIPSIS = 1 };

    static Atom family;
    if (!family)
        family = ATOM("system-ui");
    ComputedStyle* cs     = style_blank(k->pr->v->se, NULL);
    cs->families          = &family;
    cs->nfamilies         = 1;
    cs->font_size         = 10.5f;
    cs->color             = (Color){0.35f, 0.35f, 0.35f, 1};
    cs->text_fill_current = true;
    cs->text_align        = right ? RIGHT : LEFT;
    cs->text_wrap_mode    = NOWRAP;
    cs->text_wrap         = NOWRAP;
    cs->white_space       = WS_NOWRAP;
    cs->overflow_x        = OVF_HIDDEN;
    cs->overflow_y        = OVF_HIDDEN;
    cs->text_overflow     = ELLIPSIS;
    put_at(cs, r);
    cs->align_content                   = (Align){.kind = AL_CENTER};
    __typeof__((Content){0}.items) item = arena_alloc(&k->mem, sizeof *item);
    *item                               = (__typeof__(*item)){.kind = CT_STR, .s = text};
    fill(k, add_div(k, cs), (Content){.items = item, .n = 1});
}

/**
 * Add the title, date, address and number of the page in the margins, where there is room.
 * @param k (Desk*)
 * @param number (Str)
 * @return (void)
 */
static void add_lines(Desk* k, Str number) {
    enum { SIDE_ROOM = 200, LEAST = 90, GAP = 16 };

    const PrintSheet* s = k->s;
    const f32 edge      = MAX(MIN(s->box.x, s->w - s->box.x - s->box.w), LEAST_MARGIN),
              w = s->w - 2 * edge, side = MIN(SIDE_ROOM, w * 0.4f);
    const f32 below = s->box.y + s->box.h, rest = s->h - below;
    const f32 left = MAX(w - side - GAP, 0), at = s->w - edge - side;
    if (side < LEAST)
        return;
    if (s->box.y >= LEAST_MARGIN) {
        add_line(k, (Rect){edge, 0, left, s->box.y}, page_title(k->pr->v->p), false);
        add_line(k, (Rect){at, 0, side, s->box.y}, k->pr->date, true);
    }
    if (rest >= LEAST_MARGIN) {
        add_line(k, (Rect){edge, below, left, rest}, k->pr->v->url.href, false);
        add_line(k, (Rect){at, below, side, rest}, number, true);
    }
}

/**
 * Paint hook: pictures of the page rules come from those of the document.
 * @param pr (struct Print*)
 * @param h (PaintHooks*)
 * @return (void)
 */
static void hooks(struct Print* pr, PaintHooks* h) {
    PaintHooks all;
    render_hooks(pr->v, NULL, &all);
    *h = (PaintHooks){
        .ud = all.ud, .image = all.image, .vector = all.vector, .scrollbar = print_no_scrollbar};
}

/**
 * Paint what is around the document on a sheet.
 * @param pr (struct Print*)
 * @param i (int)
 * @param c (Canvas*) in CSS pixels of the paper
 * @return (void)
 */
void print_furniture(struct Print* pr, int i, Canvas* c) {
    const PrintSheet* s     = &pr->sheets.p[i];
    Desk k                  = desk_new(pr, s);
    const ComputedStyle* pg = s->st.cs;
    bool own                = pr->set.headers;
    char number[48];
    snprintf(number, sizeof number, "%d / %d", s->page, s->pages);
    for (int b = 0; b < PAGE_BOXES; b++)
        own = own && !s->st.boxes[b];
    if (pg) {
        ComputedStyle* cs = style_blank(pr->v->se, pg);
        put_at(cs, s->box);
        memcpy(cs->border_w, pg->border_w, sizeof cs->border_w);
        memcpy(cs->border_s, pg->border_s, sizeof cs->border_s);
        memcpy(cs->border_c, pg->border_c, sizeof cs->border_c);
        memcpy(cs->radius, pg->radius, sizeof cs->radius);
        cs->outline_w   = pg->outline_w;
        cs->outline_off = pg->outline_off;
        cs->outline_s   = pg->outline_s;
        cs->outline_c   = pg->outline_c;
        cs->outline_is  = pg->outline_is;
        add_div(&k, cs);
    }
    if (pr->set.margins != PRINT_MARGINS_NONE)
        add_boxes(&k);
    if (own)
        add_lines(&k, str_c(number));
    desk_layout(&k);
    PaintHooks h;
    hooks(pr, &h);
    const PaintOpts o = {
        .hooks = &h, .scale = 1, .clip = {0, 0, s->w, s->h}, .spare = !pr->set.backgrounds};
    canvas_save(c);
    paint_page(k.l, c, &o);
    canvas_restore(c);
    desk_free(&k);
}
