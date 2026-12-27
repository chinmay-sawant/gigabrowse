#include "../test.h"
#include "paint.h"
#include <math.h>
#define NS "xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink'"

/**
 * Paint an SVG body in a 100 by 100 drawing on white; the caller frees the surface.
 * @param body (const char*)
 * @return (Surface*)
 */
static Surface* draw(const char* body) {
    Buf b = {0};
    buf_puts(&b, S("<svg " NS " width='100' height='100'>"));
    buf_puts(&b, str_c(body));
    buf_puts(&b, S("</svg>"));
    Surface* s = surface_new(100, 100);
    Canvas* c  = canvas_new(s);
    canvas_clear(c, (Color){1, 1, 1, 1});
    SvgDoc* d = svg_doc_new(buf_str(&b), (Str){0});
    if (d)
        svg_doc_paint(d, c, (Rect){0, 0, 100, 100});
    svg_doc_free(d);
    canvas_free(c);
    buf_free(&b);
    return s;
}

/**
 * Return the color of a pixel without alpha.
 * @param s (const Surface*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 at(const Surface* s, int x, int y) {
    return s->px[(size_t)y * (size_t)s->stride + (size_t)x] & 0xFFFFFF;
}

/**
 * Tell whether all channels of two colors differ by at most tol.
 * @param a (u32)
 * @param b (u32)
 * @param tol (int)
 * @return (bool)
 */
static bool near(u32 a, u32 b, int tol) {
    for (int k = 0; k < 24; k += 8)
        if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > tol)
            return false;
    return true;
}

typedef struct Want {
    int x, y;
    u32 rgb;
    int tol;
} Want;

/**
 * Check pixel colors of a drawing; a tolerance of 0 means 1.
 * @param line (int)
 * @param body (const char*)
 * @param w (const Want*)
 * @param n (int)
 * @return (void)
 */
static void pixels(int line, const char* body, const Want* w, int n) {
    Surface* s = draw(body);
    for (int i = 0; i < n; i++) {
        u32 p = at(s, w[i].x, w[i].y);
        if (near(p, w[i].rgb, w[i].tol ? w[i].tol : 1))
            t_pass_++;
        else {
            t_fail_++;
            fprintf(stderr, "FAIL %s:%d: (%d,%d) is %06x, want %06x\n", __FILE__, line, w[i].x,
                    w[i].y, p, w[i].rgb);
        }
    }
    surface_free(s);
}

#define PX(body, ...)                                                                              \
    pixels(__LINE__, body, (Want[]){__VA_ARGS__},                                                  \
           (int)(sizeof((Want[]){__VA_ARGS__}) / sizeof(Want)))
#define SAME(a, b)                                                                                 \
    do {                                                                                           \
        Surface *p_ = draw(a), *q_ = draw(b);                                                      \
        int bad_ = 0;                                                                              \
        for (int y_ = 0; y_ < 100; y_++)                                                           \
            for (int x_ = 0; x_ < 100; x_++)                                                       \
                bad_ += !near(at(p_, x_, y_), at(q_, x_, y_), 2);                                  \
        CHECK(bad_ == 0);                                                                          \
        surface_free(p_);                                                                          \
        surface_free(q_);                                                                          \
    } while (0)

enum {
    WHITE = 0xFFFFFF,
    RED   = 0xFF0000,
    GREEN = 0x008000,
    BLUE  = 0x0000FF,
    LIME  = 0x00FF00,
    BLACK = 0
};

#define BOX "<rect width='100' height='100' "

/**
 * Check basic shapes, path data and geometry from CSS.
 * @return (void)
 */
static void test_shapes(void) {
    PX("<rect x='10' y='10' width='50' height='20' fill='red'/>", {10, 10, RED, 0},
       {59, 29, RED, 0}, {9, 10, WHITE, 0}, {60, 20, WHITE, 0}, {10, 30, WHITE, 0});
    PX("<rect width='40' height='40' rx='20' fill='red'/>", {1, 1, WHITE, 0}, {20, 1, RED, 0},
       {38, 38, WHITE, 0});
    PX("<circle cx='50' cy='50' r='20' fill='red'/><ellipse cx='50%' cy='90' rx='30' ry='5' "
       "fill='blue'/>",
       {50, 32, RED, 0}, {33, 33, WHITE, 0}, {25, 90, BLUE, 0});
    PX("<ellipse cx='50' cy='50' rx='20' fill='red'/>", {50, 32, RED, 0});
    PX("<polygon points='0,0 100,0 0,100' fill='red'/><polyline points='100,100 60,100 100,60 x' "
       "fill='blue'/>",
       {10, 10, RED, 0}, {95, 90, BLUE, 0}, {50, 60, WHITE, 0});
    PX("<path d='M10 10h30v30h-30z M20 20v10h10v-10z' fill='red' fill-rule='evenodd'/>",
       {12, 12, RED, 0}, {25, 25, WHITE, 0});
    PX("<path d='M10 10H50V50 H 10 L oops' fill='red'/>", {30, 20, RED, 0});
    PX("<style>rect{x:20px;width:calc(50% - "
       "10px);height:3em;font-size:10px;fill:lime}path{d:path('M0 "
       "50h20v20h-20z')}</style><rect/><path fill='red'/>",
       {21, 1, LIME, 0}, {59, 29, LIME, 0}, {61, 5, WHITE, 0}, {10, 60, RED, 0});
    PX("<rect width='-5' height='10'/><circle r='0' cx='50' cy='50' stroke='red' "
       "stroke-width='20'/>",
       {0, 0, WHITE, 0}, {50, 50, WHITE, 0});
}

/**
 * Check dashes, caps, non-scaling strokes and paint order.
 * @return (void)
 */
static void test_strokes(void) {
    PX("<path d='M10 50h80' stroke='red' stroke-width='10' stroke-dasharray='20 10'/>",
       {15, 50, RED, 0}, {35, 50, WHITE, 0}, {45, 50, RED, 0});
    PX("<path d='M10 50h80' stroke='red' stroke-width='10' stroke-dasharray='20 10' "
       "stroke-dashoffset='20'/>",
       {15, 50, WHITE, 0}, {25, 50, RED, 0});
    PX("<path d='M0 50h100' pathLength='10' stroke='red' stroke-width='10' stroke-dasharray='5'/>",
       {25, 50, RED, 0}, {75, 50, WHITE, 0});
    PX("<path d='M20 50h60' stroke='red' stroke-width='20' stroke-linecap='square'/>",
       {12, 50, RED, 0}, {88, 42, RED, 0});
    PX("<g transform='scale(10 1)'><path d='M5 20v60' stroke='red' stroke-width='4' "
       "vector-effect='non-scaling-stroke'/></g>",
       {50, 50, RED, 0}, {55, 50, WHITE, 0});
    PX("<rect x='20' y='20' width='60' height='60' fill='red' stroke='blue' stroke-width='20' "
       "paint-order='stroke'/>",
       {25, 50, RED, 0}, {15, 50, BLUE, 0});
    PX("<rect x='20' y='20' width='60' height='60' fill='red' stroke='blue' stroke-width='20'/>",
       {25, 50, BLUE, 0}, {50, 50, RED, 0});
}

/**
 * Check shape-rendering: crispEdges.
 * @return (void)
 */
static void test_crisp(void) {
    PX("<path shape-rendering='crispEdges' d='M0 20h100' stroke='#000'/><path d='M0 40h100' "
       "stroke='#000'/>",
       {50, 19, WHITE, 0}, {50, 20, BLACK, 0}, {50, 21, WHITE, 0}, {50, 39, 0x7F7F7F, 2},
       {50, 40, 0x7F7F7F, 2});
    PX("<g shape-rendering='crispEdges' transform='scale(1.7)'><path d='M0 0h7v7h-7zM7 "
       "0h7v7h-7z'/><path d='M0 7h14v7h-14z' fill='red'/></g>",
       {11, 5, BLACK, 0}, {12, 5, BLACK, 0}, {5, 11, BLACK, 0}, {5, 12, RED, 0});
    PX("<g shape-rendering='crispEdges'><circle cx='50' cy='50' r='20' fill='red'/><rect x='10.1' "
       "width='.3' height='100' fill='red'/></g>",
       {50, 50, RED, 0}, {10, 50, 0xFFB2B2, 3});
}

/**
 * Check use, symbol, nested svg, switch, transforms and visibility.
 * @return (void)
 */
static void test_structure(void) {
    PX("<defs><rect id='r' width='20' height='20'/></defs><use href='#r' x='10' y='10' "
       "fill='red'/><use xlink:href='#r' transform='translate(50 50)' fill='blue'/>",
       {15, 15, RED, 0}, {55, 55, BLUE, 0}, {5, 5, WHITE, 0});
    PX("<style>#a rect{fill:red} .k{fill:blue}</style><defs><g id='a'><rect width='20' "
       "height='20'/><rect class='k' x='30' width='20' height='20' "
       "style='fill:inherit'/></g></defs><use href='#a' y='40' fill='lime'/>",
       {10, 50, RED, 0}, {40, 50, LIME, 0});
    PX("<symbol id='s' viewBox='0 0 10 10'><rect width='10' height='10' fill='currentColor'/><rect "
       "x='10' width='90' height='10' fill='red'/></symbol><use href='#s' width='50' height='50' "
       "x='25' y='25' color='blue'/>",
       {26, 26, BLUE, 0}, {74, 74, BLUE, 0}, {80, 50, WHITE, 0}, {5, 5, WHITE, 0});
    PX("<svg x='20' y='20' width='40' height='20' viewBox='0 0 10 10' "
       "preserveAspectRatio='xMaxYMin'><rect width='10' height='10' fill='red'/></svg>",
       {42, 22, RED, 0}, {30, 30, WHITE, 0}, {58, 38, RED, 0});
    PX("<svg width='50' height='20' viewBox='0 0 10 10' preserveAspectRatio='xMidYMid slice'><rect "
       "y='3' width='10' height='4' fill='red'/></svg>",
       {25, 1, RED, 0}, {25, 18, RED, 0}, {25, 25, WHITE, 0});
    PX("<switch><rect systemLanguage='xx' width='100' height='100' fill='red'/><rect width='100' "
       "height='100' fill='lime'/><rect width='100' height='100' fill='red'/></switch>",
       {50, 50, LIME, 0});
    PX("<g transform='translate(50,50) rotate(45) scale(2)'><rect x='-10' y='-10' width='20' "
       "height='20' fill='red'/></g>",
       {50, 24, RED, 0}, {32, 32, WHITE, 0});
    PX("<g transform='translate(50)' style='transform:translate(0,50px)'><rect width='20' "
       "height='20' fill='red'/></g>",
       {10, 60, RED, 0}, {60, 10, WHITE, 0});
    PX("<g transform='translate(50) nonsense'><rect width='20' height='20' fill='red'/></g>",
       {10, 10, RED, 0});
    PX("<rect width='20' height='20' x='40' y='40' fill='red' "
       "style='transform-box:fill-box;transform-origin:center;transform:scale(2)'/>",
       {31, 31, RED, 0}, {69, 69, RED, 0}, {28, 50, WHITE, 0});
    PX("<rect width='50' height='100' fill='red' display='none'/><g visibility='hidden'><rect "
       "width='50' height='100' fill='red'/><rect x='50' width='50' height='100' fill='lime' "
       "visibility='visible'/></g>",
       {20, 20, WHITE, 0}, {70, 20, LIME, 0});
}

/**
 * Check gradients, patterns, markers and fallback colors.
 * @return (void)
 */
static void test_paint(void) {
#define GRAD                                                                                       \
    "<linearGradient id='g'><stop stop-color='#000'/><stop offset='1' "                            \
    "stop-color='#fff'/></linearGradient>"
    PX(GRAD BOX "fill='url(#g)'/>", {0, 50, 0x010101, 2}, {50, 50, 0x808080, 3},
       {99, 50, 0xFEFEFE, 2});
    PX(GRAD "<linearGradient id='h' xlink:href='#g' gradientUnits='userSpaceOnUse' x1='0' x2='50' "
            "spreadMethod='reflect'/>" BOX "fill='url(#h)'/>",
       {50, 50, 0xFDFDFD, 4}, {75, 50, 0x808080, 4}, {99, 50, 0x030303, 5});
    PX(GRAD "<linearGradient id='h' href='#g' x2='.5' spreadMethod='repeat'/>" BOX
            "fill='url(#h)'/>",
       {25, 50, 0x808080, 4}, {75, 50, 0x808080, 4}, {52, 50, 0x0A0A0A, 8});
    PX("<radialGradient id='g' gradientUnits='userSpaceOnUse' cx='50' cy='50' r='40'><stop "
       "offset='.5' stop-color='red'/><stop offset='.5' stop-color='blue'/></radialGradient>" BOX
       "fill='url(#g)'/>",
       {50, 50, RED, 0}, {50, 65, RED, 0}, {50, 75, BLUE, 0}, {2, 2, BLUE, 0});
    PX("<linearGradient id='g'><stop stop-color='red' stop-opacity='0'/><stop offset='1' "
       "stop-color='blue'/></linearGradient>" BOX "fill='url(#g)'/>",
       {50, 50, 0xBF7FBF, 5});
    PX("<rect width='50' height='100' fill='url(#nope) lime'/><rect x='50' width='50' height='100' "
       "fill='url(#nope)'/>",
       {20, 20, LIME, 0}, {70, 20, WHITE, 0});
    PX("<pattern id='p' width='20' height='20' patternUnits='userSpaceOnUse'><rect width='10' "
       "height='20' fill='red'/></pattern>" BOX "fill='url(#p)'/>",
       {5, 50, RED, 0}, {15, 50, WHITE, 0}, {45, 50, RED, 0}, {95, 5, WHITE, 0});
    PX("<pattern id='p' width='.5' height='.5' viewBox='0 0 2 1' preserveAspectRatio='none'><rect "
       "width='1' height='1' fill='red'/></pattern>" BOX "fill='url(#p)'/>",
       {10, 50, RED, 0}, {40, 50, WHITE, 0}, {60, 50, RED, 0});
    PX("<pattern id='p' width='1' height='1'><rect width='50' height='50' "
       "fill='red'/></pattern><pattern id='q' href='#p' patternTransform='translate(50)'/>" BOX
       "fill='url(#q)'/>",
       {75, 25, RED, 0}, {25, 25, WHITE, 0}, {75, 75, WHITE, 0});
    PX("<marker id='m' markerWidth='2' markerHeight='2' refX='1' refY='1' "
       "markerUnits='strokeWidth'><rect width='2' height='2' fill='context-stroke'/></marker><path "
       "d='M20 20H80V80' fill='none' stroke='red' stroke-width='10' marker-end='url(#m)' "
       "marker-start='url(#m)'/>",
       {12, 12, RED, 0}, {28, 28, RED, 0}, {72, 88, RED, 0}, {88, 12, WHITE, 0});
    PX("<marker id='m' markerWidth='20' markerHeight='10' refY='5' orient='auto' "
       "markerUnits='userSpaceOnUse'><rect width='20' height='10' fill='blue'/></marker><path "
       "d='M50 20V60' stroke='red' marker-end='url(#m)'/>",
       {50, 70, BLUE, 0}, {53, 78, BLUE, 0}, {65, 60, WHITE, 0});
}

/**
 * Check opacity, blending, clip paths and masks.
 * @return (void)
 */
static void test_effects(void) {
    PX("<g opacity='.5'><rect width='60' height='60' fill='red'/><rect x='30' y='30' width='60' "
       "height='60' fill='blue'/></g>",
       {10, 10, 0xFF7F7F, 2}, {45, 45, 0x7F7FFF, 2});
    PX(BOX "fill='yellow'/>" BOX "fill='cyan' style='mix-blend-mode:multiply'/>",
       {50, 50, LIME, 0});
    PX(BOX "fill='yellow'/><g style='isolation:isolate'>" BOX
           "fill='cyan' style='mix-blend-mode:multiply'/></g>",
       {50, 50, 0x00FFFF, 0});
    PX("<clipPath id='c'><rect width='50' height='50'/><rect x='50' y='50' width='50' "
       "height='50'/></clipPath>" BOX "fill='red' clip-path='url(#c)'/>",
       {25, 25, RED, 0}, {75, 25, WHITE, 0}, {75, 75, RED, 0});
    PX("<clipPath id='c' clipPathUnits='objectBoundingBox'><rect width='.5' "
       "height='1'/></clipPath><rect x='20' width='60' height='60' fill='red' "
       "clip-path='url(#c)'/>",
       {30, 30, RED, 0}, {60, 30, WHITE, 0});
    PX("<rect id='r' width='150' height='150'/><clipPath id='b'><use "
       "href='#r'/></clipPath><clipPath id='a' clip-path='url(#b)'><use href='#r' "
       "transform='translate(50 50)'/></clipPath><rect width='100' height='100' fill='lime'/><rect "
       "width='100' height='100' fill='red' clip-path='url(#a)'/>",
       {25, 25, LIME, 0}, {75, 75, RED, 0});
    PX(BOX "fill='red' style='clip-path:circle(20px at 50px 50px)'/>", {50, 50, RED, 0},
       {50, 75, WHITE, 0});
    PX("<mask id='m'><rect width='50' height='100' fill='#fff'/><rect x='50' width='50' "
       "height='100' fill='#808080' opacity='.5'/></mask>" BOX "fill='black' mask='url(#m)'/>",
       {25, 25, BLACK, 0}, {75, 25, 0xBFBFBF, 3});
    PX("<mask id='m' style='mask-type:alpha'><rect width='50' height='100' fill='#000'/></mask>" BOX
       "fill='red' mask='url(#m)'/>",
       {25, 25, RED, 0}, {75, 25, WHITE, 0});
    PX("<mask id='m' x='.25' y='0' width='.5' height='1'>" BOX "fill='#fff'/></mask>" BOX
       "fill='red' mask='url(#m)'/>",
       {10, 50, WHITE, 0}, {50, 50, RED, 0}, {90, 50, WHITE, 0});
    PX(BOX "fill='red' style='mask-image:linear-gradient(to right,#000 50%,transparent 50%)'/>",
       {25, 25, RED, 0}, {75, 25, WHITE, 0});
    PX(BOX
       "fill='red' style='mask:linear-gradient(#000,#000) 0 0/50px 100px "
       "no-repeat,linear-gradient(#000,#000) 0 0/100px 50px no-repeat;mask-composite:exclude'/>",
       {25, 25, WHITE, 0}, {75, 25, RED, 0}, {25, 75, RED, 0}, {75, 75, WHITE, 0});
    PX("<mask id='m'><rect width='50' height='100' fill='#fff'/></mask>" BOX
       "fill='red' style='mask:url(#m),linear-gradient(#000 50%,transparent "
       "50%);mask-composite:intersect'/>",
       {25, 25, RED, 0}, {75, 25, WHITE, 0}, {25, 75, WHITE, 0});
    PX(BOX "fill='red' style=\"mask-image:url(&quot;data:image/svg+xml,%3Csvg "
           "xmlns='http://www.w3.org/2000/svg' width='20' height='20'%3E%3Crect width='10' "
           "height='20'/%3E%3C/svg%3E&quot;)\"/>",
       {5, 5, RED, 0}, {15, 5, WHITE, 0}, {45, 85, RED, 0});
}

/**
 * Check filter primitives, filter functions and references to missing filters.
 * @return (void)
 */
static void test_filters(void) {
#define FILTER(body)                                                                               \
    "<filter id='f' x='0' y='0' width='1' height='1' color-interpolation-filters='sRGB'>" body     \
    "</filter>"
#define FILTERED                                                                                   \
    "<g filter='url(#f)'><rect width='50' height='100' fill='red'/><rect x='50' width='50' "       \
    "height='100' fill='blue'/></g>"
    PX(FILTER("<feOffset dx='20'/>") FILTERED, {10, 50, WHITE, 0}, {30, 50, RED, 0},
       {60, 50, RED, 0}, {80, 50, BLUE, 0});
    PX(FILTER("<feGaussianBlur stdDeviation='10 0'/>") FILTERED, {50, 50, 0x7F0080, 12},
       {25, 50, 0xFD0002, 6}, {0, 50, 0xFF8080, 14});
    PX(FILTER("<feGaussianBlur stdDeviation='10' edgeMode='duplicate'/>") FILTERED, {0, 0, RED, 2},
       {99, 99, BLUE, 2});
    PX(FILTER("<feGaussianBlur stdDeviation='-3'/>") FILTERED, {49, 0, RED, 0}, {50, 99, BLUE, 0});
    PX(FILTER("<feColorMatrix values='0 0 1 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 1 0'/>") FILTERED,
       {25, 50, BLUE, 0}, {75, 50, RED, 0});
    PX(FILTER("<feColorMatrix type='saturate' values='0'/>") FILTERED, {25, 50, 0x363636, 2},
       {75, 50, 0x121212, 2});
    PX(FILTER(
           "<feFlood flood-color='lime' x='0' y='0' width='100%' height='50%' "
           "result='a'/><feMerge><feMergeNode in='SourceGraphic'/><feMergeNode in='a'/></feMerge>")
           FILTERED,
       {25, 25, LIME, 0}, {25, 75, RED, 0});
    PX(FILTER(
           "<feOffset dx='50' result='o'/><feComposite in='SourceGraphic' in2='o' operator='out'/>")
           FILTERED,
       {25, 25, RED, 0}, {75, 25, WHITE, 0});
    PX(FILTER("<feFlood flood-color='#808080' result='o'/><feComposite in='SourceGraphic' in2='o' "
              "operator='arithmetic' k1='0' k2='1' k3='1' k4='0'/>") FILTERED,
       {25, 25, 0xFF8080, 2}, {75, 25, 0x8080FF, 2});
    PX(FILTER("<feFlood flood-color='yellow' result='o'/><feBlend in='SourceGraphic' in2='o' "
              "mode='multiply'/>") FILTERED,
       {25, 25, RED, 0}, {75, 25, BLACK, 0});
    PX(FILTER("<feMorphology operator='erode' radius='5'/>") "<rect x='20' y='20' width='40' "
                                                             "height='40' fill='red' "
                                                             "filter='url(#f)'/>",
       {22, 40, WHITE, 0}, {26, 40, RED, 0}, {54, 40, RED, 0}, {57, 40, WHITE, 0});
    PX(FILTER("<feComponentTransfer><feFuncR type='table' tableValues='1 0'/><feFuncB "
              "type='linear' slope='.5' intercept='.25'/></feComponentTransfer>") FILTERED,
       {25, 25, 0x000040, 2}, {75, 25, 0xFF00BF, 2});
    PX(FILTER("<feConvolveMatrix order='3' kernelMatrix='0 0 0 0 0 1 0 0 0'/>") FILTERED,
       {50, 50, RED, 0}, {51, 50, BLUE, 0});
    PX(FILTER("<feFlood flood-color='red' x='0' y='0' width='10' height='10'/><feTile/>") FILTERED,
       {55, 55, RED, 0});
    PX(FILTER("<feFlood flood-color='#ff8080' result='o'/><feDisplacementMap in='SourceGraphic' "
              "in2='o' scale='40' xChannelSelector='R' yChannelSelector='G'/>") FILTERED,
       {25, 50, RED, 0}, {35, 50, BLUE, 0}, {85, 50, WHITE, 0});
    PX("<rect id='i' width='30' height='30' fill='lime'/>" FILTER(
           "<feImage href='#i'/>") "<rect x='50' y='50' width='50' height='50' filter='url(#f)' "
                                   "fill='red'/>",
       {75, 75, WHITE, 0}, {10, 10, LIME, 0});
    PX(FILTER("<feDiffuseLighting lighting-color='#ff0000' diffuseConstant='1'><feDistantLight "
              "elevation='90'/></feDiffuseLighting>") FILTERED,
       {50, 50, RED, 0});
    PX("<filter id='f'><feDropShadow dx='20' dy='20' stdDeviation='0' "
       "flood-color='blue'/></filter><rect x='20' y='20' width='40' height='40' fill='red' "
       "filter='url(#f)'/>",
       {40, 40, RED, 0}, {62, 62, BLUE, 0});
    PX("<filter id='f'><feOffset/></filter><rect x='20' y='20' width='40' height='40' "
       "fill='#6b8e23' filter='url(#f)'/>",
       {40, 40, 0x6B8E23, 3});
    PX("<filter id='f'/>" FILTERED "<rect width='20' height='20' filter='url(#none)'/>",
       {50, 50, WHITE, 0}, {10, 10, BLACK, 0});
    PX("<rect x='20' y='20' width='40' height='40' fill='red' style='filter:hue-rotate(0deg) "
       "drop-shadow(30px 0 0 blue)'/>",
       {40, 40, RED, 2}, {70, 40, BLUE, 2});
    Surface* s =
        draw(FILTER("<feTurbulence baseFrequency='.05' numOctaves='2' seed='3'/>") FILTERED);
    int kinds = 0;
    for (int x = 1; x < 100; x++)
        kinds += at(s, x, 50) != at(s, x - 1, 50);
    CHECK(kinds > 60);
    surface_free(s);
}

/**
 * Count the pixels in a rectangle that are not white.
 * @param s (const Surface*)
 * @param x0 (int)
 * @param y0 (int)
 * @param x1 (int)
 * @param y1 (int)
 * @return (int)
 */
static int ink(const Surface* s, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            n += at(s, x, y) != WHITE;
    return n;
}

/**
 * Check text anchors, positions, text on a path and white space.
 * @return (void)
 */
static void test_text(void) {
    Surface* s = draw(
        "<style>text{font:20px Helvetica}</style><text x='50' y='30'>HHH</text><text x='50' y='60' "
        "text-anchor='end'>HHH</text><text x='50' y='90' text-anchor='middle'>HHH</text>");
    CHECK(ink(s, 50, 10, 100, 35) > 100 && ink(s, 0, 10, 50, 35) == 0);
    CHECK(ink(s, 0, 40, 50, 65) > 100 && ink(s, 51, 40, 100, 65) == 0);
    CHECK(ink(s, 0, 70, 50, 95) > 50 && ink(s, 50, 70, 100, 95) > 50);
    surface_free(s);
    s = draw("<text y='50' font-size='20' font-family='Helvetica'><tspan x='0'>H</tspan><tspan "
             "x='60' dy='30'>H</tspan></text>");
    CHECK(ink(s, 0, 30, 30, 51) > 30 && ink(s, 60, 60, 90, 81) > 30 && ink(s, 60, 30, 90, 51) == 0);
    surface_free(s);
    s = draw("<path id='p' d='M50 0V100' fill='none'/><text font-size='20' "
             "font-family='Helvetica'><textPath href='#p' startOffset='50%'>HHH</textPath></text>");
    CHECK(ink(s, 48, 50, 70, 100) > 100 && ink(s, 0, 0, 100, 48) == 0);
    surface_free(s);
    SAME("<text x='10' y='50' font-size='20'>a<tspan>b</tspan> <!-- c -->\n  d</text>",
         "<text x='10' y='50' font-size='20'>ab d</text>");
    SAME("<text x='10' y='50' font-size='20' text-decoration='underline'>a<tspan>b</tspan>c</text>",
         "<text x='10' y='50' font-size='20' text-decoration='underline'>abc</text>");
    SAME("<text x='20' y='60' font-size='20' fill='grey'>ab</text><text x='10' y='50' "
         "font-size='20'>ab</text>",
         "<text x='10' y='50' font-size='20' style='text-shadow:10px 10px grey'>ab</text>");
}

typedef struct World {
    Document* d;
    FontSet* fs;
    StyleEngine* se;
    Sheet* sheet;
    SvgEnv env;
} World;

/**
 * Parse and style an SVG document of 200 by 200; css may be NULL. Free it with end().
 * @param src (const char*)
 * @param css (const char*)
 * @return (World)
 */
static World world(const char* src, const char* css) {
    World w = {0};
    Str err = {0};
    w.d     = doc_new(false);
    CHECK(xml_parse(w.d, str_c(src), &err));
    free((void*)err.p);
    w.fs = fontset_new();
    w.se = style_engine_new(w.d, w.fs, NULL);
    style_set_env(w.se, &(MediaEnv){.width = 200, .height = 200, .dpr = 1, .page_zoom = 1});
    if (css) {
        w.sheet = sheet_parse(str_c(css), (Str){0}, ORIGIN_AUTHOR);
        style_set_sheets(w.se, &w.d->n, &w.sheet, 1);
    }
    style_update(w.se);
    w.env = (SvgEnv){.se = w.se, .fs = w.fs, .viewport = {0, 0, 200, 200}};
    return w;
}

/**
 * Free a document made by world().
 * @param w (World*)
 * @return (void)
 */
static void end(World* w) {
    style_engine_free(w->se);
    if (w->sheet)
        sheet_unref(w->sheet);
    doc_free(w->d);
    fontset_free(w->fs);
}

/**
 * Return the element with id s, or NULL.
 * @param w (World*)
 * @param s (const char*)
 * @return (Element*)
 */
static Element* id(World* w, const char* s) { return doc_by_id(w->d, atom(str_c(s))); }

/**
 * Compare a rectangle to 0.02 units.
 * @param r (Rect)
 * @param x (f32)
 * @param y (f32)
 * @param wd (f32)
 * @param h (f32)
 * @return (bool)
 */
static bool is_rect(Rect r, f32 x, f32 y, f32 wd, f32 h) {
    return fabsf(r.x - x) < 0.02f && fabsf(r.y - y) < 0.02f && fabsf(r.w - wd) < 0.02f &&
           fabsf(r.h - h) < 0.02f;
}

/**
 * Tell whether two numbers differ by at most e.
 * @param a (f32)
 * @param b (f32)
 * @param e (f32)
 * @return (bool)
 */
static bool close_to(f32 a, f32 b, f32 e) { return fabsf(a - b) <= e; }

/**
 * Check boxes with and without the stroke, and the matrices to the viewport and the screen.
 * @param w (World*)
 * @return (void)
 */
static void check_boxes(World* w) {
    Rect b;
    Mat m;
    CHECK(svg_bbox(id(w, "r"), &w->env, SVG_BOX_FILL, &b) && is_rect(b, 0, 0, 10, 20));
    CHECK(svg_bbox(id(w, "r"), &w->env, SVG_BOX_FILL | SVG_BOX_STROKE, &b) &&
          is_rect(b, -2, -2, 14, 24));
    CHECK(svg_bbox(id(w, "g"), &w->env, SVG_BOX_FILL, &b) && is_rect(b, 0, 0, 55, 40));
    CHECK(svg_bbox(id(w, "c"), &w->env, SVG_BOX_FILL, &b) && is_rect(b, 45, 0, 10, 10));
    CHECK(svg_bbox(id(w, "u"), &w->env, SVG_BOX_FILL, &b) && is_rect(b, 5, 0, 20, 40));
    CHECK(svg_bbox(id(w, "t"), &w->env, SVG_BOX_FILL, &b) && close_to(b.x, 10, 0.1f) && b.w > 15 &&
          b.w < 30 && b.h > 8 && b.h < 16);
    CHECK(svg_ctm(id(w, "r"), &w->env, false, &m) && close_to(m.a, 4, 0.01f) &&
          close_to(m.e, 20, 0.01f) && close_to(m.f, 40, 0.01f));
    CHECK(svg_ctm(id(w, "i"), &w->env, false, &m) && close_to(m.a, 5, 0.01f) &&
          close_to(m.e, 0, 0.01f));
    CHECK(svg_ctm(id(w, "i"), &w->env, true, &m) && close_to(m.a, 10, 0.01f) &&
          close_to(m.e, 100, 0.01f));
}

/**
 * Check path lengths, points along a path, and hits in fill and stroke.
 * @param w (World*)
 * @return (void)
 */
static void check_paths(World* w) {
    Point p;
    CHECK(close_to(svg_total_length(id(w, "p"), &w->env), 70, 0.01f));
    CHECK(close_to(svg_total_length(id(w, "l"), &w->env), 5, 0.01f));
    CHECK(close_to(svg_total_length(id(w, "c"), &w->env), 31.4159f, 0.05f));
    CHECK(svg_total_length(id(w, "e"), &w->env) == 0);
    CHECK(svg_point_at(id(w, "p"), &w->env, 40, &p) && close_to(p.x, 30, 0.01f) &&
          close_to(p.y, 10, 0.01f));
    CHECK(svg_point_at(id(w, "p"), &w->env, 999, &p) && close_to(p.y, 40, 0.01f));
    CHECK(svg_point_at(id(w, "p"), &w->env, -5, &p) && close_to(p.x, 0, 0.01f));
    CHECK(svg_in_fill(id(w, "c"), &w->env, 50, 5) && !svg_in_fill(id(w, "c"), &w->env, 46, 1));
    CHECK(svg_in_stroke(id(w, "r"), &w->env, -1, 5) && !svg_in_stroke(id(w, "r"), &w->env, 5, 5));
}

/**
 * Check the places of characters in a text and in a tspan.
 * @param w (World*)
 * @return (void)
 */
static void check_text_chars(World* w) {
    int n;
    SvgChar* c = svg_text_chars(id(w, "t"), &w->env, &n);
    CHECK(c && n == 3);
    if (c && n == 3) {
        CHECK(close_to(c[0].start.x, 10, 0.01f) && close_to(c[1].start.x, c[0].end.x, 0.01f) &&
              c[2].advance > 5 && close_to(c[2].start.y, 50, 0.01f));
    }
    free(c);
    c = svg_text_chars(id(w, "ts"), &w->env, &n);
    CHECK(c && n == 1 && c[0].start.x > 20);
    free(c);
}

/**
 * Check what the SVG DOM asks for: boxes, matrices, path lengths and points.
 * @return (void)
 */
static void test_geometry(void) {
    World w = world(
        "<svg " NS
        " viewBox='0 0 100 100'><g id='g' transform='translate(10 20)'><rect id='r' width='10' "
        "height='20' stroke='red' stroke-width='4' transform='scale(2)'/><circle id='c' cx='50' "
        "cy='5' r='5'/><rect id='n' display='none' width='900' height='9'/></g>"
        "<path id='p' d='M0 0H30V40'/><path id='e'/><svg id='s' x='50' y='50' width='50' "
        "height='50' viewBox='0 0 10 10'><rect id='i' x='1' y='1' width='2' height='2'/></svg><use "
        "id='u' href='#r' x='5'/>"
        "<text id='t' x='10' y='50' font-size='10' font-family='Helvetica'>AB<tspan "
        "id='ts'>C</tspan></text><polyline id='l' points='0,0 3,4'/></svg>",
        NULL);
    check_boxes(&w);
    check_paths(&w);
    check_text_chars(&w);
    end(&w);
}

/**
 * Append the id of an element and a space to the Buf at ud.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void collect(void* ud, Element* e) {
    Buf* b = ud;
    buf_puts(b, el_get(e, A_id));
    buf_putc(b, ' ');
}

/**
 * Check hit tests: strokes, clips, transforms, use and pointer-events.
 * @return (void)
 */
static void test_hit(void) {
    World w = world(
        "<svg " NS " id='root'><clipPath id='cp'><rect width='50' height='200'/></clipPath><rect "
        "id='a' width='100' height='100' fill='red'/><circle id='b' cx='50' cy='50' "
        "r='30' fill='none' stroke='red' stroke-width='10'/>"
        "<g id='g' pointer-events='none'><rect id='x' width='200' height='200'/></g><rect id='c' "
        "y='100' width='100' height='50' clip-path='url(#cp)'/><g transform='translate(150 150) "
        "rotate(45)'><rect id='d' x='-20' y='-20' width='40' height='40'/></g>"
        "<rect id='h' x='150' width='50' height='50' visibility='hidden'/><rect id='f' x='100' "
        "width='50' height='50' fill='none' pointer-events='all'/><symbol id='sy'><rect id='in' "
        "width='10' height='10'/></symbol><use id='u' href='#sy' x='120' y='80'/>"
        "<text id='t' x='5' y='190' font-size='20'>HHHH</text></svg>",
        NULL);
#define HIT(x, y, want)                                                                            \
    do {                                                                                           \
        Element* e_ = svg_hit(w.d ? doc_element(w.d) : NULL, &w.env, x, y, NULL, NULL);            \
        CHECK_STR(e_ ? el_get(e_, A_id) : S("-"), S(want));                                        \
    } while (0)
    HIT(5, 5, "a");
    HIT(50, 50, "a");
    HIT(20, 50, "b");
    HIT(20, 120, "c");
    HIT(70, 120, "-");
    HIT(150, 125, "d");
    HIT(133, 133, "-");
    HIT(175, 25, "-");
    HIT(125, 25, "f");
    HIT(125, 85, "u");
    HIT(12, 182, "t");
    Buf b = {0};
    svg_hit(doc_element(w.d), &w.env, 20, 50, collect, &b);
    CHECK_STR(buf_str(&b), S("b a "));
    buf_free(&b);
    end(&w);
}

/**
 * filter, clip-path and mask on an HTML box at 20,20 40x40
 * @return (void)
 */
static void test_group(void) {
    World w =
        world("<html xmlns='http://www.w3.org/1999/xhtml'><div id='a'/><div id='b'/><div "
              "id='c'/><div id='d'/><svg " NS
              "><clipPath id='cp' clipPathUnits='objectBoundingBox'><rect width='.5' "
              "height='1'/></clipPath><mask id='m' maskContentUnits='objectBoundingBox'><rect "
              "width='1' height='.5' fill='#fff'/></mask><filter id='f' x='-1' width='3'><feOffset "
              "dx='30'/></filter></svg></html>",
              "#a{clip-path:url(#cp)}#b{mask:url(#m)}#c{filter:url(#f)}#d{filter:blur(2px);clip-"
              "path:circle(5px)}");

    struct {
        const char* id;
        bool handled;
        Want in, out;
    } t[] = {{"a", true, {25, 50, RED, 0}, {55, 50, WHITE, 0}},
             {"b", true, {50, 25, RED, 0}, {50, 55, WHITE, 0}},
             {"c", true, {85, 40, RED, 0}, {25, 40, WHITE, 0}},
             {"d", false, {25, 40, RED, 0}, {5, 5, WHITE, 0}}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Surface* s = surface_new(100, 100);
        Canvas *c  = canvas_new(s), *in;
        canvas_clear(c, (Color){1, 1, 1, 1});
        Element* e  = id(&w, t[i].id);
        SvgGroup* g = svg_group_begin(e, style_of(w.se, e), &w.env, c, (Rect){20, 20, 40, 40}, &in);
        CHECK((g != NULL) == t[i].handled);
        Paint p = paint_color((Color){1, 0, 0, 1});
        canvas_fill_rect(in, (Rect){20, 20, 40, 40}, &p);
        if (g)
            svg_group_end(g);
        canvas_free(c);
        CHECK(near(at(s, t[i].in.x, t[i].in.y), t[i].in.rgb, 2));
        CHECK(near(at(s, t[i].out.x, t[i].out.y), t[i].out.rgb, 2));
        surface_free(s);
    }
    end(&w);
}

/**
 * Check SVG used as an image: natural size, views, targets and nested images.
 * @return (void)
 */
static void test_images(void) {
    ReplacedInfo i;
    CHECK(svg_image_size(S("<svg xmlns='http://www.w3.org/2000/svg' width='2in' height='50%' "
                           "viewBox='0 0 4 2'/>"),
                         &i) &&
          i.has_w && i.w == 192 && !i.has_h && i.ratio == 2);
    CHECK(!svg_image_size(S("<html/>"), &i) && !svg_image_size(S(""), &i) &&
          !svg_image_size(S("<svg xmlns='http://www.w3.org/2000/svg'><g>"), &i));
    Surface* s = svg_render_image(S("<svg xmlns='http://www.w3.org/2000/svg' width='10' "
                                    "height='10'><rect width='5' height='10' fill='red'/></svg>"),
                                  0, 0, 2);
    CHECK(s && s->w == 20 && s->h == 20 && at(s, 9, 9) == RED && s->px[10] == 0);
    surface_free(s);
    Str src =
        S("<svg xmlns='http://www.w3.org/2000/svg' width='10' "
          "height='10'><style>:target{fill:lime}</style><view id='v' viewBox='50 0 10 10'/><rect "
          "id='t' width='10' height='10'/><rect x='50' width='10' height='10' fill='red'/></svg>");

    struct {
        const char* frag;
        u32 rgb;
    } f[] = {{"", BLACK},
             {"v", RED},
             {"t", LIME},
             {"svgView(viewBox(50,0,10,10))", RED},
             {"nope", BLACK}};

    for (size_t k = 0; k < ARRAY_LEN(f); k++) {
        SvgDoc* d = svg_doc_new(src, str_c(f[k].frag));
        s         = surface_new(10, 10);
        Canvas* c = canvas_new(s);
        svg_doc_paint(d, c, (Rect){0, 0, 10, 10});
        CHECK(at(s, 5, 5) == f[k].rgb);
        canvas_free(c);
        surface_free(s);
        svg_doc_free(d);
    }
    PX("<image href=\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 "
       "1'%3E%3Crect width='2' height='1' fill='red'/%3E%3C/svg%3E\" x='10' y='10' width='40' "
       "height='40'/>",
       {30, 30, RED, 0}, {30, 12, WHITE, 0}, {12, 22, RED, 0});
    PX("<image href='http://x.invalid/a.png' width='40' height='40'/>", {30, 30, WHITE, 0});
}

/**
 * Check that a drawing takes less than limit milliseconds of processor time.
 * @param line (int)
 * @param body (const char*)
 * @param limit (f64)
 * @return (void)
 */
static void timed(int line, const char* body, f64 limit) {
    f64 t = cpu_ms();
    surface_free(draw(body));
    t = cpu_ms() - t;
    if (t < limit)
        t_pass_++;
    else {
        t_fail_++;
        fprintf(stderr, "FAIL %s:%d: %.0f ms\n", __FILE__, line, t);
    }
}

#define FAST(body) timed(__LINE__, body, 8000)

/**
 * Check that reference cycles, huge numbers and exponential nesting stay fast.
 * @return (void)
 */
static void test_hostile(void) {
    FAST("<use id='a' href='#a'/><g id='b'><use href='#c'/></g><g id='c'><use href='#b'/></g><use "
         "href='#b'/>");
    FAST("<pattern id='p' width='1' height='1'>" BOX "fill='url(#p)'/></pattern>" BOX
         "fill='url(#p)'/>");
    FAST("<pattern id='p' href='#q'/><pattern id='q' href='#p'/>" BOX
         "fill='url(#p)'/><linearGradient id='g' href='#g'/>" BOX "fill='url(#g)'/>");
    FAST("<clipPath id='c' clip-path='url(#c)'>" BOX "/></clipPath><clipPath id='d'>" BOX
         "clip-path='url(#d)'/></clipPath>" BOX "clip-path='url(#c)'/>" BOX
         "clip-path='url(#d)'/>");
    FAST("<mask id='m' mask='url(#m)'>" BOX "mask='url(#m)'/></mask>" BOX "mask='url(#m)'/>");
    FAST("<marker id='m'><path d='M0 0h9' marker-end='url(#m)'/></marker><path d='M0 0h9' "
         "marker-end='url(#m)' stroke='red'/>");
    FAST("<g id='x' filter='url(#f)'><rect width='9' height='9'/></g><filter id='f'><feImage "
         "href='#x'/></filter><use href='#x'/>");
    FAST("<text><textPath id='t' href='#t'>x</textPath></text><symbol id='s'><use "
         "href='#s'/></symbol><use "
         "href='#s'/><style>text{font-size:1e30px}</style><text>big</text>");
    FAST("<rect width='1e38' height='1e38' x='-1e38' stroke='red' stroke-width='1e30' "
         "stroke-dasharray='1e-30'/><path d='M0 0H1e9' stroke='red' "
         "stroke-dasharray='.001'/><circle r='NaN'/><g transform='scale(1e30)'><g "
         "transform='scale(1e30)'>" BOX "/></g></g>");
    FAST(FILTER("<feTurbulence baseFrequency='1e30' numOctaves='999999'/><feMorphology "
                "radius='1e9'/><feGaussianBlur stdDeviation='1e9'/><feConvolveMatrix "
                "order='1000'/><feOffset dx='1e30'/><feTile/><feDisplacementMap "
                "in2='SourceGraphic' scale='1e30'/>") FILTERED);
    FAST("<g transform='scale(1000)'>" FILTER("<feGaussianBlur stdDeviation='5'/>") FILTERED
         "</g><pattern id='p' width='1e-9' height='1e-9'>" BOX "/></pattern>" BOX
         "fill='url(#p)'/>");

    static const char* const parts[][3] = {
        {"<g id='l0'><rect width='9' height='9'/></g>",
         "<g id='l%d'><use href='#l%d'/><use href='#l%d'/></g>", "<use href='#l%d'/>"},
        {"<rect id='l0' width='9' height='9'/>",
         "<pattern id='l%d' width='1' height='1'><rect width='50' height='50' "
         "fill='url(#l%d)'/><rect width='99' height='99' fill='url(#l%d)'/></pattern>",
         "<rect width='99' height='99' fill='url(#l%d)'/>"},
        {"<mask id='l0'/>",
         "<mask id='l%d'><rect width='99' height='99' mask='url(#l%d)'/><rect width='99' "
         "height='99' mask='url(#l%d)'/></mask>",
         "<rect width='99' height='99' mask='url(#l%d)'/>"},
        {"<clipPath id='l0'/>",
         "<clipPath id='l%d'><rect width='99' height='99' clip-path='url(#l%d)'/><rect width='99' "
         "height='99' clip-path='url(#l%d)'/></clipPath>",
         "<rect width='99' height='99' clip-path='url(#l%d)'/>"},
        {"<marker id='l0'/>",
         "<marker id='l%d'><path d='M0 0h1' marker-start='url(#l%d)' "
         "marker-end='url(#l%d)'/></marker>",
         "<path d='M0 0h1' marker-start='url(#l%d)'/>"},
        {"<filter id='l0'><feFlood/></filter>",
         "<rect id='r%d' width='9' height='9' filter='url(#l%d)'/><filter id='l%d'/>",
         "<rect width='9' height='9' filter='url(#l%d)'/>"}};
    for (size_t k = 0; k < ARRAY_LEN(parts); k++) {
        Buf b = {0};
        buf_puts(&b, str_c(parts[k][0]));
        for (int i = 1; i <= 40; i++)
            buf_printf(&b, parts[k][1], i, i - 1, k == 5 ? i : i - 1);
        buf_printf(&b, parts[k][2], 40);
        buf_putc(&b, 0);
        timed(__LINE__ + (int)k, (const char*)b.p, 30000);
        World w = {0};
        Buf doc = {0};
        buf_printf(&doc, "<svg " NS ">%s</svg>", (const char*)b.p);
        buf_putc(&doc, 0);
        w     = world((const char*)doc.p, NULL);
        f64 t = cpu_ms();
        Rect r;
        svg_bbox(doc_element(w.d), &w.env, 15, &r);
        svg_hit(doc_element(w.d), &w.env, 5, 5, NULL, NULL);
        CHECK(cpu_ms() - t < 8000);
        end(&w);
        buf_free(&doc);
        buf_free(&b);
    }
    Buf b = {0};
    for (int i = 0; i < 5000; i++)
        buf_puts(&b, S("<g opacity='.9'>"));
    buf_puts(&b, S("<rect width='9' height='9'/>"));
    for (int i = 0; i < 5000; i++)
        buf_puts(&b, S("</g>"));
    buf_putc(&b, 0);
    timed(__LINE__, (const char*)b.p, 30000);
    b.n = 0;
    buf_puts(&b, S("<text>"));
    for (int i = 0; i < 3000; i++)
        buf_puts(&b, S("<tspan>a"));
    for (int i = 0; i < 3000; i++)
        buf_puts(&b, S("</tspan>"));
    buf_puts(&b, S("</text>"));
    buf_putc(&b, 0);
    timed(__LINE__, (const char*)b.p, 30000);
    buf_free(&b);
}

static u32 seed = 12345;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

/**
 * Paint damaged drawings.
 * @param rounds (int)
 * @return (void)
 */
static void test_fuzz(int rounds) {
    static const char* const seeds[] = {
        "<defs>" GRAD "<pattern id='p' width='.2' height='20' viewBox='0 0 9 9'><circle r='5' "
        "fill='url(#g)'/></pattern><marker id='m' orient='auto-start-reverse' viewBox='0 0 9 "
        "9'><path d='M0 0L9 4z' fill='context-stroke'/></marker></defs><path d='M10 10C20 0 60 90 "
        "90 10a5 9 30 1 0 5 5q1 2 3 4t9 9s3 3 9 8z' fill='url(#p)' stroke='url(#g)' "
        "stroke-width='5' stroke-dasharray='5 3 1' stroke-linejoin='round' marker='url(#m)' "
        "marker-mid='url(#m)'/>",
        "<symbol id='s' viewBox='0 0 9 9'><rect width='9' height='9' rx='2' "
        "fill='currentColor'/></symbol><use href='#s' width='40' height='30%' transform='rotate(20 "
        "5 5) skewX(10)' color='red'/><svg x='10%' viewBox='-5 -5 90 90' "
        "preserveAspectRatio='xMinYMax slice'><ellipse rx='20' ry='9'/></svg><switch><g "
        "systemLanguage='en'><polygon points='1,2 3,4 50,60'/></g></switch>",
        "<path id='q' d='M0 50q50 -50 90 0'/><text x='1 2 3' y='50' dy='1em' rotate='10 20' "
        "text-anchor='middle' textLength='90' lengthAdjust='spacingAndGlyphs' font-size='12' "
        "stroke='red' text-decoration='underline'>ab <tspan baseline-shift='super' "
        "dominant-baseline='hanging'>\xD7\x90\xD7\x91</tspan>\xF0\x9F\x98\x80<textPath href='#q' "
        "startOffset='20%'>path</textPath></text>",
        "<filter id='f' primitiveUnits='objectBoundingBox'><feGaussianBlur stdDeviation='.1 .02' "
        "result='a' edgeMode='wrap'/><feOffset dx='.1' in='a'/><feColorMatrix type='hueRotate' "
        "values='50'/><feComposite operator='arithmetic' k1='1' k2='.5' in2='a'/><feMorphology "
        "radius='.02'/><feSpecularLighting surfaceScale='3'><fePointLight x='1' y='2' "
        "z='3'/></feSpecularLighting><feConvolveMatrix order='3 2' kernelMatrix='1 2 3 4 5 6' "
        "edgeMode='wrap'/><feTile/><feDisplacementMap in2='SourceGraphic' scale='.3' "
        "xChannelSelector='R'/></filter><g filter='url(#f)' opacity='.7'><rect x='10' y='10' "
        "width='50' height='50'/></g>",
        "<clipPath id='c' clipPathUnits='objectBoundingBox'><text font-size='1'>x</text><circle "
        "r='.6'/></clipPath><mask id='m' maskUnits='userSpaceOnUse' x='5' y='5' width='80' "
        "height='80'><rect width='90' height='90' fill='#abc' clip-path='url(#c)'/></mask><g "
        "mask='url(#m)' clip-path='url(#c)' "
        "style='mix-blend-mode:screen;mask-image:url(#m),radial-gradient(red,transparent "
        "20px);transform:rotate3d(1,1,0,30deg)'><rect width='80' height='70' fill='teal'/></g>"};
    static const char* const bits[] = {
        "'",       "<",       ">",    "%",   "-",       "1e9",   "0",  "NaN", "-1", "url(#c)",
        "url(#f)", "url(#p)", "#s",   "#q",  "inherit", "none",  " ",  ",",   "M",  "a",
        "z",       "/>",      "</g>", "<g>", "9999999", ".0001", "em", "100%"};
    for (int i = 0; i < rounds; i++) {
        Buf b = {0};
        buf_puts(&b, str_c(seeds[rnd(ARRAY_LEN(seeds))]));
        if (!rnd(3))
            buf_puts(&b, str_c(seeds[rnd(ARRAY_LEN(seeds))]));
        for (u32 k = 1 + rnd(4); k--;) {
            size_t p = rnd((u32)b.n), n = rnd(4);
            if (rnd(2)) {
                while (p < b.n && !((char)b.p[p] >= '0' && (char)b.p[p] <= '9'))
                    p++;
                n = p < b.n;
            }
            n       = MIN(n, b.n - p);
            Str ins = str_c(bits[rnd(ARRAY_LEN(bits))]);
            Buf o   = {0};
            buf_put(&o, b.p, p);
            buf_puts(&o, ins);
            buf_put(&o, b.p + p + n, b.n - p - n);
            buf_free(&b);
            b = o;
        }
        buf_putc(&b, 0);
        f64 t = cpu_ms();
        surface_free(draw((const char*)b.p));
        if (cpu_ms() - t > 15000) {
            t_fail_++;
            fprintf(stderr, "FAIL slow (%.0f ms): %s\n", cpu_ms() - t, (const char*)b.p);
        }
        if (!rnd(4)) {
            Buf doc = {0};
            Str err = {0};
            buf_printf(&doc, "<svg " NS ">%s</svg>", (const char*)b.p);
            Document* d = doc_new(false);
            if (xml_parse(d, buf_str(&doc), &err) && doc_element(d)) {
                FontSet* fs     = fontset_new();
                StyleEngine* se = style_engine_new(d, fs, NULL);
                SvgEnv env      = {.se = se, .fs = fs, .viewport = {0, 0, 100, 100}};
                style_set_env(se,
                              &(MediaEnv){.width = 100, .height = 100, .dpr = 1, .page_zoom = 1});
                style_update(se);
                svg_hit(doc_element(d), &env, (f32)rnd(100), (f32)rnd(100), NULL, NULL);
                for (Node* n = d->n.first; n; n = node_next(n, &d->n))
                    if (is_el(n)) {
                        Rect r;
                        Mat m;
                        Point p;
                        int k;
                        Element* e = (Element*)n;
                        svg_bbox(e, &env, 15, &r);
                        svg_ctm(e, &env, rnd(2), &m);
                        svg_point_at(e, &env, (f32)rnd(200), &p);
                        svg_in_stroke(e, &env, 5, 5);
                        free(svg_text_chars(e, &env, &k));
                    }
                style_engine_free(se);
                fontset_free(fs);
            }
            free((void*)err.p);
            doc_free(d);
            buf_free(&doc);
        }
        buf_free(&b);
    }
    t_pass_++;
}

/**
 * Test that documents drawn as pixels are kept, but neither for ever nor after their document.
 * @return (void)
 */
static void test_raster(void) {
    static const char blue[] = "<svg " NS " viewBox='0 0 2 1'><path fill='blue' d='M0 0h2v1H0z'/>";
    const Str src            = S("<svg " NS " viewBox='0 0 2 1'><path d='M0 0h2v1H0z'/></svg>");
    Buf other                = {0};
    buf_printf(&other, "%s</svg>", blue);
    SvgDoc *d = svg_doc_new(src, (Str){0}), *e = svg_doc_new(buf_str(&other), (Str){0});
    bool own;
    Surface* s = svg_doc_raster(d, 40, 20, 40, 20, TONE_NONE, &own);
    CHECK(s && !own && s->w == 40 && s->h == 20 && at(s, 20, 10) == 0);
    CHECK(svg_doc_raster(d, 40, 20, 40, 20, TONE_NONE, &own) == s);
    CHECK(at(svg_doc_raster(e, 40, 20, 40, 20, TONE_NONE, &own), 20, 10) == 0xFF && !own);
    CHECK(svg_doc_raster(d, 40, 20, 40, 20, TONE_NONE, &own) == s && !own);
    CHECK(at(svg_doc_raster(d, 40, 20, 40, 20, TONE_GROUND, &own), 20, 10) > 0x808080 && !own);
    CHECK(svg_doc_raster(d, 40, 20, 40, 20, TONE_NONE, &own) == s && at(s, 20, 10) == 0);
    for (int i = 1; i < 200; i++)
        CHECK(svg_doc_raster(d, i, 7, (f32)i, 7, TONE_NONE, &own)->w == i && !own);
    s = svg_doc_raster(d, 199, 7, 199, 7, TONE_NONE, &own);
    CHECK(s->px[3 * s->stride + 99] == 0xFF000000u);
    for (int i = 0; i < 9; i++)
        CHECK(svg_doc_raster(d, 2000, 1000 + i, 2000, 1000, TONE_NONE, &own)->h == 1000 + i &&
              !own);
    s = svg_doc_raster(d, 4000, 2000, 4000, 2000, TONE_NONE, &own);
    CHECK(own && at(s, 3999, 1999) == 0);
    surface_free(s);
    svg_doc_free(d);
    d = svg_doc_new(buf_str(&other), (Str){0});
    CHECK(at(svg_doc_raster(d, 40, 20, 40, 20, TONE_NONE, &own), 20, 10) == 0xFF);
    svg_doc_free(d);
    svg_doc_free(e);
    buf_free(&other);
}

/**
 * Test that the text of a picture uses the fonts in it, the next source when one is broken, and
 * nothing from outside.
 * @return (void)
 */
static void test_fonts(void) {
    Buf f = {0}, b = {0};
    CHECK(file_read("third_party/wpt/fonts/Ahem.ttf", &f));
    buf_puts(&b, S("<style>@font-face{font-family:a;src:url(data:font/ttf;base64,AAAA),"
                   "url(http://a.test/a.ttf),url(\"data:font/ttf,"));
    for (size_t i = 0; i < f.n; i++)
        buf_printf(&b, "%%%02X", (u8)f.p[i]);
    buf_puts(&b, S("\")}@font-face{font-family:b;src:url(http://a.test/a.ttf)}</style>"
                   "<text x='10' y='50' font-size='40' font-family='a'>X</text>"
                   "<text x='10' y='90' font-size='40' font-family='b'>.</text>"));
    buf_putc(&b, 0);
    Surface* s = draw(b.p);
    CHECK(at(s, 12, 25) == 0 && at(s, 48, 55) == 0);
    CHECK(at(s, 30, 70) == 0xFFFFFF);
    surface_free(s);
    buf_free(&f);
    buf_free(&b);
}

/**
 * Test SVG painting; arguments ROUNDS SEED run only the fuzz.
 * @param c (int)
 * @param v (char**)
 * @return (int)
 */
int main(int c, char** v) {
    text_init();
    if (c > 2)
        seed = (u32)atoi(v[2]) | 1;
    if (c < 2) {
        test_shapes();
        test_strokes();
        test_crisp();
        test_structure();
        test_paint();
        test_effects();
        test_filters();
        test_text();
        test_geometry();
        test_hit();
        test_group();
        test_images();
        test_raster();
        test_fonts();
        test_hostile();
    }
    test_fuzz(c > 1 ? atoi(v[1]) : 300);
    TEST_DONE();
}
