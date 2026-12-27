#include "page.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SLOW 20
#endif
#endif
#ifndef SLOW
#define SLOW 1
#endif
typedef struct Times {
    f64 full, one, noop;
} Times;

/**
 * Time a full layout, one after changing a text, and one with nothing to do.
 * @param p (Page*)
 * @param change (Node*)
 * @return (Times)
 */
static Times measure(Page* p, Node* change) {
    Times t = {.full = INFINITY};
    for (int i = 0; i < 3; i++) {
        layout_free(p->l);
        p->l = layout_new(
            p->doc, p->se, p->fs,
            &(LayoutHooks){.ud = p, .replaced = page_replaced, .control_text = page_control_text});
        layout_set_viewport(p->l, p->vw, p->vh, p->scrollbars);
        f64 a = cpu_ms();
        layout_update(p->l);
        t.full = MIN(t.full, cpu_ms() - a);
    }
    f64 a = cpu_ms();
    layout_update(p->l);
    t.noop = cpu_ms() - a;
    if (change) {
        text_set(as_text(change), S("changed text"));
        a = cpu_ms();
        layout_update(p->l);
        t.one = cpu_ms() - a;
    }
    return t;
}

/**
 * Count a full layout as passed when it took under limit ms; TIMES prints all.
 * @param what (const char*)
 * @param t (Times)
 * @param limit (f64)
 * @return (void)
 */
static void show(const char* what, Times t, f64 limit) {
    bool ok = t.full < limit * SLOW;
    if (!ok || getenv("TIMES"))
        fprintf(stderr, "%s%-34s full %8.2f ms  one text %7.2f ms  nothing %6.3f ms\n",
                ok ? "" : "FAIL ", what, t.full, t.one, t.noop);
    if (ok)
        t_pass_++;
    else
        t_fail_++;
}

/**
 * `depth` elements, each in the one before. The parser would not nest like that; scripts can.
 * @param name (const char*)
 * @param style (const char*)
 * @param depth (int)
 * @param limit (f64)
 * @return (void)
 */
static void nest(const char* name, const char* style, int depth, f64 limit) {
    Page* p       = page_html("<!DOCTYPE html><style>body{font:20px/20px Ahem}</style><body>");
    Node* at      = &doc_body(p->doc)->n;
    Element* last = NULL;
    Element* top  = NULL;
    for (int i = 0; i < depth; i++) {
        Element* e = el_new(p->doc, NS_HTML, T_div);
        el_set(e, atom(S("style")), str_c(style));
        if (last) {
            if (i % 7 == 0)
                node_append(&last->n, text_new(p->doc, S("X X")));
            node_append(&last->n, &e->n);
        } else
            top = e;
        last = e;
    }
    node_append(&last->n, text_new(p->doc, S("deep")));
    node_append(at, &top->n);
    page_update(p);
    show(name, measure(p, last->n.first), limit);
    page_free(p);
}

/**
 * Time the layout of a page with n copies of a piece after head.
 * @param name (const char*)
 * @param head (const char*)
 * @param piece (const char*)
 * @param n (int)
 * @param limit (f64)
 * @return (void)
 */
static void repeat(const char* name, const char* head, const char* piece, int n, f64 limit) {
    Buf b = {0};
    buf_puts(&b, S("<!DOCTYPE html><style>body{font:20px/20px Ahem}</style>"));
    buf_puts(&b, str_c(head));
    for (int i = 0; i < n; i++)
        buf_puts(&b, str_c(piece));
    Page* p = page_open(buf_str(&b), ".", false, 800, 600, false);
    show(name, measure(p, NULL), limit);
    buf_free(&b);
    page_free(p);
}

/**
 * An article page with navigation, floats, lists, forms, inline markup: ten thousand elements.
 * @return (void)
 */
static void article(void) {
    Buf b = {0};
    buf_puts(
        &b,
        S("<!DOCTYPE html><style>body{font:16px/1.4 sans-serif;margin:8px}.nav "
          "li{display:inline-block;padding:2px 8px}.card{float:left;width:30%;margin:1%;border:1px "
          "solid;padding:8px;box-sizing:border-box}"
          ".row{overflow:hidden}h2{margin:1em 0 .5em}.tag{position:relative;top:1px;padding:0 "
          "4px;border:1px "
          "solid}.badge{position:absolute;right:4px;top:4px}.box{position:relative}p{text-align:"
          "justify}</style><ul class=nav>"));
    for (int i = 0; i < 20; i++)
        buf_puts(&b, S("<li><a href=#>Item</a>"));
    buf_puts(&b, S("</ul>"));
    int id = 0;
    for (int i = 0; i < 170; i++) {
        buf_printf(&b,
                   "<h2>Section <em>%d</em></h2><p id=p%d>Some <b>bold</b> words, <i>italic <a "
                   "href=#>links</a></i> and enough plain text to wrap over the width of the page "
                   "at least twice, which most paragraphs do.</p>"
                   "<ol><li>One<li>Two <code>x</code><li>Three</ol><div class=row>",
                   i, id++);
        for (int k = 0; k < 3; k++)
            buf_puts(&b,
                     S("<div class='card box'><h3>Title</h3><p>Short text in a card with <span "
                       "class=tag>tag</span> <span class=tag>two</span> and more words.</p><span "
                       "class=badge>9</span><div><span>a</span> <span>b</span></div></div>"));
        buf_puts(&b, S("</div><blockquote><p>Quoted <q>text</q> here.</p></blockquote><div><input "
                       "value=x> <button>Go</button></div>"));
        for (int k = 0; k < 14; k++)
            buf_puts(&b, S("<div><span>Label</span> value</div>"));
    }
    Page* p = page_open(buf_str(&b), ".", false, 1280, 800, false);
    int n   = 0;
    for (Node* q = &p->doc->n; q; q = node_next(q, &p->doc->n))
        n += is_el(q);
    Times t = measure(p, page_id(p, "p80")->n.first);
    printf("article page, %d elements: full layout %.1f ms, one text changed %.2f ms, nothing "
           "changed %.3f ms\n",
           n, t.full, t.one, t.noop);
    CHECK(n >= 10000);
    CHECK(t.full < 200 * SLOW);
    buf_free(&b);
    page_free(p);
}

/**
 * Time layouts of deeply nested boxes and of long flat pages.
 * @return (int)
 */
int main(void) {
    nest("nested blocks", "", 20000, 500);
    nest("nested inlines", "display:inline", 20000, 500);
    nest("nested inline-blocks", "display:inline-block", 20000, 500);
    nest("nested floats", "float:left", 20000, 500);
    nest("nested fit-content", "width:fit-content;padding:1px", 20000, 500);
    nest("nested flow roots", "display:flow-root;margin:1px", 20000, 500);
    nest("nested abspos", "position:absolute", 20000, 500);
    nest("nested table cells", "display:table-cell", 20000, 500);
    nest("nested tables", "display:table", 20000, 500);
    nest("nested flex", "display:flex", 20000, 500);
    nest("nested grid", "display:grid", 20000, 500);
    nest("nested contents", "display:contents", 20000, 500);
    nest("nested scrollers", "overflow:auto;height:90%", 20000, 500);
    nest("nested clamp", "display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2",
         20000, 500);
    nest("nested percent heights", "height:50%;min-height:10%", 20000, 500);
    nest("nested ratio", "aspect-ratio:1;min-height:min-content;width:min-content", 20000, 500);
    nest("nested floats among blocks", "float:left;clear:left;margin:-1px;width:99%", 20000, 500);
    repeat("floats", "<body>", "<div style='float:left;width:37px;height:11px'></div>", 20000,
           1500);
    repeat("floats of all heights", "<body>",
           "<div style='float:left;width:37px;height:11px'></div><div "
           "style='float:right;width:51px;height:70px'></div><div "
           "style='float:left;width:10px;height:200px'></div>",
           7000, 1500);
    repeat("text beside floats", "<body>",
           "<div style='float:left;width:37px;height:91px'></div>XXX XX XX ", 10000, 1500);
    repeat("floats that never fit", "<body><div style='width:10px'>",
           "<div style='float:left;width:37px;height:11px'></div>X", 10000, 1500);
    repeat("inline blocks", "<body>", "<b style='display:inline-block;width:9px;height:9px'></b> ",
           20000, 1500);
    repeat("spans", "<body>", "<span>X</span>", 30000, 1500);
    repeat("line breaks", "<body>", "X<br>", 30000, 1500);
    repeat("one long word", "<body>", "XXXXXXXXXXXXXXXX", 30000, 2500);
    repeat("breaking a long word", "<body style='word-break:break-all'>", "XXXXXXXXXXXXXXXX", 20000,
           2500);
    repeat("long text", "<body>", "X XXX XX XXXXX X ", 30000, 2500);
    repeat("spaces", "<body><pre>", "                ", 30000, 2500);
    repeat("bidi", "<body>", "X \xD7\x90\xD7\x91 1,2 (\xD7\x92) ", 10000, 2500);
    repeat("bidi isolates", "<body>", "<bdi>\xD7\x90</bdi> ", 10000, 2500);
    repeat("abspos", "<body>", "<i style='position:absolute;left:1px'>X</i>", 20000, 1500);
    repeat("counters", "<body>", "<ol><li><ol><li>X</ol></ol>", 6000, 2500);
    repeat("reversed lists", "<body>", "<ol reversed><li>X", 200, 1500);
    repeat("list items", "<body><ol>", "<li>X", 20000, 1500);
    repeat("vertical blocks", "<body>",
           "<div style='writing-mode:vertical-rl'>X<div "
           "style='writing-mode:horizontal-tb'>X</div></div>",
           5000, 1500);
    repeat("balanced paragraphs", "<body style='text-wrap:balance'>",
           "<p>X XXX XX XXXXX X X XXX XX XXXXX X X XXX XX XXXXX X X XXX XX XXXXX X", 3000, 2500);
    repeat("collapsing margins", "<body>",
           "<div style='margin:1px'><div style='margin:2px'></div></div>", 10000, 1500);
    repeat("first lines", "<style>p::first-line{color:red}</style><body>", "<p><b>X</b> <i>X X</i>",
           5000, 1500);
    repeat("different vertical styles", "<body style='writing-mode:vertical-rl'>",
           "<div style='width:1px'>X</div>", 10000, 1500);
    repeat("sticky", "<body>", "<div style='position:sticky;top:0'>X</div>", 10000, 1500);
    article();
    TEST_DONE();
}
