#include "xpath.h"
#include "../test.h"
#include <math.h>

/**
 * Resolve the prefixes of this test, counting calls in the int at ud when given.
 * @param ud (void*)
 * @param p (Str)
 * @param uri (Atom*)
 * @return (bool)
 */
static bool resolve(void* ud, Str p, Atom* uri) {
    static const char* const map[][2] = {{"html", "http://www.w3.org/1999/xhtml"},
                                         {"svg", "http://www.w3.org/2000/svg"},
                                         {"xlink", "http://www.w3.org/1999/xlink"},
                                         {"xml", "http://www.w3.org/XML/1998/namespace"},
                                         {"u", "urn:u"},
                                         {"none", ""}};
    if (ud)
        ++*(int*)ud;
    for (size_t i = 0; i < ARRAY_LEN(map); i++)
        if (str_eq(p, str_c(map[i][0]))) {
            *uri = atom(str_c(map[i][1]));
            return true;
        }
    return false;
}

/**
 * Compile and evaluate an expression that must be valid; the caller frees the value.
 * @param expr (const char*)
 * @param c (XPathNode)
 * @param v (XPathValue*)
 * @return (bool)
 */
static bool run(const char* expr, XPathNode c, XPathValue* v) {
    const char* exc = NULL;
    XPathExpr* e    = xpath_compile(str_c(expr), resolve, NULL, &exc);
    *v              = (XPathValue){0};
    if (!e) {
        fprintf(stderr, "%s: %s\n", expr, exc);
        CHECK(!"compiles");
        return false;
    }
    CHECK(!exc);
    bool ok = xpath_eval(e, c, v);
    CHECK(ok);
    xpath_free(e);
    return ok;
}

/**
 * Return a DOM node as an XPath context node.
 * @param n (const void*)
 * @return (XPathNode)
 */
static XPathNode at(const void* n) { return (XPathNode){(Node*)(uintptr_t)n, NULL}; }

/**
 * The value as a string; node-sets as the names (or #type) of their nodes, with an id when there is
 * one.
 * @param v (const XPathValue*)
 * @param b (Buf*)
 * @return (void)
 */
static void shown(const XPathValue* v, Buf* b) {
    if (v->type != XPATH_NODESET) {
        xpath_to_string(v, b);
        return;
    }
    for (size_t i = 0; i < v->nodes.n; i++) {
        XPathNode n = v->nodes.p[i];
        if (i)
            buf_putc(b, ' ');
        if (n.attr) {
            buf_putc(b, '@');
            buf_puts(b, atom_str(n.attr->name));
            continue;
        }
        switch (n.node->type) {
        case NODE_ELEMENT: {
            Str id = el_get((Element*)n.node, A_id);
            buf_puts(b, atom_str(((Element*)n.node)->tag));
            if (id.n) {
                buf_putc(b, '#');
                buf_puts(b, id);
            }
            break;
        }
        case NODE_TEXT:
            buf_puts(b, S("#text"));
            break;
        case NODE_CDATA:
            buf_puts(b, S("#cdata"));
            break;
        case NODE_COMMENT:
            buf_puts(b, S("#comment"));
            break;
        case NODE_PI:
            buf_puts(b, S("#pi"));
            break;
        case NODE_DOCUMENT:
            buf_puts(b, S("#document"));
            break;
        default:
            buf_puts(b, S("#other"));
            break;
        }
    }
}

/**
 * Check the value of an expression, printed by shown(), for a context node.
 * @param ctx (const void*)
 * @param expr (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void is(const void* ctx, const char* expr, const char* want) {
    XPathValue v;
    Buf b = {0};
    run(expr, at(ctx), &v);
    shown(&v, &b);
    if (!str_eq(buf_str(&b), str_c(want)))
        fprintf(stderr, "%s\n", expr);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    xpath_value_free(&v);
}

/**
 * Check that an expression is refused with the named exception.
 * @param expr (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void throws(const char* expr, const char* want) {
    const char* exc = NULL;
    XPathExpr* e    = xpath_compile(str_c(expr), resolve, NULL, &exc);
    if (e)
        fprintf(stderr, "accepted: %s\n", expr);
    CHECK(!e);
    CHECK_STR(str_c(exc ? exc : ""), str_c(want));
    xpath_free(e);
}

/**
 * Check that an expression is refused with a SyntaxError.
 * @param expr (const char*)
 * @return (void)
 */
static void syntax(const char* expr) { throws(expr, "SyntaxError"); }

/**
 * Parse well-formed XML into a new document, owned by the caller.
 * @param s (const char*)
 * @return (Document*)
 */
static Document* xml(const char* s) {
    Document* d = doc_new(false);
    CHECK(xml_parse(d, str_c(s), NULL));
    return d;
}

/**
 * Parse HTML into a new document, owned by the caller.
 * @param s (const char*)
 * @return (Document*)
 */
static Document* html(const char* s) {
    Document* d = doc_new(true);
    html_parse(d, str_c(s), false);
    return d;
}

/**
 * Return the element with id s, which must exist.
 * @param d (Document*)
 * @param s (const char*)
 * @return (Element*)
 */
static Element* id(Document* d, const char* s) {
    Element* e = doc_by_id(d, atom(str_c(s)));
    CHECK(e);
    return e;
}

/**
 * Check literals, operators, precedence and names that look like operators.
 * @param a (Element*) - document element of grammar()
 * @return (void)
 */
static void valid_syntax(Element* a) {
    is(a, " 'a\"bc' ", "a\"bc");
    is(a, " \"a'bc\" ", "a'bc");
    is(a, " \t\r\n.\r\n\t ", "a");
    syntax(" \xE2\x80\x99xyz\xE2\x80\x99 ");
    syntax("\x0B\x0C .");
    syntax("\x0E\x0F .");
    syntax("\xE3\x80\x80 .");
    syntax("\xE2\x80\xA9 .");
    is(a, "2+3*4-1", "13");
    is(a, "(2+3)*4", "20");
    is(a, "10 - 2 - 3", "5");
    is(a, "12 div 2 div 3", "2");
    is(a, "7 mod 4 mod 2", "1");
    is(a, "1<2", "true");
    is(a, "3 > 2 > 1", "false");
    is(a, "1 = 1 = 1", "true");
    is(a, "1 or 1 and 0", "true");
    is(a, "--1", "1");
    is(a, "---1", "-1");
    is(a, "2--1", "3");
    is(a, "- 2 * 3", "-6");
    is(a, "4div 2", "2");
    is(a, "div", "div");
    is(a, "mod", "mod");
    is(a, "count(div)div count(mod)", "1");
    is(a, "count(*) * count(*)", "9");
    is(a, "count(*)*3", "9");
    is(a, "2*count(*)", "6");
    is(a, "*", "b div mod");
    is(a, "div | mod | b", "b div mod");
    is(a, "- count(b | div)", "-2");
    is(a, "/", "#document");
    is(a, "/ = 1", "false");
    is(a, "/ | b", "#document b");
    is(a, "/a", "a");
    is(a, "/ a / b", "b");
    is(a, "//b", "b");
    is(a, "/child::a/child::*[ 2 ]", "div");
    is(a, "child :: b", "b");
    is(a, "self :: node ( )", "a");
    is(a, "b/..", "a");
    is(a, "b/.", "b");
    is(a, "(b)", "b");
    is(a, "((b))/..", "a");
    is(a, "(b)[1]/../div", "div");
    is(a, ".5", "0.5");
    is(a, "5.", "5");
    is(a, "5. + 1", "6");
    is(a, "string(1.50)", "1.5");
    is(a, "true()", "true");
    is(a, "true ( )", "true");
    is(a, "''", "");
    is(a, "node", "");
    is(a, "text", "");
    is(a, "or", "");
    is(a, "or or or", "false");
    is(a, "and and and", "false");
    is(a, "b and mod", "true");
    is(a, "count | string", "");
    is(a, "none:a", "");
    is(a, "/none:a", "a");
    is(a, "u:*", "");
}

/**
 * Check what must be refused with a SyntaxError.
 * @return (void)
 */
static void invalid_syntax(void) {
    static const char* const bad[] = {"",
                                      " ",
                                      "(",
                                      ")",
                                      "()",
                                      "a b",
                                      "a/",
                                      "//",
                                      "a//",
                                      "/a/",
                                      "[1]",
                                      "a[",
                                      "a[]",
                                      "a[1",
                                      "a]",
                                      "..[1]",
                                      ".[1]",
                                      "a::b",
                                      "child::",
                                      "@",
                                      "@@a",
                                      "a@b",
                                      "@a::b",
                                      "attribute::@a",
                                      "'x",
                                      "\"x",
                                      "'x\"",
                                      "1.2.3",
                                      "1 2",
                                      "1e3",
                                      "+1",
                                      "a+",
                                      "a=",
                                      "=a",
                                      "a==b",
                                      "a!b",
                                      "a!",
                                      "a<>b",
                                      "a||b",
                                      "a|",
                                      "|a",
                                      "1|a",
                                      "a|1",
                                      "$",
                                      "$1",
                                      "$ ",
                                      "a:",
                                      ":a",
                                      "a: b",
                                      "a :b",
                                      "*:a",
                                      "u:",
                                      "f()",
                                      "count()",
                                      "count(1)",
                                      "count(a,b)",
                                      "count('a')",
                                      "sum(1)",
                                      "name(1)",
                                      "last(1)",
                                      "true(1)",
                                      "concat('a')",
                                      "substring('a')",
                                      "substring('a',1,2,3)",
                                      "not()",
                                      "translate('a','b')",
                                      "id()",
                                      "lang()",
                                      "string(1,2)",
                                      "1[1]",
                                      "'a'/b",
                                      "true()/a",
                                      "string(.)[1]",
                                      "node(1)",
                                      "text(1)",
                                      "text('a')",
                                      "comment('a')",
                                      "processing-instruction(a)",
                                      "processing-instruction('a'",
                                      "node(",
                                      "a/1",
                                      "a/'b'",
                                      "a/(b)",
                                      "a/count(b)",
                                      "Count(a)",
                                      "u:count(a)",
                                      "a,b",
                                      "#",
                                      "a#",
                                      "a;",
                                      "\\",
                                      "a\\b",
                                      "&",
                                      "a&b",
                                      "a[1]]",
                                      "..a",
                                      "...",
                                      ".a",
                                      "/..a",
                                      "-",
                                      "1 -",
                                      "a or",
                                      "or a",
                                      "a and or b c",
                                      "a/ /b",
                                      "a///b",
                                      "child::child::a"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        syntax(bad[i]);
}

/**
 * Check namespace prefixes, and variables, of which none is ever bound.
 * @param a (Element*) - document element of grammar()
 * @return (void)
 */
static void prefixes_and_variables(Element* a) {
    throws("nope:a", "NamespaceError");
    throws("//nope:*", "NamespaceError");
    throws("@nope:a", "NamespaceError");
    const char* exc = NULL;
    CHECK(!xpath_compile(S("xml:a"), NULL, NULL, &exc) && exc &&
          str_eq(str_c(exc), S("NamespaceError")));
    CHECK(!xpath_compile(S("a\0b"), NULL, NULL, NULL));
    int calls = 0;
    xpath_free(xpath_compile(S("/u:bar"), resolve, &calls, &exc));
    CHECK(calls == 1 && !exc);
    static const char* const vars[] = {
        "$foo",   "any[$any]", "*[$any]",      "$a/b",    "$a[1]",
        "$u:a",   "$a | b",    "count(*[$x])", "1 + $a",  "concat('a', $b)",
        "id($x)", "not($x)",   "- $x",         "$a = $b", "true() and $x"};
    for (size_t i = 0; i < ARRAY_LEN(vars); i++) {
        XPathExpr* e = xpath_compile(str_c(vars[i]), resolve, NULL, &exc);
        XPathValue v;
        CHECK(e);
        if (e)
            CHECK(xpath_eval(e, at(a), &v) == (i == 1));
        xpath_value_free(&v);
        xpath_free(e);
    }
}

/**
 * Check operators, precedence, names that look like operators, and syntax errors.
 * @return (void)
 */
static void grammar(void) {
    Document* d = xml("<a><b/><div/><mod/></a>");
    Element* a  = doc_element(d);
    valid_syntax(a);
    invalid_syntax();
    prefixes_and_variables(a);
    doc_free(d);
}

/**
 * Check every axis and node test from elements and attributes.
 * @param d (Document*) - document of axes()
 * @return (void)
 */
static void each_axis(Document* d) {
    Element *r = doc_element(d), *b2 = id(d, "b2");
    is(d, "node()", "#pi r#r #comment");
    is(d, "/node()", "#pi r#r #comment");
    is(d, "//node()[not(self::*)]", "#pi #text #comment #cdata #pi #comment");
    is(r, "..", "#document");
    is(r, "../..", "");
    is(r, "node()", "a#a1 #comment a#a2 #pi");
    is(r, "//text()", "#text #cdata");
    is(r, "//comment()", "#comment #comment");
    is(r, "//processing-instruction()", "#pi #pi");
    is(r, "//processing-instruction('q')", "#pi");
    is(r, "//processing-instruction('')", "");
    is(r, "string(processing-instruction())", "z");
    is(b2, "self::b", "b#b2");
    is(b2, "self::a", "");
    is(b2, "ancestor::*", "r#r a#a1");
    is(b2, "ancestor::node()", "#document r#r a#a1");
    is(b2, "ancestor-or-self::*", "r#r a#a1 b#b2");
    is(b2, "ancestor::*[1]", "a#a1");
    is(b2, "ancestor::*[last()]", "r#r");
    is(b2, "(ancestor::*)[1]", "r#r");
    is(b2, "ancestor-or-self::*[position() < 3]", "a#a1 b#b2");
    is(b2, "preceding-sibling::node()", "b#b1 #text");
    is(b2, "preceding-sibling::node()[1]", "#text");
    is(b2, "following-sibling::*", "");
    is(r, "a[1]/following-sibling::node()", "#comment a#a2 #pi");
    is(b2, "following::node()", "#comment a#a2 b#b3 #cdata #pi #comment");
    is(b2, "following::*[1]", "a#a2");
    is(id(d, "c1"), "following::b", "b#b3");
    is(id(d, "b3"), "preceding::*", "a#a1 b#b1 b#b2 c#c1");
    is(id(d, "b3"), "preceding::*[1]", "c#c1");
    is(id(d, "b3"), "preceding::node()[last()]", "#pi");
    is(r, "descendant::b", "b#b1 b#b2 b#b3");
    is(r, "descendant-or-self::*[1]", "r#r");
    is(b2, "descendant::*", "c#c1");
    is(b2, "descendant::b", "");
    is(r, "a/@*", "@id @x @y @id");
    is(r, "a/@x", "@x");
    is(r, "a/attribute::node()", "@id @x @y @id");
    is(r, "a/@x/..", "a#a1");
    is(r, "a/@*/parent::*", "a#a1 a#a2");
    is(r, "a/@x/ancestor::*", "r#r a#a1");
    is(r, "a/@x/ancestor-or-self::node()", "#document r#r a#a1 @x");
    is(r, "a/@x/self::node()", "@x");
    is(r, "a/@x/self::*", "");
    is(r, "a/@x/self::x", "");
    is(r, "a/@x/node()", "");
    is(r, "a/@x/descendant-or-self::node()", "@x");
    is(r, "a/@x/following::*[1]", "b#b1");
    is(r, "a/@x/preceding::node()", "#pi");
    is(r, "a/@x/following-sibling::node()", "");
    is(r, "a/@text()", "");
    is(r, "a/namespace::*", "");
    is(r, "@id | . | a/@y | a", "r#r @id a#a1 @y a#a2");
}

/**
 * Check positions in predicates, and results of steps from many nodes.
 * @param r (Element*) - document element of axes()
 * @return (void)
 */
static void positions(Element* r) {
    is(r, "//b[1]", "b#b1 b#b3");
    is(r, "(//b)[1]", "b#b1");
    is(r, "//b[last()]", "b#b2 b#b3");
    is(r, "/descendant::b[1]", "b#b1");
    is(r, "(//b)[last()]", "b#b3");
    is(r, "//b[position()=2]", "b#b2");
    is(r, "a[@x][1]", "a#a1");
    is(r, "a[1][@x]", "a#a1");
    is(r, "a[2][@x]", "");
    is(r, "a[b[c]]", "a#a1");
    is(r, "a[1.5]", "");
    is(r, "a[0]", "");
    is(r, "a[-1]", "");
    is(r, "a[1 div 0]", "");
    is(r, "a['x']", "a#a1 a#a2");
    is(r, "a['']", "");
    is(r, "a[count(b)]", "");
    is(r, "a[count(b) = 1]", "a#a2");
    is(r, "a[true()][2]", "a#a2");
    is(r, "//*[last()]", "r#r b#b2 c#c1 a#a2 b#b3");
    is(r, "(b | a | .//c)[last()]", "a#a2");
    is(r, "a/b/..", "a#a1 a#a2");
    is(r, "//*/ancestor::*", "r#r a#a1 b#b2 a#a2");
    is(r, "//*/following::*", "b#b2 c#c1 a#a2 b#b3");
    is(r, "//*/preceding::*", "a#a1 b#b1 b#b2 c#c1");
    is(r, "//*/following-sibling::*", "b#b2 a#a2");
    is(r, "//*/preceding-sibling::*", "a#a1 b#b1");
    is(r, "//*//*", "a#a1 b#b1 b#b2 c#c1 a#a2 b#b3");
    is(r, "//*/descendant-or-self::*[1]", "r#r a#a1 b#b1 b#b2 c#c1 a#a2 b#b3");
    is(r, "//b/ancestor::*[1]", "a#a1 a#a2");
}

/**
 * Check an attribute without an element, and attributes as contexts.
 * @param d (Document*) - document of axes()
 * @return (void)
 */
static void attribute_contexts(Document* d) {
    static const char* const orphan[] = {"..",
                                         "parent",
                                         "ancestor::*",
                                         "ancestor-or-self::*",
                                         "following::*",
                                         "preceding::*",
                                         "/",
                                         "//a",
                                         "id('a1')",
                                         "@*",
                                         "following-sibling::node()",
                                         "descendant::node()"};
    Attr lone = {.name = atom(S("foo")), .local = atom(S("foo")), .value = S("v")};
    for (size_t i = 0; i < ARRAY_LEN(orphan); i++) {
        XPathValue v;
        run(orphan[i], (XPathNode){NULL, &lone}, &v);
        CHECK(v.type == XPATH_NODESET && !v.nodes.n);
        xpath_value_free(&v);
    }
    static const char* const own[][2] = {{"string()", "v"},
                                         {"name()", "foo"},
                                         {".", "@foo"},
                                         {"self::node()", "@foo"},
                                         {"ancestor-or-self::node()", "@foo"},
                                         {"lang('en')", "false"},
                                         {"string-length()", "1"},
                                         {"count(.|.)", "1"}};
    for (size_t i = 0; i < ARRAY_LEN(own); i++) {
        XPathValue v;
        Buf b = {0};
        run(own[i][0], (XPathNode){NULL, &lone}, &v);
        shown(&v, &b);
        CHECK_STR(buf_str(&b), str_c(own[i][1]));
        buf_free(&b);
        xpath_value_free(&v);
    }
    XPathValue v;
    run("/", (XPathNode){&id(d, "a1")->n, &id(d, "a1")->attrs.p[1]}, &v);
    CHECK(v.nodes.n == 1 && v.nodes.p[0].node == &d->n);
    xpath_value_free(&v);
}

/**
 * Check that "/" is the root of a tree without a document and of a shadow tree.
 * @return (void)
 */
static void other_roots(void) {
    Document* d  = xml("<r/>");
    Element *top = el_new(d, NS_NONE, atom(S("top"))), *kid = el_new(d, NS_NONE, atom(S("kid")));
    node_append(&top->n, &kid->n);
    el_set(kid, A_id, S("k"));
    is(kid, "/", "top");
    is(kid, "//kid", "kid#k");
    is(kid, "id('k')", "kid#k");
    is(kid, "/kid", "kid#k");
    is(kid, "/top", "");
    doc_free(d);
    d             = html("<div id=host><p></p></div>");
    Node* sr      = shadow_attach(id(d, "host"), false);
    Element* span = el_new(d, NS_HTML, atom(S("span")));
    node_append(sr, &span->n);
    XPathValue v;
    run("/", at(span), &v);
    CHECK(v.nodes.n == 1 && v.nodes.p[0].node == sr);
    xpath_value_free(&v);
    is(span, "//span", "span");
    is(span, "//p", "");
    is(d, "//span", "");
    doc_free(d);
}

/**
 * Check all axes with positions in document and reverse order, and node tests.
 * @return (void)
 */
static void axes(void) {
    Document* d =
        xml("<!DOCTYPE r><?p x?><r id='r'><a id='a1' x='1' y='2'><b id='b1'/>t<b id='b2'><c "
            "id='c1'/></b></a><!--n--><a id='a2'><b id='b3'/><![CDATA[u]]></a><?q z?></r><!--e-->");
    each_axis(d);
    positions(doc_element(d));
    attribute_contexts(d);
    doc_free(d);
    other_roots();
}

/**
 * Check functions on node sets, names, ids and languages.
 * @param r (Element*) - document element of functions()
 * @return (void)
 */
static void node_functions(Element* r) {
    is(r, "count(n)", "3");
    is(r, "sum(n)", "6.5");
    is(r, "sum(zz)", "0");
    is(r, "sum(*)", "NaN");
    is(r, "number(n)", "1");
    is(r, "number(zz)", "NaN");
    is(r, "string(zz)", "");
    is(r, "string(n)", "1");
    is(r, "name(*[4])", "g:m");
    is(r, "local-name(*[4])", "m");
    is(r, "namespace-uri(*[4])", "urn:g");
    is(r, "name(*[4]/@*)", "g:d");
    is(r, "local-name(*[4]/@*)", "d");
    is(r, "namespace-uri(*[4]/@*)", "urn:g");
    is(r, "name()", "r");
    is(r, "name(/)", "");
    is(r, "name(zz)", "");
    is(r, "name(processing-instruction())", "pi");
    is(r, "name(n/text())", "");
    is(r, "namespace-uri()", "");
    is(r, "id('i1')", "e#i1");
    is(r, "id('i2 i1  nope')", "e#i1 e#i2");
    is(r, "id('')", "");
    is(r, "id(' i1 ')", "e#i1");
    is(r, "id('I1')", "");
    is(r, "id(s)", "e#i1 e#i2");
    is(r, "id(s)/..", "r");
    is(r, "id('i1')[1]", "e#i1");
    is(r, "lang('ja')", "true");
    is(r, "lang('JA')", "true");
    is(r, "lang('j')", "false");
    is(r, "lang('ja-jp')", "false");
    is(r, "lang('')", "false");
    is(r, "*[lang('en')]", "m");
    is(r, "*[lang('en-us')]", "m");
    is(r, "*[4]/text()[lang('en')]", "#text");
    is(r, "/*[lang('en')]", "");
}

/**
 * Check string functions.
 * @param r (Element*) - document element of functions()
 * @return (void)
 */
static void string_functions(Element* r) {
    is(r, "concat('a', 1, true(), n)", "a1true1");
    is(r, "starts-with('abc', 'ab')", "true");
    is(r, "starts-with('abc', 'b')", "false");
    is(r, "starts-with('a', '')", "true");
    is(r, "contains('abc', 'bc')", "true");
    is(r, "contains('abc', '')", "true");
    is(r, "contains('', 'a')", "false");
    is(r, "substring-before('1999/04/01', '/')", "1999");
    is(r, "substring-after('1999/04/01', '/')", "04/01");
    is(r, "substring-after('1999/04/01', '19')", "99/04/01");
    is(r, "substring-before('a', 'x')", "");
    is(r, "substring-after('a', 'x')", "");
    is(r, "substring-after('a', '')", "a");
    is(r, "substring-before('a', '')", "");
    is(r, "substring('12345', 2, 3)", "234");
    is(r, "substring('12345', 2)", "2345");
    is(r, "substring('12345', 1.5, 2.6)", "234");
    is(r, "substring('12345', 0, 3)", "12");
    is(r, "substring('12345', 0 div 0, 3)", "");
    is(r, "substring('12345', 1, 0 div 0)", "");
    is(r, "substring('12345', -42, 1 div 0)", "12345");
    is(r, "substring('12345', -1 div 0, 1 div 0)", "");
    is(r, "substring('12345', -1 div 0)", "12345");
    is(r, "substring('\xF0\x9F\x92\xA9\xC3\xA9z', 2, 1)", "\xC3\xA9");
    is(r, "string-length('\xF0\x9F\x92\xA9\xC3\xA9z')", "3");
    is(r, "string-length('')", "0");
    is(r, "n[string-length() = 5]", "n");
    is(r, "normalize-space(' a \t  b\r\nc ')", "a b c");
    is(r, "normalize-space('y\x0B\x0C\x0E\x0Fz')", "y\x0B\x0C\x0E\x0Fz");
    is(r, "normalize-space('\xC2\xA0 \xE3\x80\x80')", "\xC2\xA0 \xE3\x80\x80");
    is(r, "translate('bar','abc','ABC')", "BAr");
    is(r, "translate('--aaa--','abc-','ABC')", "AAA");
    is(r, "translate('aba','aa','xy')", "xbx");
    is(r, "translate('\xC3\xA9\xF0\x9F\x92\xA9','\xF0\x9F\x92\xA9\xC3\xA9','e\xF0\x9F\x92\xA9')",
       "\xF0\x9F\x92\xA9"
       "e");
    is(r, "translate('abc','','x')", "abc");
}

/**
 * Check boolean and number functions, arithmetic and how numbers are printed.
 * @param r (Element*) - document element of functions()
 * @return (void)
 */
static void number_functions(Element* r) {
    is(r, "boolean(0)", "false");
    is(r, "boolean(0 div 0)", "false");
    is(r, "boolean(-1)", "true");
    is(r, "boolean('false')", "true");
    is(r, "boolean('')", "false");
    is(r, "boolean(zz)", "false");
    is(r, "boolean(n)", "true");
    is(r, "not(n)", "false");
    is(r, "false()", "false");
    is(r, "number(true())", "1");
    is(r, "number(' 12 ')", "12");
    is(r, "number('-.5')", "-0.5");
    is(r, "number('-  5')", "NaN");
    is(r, "number('+5')", "NaN");
    is(r, "number('1e3')", "NaN");
    is(r, "number('0x10')", "NaN");
    is(r, "number('')", "NaN");
    is(r, "number('.')", "NaN");
    is(r, "number('-')", "NaN");
    is(r, "number('5.')", "5");
    is(r, "number('1.2.3')", "NaN");
    is(r, "number('Infinity')", "NaN");
    is(r,
       "number('\xC2\xA0"
       "1')",
       "NaN");
    is(r, "number()", "NaN");
    is(r, "floor(2.6)", "2");
    is(r, "floor(-2.5)", "-3");
    is(r, "ceiling(2.1)", "3");
    is(r, "ceiling(-2.5)", "-2");
    is(r, "round(2.5)", "3");
    is(r, "round(-2.5)", "-2");
    is(r, "round(2.4)", "2");
    is(r, "round(0.49999999999999994)", "0");
    is(r, "round(0 div 0)", "NaN");
    is(r, "round(1 div 0)", "Infinity");
    is(r, "round(9007199254740991)", "9007199254740991");
    is(r, "1 div round(-0.2)", "-Infinity");
    is(r, "1 div round(-0)", "-Infinity");
    is(r, "1 div ceiling(-0.5)", "-Infinity");
    is(r, "-0", "0");
    is(r, "1 div 0", "Infinity");
    is(r, "-1 div 0", "-Infinity");
    is(r, "5 mod 2", "1");
    is(r, "5 mod -2", "1");
    is(r, "-5 mod 2", "-1");
    is(r, "1.5 mod 0.5", "0");
    is(r, "1 mod 0", "NaN");
    is(r, "0.1 + 0.2", "0.30000000000000004");
    is(r, "1000000000000000000000000", "1000000000000000000000000");
    is(r, "123456789012345678901234567890", "123456789012345680000000000000");
    is(r, "0.0000000123", "0.0000000123");
    is(r, "-0.0000001", "-0.0000001");
    is(r, "1 div 3", "0.3333333333333333");
    is(r, "n[last()]", "n");
    is(r, "n[position() = last() - 1]", "n");
    is(r, "position() + last()", "2");
    is(r, "string(n[last()])", " 3.5 ");
    is(r, "string(n[last() - 1])", "2");
}

/**
 * Check comparisons, where node sets compare by any of their nodes.
 * @param r (Element*) - document element of functions()
 * @return (void)
 */
static void comparisons(Element* r) {
    is(r, "n = 2", "true");
    is(r, "2 = n", "true");
    is(r, "n = 9", "false");
    is(r, "n != 1", "true");
    is(r, "n[1] != 1", "false");
    is(r, "n = '2'", "true");
    is(r, "n = '3.5'", "false");
    is(r, "n = 3.5", "true");
    is(r, "n < 2", "true");
    is(r, "2 < n", "true");
    is(r, "4 < n", "false");
    is(r, "n > 3", "true");
    is(r, "n >= 3.5", "true");
    is(r, "n < '2'", "true");
    is(r, "n = n", "true");
    is(r, "n != n", "true");
    is(r, "n[1] != n[1]", "false");
    is(r, "n[1] = n[2]", "false");
    is(r, "n[1] < n[2]", "true");
    is(r, "n[2] < n[1]", "false");
    is(r, "n[3] > n", "true");
    is(r, "n[3] <= n[3]", "true");
    is(r, "zz = zz", "false");
    is(r, "zz != zz", "false");
    is(r, "zz = ''", "false");
    is(r, "zz != 1", "false");
    is(r, "s < s", "false");
    is(r, "s = s", "true");
    is(r, "zz = false()", "true");
    is(r, "n = true()", "true");
    is(r, "true() != zz", "true");
    is(r, "zz < true()", "true");
    is(r, "n <= false()", "false");
    is(r, "true() = 'x'", "true");
    is(r, "true() = 5", "true");
    is(r, "'1' = 1", "true");
    is(r, "'a' = 'b'", "false");
    is(r, "'a' != 'b'", "true");
    is(r, "'a' < 'b'", "false");
    is(r, "'1' < '2'", "true");
    is(r, "0 div 0 = 0 div 0", "false");
    is(r, "0 div 0 != 0 div 0", "true");
    is(r, "false() and count(n)", "false");
    is(r, "n or zz", "true");
}

/**
 * Check the core function library.
 * @return (void)
 */
static void functions(void) {
    Document* d = xml("<r xmlns:g='urn:g' xml:lang='ja'><n>1</n><n>2</n><n> 3.5 </n><g:m g:d='e' "
                      "xml:lang='en-US'>x</g:m><?pi data?><e id=''/><e id='i1'/><e id='i2'/><e "
                      "id='i1'/><s>i2 i1</s></r>");
    Element* r  = doc_element(d);
    node_functions(r);
    string_functions(r);
    number_functions(r);
    comparisons(r);
    XPathValue v = {.type = XPATH_NODESET};
    CHECK(isnan(xpath_to_number(&v)) && !xpath_to_boolean(&v));
    run("n[2]", at(r), &v);
    CHECK(xpath_to_number(&v) == 2 && xpath_to_boolean(&v));
    xpath_value_free(&v);
    doc_free(d);
}

/**
 * Check case and namespace rules for names in HTML documents.
 * @return (void)
 */
static void in_html(void) {
    Document* d =
        html("<!DOCTYPE html><body><div id=log non\xC3\x84sciiAttribute><span></span></div><div "
             "id=two><span></span></div><d\xC3\x98"
             "dd></d\xC3\x98"
             "dd>"
             "<svg xmlns=\"http://www.w3.org/2000/svg\" "
             "xmlns:xlink=\"http://www.w3.org/1999/xlink\"><path id=a refx /><path id=b "
             "non\xC3\x84scii xlink:href /></svg><template><i></i></template>");
    is(d, "//div", "div#log div#two");
    is(d, "//html:div", "div#log div#two");
    is(d, "//html:div/span", "span span");
    is(d, "//DiV", "div#log div#two");
    is(d, "//html:DiV", "");
    is(d, "//path", "");
    is(d, "//svg:path", "path#a path#b");
    is(d, "//svg:PatH", "");
    is(d, "//svg:*", "svg path#a path#b");
    is(d, "count(//html:*)", "9");
    throws("//invalid:path", "NamespaceError");
    is(d,
       "//d\xC3\x98"
       "dd",
       "d\xC3\x98"
       "dd");
    is(d,
       "//d\xC3\xB8"
       "dd",
       "");
    is(d,
       "//D\xC3\x98"
       "DD",
       "d\xC3\x98"
       "dd");
    is(d, "//div[@id='log']", "div#log");
    is(d, "//div[@Id='log']", "div#log");
    is(d, "//*[@id]", "div#log div#two path#a path#b");
    is(d, "//*[@Id]", "div#log div#two");
    is(d, "//svg:path[@Id]", "");
    is(d, "//*[@non\xC3\x84sciiattribute]", "div#log");
    is(d, "//*[@non\xC3\xA4sciiattribute]", "");
    is(d, "//*[@non\xC3\x84sciiAttribute]", "div#log");
    is(d, "//*[@non\xC3\x84scii]", "path#b");
    is(d, "//*[@non\xC3\xA4scii]", "");
    is(d, "//*[@refX]", "path#a");
    is(d, "//*[@Refx]", "");
    is(d, "//*[@refx]", "");
    is(d, "//*[@xmlns]", "");
    is(d, "//*[@xlink:href]", "path#b");
    is(d, "//i", "");
    is(d, "name(//div)", "div");
    is(d, "/node()", "html");
    is(d, "//body/@*", "");
    doc_free(d);
    d          = html("<div "
                               "id=c><span>foo</span><span>bar<b>ber</b></span><span>^^^bar$$$</span><b>bar</"
                               "b><b>foo</b><br><br></div><table></table><table><tr><th><th><th><th></table><table "
                               "id=last></table>");
    Element* c = id(d, "c");
    is(c, "(./span)[4] or ./br[2]", "true");
    is(c, "count((./span)[3]) = count(./br[2])", "true");
    is(c, "count((./span)[3]) != count(./br[2])", "false");
    is(c, "count((./span)[3]) < count(./br)", "true");
    is(c, "count((./span)[3]) >= count(./br)", "false");
    is(c, "concat((./span)[2], ./b)", "barberbar");
    is(c, "contains((./span)[2], ./b)", "true");
    is(c, "starts-with((./span)[2], ./b)", "true");
    is(c, "substring-after((./span)[3], ./b)", "$$$");
    is(c, "substring((./span)[3], count(./br))", "^^bar$$$");
    is(c, "translate((./span)[3], (./b)[1], ./b[2])", "^^^foo$$$");
    is(c, "count((./span)[1]) + count(./br)", "3");
    is(c, "count((./span)[1]) - count(./br)", "-1");
    is(c, "count((./span)[1]) div count(./br)", "0.5");
    is(c, "count((./span)[1]) mod count(./br)", "1");
    is(c, "(./br | ./span)[last()]", "br");
    is(d, "(//table)[count((//table)[2]/descendant::th)-1]", "table#last");
    is(d, "(.//table)[1]|.", "#document table");
    doc_free(d);
    d = xml("<html xmlns='http://www.w3.org/1999/xhtml'><Div Id='x'/></html>");
    is(d, "//html", "");
    is(d, "//html:html", "html");
    is(d, "//html:Div", "Div");
    is(d, "//html:div", "");
    is(d, "//@Id", "@Id");
    is(d, "//@id", "");
    doc_free(d);
}

/**
 * Must end soon and without running out of memory or stack, whatever the answer.
 * @return (void)
 */
static void hostile(void) {
    Buf b                              = {0};
    static const char* const nest[][3] = {{"(", "a", ")"},
                                          {"a[", "a", "]"},
                                          {"not(", "a", ")"},
                                          {"-", "1", ""},
                                          {"", "1", "+1"},
                                          {"", "a", "/a"},
                                          {"", "a", "|a"},
                                          {"", "a", "[1]"},
                                          {"", "a", "//a[a]"},
                                          {"1 or ", "1", ""},
                                          {"concat('a',", "'b'", ")"},
                                          {"((", "", ""},
                                          {"a[(", "", ""}};
    for (size_t i = 0; i < ARRAY_LEN(nest); i++)
        for (int n = 100; n <= 100000; n *= 1000) {
            b.n = 0;
            for (int k = 0; k < n; k++)
                buf_puts(&b, str_c(nest[i][0]));
            buf_puts(&b, str_c(nest[i][1]));
            for (int k = 0; k < n; k++)
                buf_puts(&b, str_c(nest[i][2]));
            XPathExpr* e = xpath_compile(buf_str(&b), NULL, NULL, NULL);
            CHECK(n > 100 || (e != NULL) == (nest[i][1][0] != 0));
            Document* d = xml("<a><a/></a>");
            XPathValue v;
            if (e) {
                CHECK(xpath_eval(e, at(d), &v));
                xpath_value_free(&v);
            }
            doc_free(d);
            xpath_free(e);
        }
    buf_free(&b);
    static const char* const heavy[] = {"count(//*//*)",
                                        "count(//*/ancestor::*)",
                                        "count(//*/ancestor-or-self::*)",
                                        "count(//*/following::*)",
                                        "count(//*/preceding::*)",
                                        "count(//*/following-sibling::*)",
                                        "count(//*/preceding-sibling::*)",
                                        "count(//*/descendant-or-self::*//*//*//*/..)",
                                        "count(//a[b]//a)",
                                        "count(//*[1])",
                                        "count(//* | //a)",
                                        "//b = //b",
                                        "//b != //b",
                                        "//b < //b"};
    for (int shape = 0; shape < 2; shape++) {
        Document* d = doc_new(false);
        Node* into  = &d->n;
        for (int i = 0; i < 20000; i++) {
            Element* e = el_new(d, NS_NONE, atom(shape && i ? S("b") : S("a")));
            node_append(into, &e->n);
            if (!shape || !i)
                into = &e->n;
        }
        for (size_t i = 0; i < ARRAY_LEN(heavy); i++) {
            XPathValue v;
            run(heavy[i], at(d), &v);
            xpath_value_free(&v);
        }
        is(d, "count(//*//*)", "19999");
        is(d, "count(//*/ancestor::*)", shape ? "1" : "19999");
        is(d, "count(//*/following::*)", shape ? "19998" : "0");
        is(d, "count(//*/preceding::*)", shape ? "19998" : "0");
        doc_free(d);
    }
}

static u32 seed = 7;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

/**
 * Append a random valid expression of limited depth.
 * @param b (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void random_expr(Buf* b, int depth) {
    static const char* const axis[] = {"child::",
                                       "descendant::",
                                       "parent::",
                                       "ancestor::",
                                       "following-sibling::",
                                       "preceding-sibling::",
                                       "following::",
                                       "preceding::",
                                       "attribute::",
                                       "self::",
                                       "descendant-or-self::",
                                       "ancestor-or-self::",
                                       "",
                                       "@"};
    static const char* const test[] = {"*", "a", "b", "node()", "text()", "x"};
    static const char* const op[]   = {
        " or ", " and ", "=", "!=", "<", ">=", "+", " - ", "*", " div ", " mod "};
    static const char* const fn1[] = {"string(",        "number(",          "boolean(", "not(",
                                      "string-length(", "normalize-space(", "round(",   "id("};
    switch (depth <= 0 ? rnd(3) : rnd(9)) {
    case 0:
        buf_putc(b, (char)('0' + rnd(4)));
        break;
    case 1:
        buf_puts(b, S("position()"));
        break;
    case 2:
        buf_puts(b, S("'a'"));
        break;
    case 3:
        random_expr(b, depth - 1);
        buf_puts(b, str_c(op[rnd(ARRAY_LEN(op))]));
        random_expr(b, depth - 1);
        break;
    case 4:
        buf_puts(b, str_c(fn1[rnd(ARRAY_LEN(fn1))]));
        random_expr(b, depth - 1);
        buf_putc(b, ')');
        break;
    default:
        if (!rnd(3))
            buf_puts(b, S("//"));
        for (int n = 1 + (int)rnd(3); n; n--) {
            buf_puts(b, str_c(axis[rnd(ARRAY_LEN(axis))]));
            buf_puts(b, str_c(test[rnd(ARRAY_LEN(test))]));
            if (!rnd(3)) {
                buf_putc(b, '[');
                random_expr(b, depth - 1);
                buf_putc(b, ']');
            }
            if (n > 1)
                buf_puts(b, rnd(3) ? S("/") : S("//"));
        }
    }
}

/**
 * Tell whether a node set is in document order without duplicates.
 * @param v (const XPathValue*)
 * @return (bool)
 */
static bool in_order(const XPathValue* v) {
    for (size_t i = 1; i < v->nodes.n; i++) {
        XPathNode a = v->nodes.p[i - 1], b = v->nodes.p[i];
        if (a.node == b.node ? !(b.attr && (!a.attr || a.attr < b.attr))
                             : !(node_compare_position(a.node, b.node) & 4))
            return false;
    }
    return true;
}

/**
 * Fill a document with 59 random elements and texts named or holding a, b, 1 or 2.
 * @param d (Document*)
 * @param all (Node**) filled with the 60 nodes, the document first
 * @return (void)
 */
static void random_tree(Document* d, Node** all) {
    all[0] = &d->n;
    for (int i = 1; i < 60; i++) {
        Node* p = i == 1 ? &d->n : all[1 + rnd((u32)i - 1)];
        while (i > 1 && p->type != NODE_ELEMENT)
            p = p->parent;
        if (i == 1 || rnd(4)) {
            Element* e = el_new(d, NS_NONE, atom(rnd(2) ? S("a") : S("b")));
            if (rnd(2))
                el_set(e, atom(S("x")), rnd(2) ? S("a") : S("2"));
            if (rnd(2))
                el_set(e, atom(S("a")), S("1"));
            all[i] = &e->n;
        } else
            all[i] = (Node*)text_new(d, rnd(2) ? S("a") : S("1"));
        node_append(p, all[i]);
    }
}

/**
 * Check that a last predicate that looks at the position, which is evaluated the slow way, changes
 * nothing: [position() > 0] is always true.
 * @param b (Buf*) the expression
 * @param c (XPathNode)
 * @param v (const XPathValue*) its value at c
 * @return (void)
 */
static void check_slow_way(Buf* b, XPathNode c, const XPathValue* v) {
    XPathValue w;
    size_t n = b->n;
    buf_puts(b, S("[position() > 0]"));
    XPathExpr* slow = xpath_compile(buf_str(b), resolve, NULL, NULL);
    b->n            = n;
    bool ok         = slow && xpath_eval(slow, c, &w) && w.nodes.n == v->nodes.n;
    for (size_t k = 0; ok && k < v->nodes.n; k++)
        ok = v->nodes.p[k].node == w.nodes.p[k].node && v->nodes.p[k].attr == w.nodes.p[k].attr;
    if (!ok) {
        fprintf(stderr, STR_FMT "\n", STR_ARG(buf_str(b)));
        CHECK(!"same nodes either way");
    }
    if (slow)
        xpath_value_free(&w);
    xpath_free(slow);
}

/**
 * Evaluate random and damaged expressions; check order and equivalent forms on a random tree.
 * @param rounds (int)
 * @return (void)
 */
static void fuzz(int rounds) {
    Document* d = doc_new(false);
    Node* all[60];
    random_tree(d, all);
    Buf b    = {0};
    int sets = 0;
    for (int i = 0; i < rounds; i++) {
        b.n = 0;
        random_expr(&b, 3);
        bool broken = !rnd(4);
        if (broken)
            b.p[rnd((u32)b.n)] = "()[]/@*'.:|-$a "[rnd(15)];
        XPathExpr* e = xpath_compile(buf_str(&b), resolve, NULL, NULL);
        XPathValue v;
        if (!e) {
            if (!broken) {
                fprintf(stderr, STR_FMT "\n", STR_ARG(buf_str(&b)));
                CHECK(!"fuzz expression compiles");
            }
            continue;
        }
        XPathNode c = at(all[rnd(60)]);
        if (xpath_eval(e, c, &v) && v.type == XPATH_NODESET) {
            sets++;
            if (!in_order(&v)) {
                fprintf(stderr, STR_FMT "\n", STR_ARG(buf_str(&b)));
                CHECK(!"in document order");
            }
            if (!broken)
                check_slow_way(&b, c, &v);
        }
        xpath_value_free(&v);
        xpath_free(e);
    }
    CHECK(sets > rounds / 4);
    buf_free(&b);
    doc_free(d);
}

/**
 * Test XPath; an argument sets the number of fuzz rounds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    grammar();
    axes();
    functions();
    in_html();
    hostile();
    fuzz(argc > 1 ? atoi(argv[1]) : 20000);
    TEST_DONE();
}
