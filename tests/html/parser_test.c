#include "../test.h"
#include "dom.h"
#include <time.h>

/**
 * Return the processor time of this process in seconds; other load on the machine does not count.
 * @return (double)
 */
static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static Buf out;

/**
 * Serialize the children of a node; valid until the next call.
 * @param n (const Node*)
 * @return (Str)
 */
static Str inner(const Node* n) {
    out.n = 0;
    html_serialize(n, false, &out);
    return buf_str(&out);
}

/**
 * Serialize a node with itself included; valid until the next call.
 * @param n (const Node*)
 * @return (Str)
 */
static Str outer(const Node* n) {
    out.n = 0;
    html_serialize(n, true, &out);
    return buf_str(&out);
}

/**
 * Return the element with id s as a node, or NULL.
 * @param d (Document*)
 * @param s (const char*)
 * @return (Node*)
 */
static Node* id(Document* d, const char* s) {
    Element* e = doc_by_id(d, atom(str_c(s)));
    return e ? &e->n : NULL;
}

/**
 * Serialize a node with all its shadow roots into out; true when there were any.
 * @param n (const Node*)
 * @return (bool)
 */
static bool all_shadows(const Node* n) {
    VEC(Node*) roots = {0};
    for (Node* k = (Node*)n; k; k = node_next(k, n))
        if (is_el(k) && ((Element*)k)->shadow)
            vec_push(&roots, ((Element*)k)->shadow);
    out.n = 0;
    html_serialize_shadow(n, false, false, roots.p, roots.n, &out);
    bool any = roots.n;
    vec_free(&roots);
    return any;
}

#define PAGE(html, want) page(html, want, __LINE__)

/**
 * Check that html, parsed whole, bytewise and as a fragment, serializes to want.
 * @param html (const char*)
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static void page(const char* html, const char* want, int line) {
    for (int bytes = 0; bytes < 3; bytes++) {
        Document* d = doc_new(true);
        Node* body;
        if (bytes == 2) {
            body = html_parse_fragment(d, el_new(d, NS_HTML, T_div), str_c(html), false, true);
            all_shadows(body);
        } else {
            HtmlParser* p = html_parser_new(d, NULL, false);
            html_parser_feed(p, S("<!DOCTYPE html><body>"));
            if (!bytes)
                html_parser_feed(p, str_c(html));
            else
                for (const char* c = html; *c; c++)
                    html_parser_feed(p, str_n(c, 1));
            html_parser_finish(p);
            html_parser_free(p);
            all_shadows(&doc_body(d)->n);
        }
        if (!str_eq(buf_str(&out), str_c(want))) {
            t_fail_++;
            fprintf(stderr, "FAIL %s:%d mode %d\n got: " STR_FMT "\nwant: %s\n", __FILE__, line,
                    bytes, STR_ARG(buf_str(&out)), want);
        } else
            t_pass_++;
        doc_free(d);
    }
}

/**
 * Check template patches: markers, ranges, scoping, nesting and foreign targets.
 * @return (void)
 */
static void patches(void) {
    PAGE("<div><?marker name=\"p\"> content</div><template for=p>Some</template>",
         "<div>Some content</div>");
    PAGE("<div>Some<?start name=\"p\"?></div><template for=p><span> "
         "</span><span>content</span></template>",
         "<div>Some<span> </span><span>content</span></div>");
    PAGE("<div><?marker name=\"a\"><?start name=\"p\">Old<?end><?marker name=\"z\"></div><template "
         "for=p>New</template><template for=z>post</template><template for=a>pre</template>",
         "<div>preNewpost</div>");
    PAGE("<template for=none>x</template>", "<template for=\"none\">x</template>");
    PAGE("<div id=o><?start name=\"d\">out<?end></div><div><?start name=\"d\">in<?end><template "
         "for=d>new</template></div>",
         "<div id=\"o\"><?start name=\"d\"?>out<?end ?></div><div>new</div>");
    PAGE("<div><?start name=\"p\">Old<?end></div><template "
         "for=p><table><span>X</span></table></template>",
         "<div><span>X</span><table></table></div>");
    PAGE("<div><?start name=\"p\">Old<?end></div><template for=p><tr><div>X</div></tr></template>",
         "<div><tr></tr><div>X</div></div>");
    PAGE("<div><?start name=\"o\">old<?end></div><template for=o>before<?marker "
         "name=\"i\">after<template for=i>PATCHED</template></template>",
         "<div>beforePATCHEDafter</div>");
    PAGE("<div><template shadowrootmode=open><p><?start name=\"d\">Old<?end></p><template "
         "for=d>New</template></template></div>",
         "<div><template shadowrootmode=\"open\"><p>New</p></template></div>");
    PAGE(
        "<div><?start name=\"ph#a\"?><?start name=\"ph#\"?><?end?><?end?><?marker "
        "name=\"ph#\"?></div><template for=\"ph#a\">a</template><template for=\"ph#\">b</template>",
        "<div>ab</div>");
    PAGE("<p><?marker name=\"p\" name=\"q\"></p><template for=p>x</template>",
         "<p><?marker name=\"p\" name=\"q\"?></p><template for=\"p\">x</template>");
    PAGE("<p><?marker name=\"j\" junk></p><template for=j>x</template>",
         "<p><?marker name=\"j\" junk?></p><template for=\"j\">x</template>");
    PAGE("<p><?marker name=\"n\"o=\"1\"></p><template for=n>x</template>",
         "<p><?marker name=\"n\"o=\"1\"?></p><template for=\"n\">x</template>");
    PAGE("<p><?marker name=\"g\" o=\"1\"></p><template for=g>x</template>", "<p>x</p>");

    PAGE("<svg><?marker name=\"s\"></svg><template for=s><clippath /><g id=a></g></template>",
         "<svg><clipPath></clipPath><g id=\"a\"></g></svg>");
    PAGE("<svg><text><?marker name=\"s\"></text></svg><template "
         "for=s><![CDATA[<raw>&t</raw>]]></template>",
         "<svg><text>&lt;raw&gt;&amp;t&lt;/raw&gt;</text></svg>");
    PAGE("<div><?marker name=\"s\"></div><template for=s><![CDATA[<n>]]></template>",
         "<div><!--[CDATA[<n-->]]&gt;</div>");
    PAGE("<svg><?marker name=\"s\"></svg><template for=s><g/><div>hi</div></p></br><g/></template>",
         "<svg><g></g>hi<g></g></svg>");
    PAGE("<svg><?marker name=\"s\"></svg><template for=s><text>a<p>b</p>c</text><rect/></template>",
         "<svg><text>abc</text><rect></rect></svg>");
    PAGE("<svg><?marker name=\"s\"></svg><template for=s><font></font><font "
         "face=x></font><g/></template>",
         "<svg><font></font><g></g></svg>");
    PAGE("<svg><?marker name=\"s\"></svg><template "
         "for=s><foreignObject><svg><div>hi</div></svg></foreignObject><g/></template>",
         "<svg><foreignObject><svg></svg><div>hi</div></foreignObject><g></g></svg>");
    PAGE("<svg><?marker name=\"s\"></svg><template "
         "for=s><foreignObject><td>x</td></foreignObject></template>",
         "<svg><foreignObject>x</foreignObject></svg>");
    PAGE("<math><mi><?marker name=\"s\"></mi></math><template for=s>x</template>",
         "<math><mi><?marker name=\"s\"?></mi></math><template for=\"s\">x</template>");
    PAGE("<div><svg><?marker name=\"s\"></svg><template "
         "for=s></div><g></div></span><circle/></g></template><i>x</i></div>",
         "<div><svg><g><circle></circle></g></svg><i>x</i></div>");
    PAGE("<table><caption><svg><?marker name=\"s\"></svg></caption><template "
         "for=s></template><tr><td>ok</table>",
         "<table><caption><svg></svg></caption><tbody><tr><td>ok</td></tr></tbody></table>");

    Document* d = doc_new(true);
    html_parse(d,
               S("<!DOCTYPE html><head><?start "
                 "name=\"t\"?><title>Old</title><?end?></head><body><template "
                 "for=t><title>New</title></template>"),
               false);
    CHECK_STR(outer(&doc_element(d)->n),
              S("<html><head><title>New</title></head><body></body></html>"));
    doc_free(d);
    d = doc_new(true);
    html_parse(d, S("<!DOCTYPE html><head><?marker name=\"h\"></head><body></body>"), false);
    Node* f =
        html_parse_fragment(d, doc_body(d), S("<template for=h><meta></template>"), false, false);
    CHECK_STR(inner(f), S("<template for=\"h\"><meta></template>"));
    doc_free(d);
}

/**
 * Check declarative shadow roots, their attributes, and where they stay plain templates.
 * @return (void)
 */
static void shadows(void) {
    PAGE("<div><template shadowrootmode=closed shadowrootdelegatesfocus shadowrootclonable "
         "shadowrootserializable "
         "shadowrootslotassignment=manual>a<slot></slot></template>light</div>",
         "<div><template shadowrootmode=\"closed\" shadowrootdelegatesfocus=\"\" "
         "shadowrootserializable=\"\" shadowrootslotassignment=\"manual\" "
         "shadowrootclonable=\"\">a<slot></slot></template>light</div>");

    PAGE("<p><template shadowrootmode=open>1</template><template "
         "shadowrootmode=open>2</template></p>",
         "<p><template shadowrootmode=\"open\">1</template><template "
         "shadowrootmode=\"open\">2</template></p>");
    PAGE("<p><template shadowrootmode=x>1</template></p>",
         "<p><template shadowrootmode=\"x\">1</template></p>");
    PAGE("<b><template shadowrootmode=open>1</template></b>",
         "<b><template shadowrootmode=\"open\">1</template></b>");
    Document* d = doc_new(true);
    html_parse(d,
               S("<!DOCTYPE html><p id=a><template shadowrootmode=open><b>1</b></template>x</p><b "
                 "id=b><template shadowrootmode=open>1</template></b>"),
               false);
    Element *a = (Element*)id(d, "a"), *b = (Element*)id(d, "b");
    CHECK(a->shadow && ((ShadowRoot*)a->shadow)->declarative && !((ShadowRoot*)a->shadow)->closed &&
          !b->shadow);
    CHECK_STR(inner(&a->n), S("x"));
    CHECK_STR(inner(a->shadow), S("<b>1</b>"));
    doc_free(d);
    d                        = doc_new(true);
    d->no_declarative_shadow = true;
    html_parse(d, S("<!DOCTYPE html><p id=a><template shadowrootmode=open>1</template>x</p>"),
               false);
    CHECK(!((Element*)id(d, "a"))->shadow);
    doc_free(d);
}

typedef struct Play {
    HtmlParser* p;
    Buf log;
    int pause;
    bool nested;
} Play;

/**
 * Log a script and write what its text asks for; true pauses for scripts with a src.
 * @param ud (void*)
 * @param s (Element*)
 * @return (bool)
 */
static bool on_script(void* ud, Element* s) {
    Play* y = ud;
    Buf b   = {0};
    node_text_content(&s->n, &b);
    Str t = buf_str(&b), src = el_get(s, A_src);
    bool pause = src.p != NULL;
    buf_printf(&y->log, "[" STR_FMT "]", STR_ARG(src.p ? src : t));
    if (!pause)
        for (size_t i = 0; i < t.n;) {
            ptrdiff_t bar = str_find_ch(str_sub(t, i, t.n), '|');
            size_t end    = bar < 0 ? t.n : i + (size_t)bar;
            Str part      = str_sub(t, i, end);
            if (str_starts(part, S("w:"))) {
                for (size_t k = 0; k < part.n; k++)
                    if (part.p[k] == '~')
                        b.p[i + k] = '<';
                html_parser_write(y->p, str_sub(part, 2, part.n));
            }
            i = end + 1;
        }
    buf_free(&b);
    return pause;
}

/**
 * Parse html with on_script as its script hook; finish says that no more input comes.
 * @param y (Play*)
 * @param html (const char*)
 * @param finish (bool)
 * @return (Document*)
 */
static Document* play(Play* y, const char* html, bool finish) {
    Document* d = doc_new(true);
    *y          = (Play){0};
    y->p        = html_parser_new(d, &(HtmlParserHooks){.ud = y, .script = on_script}, true);
    html_parser_feed(y->p, str_c(html));
    if (finish)
        html_parser_finish(y->p);
    return d;
}

/**
 * Free the parser, log and document of play().
 * @param y (Play*)
 * @param d (Document*)
 * @return (void)
 */
static void end(Play* y, Document* d) {
    html_parser_free(y->p);
    buf_free(&y->log);
    doc_free(d);
}

/**
 * Serialize the content of the body; valid until the next call.
 * @param d (Document*)
 * @return (Str)
 */
static Str body(Document* d) { return inner(&doc_body(d)->n); }

/**
 * document.open() from a script drops the parser that runs it, here from inside a nested write.
 * @param ud (void*)
 * @param s (Element*)
 * @return (bool)
 */
static bool free_it(void* ud, Element* s) {
    HtmlParser** p = ud;
    if (el_has(s, A_src)) {
        html_parser_free(*p);
        *p = NULL;
    } else
        html_parser_write(*p, S("<b>w<script src=1></script>never"));
    return false;
}

/**
 * Check that a script hook may free the parser that calls it.
 * @return (void)
 */
static void freed_in_hook(void) {
    for (int bytes = 0; bytes < 2; bytes++) {
        Document* d   = doc_new(true);
        HtmlParser* p = html_parser_new(d, NULL, true);
        html_parser_free(p);
        p        = NULL;
        p        = html_parser_new(d, &(HtmlParserHooks){.ud = &p, .script = free_it}, true);
        Str page = S("<body>a<script>1</script>more<p>text");
        if (!bytes)
            html_parser_feed(p, page);
        for (size_t i = 0; bytes && p && i < page.n; i++)
            html_parser_feed(p, str_sub(page, i, i + 1));
        CHECK(!p);
        CHECK_STR(body(d), S("a<script>1</script><b>w<script src=\"1\"></script></b>"));
        doc_free(d);
    }
}

/**
 * Check the order of document.write() output with inline, nested and external scripts.
 * @return (void)
 */
static void writes(void) {
    Play y;
    Document* d = play(&y, "<body>1<script>w:2</script>3", true);
    CHECK(html_parser_done(y.p));
    CHECK_STR(body(d), S("1<script>w:2</script>23"));
    end(&y, d);
    d = play(&y, "<body><script>w:~b|w: id=x</script> class=y>t</b>", true);
    CHECK_STR(body(d), S("<script>w:~b|w: id=x</script><b id=\"x\" class=\"y\">t</b>"));
    end(&y, d);
    d = play(&y, "<body><script>w:~script>w:in~/script>|w:out</script>end", true);
    CHECK_STR(buf_str(&y.log), S("[w:~script>w:in~/script>|w:out][w:in]"));
    end(&y, d);

    d = play(&y, "<body>a<script src=1></script>b", false);
    CHECK(!html_parser_done(y.p));
    CHECK_STR(body(d), S("a<script src=\"1\"></script>"));
    html_parser_feed(y.p, S("c"));
    html_parser_finish(y.p);
    CHECK(!html_parser_done(y.p));
    html_parser_write(y.p, S("<i>w"));
    html_parser_write(y.p, S("</i>"));
    html_parser_resume(y.p);
    CHECK(html_parser_done(y.p));
    CHECK_STR(body(d), S("a<script src=\"1\"></script><i>w</i>bc"));
    end(&y, d);
    d = play(&y, "<body><script src=1></script>z", true);
    html_parser_write(y.p, S("<script src=2></script>after"));
    CHECK_STR(buf_str(&y.log), S("[1][2]"));
    html_parser_resume(y.p);
    CHECK(!html_parser_done(y.p));
    html_parser_write(y.p, S("two"));
    html_parser_resume(y.p);
    CHECK(html_parser_done(y.p));
    CHECK_STR(body(d), S("<script src=\"1\"></script><script src=\"2\"></script>twoafterz"));
    end(&y, d);
    d = play(&y, "<body><script>w:~script src=2>~/script>x|w:y</script>z", true);
    CHECK(!html_parser_done(y.p));
    html_parser_resume(y.p);
    CHECK(html_parser_done(y.p));
    CHECK_STR(body(d),
              S("<script>w:~script src=2>~/script>x|w:y</script><script src=\"2\"></script>xyz"));
    end(&y, d);
    d = play(&y, "<body><p>abc", false);
    CHECK_STR(body(d), S("<p>abc</p>"));
    html_parser_feed(y.p, S("d&am"));
    CHECK_STR(body(d), S("<p>abcd</p>"));
    html_parser_feed(y.p, S("p;<b"));
    CHECK_STR(body(d), S("<p>abcd&amp;</p>"));
    end(&y, d);
    d = play(&y, "<body><p>abc<script src=1></script>rest", false);
    end(&y, d);
    d = play(&y, "<body><p>abc", false);
    end(&y, d);
    d = play(&y, "", false);
    html_parser_write(y.p, S("<body><pre>x\r"));
    html_parser_write(y.p, S("\ny"));
    html_parser_finish(y.p);
    CHECK_STR(body(d), S("<pre>x\ny</pre>"));
    end(&y, d);
}

typedef struct Forms {
    int n;
    Element *control, *form;
    int done;
} Forms;

/**
 * Record a form owner reported by the parser (HtmlParserHooks.form_owner).
 * @param ud (void*)
 * @param c (Element*)
 * @param f (Element*)
 * @return (void)
 */
static void on_owner(void* ud, Element* c, Element* f) {
    Forms* o = ud;
    o->n++;
    o->control = c;
    o->form    = f;
}

/**
 * Count a finished element (HtmlParserHooks.element_done).
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void on_done(void* ud, Element* e) {
    (void)e;
    ((Forms*)ud)->done++;
}

/**
 * Check that a control in a broken table form is given its form owner.
 * @return (void)
 */
static void form_owner(void) {
    Document* d   = doc_new(true);
    Forms o       = {0};
    HtmlParser* p = html_parser_new(
        d, &(HtmlParserHooks){.ud = &o, .form_owner = on_owner, .element_done = on_done}, false);
    html_parser_feed(p,
                     S("<!DOCTYPE html><table><form id=f><tr><td><input id=i></table><p><b>x</p>"));
    html_parser_finish(p);
    html_parser_free(p);
    CHECK(o.n == 1 && o.control == (Element*)id(d, "i") && o.form == (Element*)id(d, "f"));
    CHECK(o.done >= 9);
    doc_free(d);
}

/**
 * Check serialization of escapes, raw text, void elements, namespaces and noscript.
 * @return (void)
 */
static void serialization(void) {
    static const char* const same[] = {
        "<a b=\"&amp;&nbsp;&quot;&lt;&gt;\"></a>",
        "&amp;&nbsp;&lt;&gt;\"",
        "<style><&></style>",
        "<xmp><&></xmp>",
        "<iframe><&></iframe>",
        "<noembed><&></noembed>",
        "<noframes><&></noframes>",
        "<!--data-->",
        "<a><b><c></c></b><d>e</d></a>",
        "<svg xlink:href=\"a\"></svg>",
        "<template><table><tbody><tr><td></td></tr></tbody></table></template>",
        ("<area><base><basefont><bgsound><br><embed><hr><img><input><keygen><link><meta><param><"
         "source><track><wbr>"),
        "<svg><style>&lt;</style></svg>",
        "<?target data?>",
        "<?target ?>"};
    Document* d  = doc_new(true);
    Element* div = el_new(d, NS_HTML, T_div);
    for (size_t i = 0; i < ARRAY_LEN(same); i++)
        CHECK_STR(inner(html_parse_fragment(d, div, str_c(same[i]), false, false)), str_c(same[i]));
    Element* span = el_new(d, NS_HTML, T_span);
    el_set_ns(span, atom(S("http://www.w3.org/XML/1998/namespace")), atom(S("abc:foo")), S("1"));
    el_set_ns(span, atom(S("http://www.w3.org/2000/xmlns/")), atom(S("xmlns:foo")), S("2"));
    el_set_ns(span, atom(S("http://www.w3.org/2000/xmlns/")), atom(S("xmlns")), S("3"));
    el_set_ns(span, atom(S("fake")), atom(S("abc:def")), S("4"));
    CHECK_STR(outer(&span->n),
              S("<span xml:foo=\"1\" xmlns:foo=\"2\" xmlns=\"3\" abc:def=\"4\"></span>"));
    Element* br = el_new(d, NS_HTML, T_br);
    node_append(&br->n, text_new(d, S("x")));
    CHECK_STR(outer(&br->n), S("<br>"));
    CHECK_STR(inner(&br->n), S(""));
    d->scripting = true;
    CHECK_STR(inner(html_parse_fragment(d, div, S("<noscript><&></noscript>"), true, false)),
              S("<noscript><&></noscript>"));
    d->scripting = false;
    CHECK_STR(inner(html_parse_fragment(d, div, S("<noscript>&lt;&amp;</noscript>"), false, false)),
              S("<noscript>&lt;&amp;</noscript>"));
    CHECK_STR(
        inner(html_parse_fragment(d, el_new(d, NS_HTML, T_textarea), S("a<b>&amp;"), false, false)),
        S("a&lt;b&gt;&amp;"));
    CHECK_STR(
        inner(html_parse_fragment(d, el_new(d, NS_HTML, T_tr), S("<td>a<td>b"), false, false)),
        S("<td>a</td><td>b</td>"));
    doc_free(d);
    d = doc_new(true);
    html_parse(d, S("<!DOCTYPE html PUBLIC \"a\" \"b\"><title>t</title><p>x"), false);
    CHECK_STR(inner(&d->n),
              S("<!DOCTYPE html><html><head><title>t</title></head><body><p>x</p></body></html>"));
    doc_free(d);
}

typedef struct Shape {
    const char *name, *head, *rep, *tail;
} Shape;

/**
 * Return the seconds needed to parse a shape repeated up to n bytes.
 * @param s (const Shape*)
 * @param n (size_t)
 * @return (double)
 */
static double timed(const Shape* s, size_t n) {
    Buf b = {0};
    buf_puts(&b, str_c(s->head));
    for (int k = 0; b.n < n; k++)
        for (const char* c = s->rep; *c; c++) {
            if (*c == '%')
                buf_printf(&b, "%d", k);
            else
                buf_putc(&b, *c == '\1' ? '\0' : *c);
        }
    buf_puts(&b, str_c(s->tail));
    Document* d = doc_new(true);
    double t    = now();
    html_parse(d, buf_str(&b), false);
    t = now() - t;
    buf_free(&b);
    Buf o = {0};
    html_serialize(&d->n, false, &o);
    buf_free(&o);
    doc_free(d);
    return t;
}

/**
 * Check that parse time grows about linearly for shapes that invite quadratic work.
 * @return (void)
 */
static void hostile(void) {
    static const Shape shapes[] = {
        {"nested div", "", "<div>", ""},
        {"nested div closed", "", "<div>", "</div></div>"},
        {"formatting", "", "<b>", ""},
        {"formatting distinct p", "", "<b><p>", ""},
        {"a in a", "", "<a>", ""},
        {"a with blocks", "", "<a><div>", ""},
        {"adoption", "", "<b><div></b>", ""},
        {"adoption font", "<p>", "<font size=1><p></font>x", ""},
        {"many i then /b", "<b>", "<i><div>x", "</b></b></b>"},
        {"unclosed p button", "", "<p><button>", ""},
        {"stray end tags", "<div><div><div><div>", "</p></b></x>", ""},
        {"stray under depth", "<div><span><em><u><s>", "</section>", ""},
        {"deep then stray", "", "<span></section>", ""},
        {"li", "<ul>", "<li>", ""},
        {"nested ul li", "", "<ul><li>", ""},
        {"dd", "<dl>", "<dd><div>", ""},
        {"tables", "", "<table>", ""},
        {"nested tables", "", "<table><tr><td>", ""},
        {"foster text", "<table>", "a<b>", ""},
        {"foster tr", "<table>", "<tr>x", ""},
        {"svg", "", "<svg>", ""},
        {"svg breakout", "", "<svg><g><p>", ""},
        {"svg end tags", "<svg><g><g>", "</x>", ""},
        {"template", "", "<template>", ""},
        {"template tr", "", "<template><tr>", ""},
        {"attributes", "<a ", "a% ", ">"},
        {"one attribute", "<a b='", "x", "'>"},
        {"same attribute", "<a ", "b ", ">"},
        {"comment", "<!--", "-", ""},
        {"comment lt", "<!--", "<!-", ""},
        {"text", "", "x", ""},
        {"nul", "<table>", "\1", ""},
        {"entities", "", "&amp;&notit;&", ""},
        {"long entity", "&", "CounterClockwiseContourIntegra", ""},
        {"numeric", "&#", "9", ";"},
        {"options", "<select>", "<option>x", ""},
        {"nested select", "", "<select><div><option>", ""},
        {"selectedcontent", "<select><button>", "<selectedcontent></selectedcontent>",
         "</button><option>x"},
        {"optgroup", "<select>", "<optgroup><option>", ""},
        {"rcdata", "<title>", "</titl", ""},
        {"script", "<script>", "<!--<script", ""},
        {"cdata", "<svg><![CDATA[", "]", ""},
        {"head stuff", "", "<style></style><meta>", ""},
        {"body attrs", "<body>", "<body a=1>", ""},
        {"html attrs", "", "<html a=1>", ""},
        {"nobr", "", "<nobr>", ""},
        {"nobr div", "", "<nobr><div>", ""},
        {"h1", "", "<h1>", ""},
        {"ruby", "<ruby>", "<rb><rt>", ""},
        {"button", "", "<button>", ""},
        {"form", "", "<form>", "</form>"},
        {"patch", "<div><?marker name=\"a\"></div>",
         "<template for=a><?marker name=\"a\"></template>", ""},
        {"patch miss", "<div><?marker name=\"a\"></div>", "<template for=b></template>", ""},
        {"markers", "", "<?marker name=\"a\">", "<template for=b></template>"},
        {"markers distinct", "", "<i><?marker name=\"%\"></i>", "<template for=b></template>"},
        {"patch each", "", "<i><?marker name=\"%\"></i><template for=%>x</template>", ""},
        {"patch from head", "<?marker name=\"a\"><p>",
         "<template for=a><u><?marker name=\"a\"></u></template>", ""},
        {"shadow", "", "<div><template shadowrootmode=open>", ""},
        {"frameset", "", "<frameset>", ""},
        {"ids", "", "<i id=x></i>", ""},
        {"caption", "<table>", "<caption><table>", ""},
        {"mi", "<math>", "<mi><div>", ""},
        {"after body", "</body>", "<!--x--></body>", ""},
        {"a unclosed b", "", "<a><b></a>", ""},
        {"pi", "", "<?x y>", ""},
        {"object", "", "<object><b>", ""},
        {"object end", "<b><object>", "</b>", "</object>"},
    };
    size_t base = 60000;
    for (size_t i = 0; i < ARRAY_LEN(shapes); i++) {
        double a = timed(&shapes[i], base), b = 0;
        for (int again = 0; again < 3; again++) {
            b = timed(&shapes[i], base * 8);
            if (b < 0.05 || b < 8 * 3 * a)
                break;
            a = MAX(a, timed(&shapes[i], base));
        }
        if (getenv("SHAPES"))
            setvbuf(stdout, NULL, _IOLBF, 0);
        bool ok = b < 0.05 || b < 8 * 3 * a;
        if (!ok || getenv("SHAPES"))
            printf("%-22s %7.2f ms -> %7.2f ms\n", shapes[i].name, a * 1e3, b * 1e3);
        CHECK(ok);
    }
    Document* d  = doc_new(true);
    Element *top = el_new(d, NS_HTML, T_div), *cur = top;
    for (int i = 0; i < 100000; i++) {
        Element* e = el_new(d, NS_HTML, T_div);
        node_append(&cur->n, &e->n);
        cur = e;
    }
    Buf o = {0};
    html_serialize(&top->n, true, &o);
    CHECK(o.n == 100001 * 11);
    buf_free(&o);
    node_append(&d->n, &top->n);
    Node* c = node_clone(&top->n, d, true);
    CHECK(node_is_equal(c, &top->n));
    node_normalize(c);
    doc_free(d);
}

static u64 seed = 0x9E3779B97F4A7C15u;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (u32)(seed >> 20) % n;
}

/**
 * Write, remove nodes and collect garbage at random from inside a script hook.
 * @param ud (void*)
 * @param s (Element*)
 * @return (bool)
 */
static bool fuzz_script(void* ud, Element* s) {
    HtmlParser* p = *(HtmlParser**)ud;
    static int depth;
    if (depth < 4 && rnd(2)) {
        depth++;
        static const char* const w[] = {"<script>x</script>", "<b>",       "</table>", "text",
                                        "<script>",           "</script>", "<!--",     "-->",
                                        "<table><tr>",        "\r",        "&am",      "p;"};
        for (u32 i = rnd(4); i; i--)
            html_parser_write(p, str_c(w[rnd(ARRAY_LEN(w))]));
        depth--;
    }
    if (!rnd(4) && s->n.parent)
        node_remove(rnd(2) || !s->n.parent->parent ? &s->n : s->n.parent);
    if (!rnd(12) && doc_body(s->n.doc))
        node_remove(&doc_body(s->n.doc)->n);
    if (!rnd(8))
        dom_collect_detached(s->n.doc);
    return !rnd(3);
}

/**
 * Check the links between parents, children and siblings below root, templates included.
 * @param root (const Node*)
 * @return (void)
 */
static void check_tree(const Node* root) {
    for (const Node* n = root; n; n = node_next((Node*)n, root)) {
        if ((n->first == NULL) != (n->last == NULL) ||
            (n->first && (n->first->parent != n || n->first->prev)) ||
            (n->next && (n->next->prev != n || n->next->parent != n->parent))) {
            CHECK(!"tree links");
            return;
        }
        if (is_el(n) && ((const Element*)n)->content)
            check_tree(((const Element*)n)->content);
    }
}

/**
 * Write 1 to 60 random pieces of markup, sometimes with a few bytes overwritten.
 * @param b (Buf*)
 * @return (void)
 */
static void random_markup(Buf* b) {
    static const char* const bits[] = {"<div>",
                                       "</div>",
                                       "<b>",
                                       "</b>",
                                       "<i>",
                                       "</i>",
                                       "<a href=x>",
                                       "</a>",
                                       "<p>",
                                       "</p>",
                                       "<table>",
                                       "</table>",
                                       "<tr>",
                                       "<td>",
                                       "</td>",
                                       "<caption>",
                                       "<col>",
                                       "<colgroup>",
                                       "<select>",
                                       "<option>",
                                       "</select>",
                                       "<optgroup>",
                                       "<button>",
                                       "<selectedcontent>",
                                       "<template>",
                                       "</template>",
                                       "<template for=a>",
                                       "<?marker name=\"a\"?>",
                                       "<?start name=\"a\"?>",
                                       "<?end?>",
                                       "<template shadowrootmode=open>",
                                       "<svg>",
                                       "</svg>",
                                       "<math>",
                                       "<mi>",
                                       "<annotation-xml encoding=text/html>",
                                       "<foreignObject>",
                                       "<title>",
                                       "</title>",
                                       "<style>",
                                       "</style>",
                                       "<script>",
                                       "</script>",
                                       "<script src=x>",
                                       "<!--",
                                       "-->",
                                       "<![CDATA[",
                                       "]]>",
                                       "<!DOCTYPE html>",
                                       "<html>",
                                       "<head>",
                                       "</head>",
                                       "<body>",
                                       "</body>",
                                       "</html>",
                                       "<frameset>",
                                       "<frame>",
                                       "<form>",
                                       "</form>",
                                       "<input>",
                                       "<li>",
                                       "<dd>",
                                       "<h1>",
                                       "</h2>",
                                       "<nobr>",
                                       "<font size=1>",
                                       "</font>",
                                       "<object>",
                                       "</object>",
                                       "<ruby>",
                                       "<rt>",
                                       "<br>",
                                       "</br>",
                                       "<plaintext>",
                                       "<textarea>",
                                       "</textarea>",
                                       "<noscript>",
                                       "</noscript>",
                                       "x",
                                       " ",
                                       "\n",
                                       "\r",
                                       "&",
                                       "&amp",
                                       "&#x",
                                       "&#0;",
                                       "=",
                                       "'",
                                       "\"",
                                       "<",
                                       ">",
                                       "/",
                                       "?",
                                       "<image>",
                                       "<hr>"};
    for (u32 i = 1 + rnd(60); i; i--)
        buf_puts(b, str_c(bits[rnd(ARRAY_LEN(bits))]));
    for (u32 i = rnd(3) ? 0 : rnd(6); i; i--)
        b->p[rnd((u32)b->n)] = (char)rnd(256);
}

/**
 * Parse markup as a fragment in a random context, check the tree and serialize it.
 * @param d (Document*)
 * @param s (Str)
 * @return (void)
 */
static void fuzz_fragment(Document* d, Str s) {
    static const Atom ctxs[] = {T_div,      T_table,    T_tr,       T_td,      T_select,
                                T_template, T_html,     T_head,     T_body,    T_title,
                                T_script,   T_frameset, T_colgroup, T_caption, T_textarea,
                                T_noscript, T_plaintext};
    Namespace ns             = rnd(5) ? NS_HTML : rnd(2) ? NS_SVG : NS_MATHML;
    Node* f = html_parse_fragment(d, el_new(d, ns, ctxs[rnd(ARRAY_LEN(ctxs))]), s, rnd(2), rnd(2));
    check_tree(f);
    Buf o = {0};
    html_serialize_shadow(f, false, true, NULL, 0, &o);
    buf_free(&o);
}

/**
 * Parse markup in random pieces, check the tree, serialize it and sometimes compare a clone.
 * @param d (Document*)
 * @param s (Str)
 * @return (void)
 */
static void fuzz_document(Document* d, Str s) {
    HtmlParser* p     = NULL;
    HtmlParserHooks h = {.ud = &p, .script = fuzz_script};
    p                 = html_parser_new(d, &h, rnd(2));
    int waiting       = 0;
    for (size_t i = 0; i < s.n;) {
        size_t n = 1 + rnd(40);
        html_parser_feed(p, str_sub(s, i, i + n));
        i += n;
        if (!rnd(6))
            html_parser_write(p, S("<u>w"));
        if (!rnd(3))
            html_parser_resume(p);
    }
    if (rnd(8)) {
        html_parser_finish(p);
        while (!html_parser_done(p) && waiting++ < 5000)
            html_parser_resume(p);
        CHECK(html_parser_done(p));
    }
    html_parser_free(p);
    check_tree(&d->n);
    Buf o = {0};
    html_serialize(&d->n, false, &o);
    buf_free(&o);
    if (rnd(2)) {
        Node* c = node_clone(&d->n, d, true);
        CHECK(node_is_equal(c, &d->n));
        doc_free((Document*)c);
    }
}

/**
 * Parse random tag soup in random pieces; the tree must stay well linked.
 * @param rounds (int)
 * @return (void)
 */
static void fuzz(int rounds) {
    for (int r = 0; r < rounds; r++) {
        Buf b = {0};
        random_markup(&b);
        Document* d = doc_new(true);
        if (rnd(4) == 0)
            fuzz_fragment(d, buf_str(&b));
        else
            fuzz_document(d, buf_str(&b));
        dom_collect_detached(d);
        doc_free(d);
        buf_free(&b);
    }
}

/**
 * Print parse and serialize speed for a file; returns the exit status.
 * @param path (const char*)
 * @return (int)
 */
static int bench(const char* path) {
    Buf b = {0};
    if (!file_read(path, &b))
        return 1;
    double best = 1e9, chunked = 1e9, ser = 1e9;
    size_t nodes = 0;
    for (int i = 0; i < 15; i++) {
        Document* d = doc_new(true);
        double t    = now();
        html_parse(d, buf_str(&b), true);
        best  = MIN(best, now() - t);
        nodes = 0;
        for (Node* n = &d->n; n; n = node_next(n, NULL))
            nodes++;
        t     = now();
        Buf o = {0};
        html_serialize(&d->n, false, &o);
        ser = MIN(ser, now() - t);
        buf_free(&o);
        doc_free(d);
        d             = doc_new(true);
        HtmlParser* p = html_parser_new(d, NULL, true);
        t             = now();
        for (size_t k = 0; k < b.n; k += 1400)
            html_parser_feed(p, str_sub(buf_str(&b), k, k + 1400));
        html_parser_finish(p);
        chunked = MIN(chunked, now() - t);
        html_parser_free(p);
        doc_free(d);
    }
    double mb = (double)b.n / 1e6;
    printf("%s: %.2f MB, %zu nodes: parse %.0f MB/s, in 1400-byte chunks %.0f MB/s, serialize %.0f "
           "MB/s\n",
           path, mb, nodes, mb / best, mb / chunked, mb / ser);
    buf_free(&b);
    return 0;
}

/**
 * parser_test [fuzz rounds] | parser_test bench FILE
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 2 && !strcmp(argv[1], "bench"))
        return bench(argv[2]);
    patches();
    shadows();
    writes();
    freed_in_hook();
    form_owner();
    serialization();
    if (!getenv("NO_HOSTILE"))
        hostile();
    fuzz(argc > 1 ? atoi(argv[1]) : 20000);
    buf_free(&out);
    TEST_DONE();
}
