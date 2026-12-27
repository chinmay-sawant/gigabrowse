#include "dom.h"
#include "../test.h"
#define XMLNS ATOM("http://www.w3.org/2000/xmlns/")
#define HTML_NS "http://www.w3.org/1999/xhtml"

static Document* docs[256];
static int ndocs;

/**
 * Create an XML document that main() frees.
 * @return (Document*)
 */
static Document* new_doc(void) { return docs[ndocs++] = doc_new(false); }

/**
 * Parse well-formed XML and return its document element.
 * @param xml (const char*)
 * @return (Element*)
 */
static Element* parse(const char* xml) {
    Document* d = new_doc();
    CHECK(xml_parse(d, str_c(xml), NULL));
    return doc_element(d);
}

/**
 * Create a detached element from a namespace URI, a prefix or NULL, and a local name.
 * @param d (Document*)
 * @param ns (const char*)
 * @param prefix (const char*)
 * @param local (const char*)
 * @return (Element*)
 */
static Element* make(Document* d, const char* ns, const char* prefix, const char* local) {
    Str u      = str_c(ns);
    Element* e = el_new(d,
                        !u.n                                                   ? NS_NONE
                        : str_eq(u, S(HTML_NS))                                ? NS_HTML
                        : str_eq(u, S("http://www.w3.org/XML/1998/namespace")) ? NS_XML
                                                                               : NS_OTHER,
                        atom(str_c(local)));
    if (e->ns == NS_OTHER)
        e->ns_other = atom(u);
    if (prefix)
        e->prefix = atom(str_c(prefix));
    return e;
}

/**
 * Create an element as in make(), append it to parent and return it.
 * @param parent (Element*)
 * @param ns (const char*)
 * @param prefix (const char*)
 * @param local (const char*)
 * @return (Element*)
 */
static Element* add(Element* parent, const char* ns, const char* prefix, const char* local) {
    Element* e = make(parent->n.doc, ns, prefix, local);
    node_append(&parent->n, &e->n);
    return e;
}

/**
 * Set an attribute in a namespace, "" for none, and return the element.
 * @param e (Element*)
 * @param ns (const char*)
 * @param name (const char*)
 * @param v (const char*)
 * @return (Element*)
 */
static Element* set(Element* e, const char* ns, const char* name, const char* v) {
    el_set_ns(e, *ns ? atom(str_c(ns)) : 0, atom(str_c(name)), str_c(v));
    return e;
}

/**
 * Set a namespace declaration attribute and return the element.
 * @param e (Element*)
 * @param name (const char*)
 * @param v (const char*)
 * @return (Element*)
 */
static Element* xmlns(Element* e, const char* name, const char* v) {
    return set(e, "http://www.w3.org/2000/xmlns/", name, v);
}

/**
 * Check the XML of a node with itself included.
 * @param n (const void*)
 * @param want (const char*)
 * @return (void)
 */
static void is(const void* n, const char* want) {
    Buf b = {0};
    CHECK(xml_serialize(n, true, false, &b));
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Check the XML of a node's children where they must be well formed; NULL means refused.
 * @param n (const void*)
 * @param want (const char*)
 * @return (void)
 */
static void inner(const void* n, const char* want) {
    Buf b = {0};
    if (xml_serialize(n, false, true, &b))
        CHECK_STR(buf_str(&b), str_c(want));
    else
        CHECK(!want && !b.n);
    buf_free(&b);
}

/**
 * Return the first child element.
 * @param e (Element*)
 * @return (Element*)
 */
static Element* first(Element* e) { return el_first_child(&e->n); }

/**
 * Check namespace prefixes and declarations as WPT's XMLSerializer tests do.
 * @return (void)
 */
static void wpt_serializer(void) {
    is(parse("<?xml version=\"1.0\" encoding=\"UTF-8\"?><root><child1>value1</child1></root>"),
       "<root><child1>value1</child1></root>");
    is(parse("<html><head></head><body><div></div><span></span></body></html>")->n.doc,
       "<html><head/><body><div/><span/></body></html>");
    Element *r = parse("<root><child1>value1</child1></root>"), *c = first(r),
            *e = make(r->n.doc, "urn:foo", NULL, "another");
    node_insert(&r->n, &e->n, &c->n);
    node_remove(&c->n);
    node_append(&e->n, &c->n);
    is(r, "<root><another xmlns=\"urn:foo\"><child1 xmlns=\"\">value1</child1></another></root>");
    is(parse("<root xmlns=\"urn:bar\"><outer xmlns=\"\"><inner>value1</inner></outer></root>"),
       "<root xmlns=\"urn:bar\"><outer xmlns=\"\"><inner>value1</inner></outer></root>");
    is(parse("<root><child xmlns=\"\"/></root>"), "<root><child/></root>");
    is(parse("<root xmlns=\"\"><child xmlns=\"\"/></root>"), "<root><child/></root>");
    is(parse("<root xmlns=\"u1\"><child xmlns=\"u1\"/></root>"),
       "<root xmlns=\"u1\"><child/></root>");
    r = parse("<root xmlns=\"uri1\"/>");
    xmlns(add(r, "", NULL, "child"), "xmlns", "FAIL1");
    xmlns(add(r, "uri2", NULL, "child2"), "xmlns", "FAIL2");
    xmlns(add(r, "uri1", NULL, "child3"), "xmlns", "FAIL3");
    xmlns(add(r, "uri4", NULL, "child4"), "xmlns", "uri4");
    xmlns(add(r, "", NULL, "child5"), "xmlns", "");
    is(r, "<root xmlns=\"uri1\"><child xmlns=\"\"/><child2 xmlns=\"uri2\"/><child3/><child4 "
          "xmlns=\"uri4\"/><child5 xmlns=\"\"/></root>");
    r = set(parse("<package></package>"), "", "xmlns", "http://www.idpf.org/2007/opf");
    set(add(r, "", NULL, "manifest"), "", "xmlns", "http://www.idpf.org/2007/opf");
    is(r, "<package><manifest/></package>");
    r = parse("<package xmlns=\"http://www.idpf.org/2007/opf\"></package>");
    set(add(r, "", NULL, "manifest"), "", "xmlns", "http://www.idpf.org/2007/opf");
    is(r, "<package xmlns=\"http://www.idpf.org/2007/opf\"><manifest xmlns=\"\"/></package>");

    is(set(parse("<r xmlns:xx=\"uri\"></r>"), "uri", "name", "v"),
       "<r xmlns:xx=\"uri\" xx:name=\"v\"/>");
    r = parse("<r xmlns:xx=\"uri\"><b/></r>");
    set(first(r), "uri", "name", "v");
    is(r, "<r xmlns:xx=\"uri\"><b xx:name=\"v\"/></r>");
    r = parse("<r xmlns:x0=\"uri\" xmlns:x2=\"uri\"><b xmlns:x1=\"uri\"/></r>");
    set(first(r), "uri", "name", "v");
    is(r, "<r xmlns:x0=\"uri\" xmlns:x2=\"uri\"><b xmlns:x1=\"uri\" x1:name=\"v\"/></r>");
    r = parse("<el1 xmlns:p=\"u1\" xmlns:q=\"u1\"><el2 xmlns:q=\"u2\"/></el1>");
    set(first(r), "u1", "name", "v");
    is(r, "<el1 xmlns:p=\"u1\" xmlns:q=\"u1\"><el2 xmlns:q=\"u2\" q:name=\"v\"/></el1>");
    is(set(parse("<r xmlns:xx=\"uri\"></r>"), "uri", "p:name", "v"),
       "<r xmlns:xx=\"uri\" xx:name=\"v\"/>");
    r = parse("<r xmlns:xx=\"uri\"><b/></r>");
    set(first(r), "uri", "p:name", "value");
    is(r, "<r xmlns:xx=\"uri\"><b xx:name=\"value\"/></r>");

    is(set(parse("<r xmlns:xx=\"uri\"></r>"), "uri2", "p:name", "value"),
       "<r xmlns:xx=\"uri\" xmlns:p=\"uri2\" p:name=\"value\"/>");
    is(set(parse("<r xmlns:xx=\"uri\"></r>"), "uri2", "xx:name", "value"),
       "<r xmlns:xx=\"uri\" xmlns:ns1=\"uri2\" ns1:name=\"value\"/>");

    is(parse("<root attr=\"&lt;\"/>"), "<root attr=\"&lt;\"/>");
    is(parse("<root attr=\">\"/>"), "<root attr=\"&gt;\"/>");
    is(parse("<root attr='\"'/>"), "<root attr=\"&quot;\"/>");
    is(parse("<root attr=\"'\"/>"), "<root attr=\"'\"/>");
    is(set(parse("<root/>"), "", "attr", "\t\n\r"), "<root attr=\"&#9;&#xA;&#xD;\"/>");

    r = set(make(new_doc(), "", NULL, "root"), "uri1", "p:foobar", "value1");
    xmlns(r, "xmlns:p", "uri2");
    is(r, "<root xmlns:ns1=\"uri1\" ns1:foobar=\"value1\" xmlns:p=\"uri2\"/>");
    r = parse("<root xmlns:p=\"uri1\"><child/></root>");
    set(first(r), "uri2", "p:foobar", "v");
    is(r, "<root xmlns:p=\"uri1\"><child xmlns:p=\"uri2\" p:foobar=\"v\"/></root>");
    is(parse("<root xmlns=\"u1\"><p:child xmlns:p=\"u1\"/></root>"),
       "<root xmlns=\"u1\"><child xmlns:p=\"u1\"/></root>");
    r = parse("<root xmlns:p1=\"u1\"><child xmlns:p2=\"u1\"/></root>");
    c = add(first(r), "u1", NULL, "child2");
    is(r, "<root xmlns:p1=\"u1\"><child xmlns:p2=\"u1\"><p2:child2/></child></root>");
    add(c, "u1", NULL, "grandchild");
    is(r, "<root xmlns:p1=\"u1\"><child "
          "xmlns:p2=\"u1\"><p2:child2><p2:grandchild/></p2:child2></child></root>");
    is(xmlns(make(new_doc(), "uri1", "p", "root"), "xmlns:p", "uri2"),
       "<ns1:root xmlns:ns1=\"uri1\" xmlns:p=\"uri2\"/>");
    r = xmlns(make(new_doc(), "", NULL, "root"), "xmlns:p", "uri2");
    add(r, "uri1", "p", "child");
    is(r, "<root xmlns:p=\"uri2\"><p:child xmlns:p=\"uri1\"/></root>");
    is(parse("<root xmlns:x=\"uri1\"><table xmlns=\"uri1\"></table></root>"),
       "<root xmlns:x=\"uri1\"><x:table xmlns=\"uri1\"/></root>");
    r = parse("<root/>");
    add(add(r, "http://www.w3.org/XML/1998/namespace", NULL, "foo"),
        "http://www.w3.org/XML/1998/namespace", NULL, "bar");
    is(r, "<root><xml:foo><xml:bar/></xml:foo></root>");
    r = parse("<root><child1/><child2/></root>");
    set(set(first(r), "uri1", "attr1", "value1"), "uri2", "attr2", "value2");
    set((Element*)r->n.last, "uri3", "attr3", "value3");
    is(r, "<root><child1 xmlns:ns1=\"uri1\" ns1:attr1=\"value1\" xmlns:ns2=\"uri2\" "
          "ns2:attr2=\"value2\"/><child2 xmlns:ns3=\"uri3\" ns3:attr3=\"value3\"/></root>");
    r = parse("<root xmlns:ns2=\"uri2\"><child xmlns:ns1=\"uri1\"/></root>");
    set(first(r), "uri3", "attr1", "value1");
    is(r, "<root xmlns:ns2=\"uri2\"><child xmlns:ns1=\"uri1\" xmlns:ns1=\"uri3\" "
          "ns1:attr1=\"value1\"/></root>");
    is(set(make(new_doc(), "", NULL, "root"), "http://www.w3.org/1999/xlink", "href", "v"),
       "<root xmlns:ns1=\"http://www.w3.org/1999/xlink\" ns1:href=\"v\"/>");
    is(set(make(new_doc(), "", NULL, "root"), "http://www.w3.org/1999/xlink", "xl:type", "v"),
       "<root xmlns:xl=\"http://www.w3.org/1999/xlink\" xl:type=\"v\"/>");
    Document* d = new_doc();
    Node* f     = fragment_new(d);
    node_append(f, &make(d, HTML_NS, NULL, "div")->n);
    node_append(f, &make(d, HTML_NS, NULL, "span")->n);
    is(f, "<div xmlns=\"" HTML_NS "\"></div><span xmlns=\"" HTML_NS "\"></span>");
    e = make(d, HTML_NS, NULL, "img");
    add(e, HTML_NS, NULL, "style");
    add(e, HTML_NS, NULL, "style");
    is(e, "<img xmlns=\"" HTML_NS "\"><style></style><style></style></img>");

    is(xmlns(parse("<root xmlns=\"\" xmlns:foo=\"urn:bar\"/>"), "xmlns:foo", ""),
       "<root xmlns:foo=\"\"/>");
}

/**
 * Check comments, doctypes, processing instructions and text.
 * @return (void)
 */
static void wpt_nodes(void) {
    Document* d = new_doc();
    is(comment_new(d, S("--")), "<!------>");
    is(comment_new(d, S("- x")), "<!--- x-->");
    is(comment_new(d, S("-->")), "<!---->-->");
    is(doctype_new(d, S("html"), S(""), S("")), "<!DOCTYPE html>");
    is(doctype_new(d, S("html"), S("a"), S("")), "<!DOCTYPE html PUBLIC \"a\">");
    is(doctype_new(d, S("html"), S(""), S("a")), "<!DOCTYPE html SYSTEM \"a\">");
    is(doctype_new(d, S("html"), S("a"), S("b")), "<!DOCTYPE html PUBLIC \"a\" \"b\">");
    is(doctype_new(d, S("html"), S("\"'"), S("'\"")), "<!DOCTYPE html PUBLIC \"\"'\" \"'\"\">");
    is(pi_new(d, S("a"), S("")), "<?a ?>");
    is(pi_new(d, S("x:y"), S("b")), "<?x:y b?>");
    is(text_new(d, S("<>\"'&\r\n")), "&lt;&gt;\"'&amp;\r\n");
}

/**
 * Check HTML elements as XML, and content that has no well-formed XML.
 * @return (void)
 */
static void inner_and_well_formed(void) {
    Document* d = new_doc();
    Element* e  = make(d, HTML_NS, NULL, "div");
    add(e, HTML_NS, NULL, "br");
    inner(e, "<br xmlns=\"" HTML_NS "\" />");
    e = make(d, HTML_NS, NULL, "div");
    add(e, HTML_NS, "html", "br");
    inner(e, "<html:br xmlns:html=\"" HTML_NS "\" />");
    e = make(d, HTML_NS, NULL, "xmp");
    node_append(&e->n, text_new(d, S("&lt;")));
    inner(e, "&amp;lt;");
    e = make(d, HTML_NS, NULL, "template");
    node_append(e->content, text_new(d, S("x")));
    inner(e, "x");
    is(e, "<template xmlns=\"" HTML_NS "\">x</template>");

#define WF(make_child)                                                                             \
    do {                                                                                           \
        Element* w = make(d, "", NULL, "w");                                                       \
        node_append(&w->n, (make_child));                                                          \
        inner(w, NULL);                                                                            \
    } while (0)
    WF(comment_new(d, S("a--b")));
    WF(comment_new(d, S("a-")));
    WF(text_new(d, S("\x01")));
    WF(text_new(d, S("\xED\xA0\x80")));
    WF(pi_new(d, S("xml"), S("")));
    WF(pi_new(d, S("a:b"), S("")));
    WF(pi_new(d, S("a"), S("?>")));
    WF(&make(d, "", NULL, "a:b")->n);
    WF(&make(d, "", NULL, "1")->n);
    WF(&make(d, "u", "xmlns", "a")->n);
    WF(&set(make(d, "", NULL, "a"), "", "b:c", "")->n);
    WF(&set(make(d, "", NULL, "a"), "", "xmlns", "u")->n);
    WF(&set(make(d, "", NULL, "a"), "", "x", "\x02")->n);
    WF(&xmlns(make(d, "", NULL, "a"), "xmlns:p", "")->n);
    WF(&xmlns(make(d, "", NULL, "a"), "xmlns:p", "http://www.w3.org/2000/xmlns/")->n);
    inner(new_doc(), NULL);
    Buf b = {0};
    CHECK(!xml_serialize(doctype_new(d, S("a"), S("\x7F"), S("")), true, true, &b) &&
          !xml_serialize(doctype_new(d, S("a"), S(""), S("'\"")), true, true, &b));
    Element *top = make(d, "", NULL, "a"), *cur = top;
    for (int i = 0; i < 200000; i++)
        cur = add(cur, "", NULL, "a");
    CHECK(xml_serialize(&top->n, true, true, &b) && b.n == 200000 * 7 + 4);
    buf_free(&b);
}

/**
 * Test XML serialization with the cases of WPT domparsing.
 * @return (int)
 */
int main(void) {
    wpt_serializer();
    wpt_nodes();
    inner_and_well_formed();
    while (ndocs)
        doc_free(docs[--ndocs]);
    TEST_DONE();
}
