#include "../../src/shell/webax_cocoa.c"
#include "../test.h"

/**
 * Make a list of items with a text of two letters each.
 * @param l (WebAx*)
 * @param nodes (const Node*) one for each
 * @param n (int)
 * @param step (int) take every step-th
 * @return (void)
 */
static void fill(WebAx* l, const Node* nodes, int n, int step) {
    for (int i = 0; i < n; i += step) {
        int end = (int)l->n + 1;
        vec_push(l, ((WebAxItem){.role  = WAX_TEXT,
                                 .node  = &nodes[i],
                                 .label = "",
                                 .value = "ab",
                                 .up    = -1,
                                 .end   = end,
                                 .at    = (u32)l->text.n,
                                 .n     = 2}));
        vec_push(&l->text, 'a');
        vec_push(&l->text, 'b');
        vec_push(&l->text, '\n');
    }
}

/**
 * Only the elements of what was not seen again go, however many they are.
 * @return (void)
 */
static void test_elements(void) {
    enum { MANY = 6000 };

    static Node nodes[MANY];
    void* pool = objc_autoreleasePoolPush();
    WebTree* t = web_tree_new(NULL);
    fill(&t->l, nodes, MANY, 1);
    name_elements(t);
    CHECK(t->known.n == MANY && t->elems.n == MANY);
    id third = MSG(id, t->elems.p[3], "retain"), second = MSG(id, t->elems.p[2], "retain");
    id place = marker(t, t->l.p[3].at + 1), lost = marker(t, t->l.p[2].at);
    id both = marker_range(t, t->l.p[6].at, t->l.p[3].at);
    u32 at, end;
    CHECK(place && marker_at(t, place, &at) && at == 10);
    webax_free(&t->l);
    fill(&t->l, nodes, MANY, 3);
    name_elements(t);
    CHECK(t->known.n == MANY / 3 && t->elems.p[1] == third);
    CHECK(ref_of(third)->i == 1 && !ref_of(second)->t);
    CHECK(marker_at(t, place, &at) && at == 4);
    CHECK(!marker_at(t, lost, &at) && !marker_at(t, ns("no marker"), &at));
    CHECK(range_at(t, both, &at, &end) && at == 3 && end == 6);
    CHECK_STR(str_c(MSG(const char*, text_of(t, at, end), "UTF8String")), S("ab\n"));
    CHECK(MSG(unsigned long, text_of(t, 90000, 1), "length") == 0);
    web_tree_free(t);
    CHECK(!ref_of(third)->t);
    MSG(void, third, "release");
    MSG(void, second, "release");
    objc_autoreleasePoolPop(pool);
}

/**
 * Two items of one node, as a long text gives, are two elements.
 * @return (void)
 */
static void test_twins(void) {
    static Node node;
    void* pool = objc_autoreleasePoolPush();
    WebTree* t = web_tree_new(NULL);
    fill(&t->l, &node, 1, 1);
    fill(&t->l, &node, 1, 1);
    name_elements(t);
    CHECK(t->elems.n == 2 && t->elems.p[0] != t->elems.p[1]);
    id q = MSG(id, CLS("NSDictionary"), "dictionaryWithObject:forKey:", ns("AXStaticTextSearchKey"),
               ns("AXSearchKey"));
    CHECK(MSG(unsigned long, search(t, q, -1), "count") == 2);
    CHECK(!search(t, ns("no dictionary"), -1));
    u32 at;
    CHECK(marker_at(t, marker(t, 1), &at) && at == 1);
    CHECK(marker_at(t, marker(t, 4), &at) && at == 4);
    id place[2] = {ns("1"), ns("2")};
    id words    = MSG(id, CLS("NSArray"), "arrayWithObjects:count:", (const id*)place, 2UL);
    CHECK(!cell_at(t, 0, words));
    CHECK(!wants_places(S("AXPosition")) && !wants_places(S("AXSelectedChildren")));
    CHECK(wants_places(S("AXSelectedTextRange")) && wants_places(S("AXTextMarkerForPosition")));
    web_tree_free(t);
    objc_autoreleasePoolPop(pool);
}

/**
 * Test the elements of pages.
 * @return (int)
 */
int main(void) {
    web_item_class();
    test_elements();
    test_twins();
    TEST_DONE();
}
