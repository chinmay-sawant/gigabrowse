#include "../../src/shell/export_ui.h"
#include "../test.h"
#include "md_check.h"
#include <math.h>

#define SECONDS 20.0

static u64 g_state;

/**
 * Return a random number below n.
 * @param n (size_t)
 * @return (size_t)
 */
static size_t rnd(size_t n) {
    g_state ^= g_state << 13;
    g_state ^= g_state >> 7;
    g_state ^= g_state << 17;
    return n ? (size_t)((g_state * 0x2545F4914F6CDD1Dull) >> 20) % n : 0;
}

/**
 * Put random text into an element.
 * @param d (Document*)
 * @param e (Element*)
 * @return (void)
 */
static void add_text(Document* d, Element* e) {
    static const char* const bits[] = {"word",
                                       "a",
                                       "*",
                                       "**",
                                       "_",
                                       "__",
                                       "~",
                                       "~~",
                                       "`",
                                       "``",
                                       "[",
                                       "]",
                                       "(",
                                       ")",
                                       "<",
                                       ">",
                                       "!",
                                       "#",
                                       "-",
                                       "+",
                                       "1.",
                                       "2)",
                                       "|",
                                       "\\",
                                       "&",
                                       ";",
                                       "&amp;",
                                       "$",
                                       "$$",
                                       " ",
                                       "  ",
                                       "\n",
                                       "\t",
                                       ".",
                                       ",",
                                       ":",
                                       "://",
                                       "http://",
                                       "www.",
                                       "@",
                                       "=",
                                       "\xE4\xB8\xAD\xE6\x96\x87",
                                       "\xE3\x80\x82",
                                       "\xE2\x80\x9C",
                                       "\xD8\xB9\xD8\xB1",
                                       "\xF0\x9F\x98\x80",
                                       "\xE2\x82\xAC",
                                       "\xC2\xA0",
                                       "[x]",
                                       "[^1]:",
                                       "<b>",
                                       "</a>",
                                       "<!--",
                                       "---",
                                       "===",
                                       "```",
                                       "\xE2\x80\x8B",
                                       "\1",
                                       "\2",
                                       "\x1b"};
    Buf b                           = {0};
    for (size_t n = 1 + rnd(5); n--;)
        buf_puts(&b, str_c(bits[rnd(ARRAY_LEN(bits))]));
    node_append(&e->n, text_new(d, buf_str(&b)));
    buf_free(&b);
}

/**
 * Fill an element with random ones, also in places where a parser would never put them.
 * @param d (Document*)
 * @param e (Element*)
 * @param left (int*) elements that may still be made
 * @param depth (int)
 * @return (void)
 */
static void grow(Document* d, Element* e, int* left, int depth) {
    static const u16 tags[]         = {T_p,      T_p,  T_div,   T_span, T_b,  T_i,     T_em,
                                       T_strong, T_a,  T_a,     T_code, T_s,  T_ul,    T_ol,
                                       T_li,     T_li, T_li,    T_h1,   T_h3, T_br,    T_blockquote,
                                       T_pre,    T_td, T_th,    T_tr,   T_tr, T_table, T_sub,
                                       T_sup,    T_hr, T_tbody, T_dl,   T_dt, T_dd,    T_img};
    static const char* const urls[] = {"https://ok.example/a(b)",
                                       "/x y",
                                       "#p",
                                       "javascript:x",
                                       "data:text/html,x",
                                       "http://[",
                                       "https://ok.example/?utm_source=1"};
    for (size_t n = rnd(6); n-- && *left > 0;) {
        if (rnd(3) == 0) {
            add_text(d, e);
            continue;
        }
        Element* c = el_new(d, NS_HTML, tags[rnd(ARRAY_LEN(tags))]);
        --*left;
        if (c->tag == T_a)
            el_set(c, A_href, str_c(urls[rnd(ARRAY_LEN(urls))]));
        if (c->tag == T_img) {
            el_set(c, A_src, str_c(urls[rnd(ARRAY_LEN(urls))]));
            el_set(c, A_alt, S("]("));
        }
        if (rnd(8) == 0)
            el_set(c, A_colspan, S("3"));
        if (rnd(8) == 0)
            el_set(c, A_rowspan, rnd(2) ? S("2") : S("0"));
        if (rnd(20) == 0)
            el_set(c, A_start, S("999999999"));
        node_append(&e->n, &c->n);
        if (depth < 40 && c->tag != T_br && c->tag != T_hr && c->tag != T_img)
            grow(d, c, left, depth + 1);
    }
}

/**
 * Tell whether a row or cell stands where no table takes it: then its text is not looked at in
 * order, or not at all.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_astray(const Node* n) {
    const Node* up = n->parent;
    if (el_is(up, T_table))
        return !el_is(n, T_tr) && !el_is(n, T_tbody);
    if (el_is(up, T_tbody) && el_is(up->parent, T_table))
        return !el_is(n, T_tr);
    if (el_is(up, T_tr) && (el_is(up->parent, T_table) || el_is(up->parent, T_tbody)))
        return !el_is(n, T_td) && !el_is(n, T_th);
    return false;
}

/**
 * Tell whether a node is a picture without an address to give: its description stays, but in code.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_lost_pic(const Node* n) {
    if (!el_is(n, T_img))
        return false;
    const Str src = el_get((const Element*)n, A_src);
    for (const Node* up = n; up; up = up->parent)
        if (el_is(up, T_pre))
            return false;
    return str_eq(src, S("http://[")) || str_starts(src, S("data:")) ||
           str_starts(src, S("javascript:"));
}

/**
 * Append the letters of a node as they are to come out.
 * @param n (Node*)
 * @param out (Buf*)
 * @return (void)
 */
static void letters(Node* n, Buf* out) {
    if (is_text(n)) {
        const Str s = buf_str(&as_text(n)->data);
        for (size_t i = 0; i < s.n; i++)
            if (i + 1 < s.n && !memcmp(s.p + i, "\xC2\xA0", 2))
                i++;
            else if (i + 2 < s.n && !memcmp(s.p + i, "\xE2\x80\x8B", 3))
                i += 2;
            else if ((u8)s.p[i] > ' ')
                buf_putc(out, s.p[i]);
    }
    if (is_lost_pic(n))
        buf_puts(out, el_get((Element*)n, A_alt));
    for (Node* c = n->first; c; c = c->next)
        letters(c, out);
}

/**
 * Write a random document as Markdown and read it again.
 * @return (bool) false when something is wrong
 */
static bool one_document(void) {
    Document* d   = md_document();
    Element *html = el_new(d, NS_HTML, T_html), *body = el_new(d, NS_HTML, T_body);
    int left = (int)(1 + rnd(rnd(10) ? 12 : 200));
    node_append(&d->n, &html->n);
    node_append(&html->n, &body->n);
    grow(d, body, &left, 0);
    for (Node *n = body->n.first, *next; n; n = next) {
        next = node_next(n, &body->n);
        if (el_is(n, T_a))
            node_append(n, text_new(d, S("x")));
        if (is_astray(n)) {
            next = node_next_skip(n, &body->n);
            node_remove(n);
        }
    }
    Buf raw = {0}, md = {0}, back = {0}, want = {0}, got = {0};
    bool much, ok = true;
    size_t at = 0;
    export_whole(d, &raw, &much);
    export_finish(buf_str(&raw), &at, d->url, INFINITY, &md);
    const MdSeen seen = md_read(buf_str(&md), &back);
    Document* again   = doc_new(true);
    html_parse(again, buf_str(&back), false);
    letters(&body->n, &want);
    letters(&doc_body(again)->n, &got);
    ok = !much && !seen.html && !seen.indented && str_eq(buf_str(&want), buf_str(&got));
    for (Node* n = &again->n; n && ok; n = node_next(n, NULL))
        if (el_is(n, T_a) || el_is(n, T_img)) {
            const Str u = el_get((Element*)n, el_is(n, T_a) ? A_href : A_src);
            ok = str_starts(u, S("https://ok.example/")) || str_starts(u, S("https://a.example/"));
        }
    if (!ok) {
        Buf src  = {0};
        size_t k = 0;
        html_serialize(&body->n, false, &src);
        while (k < want.n && k < got.n && want.p[k] == got.p[k])
            k++;
        k = k > 20 ? k - 20 : 0;
        fprintf(stderr,
                "html %d indented %d\n--- want\n" STR_FMT "\n--- got\n" STR_FMT
                "\n--- document\n" STR_FMT "\n--- markdown\n" STR_FMT "\n",
                seen.html, seen.indented, STR_ARG(str_sub(buf_str(&want), k, k + 60)),
                STR_ARG(str_sub(buf_str(&got), k, k + 60)), STR_ARG(buf_str(&src)),
                STR_ARG(buf_str(&md)));
        buf_free(&src);
    }
    for (Node* n = &body->n; n; n = node_next(n, &body->n))
        if (el_is(n, T_table)) {
            Grid g = {0};
            grid_read(&g, (Element*)n);
            grid_texts(&g, d);
            got.n = 0;
            grid_put_csv(&g, &got);
            grid_put_json(&g, &got);
            grid_put_tabs(&g, &got);
            grid_put_html(&g, &got);
            grid_free(&g);
            break;
        }
    VEC(Node*) all = {0};
    for (Node* n = &body->n; n; n = node_next(n, &body->n))
        vec_push(&all, n);
    const size_t a = rnd(all.n), b = a + rnd(all.n - a);
    const ExportRange r = {{all.p[a], 0}, {all.p[b], is_text(all.p[b]) ? 1 : 0}};
    got.n               = 0;
    if (a != b)
        export_range(d, &r, &got, &much);
    vec_free(&all);
    doc_free(d);
    doc_free(again);
    buf_free(&raw);
    buf_free(&md);
    buf_free(&back);
    buf_free(&want);
    buf_free(&got);
    return ok;
}

/**
 * Change the answer of a renderer at random, and use what is read of it.
 * @param from (Str)
 * @return (bool) it was taken
 */
static bool one_answer(Str from) {
    Buf b = {0}, out = {0};
    buf_puts(&b, from);
    for (size_t n = rnd(6); n--;) {
        const size_t at = rnd(b.n);
        if (rnd(3))
            b.p[at] = (char)(rnd(2) ? rnd(256) : rnd(4));
        else if (rnd(2))
            b.n = MAX(at, 1);
        else
            b.p[at] ^= (char)(1 << rnd(8));
    }
    Arena mem = {0};
    Export e  = {0};
    Pack in   = {.in = buf_str(&b), .mem = &mem};
    size_t at = 0;
    export_pack(&in, &e);
    if (!in.bad) {
        export_head(&e, S("t"), S("https://a.example/"), &out);
        export_finish(e.text, &at, S("https://a.example/"), INFINITY, &out);
        for (size_t i = 0; i < out.n; i++)
            CHECK((u8)out.p[i] >= ' ' || out.p[i] == '\n' || out.p[i] == '\t');
        grid_put_csv(&e.grid, &out);
        grid_put_json(&e.grid, &out);
        grid_put_tabs(&e.grid, &out);
        grid_put_html(&e.grid, &out);
    }
    export_free(&e);
    arena_free(&mem);
    buf_free(&b);
    buf_free(&out);
    return !in.bad;
}

/**
 * Run both halves for a while.
 * @param argc (int)
 * @param argv (char**) a seed, to repeat one document
 * @return (int)
 */
int main(int argc, char** argv) {
    const char* say = getenv("FUZZ_SECONDS");
    const f64 most  = (say ? atof(say) : SECONDS) * 1000;
    const u64 seed  = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    int n = 0, taken = 0;
    app.prof.set.block = false;
    for (f64 end = cpu_ms() + most; cpu_ms() < end; n++) {
        g_state       = (seed ? seed : (u64)n + 1) * 0x9E3779B97F4A7C15ull;
        const bool ok = one_document();
        CHECK(ok);
        if (!ok)
            fprintf(stderr, "seed %llu\n", seed ? seed : (unsigned long long)n + 1);
        if (seed || t_fail_ > 3)
            break;
    }
    printf("%d documents, ", n);
    Buf b                         = {0};
    Export e                      = {.ticket  = 1,
                                     .state   = EXPORT_DONE,
                                     .article = true,
                                     .title   = S("Title"),
                                     .byline  = S("By"),
                                     .text    = S("a [b](\1https://x.example/\2) [c](\1javascript:x\2)")};
    static const GridCell cells[] = {{S("a"), 0, 0, 1, 2, true, NULL},
                                     {S("=1"), 1, 0, 2, 1, false, NULL},
                                     {S("b"), 1, 1, 1, 1, false, NULL},
                                     {S("c"), 2, 1, 1, 1, false, NULL}};
    for (size_t i = 0; i < ARRAY_LEN(cells); i++)
        vec_push(&e.grid.v, cells[i]);
    e.grid.rows  = 3;
    e.grid.cols  = 2;
    e.grid.heads = 1;
    export_pack(&(Pack){.out = &b}, &e);
    n = 0;
    for (f64 end = cpu_ms() + most; cpu_ms() < end && !seed; n++)
        taken += one_answer(buf_str(&b));
    printf("%d answers, %d of them taken\n", n, taken);
    CHECK(seed || (taken > 0 && taken < n));
    vec_free(&e.grid.v);
    buf_free(&b);
    TEST_DONE();
}
