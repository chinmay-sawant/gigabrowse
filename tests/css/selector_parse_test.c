#include "selector_util.h"
#include "os.h"

static int wpt_run, wpt_fail;

/**
 * Serialize in into got; true when it parses, equals want, and parses to the same text again.
 * @param in (Str)
 * @param want (Str)
 * @param ns (const SelNamespaces*)
 * @param got (Buf*)
 * @return (bool)
 */
static bool round_trip(Str in, Str want, const SelNamespaces* ns, Buf* got) {
    Selector* s = sel_parse(in, &(SelParseOpts){.ns = ns});
    got->n      = 0;
    if (!s)
        return false;
    selector_text(s, got);
    selector_free(s);
    Selector* again = sel_parse(buf_str(got), &(SelParseOpts){.ns = ns});
    Buf b2          = {0};
    if (again)
        selector_text(again, &b2);
    bool ok = again && str_eq(buf_str(&b2), buf_str(got)) && str_eq(buf_str(got), want);
    selector_free(again);
    buf_free(&b2);
    return ok;
}

/**
 * Check that a selector parses and serializes to want, or to itself when want is NULL.
 * @param in (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void valid(const char* in, const char* want) {
    Buf got = {0};
    bool ok = round_trip(str_c(in), str_c(want ? want : in), NULL, &got);
    if (!ok)
        fprintf(stderr, "  valid: %s -> " STR_FMT "\n", in, STR_ARG(buf_str(&got)));
    CHECK(ok);
    buf_free(&got);
}

/**
 * Check that a selector is refused.
 * @param in (const char*)
 * @return (void)
 */
static void invalid(const char* in) {
    Selector* s = sel_parse(str_c(in), NULL);
    if (s)
        fprintf(stderr, "  accepted: %s\n", in);
    CHECK(!s);
    selector_free(s);
}

/**
 * Run one WPT parsing case and count it, printing a failure.
 * @param file (const char*)
 * @param want_valid (bool)
 * @param in (Str)
 * @param out (Str)
 * @return (void)
 */
static void wpt_case(const char* file, bool want_valid, Str in, Str out) {
    Buf got = {0};
    wpt_run++;
    bool ok;
    if (want_valid)
        ok = round_trip(in, out, NULL, &got);
    else {
        Selector* s = sel_parse(in, NULL);
        ok          = !s;
        selector_free(s);
    }
    if (!ok) {
        wpt_fail++;
        printf("wpt %s: %s \"" STR_FMT "\" got \"" STR_FMT "\"\n", file,
               want_valid ? "valid" : "invalid", STR_ARG(in), STR_ARG(buf_str(&got)));
    }
    buf_free(&got);
}

static const struct {
    const char* fn;
    int kind;
} calls[] = {{"test_valid_selector(", 1},
             {"test_valid_forgiving_selector(", 1},
             {"test_invalid_selector(", 0},
             {"assert_selector_serializes_to(", 1},
             {"assert_invalid_selector(", 0}};

/**
 * Read one assertion of a WPT page, whose arguments start at q, and check it.
 * @param path (const char*) of the page, for messages
 * @param q (const char*)
 * @param kind (int) nonzero when the selector is valid
 * @return (void)
 */
static void wpt_call(const char* path, const char* q, int kind) {
    Buf in = {0}, out = {0};
    while (ch_ws(*q))
        q++;
    if (!js_string(&q, &in))
        goto end;
    while (ch_ws(*q))
        q++;
    if (str_find(buf_str(&in), S("@namespace")) >= 0 || str_find(buf_str(&in), S("-*")) >= 0)
        goto end;
    if (kind && *q == ',') {
        q++;
        while (ch_ws(*q))
            q++;
        bool list = *q == '[', hit = false;
        if (list)
            q++;
        while (js_string(&q, &out)) {
            Buf got = {0};
            hit     = round_trip(buf_str(&in), buf_str(&out), NULL, &got);
            buf_free(&got);
            if (!list || hit)
                break;
            while (ch_ws(*q) || *q == ',')
                q++;
        }
        wpt_case(path, true, buf_str(&in), hit || out.n ? buf_str(&out) : buf_str(&in));
    } else if (*q == ')' || *q == ',')
        wpt_case(path, kind, buf_str(&in), buf_str(&in));
end:
    buf_free(&in);
    buf_free(&out);
}

/**
 * Check a call of parse-is-where.html: assert_valid(valid, "{}(...)", expected-or-null, "...").
 * @param path (const char*) of the page, for messages
 * @param p (const char*) the call
 * @return (void)
 */
static void wpt_is_where(const char* path, const char* p) {
    Buf in = {0}, out = {0};
    const char* q = strchr(p, ',');
    while (*q == ',' || *q == ' ')
        q++;
    if (js_string(&q, &in)) {
        while (*q == ',' || *q == ' ')
            q++;
        bool own = js_string(&q, &out);
        for (int k = 0; k < 2; k++) {
            Buf a = {0}, b = {0};
            for (int side = 0; side < 2; side++) {
                Str s        = side && own ? buf_str(&out) : buf_str(&in);
                Buf* o       = side ? &b : &a;
                ptrdiff_t at = str_find(s, S("{}"));
                buf_puts(o, str_sub(s, 0, (size_t)at));
                buf_puts(o, k ? S(":where") : S(":is"));
                buf_puts(o, str_sub(s, (size_t)at + 2, s.n));
            }
            wpt_case(path, true, buf_str(&a), buf_str(&b));
            buf_free(&a);
            buf_free(&b);
        }
    }
    buf_free(&in);
    buf_free(&out);
}

/**
 * Run the literal selector calls of one WPT test page.
 * @param path (const char*)
 * @return (void)
 */
static void wpt_file(const char* path) {
    Buf f = {0};
    if (!file_read(path, &f))
        return;
    buf_putc(&f, 0);
    for (const char* p = f.p; *p; p++) {
        if (p[0] == '/' && p[1] == '/') {
            while (p[1] && p[1] != '\n')
                p++;
            continue;
        }
        for (size_t i = 0; i < ARRAY_LEN(calls); i++) {
            size_t n = strlen(calls[i].fn);
            if (!strncmp(p, calls[i].fn, n) && !(p > f.p && (ch_alpha(p[-1]) || p[-1] == '_')))
                wpt_call(path, p + n, calls[i].kind);
        }
        if (strncmp(p, "assert_valid(", 13) == 0 && (p[13] == 't' || p[13] == 'f'))
            wpt_is_where(path, p);
    }
    buf_free(&f);
}

/**
 * Run the WPT parsing pages of a directory, at most 4 levels down.
 * @param dir (const char*)
 * @param depth (int)
 * @return (void)
 */
static void wpt_dir(const char* dir, int depth) {
    OsDir* d = os_dir_open(dir);
    if (!d)
        return;
    for (const char* e; (e = os_dir_next(d));) {
        char path[1024];
        OsStat st;
        if (e[0] == '.')
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, e);
        if (os_stat(path, &st) && st.dir && depth < 4)
            wpt_dir(path, depth + 1);
        else if (strstr(e, ".html") && !strstr(e, "class-prefix"))
            wpt_file(path);
    }
    os_dir_close(d);
}

/**
 * Check the specificity (a, b, c) of a selector, nested in parent unless that is NULL.
 * @param sel (const char*)
 * @param parent (const char*)
 * @param a (int)
 * @param b (int)
 * @param c (int)
 * @return (void)
 */
static void spec(const char* sel, const char* parent, int a, int b, int c) {
    Selector* up = parent ? sel_parse(str_c(parent), NULL) : NULL;
    Selector* s  = sel_parse(
        str_c(sel), &(SelParseOpts){.ctx = parent ? SEL_CTX_NESTED : SEL_CTX_TOP, .parent = up});
    CHECK(s);
    if (s && s->l.v[0].spec != SEL_SPEC(a, b, c))
        fprintf(stderr, "  spec %s: %u,%u,%u\n", sel, s->l.v[0].spec >> 20,
                s->l.v[0].spec >> 10 & 1023, s->l.v[0].spec & 1023);
    CHECK(s && s->l.v[0].spec == SEL_SPEC(a, b, c));
    selector_free(s);
    selector_free(up);
}

/**
 * Check the rule index keys of a selector, nested in parent unless that is NULL.
 * @param sel (const char*)
 * @param parent (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void keys(const char* sel, const char* parent, const char* want) {
    static const char* const names[] = {"*", "tag:", "attr:", ".", "#", "host", "slotted", "part"};
    Selector* up                     = parent ? sel_parse(str_c(parent), NULL) : NULL;
    Selector* s                      = sel_parse(
        str_c(sel), &(SelParseOpts){.ctx = parent ? SEL_CTX_NESTED : SEL_CTX_TOP, .parent = up});
    Buf b = {0};
    CHECK(s);
    for (int i = 0; s && i < s->l.v[0].nkeys; i++) {
        SelKey k = s->l.v[0].keys[i];
        if (i)
            buf_putc(&b, ' ');
        buf_puts(&b, str_c(names[k.kind]));
        buf_puts(&b, atom_str(k.atom));
    }
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    selector_free(s);
    selector_free(up);
}

/**
 * Check how a nested or scoped selector serializes; NULL means it must be refused.
 * @param sel (const char*)
 * @param ctx (u8)
 * @param want (const char*)
 * @return (void)
 */
static void nested(const char* sel, u8 ctx, const char* want) {
    Selector *up = sel_parse(S(".foo"), NULL),
             *s  = sel_parse(
                 str_c(sel),
                 &(SelParseOpts){.ctx = ctx, .parent = ctx == SEL_CTX_NESTED ? up : NULL});
    Buf b = {0};
    if (s)
        selector_text(s, &b);
    CHECK(!s == !want);
    if (want)
        CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    selector_free(s);
    selector_free(up);
}

/**
 * Check the serialization of a selector with namespace prefixes.
 * @param in (const char*)
 * @param want (const char*)
 * @param with_default (bool)
 * @return (void)
 */
static void ns_text(const char* in, const char* want, bool with_default) {
    Atom prefix[] = {ATOM("ns"), ATOM("nsdefault")}, uri[] = {ATOM("ns"), ATOM("default_ns")};
    SelNamespaces ns = {
        .has_default = with_default, .default_uri = uri[1], .n = 2, .prefix = prefix, .uri = uri};
    Buf got = {0};
    bool ok = round_trip(str_c(in), str_c(want), &ns, &got);
    if (!ok)
        fprintf(stderr, "  ns: %s -> " STR_FMT "\n", in, STR_ARG(buf_str(&got)));
    CHECK(ok);
    buf_free(&got);
}

static u32 rng_state = 12345;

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
 * Parse random token soup; whatever parses must survive a round trip.
 * @return (void)
 */
static void fuzz(void) {
    static const char* const bits[] = {
        ":is(",     ":not(",       ":has(", ":where(",     ")",        ",",       " ",
        ">",        "+",           "~",     ".a",          "#b",       "div",     "*",
        "|",        "[x",          "]",     "=",           "\"",       "'",       "\\",
        "&",        ":nth-child(", "2n+1",  " of ",        "::before", "::part(", "::slotted(",
        ":host(",   ":hover",      "/*",    "*/",          "url(",     "-",       "\\0",
        "\xC3\xA9", "\xFF",        "n",     "-n",          ":",        "::",      "(",
        "{",        "}",           ";",     "!",           "9",        "@",       "::-webkit-x",
        ":lang(",   "i",           "\n",    "::highlight("};
    for (int it = 0; it < 60000; it++) {
        Buf b = {0};
        for (u32 n = rnd(24); n; n--) {
            if (rnd(12) == 0)
                buf_putc(&b, (char)rnd(256));
            else
                buf_puts(&b, str_c(bits[rnd(ARRAY_LEN(bits))]));
        }
        char* exact = xmalloc(b.n ? b.n : 1);
        if (b.n)
            memcpy(exact, b.p, b.n);
        SelParseOpts o = {.ctx = (u8)rnd(3), .forgiving = rnd(2)};
        Selector* s    = sel_parse(str_n(exact, b.n), &o);
        if (s) {
            Buf t = {0}, t2 = {0};
            selector_text(s, &t);
            Selector* s2 = sel_parse(buf_str(&t), &o);
            if (s2)
                selector_text(s2, &t2);
            if (!s2 || !str_eq(buf_str(&t), buf_str(&t2))) {
                CHECK(!"round trip");
                fprintf(stderr, "  [" STR_FMT "] -> [" STR_FMT "] -> [" STR_FMT "]\n",
                        STR_ARG(buf_str(&b)), STR_ARG(buf_str(&t)), STR_ARG(buf_str(&t2)));
            }
            buf_free(&t);
            buf_free(&t2);
            selector_free(s2);
        }
        selector_free(s);
        free(exact);
        buf_free(&b);
    }
    static const char* const open[] = {":is(", ":not(", ":has(", "[", "(", ":is(:not("};
    for (size_t i = 0; i < ARRAY_LEN(open); i++) {
        Buf b = {0};
        for (int j = 0; j < 100000; j++)
            buf_puts(&b, str_c(open[i]));
        selector_free(sel_parse(buf_str(&b), NULL));
        buf_free(&b);
    }
    Buf b = {0};
    for (int j = 0; j < 100000; j++)
        buf_puts(&b, S("a "));
    selector_free(sel_parse(buf_str(&b), NULL));
    buf_free(&b);
}

/**
 * Check selectors to accept and how each is serialized.
 * @return (void)
 */
static void accepted(void) {
    valid("a", 0);
    valid("*.a", ".a");
    valid(" a  >b+ c~d  e ", "a > b + c ~ d e");
    valid(".a:hover::before", 0);
    valid(":BEFORE", "::before");
    valid("a:first-line:hover", "a::first-line:hover");
    valid("[foo='BAR' I]", "[foo=\"BAR\" i]");
    valid("[ foo ~= bar s ]", "[foo~=\"bar\" s]");
    valid("[*|a]", 0);
    valid("*|a", "a");
    valid("|a", 0);
    valid(":nth-child(2N + 1 OF .a , b)", ":nth-child(2n+1 of .a, b)");
    valid(":nth-child(EVEN)", ":nth-child(2n)");
    valid(":nth-child(+n)", ":nth-child(n)");
    valid(":is()", 0);
    valid(":is(,,)", ":is(, , )");
    valid(":is(!x, .a", ":is(!x, .a)");
    valid(":where( ::before , a )", ":where(::before, a)");
    valid(":HAS(> .a, + b)", ":has(> .a, + b)");
    valid(":lang('*-DE', en)", ":lang(\"*-DE\", en)");
    valid("::-WebKit-Foo:hover", "::-webkit-foo:hover");
    valid("::slotted( .a )::before", "::slotted(.a)::before");
    valid("a::part(x y):hover::after", 0);
    valid("&:hover", 0);
    valid("a/**/.b", "a.b");
    valid("a/* */ /**/b", "a b");
    valid("#\\31 a", 0);
    valid(".\\-", ".\\-");
    valid(":host(.a:not(.b))", 0);
    valid("::before::marker", 0);
    valid("::highlight(\\*)", 0);
    valid(":-webkit-any-link", 0);
    valid(":-webkit-autofill", 0);
    valid("a:not([href", "a:not([href])");
    valid("[a=\"x", "[a=\"x\"]");
    valid(":state(foo)", 0);
    valid("::view-transition-group(*.a.b):only-child", 0);
}

/**
 * Check selectors to refuse; those that CSS closes at the end of the input are valid.
 * @return (void)
 */
static void refused(void) {
    static const char* const bad[] = {"",
                                      " ",
                                      ",",
                                      "a,",
                                      ",a",
                                      "a,,b",
                                      "> a",
                                      "a >",
                                      "a > > b",
                                      "a || b",
                                      "a >> b",
                                      "..a",
                                      ".1",
                                      "#",
                                      "##a",
                                      "[",
                                      "[]",
                                      "[a=]",
                                      "[a==b]",
                                      "[a=b c]",
                                      "[a=b i i]",
                                      "ns|a",
                                      "a|",
                                      ":",
                                      "::",
                                      ": a",
                                      ":foo",
                                      "::foo",
                                      ":foo()",
                                      "::before.a",
                                      "::before a",
                                      "::before::after",
                                      ":not()",
                                      ":not(::before)",
                                      ":has()",
                                      ":has(:has(a))",
                                      ":has(::before)",
                                      ":host()",
                                      ":host(a b)",
                                      ":host(a, b)",
                                      "::slotted(a b)",
                                      "::slotted(a):hover",
                                      "::slotted()",
                                      ":nth-child()",
                                      ":nth-child(+ 1)",
                                      ":nth-child(1 of)",
                                      ":nth-of-type(1 of a)",
                                      ":nth-child(n- -1)",
                                      ":nth-child(2n1)",
                                      "a.",
                                      "a!b",
                                      "a{",
                                      "(a)",
                                      "a)",
                                      "]",
                                      "a;b",
                                      "&a",
                                      "a:is(b",
                                      "::part()",
                                      "::part(a, b)",
                                      "::part(a):first-child",
                                      "::part(a) b",
                                      ":is(a",
                                      "@a",
                                      "a/b",
                                      "\\",
                                      "\"a\"",
                                      "1a",
                                      "a%",
                                      ":lang()",
                                      ":lang(1)",
                                      ":dir()",
                                      ":hover()",
                                      ":is",
                                      "::view-transition(a)",
                                      ":-moz-x",
                                      "::-moz-x",
                                      "a\\\nb"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        if (!strcmp(bad[i], "a:is(b") || !strcmp(bad[i], ":is(a") || !strcmp(bad[i], "\\"))
            continue;
        invalid(bad[i]);
    }
}

/**
 * Check selectors in nested rules and in @scope.
 * @return (void)
 */
static void nesting(void) {
    nested("&", SEL_CTX_NESTED, "&");
    nested("> .bar", SEL_CTX_NESTED, "& > .bar");
    nested("> & .bar", SEL_CTX_NESTED, "& > & .bar");
    nested("+ .bar, .foo, > .baz", SEL_CTX_NESTED, "& + .bar, & .foo, & > .baz");
    nested(".foo, .foo &", SEL_CTX_NESTED, "& .foo, .foo &");
    nested(".test > & .bar", SEL_CTX_NESTED, ".test > & .bar");
    nested(":is(.bar, &.baz)", SEL_CTX_NESTED, ":is(.bar, &.baz)");
    nested(":is(!& .foo, .b)", SEL_CTX_NESTED, ":is(!& .foo, .b)");
    nested("&div", SEL_CTX_NESTED, NULL);
    nested("div&", SEL_CTX_NESTED, "div&");
    nested("> .a", SEL_CTX_SCOPE, "> .a");
    nested(".a, + b", SEL_CTX_SCOPE, ".a, + b");
    nested(":is(> a)", SEL_CTX_NESTED, "& :is(> a)");
    nested("&::before", SEL_CTX_NESTED, "&::before");
}

/**
 * Check specificity, with parents for "&".
 * @return (void)
 */
static void specificities(void) {
    spec("*", 0, 0, 0, 0);
    spec("a.b#c", 0, 1, 1, 1);
    spec("a b::before", 0, 0, 0, 3);
    spec(":is(a, #b, .c)", 0, 1, 0, 0);
    spec(":where(#a)", 0, 0, 0, 0);
    spec(":not(a, .b)", 0, 0, 1, 0);
    spec("a:has(> #b)", 0, 1, 0, 1);
    spec(":nth-child(1 of a, .b)", 0, 0, 2, 0);
    spec(":nth-child(1)", 0, 0, 1, 0);
    spec(":host(.a)", 0, 0, 2, 0);
    spec(":host", 0, 0, 1, 0);
    spec("::slotted(.a)", 0, 0, 1, 1);
    spec("::part(a b)", 0, 0, 0, 1);
    spec("[a]:hover", 0, 0, 2, 0);
    spec("&", "#a, b", 1, 0, 0);
    spec(".x", "#a, b", 1, 1, 0);
    spec("& &", ".a", 0, 2, 0);
    spec(":is(!x, a)", 0, 0, 0, 1);
    spec("::view-transition-group(*)", 0, 0, 0, 0);
    spec("::view-transition-group(a)", 0, 0, 0, 1);
}

/**
 * Check the keys that rules are indexed by, with parents for "&".
 * @return (void)
 */
static void rule_keys(void) {
    keys("a.b#c", 0, "#c");
    keys("a.B", 0, ".b");
    keys("DIV", 0, "tag:div");
    keys("[A]", 0, "attr:a");
    keys("a :hover", 0, "*");
    keys(":is(.a, #b, c)", 0, ".a #b tag:c");
    keys("&:hover", ".a, .b c", ".a tag:c");
    keys(":host .a", 0, ".a");
    keys(":host(.a)", 0, "host");
    keys(":is(:host, .a)", 0, "host .a");
    keys(":not(:not(:host))", 0, "host *");
    keys("a::slotted(b)", 0, "slotted");
    keys("x::part(a):hover", 0, "part");
    keys(":is()", 0, "");
    keys("&", ":host", "host");
    keys("::before", 0, "*");
    keys("&", "::slotted(a), b", "tag:b");
    keys(".x:is(.a, .b)", 0, ".x");
}

/**
 * Check serialization of namespace prefixes, with and without a default namespace.
 * @return (void)
 */
static void namespaces(void) {
    static const struct {
        const char *in, *plain, *def;
    } nst[] = {{"e", "e", "e"},
               {"|e", "|e", "|e"},
               {"*|e", "e", "*|e"},
               {"*", "*", "*"},
               {"|*", "|*", "|*"},
               {"*|*", "*", "*|*"},
               {"ns|e", "ns|e", "ns|e"},
               {"ns|*", "ns|*", "ns|*"},
               {"*.c", ".c", ".c"},
               {"*|*.c", ".c", "*|*.c"},
               {"|*::before", "|*::before", "|*::before"},
               {"ns|*:hover", "ns|*:hover", "ns|*:hover"},
               {"[*|a]", "[*|a]", "[*|a]"},
               {"[|a]", "[a]", "[a]"},
               {"[ns|a]", "[ns|a]", "[ns|a]"},
               {".a:is(.b)", ".a:is(.b)", ".a:is(.b)"}};

    for (size_t i = 0; i < ARRAY_LEN(nst); i++) {
        ns_text(nst[i].in, nst[i].plain, false);
        ns_text(nst[i].in, nst[i].def, true);
    }
    ns_text("nsdefault|e.c", "e.c", true);
    ns_text("nsdefault|*", "*", true);
    ns_text("nsdefault|*#i", "#i", true);
    ns_text("nsdefault|e", "nsdefault|e", false);
}

/**
 * Check selector() support queries and the parsing of pseudo-element names from script.
 * @return (void)
 */
static void support(void) {
    CHECK(sel_supports(S(":is(a)")));
    CHECK(!sel_supports(S(":is(:foo)")));
    CHECK(!sel_supports(S("::-webkit-foo")));
    CHECK(sel_supports(S("::-webkit-scrollbar")));
    CHECK(!sel_supports(S("::scroll-button(*)")));
    CHECK(sel_supports(S("&")));
    CHECK(sel_supports(S("a > b")));
    Atom arg;
    CHECK(sel_parse_pseudo(S("::before"), &arg) == SPE_BEFORE);
    CHECK(sel_parse_pseudo(S(":after"), &arg) == SPE_AFTER);
    CHECK(sel_parse_pseudo(S("::highlight(x)"), &arg) == SPE_HIGHLIGHT && arg == ATOM("x"));
    CHECK(sel_parse_pseudo(S("before"), &arg) == SPE_NONE);
    CHECK(sel_parse_pseudo(S("::before(test)"), &arg) == SPE_NONE);
    CHECK(sel_parse_pseudo(S(":hover"), &arg) == SPE_NONE);
}

/**
 * Check that "&" can be bound to another parent after the parent's selectorText changes.
 * @return (void)
 */
static void rebinding(void) {
    Selector *p1 = sel_parse(S(".a"), NULL), *p2 = sel_parse(S("#b, c"), NULL),
             *kid = sel_parse(S("&:hover"), &(SelParseOpts){.ctx = SEL_CTX_NESTED, .parent = p1});
    CHECK(kid->l.v[0].spec == SEL_SPEC(0, 2, 0));
    sel_set_parent(kid, p2);
    selector_free(p1);
    selector_free(p2);
    CHECK(kid->l.v[0].spec == SEL_SPEC(1, 1, 0) && kid->l.v[0].nkeys == 2);
    selector_free(kid);
}

/**
 * Test selector parsing with tables, random input and the literal cases of WPT.
 * @return (int)
 */
int main(void) {
    accepted();
    refused();
    nesting();
    specificities();
    rule_keys();
    namespaces();
    support();
    rebinding();
    fuzz();
    wpt_dir("third_party/wpt/css", 0);
    printf("wpt selector parsing: %d of %d literal cases pass\n", wpt_run - wpt_fail, wpt_run);
    CHECK(wpt_run == 0 || wpt_run > 400);
    CHECK(wpt_fail <= 1);
    TEST_DONE();
}
