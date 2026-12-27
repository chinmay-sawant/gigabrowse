#include "page.h"
#include "../../src/layout/internal.h"

static u32 rng;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng % n;
}

#define PICK(a) (a)[rnd(ARRAY_LEN(a))]

static const char* const styles[] = {
    "",
    "display:none",
    "display:inline",
    "display:block",
    "display:inline-block",
    "display:contents",
    "display:flow-root",
    "display:list-item",
    "display:table",
    "display:table-cell",
    "display:table-row",
    "display:flex",
    "display:grid",
    "display:inline-flex",
    "display:flex;flex-direction:column;align-items:center",
    "display:flex;flex-direction:column;min-height:90px;gap:5px",
    "display:flex;flex-wrap:wrap;align-items:baseline",
    "display:grid;grid-template-columns:repeat(2,1fr);gap:4px",
    "display:grid;grid-template-rows:subgrid;grid-template-columns:subgrid",
    "display:grid;grid-template-columns:max-content minmax(0,1fr) auto;align-items:last baseline",
    "flex:1",
    "flex:none;max-width:70px",
    "display:grid-lanes;grid-template-columns:repeat(auto-fill,60px);gap:3px",
    "display:inline-grid-lanes;grid-template-rows:auto 1fr;grid-lanes-direction:row fill-reverse",
    "display:grid-lanes;grid-template-columns:repeat(auto-fit,auto)",
    "display:flex;flex-wrap:balance;gap:4px",
    "display:flex;flex-flow:column balance;flex-line-count:2",
    "display:flex;flex-direction:column;min-height:max-content;height:10px;aspect-ratio:1",
    "width:stretch(80px);height:stretch(50%)",
    "height:stretch",
    "display:grid;justify-items:baseline;grid-template-columns:minmax(auto,max-content)",
    "display:grid;position:relative;align-items:baseline;grid-template:30px 20px/auto auto",
    "writing-mode:vertical-lr",
    "position:absolute;grid-row:2/3;inset:0",
    "position:absolute;grid-row:1/2;inset:0",
    "grid-column:1/-1",
    "grid-area:2/2/span 2",
    "align-self:stretch;height:auto",
    "justify-self:end;margin-left:auto",
    "float:left",
    "float:right",
    "float:left;width:40px",
    "clear:both",
    "position:absolute",
    "position:absolute;left:5px;top:50%",
    "position:fixed;right:0",
    "position:relative;left:10%",
    "position:sticky;top:0",
    "overflow:auto;height:50px",
    "overflow:hidden",
    "width:50%",
    "width:100px",
    "height:30px",
    "height:50%",
    "width:min-content",
    "width:fit-content",
    "margin:10px",
    "margin:-10px 5px",
    "margin:auto",
    "padding:5px",
    "padding:0 10%",
    "border:1px solid",
    "direction:rtl",
    "writing-mode:vertical-rl",
    "writing-mode:vertical-lr;height:80px",
    "white-space:pre",
    "white-space:nowrap",
    "white-space:pre-wrap",
    "text-align:center",
    "text-align:justify",
    "text-indent:20px",
    "vertical-align:top",
    "vertical-align:middle",
    "vertical-align:-5px",
    "font-size:30px",
    "line-height:40px",
    "letter-spacing:2px",
    "word-break:break-all",
    "text-transform:uppercase",
    "counter-increment:c 3",
    "counter-reset:c 7",
    "columns:2",
    "column-span:all",
    "column-span:all;height:9px;margin:4px",
    "columns:3 60px;column-gap:8px",
    "break-inside:avoid",
    "orphans:3;widows:2",
    "display:flow-root;height:10px",
    "align-content:center",
    "break-before:column",
    "aspect-ratio:2",
    "max-height:20px",
    "min-width:300px",
    "transform:rotate(9deg)",
    "transform:translate(80px,200px)",
    "transform:scale(3);opacity:.5",
    "transform:none;color:red",
    "color:red",
    "text-overflow:ellipsis;overflow:hidden;white-space:nowrap;width:60px",
    "display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden",
    "box-sizing:border-box;width:60px;padding:9px",
    "position:absolute;inset:0;margin:auto;width:50px",
    "position:absolute;inset:0;align-self:end",
    "text-wrap:balance",
    "tab-size:3",
    "unicode-bidi:bidi-override;direction:rtl",
    "contain:size;height:20px",
    "contain:layout;padding-bottom:9px;overflow:clip;height:10px",
    "content-visibility:hidden",
    "anchor-name:--a",
    "anchor-name:--a;position:absolute;left:30px;top:9px",
    "position:absolute;position-anchor:--a;left:anchor(right);top:anchor(--a 50%)",
    "position:fixed;position-anchor:--a;position-area:bottom",
    "visibility:hidden"};
static const char* const turns[]   = {";transform:rotate(9deg)", ";transform:translate(80px,200px)",
                                      ";transform:scale(3)", ";transform:none", ";rotate:40deg"};
static const char* const classes[] = {"",      "before",       "after",  "first", "line",
                                      "count", "before after", "marker", "q",     "first line"};
static const Atom tags[]           = {T_div,    T_span,     T_p,      T_b,       T_ul,      T_li,
                                      T_ol,     T_table,    T_tr,     T_td,      T_br,      T_input,
                                      T_button, T_fieldset, T_legend, T_details, T_summary, T_q,
                                      T_wbr,    T_textarea, T_select, T_canvas,  T_bdo,     T_pre};
static const char* const texts[]   = {"X",
                                      "XX XX",
                                      " ",
                                      "",
                                      "\n",
                                      "XXXXXXXXXXXX",
                                      "X  X\n X",
                                      ("a\xC2\xAD"
                                       "b c-d"),
                                      "\xD7\x90\xD7\x91 X 12",
                                      "X\tX",
                                      "\xF0\x9F\x98\x80 X",
                                      "e\xCC\x81",
                                      "XX, XX. XX XX XX XX",
                                      "\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97",
                                      "\"X\"",
                                      "\xE2\x80\xAEXX"};
#define HEAD                                                                                       \
    "<!DOCTYPE html><style>body{margin:0;font:20px/20px Ahem}.before::before{content:'XX' "        \
    "counter(c)}.after::after{content:'X';float:right}.first::first-letter{font-size:30px}.line::" \
    "first-line{letter-spacing:3px}"                                                               \
    ".count{counter-increment:c}.marker::marker{content:'XX'}.q::before{content:open-quote}.q::"   \
    "after{content:close-quote;display:block}</style>"

/**
 * Return a random node in the body, or an element if asked; the body when it is empty.
 * @param p (Page*)
 * @param element (bool)
 * @return (Node*)
 */
static Node* pick(Page* p, bool element) {
    Node* b = &doc_body(p->doc)->n;
    int n   = 0;
    for (Node* q = node_next(b, b); q; q = node_next(q, b))
        n += !element || is_el(q);
    if (!n)
        return b;
    int k = (int)rnd((u32)n);
    for (Node* q = node_next(b, b); q; q = node_next(q, b))
        if ((!element || is_el(q)) && !k--)
            return q;
    return b;
}

/**
 * Create a random element or text, sometimes with a shadow tree with slots.
 * @param p (Page*)
 * @return (Node*)
 */
static Node* make(Page* p) {
    if (rnd(5) < 2)
        return text_new(p->doc, str_c(PICK(texts)));
    Element* e = el_new(p->doc, NS_HTML, PICK(tags));
    if (rnd(2))
        el_set(e, atom(S("style")), str_c(PICK(styles)));
    if (!rnd(4))
        el_set(e, atom(S("class")), str_c(PICK(classes)));
    if (!rnd(12))
        el_set(e, atom(S("slot")), S("a"));
    if (!rnd(12) && (e->tag == T_div || e->tag == T_span || e->tag == T_p)) {
        Node* root = shadow_attach(e, false);
        Element *w = el_new(p->doc, NS_HTML, PICK(tags)), *a = el_new(p->doc, NS_HTML, T_slot),
                *b = el_new(p->doc, NS_HTML, T_slot);
        el_set(w, atom(S("style")), str_c(PICK(styles)));
        el_set(a, atom(S("name")), S("a"));
        if (rnd(2))
            el_set(b, atom(S("style")), str_c(PICK(styles)));
        node_append(&a->n, text_new(p->doc, S("none")));
        node_append(root, text_new(p->doc, str_c(PICK(texts))));
        node_append(root, &w->n);
        node_append(rnd(2) ? &w->n : root, &a->n);
        node_append(rnd(2) ? &w->n : root, &b->n);
    }
    for (u32 i = rnd(3); i--;)
        node_append(&e->n, text_new(p->doc, str_c(PICK(texts))));
    return &e->n;
}

/**
 * Insert a random new node at a random place.
 * @param p (Page*)
 * @return (void)
 */
static void insert(Page* p) {
    Node *at = rnd(8) ? pick(p, true) : &doc_body(p->doc)->n, *before = NULL;
    for (Node* q = at->first; q && rnd(3); q = q->next)
        before = q;
    node_insert(at, make(p), before);
}

/**
 * Give an element a transform besides the style it has, or make it one that is edited.
 * @param e (Element*)
 * @param log (Buf*)
 * @return (void)
 */
static void turn(Element* e, Buf* log) {
    if (!rnd(4)) {
        buf_puts(log, S("edit"));
        el_set(e, A_contenteditable, rnd(2) ? S("true") : S("false"));
        e->n.dirty_layout = e->n.dirty_tree = 1;
        for (Node* p = flat_parent(&e->n); p; p = flat_parent(p))
            p->dirty_child_layout = p->dirty_child_tree = 1;
        return;
    }
    Buf b = {0};
    buf_puts(&b, el_get(e, A_style));
    buf_puts(&b, str_c(PICK(turns)));
    buf_printf(log, "turn " STR_FMT, STR_ARG(buf_str(&b)));
    el_set(e, A_style, buf_str(&b));
    buf_free(&b);
}

/**
 * Apply one random change to the document or viewport and log it.
 * @param p (Page*)
 * @param log (Buf*)
 * @return (void)
 */
static void edit(Page* p, Buf* log) {
    u32 op  = rnd(14);
    Node* n = pick(p, op < 6);
    buf_printf(log, "%u ", op);
    if (op > 11) {
        n = pick(p, true);
        if (is_el(n))
            turn((Element*)n, log);
    } else if (op < 4 && is_el(n)) {
        const char* s = PICK(styles);
        buf_printf(log, "style %s", s);
        el_set((Element*)n, atom(S("style")), str_c(s));
    } else if (op < 6 && is_el(n))
        el_set((Element*)n, atom(S("class")), str_c(PICK(classes)));
    else if (op < 8)
        insert(p);
    else if (op < 9 && n->parent && n != &doc_body(p->doc)->n)
        node_remove(n);
    else if (op < 10 && is_text(n))
        text_set(as_text(n), str_c(PICK(texts)));
    else if (op < 11 && n->parent && n != &doc_body(p->doc)->n) {
        Node* to = pick(p, true);
        if (!node_contains(n, to)) {
            node_remove(n);
            node_append(to, n);
        }
    } else
        layout_set_viewport(p->l, 300 + (f32)rnd(5) * 100, 600, p->scrollbars);
    buf_putc(log, '\n');
}

/**
 * What outside code may ask at any time.
 * @param p (Page*)
 * @return (void)
 */
static void ask(Page* p) {
    Text* t;
    u32 off;
    if (layout_caret_from_point(p->l, (f32)rnd(400), (f32)rnd(400), &t, &off))
        layout_caret_rect(p->l, &t->n, off);
    Node* n = pick(p, false);
    UsedValues u;
    Arena a = {0};
    layout_caret_rect(p->l, n, rnd(5));
    if (is_el(n))
        layout_used_values(p->l, (Element*)n, &u, &a);
    if (box_of(n))
        box_set_scroll(box_of(n), (f32)rnd(50), (f32)rnd(50));
    arena_free(&a);
}

/**
 * Reset the scroll offset of every box.
 * @param p (Page*)
 * @return (void)
 */
static void unscroll(Page* p) {
    for (Node* n = &p->doc->n; n; n = node_next(n, &p->doc->n))
        if (box_of(n))
            box_set_scroll(box_of(n), 0, 0);
}

/**
 * Append the geometry that layout_dump() leaves out, box by box: what scrolls, edges, baselines.
 * @param b (const Box*)
 * @param o (Buf*)
 * @return (void)
 */
static void dump_rest(const Box* b, Buf* o) {
    const Rect v = b->overflow;
    buf_printf(o, "%d overflow %.2f,%.2f %.2fx%.2f", b->kind, (f64)v.x, (f64)v.y, (f64)v.w,
               (f64)v.h);
    if (b->kind != BOX_TEXT && b->kind != BOX_BR && b->kind != BOX_INLINE)
        buf_printf(o, " m %.2f %.2f %.2f %.2f p %.2f %.2f %.2f %.2f b %.2f %.2f %.2f %.2f",
                   (f64)b->mt, (f64)b->mr, (f64)b->mb, (f64)b->ml, (f64)b->pt, (f64)b->pr,
                   (f64)b->pb, (f64)b->pl, (f64)b->bt, (f64)b->br, (f64)b->bb, (f64)b->bl);
    buf_printf(o, " base %.2f %.2f lines %d%s\n", (f64)b->baseline, (f64)b->last_baseline,
               b->nlines, b->needs_layout || b->child_needs_layout ? " dirty" : "");
    for (const Box* c = b->first; c; c = c->next)
        dump_rest(c, o);
}

/**
 * Compare two dumps. Numbers may differ in the last place shown: places on the page are kept, and
 * how a sum is rounded depends on where on the page the boxes were before.
 * @param a (Str) ends with a zero byte, as b
 * @param b (Str)
 * @return (bool)
 */
static bool alike(Str a, Str b) {
    if (str_eq(a, b))
        return true;
    const char *p = a.p, *q = b.p;
    while (*p && *q) {
        const bool num = (*p >= '0' && *p <= '9') || *p == '-',
                   nq  = (*q >= '0' && *q <= '9') || *q == '-';
        if (num && nq) {
            char *pe, *qe;
            const f64 x = strtod(p, &pe), y = strtod(q, &qe);
            if (pe != p && qe != q) {
                if (fabs(x - y) > 0.011)
                    return false;
                p = pe;
                q = qe;
                continue;
            }
        }
        if (*p++ != *q++)
            return false;
    }
    return *p == *q;
}

/**
 * Tell whether kept inline content has the styles that its boxes have now: painting goes by those.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool items_current(const LBox* b) {
    for (int i = 0; b->ifc && !b->ifc_dirty && i < b->ifc->n; i++)
        if (b->ifc->items[i].cs != b->ifc->items[i].box->b.cs)
            return false;
    EACH_CHILD (c, b)
        if (!items_current(c))
            return false;
    return true;
}

/**
 * Run one seeded round; true when each update equals a fresh layout.
 * @param seed (u32)
 * @param classic (bool)
 * @return (bool)
 */
static bool round_(u32 seed, bool classic) {
    rng     = seed * 2654435761u + 1;
    Page* p = page_open(S(HEAD "<body><div>XX <b>XX</b> XX</div>"), ".", false, 600, 600, classic);
    Buf log = {0};
    for (int i = 0; i < 12; i++)
        insert(p);
    page_update(p);
    if (getenv("DUMP")) {
        html_serialize(&doc_body(p->doc)->n, true, &log);
        buf_putc(&log, '\n');
    }
    bool ok = true;
    for (int i = 0; i < 12 && ok; i++) {
        for (u32 k = 1 + rnd(3); k--;) {
            edit(p, &log);
            if (seed & 2)
                page_update(p);
        }
        if (!rnd(4))
            dom_collect_detached(p->doc);
        if (!rnd(4))
            ask(p);
        page_update(p);
        ask(p);
        unscroll(p);
        ok    = items_current(p->l->root);
        Buf a = {0}, b = {0};
        layout_dump(p->l, &a);
        dump_rest(layout_root(p->l), &a);
        layout_free(p->l);
        f32 vw = 300 + (f32)rnd(5) * 100;
        p->l   = layout_new(
            p->doc, p->se, p->fs,
            &(LayoutHooks){.ud = p, .replaced = page_replaced, .control_text = page_control_text});
        Str first    = buf_str(&a);
        ptrdiff_t at = str_find(first, S(" 0,0 "));
        layout_set_viewport(p->l, at >= 0 ? (f32)atof(first.p + at + 5) : 600, 600, classic);
        layout_update(p->l);
        layout_dump(p->l, &b);
        dump_rest(layout_root(p->l), &b);
        buf_putc(&a, 0);
        buf_putc(&b, 0);
        if (!ok || (!classic && !alike(buf_str(&a), buf_str(&b)))) {
            ok = false;
            fprintf(stderr, "FAIL seed %u step %d classic %d\n", seed, i, classic);
            if (getenv("DUMP")) {
                Buf h = {0};
                html_serialize(&doc_body(p->doc)->n, true, &h);
                fprintf(stderr,
                        STR_FMT "\n" STR_FMT "\n---- updated\n" STR_FMT "---- afresh\n" STR_FMT,
                        STR_ARG(buf_str(&log)), STR_ARG(buf_str(&h)), STR_ARG(buf_str(&a)),
                        STR_ARG(buf_str(&b)));
                buf_free(&h);
            }
        }
        layout_set_viewport(p->l, vw, 600, classic);
        buf_free(&a);
        buf_free(&b);
        buf_printf(&log, "--\n");
        if (getenv("DUMP")) {
            html_serialize(&doc_body(p->doc)->n, true, &log);
            buf_putc(&log, '\n');
        }
    }
    buf_free(&log);
    page_free(p);
    return ok;
}

/**
 * Append what survey.c keeps about the tree: the rank of each box, its containing block and whether
 * floats reach out of it, and the lists.
 * @param L (Layout*)
 * @param o (Buf*)
 * @return (void)
 */
static void dump_survey(Layout* L, Buf* o) {
    u32 before = 0;
    for (const LBox* b = L->root; b; b = ly_walk((LBox*)(uintptr_t)b, L->root)) {
        buf_printf(o, "%p %d cb %p leaks %d bfc %d ovf %d %d\n", (const void*)b, b->order > before,
                   (const void*)b->b.cb, b->leaks_floats, b->b.establishes_bfc, b->ovf_x, b->ovf_y);
        before = b->order;
    }
    for (size_t i = 0; i < L->oofs.n; i++)
        buf_printf(o, "oof %p\n", (void*)L->oofs.p[i]);
    for (size_t i = 0; i < L->sticky.n; i++)
        buf_printf(o, "sticky %p\n", (void*)L->sticky.p[i]);
    for (size_t i = 0; i < L->tables.n; i++)
        buf_printf(o, "table %p\n", (void*)L->tables.p[i]);
}

/**
 * Append where the layout has each box on the page, which later updates and boxes out of flow go
 * by.
 * @param L (Layout*)
 * @param o (Buf*)
 * @return (void)
 */
static void dump_places(Layout* L, Buf* o) {
    for (const LBox* b = L->root; b; b = ly_walk((LBox*)(uintptr_t)b, L->root))
        buf_printf(o, "%d at %.2f,%.2f from %.2f,%.2f size %.2fx%.2f over %.2f,%.2f %.2fx%.2f\n",
                   b->b.kind, (f64)b->ax, (f64)b->ay, (f64)b->ox, (f64)b->oy, (f64)b->pw,
                   (f64)b->ph, (f64)b->ov.x, (f64)b->ov.y, (f64)b->ov.w, (f64)b->ov.h);
    buf_putc(o, 0);
}

/**
 * Tell whether the places of all boxes, some of which were only moved along, are those that placing
 * every box again gives.
 * @param p (Page*)
 * @return (bool)
 */
static bool places_current(Page* p) {
    Buf kept = {0}, anew = {0};
    dump_places(p->l, &kept);
    p->l->recommit = p->l->moved = true;
    page_update(p);
    dump_places(p->l, &anew);
    const bool ok = alike(buf_str(&kept), buf_str(&anew));
    if (!ok && getenv("DUMP"))
        fprintf(stderr, "---- kept\n%s---- anew\n%s", kept.p, anew.p);
    buf_free(&kept);
    buf_free(&anew);
    return ok;
}

/**
 * Run one seeded round on one layout that lives on: what the survey of changed child lists leaves
 * has to be what one of the whole tree finds.
 * @param seed (u32)
 * @return (bool)
 */
static bool survey_round(u32 seed) {
    rng     = seed * 2246822519u + 7;
    Page* p = page_open(S(HEAD "<body><div>XX <b>XX</b> XX</div>"), ".", false, 600, 600, false);
    Buf log = {0}, part = {0}, whole = {0};
    bool ok = true;
    for (int i = 0; i < 20; i++)
        insert(p);
    page_update(p);
    for (int i = 0; i < 30 && ok; i++) {
        log.n = 0;
        edit(p, &log);
        buf_putc(&log, 0);
        if (!rnd(3))
            dom_collect_detached(p->doc);
        page_update(p);
        part.n = whole.n = 0;
        dump_survey(p->l, &part);
        p->l->relinked = true;
        page_update(p);
        dump_survey(p->l, &whole);
        ok = str_eq(buf_str(&part), buf_str(&whole)) && items_current(p->l->root) &&
             (i % 4 < 3 || places_current(p));
        if (!ok)
            fprintf(stderr, "FAIL survey seed %u step %d\n%s", seed, i,
                    getenv("DUMP") ? log.p : "");
        if (!ok && getenv("DUMP"))
            fprintf(stderr, "---- part\n" STR_FMT "---- whole\n" STR_FMT, STR_ARG(buf_str(&part)),
                    STR_ARG(buf_str(&whole)));
    }
    buf_free(&log);
    buf_free(&part);
    buf_free(&whole);
    page_free(p);
    return ok;
}

/**
 * Compare incremental with fresh layout for a range of seeds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    u32 from = argc > 1 ? (u32)atoi(argv[1]) : 1, n = argc > 2 ? (u32)atoi(argv[2]) : 150;
    for (u32 s = from; s < from + n && t_fail_ < 20; s++) {
        if (round_(s, s & 1) && survey_round(s))
            t_pass_++;
        else
            t_fail_++;
    }
    TEST_DONE();
}
