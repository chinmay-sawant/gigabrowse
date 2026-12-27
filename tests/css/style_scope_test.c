#include "../test.h"
#include "../../src/css/engine.h"

static StyleEngine* se;
static Document* d;

/**
 * Return the element with id s, or NULL.
 * @param s (const char*)
 * @return (Element*)
 */
static Element* id(const char* s) { return doc_by_id(d, atom(str_c(s))); }

static u64 m0, c0;

/**
 * Settle styles and remember the engine's match and cascade counters.
 * @return (void)
 */
static void begin(void) {
    style_update(se);
    m0 = se->nmatch;
    c0 = se->ncascade;
}

/**
 * At most this many elements were matched again, and this many styles computed.
 * @param what (const char*)
 * @param most_match (u64)
 * @param most_cascade (u64)
 * @return (void)
 */
static void done(const char* what, u64 most_match, u64 most_cascade) {
    style_update(se);
    u64 m = se->nmatch - m0, c = se->ncascade - c0;
    if (getenv("V") || m > most_match || c > most_cascade)
        printf("  %s: %llu matched (at most %llu), %llu computed (at most %llu)\n", what,
               (unsigned long long)m, (unsigned long long)most_match, (unsigned long long)c,
               (unsigned long long)most_cascade);
    CHECK(m <= most_match && c <= most_cascade);
}

/**
 * Add a class to an element and remove it again, checking the work done by each update.
 * @param what (const char*)
 * @param el (const char*)
 * @param cls (const char*)
 * @param match (u64)
 * @param cascade (u64)
 * @return (void)
 */
static void toggle(const char* what, const char* el, const char* cls, u64 match, u64 cascade) {
    Element* e = id(el);
    char* old  = str_dupz(el_get(e, A_class));
    Str was    = str_c(old);
    Buf b      = {0};
    buf_printf(&b, STR_FMT " %s", STR_ARG(was), cls);
    begin();
    el_set(e, A_class, buf_str(&b));
    done(what, match, cascade);
    begin();
    el_set(e, A_class, was);
    done(what, match, cascade);
    buf_free(&b);
    free(old);
}

/**
 * A class that every rule asks for beside one of its own must not make each element be tested
 * against all of them.
 * @return (void)
 */
static void crowded_class(void) {
    Buf c = {0};
    for (int i = 0; i < 5000; i++)
        buf_printf(&c, ".all.n%d{left:1px}", i);
    Document* doc = doc_new(true);
    html_parse(doc, S("<p class='all n1'>"), true);
    Sheet* s         = sheet_parse(buf_str(&c), S("http://t/"), ORIGIN_AUTHOR);
    StyleEngine* own = style_engine_new(doc, NULL, NULL);
    style_set_sheets(own, &doc->n, &s, 1);
    style_update(own);
    const KeyRange *all = index_find(own->tree->ix, SEL_KEY_CLASS, ATOM("all")),
                   *one = index_find(own->tree->ix, SEL_KEY_CLASS, ATOM("n1000"));
    CHECK(one && one->n <= 32);
    CHECK(!all || all->n <= 32);
    style_engine_free(own);
    sheet_unref(s);
    doc_free(doc);
    buf_free(&c);
}

/**
 * Check how many elements each kind of change matches and cascades again.
 * @return (int)
 */
int main(void) {
    crowded_class();
    Buf h = {0};
    buf_puts(&h, S("<!doctype html><body id=body><header id=head class=head><b "
                   "id=logo>x</b></header><div id=app class=app><ul id=list class=list>"));
    for (int i = 0; i < 1000; i++)
        buf_printf(&h,
                   "<li id=li%d class=item><span class=name>n</span><i class=icon></i><p "
                   "id=p%d>t<b>u</b></p></li>",
                   i, i);
    buf_puts(&h, S("</ul></div><footer id=foot><p class=note>z</p></footer>"));
    d = doc_new(true);
    html_parse(d, buf_str(&h), true);
    Sheet* s =
        sheet_parse(S(".item { padding: 1px } .big { width: 9px } .sel .name { left: 1px } .open > "
                      ".icon { top: 1px } .on + .item { margin: 0 } .err ~ .item { margin: 1px } "
                      ".item:has(.bad) { height: 2px } .app:has(> .flag) .name { top: 2px }"
                      ".dark { color: red } .item:nth-child(odd) { background: #eee } .item:hover "
                      ".icon { opacity: .5 } .item:hover { opacity: .9 } [data-on] { left: 3px } "
                      ".head.stuck { position: fixed } .stuck b { left: 2px } .note:empty { "
                      "display: none } .item:last-child { border: 0 }"
                      "#list.wide .item > p b { width: 1px } .vars { --a: 1 } .uses { width: "
                      "calc(1px * var(--a, 2)) } .notes :not(.item) { right: 1px }"),
                    S("http://t/"), ORIGIN_AUTHOR);
    se = style_engine_new(d, NULL, NULL);
    style_set_sheets(se, &d->n, &s, 1);
    style_update(se);
    CHECK(se->nmatch >= 5000);
    begin();
    done("nothing", 0, 0);
    toggle("a class no rule names, on everything's parent", "body", "zzz", 1, 0);
    toggle("a class of its own", "li500", "big", 1, 2);
    toggle("descendants with a class", "list", "sel", 1001, 1001);
    toggle("the same, one item", "li500", "sel", 2, 2);
    toggle("a child", "li500", "open", 2, 2);
    toggle("next sibling", "li500", "on", 2, 2);
    toggle("later siblings", "li990", "err", 11, 11);
    toggle("inside :has()", "p500", "bad", 2, 3);
    toggle("a long selector whose middle changes", "list", "wide", 1002, 1002);
    toggle("compound with an absent partner", "head", "stuck", 2, 2);
    toggle("inherited: everything below", "list", "dark", 5001, 20);
    toggle("a custom property", "list", "vars", 5001, 20);
    begin();
    el_set(id("li3"), ATOM("data-nope"), S("1"));
    el_set(id("li3"), ATOM("title"), S("1"));
    done("attributes no rule names", 1, 0);
    begin();
    el_set(id("li3"), ATOM("data-on"), S("1"));
    done("an attribute", 1, 2);
    begin();
    el_set_state(id("li500"), EL_HOVER, true);
    done("hover", 2, 3);
    begin();
    el_set_state(id("li500"), EL_HOVER, false);
    el_set_state(id("li501"), EL_HOVER, true);
    done("hover moves on", 4, 4);
    begin();
    el_set_state(id("logo"), EL_HOVER, true);
    el_set_state(id("logo"), EL_FOCUS, true);
    done("states no rule reads there", 1, 1);
    begin();
    decls_set(style_inline(se, id("list")), S("width"), S("7px"), false);
    style_inline_changed(se, id("list"));
    done("style=\"\"", 1, 1);
    begin();
    Element* li = el_new(d, NS_HTML, ATOM("li"));
    el_set(li, A_class, S("item"));
    node_append(&id("list")->n, &li->n);
    done("append to a list with :nth-child(odd) and :last-child", 4, 5);
    begin();
    node_remove(&li->n);
    done("remove it", 2, 3);
    begin();
    node_append(&id("p7")->n, text_new(d, S("more")));
    done("text", 1, 1);
    style_engine_free(se);
    sheet_unref(s);
    doc_free(d);
    buf_free(&h);
    TEST_DONE();
}
