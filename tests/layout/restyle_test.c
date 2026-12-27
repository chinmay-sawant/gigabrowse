#include "page.h"

/**
 * Count the text pieces of a box that have a style of their own.
 * @param b (Box*)
 * @return (int)
 */
static int foreign(Box* b) {
    int n = 0;
    for (int i = 0; i < b->nfrags; i++)
        n += b->frags[i].cs != NULL;
    return n;
}

/**
 * Check that color changes reach the text of inline content that is laid out again.
 * @return (int)
 */
int main(void) {
    Page* p = page_html(
        "<!DOCTYPE html><style>#f::first-line { font-weight: bold }</style><div id=w><p id=p>one "
        "<span id=s>two <b>three</b></span> four</p><p id=f>one <span id=t>two</span></p></div>");
    Element *w = page_id(p, "w"), *s = page_id(p, "s"), *t = page_id(p, "t");
    el_set(s, atom(S("style")), S("color: red"));
    el_set(t, atom(S("style")), S("color: red"));
    page_update(p);
    el_set(w, atom(S("style")), S("width: 300px"));
    page_update(p);
    Box *b = box_of(&page_id(p, "p")->n), *f = box_of(&page_id(p, "f")->n);
    CHECK(b && b->nfrags > 0);
    CHECK(foreign(b) == 0);
    bool red = false;
    for (int i = 0; f && i < f->nfrags; i++)
        if (f->frags[i].cs && f->frags[i].box->node == t->n.first)
            red = !memcmp(&f->frags[i].cs->color, &((ComputedStyle*)t->style)->color,
                          sizeof f->frags[i].cs->color);
    CHECK(red);
    page_free(p);
    TEST_DONE();
}
