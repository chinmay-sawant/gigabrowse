#include "../test.h"
#include "css.h"
#include <math.h>

typedef struct Fix {
    Document* d;
    StyleEngine* se;
    FontSet* fs;
    Sheet* sheet;
} Fix;

/**
 * Make a small document with one author sheet.
 * @param css (const char*)
 * @return (Fix) end it with fix_end()
 */
static Fix fix_new(const char* css) {
    Fix f = {.d = doc_new(true), .fs = fontset_new()};
    html_parse(f.d, S("<body>text"), true);
    f.se = style_engine_new(f.d, f.fs, NULL);
    style_set_env(
        f.se, &(MediaEnv){.width = 800, .height = 1000, .dpr = 1, .page_zoom = 1, .print = true});
    f.sheet = sheet_parse(str_c(css), S("http://t/"), ORIGIN_AUTHOR);
    style_set_sheets(f.se, &f.d->n, &f.sheet, 1);
    style_update(f.se);
    return f;
}

/**
 * Free a fixture.
 * @param f (Fix*)
 * @return (void)
 */
static void fix_end(Fix* f) {
    style_engine_free(f->se);
    sheet_unref(f->sheet);
    fontset_free(f->fs);
    doc_free(f->d);
}

/**
 * Return the top margin a page gets.
 * @param f (Fix*)
 * @param q (PageQuery)
 * @return (f32)
 */
static f32 top_margin(Fix* f, PageQuery q) {
    PageStyle p;
    style_page(f->se, &q, &p);
    const f32 v = p.cs->margin[0].kind == LEN_PX ? p.cs->margin[0].v : -1;
    style_page_free(&p);
    return v;
}

/**
 * Compare with some room for rounding.
 * @param a (f32)
 * @param b (f32)
 * @return (bool)
 */
static bool near(f32 a, f32 b) { return fabsf(a - b) < 0.1f; }

/**
 * Check which rule wins for which page.
 * @return (void)
 */
static void test_page_rules_are_chosen_by_name_and_kind(void) {
    Fix f           = fix_new("@page wide:first { margin: 7px }"
                                        "@page wide { margin: 6px }"
                                        "@page :blank { margin: 5px }"
                                        "@page :first { margin: 4px }"
                                        "@page :left { margin: 3px }"
                                        "@page { margin: 2px }");
    const Atom wide = atom(S("wide"));
    CHECK(near(top_margin(&f, (PageQuery){0}), 2));
    CHECK(near(top_margin(&f, (PageQuery){.left = true}), 3));
    CHECK(near(top_margin(&f, (PageQuery){.first = true, .left = true}), 4));
    CHECK(near(top_margin(&f, (PageQuery){.blank = true, .left = true}), 5));
    CHECK(near(top_margin(&f, (PageQuery){.name = wide, .left = true}), 6));
    CHECK(near(top_margin(&f, (PageQuery){.name = wide, .first = true}), 7));
    CHECK(near(top_margin(&f, (PageQuery){.name = atom(S("Wide"))}), 2));
    fix_end(&f);
}

/**
 * Check that media and !important count.
 * @return (void)
 */
static void test_page_rules_heed_media_layers_and_importance(void) {
    Fix f = fix_new("@media screen { @page { margin: 1px } }"
                    "@media print { @page { margin-top: 2px } }"
                    "@page { margin-bottom: 9px !important }"
                    "@page :first { margin-bottom: 1px }");
    PageStyle p;
    style_page(f.se, &(PageQuery){.first = true}, &p);
    CHECK(near(p.cs->margin[0].v, 2));
    CHECK(near(p.cs->margin[2].v, 9));
    style_page_free(&p);
    fix_end(&f);
}

/**
 * Work out the size of the page for a value of `size`.
 * @param v (const char*)
 * @return (PageStyle) without styles
 */
static PageStyle size_of(const char* v) {
    char css[128];
    snprintf(css, sizeof css, "html { font-size: 20px } @page { size: %s }", v);
    Fix f = fix_new(css);
    PageStyle p;
    style_page(f.se, &(PageQuery){0}, &p);
    const PageStyle out = {.w = p.w, .h = p.h, .lies = p.lies};
    style_page_free(&p);
    fix_end(&f);
    return out;
}

/**
 * Check the values of size.
 * @return (void)
 */
static void test_page_sizes(void) {
    PageStyle p = size_of("a4");
    CHECK(near(p.w, 793.7f) && near(p.h, 1122.5f));
    p = size_of("landscape letter");
    CHECK(near(p.w, 1056) && near(p.h, 816) && p.lies == PAGE_LANDSCAPE);
    p = size_of("5in 3in");
    CHECK(near(p.w, 480) && near(p.h, 288));
    p = size_of("10em");
    CHECK(near(p.w, 200) && near(p.h, 200));
    p = size_of("landscape");
    CHECK(p.w == 0 && p.lies == PAGE_LANDSCAPE);
    p = size_of("auto");
    CHECK(p.w == 0 && !p.lies);
    p = size_of("-1in 2in");
    CHECK(p.w == 0);
}

/**
 * Check the boxes in the margins.
 * @return (void)
 */
static void test_page_margin_boxes(void) {
    Fix f = fix_new("@page { color: rgb(1 2 3); @top-left { content: 'a' counter(page) }"
                    "@top-center { color: red } @bottom-right { content: none }"
                    "@LEFT-middle { content: 'm'; width: 40px } @nowhere { content: 'x' } }"
                    "@page :first { @top-left { content: 'b' } }");
    PageStyle p;
    style_page(f.se, &(PageQuery){0}, &p);
    int n = 0;
    for (int i = 0; i < PAGE_BOXES; i++)
        n += p.boxes[i] != NULL;
    CHECK(n == 2);
    CHECK(p.boxes[1] && p.boxes[1]->content.n == 2);
    CHECK(p.boxes[14] && near(p.boxes[14]->width.v, 40));
    CHECK(p.boxes[14] && near(p.boxes[14]->color.b * 255, 3));
    style_page_free(&p);
    style_page(f.se, &(PageQuery){.first = true}, &p);
    CHECK(p.boxes[1] && p.boxes[1]->content.n == 1);
    style_page_free(&p);
    fix_end(&f);
}

/**
 * Check the text of a rule as scripts read it.
 * @return (void)
 */
static void test_page_rules_are_written_out(void) {
    Sheet* s = sheet_parse(S("@page a:left{margin:1px;@Top-Left{content:'x'}color:red}"),
                           S("http://t/"), ORIGIN_AUTHOR);
    CHECK(sheet_nrules(s) == 1);
    Buf b = {0};
    rule_text(sheet_rule(s, 0), &b);
    CHECK_STR(buf_str(&b),
              S("@page a:left { margin: 1px; color: red; @top-left { content: \"x\"; } }"));
    buf_free(&b);
    sheet_unref(s);
}

/**
 * Check a document without rules for pages.
 * @return (void)
 */
static void test_page_without_rules_or_root(void) {
    Fix f = fix_new("");
    PageStyle p;
    style_page(f.se, &(PageQuery){0}, &p);
    CHECK(p.cs && p.w == 0 && near(p.cs->margin[0].v, 0));
    style_page_free(&p);
    ComputedStyle* cs = style_blank(f.se, style_of(f.se, doc_element(f.d)));
    CHECK(cs && cs->position == 0);
    style_unref(cs);
    fix_end(&f);
}

/**
 * Test @page.
 * @return (int)
 */
int main(void) {
    test_page_rules_are_chosen_by_name_and_kind();
    test_page_rules_heed_media_layers_and_importance();
    test_page_sizes();
    test_page_margin_boxes();
    test_page_rules_are_written_out();
    test_page_without_rules_or_root();
    TEST_DONE();
}
