#include "selector_util.h"

/**
 * Check that query, query-all and matches agree with a list of ids separated by spaces.
 * @param d (Document*)
 * @param root (Node*)
 * @param sel (const char*)
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static void q_from(Document* d, Node* root, const char* sel, const char* want, int line) {
    Selector* s = selector_parse(str_c(sel), false, false);
    Buf got     = {0};
    if (!s) {
        fprintf(stderr, "line %d: does not parse: %s\n", line, sel);
        CHECK(s);
        return;
    }
    selector_query_all(s, root, ids_cb, &got);
    bool ok = str_eq(buf_str(&got), str_c(want));
    if (!ok)
        fprintf(stderr, "line %d: %s -> \"" STR_FMT "\" want \"%s\"\n", line, sel,
                STR_ARG(buf_str(&got)), want);
    CHECK(ok);
    Element* first = selector_query(s, root);
    ptrdiff_t sp   = str_find_ch(str_c(want), ' ');
    CHECK_STR(first ? first->id ? atom_str(first->id) : S("?") : S(""),
              sp < 0 ? str_c(want) : str_sub(str_c(want), 0, (size_t)sp));
    for (Node* n = node_next(root, root); n; n = node_next(n, root)) {
        if (!is_el(n) || !((Element*)n)->id)
            continue;
        Str id = atom_str(((Element*)n)->id), w = str_c(want);
        bool in = false;
        for (size_t i = 0; i < w.n;) {
            size_t j = i;
            while (j < w.n && w.p[j] != ' ')
                j++;
            in |= str_eq(str_sub(w, i, j), id);
            i = j + 1;
        }
        if (selector_matches(s, (Element*)n, root) != in) {
            fprintf(stderr, "line %d: matches(%s) differs on " STR_FMT "\n", line, sel,
                    STR_ARG(id));
            CHECK(!"matches");
        }
    }
    buf_free(&got);
    selector_free(s);
    UNUSED(d);
}

#define Q(sel, want) q_from(d, &d->n, sel, want, __LINE__)
#define QE(root, sel, want) q_from(d, &by_id(&d->n, root)->n, sel, want, __LINE__)

/**
 * Check type, class, id and attribute selectors, combinators and :scope.
 * @param d (Document*) - document of basics()
 * @return (void)
 */
static void simple_selectors(Document* d) {
    Q("*", "h b d1 p1 p2 s1 p3 d2 u l1 l2 l3 l4 l5 svg lg sa");
    Q("p", "p1 p2 p3");
    Q("P", "p1 p2 p3");
    Q(".a", "d1 p1");
    Q(".A", "p2");
    Q("p.A", "p2");
    Q("p.a", "p1");
    Q("p.a:not(#p2)", "p1");
    Q("div > .A", "p2");
    Q("#d1 .a", "p1");
    Q("div > p", "p1 p2 p3");
    Q("p + p", "p2");
    Q("p ~ p", "p2 p3");
    Q("p ~ span + p", "p3");
    Q("body div p", "p1 p2 p3");
    Q("html > p", "");
    Q("linearGradient", "lg");
    Q("lineargradient", "");
    Q("DIV", "d1 d2");
    Q("svg *", "lg sa");
    Q("#p1, #l3, p", "p1 p2 p3 l3");
    Q("p#p1.a", "p1");
    Q("p#p1.b", "");
    Q("#nope", "");
    Q("[title]", "d1");
    Q("[TITLE]", "d1");
    Q("[title=\"hello world\"]", "d1");
    Q("[title~=world]", "d1");
    Q("[title~=\"hello world\"]", "");
    Q("[title^=hell]", "d1");
    Q("[title$=rld]", "d1");
    Q("[title*=\"o w\"]", "d1");
    Q("[title*=\"\"]", "");
    Q("[title^='']", "");
    Q("[lang|=de]", "d2");
    Q("[lang|=d]", "");
    Q("[data-x=foo-bar]", "");
    Q("[data-x=foo-BAR i]", "d2");
    Q("[type=text]", "d2");
    Q("[type=text s]", "");
    Q("[data-x|=foo i]", "d2");
    Q("[data-x*=O-B i]", "d2");
    Q(":root", "h");
    Q(":scope", "h");
    Q("&", "h");
    QE("d1", ":scope > p", "p1 p2 p3");
    QE("d1", "& > p", "p1 p2 p3");
    QE("d1", ":scope", "");
    QE("d1", "body p", "p1 p2 p3");
    QE("u", "#l1 ~ .c", "l2 l4");
}

/**
 * Check structural, logical and language pseudo-classes, and what never matches an element.
 * @param d (Document*) - document of basics()
 * @return (void)
 */
static void pseudo_classes(Document* d) {
    Q(":empty", "p2 s1 p3 l1 l2 l3 l4 l5 lg sa");
    Q("li:first-child", "l1");
    Q("li:last-child", "l5");
    Q("ul:only-child", "u");
    Q("p:first-of-type", "p1");
    Q("p:last-of-type", "p3");
    Q("span:only-of-type", "s1");
    Q("li:nth-child(2n+1)", "l1 l3 l5");
    Q("li:nth-child(even)", "l2 l4");
    Q("li:nth-child(-n+2)", "l1 l2");
    Q("li:nth-last-child(-n+2)", "l4 l5");
    Q("p:nth-of-type(2)", "p2");
    Q("p:nth-last-of-type(1)", "p3");
    Q("li:nth-child(3)", "l3");
    Q("li:nth-child(0)", "");
    Q("li:nth-child(2 of .c)", "l4");
    Q("li:nth-last-child(2 of .c)", "l2");
    Q(":nth-child(1 of li)", "l1");
    Q("li:nth-child(even of :not(.c))", "l3");
    Q("li:nth-child(n)", "l1 l2 l3 l4 l5");
    Q("li:nth-child(5n-2)", "l3");
    Q("li:nth-child(-2n+5)", "l1 l3 l5");
    Q(":is(ul, #d1) > .c", "l2 l4");
    Q(":where(.a):not(div)", "p1");
    Q(":not(*)", "");
    Q("li:not(.c, :first-child)", "l3 l5");
    Q("li:not(ul .c)", "l1 l3 l5");
    Q(":is(div p, li):is(.a, .c)", "p1 l2 l4");
    Q(":is(!, #u)", "u");
    Q(":is()", "");
    Q("div:has(> p)", "d1");
    Q("div:has(li)", "d2");
    Q("li:has(+ .c)", "l1 l3");
    Q("li:has(~ .c)", "l1 l2 l3");
    Q(":has(#l3)", "h b d2 u");
    Q("p:has(+ span ~ p)", "p2");
    Q("body:has(div .c + li) > div", "d1 d2");
    Q("div:not(:has(p))", "d2");
    Q("div:has(p, li)", "d1 d2");
    Q("div:has(> ul > .c)", "d2");
    Q(":has(:scope)", "");
    QE("d2", ":is(:scope li)", "l1 l2 l3 l4 l5");
    Q("li:has(~ li:last-child)", "l1 l2 l3 l4");
    Q(":lang(en)", "d1 p1 p2 s1 p3");
    Q("div:lang(de)", "d2");
    Q("div:lang(de-DE)", "d2");
    Q("div:lang(\"*-1996\")", "d2");
    Q("div:lang(de-AT)", "");
    Q("div:lang(fr, EN)", "d1");
    Q("html:lang(\"\")", "h");
    Q("html:lang(\"*\")", "");
    Q(":link", "sa");
    Q(":visited", "");
    Q(":hover", "");
    Q("::before", "");
    Q("p::before", "");
    Q(":host", "");
    Q("::part(x)", "");
    Q("::slotted(p)", "");
    Q("::-webkit-foo", "");
    Q("::-webkit-foo, #p1", "p1");
}

/**
 * Check link and hover states, and class and id case in quirks mode, which it leaves set.
 * @param d (Document*) - document of basics()
 * @return (void)
 */
static void states_and_quirks(Document* d) {
    el_set_state(by_id(&d->n, "l2"), EL_HOVER, true);
    el_set_state(by_id(&d->n, "sa"), EL_VISITED, true);
    Q("li:hover", "l2");
    Q(":visited", "");
    Q(":link", "sa");
    Q("li:hover + li", "l3");
    SelCtx x    = {.visited = SEL_VISITED_STATE};
    Selector *v = selector_parse(S(":visited"), false, false),
             *l = selector_parse(S(":link"), false, false);
    CHECK(sel_match_list(v, by_id(&d->n, "sa"), &x, NULL));
    CHECK(!sel_match_list(l, by_id(&d->n, "sa"), &x, NULL));
    selector_free(v);
    selector_free(l);
    d->quirks = QUIRKS_YES;
    Q(".a", "d1 p1 p2");
    Q(".X", "d1");
    Q("#P1", "p1");
    Q("#D1 > .B", "p2");
    Q(":hover", "");
    Q("li:hover", "l2");
    Q("*:hover", "");
    Q("#u > *", "l1 l2 l3 l4 l5");
    Q("*", "h b d1 p1 p2 s1 p3 d2 u l1 l2 l3 l4 l5 svg lg sa");
    Q("#D1 .A", "p1 p2");
}

/**
 * Check simple selectors, combinators and pseudo-classes in a small document.
 * @return (void)
 */
static void basics(void) {
    Document* d = build("<html id=h><body id=b><div id=d1 class='A' class=\"a x\" title=\"hello "
                        "world\" lang=en><p id=p1 class=\"a\">t</p><p id=p2 class=\"b "
                        "A\"></p><span id=s1></span><p id=p3><!-- --></p></div>"
                        "<div id=d2 lang=\"de-Latn-DE-1996\" data-x=\"Foo-bar\" type=TEXT><ul "
                        "id=u><li id=l1></li><li id=l2 class=c></li><li id=l3></li><li id=l4 "
                        "class=c></li><li id=l5></li></ul></div>"
                        "<svg:svg id=svg><svg:linearGradient id=lg></svg:linearGradient><svg:a "
                        "id=sa href=x></svg:a></svg:svg></body></html>");
    simple_selectors(d);
    pseudo_classes(d);
    states_and_quirks(d);
    doc_free(d);
    d       = build("<html id=h></html>");
    Node* f = fragment_new(d);
    build_into(d, f, "<div id=a><i id=i></i></div><div id=b></div>");
    q_from(d, f, "div", "a b", __LINE__);
    q_from(d, f, ":scope > div", "", __LINE__);
    q_from(d, f, "div:first-child", "a", __LINE__);
    q_from(d, f, ":root", "", __LINE__);
    q_from(d, f, "#b", "b", __LINE__);
    q_from(d, f, "div:has(~ #b)", "a", __LINE__);
    doc_free(d);
}

/**
 * Check combinators where the nearest candidate is the wrong one.
 * @return (void)
 */
static void backtracking(void) {
    Document* d = build("<div id=a class=x><div id=b class=y><div id=c class=x><div id=e><div id=f "
                        "class=y><p id=p></p></div></div></div></div></div>");
    Q(".x > .y p", "p");
    Q(".x > .y > p", "");
    Q(".x > .y .x p", "p");
    Q(".y > .x .y > p", "p");
    Q(".x .x .x p", "");
    Q("#a > #b > #c > #e > #f > #p", "p");
    doc_free(d);
    d = build("<ul id=u><li id=a class=r></li><li id=b class=g></li><li id=c class=r></li><li "
              "id=e></li><li id=f class=g></li><li id=g></li></ul>");
    Q(".r + .g ~ .g + li", "g");
    Q(".r + li ~ li + .g", "f");
    Q(".r ~ .g + .r ~ .g", "f");
    Q(".g ~ .r ~ .g ~ .r", "");
    doc_free(d);
}

/**
 * Check the pseudo-classes of form controls, links and details.
 * @return (void)
 */
static void forms(void) {
    Document* d = build(
        "<form id=f><fieldset id=fs disabled><legend id=lg><input id=i1/></legend><input "
        "id=i2/><legend id=lg2><input id=i3/></legend></fieldset><input id=t1 required/><input "
        "id=t2 required value=x placeholder=p/><input id=t3 placeholder=p readonly/>"
        "<input id=c1 type=checkbox checked/><input id=r1 type=radio name=g/><input id=r2 "
        "type=radio name=g/><input id=r3 type=radio name=k checked/><select id=se><optgroup id=og "
        "disabled><option id=o1 selected></option></optgroup><option id=o2></option></select>"
        "<input id=n1 type=number min=1 max=5 value=3/><input id=n2 type=number min=1 max=5 "
        "value=9/><button id=b1></button><input id=b2 type=submit/><textarea id=ta "
        "required></textarea><progress id=pr></progress></form><details id=de "
        "open></details><details id=dc></details>"
        "<a id=a1></a><a id=a2 href=x></a><x-foo id=xf></x-foo><h2 id=h2></h2><div id=ce "
        "contenteditable><b id=ceb></b><b id=cef contenteditable=false></b></div>");
    Q(":disabled", "fs i2 i3 og o1");
    Q("option:enabled", "o2");
    Q("#fs :enabled", "i1");
    Q(":required", "t1 t2 ta");
    Q("form > input:optional", "t3 c1 r1 r2 r3 n1 n2 b2");
    Q(":checked", "c1 r3 o1");
    Q(":indeterminate", "r1 r2 pr");
    Q(":default", "c1 r3 o1 b1");
    Q("form > :invalid", "t1 n2 ta");
    Q("form:invalid", "f");
    Q("fieldset:valid", "fs");
    Q(":in-range", "n1");
    Q(":out-of-range", "n2");
    Q(":placeholder-shown", "t3");
    Q("form > :read-write", "t1 t2 n1 n2 ta");
    Q("div:read-write, b:read-write", "ce ceb");
    Q("a:read-only", "a1 a2");
    Q("#t2:valid", "t2");
    Q(":open", "de");
    Q(":any-link", "a2");
    Q(":not(:defined)", "xf");
    Q(":heading", "h2");
    Q(":heading(1, 2)", "h2");
    Q(":heading(3)", "");
    Q(":modal, :fullscreen, :popover-open, :target, :playing, :state(x)", "");
    doc_free(d);
}

/**
 * Check :dir() with explicit, automatic and inherited directions.
 * @return (void)
 */
static void directions(void) {
    Document* d = build("<div id=a dir=rtl><p id=p></p><p id=q dir=ltr></p><bdi "
                        "id=bd>abc</bdi><input id=tel type=tel/></div><div id=c dir=auto><i id=ci "
                        "dir=rtl>x</i> 12 \xD7\x90 b</div><div id=e dir=auto>1</div><div id=f "
                        "dir=auto>\xD8\xA7</div><input id=v dir=auto value=\"\xD7\x90\"/>");
    Q(":dir(rtl)", "a p c ci f v");
    Q("#a :dir(ltr)", "q bd tel");
    Q("#e:dir(ltr)", "e");
    Q(":dir(foo)", "");
    doc_free(d);
}

/**
 * Check namespace prefixes and the default namespace on elements and attributes.
 * @return (void)
 */
static void namespaces(void) {
    Document* d   = build("<div id=a><svg:g id=g class=k></svg:g><x:m id=m class=k></x:m></div>");
    Atom prefix[] = {ATOM("svg"), ATOM("html")},
         uri[]    = {atom(ns_uri(NS_SVG)), atom(ns_uri(NS_HTML))};
    SelNamespaces ns = {
        .has_default = true, .default_uri = uri[0], .n = 2, .prefix = prefix, .uri = uri};

    static const struct {
        const char *sel, *want;
    } t[] = {{"*", "g"},
             {"*|*", "a g m"},
             {".k", "g"},
             {"*|*.k", "g m"},
             {"html|*", "a"},
             {"|*", ""},
             {"html|div svg|g", "g"},
             {"div .k", ""},
             {"html|div .k", "g"},
             {"*|*:not(.k)", "a"},
             {"*|*:is(div)", ""},
             {"*|*:is(html|div)", "a"},
             {"*|*:not(*)", "a m"}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Selector* s = sel_parse(str_c(t[i].sel), &(SelParseOpts){.ns = &ns});
        Buf b       = {0};
        CHECK(s);
        if (s)
            selector_query_all(s, &d->n, ids_cb, &b);
        if (!str_eq(buf_str(&b), str_c(t[i].want)))
            fprintf(stderr, "  ns %s\n", t[i].sel);
        CHECK_STR(buf_str(&b), str_c(t[i].want));
        buf_free(&b);
        selector_free(s);
    }
    el_set_ns(by_id(&d->n, "a"), ATOM("urn:x"), ATOM("p:foo"), S("1"));
    Q("[foo]", "");
    Q("[*|foo]", "a");
    doc_free(d);
}

/**
 * A rule from the shadow sheet of `host` (or the document for NULL) against one element.
 * @param d (Document*)
 * @param host (const char*)
 * @param sel (const char*)
 * @param el (const char*)
 * @param pseudo (u8)
 * @param want (bool)
 * @param line (int)
 * @return (void)
 */
static void sm(Document* d, const char* host, const char* sel, const char* el, u8 pseudo, bool want,
               int line) {
    Selector* s = sel_parse(str_c(sel), NULL);
    SelCtx x    = {.host = host ? by_id(&d->n, host) : NULL, .pseudo = pseudo};
    bool got    = s && sel_match_list(s, by_id(&d->n, el), &x, NULL);
    if (got != want)
        fprintf(stderr, "line %d: [%s] %s on %s: %d\n", line, host ? host : "document", sel, el,
                got);
    CHECK(got == want);
    selector_free(s);
}

#define SM(host, sel, el, want) sm(d, host, sel, el, SPE_NONE, want, __LINE__)
#define SMP(host, sel, el, pe, want) sm(d, host, sel, el, pe, want, __LINE__)

/**
 * Check which selectors match a shadow host, which is featureless inside its tree.
 * @param d (Document*) - document of shadow()
 * @return (void)
 */
static void featureless_host(Document* d) {
    static const struct {
        const char* sel;
        bool want;
    } fl[] = {{"*", 0},
              {"div", 0},
              {".host", 0},
              {":nth-of-type(1)", 0},
              {":host", 1},
              {":host(.host)", 1},
              {":host(.nope)", 0},
              {":not(:host)", 0},
              {":not(:not(:host))", 1},
              {":not(:not(:not(:host)))", 0},
              {":not(:is(:host, div))", 0},
              {":is(:not(:not(:host)))", 1},
              {":where(:host)", 1},
              {":not(div)", 0},
              {":not(span)", 0},
              {":not(.foo)", 0},
              {":not(:nth-of-type(99))", 0},
              {":not(:hover)", 0},
              {":not(:host.host)", 0},
              {":not(.foo:host)", 0},
              {":not(:host > .foo)", 0},
              {":not(:host(.nope))", 1},
              {":not(:host(.host))", 0},
              {":is(:not(:host(.nope)))", 1},
              {":has(.inner)", 0},
              {":host:has(.inner)", 1},
              {":not(:has(.inner))", 0},
              {":not(:host:has(.inner))", 0},
              {":not(:host:has(.nope))", 1},
              {":not(:has(.inner):host)", 0},
              {":not(:has(.nope):host)", 1},
              {"[a]:host", 0},
              {":nth-child(1):host", 0},
              {":host:nth-child(1 of :host)", 0},
              {":host:host", 1},
              {":not(div, :not(:host))", 1},
              {":is(div, :host)", 1},
              {":host(:host)", 0},
              {":host-context(:host)", 0},
              {":host-context(.dark)", 1},
              {":host-context(.host)", 1},
              {":host-context(.l)", 0},
              {":host(:has(p span))", 1},
              {":host(:has(section))", 0},
              {":host:has(p)", 0},
              {":host:has(> section > b)", 1},
              {":host:not(:hover)", 0},
              {"&", 0},
              {":scope", 0},
              {":root", 0}};

    for (size_t i = 0; i < ARRAY_LEN(fl); i++)
        sm(d, "host", fl[i].sel, "host", SPE_NONE, fl[i].want, (int)i);
    SMP("host", "::before", "host", SPE_BEFORE, 0);
    SMP("host", ":host::before", "host", SPE_BEFORE, 1);
    SMP("host", ":not(:not(:host))::before", "host", SPE_BEFORE, 1);
    SMP("host", ":host::before", "host", SPE_AFTER, 0);
}

/**
 * Check :host, ::slotted() and :has-slotted.
 * @param d (Document*) - document of shadow()
 * @return (void)
 */
static void hosts_and_slots(Document* d) {
    SM("host", ":host .k", "deep", 1);
    SM("host", ":host > .k", "deep", 0);
    SM("host", ":host > section > .k", "deep", 1);
    SM("host", ".host .k", "deep", 0);
    SM("host", "div .k", "deep", 0);
    SM("host", ":is(:host) .k", "deep", 1);
    SM("host", ":host(.host) .k", "deep", 1);
    SM("host", ":not(aside) .inner", "sec", 0);
    SM("host", "body :host .k", "deep", 0);
    SM("host", ":root .k", "deep", 0);
    SM("host", ":host-context(html.dark) .k", "deep", 1);
    SM("host", ":scope .k", "deep", 0);
    SM(NULL, ":host .k", "deep", 0);
    SM(NULL, ":host", "host", 0);
    SM(NULL, ".host", "host", 1);
    SM("host", "::slotted(p)", "light", 1);
    SM("host", "::slotted(.l)", "light", 1);
    SM("host", "::slotted(b)", "light", 0);
    SM("host", "slot::slotted(*)", "light", 1);
    SM("host", "section > slot::slotted(p)", "light", 1);
    SM("host", ".x::slotted(p)", "light", 0);
    SM("host", "::slotted(span)", "sp", 0);
    SM(NULL, "::slotted(p)", "light", 0);
    SM("host", "::slotted(:has(span))", "light", 1);
    SMP("host", "::slotted(p)::before", "light", SPE_BEFORE, 1);
    SM("host", ":host(.host) ::slotted(p)", "light", 1);
    SM("nh", "::slotted(p)", "light", 0);
    SM("host", ":has-slotted", "slot", 1);
    SM("host", ":has-slotted", "unused", 0);
    SM("nh", ":has-slotted", "ns", 0);
    SM("host", ":has-slotted(p)", "slot", 1);
    SM("host", ":has-slotted(b)", "slot", 0);
}

/**
 * Check ::part() from outside, through exportparts, and with :hover.
 * @param d (Document*) - document of shadow()
 * @return (void)
 */
static void parts(Document* d) {
    SM("host", "div::part(p1)", "part1", 1);
    SM("host", "::part(p1 x)", "part1", 1);
    SM("host", "::part(p1 p2)", "part1", 0);
    SM("host", "#nh::part(p2)", "part2", 1);
    SM("host", "section::part(p1)", "part1", 0);
    SM("host", "::part(out)", "part1", 0);
    SM(NULL, "div::part(out)", "part1", 1);
    SM(NULL, "div::part(p1)", "part1", 0);
    SM(NULL, ".host::part(p2)", "part2", 1);
    SM(NULL, "::part(x)", "part1", 0);
    SM("nh", ":host::part(p1)", "part1", 1);
    SM("nh", "::part(p1)", "part1", 0);
    SM("host", "::part(p2):hover", "part2", 0);
    SM("host", ":host div::part(p2)", "part2", 1);
    el_set_state(by_id(&d->n, "part2"), EL_HOVER, true);
    SM("host", "::part(p2):hover", "part2", 1);
    SM("host", "::part(p2):not(:hover)", "part2", 0);
    SM("host", "::part(p2):is(:hover)", "part2", 1);
}

/**
 * Check states and arguments of pseudo-elements.
 * @param d (Document*) - document of shadow()
 * @return (void)
 */
static void pseudo_states(Document* d) {
    Selector* s =
        sel_parse(S("p::before:hover, p::highlight(a), p::highlight(*), p::before::marker"), NULL);
    Element* p = by_id(&d->n, "light");
    SelCtx x   = {.pseudo = SPE_BEFORE};
    CHECK(!sel_match(&s->l.v[0], p, &x));
    x.pseudo_state = EL_HOVER;
    CHECK(sel_match(&s->l.v[0], p, &x));
    x = (SelCtx){.pseudo = SPE_HIGHLIGHT, .pseudo_arg = ATOM("b")};
    CHECK(!sel_match(&s->l.v[1], p, &x));
    CHECK(sel_match(&s->l.v[2], p, &x));
    x.pseudo_arg = ATOM("a");
    CHECK(sel_match(&s->l.v[1], p, &x));
    x = (SelCtx){.pseudo = SPE_MARKER};
    CHECK(!sel_match(&s->l.v[3], p, &x));
    x.pseudo_of = SPE_BEFORE;
    CHECK(sel_match(&s->l.v[3], p, &x));
    selector_free(s);
}

/**
 * Check selectors inside and around shadow trees, and pseudo-elements.
 * @return (void)
 */
static void shadow(void) {
    Document* d =
        build("<html id=h class=dark><body id=b><div id=host class=\"host k\"><shadow><section "
              "id=sec class=inner><b id=deep class=k></b><slot id=slot></slot></section><div id=nh "
              "exportparts=\"p1: out, p2\"><shadow><i id=part1 part=\"p1 x\"></i><i id=part2 "
              "part=p2><u id=u></u></i><slot id=ns><em id=fb></em></slot></shadow></div>"
              "<slot id=unused name=zz></slot></shadow><p id=light class=l><span "
              "id=sp></span></p></div></body></html>");
    featureless_host(d);
    hosts_and_slots(d);
    parts(d);
    pseudo_states(d);
    Node* sr = by_id(&d->n, "host")->shadow;
    q_from(d, sr, ":host > section", "sec", __LINE__);
    q_from(d, sr, ":scope > div", "", __LINE__);
    q_from(d, sr, ".k", "deep", __LINE__);
    q_from(d, sr, "::part(p1), ::slotted(p)", "", __LINE__);
    q_from(d, sr, "#deep", "deep", __LINE__);
    QE("light", "body .host span", "sp");
    Q("section", "");
    doc_free(d);
}

/**
 * Check & against its parent list, its cost at depth, and the cap on nesting.
 * @return (void)
 */
static void nesting(void) {
    Document* d = build("<div id=a class=x><div id=b class=x><p id=p></p></div></div><p id=q></p>");
    Selector *up = sel_parse(S("#nope, div.x"), NULL),
             *s  = sel_parse(S("> p, p:not(& p), &::before"),
                             &(SelParseOpts){.ctx = SEL_CTX_NESTED, .parent = up});
    SelCtx x     = {0};
    u32 spec;
    CHECK(sel_match_list(s, by_id(&d->n, "p"), &x, &spec) && spec == SEL_SPEC(1, 0, 1));
    CHECK(sel_match_list(s, by_id(&d->n, "q"), &x, NULL));
    CHECK(!sel_match_list(s, by_id(&d->n, "a"), &x, NULL));
    selector_free(up);
    selector_free(s);
    Selector* cur = sel_parse(S("div, :is(:host, div)"), NULL);
    f64 t         = cpu_ms();
    for (int i = 0; i < 200; i++) {
        Selector* n = sel_parse(S("&:is(&, #zz):not(:not(&))"),
                                &(SelParseOpts){.ctx = SEL_CTX_NESTED, .parent = cur});
        selector_free(cur);
        cur = n;
    }
    CHECK(cur);
    CHECK(sel_match_list(cur, by_id(&d->n, "a"), &x, NULL));
    CHECK(!sel_match_list(cur, by_id(&d->n, "p"), &x, NULL));
    SelFeatures* f = sel_features_new();
    sel_features_add(f, cur);
    sel_features_free(f);
    CHECK(cpu_ms() - t < 3000);
    for (int i = 0; i < 1500 && cur; i++) {
        Selector* n = sel_parse(S("& &"), &(SelParseOpts){.ctx = SEL_CTX_NESTED, .parent = cur});
        selector_free(cur);
        cur = n;
    }
    CHECK(!cur);
    doc_free(d);
}

static u32 rng_state = 99;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 16) % n;
}

/**
 * Build a random tree of n elements; deep prefers the latest elements as parents.
 * @param n (int)
 * @param deep (bool)
 * @return (Document*)
 */
static Document* random_tree(int n, bool deep) {
    Document* d                     = build("<html id=n0></html>");
    VEC(Element*) all               = {0};
    static const char *const tags[] = {"div", "p", "b"}, *const cls[] = {"a",   "b",   "c",
                                                                         "a b", "b c", ""};
    vec_push(&all, doc_element(d));
    for (int i = 1; i < n; i++) {
        Element* e = el_new(d, NS_HTML, atom(str_c(tags[rnd(3)])));
        char id[16];
        snprintf(id, sizeof id, "n%d", i);
        el_set(e, A_id, str_c(id));
        el_set(e, A_class, str_c(cls[rnd(6)]));
        node_append(&all.p[deep ? all.n - 1 - rnd((u32)MIN(all.n, 3)) : rnd((u32)all.n)]->n, &e->n);
        vec_push(&all, e);
    }
    vec_free(&all);
    return d;
}

/**
 * Match with an empty memo, as the oracle for shared caches.
 * @param s (const Selector*)
 * @param e (Element*)
 * @return (bool)
 */
static bool brute(const Selector* s, Element* e) {
    SelCtx x = {0};
    return sel_match_list(s, e, &x, NULL);
}

/**
 * Compare matching with shared memo and ancestor filter to matching without them.
 * @return (void)
 */
static void against_brute(void) {
    static const char* const sels[] = {".a:has(.b)",           ".a:has(> .b)",
                                       ".a:has(+ .b)",         ".a:has(~ .b)",
                                       ":has(.a .b)",          ":has(.a > .b + .c)",
                                       ":has(~ .a .b)",        ":has(+ .a > .b)",
                                       ":has(> .a ~ .b)",      ":has(:is(.a .b))",
                                       ".b:has(> div > p .a)", ":not(:has(b)) > .a",
                                       ":nth-child(3n+1)",     ":nth-last-child(2n)",
                                       "p:nth-of-type(2n+1)",  "b:nth-last-of-type(3n)",
                                       ":nth-child(2n of .a)", ":nth-last-child(2n+1 of .b:has(*))",
                                       ":only-of-type",        ":has(:nth-child(2 of .a))",
                                       ".a :has(.c) ~ .b"};
    for (int round = 0; round < 12; round++) {
        Document* d = random_tree(round < 6 ? 150 : 1200, round & 1);
        for (size_t i = 0; i < ARRAY_LEN(sels); i++) {
            Selector* s     = selector_parse(str_c(sels[i]), false, false);
            SelCache shared = {0};
            SelCtx x        = {.cache = &shared};
            int bad         = 0;
            SelBloom bloom  = {0};
            SelCtx y        = {.cache = &shared, .bloom = &bloom};
            for (Node* n = d->n.first; n; n = node_next(n, &d->n))
                bad += sel_match_list(s, (Element*)n, &x, NULL) != brute(s, (Element*)n);

            VEC(Node*) st = {0};
            vec_push(&st, d->n.first);
            while (st.n) {
                Node* n = vec_last(&st);
                if (n)
                    bad += sel_match_list(s, (Element*)n, &y, NULL) !=
                           sel_match_list(s, (Element*)n, &x, NULL);
                if (n && n->first) {
                    sel_bloom_push(&bloom, (Element*)n);
                    vec_push(&st, n->first);
                    continue;
                }
                while (st.n && !(vec_last(&st)->next)) {
                    vec_pop(&st);
                    if (st.n)
                        sel_bloom_pop(&bloom);
                }
                if (st.n)
                    vec_last(&st) = vec_last(&st)->next;
            }
            for (size_t k = 0; k < 4096; k++)
                if (bloom.slot[k] && bloom.slot[k] != 255) {
                    bad++;
                    break;
                }
            if (bad)
                fprintf(stderr, "  round %d %s: %d wrong\n", round, sels[i], bad);
            CHECK(!bad);
            vec_free(&st);
            sel_bloom_free(&bloom);
            sel_cache_clear(&shared);
            free(shared.ents);
            selector_free(s);
        }
        doc_free(d);
    }
}

/**
 * Count a match in the int at ud.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void count_cb(void* ud, Element* e) {
    ++*(int*)ud;
    UNUSED(e);
}

/**
 * Check that queries on deep and wide trees stay far from quadratic time.
 * @return (void)
 */
static void hostile(void) {
    Document* d = build("<html id=h></html>");
    Node* at    = &doc_element(d)->n;
    for (int i = 0; i < 4000; i++) {
        Element* e = el_new(d, NS_HTML, T_div);
        node_append(at, &e->n);
        at = &e->n;
    }
    for (int i = 0; i < 30000; i++) {
        Element* e = el_new(d, NS_HTML, atom(str_c(i % 7 ? "li" : "dd")));
        el_set(e, A_class, S("k"));
        node_append(&doc_element(d)->n, &e->n);
    }
    static const char* const sels[] = {"div:has(.nope)",
                                       "div:has(div .nope)",
                                       "li:has(~ .nope)",
                                       "li:nth-child(2n+1)",
                                       "li:nth-last-child(2n+1)",
                                       "li:nth-of-type(odd)",
                                       "li:nth-child(2n of .k)",
                                       "li:last-of-type",
                                       "div:not(:has(~ p))",
                                       "div div div div div div div div p",
                                       "div > div div > div div > div div > .zz",
                                       ":has(+ .k + .k + .nope)"};
    for (size_t i = 0; i < ARRAY_LEN(sels); i++) {
        Selector* s = selector_parse(str_c(sels[i]), false, false);
        int n       = 0;
        f64 t       = cpu_ms();
        selector_query_all(s, &d->n, count_cb, &n);
        t = cpu_ms() - t;
        if (t > 400)
            fprintf(stderr, "  slow: %s %.0f ms\n", sels[i], t);
        CHECK(t < 2000);
        selector_free(s);
    }
    doc_free(d);
}

/**
 * Print the time per element of querySelectorAll for typical selectors.
 * @return (void)
 */
static void bench(void) {
    Document* d                     = random_tree(20000, false);
    static const char* const sels[] = {".a",
                                       "#n19999",
                                       "div",
                                       "[class]",
                                       ".a .b",
                                       "div > .a.b",
                                       ".a:not(.b)",
                                       "p:nth-child(2n+1)",
                                       ".a:has(> .b)",
                                       ".a:has(.c .b)",
                                       ":is(.a, #n5) > .c",
                                       "*"};
    for (size_t i = 0; i < ARRAY_LEN(sels); i++) {
        Selector* s = selector_parse(str_c(sels[i]), false, false);
        int n       = 0;
        f64 t       = cpu_ms();
        int reps    = 0;
        do {
            selector_query_all(s, &d->n, count_cb, &n);
            reps++;
        } while (cpu_ms() - t < 40);
        t = cpu_ms() - t;
        printf("  querySelectorAll(%-18s) %6.1f ns/element, %d matches\n", sels[i],
               t * 1e6 / reps / 20000, n / reps);
        selector_free(s);
    }
    doc_free(d);
}

/**
 * Test selector matching; any argument also runs the benchmark.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    basics();
    backtracking();
    forms();
    directions();
    namespaces();
    shadow();
    nesting();
    against_brute();
    hostile();
    if (argc > 1)
        bench();
    TEST_DONE();
}
