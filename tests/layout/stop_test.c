#include "page.h"

typedef struct Stopper {
    int asked, last;
} Stopper;

/**
 * Say stop at the question that is the last one (LayoutHooks poll).
 * @param ud (void*)
 * @return (bool)
 */
static bool stop_at(void* ud) {
    Stopper* s = ud;
    return ++s->asked >= s->last;
}

/**
 * Lay a page out anew and stop at a question; false when it was done before that.
 * @param p (Page*)
 * @param at (int)
 * @return (bool)
 */
static bool stopped_at(Page* p, int at) {
    Stopper s = {0, at};
    layout_free(p->l);
    p->l = layout_new(
        p->doc, p->se, p->fs,
        &(LayoutHooks){.ud = p, .replaced = page_replaced, .control_text = page_control_text});
    layout_set_viewport(p->l, p->vw, p->vh, false);
    layout_set_poll(p->l, stop_at, &s);
    layout_update(p->l);
    if (!layout_stopped(p->l))
        return false;
    CHECK(s.asked == at);
    CHECK(!layout_root(p->l));
    Element* e = el_new(p->doc, NS_HTML, T_div);
    node_append(&doc_body(p->doc)->n, &e->n);
    CHECK(!layout_update(p->l) && !layout_root(p->l));
    node_remove(&e->n);
    CHECK(s.asked == at);
    return true;
}

/**
 * Stop a page made of n equal pieces at every question, or at some spread over all of them.
 * @param name (const char*)
 * @param piece (const char*)
 * @param n (int)
 * @return (void)
 */
static void stops(const char* name, const char* piece, int n) {
    Buf b = {0};
    buf_puts(&b, S("<!DOCTYPE html><style>body{font:20px/20px Ahem}</style>"));
    for (int i = 0; i < n; i++)
        buf_puts(&b, str_c(piece));
    Page* p = page_open(buf_str(&b), ".", false, 800, 600, false);
    int at  = 1;
    while (at < 100000 && stopped_at(p, at))
        at += 1 + at / 8;
    if (at < 2)
        fprintf(stderr, "%s: the layout never asked\n", name);
    CHECK(at > 1);
    layout_set_poll(p->l, NULL, NULL);
    CHECK(layout_root(p->l) != NULL);
    buf_free(&b);
    page_free(p);
}

/**
 * Stop pages of every kind of layout.
 * @return (int)
 */
int main(void) {
    stops("blocks", "<div><p>Some words <b>and more</b></p></div>", 100);
    stops("floats", "<div><i style=float:left;width:30px>a</i>X X X X<p style=clear:left>b</div>",
          100);
    stops("inline blocks", "<span style=display:inline-block><p>X</p> X</span> ", 100);
    stops("tables", "<table><tr><td>a<td rowspan=2>b<tr><td><p>c</table>", 60);
    stops("one table", "<table><caption>x</caption><tr><td><table><tr><td>a</table><td>b", 60);
    stops("flex", "<div style=display:flex;flex-wrap:wrap><p>a</p><p style=flex:1>b</p></div>", 80);
    stops("grid",
          "<div style='display:grid;grid:auto auto/1fr auto'><p>a</p><p>b</p><p>c</p></div>", 80);
    stops("columns", "<div style='columns:3;height:60px'><p>X X X<p>X X X<p>X X X</div>", 60);
    stops("positioned",
          "<div style=position:relative><p style='position:absolute;right:0'>a</p>"
          "<p style='position:fixed;bottom:0'>b</p><p style=position:sticky;top:0>c</p></div>",
          60);
    stops("sizes by content",
          "<div style='width:fit-content;float:right'><div style=width:min-content><p>X X</div>"
          "</div><fieldset><legend>l</legend><button>x</button><input value=y></fieldset>",
          60);
    stops("lists and rubies",
          "<ol><li>a<li style=list-style-position:inside>b</ol><ruby>a<rt>b</rt></ruby>", 60);
    stops("upright", "<div style='writing-mode:vertical-rl'><p>X X</p><div>b</div></div>", 80);
    stops("nested", "<div style='padding:1px;display:flow-root'>", 200);
    TEST_DONE();
}
