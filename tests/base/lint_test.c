#define main lint_main
#include "../../tools/lint.c"
#undef main

static int g_failures;

/**
 * Compare two texts and report a difference.
 * @param what (const char*)
 * @param got (Str)
 * @param want (Str)
 * @return (void)
 */
static void expect_str(const char* what, Str got, Str want) {
    if (str_eq(got, want))
        return;
    printf("FAIL %s:\n%.*s\nexpected:\n%.*s\n", what, STR_ARG(got), STR_ARG(want));
    g_failures++;
}

/**
 * Check the docblock written for the only function of a source, and that writing it again from its
 * own output changes nothing.
 * @param code (Str)
 * @param want (Str)
 * @return (void)
 */
static void expect_docblock(Str code, Str want) {
    Buf text = {0};
    buf_puts(&text, code);
    for (int round = 0; round < 2; round++) {
        Source source = parse_source("test.c", buf_str(&text));
        if (source.functions.n != 1) {
            printf("FAIL %zu functions in %.*s\n", source.functions.n, STR_ARG(code));
            g_failures++;
            return;
        }
        const Function* function = &source.functions.p[0];
        Doc doc                  = read_doc(&source, function);
        Buf docblock             = {0};
        put_docblock(&docblock, function, &doc);
        expect_str("docblock", buf_str(&docblock), want);
        Str declaration = source.tokens.p[function->first].text;
        buf_puts(&docblock, str_n(declaration.p, (size_t)(text.p + text.n - declaration.p)));
        text = docblock;
    }
}

/**
 * Return how many findings the rules other than the docblock ones have in a source.
 * @param code (Str)
 * @return (int)
 */
static int count_findings(Str code) {
    Source source = parse_source("test.c", code);
    Report report = {.quiet = true};
    bool* off     = unformatted_lines(&source, 100);
    check_orphans(&report, &source);
    check_em_dashes(&report, &source);
    check_columns(&report, &source, off);
    check_statements(&report, &source, off);
    free(off);
    return report.total;
}

/**
 * Report a wrong number of findings.
 * @param code (Str)
 * @param want (int)
 * @return (void)
 */
static void expect_findings(Str code, int want) {
    int got = count_findings(code);
    if (got == want)
        return;
    printf("FAIL %d findings, not %d, in %.*s\n", got, want, STR_ARG(code));
    g_failures++;
}

/**
 * Check that a text of the interface is found when no table has it, and nothing else is.
 * @return (void)
 */
static void expect_words(void) {
    SourceVec tables = {0};
    vec_push(&tables,
             parse_source("src/words/words_a.c",
                          S("R r[] = {{{\"New Tab\", \"Neuer Tab\"}}, {{\"Go to %.*s\"}}};")));
    const Texts texts = read_texts(&tables);
    Source shell =
        parse_source("src/shell/a.c", S("f(\"new tab\", \"New Tab\\xE2\\x80\\xA6\");\n"
                                        "g(\"Go to \" STR_FMT, \"New \" \"Tab\");\n"
                                        "h(\"flex\", \"https://a b\", \"a_b c\", \"src/x\");\n"
                                        "i(\"Old Tab\", \"it was here\");\n"
                                        "LOGW(\"a\", \"No such file\");\nj(\"btn alt\");\n"));
    const int found = check_words(NULL, &shell, &texts);
    shell.path      = "src/engine/a.c";
    if (found != 2 || check_words(NULL, &shell, &texts)) {
        printf("FAIL %d texts outside the tables, not 2\n", found);
        g_failures++;
    }
}

/**
 * Run all cases.
 * @return (int) 1 when one failed
 */
int main(void) {
    expect_docblock(S("static void f(void) {}"), S("/**\n * TODO\n * @return (void)\n */\n"));
    expect_docblock(S("struct A { int b; };\n/* Why. */\nconst char *f(char o[4], ...) {}"),
                    S("/**\n * Why.\n * @param o (char[4])\n * @return (const char*)\n */\n"));
    expect_docblock(S("ROW(a, b)\nstatic HOT u8 (*f(int (*cb)(void*, int)))(int) {}"),
                    S("/**\n * TODO\n * @param cb (int (*)(void*, int))\n"
                      " * @return (u8 (*)(int))\n */\n"));
    expect_docblock(
        S("/** Old.\n * @param x (int) kept\n * @param gone (int)\n */\nint f(u8 x) {}"),
        S("/**\n * Old.\n * @param x (u8) kept\n * @return (int)\n */\n"));
    expect_docblock(S("int f(void) {\n#if A\n    if (a) {\n#else\n    if (b) {\n#endif\n    }\n}"),
                    S("/**\n * TODO\n * @return (int)\n */\n"));

    Report report  = {.quiet = true};
    Source systems = parse_source("src/a.c", S("#include <sys/mman.h>\n#ifdef _WIN32\n#endif\n"));
    check_platform(&report, &systems);
    systems.path = "src/base/os_win.c";
    check_platform(&report, &systems);
    if (report.total != 2) {
        printf("FAIL %d findings for systems, not 2\n", report.total);
        g_failures++;
    }

    Source entry = parse_source("test.c", S("WEB_OP(Node, a) { return 0; }"));
    expect_str("macro", entry.functions.p[0].name, S("WEB_OP(Node, a)"));

    expect_findings(S("int f(void) {\n    for (;;) {}\n    a();\n}\n"), 0);
    expect_findings(S("int f(void) {\n    a(); b(); c();\n}\n"), 1);
    expect_findings(S("/* a \xE2\x80\x94 b */\nchar* s = \"\xE2\x80\x94\";\n"), 1);
    expect_findings(S("/** a */\n/** b */\nint x;\n"), 1);
    expect_words();
    printf("lint: %s\n", g_failures ? "FAILED" : "ok");
    return g_failures > 0;
}
