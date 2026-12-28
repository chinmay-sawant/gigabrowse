#include "paint_util.h"

/**
 * Open a page with body in a common style; free it with pu_free().
 * @param body (const char*)
 * @param w (f32)
 * @param h (f32)
 * @return (Page*)
 */
static Page* load(const char* body, f32 w, f32 h) {
    Buf b = {0};
    buf_printf(&b,
               "<!DOCTYPE html><style>body{margin:0;font:16px/20px "
               "Arial}div{box-sizing:border-box}</style>%s",
               body);
    Page* p = page_open(buf_str(&b), ".", false, w, h, false);
    buf_free(&b);
    return p;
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
 * Tell whether all channels of two colors differ by at most d.
 * @param a (u32)
 * @param b (u32)
 * @param d (int)
 * @return (bool)
 */
static bool near(u32 a, u32 b, int d) {
    for (int s = 0; s < 24; s += 8)
        if (abs((int)(a >> s & 255) - (int)(b >> s & 255)) > d)
            return false;
    return true;
}

typedef struct Px {
    int x, y;
    u32 c;
} Px;

/**
 * Check pixel colors of a page painted at 200 by 200.
 * @param line (int)
 * @param html (const char*)
 * @param v (const Px*)
 * @param n (int)
 * @return (void)
 */
static void expect_(int line, const char* html, const Px* v, int n) {
    Page* p    = load(html, 200, 200);
    Surface* s = pu_paint(p, 1, 0, 0, NULL);
    for (int i = 0; i < n; i++) {
        u32 c = at(s, v[i].x, v[i].y);
        if (near(c, v[i].c, 3))
            t_pass_++;
        else {
            t_fail_++;
            fprintf(stderr, "FAIL line %d: %d,%d is %06x, not %06x\n", line, v[i].x, v[i].y, c,
                    v[i].c);
        }
    }
    surface_free(s);
    pu_free(p);
}

#define EXPECT(html, ...)                                                                          \
    do {                                                                                           \
        const Px v_[] = {__VA_ARGS__};                                                             \
        expect_(__LINE__, html, v_, (int)ARRAY_LEN(v_));                                           \
    } while (0)

enum { R = 0xFF0000, G = 0x00FF00, B = 0x0000FF, W = 0xFFFFFF, K = 0 };

/**
 * Check backgrounds, borders, shadows, filters, clips and masks.
 * @return (void)
 */
static void pixels(void) {
    EXPECT("<div style='width:50px;height:50px;background:red'></div>", {0, 0, R}, {49, 49, R},
           {50, 10, W}, {10, 50, W});
    EXPECT("<style>body{background:lime}</style>", {0, 0, G}, {199, 199, G});
    EXPECT("<style>html{background:red}body{background:lime;height:50px}</style>", {5, 5, G},
           {5, 100, R});
    EXPECT("<div style='width:60px;height:60px;border:10px solid "
           "blue;border-left-color:red;background:lime'></div>",
           {30, 5, B}, {5, 30, R}, {30, 30, G}, {55, 30, B});
    EXPECT("<div style='width:60px;height:60px;border:10px solid transparent;background:lime "
           "content-box;padding:5px'></div>",
           {12, 30, W}, {16, 30, G}, {5, 30, W});
    EXPECT("<div style='width:60px;height:60px;border-radius:30px;background:red'></div>",
           {2, 2, W}, {30, 30, R}, {57, 2, W}, {2, 30, R});
    EXPECT("<div style='width:100px;height:50px;background:linear-gradient(90deg,red 50%,blue "
           "50%)'></div>",
           {20, 20, R}, {80, 20, B});
    EXPECT("<div style='width:100px;height:100px;background:linear-gradient(red,red) 10px "
           "20px/30px 40px no-repeat lime'></div>",
           {5, 5, G}, {15, 25, R}, {39, 59, R}, {41, 30, G}, {15, 61, G});
    EXPECT("<div style='width:100px;height:100px;background:linear-gradient(red,red) 0 0/10px 10px "
           "space no-repeat,lime'></div>",
           {5, 5, R}, {5, 15, G});
    EXPECT("<div style='margin:20px;width:40px;height:40px;background:lime;box-shadow:10px 10px 0 "
           "5px red,inset 0 0 0 4px blue'></div>",
           {22, 22, B}, {40, 40, G}, {70, 70, R}, {74, 74, R}, {76, 76, W}, {21, 70, W});
    EXPECT("<div style='margin:20px;width:40px;height:40px;background:lime;border-radius:2px;"
           "box-shadow:0 0 0 20px red'></div>",
           {3, 3, R}, {0, 0, W});
    EXPECT("<div style='width:100px;height:100px;overflow:hidden;background:linear-gradient(red "
           "50%,blue 50%) local'><div style='height:200px'></div></div>",
           {20, 75, R}, {20, 25, R});
}

/**
 * Check the pixels of effects, transforms and controls.
 * @return (void)
 */
static void effects(void) {
    EXPECT("<div style='width:50px;height:50px;background:red;opacity:.5'></div>",
           {20, 20, 0xFF8080});
    EXPECT("<div style='width:50px;height:50px;background:yellow'><div "
           "style='height:50px;background:cyan;mix-blend-mode:multiply'></div></div>",
           {20, 20, G});
    EXPECT("<div style='width:50px;height:50px;background:red;filter:invert(1)'></div>",
           {20, 20, 0x00FFFF});
    EXPECT("<div style='width:80px;height:80px;background:red;clip-path:inset(20px)'></div>",
           {10, 10, W}, {40, 40, R}, {61, 40, W});
    EXPECT("<div style='width:80px;height:80px;background:red;clip-path:polygon(0 0,100% 0,0 "
           "100%)'></div>",
           {10, 10, R}, {70, 70, W});
    EXPECT("<div style='width:80px;height:80px;background:red;mask:linear-gradient(90deg,#000 "
           "50%,transparent 50%)'></div>",
           {10, 10, R}, {70, 40, W});
    EXPECT("<div "
           "style='width:60px;height:60px;background:blue;backdrop-filter:invert(1);background:"
           "transparent'></div>",
           {10, 10, K}, {70, 10, W});
    EXPECT("<div style='margin:20px;width:20px;height:20px;outline:5px solid "
           "red;outline-offset:3px'></div>",
           {14, 30, R}, {18, 30, W}, {30, 30, W}, {45, 30, R});
    EXPECT("<div style='margin:40px;width:60px;height:60px;border-radius:6px;border:solid "
           "red;border-width:0 0 8px 8px;transform:rotate(-45deg)'></div>",
           {70, 106, R}, {50, 90, R}, {70, 70, W}, {55, 55, W}, {85, 55, W}, {60, 50, W},
           {59, 41, W}, {48, 52, W}, {49, 51, W}, {50, 50, W}, {51, 49, W}, {91, 51, W});
    EXPECT("<div style='width:60px;height:60px;border-radius:30px;border:10px solid red;"
           "border-right-width:0'></div>",
           {30, 5, R}, {5, 30, R}, {30, 55, R}, {58, 30, W}, {30, 30, W});
    EXPECT("<div style='width:60px;height:60px;border:20px "
           "solid;border-image:linear-gradient(red,red) 1'></div>",
           {5, 5, R}, {30, 30, W}, {30, 5, R});
    EXPECT("<div style='visibility:hidden;background:red;height:50px'><div "
           "style='visibility:visible;background:lime;height:20px'></div></div>",
           {5, 5, G}, {5, 30, W});
    EXPECT("<div style='width:50px;height:50px;overflow:hidden'><div "
           "style='width:100px;height:100px;background:red'></div></div>",
           {49, 49, R}, {51, 20, W}, {20, 51, W});
    EXPECT("<div style='width:60px;height:60px;overflow:hidden;border-radius:30px'><div "
           "style='width:100px;height:100px;background:red'></div></div>",
           {2, 2, W}, {30, 30, R});
    EXPECT("<div style='width:50px;height:50px;overflow:hidden'><div "
           "style='position:absolute;left:0;width:100px;height:100px;background:red'></div></div>",
           {80, 80, R});
    EXPECT("<div style='width:50px;height:50px;overflow:hidden;position:relative'><div "
           "style='position:absolute;left:0;width:100px;height:100px;background:red'></div></div>",
           {40, 40, R}, {80, 80, W});
    EXPECT("<div "
           "style='position:absolute;left:0;top:0;width:90px;height:90px;background:red;clip:rect("
           "10px,50px,40px,20px)'></div>",
           {15, 20, W}, {25, 20, R}, {55, 20, W}, {25, 45, W});
    EXPECT("<div "
           "style='margin:50px;width:40px;height:40px;background:red;transform:translate(20px,10px)"
           " scale(.5)'></div>",
           {55, 65, W}, {85, 75, R}, {105, 75, W});
    EXPECT(
        "<div "
        "style='margin:50px;width:40px;height:40px;background:red;transform:rotate(45deg)'></div>",
        {52, 52, W}, {70, 45, R}, {70, 70, R});
    EXPECT(
        "<div "
        "style='margin:50px;width:40px;height:40px;background:red;transform:rotateY(60deg)'></div>",
        {55, 70, W}, {70, 70, R});
    EXPECT("<div "
           "style='margin:50px;width:40px;height:40px;background:red;backface-visibility:hidden;"
           "transform:rotateY(180deg)'></div>",
           {70, 70, W});
    EXPECT("<div "
           "style='margin:50px;width:40px;height:40px;transform-style:preserve-3d;transform:"
           "rotateY(180deg)'><div "
           "style='position:absolute;inset:0;background:red;backface-visibility:hidden'></div>"
           "<div "
           "style='position:absolute;inset:0;background:lime;backface-visibility:hidden;transform:"
           "rotateY(180deg)'></div></div>",
           {70, 70, G});
    EXPECT(
        "<div style='margin:50px;width:40px;height:40px;transform-style:preserve-3d'><div "
        "style='position:absolute;inset:0;background:lime;transform:translateZ(9px)'></div>"
        "<div "
        "style='position:absolute;inset:0;background:red;transform:translateZ(3px)'></div></div>",
        {70, 70, G});
    EXPECT(
        "<div style='perspective:100px;width:100px;height:100px'><div "
        "style='width:100px;height:100px;background:red;transform:translateZ(-100px)'></div></div>",
        {20, 20, W}, {30, 30, R}, {72, 72, R}, {80, 80, W});
    EXPECT("<div style='perspective:100px;width:100px;height:100px'><div "
           "style='width:100px;height:100px;background:red;transform:rotateX(60deg)'></div></div>",
           {50, 40, R}, {4, 40, W}, {10, 80, R}, {2, 80, R});
}

/**
 * Check the paint order of z-index, floats, positioned boxes and flex items.
 * @return (void)
 */
static void order(void) {
#define BOX(st) "<div style='position:absolute;left:0;top:0;width:50px;height:50px;" st "'></div>"
    EXPECT(BOX("background:red") BOX("background:lime"), {9, 9, G});
    EXPECT(BOX("background:lime;z-index:1") BOX("background:red"), {9, 9, G});
    EXPECT(BOX("background:lime") BOX("background:red;z-index:-1"), {9, 9, G});
    EXPECT(BOX("background:red;z-index:-1") "<div style='height:50px;background:lime'></div>",
           {9, 9, G});
    EXPECT("<div style='position:relative;z-index:0;background:red;height:50px'>" BOX(
               "background:lime;z-index:-1") "</div>",
           {9, 9, G});
    EXPECT("<div style='float:left;width:50px;height:50px;background:lime'></div><div "
           "style='height:50px;background:red'></div>",
           {9, 9, G}, {60, 9, R});
    EXPECT("<div style='height:50px;background:lime;position:relative'></div><div "
           "style='height:50px;margin-top:-50px;background:red'></div>",
           {9, 9, G});
    EXPECT("<div style='opacity:.999'>" BOX("background:red;z-index:9") "</div>" BOX(
               "background:lime"),
           {9, 9, G});
    EXPECT("<div style='display:flex'><div "
           "style='width:50px;height:50px;background:lime;z-index:1'></div><div "
           "style='width:50px;height:50px;margin-left:-50px;background:red'></div></div>",
           {9, 9, G});
    EXPECT("<div style='height:50px;background:red'></div><span "
           "style='display:inline-block;width:50px;height:50px;margin-top:-50px;vertical-align:top;"
           "background:lime'></span>",
           {9, 9, G});
}

/**
 * Return the id of the element at a point, or "-".
 * @param p (Page*)
 * @param x (f32)
 * @param y (f32)
 * @return (Str)
 */
static Str id_at(Page* p, f32 x, f32 y) {
    Hit h = hit_test(p->l, x, y);
    return h.node && ((Element*)h.node)->id ? atom_str(((Element*)h.node)->id) : S("-");
}

/**
 * Newer CSS: corner-shape, border-shape, overflow-clip-margin, object-view-box, colours that follow
 * `color`, what content-visibility skips.
 * @return (void)
 */
static void modern(void) {
    EXPECT("<div "
           "style='width:80px;height:80px;border-radius:40px;corner-shape:bevel;background:red'></"
           "div>",
           {10, 10, W}, {15, 30, R}, {40, 40, R}, {70, 70, W});
    EXPECT("<div "
           "style='width:80px;height:80px;border-radius:20px;corner-shape:notch;background:red'></"
           "div>",
           {10, 10, W}, {18, 18, W}, {22, 5, R}, {5, 22, R}, {75, 75, W});
    EXPECT("<div "
           "style='width:80px;height:80px;border-radius:20px;corner-shape:square;background:red'></"
           "div>",
           {1, 1, R}, {78, 78, R});
    EXPECT("<div style='width:80px;height:80px;border:10px solid red;border-shape:circle(40px at "
           "50% 50%) circle(20px at 50% 50%)'></div>",
           {3, 3, W}, {40, 5, R}, {40, 15, R}, {40, 40, W});
    EXPECT("<div style='width:40px;height:40px;overflow:clip;overflow-clip-margin:10px'><div "
           "style='width:100px;height:100px;background:red'></div></div>",
           {30, 30, R}, {48, 48, R}, {52, 20, W}, {20, 52, W});
    EXPECT("<div style='margin:60px;width:40px;height:40px;border-radius:20px;overflow:clip;"
           "overflow-clip-margin:40px'><div "
           "style='position:relative;left:-60px;top:-60px;width:200px;height:200px;"
           "background:red'></div></div>",
           {80, 22, R}, {40, 40, R}, {35, 35, W}, {80, 18, W});
    EXPECT("<div style='width:40px;height:40px;overflow:hidden;overflow-clip-margin:10px'><div "
           "style='width:100px;height:100px;background:red'></div></div>",
           {30, 30, R}, {42, 20, W});
    EXPECT("<img style='display:block;width:60px;height:60px;object-view-box:inset(0 0 0 50%)' "
           "src=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' width='20' "
           "height='20'><rect width='10' height='20' fill='red'/><rect x='10' width='10' "
           "height='20' fill='lime'/></svg>\">",
           {30, 30, G}, {58, 30, G}, {61, 30, W});
    EXPECT("<div style='color:red;box-shadow:60px 0 0 0;width:40px;height:40px'><div "
           "style='color:lime;box-shadow:inherit;width:40px;height:40px;margin-top:0;position:"
           "relative;top:60px'></div></div>",
           {70, 10, R}, {70, 70, G});
    EXPECT("<div style='color:red;outline:5px solid "
           "currentcolor;margin:20px;width:40px;height:20px'><div "
           "style='color:lime;outline:inherit;outline-offset:-5px;width:40px;height:20px'></div></"
           "div>",
           {17, 30, R}, {22, 30, G});
    EXPECT("<div "
           "style='accent-color:lime;outline:auto;outline-offset:4px;margin:20px;width:40px;height:"
           "20px'></div>",
           {15, 30, G});
    EXPECT("<style>#a::first-line{background:lime}</style><div id=a "
           "style='width:80px;color:transparent'>one<br>two</div>",
           {5, 8, G}, {5, 30, W}, {70, 8, W});
    EXPECT("<div style='width:60px;height:60px;background:lime;content-visibility:hidden'>MMM<div "
           "style='position:absolute;inset:0;background:red'></div></div>",
           {5, 5, G}, {30, 30, G}, {90, 90, W});
    EXPECT("<div style='width:60px;height:60px;background:lime;content-visibility:auto'><div "
           "style='height:20px;background:red'></div></div>",
           {5, 5, R}, {30, 30, G});
    EXPECT("<div style='zoom:2;width:40px;height:40px;background:red;clip-path:path(\"M0 "
           "0H20V40H0Z\")'></div>",
           {30, 70, R}, {45, 10, W});
    EXPECT("<svg width=0 height=0 style='position:absolute'><clipPath id=c><rect width=20 "
           "height=40 /></clipPath></svg><div "
           "style='zoom:2;width:40px;height:40px;background:red;clip-path:url(#c)'></div>",
           {30, 70, R}, {45, 10, W});
    EXPECT("<svg width=0 height=0 style='position:absolute'><filter id=f "
           "color-interpolation-filters=sRGB><feColorMatrix values='-1 0 0 0 1 0 -1 0 0 1 0 0 -1 0 "
           "1 0 0 0 1 0'/></filter></svg>"
           "<div style='width:60px;height:60px;backdrop-filter:url(#f)'></div>",
           {30, 30, K}, {70, 30, W});
    EXPECT("<svg width=0 height=0 style='position:absolute'><clipPath id=c><rect width=30 "
           "height=60 /></clipPath></svg><div "
           "style='width:60px;height:60px;backdrop-filter:invert(1);clip-path:url(#c)'></div>",
           {15, 30, K}, {45, 30, W});
    EXPECT("<div style='perspective:300px;width:100px;height:100px;background:yellow'><div "
           "style='width:100px;height:100px;backdrop-filter:invert(1);transform:rotateY(45deg)'></"
           "div></div>",
           {50, 50, B}, {3, 50, 0xFFFF00});
    EXPECT("<div style='width:60px;height:60px;background:red'><div "
           "style='opacity:.999;height:60px'><div "
           "style='height:60px;backdrop-filter:invert(1)'></div></div></div>",
           {30, 30, R});
    EXPECT("<div style='width:60px;height:60px;background:red;transform:scale3d(1,1,0)'></div>",
           {30, 30, W});
    EXPECT("<div style='transform-style:preserve-3d;width:60px;height:60px'><div "
           "style='position:absolute;inset:0;background:red;transform:translateZ(0)'></div><div "
           "style='position:absolute;inset:0;z-index:0;background:lime'></div></div>",
           {30, 30, G});
    EXPECT("<div "
           "style='transform:rotateX(180deg);transform-style:preserve-3d;width:60px;height:60px;"
           "background:lime'><div "
           "style='height:60px;backface-visibility:hidden;background:red'></div></div>",
           {30, 30, G});
}

/**
 * Check hit tests through rounding, clips, transforms, hidden boxes and scrollbars.
 * @return (void)
 */
static void hits(void) {
    Page* p = load(
        "<style>div{position:absolute}</style><div id=a "
        "style='left:0;top:0;width:100px;height:100px'><div id=b "
        "style='left:20px;top:20px;width:40px;height:40px;border-radius:20px'></div></div>"
        "<div id=c style='left:50px;top:0;width:50px;height:30px;pointer-events:none'></div><div "
        "id=d style='left:0;top:70px;width:30px;height:30px;visibility:hidden'></div>"
        "<div id=e style='left:100px;top:0;width:40px;height:40px;overflow:hidden'><div id=f "
        "style='left:0;top:0;width:100px;height:100px'></div></div>"
        "<div id=g "
        "style='left:120px;top:120px;width:40px;height:40px;transform:rotate(45deg)'></div><div "
        "id=h style='left:0;top:120px;width:50px;height:50px;clip-path:circle(25px)'></div>"
        "<div id=i style='left:60px;top:110px;width:40px;height:40px;overflow:scroll'><p id=j "
        "style='margin:0;height:200px'>x</p></div>",
        200, 200);
    CHECK_STR(id_at(p, 5, 5), S("a"));
    CHECK_STR(id_at(p, 40, 40), S("b"));
    CHECK_STR(id_at(p, 22, 22), S("a"));
    CHECK_STR(id_at(p, 60, 10), S("a"));
    CHECK_STR(id_at(p, 10, 80), S("a"));
    CHECK_STR(id_at(p, 120, 20), S("f"));
    CHECK_STR(id_at(p, 150, 60), S("-"));
    CHECK_STR(id_at(p, 140, 114), S("g"));
    CHECK_STR(id_at(p, 122, 122), S("-"));
    CHECK_STR(id_at(p, 2, 122), S("-"));
    CHECK_STR(id_at(p, 25, 145), S("h"));
    CHECK_STR(id_at(p, 70, 120), S("j"));
    Hit h = hit_test(p->l, 95, 130);
    CHECK(h.scrollbar && str_eq(atom_str(h.scrollbar->id), S("i")) && h.scrollbar_axis == 1);
    h = hit_test(p->l, 30, 40);
    CHECK(h.box && fabsf(h.x - 10) < 0.01f && fabsf(h.y - 20) < 0.01f);
    CHECK(hit_test(p->l, NAN, 3).node == NULL);
    Rect tr, th;
    bool classic;
    Box* i = box_of(&page_id(p, "i")->n);
    CHECK(i && paint_scrollbar(i, 1, &tr, &th, &classic) && !classic && th.h >= 20 - 1 &&
          th.y == tr.y);
    box_set_scroll(i, 0, 1000);
    CHECK(paint_scrollbar(i, 1, &tr, &th, &classic) && fabsf(th.y + th.h - tr.y - tr.h) < 0.01f);
    pu_free(p);
    p = load("<p style='margin:0;padding:10px' id=a>some <b id=b>bold text</b></p><div "
             "style='perspective:100px;position:absolute;top:50px;left:0;width:100px;height:100px'>"
             "<div id=c style='height:100px;transform:translateZ(-100px)'></div></div><div id=d "
             "style='position:absolute;top:50px;left:120px;width:50px;height:50px;overflow:auto'><"
             "div id=e style='height:50px'></div><div id=f style='height:50px'></div></div>",
             200, 200);
    CHECK_STR(id_at(p, 70, 20), S("b"));
    CHECK(hit_test(p->l, 70, 20).box->kind == BOX_TEXT);
    CHECK_STR(id_at(p, 20, 20), S("a"));
    CHECK_STR(id_at(p, 50, 100), S("c"));
    CHECK_STR(id_at(p, 10, 100), S("-"));
    CHECK_STR(id_at(p, 125, 60), S("e"));
    box_set_scroll(box_of(&page_id(p, "d")->n), 0, 40);
    CHECK_STR(id_at(p, 125, 65), S("f"));
    pu_free(p);
}

/**
 * Ignore an element.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void nothing(void* ud, Element* e) {
    UNUSED(ud);
    UNUSED(e);
}

/**
 * Select the whole text of every box (PaintHooks.selection).
 * @param ud (void*)
 * @param t (Box*)
 * @param a (u32*)
 * @param b (u32*)
 * @return (bool)
 */
static bool selected(void* ud, Box* t, u32* a, u32* b) {
    UNUSED(ud);
    *a = 0;
    *b = (u32)t->text.n;
    return true;
}

static u32 seed;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
}

/**
 * Append a random box, whose color tells its id, with random children.
 * @param b (Buf*)
 * @param id (int*)
 * @param depth (int)
 * @return (void)
 */
static void put_box(Buf* b, int* id, int depth) {
    static const char *const pos[]       = {"static",   "static", "relative",
                                            "absolute", "fixed",  "sticky"},
                             *const ov[] = {"visible", "visible", "hidden", "auto", "clip"};
    static const char* const tf[]        = {"rotate(30deg)",    "scale(.7)",
                                            "skewX(20deg)",     "translate(10px,-5px)",
                                            "rotateY(50deg)",   "perspective(150px) rotateX(40deg)",
                                            "translateZ(20px)", "rotateY(200deg)"};
    int me                               = ++*id;
    const char* tag                      = rnd(6) ? "div" : "span";
    buf_printf(b,
               "<%s id=n%d "
               "style='background:rgb(%d,%d,%d);width:%upx;height:%upx;position:%s;overflow:%s;",
               tag, me, me * 37 % 256, me * 91 % 256, 40 + me, 20 + rnd(120), 15 + rnd(90),
               pos[rnd(6)], ov[rnd(5)]);
    if (rnd(2))
        buf_printf(b, "left:%dpx;top:%dpx;", (int)rnd(80) - 20, (int)rnd(80) - 20);
    if (!rnd(3))
        buf_printf(b, "z-index:%d;", (int)rnd(5) - 2);
    if (!rnd(4))
        buf_printf(b, "border-radius:%upx;", rnd(40));
    if (!rnd(4))
        buf_printf(b, "float:%s;", rnd(2) ? "left" : "right");
    if (!rnd(4))
        buf_printf(b, "transform:%s;", tf[rnd(8)]);
    if (!rnd(6))
        buf_puts(b, S("transform-style:preserve-3d;"));
    if (!rnd(8))
        buf_puts(b, S("backface-visibility:hidden;"));
    if (!rnd(8))
        buf_puts(b, S("perspective:200px;"));
    if (!rnd(6))
        buf_puts(b, S("display:inline-block;"));
    if (!rnd(6))
        buf_printf(b, "margin:%dpx;", (int)rnd(40) - 20);
    if (!rnd(8))
        buf_puts(b, S("clip-path:circle(40%);"));
    if (!rnd(9))
        buf_puts(b, S("isolation:isolate;"));
    if (!rnd(8))
        buf_puts(b, S("visibility:hidden;"));
    if (!rnd(9))
        buf_puts(b, S("display:flex;"));
    if (!rnd(9))
        buf_puts(b, S("clip:rect(5px,60px,50px,10px);"));
    buf_puts(b, S("'>"));
    for (u32 n = depth < 5 ? rnd(4) : 0; n-- > 0 && *id < 60;)
        put_box(b, id, depth + 1);
    buf_printf(b, "</%s>", tag);
}

/**
 * Hide scrollbars (PaintHooks.scrollbar).
 * @param ud (void*)
 * @param b (Box*)
 * @param axis (int)
 * @param hot (bool*)
 * @return (f32)
 */
static f32 no_bars(void* ud, Box* b, int axis, bool* hot) {
    UNUSED(ud);
    UNUSED(b);
    UNUSED(axis);
    UNUSED(hot);
    return 0;
}

/**
 * Compare hit tests with the ids that flat colors tell; returns the mismatches.
 * @param html (const char*)
 * @param name (const char*)
 * @param tried (int*)
 * @return (int)
 */
static int check_page(const char* html, const char* name, int* tried) {
    int bad      = 0;
    Page* p      = load(html, 300, 300);
    PaintHooks h = {.ud = p, .scrollbar = no_bars};
    Surface* a   = pu_paint(p, 1, 0, 0, &h);
    for (int y = 3; y < 297; y += 7)
        for (int x = 3; x < 297; x += 7) {
            u32 c     = at(a, x, y);
            bool flat = c != W;
            for (int k = 0; k < 25 && flat; k++)
                flat = at(a, x + k % 5 - 2, y + k / 5 - 2) == c;
            int me = (int)(c & 255) - 40;
            if (!flat || me < 1 ||
                c != ((u32)(me * 37 % 256) << 16 | (u32)(me * 91 % 256) << 8 | (u32)(40 + me)))
                continue;
            ++*tried;
            Hit q = hit_test(p->l, (f32)x + 0.5f, (f32)y + 0.5f);
            char want[16];
            snprintf(want, sizeof want, "n%d", me);
            Str got = q.node && ((Element*)q.node)->id ? atom_str(((Element*)q.node)->id) : S("-");
            if (!str_eq(got, str_c(want))) {
                if (!bad++)
                    fprintf(stderr, "%s at %d,%d: painted %s, hit " STR_FMT "\n", name, x, y, want,
                            STR_ARG(got));
            }
        }
    surface_free(a);
    pu_free(p);
    return bad;
}

/**
 * Check one random page made from the seed s; returns the mismatches.
 * @param s (u32)
 * @param tried (int*)
 * @param show (bool)
 * @return (int)
 */
static int random_page(u32 s, int* tried, bool show) {
    Buf b  = {0};
    int id = 0;
    char name[32];
    seed = s;
    buf_puts(&b, S("<style>html,body{pointer-events:none}div,span{pointer-events:auto}</style>"));
    for (int i = 0; i < 5; i++)
        put_box(&b, &id, 0);
    buf_putc(&b, 0);
    if (show)
        puts(b.p);
    snprintf(name, sizeof name, "seed %u", s);
    int bad = check_page(b.p, name, tried);
    buf_free(&b);
    return bad;
}

/**
 * Check on n random pages that painting and hit testing agree.
 * @param n (int)
 * @return (void)
 */
static void agree(int n) {
    int tried = 0, bad = 0;
    for (int i = 0; i < n; i++)
        bad += random_page((u32)i * 7919 + 1, &tried, false) > 0;
    printf("%d random pages, %d points\n", n, tried);
    CHECK(tried > n * 100);
    CHECK(bad == 0);
}

/**
 * Write a style attribute with one to five extreme or random declarations.
 * @param b (Buf*)
 * @return (void)
 */
static void hostile_style(Buf* b) {
    static const char* const v[]   = {"0",       "1px",  "-7px",  "1e30px",          "-1e30px",
                                      "1e-30px", "50%",  "-300%", "calc(1px + 20%)", "99999px",
                                      "3em",     "auto", "none"};
    static const char* const len[] = {"width",
                                      "height",
                                      "margin",
                                      "padding",
                                      "left",
                                      "top",
                                      "border-radius",
                                      "outline-offset",
                                      "text-underline-offset",
                                      "text-decoration-thickness",
                                      "text-indent",
                                      "letter-spacing",
                                      "perspective",
                                      "border-width",
                                      "border-image-outset",
                                      "border-image-width",
                                      "font-size",
                                      "background-size",
                                      "background-position",
                                      "mask-size",
                                      "transform-origin",
                                      "perspective-origin",
                                      "translate",
                                      "overflow-clip-margin",
                                      "-webkit-text-stroke-width",
                                      "line-height",
                                      "border-top-left-radius"};
    static const char* const any[] = {
        "background:repeating-linear-gradient(red 0 0)",
        "background:radial-gradient(0px at 1e9px 0,red,blue)",
        "background:conic-gradient(from 1e20deg,red,blue)",
        "background:linear-gradient(red,blue) 0 0/1e-6px 1px",
        "background:linear-gradient(red,1e30px,blue) round space",
        "background-clip:text",
        "background-attachment:fixed",
        "border:3px dotted red",
        "border:1e6px double blue",
        "border-style:groove ridge dashed inset",
        "border-image:linear-gradient(red,blue) 30% round",
        "border-image:conic-gradient(red,blue) 1 / 1e9 / 5 space",
        "box-shadow:1e9px 3px 1e9px 1e9px red,inset 0 0 40px",
        "box-shadow:0 0 0 -1e5px",
        "text-shadow:1px 1px 1e5px red,9px 9px",
        "filter:blur(1e6px)",
        "filter:drop-shadow(1e9px 0 5px) brightness(1e30)",
        "backdrop-filter:blur(9px)",
        "opacity:.3",
        "mix-blend-mode:hue",
        "isolation:isolate",
        "clip-path:polygon(0 0,1e30px 0,50% 1e30px)",
        "clip-path:circle(1e30px)",
        "clip-path:path('M0 0L1e30 5Z')",
        "clip-path:inset(60%)",
        "mask:linear-gradient(red,transparent)",
        "mask:radial-gradient(red,transparent) 0 0/1px 1px exclude,linear-gradient(red,red)",
        "transform:scale(0)",
        "transform:scale(1e20)",
        "transform:rotate3d(1,1,1,77deg)",
        "transform:perspective(1px) translateZ(5px)",
        "transform:perspective(30px) rotateY(89deg)",
        "transform:matrix3d(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16)",
        "transform:matrix(1e30,1,1,1e30,0,0)",
        "transform:rotateX(90deg)",
        "transform-style:preserve-3d",
        "backface-visibility:hidden",
        "position:fixed",
        "position:absolute",
        "position:sticky",
        "position:relative",
        "float:left",
        "overflow:auto",
        "overflow:clip",
        "overflow:hidden",
        "display:inline-block",
        "display:flex",
        "display:list-item",
        "display:inline",
        "list-style:square inside",
        "text-decoration:underline wavy red 1e5px",
        "text-decoration:overline line-through dotted",
        "text-decoration:underline dashed 1e-9px",
        "text-emphasis:'xyz' red",
        "writing-mode:vertical-rl",
        "direction:rtl",
        "outline:auto",
        "outline:9px ridge red",
        "z-index:-1",
        "z-index:2147483647",
        "clip:rect(9px,1px,3px,-1e30px)",
        "contain:paint",
        "will-change:transform",
        "resize:both",
        "appearance:button",
        "visibility:hidden",
        "scrollbar-gutter:stable",
        "color:transparent",
        "line-clamp:1",
        "text-overflow:ellipsis"};
    buf_puts(b, S(" style=\""));
    for (u32 j = rnd(5) + 1; j-- > 0;)
        if (rnd(3))
            buf_printf(b, "%s;", any[rnd(ARRAY_LEN(any))]);
        else
            buf_printf(b, "%s:%s;", len[rnd(ARRAY_LEN(len))], v[rnd(ARRAY_LEN(v))]);
    buf_putc(b, '"');
}

/**
 * Write a page of 12 random elements with hostile styles, a third of them left open.
 * @param b (Buf*)
 * @return (void)
 */
static void hostile_page(Buf* b) {
    static const char* const tag[] = {
        "div",      "span",   "b",  "input", "button", "progress", "select", "textarea", "meter",
        "fieldset", "legend", "hr", "li",    "svg",    "img",      "p",      "sup"};
    for (int k = 0; k < 12; k++) {
        const char* t = tag[rnd(ARRAY_LEN(tag))];
        buf_printf(b, "<%s", t);
        hostile_style(b);
        buf_printf(b, ">%s", rnd(2) ? "tex\xE6\x97\xA5 gyp" : "");
        if (rnd(3))
            buf_printf(b, "</%s>", t);
    }
    buf_putc(b, 0);
}

/**
 * Paint n pages with extreme and random style values; nothing may break.
 * @param n (int)
 * @return (void)
 */
static void chaos(int n) {
    for (int i = 0; i < n; i++) {
        Buf b = {0};
        seed  = (u32)i * 104729 + 7;
        hostile_page(&b);
        if (getenv("SHOW")) {
            fprintf(stderr, "chaos %d\n", i);
            if (atoi(getenv("SHOW")) == i + 1)
                puts(b.p);
        }
        Page* p      = load(b.p, 150, 150);
        PaintHooks h = {.ud        = p,
                        .image     = pu_image,
                        .replaced  = pu_replaced,
                        .selection = rnd(2) ? selected : NULL};
        const f32 sc = rnd(2) ? 1 : 1.5f;
        surface_free(pu_paint(p, sc, (f32)rnd(30), (f32)rnd(30), &h));
        for (int k = 0; k < 20; k++) {
            hit_test(p->l, (f32)rnd(150), (f32)rnd(150));
            hit_test_all(p->l, (f32)rnd(150), (f32)rnd(150), nothing, NULL);
        }
        pu_free(p);
        buf_free(&b);
    }
    CHECK(true);
}

/**
 * More fonts on one line than any table of them has places: each piece keeps the measures of its
 * own.
 * @return (void)
 */
static void many_fonts(void) {
    Buf b = {0};
    buf_puts(&b, S("<div style='white-space:nowrap'>"));
    for (int i = 0; i < 600; i++)
        buf_printf(&b, "<span style='font-size:%.2fpx;line-height:1'>x</span>", 10 + i * 0.1);
    buf_putc(&b, 0);
    Page* p = load(b.p, 200, 200);
    buf_free(&b);
    int n = 0, bad = 0;
    for (const Box* q = layout_root(p->l); q; q = q->first)
        for (int i = 0; i < q->nfrags; i++) {
            const Frag* f = &q->frags[i];
            if (f->kind != FRAG_TEXT)
                continue;
            const f32 size = f->box->cs->font_size;
            n++;
            bad += f->r.h < size || f->r.h > size * 1.3f + 1 || f->baseline != q->frags[0].baseline;
        }
    CHECK(n == 600 && bad == 0);
    pu_free(p);
}

/**
 * Check repainting after changes, selection, caret and form controls.
 * @return (void)
 */
static void rest(void) {
    Page* p =
        load("<div id=a style='width:50px;height:50px;background:red'></div><div id=b "
             "style='position:absolute;left:0;top:0;width:20px;height:20px;background:blue'></div>",
             200, 200);
    Surface* s = pu_paint(p, 1, 0, 0, NULL);
    CHECK(at(s, 5, 5) == B && at(s, 30, 30) == R);
    surface_free(s);
    Element *a = page_id(p, "a"), *b = page_id(p, "b");
    el_set(a, A_style, S("position:relative;z-index:1;width:50px;height:50px;background:lime"));
    node_remove(&b->n);
    page_update(p);
    s = pu_paint(p, 1, 0, 0, NULL);
    CHECK(at(s, 5, 5) == G);
    CHECK(hit_test(p->l, 5, 5).node == &a->n);
    surface_free(s);
    paint_invalidate(p->l, NULL);
    CHECK(hit_test(p->l, 5, 5).node == &a->n);
    pu_free(p);
    p            = load("<p style='margin:0;color:#000'>iiii</p>", 200, 200);
    PaintHooks h = {.ud = p, .selection = selected};
    s            = pu_paint(p, 1, 0, 0, &h);
    CHECK(near(at(s, 1, 1), 0xB3D7FF, 3) && at(s, 100, 5) == W);
    surface_free(s);
    s         = surface_new(40, 40);
    Canvas* c = canvas_new(s);
    canvas_clear(c, (Color){1, 1, 1, 1});
    paint_page(p->l, c,
               &(PaintOpts){.scale       = 2,
                            .clip        = {0, 0, 20, 20},
                            .caret_on    = true,
                            .caret       = {5, 0, 1, 15},
                            .caret_color = {1, 0, 0, 1}});
    canvas_free(c);
    CHECK(at(s, 10, 10) == R && at(s, 11, 10) == R && at(s, 13, 3) == W);
    surface_free(s);
    pu_free(p);
    EXPECT("<input type=checkbox checked style='margin:0;width:40px;height:40px;display:block'>",
           {3, 5, 0x0075FF}, {16, 26, W}, {45, 5, W});
    EXPECT("<input type=radio checked "
           "style='margin:0;width:40px;height:40px;display:block;accent-color:red'>",
           {20, 20, R}, {6, 20, W}, {1, 1, W});
    EXPECT("<progress value=.5 style='display:block;width:100px;height:20px'></progress>",
           {20, 10, 0x0075FF}, {80, 10, 0xEFEFEF}, {20, 2, W});
    EXPECT("<progress value=.5 style='display:block;width:100px;height:20px;border:2px solid "
           "red;background:lime'></progress>",
           {20, 10, 0x0075FF}, {20, 3, 0x0075FF}, {80, 10, G}, {1, 1, R});
    EXPECT("<progress value=.5 style='appearance:none;display:block;width:100px;height:20px'>"
           "</progress>",
           {20, 1, 0x0075FF}, {80, 10, 0xEFEFEF});
    EXPECT("<input type=color value='#00ff00' style='appearance:none;display:block;width:60px;"
           "height:30px;margin:0;padding:0;border:5px solid red'>",
           {30, 15, G}, {2, 15, R});
    EXPECT("<button style='display:block;width:60px;height:30px'></button>", {30, 15, 0xEFEFEF},
           {30, 0, 0x767676}, {30, 1, 0xEFEFEF});
    EXPECT(
        "<button style='display:block;width:60px;height:30px;border:0;background:lime'></button>",
        {30, 15, G}, {0, 0, G});
    EXPECT("<input type=range value=100 style='appearance:none;display:block;margin:20px 0;"
           "width:100px;height:4px;background:lime'>",
           {20, 22, G}, {92, 22, 0x0075FF}, {92, 16, 0x0075FF}, {20, 16, W});
    EXPECT("<input type=range value=0 style='appearance:none;display:block;margin:20px 0;"
           "width:100px;height:4px;background:none;accent-color:red'>",
           {8, 16, R}, {40, 22, W});
#define KNOB                                                                                       \
    "<style>input{display:block;margin:20px 0;width:100px;height:4px;appearance:none;"             \
    "background:lime}input::-webkit-slider-thumb{appearance:none;width:20px;height:12px;"          \
    "background:red}</style>"
    EXPECT(KNOB "<input type=range value=50>", {41, 17, R}, {59, 27, R}, {38, 22, G}, {61, 22, G},
           {50, 14, W}, {50, 29, W});
    EXPECT(KNOB "<input type=range value=0 dir=rtl>", {81, 22, R}, {99, 22, R}, {78, 22, G});
    EXPECT(KNOB "<style>input::-webkit-slider-runnable-track{background:blue;height:20px;"
                "padding:0 10px}input::-webkit-slider-thumb{margin-top:4px}</style>"
                "<input type=range value=100>",
           {5, 14, B}, {5, 30, B}, {69, 18, B}, {71, 18, R}, {89, 27, R}, {95, 22, B}, {80, 14, B});
    EXPECT(
        "<style>input{-webkit-appearance:none;display:block;margin:20px 0;width:100px;height:4px;"
        "background:transparent}input::-webkit-slider-runnable-track{height:4px;background:blue}"
        "input::-webkit-slider-thumb{-webkit-appearance:none;width:20px;height:20px;"
        "margin-top:-8px;border-radius:50%;background:red}</style><input type=range value=50>",
        {50, 22, R}, {50, 14, R}, {50, 29, R}, {41, 13, W}, {10, 22, B}, {90, 22, B}, {10, 17, W});
#undef KNOB
}

/**
 * Mark the whole text of every box (PaintHooks.highlights).
 * @param ud (void*)
 * @param t (Box*)
 * @param out (PaintMark*)
 * @param max (int)
 * @return (int)
 */
static int marked(void* ud, Box* t, PaintMark* out, int max) {
    UNUSED(ud);
    *out = (PaintMark){0, (u32)t->text.n, atom(S("h"))};
    return max > 0;
}

/**
 * Check that a custom highlight covers the box of the text as a background on it does, and the
 * selection the whole line.
 * @return (void)
 */
static void highlights(void) {
    Page* p = load("<style>div{font:20px/40px Ahem;color:transparent}::highlight(h){background:red}"
                   "</style><div>XX</div>",
                   100, 100);
    PaintHooks h[2] = {{.ud = p, .highlights = marked}, {.ud = p, .selection = selected}};
    for (int i = 0; i < 2; i++) {
        Surface* s = pu_paint(p, 1, 0, 0, &h[i]);
        CHECK((at(s, 5, 4) == W) == !i && (at(s, 5, 35) == W) == !i);
        CHECK(at(s, 5, 20) != W && at(s, 45, 20) == W);
        surface_free(s);
    }
    pu_free(p);
}

/**
 * Check that any property of backgrounds and borders takes the native look from a control, and that
 * a menulist-button never has it.
 * @return (void)
 */
static void plain_controls(void) {
    static const char* const same[][2] = {
        {"<button style='%sbackground-color:buttonface'>",
         "<button style='%sbackground-size:auto'>"},
        {"<button style='%sbackground-color:buttonface'>",
         "<button style='%sborder-image-slice:1'>"},
        {"<select style='%sappearance:menulist-button;background-color:field'>",
         "<select style='%sappearance:menulist-button'>"},
    };
    for (size_t i = 0; i < ARRAY_LEN(same); i++) {
        Surface* s[2];
        for (int k = 0; k < 2; k++) {
            Buf b = {0};
            buf_printf(&b, same[i][k], "display:block;width:60px;height:30px;");
            buf_putc(&b, 0);
            Page* p = load(b.p, 100, 50);
            s[k]    = pu_paint(p, 1, 0, 0, NULL);
            pu_free(p);
            buf_free(&b);
        }
        bool eq = true;
        for (int y = 0; y < 40; y++)
            for (int x = 0; x < 80; x++)
                eq &= at(s[0], x, y) == at(s[1], x, y);
        CHECK(eq);
        surface_free(s[0]);
        surface_free(s[1]);
    }
}

/**
 * Test the box painter; an argument is a seed, or a page file, to check alone.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1) {
        int n = 0;
        Buf b = {0};
        if (!file_read(argv[1], &b))
            return random_page((u32)strtoul(argv[1], NULL, 10), &n, true) > 0;
        buf_putc(&b, 0);
        n = check_page(b.p, argv[1], &n);
        buf_free(&b);
        return n > 0;
    }
    pixels();
    effects();
    modern();
    order();
    hits();
    many_fonts();
    rest();
    highlights();
    plain_controls();
    chaos(getenv("PAINT_FUZZ") ? atoi(getenv("PAINT_FUZZ")) : 150);
    agree(getenv("PAINT_FUZZ") ? atoi(getenv("PAINT_FUZZ")) : 150);
    TEST_DONE();
}
