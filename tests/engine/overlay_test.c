#include "input_page.h"

#define COVER                                                                                      \
    "<style>body{margin:0}#c{position:absolute;inset:0;z-index:9;background:lime}"                 \
    "#d{inset:0;margin:0;border:0;padding:0;width:50px;height:50px;background:red}"                \
    "#d::backdrop{background:none}</style>"

/**
 * Paint the page and return the colour at 10, 10 as 0xRRGGBB.
 * @return (u32)
 */
static u32 shown(void) {
    page_update_rendering(P);
    Surface* s = surface_new(800, 600);
    page_paint(P, s);
    const u32 c = s->px[10 * s->stride + 10] & 0xFFFFFF;
    surface_free(s);
    return c;
}

/**
 * Check a dialog that goes slowly and one that goes at once.
 * @return (void)
 */
static void t_dialog(void) {
    load(COVER "<dialog id=d>x</dialog><div id=c></div>");
    JS("getComputedStyle($('d')).overlay", "none");
    js("$('d').showModal()");
    CHECK(shown() == 0xFF0000);
    JS("getComputedStyle($('d')).overlay", "auto");
    js("$('d').style.transition = 'overlay 30s allow-discrete, display 30s allow-discrete'");
    page_run(P, 50);
    js("$('d').close()");
    page_run(P, 50);
    CHECK(shown() == 0xFF0000);
    JS("getComputedStyle($('d')).overlay + getComputedStyle($('d')).position", "autofixed");
    js("document.getAnimations().forEach(a => a.finish())");
    page_run(P, 50);
    CHECK(shown() == 0x00FF00);
    JS("getComputedStyle($('d')).overlay + getComputedStyle($('d')).display", "nonenone");
    js("$('d').style.transition = '', $('d').showModal()");
    CHECK(shown() == 0xFF0000);
    js("$('d').close()");
    CHECK(shown() == 0x00FF00);
}

/**
 * Check that a page cannot put an element there by itself, and a popover that stays visible.
 * @return (void)
 */
static void t_rules(void) {
    load(COVER "<div id=d popover style='display:block;overlay:auto !important'></div><div id=c>"
               "</div>");
    JS("getComputedStyle($('d')).overlay", "none");
    CHECK(shown() == 0x00FF00);
    js("$('d').showPopover()");
    CHECK(shown() == 0xFF0000);
    js("$('d').hidePopover()");
    CHECK(shown() == 0x00FF00);
}

/**
 * Test the overlay property.
 * @return (int)
 */
int main(void) {
    setup();
    t_dialog();
    t_rules();
    teardown();
    TEST_DONE();
}
