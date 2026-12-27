#include "../test.h"
#include "../../src/css/css_int.h"
#include <time.h>

static u32 seed = 7;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 9) % n;
}

#define PICK(a) (a)[rnd(ARRAY_LEN(a))]
static const char* const tags[]    = {"div",     "span",  "p",  "ul",    "li", "b",    "details",
                                      "summary", "table", "td", "input", "a",  "slot", "font"};
static const char* const simple[]  = {"div",
                                      "span",
                                      "p",
                                      "ul",
                                      "li",
                                      "*",
                                      ".a",
                                      ".b",
                                      ".c",
                                      ".d",
                                      "#x",
                                      "#y",
                                      "[t]",
                                      "[t=u]",
                                      "[t^='https://ads.example/']",
                                      "[t^='https://ads.example/x' i]",
                                      "p[t^='HTTPS://ads.example/'][t]",
                                      ":first-child",
                                      ":last-child",
                                      ":nth-child(2n+1)",
                                      ":only-child",
                                      ":empty",
                                      ":hover",
                                      ":focus-within",
                                      ":not(.a)",
                                      ":is(.b, .c > .d)",
                                      ":has(.a)",
                                      ":has(> .b)",
                                      ":has(+ .c)",
                                      ":nth-last-child(2)",
                                      ":first-of-type",
                                      ":where(.d) ",
                                      ":root",
                                      ":checked",
                                      ":nth-child(2 of .a)"};
static const char* const inner[]   = {":host",
                                      ":host(.a)",
                                      "::slotted(.b)",
                                      "::slotted(*)",
                                      ":host(:hover) .c",
                                      ".a",
                                      "slot",
                                      ":host-context(.d) .b",
                                      "p",
                                      ":host > div",
                                      ":host(:has(.c))"};
static const char* const pseudos[] = {
    "", "", "", "", "", "::before", "::after", "::marker", "::first-line"};
static const char* const decls[] = {"color: red",
                                    "color: blue",
                                    "color: inherit",
                                    "font-size: 2em",
                                    "font-size: 12px",
                                    "font-size: smaller",
                                    "width: 3em",
                                    "width: 10vw",
                                    "width: 1rem",
                                    "display: none",
                                    "display: flex",
                                    "display: block",
                                    "display: contents",
                                    "display: list-item",
                                    "--v: 1px",
                                    "--v: 2px",
                                    "--w: var(--v)",
                                    "width: var(--v)",
                                    "height: var(--w, 9px)",
                                    "margin: var(--w)",
                                    "margin: inherit",
                                    "border: 1px solid",
                                    "border-color: currentcolor",
                                    "content: 'x'",
                                    "content: attr(t)",
                                    "direction: rtl",
                                    "margin-inline-start: 4px",
                                    "background: linear-gradient(red, currentcolor)",
                                    "all: unset",
                                    "color: revert",
                                    "display: revert",
                                    "color: revert-layer",
                                    "line-height: 1.5",
                                    "line-height: 2em",
                                    "--r: 3px",
                                    "height: var(--r)",
                                    "writing-mode: vertical-rl",
                                    "transform: translate(1em)",
                                    "font-family: a, monospace",
                                    "width: 5ex",
                                    "color: red !important",
                                    "display: grid !important",
                                    "container-type: inline-size",
                                    "filter: blur(1em)",
                                    "list-style: square",
                                    "text-align: match-parent",
                                    "opacity: .5",
                                    "transition: color 1s",
                                    "zoom: 2",
                                    "zoom: inherit",
                                    "width: inherit",
                                    "margin: 0; opacity: inherit",
                                    "margin-top: inherit",
                                    "border-color: inherit",
                                    "background: inherit",
                                    "background: url(a), url(b); background-size: 1px, 2px, 3px",
                                    "background-size: 1px, 2px, 4px",
                                    "background-position: 1px 1px, right 1px top",
                                    "background-position: 1px 1px, 1px 0",
                                    "font-synthesis: style",
                                    "font-synthesis: oblique-only",
                                    "mask-position: 1px 1px, 1px 0",
                                    "display: inherit",
                                    "transform: inherit",
                                    "height: inherit",
                                    "position: relative; float: left",
                                    "justify-items: legacy left",
                                    "animation: k 1s, l 2s",
                                    "animation: inherit",
                                    "outline: 1px solid; outline-color: inherit",
                                    "grid-template-columns: inherit; align-items: center",
                                    "text-decoration: underline; inset: 1em",
                                    "inset: inherit",
                                    "font-size: calc(1em + 1px); line-height: inherit"};

/**
 * Append a random selector; shadow picks from those meant for shadow trees.
 * @param b (Buf*)
 * @param shadow (bool)
 * @return (void)
 */
static void sel(Buf* b, bool shadow) {
    if (shadow) {
        buf_puts(b, str_c(PICK(inner)));
        return;
    }
    int n = 1 + (int)rnd(3);
    for (int i = 0; i < n; i++) {
        static const char* const comb[] = {" ", " ", " > ", " + ", " ~ "};
        if (i)
            buf_puts(b, str_c(PICK(comb)));
        buf_puts(b, str_c(PICK(simple)));
        if (!rnd(3)) {
            const char* s = PICK(simple);
            if (!ch_alpha(*s) && *s != '*')
                buf_puts(b, str_c(s));
        }
    }
}

/**
 * Parse a random author sheet; V=1 prints its text.
 * @param shadow (bool)
 * @return (Sheet*)
 */
static Sheet* sheet(bool shadow) {
    Buf b = {0};
    if (rnd(4))
        buf_puts(&b,
                 S("@property --r { syntax: '<length>'; inherits: false; initial-value: 1px }\n"));
    int n = 5 + (int)rnd(40);
    for (int i = 0; i < n; i++) {
        static const char* const wrap[] = {"",
                                           "",
                                           "",
                                           "",
                                           "@layer l1 {",
                                           "@layer l2 {",
                                           "@media (min-width: 600px) {",
                                           "@scope (.a) to (.b) {",
                                           "@container (width > 200px) {",
                                           "@container style(--v: 1px) {"};
        const char* w                   = PICK(wrap);
        buf_puts(&b, str_c(w));
        sel(&b, shadow);
        if (!shadow)
            buf_puts(&b, str_c(PICK(pseudos)));
        buf_puts(&b, S(" {"));
        for (int k = 1 + (int)rnd(3); k--;) {
            buf_puts(&b, str_c(PICK(decls)));
            buf_putc(&b, ';');
        }
        if (!rnd(8)) {
            buf_puts(&b, S(" & .c {"));
            buf_puts(&b, str_c(PICK(decls)));
            buf_putc(&b, '}');
        }
        buf_putc(&b, '}');
        if (*w)
            buf_putc(&b, '}');
        buf_putc(&b, '\n');
    }
    if (getenv("V"))
        fprintf(stderr, STR_FMT "----\n", STR_ARG(buf_str(&b)));
    Sheet* s = sheet_parse(buf_str(&b), S("http://t/"), ORIGIN_AUTHOR);
    buf_free(&b);
    return s;
}

/**
 * Parse a random sheet of the kind that a content blocker gives to style_set_common.
 * @return (Sheet*) or NULL, in half of the rounds
 */
static Sheet* common_sheet(void) {
    if (rnd(2))
        return NULL;
    Buf b = {0};
    for (int n = 1 + (int)rnd(6); n--;) {
        sel(&b, false);
        buf_puts(&b, n ? S(",") : S("{ display: none !important }"));
    }
    Sheet* s = sheet_parse(buf_str(&b), S(""), ORIGIN_USER);
    buf_free(&b);
    return s;
}

static VEC(Element*) els;

/**
 * Change one random attribute of e.
 * @param e (Element*)
 * @return (void)
 */
static void attrs(Element* e) {
    static const char* const cls[]   = {"a", "b", "c", "d", "a b", "c d", "", "b c d"};
    static const char* const vals[]  = {"u", "v", "", "https://ads.example/x"};
    static const char* const ids[]   = {"x", "y", "z"};
    static const char* const names[] = {"t",   "title", "hidden", "open", "lang",
                                        "dir", "slot",  "width",  "color"};
    static const char* const misc[]  = {"rtl", "auto", "n", "50", "en", "red"};
    switch (rnd(6)) {
    case 0:
    case 1:
        el_set(e, A_class, str_c(PICK(cls)));
        break;
    case 2:
        el_set(e, A_id, str_c(PICK(ids)));
        break;
    case 3:
        el_set(e, ATOM("t"), str_c(PICK(vals)));
        break;
    case 4:
        el_set(e, atom(str_c(PICK(names))), str_c(PICK(misc)));
        break;
    case 5:
        if (rnd(2))
            el_set(e, A_style, str_c(PICK(decls)));
        else if (e->attrs.n)
            el_remove_attr(e, e->attrs.p[rnd((u32)e->attrs.n)].name);
        break;
    }
}

/**
 * Create a random element and register it in els.
 * @param d (Document*)
 * @return (Element*)
 */
static Element* make(Document* d) {
    Element* e = el_new(d, NS_HTML, atom(str_c(PICK(tags))));
    vec_push(&els, e);
    if (rnd(2))
        attrs(e);
    return e;
}

/**
 * Move e to a random place that can take it, else below the document element.
 * @param d (Document*)
 * @param e (Element*)
 * @return (void)
 */
static void insert(Document* d, Element* e) {
    for (int tries = 0; tries < 8; tries++) {
        Element* p   = els.p[rnd((u32)els.n)];
        Node *in     = rnd(5) || !p->shadow ? &p->n : p->shadow,
             *before = in->first && rnd(2) ? in->first : NULL;
        if (!node_can_insert(in, &e->n, before, NULL)) {
            if (e->n.parent)
                node_remove(&e->n);
            if (getenv("V"))
                fprintf(stderr, "  insert <%s> under <%s>%s\n", atom_str(e->tag).p,
                        atom_str(p->tag).p, before ? " first" : "");
            node_insert(in, &e->n, before);
            return;
        }
    }
    if (!e->n.parent && doc_element(d) != e)
        node_append(&doc_element(d)->n, &e->n);
}

static VEC(Sheet*) extra;

/**
 * Give the document its first sheet and the extra ones.
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @param first (Sheet*)
 * @return (void)
 */
static void use_sheets(Document* d, StyleEngine* se, Sheet* first) {
    VEC(Sheet*) all = {0};
    vec_push(&all, first);
    for (size_t i = 0; i < extra.n; i++)
        vec_push(&all, extra.p[i]);
    style_set_sheets(se, &d->n, all.p, (int)all.n);
    vec_free(&all);
}

/**
 * Add, remove, move, silence or edit a sheet of the document.
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @param first (Sheet*)
 * @return (void)
 */
static void edit_sheets(Document* d, StyleEngine* se, Sheet* first) {
    Sheet* s      = extra.n && rnd(2) ? extra.p[rnd((u32)extra.n)] : first;
    const int n   = sheet_nrules(s);
    Rule* r       = n ? sheet_rule(s, (int)rnd((u32)n)) : NULL;
    const u32 op  = rnd(9);
    const char* x = NULL;
    Buf b         = {0};
    if (op < 2 && extra.n < 3)
        vec_insert(&extra, rnd((u32)extra.n + 1), sheet(false));
    else if (op == 2 && extra.n) {
        const size_t i = rnd((u32)extra.n);
        sheet_unref(extra.p[i]);
        vec_remove(&extra, i);
    } else if (op == 3 && extra.n > 1) {
        Sheet* t   = extra.p[0];
        extra.p[0] = extra.p[1];
        extra.p[1] = t;
    } else if (op == 4 && n)
        sheet_delete_rule(s, (int)rnd((u32)n), &x);
    else if (op == 5)
        sheet_set_media(s, rnd(2) ? S("print") : S(""));
    else if (op == 6 && r && rule_type(r) == RULE_STYLE) {
        sel(&b, false);
        rule_set_prelude(r, buf_str(&b));
    } else if (op == 7 && r && rule_type(r) == RULE_STYLE)
        decls_set_text(rule_decls(r), str_c(PICK(decls)));
    else if (op == 8 && r && rule_type(r) == RULE_MEDIA)
        rule_insert(r, S(".a .b { width: 7px }"), 0, &x);
    buf_free(&b);
    use_sheets(d, se, first);
}

/**
 * Apply one random change to the tree, states, inline styles or sheets.
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @param shared (Sheet**)
 * @return (void)
 */
static void mutate(Document* d, StyleEngine* se, Sheet** shared) {
    u32 at = rnd((u32)els.n), what = rnd(13);
    Element* e = els.p[at];
    if (getenv("V"))
        fprintf(stderr, "mutation %u on #%u\n", what, at);
    switch (what) {
    case 0:
    case 1:
    case 2:
    case 3:
        attrs(e);
        break;
    case 4:
        el_set_state(e, rnd(2) ? EL_HOVER : EL_FOCUS_WITHIN, rnd(2));
        break;
    case 5:
        insert(d, make(d));
        break;
    case 6:
        if (e != doc_element(d))
            insert(d, e);
        break;
    case 7:
        if (e != doc_element(d) && e->n.parent)
            node_remove(&e->n);
        break;
    case 8:
        node_append(&e->n, text_new(d, S("t")));
        break;
    case 9:
        if (!e->shadow && e != doc_element(d) && rnd(2)) {
            shadow_attach(e, false);
            style_set_sheets(se, e->shadow, shared, 1);
        }
        break;
    case 10:
        style_of(se, e);
        style_of_pseudo(se, e, (int)rnd(7));
        break;
    case 11: {
        MediaEnv m = *engine_env(se);
        m.width    = rnd(2) ? 1280 : 500;
        if (!rnd(4))
            style_set_env(se, &m);
        const char* exc;
        if (!rnd(6)) {
            Buf b = {0};
            sel(&b, false);
            buf_puts(&b, S("{"));
            buf_puts(&b, str_c(PICK(decls)));
            buf_putc(&b, '}');
            sheet_insert_rule(shared[1], buf_str(&b), sheet_nrules(shared[1]), &exc);
            buf_free(&b);
        }
        break;
    }
    case 12:
        edit_sheets(d, se, shared[1]);
        break;
    }
}

/**
 * Tell whether two styles say the same about a property when it is written out.
 * @param a (const ComputedStyle*)
 * @param b (const ComputedStyle*)
 * @param prop (int)
 * @return (bool)
 */
static bool reads_same(const ComputedStyle* a, const ComputedStyle* b, int prop) {
    Buf x = {0}, y = {0};
    style_put_prop(a, prop, NULL, &x);
    style_put_prop(b, prop, NULL, &y);
    bool same = str_eq(buf_str(&x), buf_str(&y));
    buf_free(&x);
    buf_free(&y);
    return same;
}

/**
 * Tell whether two styles are equal in every property and in what no property covers.
 * @param a (const ComputedStyle*)
 * @param b (const ComputedStyle*)
 * @return (bool)
 */
static bool equal(const ComputedStyle* a, const ComputedStyle* b) {
    static u32 calls;
    bool inh = false, read = ++calls % 8 == 0;
    u64 moved = 0;
    if (style_diff(a, b, &inh, &moved) || inh || moved == ANY_PROP)
        return false;
    for (int p = 0; p < PROP_FIRST_LOGICAL; p++)
        if (!style_prop_eq(a, b, p) || (read && !reads_same(a, b, p)))
            return false;
    return true;
}

/**
 * Tell whether two styles are equal, printing each property that differs.
 * @param a (const ComputedStyle*)
 * @param b (const ComputedStyle*)
 * @param what (const char*)
 * @param round (int)
 * @param e (const Element*)
 * @return (bool)
 */
static bool same(const ComputedStyle* a, const ComputedStyle* b, const char* what, int round,
                 const Element* e) {
    if (a == b || (a && b && equal(a, b)))
        return true;
    fprintf(stderr, "round %d: %s of <%s> class=" STR_FMT " differs:", round, what,
            atom_str(e->tag).p, STR_ARG(el_get(e, A_class)));
    for (int p = 0; a && b && p < PROP_FIRST_LOGICAL; p++)
        if (!style_prop_eq(a, b, p) || !reads_same(a, b, p)) {
            Buf x = {0}, y = {0};
            style_put_prop(a, p, NULL, &x);
            style_put_prop(b, p, NULL, &y);
            fprintf(stderr, " %s: {" STR_FMT "} want {" STR_FMT "}", css_props[p].name,
                    STR_ARG(buf_str(&x)), STR_ARG(buf_str(&y)));
            buf_free(&x);
            buf_free(&y);
        }
    if (getenv("V") && e->n.parent) {
        Buf q = {0};
        html_serialize(e->n.parent, true, &q);
        fprintf(stderr, " in " STR_FMT, STR_ARG(buf_str(&q)));
        buf_free(&q);
    }
    if (getenv("V")) {
        fprintf(stderr, " at ");
        for (const Node* n = &e->n; n; n = n->parent           ? n->parent
                                           : n->is_shadow_root ? &((const ShadowRoot*)n)->host->n
                                                               : NULL) {
            size_t i = 0;
            while (i < els.n && &els.p[i]->n != n)
                i++;
            if (i < els.n) {
                fprintf(stderr, "#%zu ", i);
                Buf q   = {0};
                Node* k = node_clone((Node*)(uintptr_t)n, n->doc, false);
                html_serialize(k, true, &q);
                fprintf(stderr, STR_FMT " < ", STR_ARG(buf_str(&q)));
                buf_free(&q);
            } else
                fprintf(stderr, "(root) ");
        }
    }
    fprintf(stderr, a && b ? "\n" : a ? " should not exist\n" : " missing\n");
    return false;
}

typedef struct Snap {
    ComputedStyle* s[5];
} Snap;

/**
 * Take the styles of an element away, so that the next update has none to compare with or to keep.
 * @param e (Element*)
 * @return (void)
 */
static void strip(Element* e) {
    style_unref(e->style);
    e->style = NULL;
    for (int k = 0; k < 4; k++) {
        style_unref(e->pseudo_style[k]);
        e->pseudo_style[k] = NULL;
    }
}

static f32 container_w = 300;

/**
 * Report a container of variable width and height 40 (StyleHooks.container_size).
 * @param ud (void*)
 * @param e (Element*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
static bool size_of(void* ud, Element* e, f32* w, f32* h) {
    UNUSED(ud);
    UNUSED(e);
    *w = container_w;
    *h = 40;
    return true;
}

/**
 * Run one seeded round; true when all updates equal styling from scratch.
 * @param r (int)
 * @return (bool)
 */
static bool round_(int r) {
    seed          = (u32)r * 2654435761u + 99;
    Document* d   = doc_new(true);
    d->quirks     = rnd(4) ? QUIRKS_NO : QUIRKS_YES;
    els.n         = 0;
    Element* html = el_new(d, NS_HTML, T_html);
    node_append(&d->n, &html->n);
    vec_push(&els, html);
    StyleEngine* se = style_engine_new(d, NULL, &(StyleHooks){.container_size = size_of});
    Sheet* sh[2]    = {sheet(true), sheet(false)};
    Sheet* common   = common_sheet();
    style_set_sheets(se, &d->n, sh + 1, 1);
    style_set_common(se, common);
    for (int i = 0; i < 30; i++)
        insert(d, make(d));
    style_update(se);
    bool ok = true;
    for (int step = 0; step < 12 && ok; step++) {
        if (getenv("V"))
            fprintf(stderr, "step %d\n", step);
        for (int k = 1 + (int)rnd(4); k--;)
            mutate(d, se, sh);
        style_update(se);
        VEC(Snap) snap = {0};
        for (size_t i = 0; i < els.n; i++) {
            Snap s = {{els.p[i]->style}};
            for (int k = 0; k < 4; k++)
                s.s[k + 1] = els.p[i]->pseudo_style[k];
            for (int k = 0; k < 5; k++)
                style_ref(s.s[k]);
            vec_push(&snap, s);
        }
        for (size_t i = 0; r % 2 && i < els.n; i++)
            strip(els.p[i]);
        style_invalidate_all(se);
        style_update(se);
        static const char* const what[] = {"style", "::before", "::after", "::marker",
                                           "::backdrop"};
        for (size_t i = 0; i < els.n; i++)
            for (int k = 0; k < 5; k++) {
                ComputedStyle* now = k ? els.p[i]->pseudo_style[k - 1] : els.p[i]->style;
                if (els.p[i]->style || !(r % 2))
                    ok = ok && same(snap.p[i].s[k], now, what[k], r, els.p[i]);
                style_unref(snap.p[i].s[k]);
            }
        vec_free(&snap);
    }
    style_engine_free(se);
    for (size_t i = 0; i < extra.n; i++)
        sheet_unref(extra.p[i]);
    extra.n = 0;
    sheet_unref(sh[0]);
    sheet_unref(sh[1]);
    sheet_unref(common);
    doc_free(d);
    return ok;
}

/**
 * Compare incremental with full styling; FUZZ sets the rounds, ROUND reruns one.
 * @return (int)
 */
int main(void) {
    const char *f = getenv("FUZZ"), *one = getenv("ROUND");
    if (one) {
        CHECK(round_(atoi(one)));
        TEST_DONE();
    }
    int n = f ? atoi(f) : 150, bad = 0;
    for (int i = 0; i < n && bad < 5; i++) {
        bool ok = round_(i);
        CHECK(ok);
        bad += !ok;
    }
    vec_free(&els);
    vec_free(&extra);
    TEST_DONE();
}
