#include "../test.h"
#include "css.h"

/**
 * Tell whether prop computes to want on e, printing the value when it does not.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param prop (const char*)
 * @param want (const char*)
 * @return (bool)
 */
static bool computes(StyleEngine* se, Element* e, const char* prop, const char* want) {
    Buf b   = {0};
    bool ok = style_serialize(se, style_of(se, e), str_c(prop), NULL, &b) &&
              str_eq(buf_str(&b), str_c(want));
    if (!ok)
        fprintf(stderr, "%s: got " STR_FMT ", want %s\n", prop, STR_ARG(buf_str(&b)), want);
    buf_free(&b);
    return ok;
}

/**
 * Test the CSS values SVG adds and the styles of use instances.
 * @return (int)
 */
int main(void) {
    Document* d = doc_new(false);
    Str err     = {0};
    CHECK(xml_parse(d,
                    S("<svg xmlns='http://www.w3.org/2000/svg'><g id='g' fill='red'><path id='p' "
                      "stroke='inherit'/></g><rect id='r'/><use id='u' fill='lime' "
                      "stroke='blue'/><linearGradient id='l'/><g id='t' "
                      "transform='scale(0.000123456)'/></svg>"),
                    &err));
    FontSet* fs     = fontset_new();
    StyleEngine* se = style_engine_new(d, fs, NULL);
    style_set_env(se, &(MediaEnv){.width = 100, .height = 100, .dpr = 1, .page_zoom = 1});
    Sheet* s = sheet_parse(S("#r{fill:context-fill;stroke:context-stroke;filter:blur(2px) "
                             "url(#f);dominant-baseline:text-before-edge} g #p{stroke-width:7} "
                             "#t{--c:blue;fill:var(--c)} #t{fill:red;fill:revert-rule}"),
                           (Str){0}, ORIGIN_AUTHOR);
    style_set_sheets(se, &d->n, &s, 1);
    style_update(se);
    Element *r = doc_by_id(d, atom(S("r"))), *p = doc_by_id(d, atom(S("p"))),
            *u = doc_by_id(d, atom(S("u")));
    CHECK(computes(se, r, "fill", "context-fill"));
    CHECK(computes(se, r, "stroke", "context-stroke"));
    CHECK(computes(se, r, "filter", "blur(2px) url(\"#f\")"));
    CHECK(computes(se, r, "dominant-baseline", "text-before-edge"));
    CHECK(style_of(se, r)->fill_kind == 3 && style_of(se, r)->stroke_kind == 4);
    CHECK(style_of(se, r)->nfilter == 2 && style_of(se, r)->filter[1].kind == FILTER_URL);
    CHECK(computes(se, doc_by_id(d, atom(S("l"))), "transform-origin", "0px 0px"));
    const Transform* t = style_of(se, doc_by_id(d, atom(S("t"))))->transform;
    CHECK(t && t->v[0] > 0.00012345f && t->v[0] < 0.00012346f);
    CHECK(style_of(se, doc_by_id(d, atom(S("t"))))->fill.b == 1);
    ComputedStyle* i = style_of_instance(se, p, style_of(se, u));
    CHECK(i && i->fill_kind == 1 && i->fill.g == 1 && i->fill.r == 0 && i->stroke_kind == 1 &&
          i->stroke.b == 1 && i->stroke_width.v == 7);
    style_unref(i);
    CHECK(style_of(se, p)->fill.r == 1);
    Buf b    = {0};
    Decls* q = decls_parse(S("stroke-width:1e90"), (Str){0});
    decls_get(q, S("stroke-width"), &b);
    CHECK(b.n > 20);
    buf_free(&b);
    decls_free(q);
    style_engine_free(se);
    sheet_unref(s);
    doc_free(d);
    fontset_free(fs);
    TEST_DONE();
}
