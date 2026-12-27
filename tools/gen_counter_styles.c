#include "genlib.h"

static Buf out;

/**
 * Return the document without tags, character references resolved.
 * @param html (Str)
 * @return (Str)
 */
static Str plain_text(Str html) {
    static const struct {
        const char* name;
        char ch;
    } refs[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};

    Buf b = {0};
    for (const char *p = html.p, *e = p + html.n; p < e;) {
        const char* q =
            *p == '<' && p + 1 < e && p[1] != '>' ? memchr(p, '>', (size_t)(e - p)) : NULL;
        if (q) {
            p = q + 1;
            continue;
        }
        if (*p == '&') {
            Str rest = str_n(p, (size_t)(e - p));
            size_t n = 0;
            for (size_t i = 0; i < ARRAY_LEN(refs) && !n; i++)
                if (str_starts(rest, str_c(refs[i].name))) {
                    n = strlen(refs[i].name);
                    buf_putc(&b, refs[i].ch);
                }
            if (!n && str_starts(rest, S("&#")) && (q = memchr(p, ';', MIN(rest.n, 12)))) {
                bool hex = p[2] == 'x' || p[2] == 'X';
                Str num  = str_n(p + 2 + hex, (size_t)(q - p) - 2 - hex);
                buf_put_cp(&b, hex ? gen_hex(num) : (u32)gen_int(num));
                n = (size_t)(q + 1 - p);
            }
            if (n) {
                p += n;
                continue;
            }
        }
        buf_putc(&b, *p++);
    }
    return buf_str(&b);
}

/**
 * Return the CSS text without its comments.
 * @param s (Str)
 * @return (Str)
 */
static Str without_comments(Str s) {
    Buf b = {0};
    for (ptrdiff_t i; (i = str_find(s, S("/*"))) >= 0;) {
        buf_puts(&b, str_sub(s, 0, (size_t)i));
        s = gen_after(s, "*/", (size_t)i + 2);
    }
    buf_puts(&b, s);
    return buf_str(&b);
}

/**
 * Tell whether c can be part of a CSS name here: a word character or '-'.
 * @param c (int)
 * @return (bool)
 */
static bool name_ch(int c) { return gen_word_ch(c) || c == '-'; }

/**
 * Append the character that the escape at s.p[i], a backslash, stands for.
 * @param b (Buf*)
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t) the index after the escape
 */
static size_t put_escape(Buf* b, Str s, size_t i) {
    size_t from = ++i;
    while (i < s.n && i < from + 6 && ch_hex(s.p[i]) >= 0)
        i++;
    if (i == from)
        panic("odd escape in %.*s", STR_ARG(s));
    buf_put_cp(b, gen_hex(str_sub(s, from, i)));
    return i;
}

/**
 * Split a descriptor's value into strings, words and commas, with escapes resolved; a comma is ",".
 * @param s (Str)
 * @return (StrVec)
 */
static StrVec values(Str s) {
    StrVec v = {0};
    for (size_t i = 0; i < s.n;) {
        char c = s.p[i];
        Buf b  = {0};
        if (ch_ws(c)) {
            i++;
            continue;
        }
        if (c == ',') {
            buf_putc(&b, c);
            i++;
        } else if (c == '"' || c == '\'') {
            for (i++; i < s.n && s.p[i] != c;) {
                if (s.p[i] != '\\') {
                    buf_putc(&b, s.p[i++]);
                    continue;
                }
                i = put_escape(&b, s, i);
                if (i < s.n && s.p[i] == ' ')
                    i++;
            }
            i++;
        } else if (c == '\\')
            while (i < s.n && s.p[i] == '\\')
                i = put_escape(&b, s, i);
        else
            while (i < s.n && !ch_ws(s.p[i]) && !strchr("\",\\", s.p[i]))
                buf_putc(&b, s.p[i++]);
        vec_push(&v, buf_str(&b));
    }
    return v;
}

/**
 * Write a string member of the CounterDef initializer.
 * @param name (const char*)
 * @param v (Str)
 * @return (void)
 */
static void field(const char* name, Str v) {
    buf_printf(&out, ", .%s = ", name);
    gen_put_cstr(&out, v);
}

/**
 * Write one end of a range, CTR_INF for infinite.
 * @param v (Str)
 * @return (void)
 */
static void bound(Str v) {
    if (str_eq(v, S("infinite")))
        buf_puts(&out, S("CTR_INF"));
    else
        buf_printf(&out, "%lld", (long long)gen_int(v));
}

/**
 * Write the values of a "system" descriptor; false when they are not valid.
 * @param v (const StrVec*)
 * @return (bool)
 */
static bool system_field(const StrVec* v) {
    static const char* const systems[] = {"cyclic",   "numeric",  "alphabetic",
                                          "symbolic", "additive", "fixed"};
    if (v->n == 2 && str_eq(v->p[0], S("extends"))) {
        buf_puts(&out, S(", EXTENDS("));
        gen_put_cstr(&out, v->p[1]);
        buf_putc(&out, ')');
        return true;
    }
    bool ok = false;
    for (size_t i = 0; i < ARRAY_LEN(systems); i++)
        ok |= v->n == 1 && str_eq(v->p[0], str_c(systems[i]));
    buf_printf(&out, ", .system = KW_" STR_FMT, STR_ARG(v->p[0]));
    return ok;
}

/**
 * Write the list "weight symbol, weight symbol ..." of additive-symbols; false when malformed.
 * @param v (const StrVec*)
 * @return (bool)
 */
static bool additive_field(const StrVec* v) {
    buf_puts(&out, S(", ADDITIVE("));
    bool ok = v->n % 3 == 2;
    for (size_t i = 0; ok && i < v->n; i += 3) {
        ok = !i || str_eq(v->p[i - 1], S(","));
        buf_printf(&out, "%s{%lld, ", i ? ", " : "", (long long)gen_int(v->p[i]));
        gen_put_cstr(&out, v->p[i + 1]);
        buf_putc(&out, '}');
    }
    buf_putc(&out, ')');
    return ok;
}

/**
 * Write one descriptor as a CounterDef member; panics on what it cannot express.
 * @param style (Str)
 * @param name (Str)
 * @param v (const StrVec*)
 * @return (void)
 */
static void descriptor(Str style, Str name, const StrVec* v) {
    bool ok = v->n > 0;
#define IS(lit) str_eq(name, S(lit))
    if (ok && IS("system"))
        ok = system_field(v);
    else if (ok && IS("symbols")) {
        buf_puts(&out, S(", SYMBOLS("));
        for (size_t i = 0; i < v->n; i++) {
            if (i)
                buf_puts(&out, S(", "));
            gen_put_cstr(&out, v->p[i]);
        }
        buf_putc(&out, ')');
    } else if (ok && IS("additive-symbols"))
        ok = additive_field(v);
    else if (v->n == 2 && IS("range")) {
        buf_puts(&out, S(", RANGE("));
        bound(v->p[0]);
        buf_puts(&out, S(", "));
        bound(v->p[1]);
        buf_putc(&out, ')');
    } else if (v->n == 2 && IS("pad")) {
        buf_printf(&out, ", PAD(%lld, ", (long long)gen_int(v->p[0]));
        gen_put_cstr(&out, v->p[1]);
        buf_putc(&out, ')');
    } else if (v->n == 1 && (IS("negative") || IS("suffix") || IS("fallback")))
        field(str_dupz(name), v->p[0]);
    else
        ok = false;
    if (!ok)
        panic("cannot use " STR_FMT " of " STR_FMT, STR_ARG(name), STR_ARG(style));
#undef IS
}

/**
 * Write every descriptor in the body of a rule.
 * @param style (Str)
 * @param body (Str)
 * @return (void)
 */
static void descriptors(Str style, Str body) {
    for (const char *p = body.p, *e = p + body.n; p < e;) {
        if (!name_ch(*p)) {
            p++;
            continue;
        }
        const char* from = p;
        while (p < e && name_ch(*p))
            p++;
        Str name = str_n(from, (size_t)(p - from));
        while (p < e && ch_ws(*p))
            p++;
        if (p == e || *p != ':')
            panic("no colon after " STR_FMT " in " STR_FMT, STR_ARG(name), STR_ARG(style));
        from = ++p;
        for (char quote = 0; p < e && (quote || *p != ';'); p++) {
            if (quote) {
                if (*p == quote)
                    quote = 0;
            } else if (*p == '"' || *p == '\'')
                quote = *p;
        }
        StrVec v = values(str_n(from, (size_t)(p - from)));
        descriptor(style, name, &v);
    }
}

/**
 * Return the text up to a '}' that starts a line, a NULL Str when there is none.
 * @param s (Str)
 * @return (Str)
 */
static Str rule_end(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] != '\n')
            continue;
        size_t k = i;
        while (k < s.n && ch_ws(s.p[k]))
            k++;
        if (k < s.n && s.p[k] == '}')
            return str_sub(s, 0, i);
    }
    return (Str){0};
}

/**
 * Generate src/css/counter_tab.c from the text of css-counter-styles-3.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const char* const examples[] = {
        "triangle", "box-corner", "footnote",      "upper-alpha-legal",  "go",
        "trinary",  "dice",       "decimal-paren", "circled-lower-latin"};
    static const char* const chinese[][2] = {{"simp-chinese-informal", "负"},
                                             {"simp-chinese-formal", "负"},
                                             {"trad-chinese-informal", "負"},
                                             {"trad-chinese-formal", "負"}};
    if (argc != 3) {
        fprintf(stderr, "usage: gen_counter_styles cs3.html OUT.c\n");
        return 2;
    }
    Str text = plain_text(gen_read(argv[1])), at_rule = S("@counter-style ");
    Map seen = {0};
    for (size_t i = 0; i < ARRAY_LEN(examples); i++)
        map_set(&seen, str_c(examples[i]), &seen);
    buf_puts(&out, S("/* Generated by tools/gen_counter_styles.c. Do not edit. */\n#include "
                     "\"counter_tab.h\"\nconst CounterDef css_counter_defs[] = {\n"));
    for (ptrdiff_t i = 0; (i = gen_find_from(text, at_rule, (size_t)i)) >= 0;) {
        size_t from = (size_t)i + at_rule.n, k = from;
        while (k < text.n && name_ch(text.p[k]))
            k++;
        Str name = str_sub(text, from, k), body = {0};
        i = (ptrdiff_t)k;
        if (name.n && str_starts(str_sub(text, k, text.n), S(" {")))
            body = rule_end(str_sub(text, k + 2, text.n));
        if (!body.p)
            continue;
        i = body.p + body.n - text.p;
        if (map_has(&seen, name))
            continue;
        map_set(&seen, name, &seen);
        buf_printf(&out, "    {\"" STR_FMT "\"", STR_ARG(name));
        descriptors(name, without_comments(body));
        if (str_eq(name, S("cjk-earthly-branch")) || str_eq(name, S("cjk-heavenly-stem")))
            field("fallback", S("cjk-decimal"));
        if (str_starts(name, S("disclosure-")))
            buf_puts(&out,
                     str_ends(name, S("open")) ? S(", SYMBOLS(\"▾\")") : S(", SYMBOLS(\"▸\")"));
        buf_puts(&out, S("},\n"));
    }
    for (size_t i = 0; i < ARRAY_LEN(chinese); i++)
        buf_printf(&out,
                   "    {\"%s\", EXTENDS(\"decimal\"), RANGE(-9999, 9999), .negative = \"%s\", "
                   ".suffix = \"、\", .fallback = \"cjk-decimal\"},\n",
                   chinese[i][0], chinese[i][1]);
    buf_puts(&out,
             S("    {\"ethiopic-numeric\", EXTENDS(\"decimal\"), RANGE(1, CTR_INF), .suffix = \"/ "
               "\"},\n};\nconst int css_ncounter_defs = ARRAY_LEN(css_counter_defs);\n"));
    gen_write(argv[2], buf_str(&out));
    return 0;
}
