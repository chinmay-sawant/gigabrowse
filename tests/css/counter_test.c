#include "../test.h"
#include "../../src/css/css_int.h"
#include <dirent.h>

static bool verbose;
static int good, bad;

/**
 * Parse a decimal integer; 0 when there is none.
 * @param s (Str)
 * @return (int)
 */
static int number(Str s) {
    char* z = str_dupz(s);
    int v   = atoi(z);
    free(z);
    return v;
}

/**
 * Parse an HTML file into a new document owned by the caller; NULL when it cannot be read.
 * @param path (const char*)
 * @return (Document*)
 */
static Document* load(const char* path) {
    Buf f = {0};
    if (!file_read(path, &f))
        return NULL;
    Document* d = doc_new(true);
    html_parse(d, buf_str(&f), false);
    buf_free(&f);
    return d;
}

/**
 * Create a style engine for a document with the sheets of its style elements, updated.
 * @param d (Document*)
 * @return (StyleEngine*)
 */
static StyleEngine* engine_for(Document* d) {
    StyleEngine* se = style_engine_new(d, NULL, NULL);
    VEC(Sheet*) v   = {0};
    Buf css         = {0};
    for (Node* n = &d->n; n; n = node_next(n, NULL))
        if (n->type == NODE_ELEMENT && ((Element*)n)->tag == T_style) {
            css.n = 0;
            node_text_content(n, &css);
            vec_push(&v, sheet_parse(buf_str(&css), (Str){"", 0}, ORIGIN_AUTHOR));
        }
    buf_free(&css);
    style_set_sheets(se, NULL, v.p, (int)v.n);
    style_update(se);
    vec_free(&v);
    return se;
}

/**
 * <ol start=N><li title=N>expected</li></ol>
 * @param path (const char*)
 * @return (void)
 */
static void values(const char* path) {
    Document* d = load(path);
    if (!d)
        return;
    StyleEngine* se = engine_for(d);
    for (Node* n = &d->n; n; n = node_next(n, NULL)) {
        Element* e = (Element*)n;
        if (n->type != NODE_ELEMENT || e->tag != T_li || !n->parent || !n->first)
            continue;
        Element* ol = (Element*)n->parent;
        if (ol->tag != T_ol || !el_has(ol, A_start) || !el_has(e, A_title))
            continue;
        int v = number(el_get(ol, A_start));
        for (Node* p = n->prev; p; p = p->prev)
            v += p->type == NODE_ELEMENT;
        Buf want = {0}, got = {0}, full = {0};
        node_text_content(n, &want);
        Atom type = style_of(se, e)->list_type;
        style_counter(se, e, type, v, false, &got);
        style_counter(se, e, type, v, true, &full);
        Str w = str_trim(buf_str(&want));
        if (str_ends(w, S(".")) || str_ends(w, S(",")))
            w.n--;
        if (str_eq(w, str_trim(buf_str(&got))) || str_eq(w, str_trim(buf_str(&full))))
            good++;
        else {
            bad++;
            if (verbose)
                printf("%s: %s %d: got {" STR_FMT "} want {" STR_FMT "}\n", path, atom_str(type).p,
                       v, STR_ARG(buf_str(&full)), STR_ARG(w));
        }
        buf_free(&full);
        buf_free(&want);
        buf_free(&got);
    }
    style_engine_free(se);
    doc_free(d);
}

/**
 * Remove ASCII white space and no-break spaces in place.
 * @param b (Buf*)
 * @return (void)
 */
static void squash(Buf* b) {
    size_t j = 0;
    for (size_t i = 0; i < b->n; i++) {
        if ((u8)b->p[i] == 0xC2 && i + 1 < b->n && (u8)b->p[i + 1] == 0xA0) {
            i++;
            continue;
        }
        if ((u8)b->p[i] > ' ')
            b->p[j++] = b->p[i];
    }
    b->n = j;
}

/**
 * A page's text with its list markers, in tree order. false: the page needs scripts or shadow
 * trees.
 * @param path (const char*)
 * @param out (Buf*)
 * @param nli (int*)
 * @return (bool)
 */
static bool flat(const char* path, Buf* out, int* nli) {
    Document* d = load(path);
    if (!d)
        return false;
    StyleEngine* se = engine_for(d);
    bool ok         = true;
    int at          = 0;
    for (Node* n = &d->n; n; n = node_next(n, NULL)) {
        Element *e  = (Element*)n,
                *up = n->parent && n->parent->type == NODE_ELEMENT ? (Element*)n->parent : NULL;
        if (n->type == NODE_ELEMENT && e->tag == T_script)
            ok = false;
        if (n->type == NODE_TEXT && up && up->tag != T_style && up->tag != T_title &&
            up->tag != T_script)
            buf_puts(out, buf_str(&((Text*)n)->data));
        if (n->type != NODE_ELEMENT || e->tag != T_li || !up)
            continue;
        bool first = true;
        for (Node* p = n->prev; p; p = p->prev)
            first &= p->type != NODE_ELEMENT;
        if (first)
            at = (el_has(up, A_start) ? number(el_get(up, A_start)) : 1) - 1;
        at                      = el_has(e, A_value) ? number(el_get(e, A_value)) : at + 1;
        const ComputedStyle* cs = style_of(se, e);
        if (cs->list_str.p)
            buf_puts(out, cs->list_str);
        else
            style_counter(se, e, cs->list_type, at, true, out);
        ++*nli;
    }
    squash(out);
    style_engine_free(se);
    doc_free(d);
    return ok;
}

/**
 * Compare the flattened text of a test page with its reference page, and count the outcome.
 * @param path (const char*)
 * @param ref (const char*)
 * @return (void)
 */
static void reference(const char* path, const char* ref) {
    Buf got = {0}, want = {0};
    int nli = 0, x = 0;
    bool ok = flat(path, &got, &nli), ref_ok = flat(ref, &want, &x);
    if (ok && ref_ok && nli) {
        if (str_eq(buf_str(&got), buf_str(&want)))
            good++;
        else {
            bad++;
            if (verbose)
                printf("%s\n  got  {" STR_FMT "}\n  want {" STR_FMT "}\n", path,
                       STR_ARG(buf_str(&got)), STR_ARG(buf_str(&want)));
        }
    }
    buf_free(&got);
    buf_free(&want);
}

/**
 * Run each HTML test in a directory, as a reference test or as a table of values.
 * @param dir (const char*)
 * @param refs (bool)
 * @return (void)
 */
static void walk(const char* dir, bool refs) {
    DIR* d = opendir(dir);
    if (!d)
        return;
    for (struct dirent* x; (x = readdir(d));) {
        char p[1024], r[1024];
        size_t n = strlen(x->d_name);
        if (n < 6 || strcmp(x->d_name + n - 5, ".html") || strstr(x->d_name, "-ref.") ||
            strstr(x->d_name, "notref"))
            continue;
        snprintf(p, sizeof p, "%s/%s", dir, x->d_name);
        snprintf(r, sizeof r, "%s/%.*s-ref.html", dir, (int)(n - 5), x->d_name);
        if (refs)
            reference(p, r);
        else
            values(p);
    }
    closedir(d);
}

/**
 * Return the text style_counter() gives for value v under css; valid until the next call.
 * @param css (const char*)
 * @param style (const char*)
 * @param v (int)
 * @param marker (bool)
 * @return (const char*)
 */
static const char* text(const char* css, const char* style, int v, bool marker) {
    static char out[4096];
    Document* d = doc_new(true);
    html_parse(d, S("<!doctype html><p>"), true);
    Sheet* s        = sheet_parse(str_c(css), (Str){"", 0}, ORIGIN_AUTHOR);
    StyleEngine* se = style_engine_new(d, NULL, NULL);
    style_set_sheets(se, NULL, &s, 1);
    style_update(se);
    Buf b = {0};
    style_counter(se, d->n.first ? (Element*)d->n.first->next : NULL, atom(str_c(style)), v, marker,
                  &b);
    snprintf(out, sizeof out, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
    style_engine_free(se);
    doc_free(d);
    return out;
}

#define T(css, style, v, want) CHECK_STR(str_c(text(css, style, v, true)), S(want))

/**
 * Check counter algorithms, ranges, padding, fallback, extends cycles and overriding.
 * @return (void)
 */
static void algorithm(void) {
    T("", "decimal", -5, "-5. ");
    T("", "none", 1, "");
    T("", "disc", 3, "\xE2\x80\xA2 ");
    T("", "nope", 3, "3. ");
    T("", "Upper-Roman", 4, "IV. ");
    T("", "upper-roman", 4000, "4000. ");
    T("", "lower-alpha", 0, "0. ");
    T("", "lower-alpha", 703, "aaa. ");
    T("", "decimal-leading-zero", -5, "-5. ");
    T("", "decimal-leading-zero", 5, "05. ");
    T("", "simp-chinese-informal", 6001,
      "\xE5\x85\xAD\xE5\x8D\x83\xE9\x9B\xB6\xE4\xB8\x80\xE3\x80\x81");
    T("", "ethiopic-numeric", 78010092,
      "\xE1\x8D\xB8\xE1\x8D\xB0\xE1\x8D\xBB\xE1\x8D\xA9\xE1\x8D\xBC\xE1\x8D\xBA\xE1\x8D\xAA/ ");
    T("@counter-style a { system: symbolic; symbols: x; negative: '(' ')' }", "a", 3, "xxx. ");
    T("@counter-style a { symbols: x; }", "a", 2147483647, "2147483647. ");
    T("@counter-style a { system: numeric; symbols: '0' '1'; negative: '(' ')'; pad: 6 '_' }", "a",
      -5, "(_101). ");
    T("@counter-style a { system: additive; additive-symbols: 3 c, 2 b; prefix: '<'; suffix: '>' }",
      "a", 1, "<1>");
    T("@counter-style a { system: additive; additive-symbols: 2 c, 3 b }", "a", 2, "2. ");
    T("@counter-style a { system: numeric; symbols: one }", "a", 2, "2. ");
    T("@counter-style a { system: fixed 5; symbols: v w; fallback: upper-alpha }", "a", 6, "w. ");
    T("@counter-style a { system: fixed 5; symbols: v w; fallback: upper-alpha }", "a", 7, "G. ");
    T("@counter-style a { system: extends b; suffix: ']' } @counter-style b { system: extends a; "
      "prefix: '[' }",
      "a", 7, "7]");
    T("@counter-style a { system: fixed; symbols: x; fallback: b } @counter-style b { system: "
      "fixed; symbols: y; fallback: a }",
      "a", 7, "7. ");
    T("@counter-style decimal { system: cyclic; symbols: x }", "decimal", 7, "7. ");
    T("@counter-style upper-roman { system: cyclic; symbols: x }", "upper-roman", 7, "x. ");
    T("@layer l; @counter-style a { system: cyclic; symbols: x } @layer l { @counter-style a { "
      "system: cyclic; symbols: y } }",
      "a", 7, "x. ");
    T("@counter-style a { system: cyclic; symbols: x y; range: 1 2, 5 infinite }", "a", 3, "3. ");
    T("@counter-style a { system: extends lower-alpha; range: 1 2; range: 3 1; range: 1 }", "a", 1,
      "a. ");
    T("@counter-style a { system: additive; additive-symbols: 3 c, 2 b, 1 a; additive-symbols: 1 "
      "x, 2 y, 3 z }",
      "a", 4, "ca. ");
    T("html { direction: rtl }", "disclosure-closed", 1, "\xE2\x97\x82 ");
    T("html { writing-mode: vertical-lr }", "disclosure-open", 1, "\xE2\x96\xB8 ");
}

/**
 * Any combination of descriptors gives some text of bounded length.
 * @param n (int)
 * @return (void)
 */
static void random_rules(int n) {
    static const char* const d[] = {"system: cyclic",
                                    "system: numeric",
                                    "system: alphabetic",
                                    "system: additive",
                                    "system: symbolic",
                                    "system: fixed -3",
                                    "system: fixed 2147483647",
                                    "system: extends b",
                                    "system: extends a",
                                    "system: extends ethiopic-numeric",
                                    "system: extends trad-chinese-formal",
                                    "system: extends hebrew",
                                    "symbols: x",
                                    "symbols: a b c",
                                    "symbols: ''",
                                    "symbols: '' ''",
                                    "additive-symbols: 5 v, 1 i",
                                    "additive-symbols: 1 '', 0 z",
                                    "additive-symbols: 0 z",
                                    "range: infinite infinite",
                                    "range: -5 5, 100 200",
                                    "pad: 9999999 x",
                                    "pad: 7 'ab'",
                                    "negative: '' ')'",
                                    "fallback: b",
                                    "fallback: a",
                                    "fallback: lower-roman",
                                    "prefix: p",
                                    "suffix: s"};
    static const int v[]         = {0, 1, -1, 2, 7, 99, 10000, 2147483647, -2147483647 - 1};
    u32 r                        = 12345;
    for (int i = 0; i < n; i++) {
        char css[1024] = "";
        for (int k = 0; k < 2; k++) {
            strcat(css, k ? "} @counter-style b {" : "@counter-style a {");
            for (int j = 0; j < 5; j++) {
                r = r * 1103515245 + 12345;
                strcat(strcat(css, d[(r >> 16) % ARRAY_LEN(d)]), ";");
            }
        }
        strcat(css, "}");
        r             = r * 1103515245 + 12345;
        const char* t = text(css, "a", v[(r >> 16) % ARRAY_LEN(v)], true);
        CHECK(strlen(t) < 1000);
    }
}

/**
 * Test counter styles with a table, random rules and the WPT css-counter-styles pages.
 * @return (int)
 */
int main(void) {
    verbose = getenv("V") != NULL;
    algorithm();
    random_rules(1000);
    DIR* d = opendir("third_party/wpt/css/css-counter-styles");
    if (d) {
        for (struct dirent* x; (x = readdir(d));)
            if (x->d_name[0] != '.' && strcmp(x->d_name, "ready-made")) {
                char p[512];
                snprintf(p, sizeof p, "third_party/wpt/css/css-counter-styles/%s", x->d_name);
                walk(p, false);
            }
        closedir(d);
        printf("predefined styles: %d values, %d wrong\n", good, bad);
        CHECK(good > 0 && bad == 0);
        good = bad = 0;
        walk("third_party/wpt/css/css-counter-styles/counter-style-at-rule", true);
        printf("reference pages: %d right, %d wrong\n", good, bad);
        CHECK(good >= 28);
    }
    TEST_DONE();
}
