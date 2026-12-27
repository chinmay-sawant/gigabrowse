#include "../test.h"
#include "../../src/css/engine.h"
#include "../../include/cssc.h"

static const CRule rules[] = {
    NAMESPACE(NULL, NS_HTML),
    R(SEL(TAG(p), OR, TAGS(T_ul, T_ol)), D(margin, NUM(0), KW(auto)), DI(display, KW(none))),
    R(SEL(CLASS("btn"), CLASS("alt"), NOT(ATTR(disabled)), CHILD, TAG(a), IS_(hover), PE(before)),
      D(content, STR("a\"b")), D(width, FN(calc, PCT(100), MINUS, PX(6)))),
    R(SEL(TAG(input), ATTR_I(type, "radio"), ADJ, ID("x"), SIB, ANY, NTH_CHILD(2, 1)),
      D(font, PX(14), SLASH, NUM(1.5), KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(IS(CLASS("a"), OR, CLASS("b")), DESC, WHERE(TAG(li))), D(color, RGB(0x005ee6)),
      D(background_image, URL("http://h/a.png"))),
    M(CM_DARK, SEL(ANY), D(color, RGB(0xffffff))),
    M(CM_DARK, SEL(TAG(p)), D(opacity, NUM(.5))),
};
static const char* const text =
    "@namespace \"http://www.w3.org/1999/xhtml\"; p, ul, ol { margin: 0 auto; display: none "
    "!important }"
    ".btn.alt:not([disabled]) > a:hover::before { content: 'a\"b'; width: calc(100% - 6px) } "
    "input[type=radio i] + #x ~ :nth-child(2n+1) { font: 14px/1.5 system-ui, sans-serif }"
    ":is(.a, .b) :where(li) { color: #005ee6; background-image: url(http://h/a.png) } @media "
    "(prefers-color-scheme: dark) { * { color: #fff } p { opacity: .5 } }";

/**
 * Return the element with the given id, or NULL.
 * @param d (Document*)
 * @param id (const char*)
 * @return (Element*)
 */
static Element* el(Document* d, const char* id) { return doc_by_id(d, atom(str_c(id))); }

/**
 * Check that two serializations are equal, printing both when they are not.
 * @param what (const char*)
 * @param a (const Buf*)
 * @param b (const Buf*)
 * @return (void)
 */
static void same_text(const char* what, const Buf* a, const Buf* b) {
    CHECK(str_eq(buf_str(a), buf_str(b)));
    if (!str_eq(buf_str(a), buf_str(b)))
        printf("  %s:\n    table " STR_FMT "\n    text  " STR_FMT "\n", what, STR_ARG(buf_str(a)),
               STR_ARG(buf_str(b)));
}

/**
 * Compare rule tables and decls_put() with the same CSS given as text.
 * @return (int)
 */
int main(void) {
    Sheet *t = sheet_from_table(rules, ARRAY_LEN(rules), ORIGIN_AUTHOR),
          *s = sheet_parse(str_c(text), S(""), ORIGIN_AUTHOR);
    CHECK(sheet_nrules(t) == sheet_nrules(s));
    for (int i = 0; i < sheet_nrules(t) && i < sheet_nrules(s); i++) {
        Buf a = {0}, b = {0};
        rule_text(sheet_rule(t, i), &a);
        rule_text(sheet_rule(s, i), &b);
        same_text("rule", &a, &b);
        const Selector *x = sheet_rule(t, i)->sel, *y = sheet_rule(s, i)->sel;
        CHECK(!x == !y && (!x || x->l.n == y->l.n));
        if (x && y)
            for (int k = 0; k < x->l.n && k < y->l.n; k++)
                CHECK(x->l.v[k].spec == y->l.v[k].spec);
        buf_free(&a);
        buf_free(&b);
    }
    sheet_unref(t);
    sheet_unref(s);

    Decls* d = decls_parse(S("width: 1px; color: red"), S("http://base/x/"));
    CHECK(decls_put(d, PROP_width, (const CVal[]){PX(12.5), {0}}));
    CHECK(!decls_put(d, PROP_width, (const CVal[]){KW(solid), {0}}));
    CHECK(decls_put(d, PROP_background_image, (const CVal[]){URL("a.png"), {0}}));
    for (int i = 0; i < 20000; i++)
        decls_put(d, PROP_transform, (const CVal[]){FN(translate, PX(i), COMMA, NUM(0)), {0}});
    Buf a = {0}, b = {0};
    decls_text(d, &a);
    Decls* e = decls_parse(S("width: 1px; color: red"), S("http://base/x/"));
    CHECK(decls_set(e, S("width"), S("12.5px"), false) &&
          decls_set(e, S("background-image"), S("url(a.png)"), false) &&
          decls_set(e, S("transform"), S("translate(19999px, 0)"), false));
    decls_text(e, &b);
    decls_free(e);
    same_text("decls_put", &a, &b);
    CHECK(d->own.total < 1 << 20);
    decls_free(d);

    ComputedStyle* cs = style_from_table((const CDecl[]){D(font, PX(10), KW(sans_serif)), {0}});
    CHECK(cs && cs->font_size == 10);
    style_unref(cs);

    Sheet* ff = sheet_new_font_face(S("http://base/"), true);
    CHECK(sheet_nrules(ff) == 1);
    CHECK(rule_type(sheet_rule(ff, 0)) == RULE_FONT_FACE && rule_decls(sheet_rule(ff, 0)));
    sheet_unref(ff);

    Document* doc = doc_new(false);
    html_parse(doc, S("<!doctype html><div class=a><ul><li id=l>x</ul></div><p id=p>"), false);
    StyleEngine* se = style_engine_new(doc, NULL, NULL);
    Sheet* in       = sheet_from_table(rules, ARRAY_LEN(rules), ORIGIN_AUTHOR);
    style_set_sheets(se, NULL, &in, 1);
    style_inline_table(se, el(doc, "l"), (const CDecl[]){D(height, PX(7)), {0}});
    style_update(se);
    CHECK_STR(el_get(el(doc, "l"), A_style), S("height: 7px;"));
    style_engine_free(se);
    sheet_unref(in);
    buf_free(&a);
    buf_free(&b);
    TEST_DONE();
}
