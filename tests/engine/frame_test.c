#include "input_page.h"

/**
 * What the load event changes is drawn at once: a step that ran the event ends with the frame that
 * was asked for in it, however short ago the one before was.
 * @return (void)
 */
static void t_after_load(void) {
    bool drawn = false, waited = false;
    load("<p>before</p>");
    page_load_html(P,
                   S("<!DOCTYPE html><p>text</p><script>self.seen = 'parsed';"
                     "addEventListener('load', () => { seen = 'loaded';"
                     "requestAnimationFrame(() => seen = 'drawn'); })</script>"),
                   S("http://example.test/dir/"));
    for (const f64 end = now_ms() + 10000; !drawn && now_ms() < end;) {
        page_step(P, 0);
        const Str seen = js("self.seen");
        waited |= str_eq(seen, S("loaded"));
        drawn = str_eq(seen, S("drawn"));
    }
    CHECK(drawn);
    CHECK(!waited);
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    setup();
    for (int i = 0; i < 5; i++)
        t_after_load();
    teardown();
    TEST_DONE();
}
