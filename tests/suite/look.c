#include "../../src/shell/shell.h"
#include "kit/kit.h"

/**
 * Serve a PNG of one color.
 * @param path (const char*)
 * @param w (int)
 * @param h (int)
 * @param rgb (u32)
 * @param keep (size_t) how many of its bytes, 0 for all
 * @return (void)
 */
static void serve_png(const char* path, int w, int h, u32 rgb, size_t keep) {
    Surface* s = surface_new(w, h);
    Buf b      = {0};
    for (int i = 0; i < s->stride * h; i++)
        s->px[i] = 0xff000000 | rgb;
    CHECK(png_encode(s, &b));
    serve_bytes(path, "image/png", str_sub(buf_str(&b), 0, keep ? keep : b.n));
    surface_free(s);
    buf_free(&b);
}

/**
 * Scroll containers: the inner one takes the wheel until its end, then the page goes on.
 * @return (void)
 */
static void containers(void) {
    show("<div id=o style='height:200px;width:300px;overflow:auto'><div id=i style='height:100px;"
         "overflow:auto'><p style='height:400px'>x</p></div><p style='height:600px'>y</p></div>"
         "<p style='height:3000px'>z</p>");
    ask("at #i");
    ask("wheel @ 0 80");
    expect("i.scrollTop > 0 && o.scrollTop == 0 && scrollY == 0", "true");
    js("i.scrollTop = 1e6");
    rest(400);
    ask("at #i");
    ask("wheel @ 0 50");
    expect("o.scrollTop > 0 && scrollY == 0", "true");
}

/**
 * overscroll-behavior: contain keeps the page still.
 * @return (void)
 */
static void overscroll(void) {
    show(
        "<div id=o style='height:100px;overflow:auto;overscroll-behavior:contain'><p style='height:"
        "300px'>x</p></div><p style='height:3000px'>z</p>");
    js("o.scrollTop = 1e6");
    ask("at #o");
    ask("wheel @ 0 300");
    rest(150);
    expect("scrollY", "0");
}

/**
 * A sticky header stays in sight, and its box in the picture is where the script says.
 * @return (void)
 */
static void sticky(void) {
    show("<body style='margin:0'><p style='height:100px;margin:0'>x</p><div id=s style='position:"
         "sticky;top:0;height:40px;background:#f00'></div><p style='height:4000px'>y</p>");
    js("scrollTo(0, 50)");
    expect("s.getBoundingClientRect().top", "50");
    js("scrollTo(0, 1500)");
    expect("s.getBoundingClientRect().top", "0");
    expect_color("#s", .5f, .5f, 0xff0000);
}

/**
 * Fixed boxes, z-index and opacity put the right color on top.
 * @return (void)
 */
static void stacking(void) {
    show("<style>div{position:absolute;left:50px;top:50px;width:100px;height:100px}</style>"
         "<div style='background:#00f;z-index:2'></div><div id=t style='background:#0f0;z-index:3;"
         "opacity:.5'></div><div style='background:#f00;z-index:1'></div>");
    expect_color("#t", .5f, .5f, 0x008080);
}

/**
 * Themes that are switched by turning style elements off and on, and by their media.
 * @return (void)
 */
static void themes(void) {
    show("<style>#t{width:100px;height:40px;background:#00f}</style>"
         "<style id=dark>#t{background:#f00}</style><div id=t></div>");
    expect_color("#t", .5f, .5f, 0xff0000);
    js("dark.disabled = true");
    expect("dark.disabled && dark.sheet.disabled", "true");
    expect_color("#t", .5f, .5f, 0x0000ff);
    js("dark.disabled = false");
    expect_color("#t", .5f, .5f, 0xff0000);
    js("dark.media = 'print'");
    expect_color("#t", .5f, .5f, 0x0000ff);
}

/**
 * Zoom changes what a CSS pixel is, is kept for the site, and leaves other sites alone.
 * @return (void)
 */
static void zoom(void) {
    show("<div id=d style='width:100px;height:20px;background:#f00'></div>");
    Rect before = place("#d");
    command(CMD_ZOOM_IN);
    command(CMD_ZOOM_IN);
    Rect after = place("#d");
    CHECK(after.w > before.w * 1.15f);
    expect("d.getBoundingClientRect().width", "100");
    go("~b~/r?body=other");
    see("zoom=1.00");
    go("~h~/r?body=again");
    CHECK(!has(ask("state"), "zoom=1.00"));
    command(CMD_ZOOM_RESET);
    see("zoom=1.00");
}

/**
 * Zooming in and out has its limits.
 * @return (void)
 */
static void zoom_limits(void) {
    show("<p id=p>text</p>");
    for (int i = 0; i < 30; i++)
        command(CMD_ZOOM_IN);
    CHECK(place("#p").h < 400);
    ask("shot ~dir~/zoom.png");
    for (int i = 0; i < 60; i++)
        command(CMD_ZOOM_OUT);
    CHECK(place("#p").h > 1);
    ask("shot ~dir~/zoom.png");
    command(CMD_ZOOM_RESET);
    see("zoom=1.00");
}

/**
 * Dark mode reaches media queries, light-dark() and color-scheme, and goes away again.
 * @return (void)
 */
static void dark(void) {
    show("<style>:root{color-scheme:light dark}#a{background:light-dark(#fff,#123456)}"
         "@media(prefers-color-scheme:dark){#b{background:#654321}}</style><p id=a>a</p><p id=b>b"
         "</p><script>matchMedia('(prefers-color-scheme:dark)').onchange = e => document.title = "
         "e.matches</script>");
    ask("dark 1");
    expect("document.title + getComputedStyle(b).backgroundColor", "truergb(101, 67, 33)");
    expect_color("#a", .9f, .5f, 0x123456);
    ask("dark 0");
    expect("document.title + getComputedStyle(a).backgroundColor", "falsergb(255, 255, 255)");
}

/**
 * Find in page counts, wraps around, sees through tags and accents, and says when there is nothing.
 * @return (void)
 */
static void find(void) {
    show("<p>Needle one</p><p style='margin-top:3000px'>two nee<b>dle</b></p><p "
         "style='display:none'>"
         "needle</p><p>NEEDLE \xC3\xA9t\xC3\xA9</p>");
    command(CMD_FIND);
    type("needle");
    see("find=1(1/3)");
    key("cr");
    see("find=1(2/3)");
    expect("scrollY > 1000", "true");
    key("cr");
    key("cr");
    see("find=1(1/3)");
    ask("edit selectAll");
    type("nothing here");
    see("(0/0)");
    ask("edit selectAll");
    type("ete");
    see("find=1(1/1)");
    key("esc");
    see("find=0");
}

/**
 * Finding one letter in a very long page neither hangs nor counts for ever.
 * @return (void)
 */
static void find_huge(void) {
    show("<div id=d></div><script>d.textContent = 'e '.repeat(300000)</script>");
    command(CMD_FIND);
    type("e");
    see("find=1(1/");
    key("cr");
    key("esc");
    see("find=0");
}

/**
 * Tables: spans over each other, no cells, and percentages.
 * @return (void)
 */
static void tables(void) {
    show(
        "<table id=t border=1 style='border-collapse:collapse'><tr><td colspan=0>a<td rowspan=65534"
        ">b<tr><td colspan=1000>c<tr></table><table id=u width=100%><col style='width:25%'><col>"
        "<tr><td id=q>1<td>2</table><table id=e></table>");
    expect("Math.abs(q.offsetWidth / u.offsetWidth - .25) < .02", "true");
    expect("e.offsetHeight", "0");
    expect("t.rows.length", "3");
}

/**
 * A table of 5,000 rows is laid out and can be scrolled to its end.
 * @return (void)
 */
static void big_table(void) {
    show("<table id=t></table><script>t.innerHTML = [...Array(5000).keys()].map(i => `<tr><td>${i}"
         "<td>${i * i}<td>text ${i}`).join('')</script>");
    js("scrollTo(0, 1e9)");
    expect("t.rows[4999].getBoundingClientRect().bottom <= innerHeight", "true");
}

/**
 * Pictures of odd sizes: one pixel, very wide, stretched, contained.
 * @return (void)
 */
static void pictures(void) {
    serve_png("/one.png", 1, 1, 0xff0000, 0);
    serve_png("/wide.png", 20000, 1, 0x00ff00, 0);
    serve_png("/tall.png", 3, 9000, 0x0000ff, 0);
    show("<img id=a src=/one.png width=100 height=50><img id=b src=/wide.png width=200 height=50>"
         "<img id=c src=/tall.png width=50 height=100><img id=d src=/one.png style='width:100px;"
         "height:50px;object-fit:contain;background:#0ff'>");
    expect_color("#a", .5f, .5f, 0xff0000);
    expect_color("#b", .9f, .5f, 0x00ff00);
    expect_color("#c", .5f, .9f, 0x0000ff);
    expect_color("#d", .5f, .5f, 0xff0000);
    expect_color("#d", .05f, .5f, 0x00ffff);
    expect("[a, b, c].map(i => i.naturalWidth + 'x' + i.naturalHeight).join()",
           "1x1,20000x1,3x9000");
}

/**
 * Damaged pictures: cut off, empty, of another type, with a size that is a lie.
 * @return (void)
 */
static void damaged_pictures(void) {
    static const char bomb[] = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\x7f\xff\xff\xff\x7f\xff\xff\xff\x08\6"
                               "\0\0\0\0\0\0\0";
    serve_png("/cut.png", 64, 64, 0xff0000, 60);
    serve_bytes("/empty.png", "image/png", S(""));
    serve_bytes("/bomb.png", "image/png", str_n(bomb, sizeof bomb - 1));
    serve_bytes("/noise.jpg", "image/jpeg", S("\xff\xd8\xff\xe0 this is no picture at all"));
    serve_bytes("/noise.webp", "image/webp", S("RIFF\xff\xff\xff\xffWEBPVP8L\xff\xff\xff\xff/"));
    serve_bytes("/noise.gif", "image/gif", S("GIF89a\xff\xff\xff\xff\xff\xff\xff,\0\0"));
    serve_bytes("/lie.png", "text/html", S("<script>alert(1)</script>"));
    show("<body><script>window.n = 0; for (const u of ['empty.png', 'bomb.png', 'noise.jpg', "
         "'noise.webp',"
         " 'noise.gif', 'lie.png', 'cut.png', 'none.png']) { const i = new Image(); i.onload = "
         "i.onerror = e => { n++; window[u] = e.type }; i.src = '/' + u; document.body.append(i) }"
         "</script>");
    expect("n", "8");
    expect("['empty.png', 'bomb.png', 'noise.jpg', 'lie.png', 'none.png'].map(u => window[u])"
           ".join()",
           "error,error,error,error,error");
}

/**
 * A broken picture shows its alternative text and has the size it asks for.
 * @return (void)
 */
static void alt_text(void) {
    show("<img id=a alt='instead of it' src=/none.png><br><img id=b src=/none.png width=80 "
         "height=60>");
    expect("a.offsetWidth > 40 && b.offsetWidth == 80 && b.offsetHeight == 60", "true");
    Rect r = place("#a");
    CHECK(ink(picture(), r) > 20);
}

/**
 * A picture from data:, from blob:, and one that comes in slowly.
 * @return (void)
 */
static void picture_sources(void) {
    serve_png("/red.png", 40, 40, 0xff0000, 0);
    show("<img id=a width=40 height=40><canvas id=c width=40 height=40 hidden></canvas><svg "
         "id=s width=40 height=40><rect width=40 height=40 fill=lime></rect></svg><img id=b "
         "src=\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='40' "
         "height='40'%3E%3Crect width='40' height='40' fill='blue'/%3E%3C/svg%3E\">");
    js("fetch('/red.png').then(r => r.blob()).then(b => a.src = URL.createObjectURL(b))");
    expect_color("#a", .5f, .5f, 0xff0000);
    expect_color("#s", .5f, .5f, 0x00ff00);
    expect_color("#b", .5f, .5f, 0x0000ff);
}

/**
 * Fonts that are missing or damaged leave the text readable.
 * @return (void)
 */
static void fonts(void) {
    serve_bytes("/bad.woff2", "font/woff2", S("wOF2\0\1\0\0\0\0\xff\xff\xff\xff\xff\xff\xff\xff"));
    serve_bytes("/bad.ttf", "font/ttf", S("\0\1\0\0\xff\xff\0\0\0\0\0\0glyf\xff\xff\xff\xff"));
    show("<style>@font-face{font-family:A;src:url(/none.woff2)}@font-face{font-family:B;src:"
         "url(/bad.woff2),url(/bad.ttf)}#a{font:20px A,monospace}#b{font:20px B,monospace}#c{font:"
         "20px monospace}</style><span id=a>mmmiii</span><br><span id=b>mmmiii</span><br><span "
         "id=c>mmmiii</span>");
    expect(
        "Promise.allSettled([document.fonts.load('20px A'), document.fonts.load('20px B')]).then("
        "r => document.title = r.map(x => x.status)) && document.title",
        "rejected,rejected");
    expect("a.offsetWidth == c.offsetWidth && b.offsetWidth == c.offsetWidth", "true");
    const Surface* s = picture();
    CHECK(difference(s, place("#a"), place("#c")) < .02f);
}

/**
 * A font that takes long does not hide the text for ever.
 * @return (void)
 */
static void slow_font(void) {
    show("<style>@font-face{font-family:S;src:url('/r?hang=1&body=x');font-display:swap}#a{font:"
         "30px S,sans-serif}</style>");
    js("document.body.innerHTML = '<span id=a>MMMM</span>'");
    f64 end = now_ms() + 6000;
    while (ink(picture(), place("#a")) < 100)
        if (now_ms() > end)
            fail("the text does not show");
    go("~h~/r?body=next");
    expect("document.body.innerText", "next");
}

/**
 * Every script and emoji leaves ink on the screen: nothing is drawn as nothing.
 * @return (void)
 */
static void scripts(void) {
    show("<style>span{font-size:30px;display:inline-block}</style>"
         "<span id=a>\xE6\xBC\xA2\xE5\xAD\x97</span> <span id=b>\xD8\xA7\xD9\x84\xD8\xB3\xD9\x84"
         "\xD8\xA7\xD9\x85</span> <span id=c>\xE0\xA4\xB9\xE0\xA4\xBF\xE0\xA4\xA8\xE0\xA5\x8D\xE0"
         "\xA4\xA6\xE0\xA5\x80</span> <span id=d>\xF0\x9F\x98\x80</span> <span id=e>\xE0\xB9\x84"
         "\xE0\xB8\x97\xE0\xB8\xA2</span> <span id=f>e\xCC\x81</span>");
    const Surface* s = picture();
    for (char id[] = "#a"; id[1] <= 'f'; id[1]++)
        if (ink(s, place(id)) < 30)
            fail("nothing is drawn in %s", id);
    expect("f.offsetWidth < 25", "true");
}

/**
 * A page that runs from right to left begins at the right and scrolls to the left.
 * @return (void)
 */
static void right_to_left(void) {
    show("<body dir=rtl style='margin:0'><div id=d style='width:100px;height:20px;background:red'>"
         "</div><div id=o style='width:200px;overflow:auto'><div style='width:900px;height:10px'>"
         "</div></div>");
    expect("Math.abs(d.getBoundingClientRect().right - document.documentElement.clientWidth) < 1",
           "true");
    js("o.scrollLeft = -100");
    expect("o.scrollLeft", "-100");
}

/**
 * Mixed directions in one line, and numbers in it, come in the order people read.
 * @return (void)
 */
static void bidi(void) {
    show("<p id=p>abc <span id=h>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</span> <span id=n>123</span> "
         "<span id=g>\xD7\xA2\xD7\x95</span> def</p>");
    expect("(l => l(n) < l(h) && l(g) < l(n))(e => e.getBoundingClientRect().left)", "true");
}

/**
 * The page follows the size of the window.
 * @return (void)
 */
static void resize(void) {
    show("<div id=d style='width:50%;height:30px;background:red'></div><script>window.n = 0; "
         "onresize = () => n++</script>");
    ask("size 1300 800");
    expect("n > 0 && Math.abs(d.offsetWidth * 2 - document.body.offsetWidth) < 2", "true");
    ask("size 500 400");
    expect("innerWidth < 500", "true");
    ask("size 1000 700");
    expect_color("#d", .5f, .5f, 0xff0000);
}

/**
 * Smooth scrolling arrives, snapping snaps, and scrollIntoView crosses containers.
 * @return (void)
 */
static void scroll_api(void) {
    show("<div id=o style='height:100px;width:200px;overflow:auto;scroll-snap-type:y mandatory'>"
         "<p id=a style='height:100px;margin:0;scroll-snap-align:start'>a</p><p id=b style='height:"
         "100px;margin:0;scroll-snap-align:start'>b</p></div><p style='height:2000px'></p><div "
         "style='height:100px;overflow:auto'><p style='height:500px'></p><p id=z>z</p></div>");
    js("o.scrollTop = 60");
    expect("o.scrollTop", "100");
    js("z.scrollIntoView()");
    expect("(r => r.top >= 0 && r.bottom <= innerHeight)(z.getBoundingClientRect())", "true");
    js("scrollTo({top: 0, behavior: 'smooth'})");
    expect("scrollY", "0");
}

/**
 * Animations and transitions run and come to their end.
 * @return (void)
 */
static void motion(void) {
    show(
        "<style>@keyframes k{to{background:#0f0}}#a{width:50px;height:50px;background:#f00;"
        "animation:k .1s forwards}#b{width:50px;height:50px;background:#f00;transition:.1s}</style>"
        "<div id=a></div><div id=b></div><script>window.log = []; onanimationend = "
        "ontransitionend = e => log.push(e.type)</script>");
    js("b.offsetWidth; b.style.background = '#00f'");
    expect_color("#a", .5f, .5f, 0x00ff00);
    expect_color("#b", .5f, .5f, 0x0000ff);
    expect("log.sort().join()", "animationend,transitionend");
}

/**
 * Filters, clips, masks and blending of large boxes stay within reason.
 * @return (void)
 */
static void effects(void) {
    show("<div id=a style='width:300px;height:200px;background:red;filter:blur(500px)'></div>"
         "<div id=b style='width:100px;height:100px;background:red;clip-path:circle(50%)'></div>"
         "<div style='width:9000px;height:9000px;transform:rotate(3deg) scale(50);filter:blur(9px) "
         "drop-shadow(0 0 99px red);mix-blend-mode:difference'></div>");
    ask("shot ~dir~/effects.png");
    expect("document.readyState", "complete");
}

/**
 * A video that cannot be played is a dark box only when it has controls: one that lies over a page
 * as decoration leaves it to be seen.
 * @return (void)
 */
static void video_boxes(void) {
    show("<style>div{position:relative;width:200px;height:100px;background:#00ff00}"
         "video{position:absolute;left:0;top:0;width:200px;height:100px}</style>"
         "<div id=a><video src=/none.mp4 muted></video></div>"
         "<div id=b><video src=/none.mp4 controls></video></div>");
    expect_color("#a", .5f, .5f, 0x00ff00);
    expect_color("#b", .1f, .1f, 0x141414);
}

static const Case cases[] = {
    RUN("scroll containers", containers),
    RUN("overscroll", overscroll),
    RUN("sticky", sticky),
    RUN("stacking and opacity", stacking),
    RUN("themes switched by style elements", themes),
    RUN("zoom", zoom),
    RUN("zoom limits", zoom_limits),
    RUN("dark mode", dark),
    RUN("find in page", find),
    RUN("find one letter in much text", find_huge),
    RUN("tables", tables),
    RUN("table of 5,000 rows", big_table),
    RUN("pictures of odd sizes", pictures),
    RUN("damaged pictures", damaged_pictures),
    RUN("alternative text", alt_text),
    RUN("where pictures come from", picture_sources),
    RUN("damaged fonts", fonts),
    RUN("font that never comes", slow_font),
    RUN("scripts of the world", scripts),
    RUN("right-to-left page", right_to_left),
    RUN("mixed directions", bidi),
    RUN("window size", resize),
    RUN("scrolling by script", scroll_api),
    RUN("animations", motion),
    RUN("large effects", effects),
    RUN("video without controls", video_boxes),
    PAGE("element at a place in a shadow tree",
         "<div id=h style='width:100px;height:50px'></div><script>const s = "
         "h.attachShadow({mode: 'open'}); s.innerHTML = '<b style=\"display:block;height:50px\">x"
         "</b>'</script>",
         "((r, x, y) => [document.elementFromPoint(x, y).id, r.elementFromPoint(x, y).localName, "
         "r.elementsFromPoint(x, y)[0].localName].join())(h.shadowRoot, "
         "h.getBoundingClientRect().x + 5, h.getBoundingClientRect().y + 25)",
         "h,b,b"),
    PAGE("columns, floats, grid",
         "<div style='columns:3'><p id=a>a<p>b<p id=c>c</div><div "
         "style='display:grid;grid-template-columns:1fr 2fr'><i id=x>x</i><i id=y>y</i></div>",
         "c.getBoundingClientRect().left > a.getBoundingClientRect().left && "
         "Math.abs(y.offsetWidth - 2 * x.offsetWidth) < 3",
         "true"),
    PAGE("attributes that size, set later",
         "<table><tr><td>a<td>b<td>c<tr><td id=b>x</table><textarea id=t></textarea><input id=i>"
         "<div id=e></div><script>onload = () => { const old = [b, t, i, e].map(x => x.offsetWidth "
         "* x.offsetHeight); b.colSpan = 3; t.rows = 9; i.size = 50; e.contentEditable = true; "
         "window.grown = [b, t, i, e].every((x, n) => x.offsetWidth * x.offsetHeight > old[n]) }"
         "</script>",
         "grown", "true"),
    PAGE("container queries",
         "<style>#o{container-type:inline-size;width:300px}@container (width < "
         "400px){#i{color:rgb(1,2,3)}}</style><div id=o><p id=i>i</div>",
         "getComputedStyle(i).color", "rgb(1, 2, 3)"),
    PAGE("nesting, :has, layers",
         "<style>@layer a,b;@layer b{p{color:rgb(1,1,1)}}@layer a{p{color:"
         "rgb(2,2,2)}}div{&:has(b){i{color:rgb(3,3,3)}}}</style><p id=p>p</p><div><b></b><i id=i>i"
         "</i></div>",
         "getComputedStyle(p).color + getComputedStyle(i).color", "rgb(1, 1, 1)rgb(3, 3, 3)"),
    PAGE("text in vertical lines", "<p id=p style='writing-mode:vertical-rl'>vertical text here",
         "p.offsetHeight > p.offsetWidth", "true"),
    PAGE("ellipsis and clamp",
         "<p id=p style='width:50px;overflow:hidden;white-space:nowrap;"
         "text-overflow:ellipsis'>a long text that does not fit</p>",
         "p.scrollWidth > p.offsetWidth && p.offsetWidth == 50", "true"),
};

SUITE_MAIN("look", cases)
