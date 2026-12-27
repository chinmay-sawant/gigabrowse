#include "dom.h"
#include "../test.h"

/**
 * Replace b by the XML of a node, or "!FAILED" when it cannot be serialized.
 * @param n (const Node*)
 * @param outer (bool)
 * @param b (Buf*)
 * @return (void)
 */
static void ser(const Node* n, bool outer, Buf* b) {
    b->n = 0;
    if (!xml_serialize(n, outer, false, b))
        buf_puts(b, S("!FAILED"));
}

/**
 * in parses and serializes back as out
 * @param in (Str)
 * @param out (Str)
 * @return (void)
 */
static void good(Str in, Str out) {
    Document* d = doc_new(false);
    Str err;
    Buf b = {0};
    if (!xml_parse(d, in, &err)) {
        fprintf(stderr, STR_FMT ": %s\n", STR_ARG(in), err.p);
        CHECK(!"parses");
        free((char*)err.p);
    }
    ser(&d->n, true, &b);
    CHECK_STR(buf_str(&b), out);
    buf_free(&b);
    doc_free(d);
}

/**
 * Check that a document parses and serializes to itself.
 * @param in (Str)
 * @return (void)
 */
static void same(Str in) { good(in, in); }

/**
 * in is not well-formed, and becomes an error document
 * @param in (Str)
 * @return (void)
 */
static void bad(Str in) {
    Document* d = doc_new(false);
    Str err     = {0};
    if (xml_parse(d, in, &err)) {
        fprintf(stderr, "accepted: " STR_FMT "\n", STR_ARG(in));
        CHECK(!"rejected");
    } else {
        Element* e = doc_element(d);
        CHECK(e && str_eq(atom_str(e->tag), S("parsererror")) && e->ns == NS_OTHER &&
              str_eq(atom_str(e->ns_other),
                     S("http://www.mozilla.org/newlayout/xml/parsererror.xml")));
        CHECK(err.p && err.n);
    }
    free((char*)err.p);
    doc_free(d);
}

/**
 * Check the text of the error document made for a document that is not well formed.
 * @param in (Str)
 * @param want (Str)
 * @return (void)
 */
static void error_text(Str in, Str want) {
    Document* d = doc_new(false);
    Buf b       = {0};
    xml_parse(d, in, NULL);
    node_text_content(&doc_element(d)->n, &b);
    CHECK_STR(buf_str(&b), want);
    buf_free(&b);
    doc_free(d);
}

#define XHTML_DT                                                                                   \
    "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" "                                  \
    "\"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">"
#define XH "xmlns=\"http://www.w3.org/1999/xhtml\""

/**
 * Check documents to accept, documents to refuse, and line end and value normalization.
 * @return (void)
 */
static void well_formedness(void) {
    same(S("<a/>"));
    same(S("<a>text<b x=\"1\" y=\"2\"/>tail</a>"));
    good(S("\xEF\xBB\xBF<?xml version='1.0' encoding=\"UTF-8\" standalone='yes' ?>\n<a />\n"),
         S("<a/>"));
    good(S("<?xml version='1.1'?><a></a >"), S("<a/>"));
    good(S("<!--c--><?pi  data ?><a/><!--d--><?e?>"), S("<!--c--><?pi data ?><a/><!--d--><?e ?>"));
    good(S("<a>x\r\ny\rz</a>"), S("<a>x\ny\nz</a>"));
    good(S("<a b='x\r\n\ty&#10;&#13;&#9;'/>"), S("<a b=\"x  y&#xA;&#xD;&#9;\"/>"));
    good(S("<a>&lt;&gt;&amp;&quot;&apos;&#65;&#x1F4A9;</a>"),
         S("<a>&lt;&gt;&amp;\"'A\xF0\x9F\x92\xA9</a>"));
    good(S("<a b='&lt;&quot;&apos;'/>"), S("<a b=\"&lt;&quot;'\"/>"));
    same(S("<a><![CDATA[> < \" and &]]> ]] <![CDATA[]]></a>"));
    same(S("<\xC3\xA9l\xC3\xA9ment \xE4\xBA\xBA=\"\xE4\xBA\xBA\"/>"));
    same(S("<a.b-c_1 _x=\"\"/>"));
    good(S("<a>\xED\xA0\xBC</a>"), S("<a>\xEF\xBF\xBD</a>"));
    bad(S(""));
    bad(S("  "));
    bad(S("text"));
    bad(S("<a>"));
    bad(S("<a></b>"));
    bad(S("<a/><b/>"));
    bad(S("<a/>x"));
    bad(S("x<a/>"));
    bad(S("<a><b></a></b>"));
    bad(S("</a>"));
    bad(S("<a"));
    bad(S("<a/"));
    bad(S("<a b"));
    bad(S("<a b="));
    bad(S("<a b='"));
    bad(S("<a b='<'/>"));
    bad(S("<a b='1' b='2'/>"));
    bad(S("<a b='1'c='2'/>"));
    bad(S("<a b=1/>"));
    bad(S("<a / >"));
    bad(S("<1/>"));
    bad(S("<-a/>"));
    bad(S("< a/>"));
    bad(S("<a>&</a>"));
    bad(S("<a>& b</a>"));
    bad(S("<a>&lt</a>"));
    bad(S("<a>&nope;</a>"));
    bad(S("<a>&#0;</a>"));
    bad(S("<a>&#xD800;</a>"));
    bad(S("<a>&#x110000;</a>"));
    bad(S("<a>&#99999999999;</a>"));
    bad(S("<a>&#;</a>"));
    bad(S("<a>&#x;</a>"));
    bad(S("<a>&#X41;</a>"));
    bad(S("<a>&#1;</a>"));
    bad(S("<a>]]></a>"));
    bad(S("<a><![CDATA[x]]</a>"));
    bad(S("<![CDATA[x]]><a/>"));
    bad(S("<a/><![CDATA[x]]>"));
    bad(S("<a><!--x--y--></a>"));
    bad(S("<a><!--x---></a>"));
    bad(S("<a><!--x</a>"));
    bad(S("<a><!-></a>"));
    bad(S("<a><?xml ?></a>"));
    bad(S("<a><?XmL x?></a>"));
    bad(S(" <?xml version='1.0'?><a/>"));
    bad(S("<?xml?><a/>"));
    bad(S("<?xml encoding='x'?><a/>"));
    bad(S("<?xml version='2.0'?><a/>"));
    bad(S("<?xml version='1.0' standalone='yes' encoding='x'?><a/>"));
    bad(S("<?xml version='1.0' standalone='maybe'?><a/>"));
    bad(S("<?xml version='1.0'encoding='x'?><a/>"));
    bad(S("<a>\x01</a>"));
    bad(S("<a>x\0y</a>"));
    bad(S("<a>\xEF\xBF\xBE</a>"));
    bad(S("<a/>\x02"));
    bad(S("<a b='\x0C'/>"));
    bad(S("<a/><!DOCTYPE a>"));
    bad(S("<!DOCTYPE a><!DOCTYPE a><a/>"));
    bad(S("<!doctype a><a/>"));
    bad(S("<!DOCTYPE><a/>"));
    bad(S("<a><!DOCTYPE a></a>"));
    error_text(S("<a>\n <b>\xC3\xA9</c>\n</a>"),
               S("XML Parsing Error: expected the end tag 'b' but found 'c'\nLine Number 2, Column "
                 "6: <b>\xC3\xA9</c>\n-----^"));
}

/**
 * Check namespace declarations, the reserved ones, and names of elements and attributes.
 * @return (void)
 */
static void namespaces(void) {
    same(S("<a xmlns=\"u\"><b/></a>"));
    same(S("<p:a xmlns:p=\"u\" p:x=\"1\" x=\"2\"/>"));
    same(S("<a xml:lang=\"en\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" xlink:href=\"#\"/>"));
    good(S("<a xmlns:p='u'><p:b xmlns:p='v'/><p:c/></a>"),
         S("<a xmlns:p=\"u\"><p:b xmlns:p=\"v\"/><p:c/></a>"));
    good(S("<a xmlns='u'><b xmlns=''><c/></b></a>"),
         S("<a xmlns=\"u\"><b xmlns=\"\"><c/></b></a>"));
    good(S("<a xmlns:xml='http://www.w3.org/XML/1998/namespace'/>"), S("<a/>"));
    bad(S("<p:a/>"));
    bad(S("<a p:b=''/>"));
    bad(S("<a:/>"));
    bad(S("<:a/>"));
    bad(S("<a:b:c xmlns:a='u'/>"));
    bad(S("<a:1 xmlns:a='u'/>"));
    bad(S("<a xmlns:p='u' xmlns:q='u' p:x='' q:x=''/>"));
    bad(S("<a xmlns:p=''/>"));
    bad(S("<a xmlns:xmlns='u'/>"));
    bad(S("<xmlns:a/>"));
    bad(S("<a xmlns:p='http://www.w3.org/XML/1998/namespace'/>"));
    bad(S("<a xmlns:xml='u'/>"));
    bad(S("<a xmlns='http://www.w3.org/2000/xmlns/'/>"));
    bad(S("<a xmlns='http://www.w3.org/XML/1998/namespace'/>"));
    bad(S("<a><b xmlns:p='u'/><p:c/></a>"));
    bad(S("<a><?p:q?></a>"));

    Document* d = doc_new(false);
    CHECK(xml_parse(
        d,
        S("<html " XH "><body id='b' class='x y'><svg xmlns='http://www.w3.org/2000/svg' "
          "xmlns:l='http://www.w3.org/1999/xlink'><use l:href='#q'/></svg></body></html>"),
        NULL));
    Element* b = doc_by_id(d, ATOM("b"));
    CHECK(b && el_is(&b->n, T_body) && b->nclasses == 2 && doc_body(d) == b);
    Element* use = (Element*)b->n.first->first;
    CHECK(el_is_svg(&use->n, T_use) && use->attrs.n == 1 && use->attrs.p[0].ns == NS_XLINK);
    CHECK_STR(atom_str(use->attrs.p[0].name), S("l:href"));
    CHECK_STR(atom_str(use->attrs.p[0].local), S("href"));
    CHECK_STR(atom_str(use->attrs.p[0].prefix), S("l"));
    doc_free(d);

    d = doc_new(false);
    CHECK(xml_parse(d, S("<html " XH "><template><p>x</p></template></html>"), NULL));
    Element* t = (Element*)doc_element(d)->n.first;
    CHECK(!t->n.first && t->content && el_is(t->content->first, T_p));
    doc_free(d);
}

/**
 * Check entities, attribute defaults, element declarations and the XHTML entity set.
 * @return (void)
 */
static void dtd(void) {
    good(S("<!DOCTYPE foo [ <!ENTITY x \"y\"> ]><foo>&x;</foo>"), S("<!DOCTYPE foo><foo>y</foo>"));
    good(S("<!DOCTYPE a [<!ENTITY x '<b>1</b>'><!ENTITY y '&x;&x;'>]><a>&y;</a>"),
         S("<!DOCTYPE a><a><b>1</b><b>1</b></a>"));
    good(S("<!DOCTYPE a [<!ENTITY x 'one'><!ENTITY x 'two'>]><a b='&x;'/>"),
         S("<!DOCTYPE a><a b=\"one\"/>"));
    good(S("<!DOCTYPE a [<!ENTITY lt2 '&#38;#60;'>]><a b='&lt2;'>&lt2;</a>"),
         S("<!DOCTYPE a><a b=\"&lt;\">&lt;</a>"));
    good(S("<!DOCTYPE a [<!ENTITY % p '<!ENTITY x \"y\">'> %p; ]><a>&x;</a>"),
         S("<!DOCTYPE a><a>y</a>"));
    good(S("<!DOCTYPE a [<!ELEMENT a (b|(c,d)*)+><!ELEMENT b EMPTY><!ELEMENT c "
           "(#PCDATA|d)*><!NOTATION n SYSTEM 'x'><!NOTATION m PUBLIC 'y'><!--c--><?p i?>]><a/>"),
         S("<!DOCTYPE a><a/>"));
    good(S("<?xml version='1.0' standalone='yes'?><a/>"), S("<a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (b,c|d)>]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a ()>]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (#PCDATA|b)>]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (b *)>]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (b)>*]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (b|(c,#PCDATA))>]><a/>"));
    bad(S("<!DOCTYPE a [<!ATTLIST a x CDATA '&e;'><!ENTITY e 'v'>]><a/>"));
    bad(S("<!DOCTYPE a [<!NOTATION a:b SYSTEM 'x'>]><a/>"));
    good(S("<!DOCTYPE a [<!ATTLIST a x CDATA 'd&#10;' y (p|q) ' q ' z ID #IMPLIED w NMTOKENS "
           "#FIXED ' a  b '>]><a z='  i  '/>"),
         S("<!DOCTYPE a><a z=\"i\" x=\"d&#xA;\" y=\"q\" w=\"a b\"/>"));
    good(S("<!DOCTYPE a [<!ATTLIST a xmlns CDATA 'u'>]><a/>"), S("<!DOCTYPE a><a xmlns=\"u\"/>"));
    good(S("<!DOCTYPE a [<!ATTLIST a x CDATA 'd'>]><a x='e'/>"), S("<!DOCTYPE a><a x=\"e\"/>"));
    good(S("<!DOCTYPE a SYSTEM 'x.dtd' []><a>&skipped;</a>"),
         S("<!DOCTYPE a SYSTEM \"x.dtd\"><a/>"));
    good(S("<!DOCTYPE a [<!ENTITY e SYSTEM 'x'>]><a>[&e;]</a>"), S("<!DOCTYPE a><a>[]</a>"));
    good(S(XHTML_DT "<html " XH ">&nbsp;&times;<p title='&eacute;&NotEqualTilde;'/></html>"),
         S(XHTML_DT "<html " XH
                    ">\xC2\xA0\xC3\x97<p title=\"\xC3\xA9\xE2\x89\x82\xCC\xB8\"></p></html>"));
    bad(S(XHTML_DT "<html>&nosuch;</html>"));
    bad(S("<!DOCTYPE html><html>&nbsp;</html>"));
    bad(S("<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\"><html/>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '&y;'><!ENTITY y '&x;'>]><a>&x;</a>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '&x;'>]><a b='&x;'/>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '<b>'>]><a>&x;</b></a>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '</a><a>'>]><a>&x;</a>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '<'>]><a b='&x;'/>"));
    bad(S("<!DOCTYPE a [<!ENTITY x '&'>]><a/>"));
    bad(S("<!DOCTYPE a [<!ENTITY e SYSTEM 'x'>]><a b='&e;'/>"));
    bad(S("<!DOCTYPE a [<!ENTITY e SYSTEM 'x' NDATA n>]><a>&e;</a>"));
    bad(S("<!DOCTYPE a [<!ENTITY % p 'x'><!ENTITY y '%p;'>]><a/>"));
    bad(S("<!DOCTYPE a [%p;]><a/>"));
    bad(S("<!DOCTYPE a [<!ELEMENT a (b>]><a/>"));
    bad(S("<!DOCTYPE a [<!WHAT a>]><a/>"));
    bad(S("<!DOCTYPE a [ <a/>"));
    bad(S("<?xml version='1.0' standalone='yes'?><!DOCTYPE a SYSTEM 'x'><a>&e;</a>"));
    bad(S("<!DOCTYPE a [<!ATTLIST a x CDATA '<'>]><a/>"));
    bad(S("<!DOCTYPE a [<!ATTLIST a x WHAT 'q'>]><a/>"));

    Buf b = {0};
    buf_puts(&b, S("<!DOCTYPE a [<!ENTITY e0 'lolololol'>"));
    for (int i = 1; i < 12; i++)
        buf_printf(&b, "<!ENTITY e%d '&e%d;&e%d;&e%d;&e%d;&e%d;&e%d;&e%d;&e%d;&e%d;&e%d;'>", i,
                   i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1);
    size_t head = b.n;
    f64 t0      = cpu_ms();
    buf_puts(&b, S("]><a>&e11;</a>"));
    bad(buf_str(&b));
    b.n = head;
    buf_puts(&b, S("]><a b='&e11;'/>"));
    bad(buf_str(&b));
    b.n = head;
    buf_puts(&b, S("<!ATTLIST a b CDATA '&e11;'>]><a/>"));
    bad(buf_str(&b));
    b.n = 0;
    buf_puts(&b, S("<!DOCTYPE a [<!ENTITY % e0 '<!-- xxxxxxxxxxxxx -->'>"));
    for (int i = 1; i < 12; i++)
        buf_printf(&b,
                   "<!ENTITY %% e%d "
                   "'&#37;e%d;&#37;e%d;&#37;e%d;&#37;e%d;&#37;e%d;&#37;e%d;&#37;e%d;&#37;e%d;'>",
                   i, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1, i - 1);
    buf_puts(&b, S("%e11;]><a/>"));
    bad(buf_str(&b));
    b.n = 0;
    buf_puts(&b, S("<!DOCTYPE a [<!ATTLIST b"));
    for (int i = 0; i < 3000; i++)
        buf_printf(&b, " a%d CDATA 'x'", i);
    buf_puts(&b, S(">]><a>"));
    for (int i = 0; i < 20000; i++)
        buf_puts(&b, S("<b/>"));
    buf_puts(&b, S("</a>"));
    bad(buf_str(&b));
    CHECK(cpu_ms() - t0 < 10000);
    buf_free(&b);
}

/**
 * wpt domparsing/DOMParser-parseFromString-xml-parsererror.html
 * @return (void)
 */
static void wpt_parsererror(void) {
    static const char* const frag[] = {"<span x:test=\"testing\">1</span>",
                                       "< span>2</span>",
                                       "<span :test=\"testing\">3</span>",
                                       "<span><em>4</span></em>",
                                       "<span>5",
                                       "6</span>",
                                       "<span>7< /span>",
                                       "<span>8</ span>",
                                       "<span novalue>9</span>",
                                       "<span =\"noattr\">10</span>",
                                       "<span ::=\"test\">11</span>",
                                       "<span xmlns:=\"urn:x-test:test\">12</span>",
                                       "<span xmlns:xmlns=\"\">13</span>",
                                       "<span data-test=testing>14</span>",
                                       "15<span",
                                       "<8:test xmlns:8=\"urn:x-test:test\">16</8:test>",
                                       "<span xmlns:p1 xmlns:p2=\"urn:x-test:test\"/>17"};
    for (size_t i = 0; i < ARRAY_LEN(frag); i++) {
        Buf b = {0};
        buf_printf(&b,
                   XHTML_DT "\n<html " XH
                            " xml:lang=\"en\" lang=\"en\">\n<body>\n%s</body>\n</html>\n",
                   frag[i]);
        bad(buf_str(&b));
        buf_free(&b);
    }
}

static struct {
    int scripts, done;
    Buf log;
    Document* d;
} hk;

/**
 * Log a script and pause after every other one; "rip" removes the element being parsed.
 * @param ud (void*)
 * @param s (Element*)
 * @return (bool)
 */
static bool on_script(void* ud, Element* s) {
    Buf t = {0};
    node_text_content(&s->n, &t);
    buf_printf(&hk.log, "[script " STR_FMT "]", STR_ARG(buf_str(&t)));
    CHECK(s->n.parser_inserted && !s->n.already_started);
    if (str_eq(buf_str(&t), S("rip"))) {
        node_remove(s->n.parent);
        dom_collect_detached(hk.d);
    }
    buf_free(&t);
    return ++hk.scripts % 2;
}

/**
 * Count a finished element (HtmlParserHooks.element_done).
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void on_done(void* ud, Element* e) { hk.done++; }

/**
 * Check script hooks, pausing and resuming, and removal of the element being parsed.
 * @return (void)
 */
static void scripts(void) {
    HtmlParserHooks h = {.script = on_script, .element_done = on_done};
    hk.d              = doc_new(false);
    XmlParser* p =
        xml_parser_new(hk.d,
                       S("<html " XH "><script>a</script><p>x<script "
                         "src=''/>y</p><div><script>rip</script>gone<b/></div><i/></html>"),
                       &h);
    int runs = 1;
    while (!xml_parser_run(p))
        runs++;
    CHECK(runs == 3 && hk.scripts == 3 && hk.done == 8 && !xml_parser_error(p));
    xml_parser_free(p);
    CHECK_STR(buf_str(&hk.log), S("[script a][script ][script rip]"));
    Buf b = {0};
    ser(&hk.d->n, true, &b);
    CHECK_STR(
        buf_str(&b),
        S("<html " XH "><script>a</script><p>x<script src=\"\"></script>y</p><i></i></html>"));
    doc_free(hk.d);
    buf_free(&hk.log);
    Document* d = doc_new(false);
    CHECK(
        xml_parse(d, S("<svg xmlns='http://www.w3.org/2000/svg'><script>1</script></svg>"), NULL));
    CHECK(doc_element(d)->n.first->already_started);
    doc_free(d);
    buf_free(&b);
}

/**
 * Check a fragment parsed inside the innermost element of doc; want NULL means an error.
 * @param doc (Str)
 * @param in (Str)
 * @param want (const char*)
 * @return (void)
 */
static void frag(Str doc, Str in, const char* want) {
    Document* d = doc_new(false);
    Buf b       = {0};
    Str err;
    CHECK(xml_parse(d, doc, NULL));
    Element* ctx = doc_element(d);
    while (el_first_child(&ctx->n))
        ctx = el_first_child(&ctx->n);
    Node* f = xml_parse_fragment(d, ctx, in, &err);
    if (!want)
        CHECK(!f && err.n);
    else if (f) {
        ser(f, true, &b);
        CHECK_STR(buf_str(&b), str_c(want));
        CHECK(!err.p);
    } else {
        fprintf(stderr, STR_FMT ": %s\n", STR_ARG(in), err.p);
        CHECK(!"fragment parses");
    }
    free((char*)err.p);
    buf_free(&b);
    doc_free(d);
}

/**
 * Check fragments with inherited namespaces, and input that must be refused.
 * @return (void)
 */
static void fragments(void) {
    frag(S("<a/>"), S("x<b/>y"), "x<b/>y");
    frag(S("<a/>"), S(""), "");
    frag(S("<a xmlns='u' xmlns:p='v'><c/></a>"), S("<b/><p:b/>"),
         "<b xmlns=\"u\"/><p:b xmlns:p=\"v\"/>");
    frag(S("<a xmlns='u'><c xmlns=''/></a>"), S("<b/>"), "<b/>");
    frag(S("<p:a xmlns:p='u:a&quot; xmlns:q=&quot;evil'/>"), S("<p:x/>"),
         "<p:x xmlns:p=\"u:a&quot; xmlns:q=&quot;evil\"/>");
    frag(S("<a xmlns:p='u'><b xmlns:p='v'><c/></b></a>"), S("<p:x/>"), "<p:x xmlns:p=\"v\"/>");
    frag(S("<a/>"), S("</a>"), NULL);
    frag(S("<a/>"), S("x</a><a>y"), NULL);
    frag(S("<a/>"), S("<b>"), NULL);
    frag(S("<a/>"), S("<?xml version='1.0'?><b/>"), NULL);
    frag(S("<a/>"), S("<!DOCTYPE a><b/>"), NULL);
    frag(S("<a/>"), S("&x;"), NULL);
    frag(S("<a/>"), S("<q:b/>"), NULL);
    Document* d = doc_new(false);
    Node* f     = xml_parse_fragment(d, NULL, S("<script " XH ">x</script>"), NULL);
    CHECK(f && f->first->already_started);
    doc_free(d);
}

/**
 * Check that deep nesting, many attributes and many namespaces stay fast.
 * @return (void)
 */
static void hostile(void) {
    Buf b  = {0};
    f64 t0 = cpu_ms();
    for (int i = 0; i < 100000; i++)
        buf_puts(&b, S("<a>"));
    bad(buf_str(&b));
    b.n = 0;
    buf_puts(&b, S("<a"));
    for (int i = 0; i < 50000; i++)
        buf_printf(&b, " a%d='x'", i);
    buf_puts(&b, S("/>"));
    Document* d = doc_new(false);
    CHECK(xml_parse(d, buf_str(&b), NULL) && doc_element(d)->attrs.n == 50000);
    doc_free(d);
    b.n = 0;
    buf_puts(&b, S("<a"));
    for (int i = 0; i < 20000; i++)
        buf_printf(&b, " xmlns:a%d='u'", i);
    buf_puts(&b, S(">"));
    for (int i = 0; i < 20000; i++)
        buf_puts(&b, S("<a0:b a1:c='&amp;'/>"));
    buf_puts(&b, S("</a>"));
    d     = doc_new(false);
    Buf o = {0};
    CHECK(xml_parse(d, buf_str(&b), NULL) && xml_serialize(&d->n, true, true, &o));
    doc_free(d);
    b.n = 0;
    buf_puts(&b, S("<a>"));
    for (int i = 0; i < 200000; i++)
        buf_puts(&b, S("&#65;]"));
    buf_puts(&b, S("</a>"));
    d = doc_new(false);
    CHECK(xml_parse(d, buf_str(&b), NULL) && ((Text*)doc_element(d)->n.first)->data.n == 400000);
    doc_free(d);
    if (cpu_ms() - t0 > 5000)
        fprintf(stderr, "hostile inputs took %.0f ms\n", cpu_ms() - t0);
    CHECK(cpu_ms() - t0 < 20000);
    buf_free(&b);
    buf_free(&o);
}

/**
 * Parse damaged documents; accepted ones must survive a round trip.
 * @param rounds (int)
 * @return (void)
 */
static void fuzz(int rounds) {
    static const char* const seeds[] = {
        "<?xml version='1.0' encoding='u' standalone='no'?><!DOCTYPE a PUBLIC 'p' \"s\" [<!ENTITY "
        "x '<b>&#38;#60;</b>'><!ENTITY % q '<!ELEMENT a ANY>'>%q;<!ATTLIST a b CDATA 'c' d (e|f) "
        "#IMPLIED>]><a>&x;<!--c--><![CDATA[d]]></a>",
        "<p:a xmlns:p='u' xmlns='v' p:b='&lt;' xml:lang=\"en\"><b "
        "xmlns=''><p:c/>text&amp;&#x41;</b><?pi data?></p:a>",
        XHTML_DT "<html " XH "><head><title>&nbsp;</title></head><body "
                 "class='a'><script>x</script><template><br/></template></body></html>"};
    static const char* const bits[] = {
        "<",    ">",    "/",         "&",     ";",         "'",   "\"",       "=",
        " ",    "<!--", "-->",       "]]>",   "<![CDATA[", "<?",  "?>",       "]",
        "[",    "%",    ":",         "xmlns", "&x;",       "%q;", "<!ENTITY", "\xED\xA0\x80",
        "\xC3", "\x01", "<!DOCTYPE", "</a>",  "<a>",       "#",   "(",        ")",
        "|",    "\r"};
    u32 r = 99;
#define RND(n) (((r = r * 1664525 + 1013904223) >> 8) % (u32)(n))
    int ok = 0;
    for (int it = 0; it < rounds; it++) {
        Buf b = {0};
        Str s = str_c(seeds[it % 3]);
        buf_puts(&b, s);
        for (u32 k = 1 + RND(3); k; k--) {
            Str bit   = str_c(bits[RND(ARRAY_LEN(bits))]);
            size_t at = RND(b.n + 1), del = RND(4) ? 0 : RND(8);
            Buf n = {0};
            buf_put(&n, b.p, at);
            if (RND(5))
                buf_puts(&n, bit);
            else {
                size_t from = RND(b.n), len = RND(40);
                len = MIN(len, b.n - from);
                buf_put(&n, b.p + from, len);
            }
            if (at + del < b.n)
                buf_put(&n, b.p + at + del, b.n - at - del);
            buf_free(&b);
            b = n;
        }
        if (!RND(4))
            b.n = RND(b.n + 1);
        char* exact = xmalloc(b.n + 1);
        memcpy(exact, b.p, b.n);
        exact       = xrealloc(exact, b.n ? b.n : 1);
        Document* d = doc_new(false);
        if (xml_parse(d, str_n(exact, b.n), NULL)) {
            Buf o = {0}, o2 = {0};
            ok++;
            if (!xml_serialize(&d->n, true, true, &o)) {
                fprintf(stderr, "no serialization: " STR_FMT "\n", STR_ARG(buf_str(&b)));
                CHECK(false);
            } else {
                Document* e = doc_new(false);
                Str err;
                bool again = xml_parse(e, buf_str(&o), &err);
                if (again)
                    xml_serialize(&e->n, true, false, &o2);
                if (!again || !str_eq(buf_str(&o), buf_str(&o2))) {
                    fprintf(stderr, "in   " STR_FMT "\nout  " STR_FMT "\nout2 " STR_FMT "\n%s\n",
                            STR_ARG(buf_str(&b)), STR_ARG(buf_str(&o)), STR_ARG(buf_str(&o2)),
                            err.p ? err.p : "");
                    CHECK(!"round trip");
                }
                free((char*)err.p);
                doc_free(e);
            }
            buf_free(&o);
            buf_free(&o2);
        }
        Node* f = xml_parse_fragment(d, doc_element(d), str_n(exact, b.n), NULL);
        UNUSED(f);
        free(exact);
        doc_free(d);
        buf_free(&b);
    }
    CHECK(ok > rounds / 50);
    fprintf(stderr, "xml fuzz: %d of %d accepted\n", ok, rounds);
}

/**
 * Test the XML parser; an argument sets the number of fuzz rounds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    well_formedness();
    namespaces();
    dtd();
    wpt_parsererror();
    scripts();
    fragments();
    hostile();
    fuzz(argc > 1 ? atoi(argv[1]) : 20000);
    TEST_DONE();
}
