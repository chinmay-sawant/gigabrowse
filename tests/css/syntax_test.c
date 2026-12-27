#include "../../src/css/css_int.h"
#include "../test.h"
#include <math.h>

typedef struct J {
    enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } t;

    f64 num;
    Str s;
    struct J* v;
    int n;
} J;

static Arena ja;
static const char *jp, *je;

/**
 * Skip white space in the JSON input.
 * @return (void)
 */
static void jws(void) {
    while (jp < je && ch_ws((u8)*jp))
        jp++;
}

static J jval(void);

/**
 * Read a JSON string at the opening quote; surrogate escapes are joined, text is in the arena.
 * @return (Str)
 */
static Str jstr(void) {
    Buf b = {0};
    jp++;
    VEC(u16) u = {0};
    while (jp < je && *jp != '"') {
        if (*jp != '\\') {
            u16 t[2];
            const char* q = jp;
            utf8_next(&q, je);
            size_t n = utf8_to_utf16(str_n(jp, (size_t)(q - jp)), t);
            for (size_t i = 0; i < n; i++)
                vec_push(&u, t[i]);
            jp = q;
            continue;
        }
        jp++;
        char c = *jp++;
        if (c == 'u') {
            u16 v = 0;
            for (int i = 0; i < 4; i++)
                v = (u16)(v * 16 + ch_hex(*jp++));
            vec_push(&u, v);
        } else
            vec_push(&u, (u16)(c == 'n'   ? '\n'
                               : c == 't' ? '\t'
                               : c == 'r' ? '\r'
                               : c == 'f' ? '\f'
                               : c == 'b' ? '\b'
                                          : c));
    }
    jp++;
    utf16_to_utf8(u.p, u.n, &b);
    Str s = arena_str(&ja, buf_str(&b));
    buf_free(&b);
    vec_free(&u);
    return s;
}

/**
 * Read one JSON value; the input is trusted test data.
 * @return (J)
 */
static J jval(void) {
    jws();
    J r = {0};
    if (*jp == '"') {
        r.t = J_STR;
        r.s = jstr();
    } else if (*jp == '[' || *jp == '{') {
        char close = *jp == '[' ? ']' : '}';
        r.t        = *jp++ == '[' ? J_ARR : J_OBJ;
        VEC(J) v   = {0};
        for (jws(); *jp != close; jws()) {
            vec_push(&v, jval());
            jws();
            if (*jp == ':' || *jp == ',')
                jp++;
        }
        jp++;
        r.n = (int)v.n;
        r.v = arena_array(&ja, J, v.n + 1);
        if (v.n)
            memcpy(r.v, v.p, v.n * sizeof(J));
        vec_free(&v);
    } else if (*jp == 't' || *jp == 'f') {
        r.t   = J_BOOL;
        r.num = *jp == 't';
        jp += *jp == 't' ? 4 : 5;
    } else if (*jp == 'n')
        jp += 4;
    else {
        char* e;
        r.t   = J_NUM;
        r.num = strtod(jp, &e);
        jp    = e;
    }
    return r;
}

/**
 * Read a file of css-parsing-tests as JSON; panics when it is missing.
 * @param name (const char*)
 * @return (J)
 */
static J load(const char* name) {
    char path[256];
    snprintf(path, sizeof path, "third_party/css-parsing-tests/%s", name);
    Buf* b = arena_new(&ja, Buf);
    if (!file_read(path, b))
        panic("cannot read %s (run from the project root)", path);
    buf_putc(b, 0);
    jp = b->p;
    je = b->p + b->n - 1;
    return jval();
}

typedef struct TS {
    const char* base;
    const Tok* t;
    int i, n;
} TS;

/**
 * Tell whether a JSON value is the string s.
 * @param j (const J*)
 * @param s (const char*)
 * @return (bool)
 */
static bool is(const J* j, const char* s) { return j->t == J_STR && str_eq(j->s, str_c(s)); }

static bool cmp_list(TS* s, const J* v, int from, int n, int close);

/**
 * Compare a numeric token's text, value and integer flag with a JSON entry.
 * @param s (const TS*)
 * @param t (const Tok*)
 * @param j (const J*)
 * @return (bool)
 */
static bool cmp_num(const TS* s, const Tok* t, const J* j) {
    Str rep = str_n(s->base + t->start, t->end - t->start);
    if (rep.n < j->v[1].s.n || !str_eq(str_n(rep.p, j->v[1].s.n), j->v[1].s))
        return false;
    return fabs(t->num - j->v[2].num) <= 1e-9 * fabs(j->v[2].num) &&
           is(&j->v[3], t->flags & TF_INT ? "integer" : "number");
}

/**
 * Compare the next tokens with a JSON string: a fixed token, or one or more delims.
 * @param s (TS*)
 * @param j (const J*)
 * @return (bool)
 */
static bool cmp_string(TS* s, const J* j) {
    static const struct {
        u8 t;
        const char* s;
    } fixed[] = {{TK_WS, " "},    {TK_CDO, "<!--"}, {TK_CDC, "-->"},
                 {TK_COLON, ":"}, {TK_SEMI, ";"},   {TK_COMMA, ","}};

    const Tok* t = &s->t[s->i];
    for (size_t i = 0; i < ARRAY_LEN(fixed); i++)
        if (t->type == fixed[i].t) {
            s->i++;
            return is(j, fixed[i].s);
        }
    if (t->type != TK_DELIM)
        return false;
    size_t k = 0;
    while (k < j->s.n) {
        if (s->i >= s->n || s->t[s->i].type != TK_DELIM)
            return false;
        Str d = s->t[s->i++].s;
        if (!str_starts(str_sub(j->s, k, j->s.n), d))
            return false;
        k += d.n;
    }
    return true;
}

/**
 * Consume one component value from the tokens and compare it with a JSON entry.
 * @param s (TS*)
 * @param j (const J*)
 * @return (bool)
 */
static bool cmp_one(TS* s, const J* j) {
    static const struct {
        u8 t;
        const char* s;
    } named[] = {{TK_IDENT, "ident"}, {TK_AT, "at-keyword"}, {TK_STR, "string"}, {TK_URL, "url"}};

    if (s->i >= s->n)
        return false;
    const Tok* t = &s->t[s->i];
    if (j->t == J_STR)
        return cmp_string(s, j);
    const J* k = &j->v[0];
    if (is(k, "error")) {
        s->i++;
        return is(&j->v[1], "bad-string") ? t->type == TK_BADSTR
               : is(&j->v[1], "bad-url")  ? t->type == TK_BADURL
               : is(&j->v[1], ")")        ? t->type == TK_RPAREN
               : is(&j->v[1], "]")        ? t->type == TK_RBRACK
               : is(&j->v[1], "}")        ? t->type == TK_RBRACE
                                          : false;
    }
    for (size_t i = 0; i < ARRAY_LEN(named); i++)
        if (is(k, named[i].s)) {
            if (t->type != named[i].t || !str_eq(t->s, j->v[1].s))
                return false;
            s->i++;
            return true;
        }
    if (is(k, "hash")) {
        s->i++;
        return t->type == TK_HASH && str_eq(t->s, j->v[1].s) &&
               is(&j->v[2], t->flags & TF_ID ? "id" : "unrestricted");
    }
    if (is(k, "number")) {
        s->i++;
        return t->type == TK_NUM && cmp_num(s, t, j);
    }
    if (is(k, "percentage")) {
        s->i++;
        return t->type == TK_PCT && cmp_num(s, t, j);
    }
    if (is(k, "dimension")) {
        s->i++;
        return t->type == TK_DIM && cmp_num(s, t, j) && str_eq(t->s, j->v[4].s);
    }
    if (is(k, "unicode-range")) {
        s->i++;
        return t->type == TK_URANGE && t->num == j->v[1].num && t->match == (u32)j->v[2].num;
    }
    u8 open = is(k, "{}")         ? TK_LBRACE
              : is(k, "[]")       ? TK_LBRACK
              : is(k, "()")       ? TK_LPAREN
              : is(k, "function") ? TK_FUNC
                                  : 0;
    if (!open || t->type != open || (open == TK_FUNC && !str_eq(t->s, j->v[1].s)))
        return false;
    s->i++;
    return cmp_list(s, j->v, open == TK_FUNC ? 2 : 1, j->n,
                    open == TK_LBRACE   ? TK_RBRACE
                    : open == TK_LBRACK ? TK_RBRACK
                                        : TK_RPAREN);
}

/**
 * Compare tokens with entries from..n, then expect the token close, or the end when it is 0.
 * @param s (TS*)
 * @param v (const J*)
 * @param from (int)
 * @param n (int)
 * @param close (int)
 * @return (bool)
 */
static bool cmp_list(TS* s, const J* v, int from, int n, int close) {
    for (int i = from; i < n; i++) {
        if (v[i].t == J_ARR && v[i].n == 2 && is(&v[i].v[0], "error") &&
            (is(&v[i].v[1], "eof-in-string") || is(&v[i].v[1], "eof-in-url"))) {
            if (!(s->i && s->t[s->i - 1].flags & TF_EOF))
                return false;
            continue;
        }
        if (!cmp_one(s, &v[i]))
            return false;
    }
    if (!close)
        return s->i == s->n;
    if (s->i >= s->n)
        return true;
    return s->t[s->i++].type == close;
}

/**
 * Tokenize src and compare it with a JSON list; trim ignores white space at both ends.
 * @param src (Str)
 * @param list (const J*)
 * @param trim (bool)
 * @return (bool)
 */
static bool cmp_text(Str src, const J* list, bool trim) {
    Arena a    = {0};
    VEC(Tok) t = {0};
    Lex l      = lex_new(src, &a);
    l.urange   = true;
    for (Tok k;;) {
        css_lex_next(&l, &k);
        if (k.type == TK_EOF)
            break;
        vec_push(&t, k);
    }
    TS s     = {src.p, t.p, 0, (int)t.n};
    int from = 0, n = list->n;
    if (trim) {
        while (from < n && is(&list->v[from], " "))
            from++;
        while (n > from && is(&list->v[n - 1], " "))
            n--;
        while (s.i < s.n && t.p[s.i].type == TK_WS)
            s.i++;
        while (s.n > s.i && t.p[s.n - 1].type == TK_WS)
            s.n--;
    }
    bool ok = cmp_list(&s, list->v, from, n, 0);
    vec_free(&t);
    arena_free(&a);
    return ok;
}

/**
 * Compare one item of the structure parser, block included, with a JSON entry.
 * @param y (Syn*)
 * @param it (SynItem)
 * @param e (const J*)
 * @return (bool)
 */
static bool cmp_item(Syn* y, SynItem it, const J* e) {
    const J* k = &e->v[0];
    if (is(k, "error"))
        return it == SYN_ERROR;
    if (it == SYN_AT) {
        bool ok = is(k, "at-rule") && str_eq(y->name, e->v[1].s) &&
                  cmp_text(y->prelude, &e->v[2], true) && y->has_block == (e->v[3].t == J_ARR);
        if (y->has_block) {
            Str b = syn_skip_block(y);
            ok    = ok && e->v[3].t == J_ARR && cmp_text(b, &e->v[3], true);
        }
        return ok;
    }
    if (it == SYN_RULE) {
        bool ok = is(k, "qualified rule") && cmp_text(y->prelude, &e->v[1], true);
        Str b   = syn_skip_block(y);
        return ok && cmp_text(b, &e->v[2], true);
    }
    if (it == SYN_DECL)
        return is(k, "declaration") && str_eq(y->name, e->v[1].s) &&
               y->important == (bool)e->v[3].num && cmp_text(y->value_text, &e->v[2], true);
    return false;
}

/**
 * Print the score of one test file.
 * @param f (const char*)
 * @param pass (int)
 * @param total (int)
 * @return (void)
 */
static void report(const char* f, int pass, int total) {
    printf("  css-parsing-tests/%s: %d/%d\n", f, pass, total);
}

/**
 * Run a file of rule or declaration cases through the pull parser.
 * @param file (const char*)
 * @param mode (SynMode)
 * @return (void)
 */
static void run_structure(const char* file, SynMode mode) {
    J j      = load(file);
    int pass = 0;
    for (int i = 0; i + 1 < j.n; i += 2) {
        Arena a    = {0};
        Syn y      = syn_new(j.v[i].s, &a);
        const J* e = &j.v[i + 1];
        bool ok    = true;
        for (int k = 0; ok; k++) {
            SynItem it = syn_next(&y, mode);
            if (it == SYN_END) {
                ok = k == e->n;
                break;
            }
            ok = k < e->n && cmp_item(&y, it, &e->v[k]);
        }
        pass += ok;
        if (!ok && getenv("V"))
            printf("    fail %s #%d: " STR_FMT "\n", file, i / 2, STR_ARG(j.v[i].s));
        syn_free(&y);
        arena_free(&a);
    }
    report(file, pass, j.n / 2);
    t_pass_ += pass;
}

/**
 * Run the component value cases; all must pass.
 * @return (void)
 */
static void run_values(void) {
    J j      = load("component_value_list.json");
    int pass = 0;
    for (int i = 0; i + 1 < j.n; i += 2) {
        bool ok = cmp_text(j.v[i].s, &j.v[i + 1], false);
        pass += ok;
        if (!ok && getenv("V"))
            printf("    fail values #%d: " STR_FMT "\n", i / 2, STR_ARG(j.v[i].s));
    }
    report("component_value_list.json", pass, j.n / 2);
    CHECK(pass == j.n / 2);
}

/**
 * The suite expects unrounded rgb(); CSSOM (and every browser) rounds to 8 bits. Accept half a
 * step, and alpha to 2-3 decimals.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool same_color(Str a, Str b) {
    if (str_ieq(a, b))
        return true;
    if (!str_starts(a, S("rgb")) || !str_starts(b, S("rgb")))
        return false;
    char *x = str_dupz(a), *y = str_dupz(b), *p = strchr(x, '('), *q = strchr(y, '(');
    bool ok = p && q;
    for (int i = 0; ok && i < 4 && *p && *q && *p != ')' && *q != ')'; i++) {
        f64 u = strtod(p + 1, &p), v = strtod(q + 1, &q);
        ok = fabs(u - v) <= (i < 3 ? 0.5001 : 0.0051) && *p == *q;
    }
    free(x);
    free(y);
    return ok;
}

/**
 * Run a file of color cases through the color property.
 * @param file (const char*)
 * @return (void)
 */
static void run_colors(const char* file) {
    J j      = load(file);
    int pass = 0;
    for (int i = 0; i + 1 < j.n; i += 2) {
        Decls* d = decls_parse(S(""), S(""));
        Buf b    = {0};
        bool ok  = decls_set(d, S("color"), j.v[i].s, false);
        if (ok) {
            const Decl* x = decls_find(d, PROP_color, 0);
            ColorCtx cx   = {.current = {.a = 1}};
            if (x->v->t == VT_COLOR && x->v->col->kind == CK_ABS)
                color_put_abs(&b, color_resolve(x->v->col, &cx));
            else
                val_put(&b, x->v);
        }
        const J* e = &j.v[i + 1];
        bool same  = e->t == J_NULL ? !ok : ok && same_color(buf_str(&b), e->s);
        pass += same;
        if (!same && getenv("V"))
            printf("    fail %s: " STR_FMT " -> " STR_FMT " want " STR_FMT "\n", file,
                   STR_ARG(j.v[i].s), STR_ARG(buf_str(&b)),
                   STR_ARG(e->t == J_NULL ? S("invalid") : e->s));
        buf_free(&b);
        decls_free(d);
    }
    report(file, pass, j.n / 2);
    t_pass_ += pass;
}

/**
 * Edit real snippets at random; parsing and serializing must neither crash nor hang.
 * @return (void)
 */
static void fuzz(void) {
    static const char* const seeds[] = {
        "@media screen and (min-width:100px){a:hover>b{color:red;margin:1px calc(2px + 3%) "
        "!important}}@import 'x' layer(a.b) supports(display:grid) print;",
        "a{--x:{a:b};color:var(--x,rgb(1 2 3/50%));&:is(.b,.c){background:url(x) 0/cover "
        "no-repeat,linear-gradient(to left,red 10%,20%,blue)}}",
        "@font-face{font-family:x;src:url(a.woff2) "
        "format('woff2'),local(b);unicode-range:U+0-7F,U+4??}@keyframes "
        "k{from{left:0}50%,to{left:9px}}",
        "@container n (width>10px) and style(--a:b){x{grid:[a]'a b' 1fr[b]'c "
        "d'/repeat(auto-fill,minmax(10px,1fr))}}@scope(.a)to(.b){:scope{all:unset}}",
        "@supports (not (a:b)) or selector(:has(a)){u{font:italic 12px/2 a,b;transition:all 1s "
        "cubic-bezier(0,0,1,1);clip-path:polygon(0 0,1px 2px)}}@property "
        "--p{syntax:'<length>|a+';inherits:true;initial-value:3px}",
        "b{color:color-mix(in oklch longer hue,red 20%,lab(from blue l a "
        "calc(b*2)));width:clamp(1px,round(up,5em,2px),max(1vw,2cqi));content:counter(a,b)'\\26 "
        "x'attr(q)}"};
    static const char alphabet[] = "(){}[];:,'\"\\/*@#%!-+.09aeu \n\0<>&|=~";
    u32 r                        = 12345;
#define RND() (r = r * 1664525 + 1013904223, r >> 8)
    int rounds = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 3000;
    f64 t0     = cpu_ms();
    for (int i = 0; i < rounds; i++) {
        Str s = str_c(seeds[RND() % ARRAY_LEN(seeds)]);
        Buf b = {0};
        buf_puts(&b, s);
        for (u32 k = RND() % 8 + 1; k; k--) {
            u32 at = RND() % (u32)b.n;
            switch (RND() % 4) {
            case 0:
                b.p[at] = alphabet[RND() % (sizeof alphabet - 1)];
                break;
            case 1:
                b.n = MAX(at, 1);
                break;
            case 2: {
                u32 n = RND() % 20;
                n     = MIN(n, (u32)b.n - at);
                memmove(b.p + at, b.p + at + n, b.n - at - n);
                b.n -= n;
                if (!b.n)
                    buf_putc(&b, 'a');
                break;
            }
            default: {
                Str o = str_c(seeds[RND() % ARRAY_LEN(seeds)]);
                u32 f = RND() % (u32)o.n;
                buf_puts(&b, str_sub(o, f, f + RND() % 40));
            }
            }
        }
        Sheet* sh = sheet_parse(buf_str(&b), S("http://h/d/f.css"), ORIGIN_AUTHOR);
        Buf out   = {0};
        for (int k = 0; k < sheet_nrules(sh); k++)
            rule_text(sheet_rule(sh, k), &out);
        sheet_unref(sh);
        buf_free(&out);
        buf_free(&b);
    }
    CHECK(cpu_ms() - t0 < rounds * 5.0);
    static const char* const pat[] = {"a{",
                                      "(",
                                      "a:b{",
                                      "@media{",
                                      "calc(",
                                      "a{b:c;",
                                      "[",
                                      "var(--a,",
                                      "url(",
                                      "--x:{",
                                      "color-mix(in lab,red,",
                                      "@media not (",
                                      ":is("};
    for (size_t i = 0; i < ARRAY_LEN(pat); i++)
        for (int wrap = 0; wrap < 2; wrap++) {
            Buf b = {0};
            if (wrap)
                buf_puts(&b, S("a{width:"));
            for (int k = 0; k < 50000; k++)
                buf_puts(&b, str_c(pat[i]));
            t0 = cpu_ms();
            sheet_unref(sheet_parse(buf_str(&b), S(""), ORIGIN_AUTHOR));
            f64 dt = cpu_ms() - t0;
            if (dt > 1500)
                printf("  slow: %s wrap %d: %.0f ms\n", pat[i], wrap, dt);
            CHECK(dt < 1500);
            buf_free(&b);
        }
}

/**
 * Run css-parsing-tests and a fuzzer over the CSS syntax code; V=1 lists failures.
 * @return (int)
 */
int main(void) {
    css_init();
    run_values();
    run_structure("declaration_list.json", SYN_BLOCK_DECLS);
    run_structure("blocks_contents.json", SYN_BLOCK_DECLS);
    run_structure("rule_list.json", SYN_BLOCK_RULES);
    run_structure("stylesheet.json", SYN_TOP);
    static const char* const colors[] = {
        "color_hexadecimal_3.json", "color_hexadecimal_4.json", "color_hsl_3.json",
        "color_hsl_4.json",         "color_hwb_4.json",         "color_keywords_3.json",
        "color_keywords_4.json",    "color_lab_4.json",         "color_lch_4.json",
        "color_oklab_4.json",       "color_oklch_4.json",       "color_function_4.json",
        "color_functions_5.json"};
    for (size_t i = 0; i < ARRAY_LEN(colors); i++)
        run_colors(colors[i]);
    fuzz();
    arena_free(&ja);
    TEST_DONE();
}
