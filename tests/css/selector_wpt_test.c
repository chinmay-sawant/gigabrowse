#include "selector_util.h"

static int run, failed;

typedef struct Case {
    Str sel, ctx;
    Str expect[64];
    int n;
    bool qsa, match, no_expect;
    bool ex_document, ex_element, ex_fragment, ex_detached, ex_html;
} Case;

/**
 * Add the elements that the suite's own setup script creates below the root.
 * @param d (Document*)
 * @param root (Element*)
 * @return (void)
 */
static void setup_special(Document* d, Element* root) {
    node_append(&root->n, &el_new(d, NS_HTML, ATOM("null"))->n);
    node_append(&root->n, &el_new(d, NS_HTML, ATOM("undefined"))->n);
    static const char* const kinds[] = {"any", "no"};
    for (int k = 0; k < 2; k++) {
        Element* box = el_new(d, NS_HTML, T_div);
        char id[40];
        snprintf(id, sizeof id, "%s-namespace", kinds[k]);
        el_set(box, A_id, str_c(id));
        for (int i = 0; i < 4; i++) {
            Element* e = el_new(d, i < 2 ? NS_HTML : i == 2 ? NS_NONE : NS_OTHER, T_div);
            if (i == 3)
                e->ns_other = ATOM("http://www.example.org/ns");
            snprintf(id, sizeof id, "%s-namespace-div%d", kinds[k], i + 1);
            el_set(e, A_id, str_c(id));
            node_append(&box->n, &e->n);
        }
        node_append(&root->n, &box->n);
    }
    el_set_ns(by_id(&d->n, "attr-presence-i1"), ATOM("http://www.example.org/ns"), A_title, S(""));
}

/**
 * Append a match to the vector at ud.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void collect(void* ud, Element* e) {
    VEC(Element*)* v = ud;
    vec_push(v, e);
}

/**
 * Run one case as query and query-all from root, and count the outcome.
 * @param c (const Case*)
 * @param root (Node*)
 * @param context (const char*)
 * @return (void)
 */
static void check(const Case* c, Node* root, const char* context) {
    Selector* s       = selector_parse(c->sel, false, false);
    VEC(Element*) got = {0};
    if (s)
        selector_query_all(s, root, collect, &got);
    bool ok = s && (int)got.n == c->n;
    for (int i = 0; ok && i < c->n; i++)
        ok = got.p[i]->id && str_eq(atom_str(got.p[i]->id), c->expect[i]) &&
             !el_has(got.p[i], ATOM("data-clone"));
    ok = ok && selector_query(s, root) == (got.n ? got.p[0] : NULL);
    run++;
    if (!ok) {
        failed++;
        printf("%s: " STR_FMT " got %zu want %d%s\n", context, STR_ARG(c->sel), got.n, c->n,
               s ? "" : " (no parse)");
    }
    vec_free(&got);
    selector_free(s);
}

/**
 * Check that each expected element of a case matches its selector.
 * @param c (const Case*)
 * @param root (Node*)
 * @return (void)
 */
static void check_match(const Case* c, Node* root) {
    Selector* s = selector_parse(c->sel, false, false);
    for (int i = 0; i < c->n; i++) {
        char id[128];
        snprintf(id, sizeof id, STR_FMT, STR_ARG(c->expect[i]));
        Element* e = by_id(root, id);
        run++;
        if (!s || !e || !selector_matches(s, e, NULL)) {
            failed++;
            printf("matches: " STR_FMT " on %s\n", STR_ARG(c->sel), id);
        }
    }
    selector_free(s);
}

/**
 * Read the list of an expect or exclude property into a case.
 * @param p (const char*) at the opening bracket
 * @param ex (bool) an exclude list, of kinds of roots
 * @param a (Arena*)
 * @param c (Case*)
 * @return (const char*) the closing bracket
 */
static const char* parse_list(const char* p, bool ex, Arena* a, Case* c) {
    Buf b = {0};
    if (!ex)
        c->no_expect = false;
    for (p++; *p != ']';) {
        if (!js_string(&p, &b)) {
            p++;
            continue;
        }
        Str v = buf_str(&b);
        if (!ex)
            c->expect[c->n++] = arena_str(a, v);
        c->ex_document |= ex && str_eq(v, S("document"));
        c->ex_element |= ex && str_eq(v, S("element"));
        c->ex_fragment |= ex && str_eq(v, S("fragment"));
        c->ex_detached |= ex && str_eq(v, S("detached"));
        c->ex_html |= ex && str_eq(v, S("html"));
    }
    buf_free(&b);
    return p;
}

/**
 * Read the next {name: "...", selector: "...", expect: ["..."], exclude: ["..."], testType: ...}
 * of a table; false at its end.
 * @param pp (const char**)
 * @param a (Arena*)
 * @param c (Case*)
 * @return (bool)
 */
static bool parse_case(const char** pp, Arena* a, Case* c) {
    const char* p = *pp;
    Buf b         = {0};
    int depth     = 0;
    *c            = (Case){.no_expect = true};
    for (; *p; p++) {
        if (*p == '/' && p[1] == '*') {
            p = strstr(p, "*/") + 1;
            continue;
        }
        if (*p == '/' && p[1] == '/') {
            while (p[1] && p[1] != '\n')
                p++;
            continue;
        }
        if (*p == '{') {
            depth++;
            continue;
        }
        if (*p == '}') {
            if (--depth == 0) {
                p++;
                break;
            }
            continue;
        }
        if (*p == ']' && !depth) {
            *pp = p;
            buf_free(&b);
            return false;
        }
        if (!depth || !ch_alpha(*p)) {
            if (depth && (*p == '"' || *p == '\'')) {
                js_string(&p, &b);
                p--;
            }
            continue;
        }
        const char* k = p;
        while (ch_alpha(*p))
            p++;
        Str key = str_n(k, (size_t)(p - k));
        while (*p == ':' || ch_ws(*p))
            p++;
        if (str_eq(key, S("selector"))) {
            js_string(&p, &b);
            c->sel = arena_str(a, buf_str(&b));
            p--;
        } else if (str_eq(key, S("ctx"))) {
            js_string(&p, &b);
            c->ctx = arena_str(a, buf_str(&b));
            p--;
        } else if (str_eq(key, S("expect")) || str_eq(key, S("exclude"))) {
            p = parse_list(p, str_eq(key, S("exclude")), a, c);
        } else if (str_eq(key, S("testType"))) {
            const char* e = strpbrk(p, "},");
            Str t         = str_n(p, (size_t)(e - p));
            c->qsa        = str_find(t, S("TEST_QSA")) >= 0;
            c->match      = str_find(t, S("TEST_MATCH")) >= 0;
            p             = e - 1;
        } else if (*p == '"' || *p == '\'') {
            js_string(&p, &b);
            p--;
        } else
            p--;
    }
    buf_free(&b);
    *pp = p;
    return *p;
}

typedef struct Roots {
    Node *doc, *root, *detached, *frag;
} Roots;

/**
 * Check that every selector of the invalidSelectors table is refused.
 * @param js (const char*) selectors.js
 * @param a (Arena*)
 * @return (void)
 */
static void refused_table(const char* js, Arena* a) {
    const char* p = strstr(js, "var invalidSelectors = [");
    Case c;
    for (p = strchr(p, '[') + 1; parse_case(&p, a, &c);) {
        Selector* s = selector_parse(c.sel, false, false);
        run++;
        if (s) {
            failed++;
            printf("accepted: " STR_FMT "\n", STR_ARG(c.sel));
        }
        selector_free(s);
    }
}

/**
 * Run a case on the trees it is for: all but the element first, that one in the second pass.
 * @param c (const Case*)
 * @param r (const Roots*)
 * @param pass (int)
 * @param scoped (int) nonzero for the scoped table, which is only for the document
 * @return (void)
 */
static void run_case(const Case* c, const Roots* r, int pass, int scoped) {
    if (c->qsa && !scoped) {
        if (!pass && !c->ex_document)
            check(c, r->doc, "document");
        if (!pass && !c->ex_detached)
            check(c, r->detached, "detached");
        if (!pass && !c->ex_fragment)
            check(c, r->frag, "fragment");
        if (pass && !c->ex_element)
            check(c, r->root, "element");
    }
    if (pass || !c->match)
        return;
    if (!c->ex_document)
        check_match(c, r->doc);
    if (!scoped && !c->ex_detached)
        check_match(c, r->detached);
    if (!scoped && !c->ex_fragment)
        check_match(c, r->frag);
}

/**
 * Run the selector tables of WPT dom/nodes/selectors.js; skip when the files are missing.
 * @return (int)
 */
int main(void) {
    Buf html = {0}, js = {0};
    Arena a = {0};
    if (!file_read("third_party/wpt/dom/nodes/ParentNode-querySelector-All-content.html", &html) ||
        !file_read("third_party/wpt/dom/nodes/selectors.js", &js)) {
        printf("wpt data missing, skipped\n");
        TEST_DONE();
    }
    buf_putc(&js, 0);
    Document* d = doc_new(true);
    html_parse(d, buf_str(&html), true);
    Element* root = by_id(&d->n, "root");
    CHECK(root);
    if (!root)
        TEST_DONE();
    setup_special(d, root);
    el_set_state(by_id(&d->n, "target"), EL_TARGET, true);
    Element *clone    = (Element*)node_clone(&root->n, d, true),
            *detached = (Element*)node_clone(&root->n, d, true);
    for (Node* n = &clone->n; n; n = node_next(n, &clone->n))
        if (is_el(n))
            el_set((Element*)n, ATOM("data-clone"), S(""));
    Node* frag = fragment_new(d);
    node_append(frag, node_clone(&root->n, d, true));

    refused_table(js.p, &a);
    Roots r    = {&d->n, &root->n, &detached->n, frag};
    int tables = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass)
            node_append(&doc_body(d)->n, &clone->n);
        static const char* const vars[] = {"var validSelectors = [", "var scopedSelectors = ["};
        for (int v = 0; v < 2; v++) {
            const char* p = strstr(js.p, vars[v]);
            if (!p)
                continue;
            tables++;
            Case c;
            for (p = strchr(p, '[') + 1; parse_case(&p, &a, &c);) {
                if (c.ex_html || c.no_expect || !c.sel.p)
                    continue;
                run_case(&c, &r, pass, v);
            }
        }
    }
    printf("wpt selectors.js: %d of %d checks pass\n", run - failed, run);
    CHECK(tables >= 2 && run > 1000);
    CHECK(failed == 0);
    arena_free(&a);
    buf_free(&html);
    buf_free(&js);
    doc_free(d);
    TEST_DONE();
}
