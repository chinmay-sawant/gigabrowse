#include "../tests/paint/paint_util.h"
#include "../tests/layout/wpt_test.c"

/**
 * Paint an SVG image for the shared layout runner; does nothing when it cannot be loaded.
 * @param p (Page*)
 * @param url (Str)
 * @param c (Canvas*)
 * @param dst (Rect)
 * @return (void)
 */
static void svg_picture(Page* p, Str url, Canvas* c, Rect dst) {
    struct PuSvg* v = pu_svg(p, url);
    if (v)
        svg_doc_paint(v->doc, c, dst);
}

/**
 * Give the layout runner SVG images before main runs.
 * @return (void)
 */
__attribute__((constructor)) static void svg_pictures(void) { pt_more_image = svg_picture; }
