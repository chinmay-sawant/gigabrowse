#include "dress.h"
#include "filter.h"
#include "os.h"
#include "procedure.h"
#include "scriptlets.h"
#include "standins.h"
#include <math.h>
#include <stdio.h>

#define PAUSE 120.
#define SHARE 25.

typedef struct Dressed {
    const void* of;
    Browser* b;
    u32 page, doc;
    VEC(Procedure*) procs;
    char mark[12];
    bool there;
    bool again;
    u64 version;
    f64 due;
    f64 wanted;
} Dressed;

static struct {
    VEC(Dressed) docs;
} g_dress;

/**
 * Return the attribute that marks what a procedure has found.
 * @param d (const Dressed*)
 * @param at (size_t) which one of its document
 * @return (Atom)
 */
static Atom mark_of(const Dressed* d, size_t at) {
    char name[32];
    snprintf(name, sizeof name, "%s%zu", d->mark, at);
    return atom(str_c(name));
}

/**
 * Choose the name of the mark.
 * @param d (Dressed*)
 * @return (void)
 */
static void mark_choose(Dressed* d) {
    u8 random[sizeof d->mark - 1];
    os_random(random, sizeof random);
    for (size_t i = 0; i < sizeof random; i++)
        d->mark[i] = (char)('a' + random[i] % 26);
}

/**
 * Free what is kept of a document.
 * @param at (size_t)
 * @return (void)
 */
static void undress(size_t at) {
    Dressed* d = &g_dress.docs.p[at];
    for (size_t i = 0; i < d->procs.n; i++)
        procedure_free(d->procs.p[i]);
    vec_free(&d->procs);
    vec_remove(&g_dress.docs, at);
}

/**
 * Return the address that says which rules are for a document: its own, and for an empty frame that
 * of the page around it.
 * @param p (Page*)
 * @return (Str) empty when no rule is
 */
Str dress_address(Page* p) {
    while (p && !str_starts(page_url(p)->href, S("http")) &&
           str_starts(page_url(p)->href, S("about:")))
        p = page_parent(p);
    return p && str_starts(page_url(p)->href, S("http")) ? page_url(p)->href : S("");
}

/**
 * Give a document the sheet that hides or styles what its procedures find.
 * @param p (Page*)
 * @param d (const Dressed*)
 * @return (void)
 */
static void marks_sheet(Page* p, const Dressed* d) {
    Buf b = {0};
    for (size_t i = 0; i < d->procs.n; i++) {
        Str with;
        const ProcedureDo what = procedure_does(d->procs.p[i], &with);
        if (what == DO_HIDE)
            with = S("display:none!important");
        else if (what != DO_STYLE || !filter_style_ok(with))
            continue;
        buf_printf(&b, "[" STR_FMT "]{" STR_FMT "}", STR_ARG(atom_str(mark_of(d, i))),
                   STR_ARG(with));
    }
    if (b.n) {
        Sheet* s = sheet_parse(buf_str(&b), S(""), ORIGIN_USER);
        page_inject_sheet(p, s, true);
        sheet_unref(s);
    }
    buf_free(&b);
}

/**
 * Begin what the rules do in a document.
 * @param of (const void*)
 * @param b (Browser*)
 * @param p (Page*)
 * @param doc (u32)
 * @param r (const DressRules*)
 * @return (void)
 */
void dress_begin(const void* of, Browser* b, Page* p, u32 doc, const DressRules* r) {
    Dressed d = {.of = of, .b = b, .page = page_serial(p), .doc = doc, .wanted = INFINITY};
    for (size_t i = 0; i < r->procedures.n; i++) {
        Procedure* x = procedure_new(r->procedures.p[i]);
        if (x)
            vec_push(&d.procs, x);
    }
    if (r->sheet)
        page_inject_sheet(p, r->sheet, true);
    if (d.procs.n) {
        mark_choose(&d);
        marks_sheet(p, &d);
    }
    if (d.procs.n || r->calls.n)
        vec_push(&g_dress.docs, d);
    scriptlets_begin(p, r->calls.p, r->calls.n);
}

/**
 * Note that something happened to a document.
 * @param b (Browser*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @return (bool) true: dress_pump has something to do
 */
bool dress_phase(Browser* b, Page* p, DocPhase phase, u32 doc) {
    if (phase == DOC_LEFT) {
        scriptlets_left(doc);
        standins_left(page_serial(p));
    }
    for (size_t i = 0; i < g_dress.docs.n; i++) {
        Dressed* d = &g_dress.docs.p[i];
        if (d->doc != doc || d->b != b)
            continue;
        if (phase == DOC_LEFT)
            undress(i);
        else if (phase != DOC_STARTED && phase != DOC_GOING)
            return d->there = d->again = true;
        return false;
    }
    return false;
}

/**
 * Append the rules for a document as text: a line for each, and the sheet at the end.
 * @param r (const DressRules*)
 * @param out (Buf*)
 * @return (void)
 */
void dress_rules_put(const DressRules* r, Buf* out) {
    for (size_t i = 0; i < r->calls.n; i++)
        buf_printf(out, "s" STR_FMT "\n", STR_ARG(r->calls.p[i]));
    for (size_t i = 0; i < r->procedures.n; i++)
        buf_printf(out, "p" STR_FMT "\n", STR_ARG(r->procedures.p[i]));
    if (!r->sheet)
        return;
    buf_putc(out, 'c');
    for (int i = 0; i < sheet_nrules(r->sheet); i++) {
        rule_text(sheet_rule(r->sheet, i), out);
        buf_putc(out, ' ');
    }
}

/**
 * Read the rules for a document from text.
 * @param text (Str) which they borrow from
 * @param out (DressRules*)
 * @return (void)
 */
void dress_rules_get(Str text, DressRules* out) {
    *out = (DressRules){0};
    while (text.n) {
        const ptrdiff_t end = text.p[0] == 'c' ? -1 : str_find_ch(text, '\n');
        const Str rule      = str_sub(text, 1, end < 0 ? text.n : (size_t)end);
        if (text.p[0] == 's')
            vec_push(&out->calls, rule);
        else if (text.p[0] == 'x')
            out->scripts = true;
        else if (text.p[0] == 't')
            out->tools = true;
        else if (text.p[0] == 'p')
            vec_push(&out->procedures, rule);
        else if (rule.n)
            out->sheet = sheet_parse(rule, S(""), ORIGIN_USER);
        text = end < 0 ? S("") : str_sub(text, (size_t)end + 1, text.n);
    }
}

/**
 * Free the rules for a document.
 * @param r (DressRules*)
 * @return (void)
 */
void dress_rules_free(DressRules* r) {
    vec_free(&r->calls);
    vec_free(&r->procedures);
}

/**
 * Order elements by address, for qsort and bsearch.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_address(const void* a, const void* b) {
    const uintptr_t x = (uintptr_t)*(Element* const*)a, y = (uintptr_t)*(Element* const*)b;
    return x < y ? -1 : x > y;
}

typedef VEC(Element*) Marked;

/**
 * Selector callback: collect an element.
 * @param ud (void*) Marked
 * @param e (Element*)
 * @return (void)
 */
static void marked_take(void* ud, Element* e) { vec_push((Marked*)ud, e); }

/**
 * Mark what a procedure finds now, and take the mark off what it found before.
 * @param p (Page*)
 * @param mark (Atom)
 * @param now (Found*)
 * @return (void)
 */
static void marks_set(Page* p, Atom mark, Found* now) {
    char text[40];
    Marked old = {0};
    snprintf(text, sizeof text, "[" STR_FMT "]", STR_ARG(atom_str(mark)));
    Selector* sel = selector_parse(str_c(text), false, false);
    selector_query_all(sel, &page_document(p)->n, marked_take, &old);
    selector_free(sel);
    if (now->n)
        qsort(now->p, now->n, sizeof *now->p, by_address);
    for (size_t i = 0; i < old.n; i++)
        if (!now->n || !bsearch(&old.p[i], now->p, now->n, sizeof *now->p, by_address))
            el_remove_attr(old.p[i], mark);
    for (size_t i = 0; i < now->n; i++)
        if (!el_has(now->p[i], mark))
            el_set(now->p[i], mark, S(""));
    vec_free(&old);
}

/**
 * Carry out one procedure.
 * @param p (Page*)
 * @param x (Procedure*)
 * @param mark (Atom)
 * @return (void)
 */
static void procedure_do(Page* p, Procedure* x, Atom mark) {
    Found f = {0};
    Str with;
    const ProcedureDo what = procedure_does(x, &with);
    if (!procedure_find(x, p, &f)) {
        vec_free(&f);
        return;
    }
    for (size_t i = 0; i < f.n; i++)
        f.p[i]->n.pins++;
    if (what == DO_HIDE || what == DO_STYLE)
        marks_set(p, mark, &f);
    for (size_t i = 0; i < f.n; i++)
        if (what == DO_REMOVE && f.p[i]->n.parent && f.p[i]->n.parent->type == NODE_ELEMENT)
            node_remove(&f.p[i]->n);
        else if (what == DO_REMOVE_ATTR && with.n && el_has(f.p[i], atom(with)))
            el_remove_attr(f.p[i], atom(with));
        else if (what == DO_REMOVE_CLASS && with.n)
            element_drop_class(f.p[i], with);
    for (size_t i = 0; i < f.n; i++)
        f.p[i]->n.pins--;
    vec_free(&f);
}

/**
 * Carry out all procedures of a document. No script runs until they are through.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) Dressed
 * @return (void)
 */
static void procedures_do(Page* p, JSContext* cx, void* ud) {
    const Dressed* d = ud;
    UNUSED(cx);
    for (size_t i = 0; i < d->procs.n; i++)
        procedure_do(p, d->procs.p[i], mark_of(d, i));
}

/**
 * Return the page that shows a document.
 * @param b (Browser*)
 * @param page (u32)
 * @param doc (u32)
 * @return (Page*) NULL when it is gone or shows another
 */
static Page* page_with(Browser* b, u32 page, u32 doc) {
    Page* p = browser_page(b, page);
    return p && page_document_id(p) == doc ? p : NULL;
}

/**
 * Let the rules of a document work. Scripts that run after them may end it, and its page with it.
 * @param d (Dressed*) a copy
 * @param p (Page*)
 * @param wanted (f64*) when to look again even without a change
 * @return (Page*) NULL when the document is gone
 */
static Page* rules_do(Dressed* d, Page* p, f64* wanted) {
    page_update_style(p);
    if (d->procs.n && !page_call(p, procedures_do, d))
        procedures_do(p, NULL, d);
    p = page_with(d->b, d->page, d->doc);
    if (!p)
        return NULL;
    *wanted = scriptlets_again(p);
    return page_with(d->b, d->page, d->doc);
}

/**
 * Look at a document.
 * @param at (size_t)
 * @param p (Page*)
 * @param now (f64)
 * @return (void)
 */
static void look(size_t at, Page* p, f64 now) {
    Dressed d  = g_dress.docs.p[at];
    f64 wanted = INFINITY;
    p          = rules_do(&d, p, &wanted);
    for (size_t i = 0; i < g_dress.docs.n && p; i++) {
        Dressed* x = &g_dress.docs.p[i];
        if (x->doc != d.doc || x->b != d.b)
            continue;
        const f64 end = now_ms();
        x->again      = false;
        x->version    = page_document(p)->version;
        x->due        = end + MAX(PAUSE, (end - now) * SHARE);
        x->wanted     = wanted;
    }
}

/**
 * Look at the documents of somebody that have changed.
 * @param of (const void*)
 * @param now (f64)
 * @return (f64) when to call again, in now_ms() time
 */
f64 dress_pump(const void* of, f64 now) {
    f64 next = INFINITY;
    scriptlets_trim();
    for (size_t i = 0; i < g_dress.docs.n; i++) {
        const Dressed* d = &g_dress.docs.p[i];
        Page* p          = d->of == of && d->there ? page_with(d->b, d->page, d->doc) : NULL;
        if (!p || page_rests(page_top(p)))
            continue;
        const bool changed = d->again || page_document(p)->version != d->version;
        const f64 when     = changed ? d->due : d->wanted;
        if (when <= now) {
            look(i, p, now);
            if (i < g_dress.docs.n)
                next = MIN(next, g_dress.docs.p[i].wanted);
        } else
            next = MIN(next, when);
    }
    return next;
}

/**
 * Forget the documents of a browser that is about to go.
 * @param b (Browser*)
 * @return (void)
 */
void dress_forget(Browser* b) {
    for (size_t i = g_dress.docs.n; i-- > 0;)
        if (g_dress.docs.p[i].b == b) {
            scriptlets_left(g_dress.docs.p[i].doc);
            undress(i);
        }
    if (!g_dress.docs.n)
        vec_free(&g_dress.docs);
}
