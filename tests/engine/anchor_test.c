#include "input_page.h"

#define PAGE "<style>*{margin:0;padding:0;border:0}body{height:2000px}"
#define AT(id, x, y, w, h) JS("around(" id ")", #x " " #y " " #w " " #h)
#define AROUND                                                                                     \
    "<script>around = e => { const r = e.getBoundingClientRect();"                                 \
    "return [r.x, r.y, r.width, r.height].map(Math.round).join(' ') }</script>"

/**
 * Check anchor(), anchor-size(), position-area and anchor-center.
 * @return (void)
 */
static void t_places(void) {
    load(AROUND PAGE
         "#a{anchor-name:--a;position:absolute;left:300px;top:200px;width:100px;height:50px}"
         "#b,#c,#d,#e{position:absolute;position-anchor:--a}"
         "#b{left:calc(anchor(right) + 5px);top:anchor(--a 50%);width:anchor-size(height);"
         "height:20px}"
         "#c{position-area:top;width:140px;height:30px}"
         "#d{position-area:bottom span-right;width:10px;height:10px}"
         "#e{justify-self:anchor-center;top:0;width:20px;height:20px}"
         "#f{position:absolute;left:anchor(--no left, 7px);top:anchor(--no top);width:1px;"
         "height:1px}</style>"
         "<div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div>"
         "<div id=f></div>");
    AT("b", 405, 225, 50, 20);
    AT("c", 280, 170, 140, 30);
    AT("d", 300, 250, 10, 10);
    AT("e", 340, 0, 20, 20);
    CHECK((int)rect("f").x == 7);
    js("a.style.left = '500px'");
    AT("c", 480, 170, 140, 30);
    js("a.style.transform = 'translateY(100px)'");
    AT("c", 480, 270, 140, 30);
    js("a.style.anchorName = 'none'");
    AT("e", 390, 0, 20, 20);
}

/**
 * Check that a box takes the option that has room, stays with it as long as it can, and goes with
 * what scrolls.
 * @return (void)
 */
static void t_options(void) {
    load(AROUND PAGE
         "#a{anchor-name:--a;position:absolute;left:300px;top:500px;width:100px;height:50px}"
         "#b{position:fixed;position-anchor:--a;position-area:bottom;width:100px;height:80px;"
         "position-try-fallbacks:flip-block}"
         "#c{position:fixed;left:9999px;width:10px;height:10px;position-try:--there}"
         "@position-try --there{left:anchor(--a left);top:3px}</style>"
         "<div id=a></div><div id=b></div><div id=c></div>");
    AT("b", 300, 420, 100, 80);
    AT("c", 300, 3, 10, 10);
    settle();
    js("scrollTo(0, 200)");
    settle();
    AT("b", 300, 220, 100, 80);
    js("scrollTo(0, 450)");
    settle();
    AT("b", 300, 100, 100, 80);
    js("const s = document.styleSheets[1].cssRules; s[s.length - 1].style.left = '11px'");
    settle();
    AT("c", 11, 3, 10, 10);
}

/**
 * Check that a name in a shadow tree is not that of another one, and that one around it is seen.
 * @return (void)
 */
static void t_shadow(void) {
    load(AROUND PAGE "section{height:50px}#o{anchor-name:--o;width:70px;height:10px}"
                     "</style><div id=o></div><section id=x></section><section id=y></section>"
                     "<script>for (const h of [x, y]) h.attachShadow({mode: 'open'}).innerHTML = "
                     "'<style>#a{anchor-name:--a;width:30px;height:20px}#b,#c{position:absolute;"
                     "top:anchor(--a bottom);width:5px;height:5px}#c{width:anchor-size(--o width)}"
                     "</style><div id=a></div><div id=b></div><div id=c></div>'</script>");
    JS("around(x.shadowRoot.getElementById('b'))", "0 30 5 5");
    JS("around(y.shadowRoot.getElementById('b'))", "0 80 5 5");
    JS("around(y.shadowRoot.getElementById('c'))", "0 80 70 5");
}

/**
 * Check that auto margins, as popovers have them, count for nothing beside an anchor.
 * @return (void)
 */
static void t_margins(void) {
    load(AROUND PAGE "#a{anchor-name:--a;position:absolute;left:300px;top:200px;width:100px;"
                     "height:50px}#b{position:absolute;position-anchor:--a;margin:auto;width:40px;"
                     "height:20px;inset:0;position-area:bottom}</style>"
                     "<div id=a></div><div id=b></div>");
    AT("b", 330, 250, 40, 20);
}

/**
 * Check popovers, which stand beside what opened them, and position-visibility.
 * @return (void)
 */
static void t_popover(void) {
    load(AROUND PAGE "[popover]{position-area:bottom span-right;width:80px;height:40px}"
                     "#s{width:200px;height:100px;overflow:auto}"
                     "#in{anchor-name:--in;width:50px;height:20px;margin-bottom:900px}"
                     "#t{position:absolute;position-anchor:--in;position-area:right;width:30px;"
                     "height:20px}</style>"
                     "<div id=p popover>x</div><div id=s><div id=in></div></div><div id=t></div>"
                     "<button id=o popovertarget=p style='position:absolute;left:400px;top:300px;"
                     "width:60px;height:30px'>o</button>");
    click("o");
    settle();
    AT("p", 400, 330, 80, 40);
    AT("t", 50, 0, 30, 20);
    over("t");
    js("s.scrollTop = 300");
    settle();
    CHECK(box_of(&el("t")->n)->unseen);
    at(60, 5);
    js("s.scrollTop = 10");
    settle();
    CHECK(!box_of(&el("t")->n)->unseen);
    js("s.scrollTop = 300");
    settle();
    CHECK(box_of(&el("t")->n)->unseen);
    js("t.style.positionArea = 'none'");
    settle();
    CHECK(!box_of(&el("t")->n)->unseen);
    js("t.style.positionArea = ''");
    settle();
    CHECK(box_of(&el("t")->n)->unseen);
    js("t.style.position = 'static'");
    settle();
    CHECK(!box_of(&el("t")->n)->unseen);
    js("document.querySelector('style').remove()");
    settle();
}

/**
 * Check scroll(), view(), ranges, keyframes in ranges and a named timeline.
 * @return (void)
 */
static void t_scrolling(void) {
    load(AROUND PAGE
         "div{animation:k linear both}@keyframes k{from{opacity:0}to{opacity:1}}"
         "#a{animation-timeline:scroll()}"
         "#b{position:absolute;top:1000px;height:100px;width:100px;animation-timeline:view()}"
         "#c{position:absolute;top:1000px;height:100px;width:100px;animation-timeline:view();"
         "animation-range:entry 0% entry 100%}"
         "#d{position:absolute;top:1000px;height:100px;width:100px;animation-name:n;"
         "animation-timeline:view()}"
         "@keyframes n{entry 0%{opacity:0}entry 100%{opacity:1}exit 0%{opacity:1}"
         "exit 100%{opacity:0}}"
         "#e{animation:none;scroll-timeline:--s;height:100px;overflow:auto}"
         "#f{height:300px;animation-timeline:--s}"
         "#g{animation-timeline:--nobody}</style>"
         "<div id=a></div><div id=b></div><div id=c></div><div id=d></div>"
         "<div id=e><div id=f></div></div><div id=g></div>");
#define SEEN(id, want) JS("getComputedStyle(" id ").opacity", want)
    SEEN("a", "0");
    SEEN("b", "0");
    SEEN("f", "0");
    SEEN("g", "1");
    js("scrollTo(0, 700)");
    settle();
    SEEN("a", "0.5");
    SEEN("b", "0.428571");
    SEEN("c", "1");
    SEEN("d", "1");
    js("scrollTo(0, 450)");
    settle();
    SEEN("c", "0.5");
    SEEN("d", "0.5");
    js("scrollTo(0, 1050)");
    settle();
    SEEN("d", "0.5");
    js("e.scrollTop = 50");
    settle();
    SEEN("f", "0.25");
    js("scrollTo(0, 1e6)");
    settle();
    SEEN("a", "1");
    js("a.style.animation = 'k linear both'");
    settle();
    JS("a.style.animationTimeline", "auto");
    SEEN("a", "1");
#undef SEEN
}

/**
 * Check ScrollTimeline and ViewTimeline: the times they tell, what they drive, and what is refused.
 * @return (void)
 */
static void t_script(void) {
    load(AROUND PAGE
         "#b{position:absolute;top:1000px;height:100px;width:100px}</style>"
         "<div id=a></div><div id=b></div>"
         "<script>const st = new ScrollTimeline(), vt = new ViewTimeline({subject: b}),"
         "k = {opacity: [0, 1]}, now = e => getComputedStyle(e).opacity,"
         "x = a.animate(k, {timeline: st, duration: 700}), ends = [],"
         "y = b.animate(k, {timeline: vt, rangeStart: 'entry 0%', rangeEnd: {rangeName: "
         "'entry', offset: CSS.percent(100)}, fill: 'both'});"
         "x.onfinish = () => ends.push(String(x.currentTime));"
         "function no(f) { try { f(); return 'fine' } catch (e) { return e.name } }"
         "</script>");
    settle();
    JS("String(st.currentTime)", "0%");
    JS("st.source === document.documentElement && st.axis + st.duration", "block100%");
    JS("vt.startOffset + ' ' + vt.endOffset", "400px 1100px");
    JS("now(a) + now(b)", "00");
    js("scrollTo(0, 700)");
    settle();
    JS("st.currentTime.value + st.currentTime.unit", "50percent");
    JS("now(a) + ' ' + x.currentTime + ' ' + x.playState", "0.5 50% running");
    JS("now(b)", "1");
    JS("x.effect.getComputedTiming().duration + ' ' + x.effect.getTiming().duration", "100% 700");
    JS("y.rangeEnd.rangeName + ' ' + y.rangeEnd.offset", "entry 100%");
    js("scrollTo(0, 450)");
    settle();
    JS("now(b)", "0.5");
    js("scrollTo(0, 1e6)");
    settle();
    settle();
    JS("x.playState + ends", "finished100%");
    js("scrollTo(0, 350)");
    settle();
    JS("now(a) + x.playState", "0.25running");
    js("x.pause()");
    settle();
    js("scrollTo(0, 700)");
    settle();
    JS("now(a) + x.playState", "0.25paused");
    js("x.play(); x.reverse()");
    settle();
    js("scrollTo(0, 350)");
    settle();
    JS("now(a)", "0.75");
    js("x.cancel()");
    settle();
    JS("now(a) + x.playState", "1idle");
    JS("no(() => { y.currentTime = 5 })", "TypeError");
    JS("no(() => { y.rangeStart = 'nowhere 5%' })", "TypeError");
    JS("no(() => { y.rangeStart = 'inherit' })", "TypeError");
    JS("no(() => new ViewTimeline({subject: b, inset: '1px 2px 3px'}))", "TypeError");
    JS("no(() => new CSSUnitValue(1, 'mile'))", "TypeError");
    js("y.timeline = null; b.remove()");
    settle();
    JS("String(vt.currentTime) + vt.source", "nullnull");
}

/**
 * Check that a pinned subject is in view for as long as it is pinned.
 * @return (void)
 */
static void t_sticky(void) {
    load(AROUND PAGE "section{height:1000px;margin-top:600px}#p{position:sticky;top:0;height:600px}"
                     "body{margin:0}</style><section><div id=p></div></section>"
                     "<script>const t = new ViewTimeline({subject: p})</script>");
    JS("t.startOffset + ' ' + t.endOffset", "0px 1600px");
    js("scrollTo(0, 800)");
    settle();
    JS("String(t.currentTime)", "50%");
}

/**
 * Check that numbers beyond all pages end, where sticky subjects are looked for step by step.
 * @return (void)
 */
static void t_far(void) {
    load(AROUND PAGE
         "#p{position:sticky;top:0;height:60px}</style><section style='height:900px'>"
         "<div id=p></div></section><script>"
         "const far = i => new ViewTimeline({subject: p, inset: i}).currentTime</script>");
    js("for (const n of ['1e13px', '-1e15px 1e16px', '1e30px', '-1e38px 9e37%']) far(n)");
    js("p.style.top = '1e30px'; far('1e30px'); p.style.top = '-1e20%'; far('auto 1e17px')");
    JS("1 + 1", "2");
}

/**
 * Check a box by an anchor whose first line has a style: layout keeps what it makes of the two.
 * @return (void)
 */
static void t_first_line(void) {
    load(AROUND PAGE
         "#a{anchor-name:--a;width:100px;height:50px}"
         "#b,#c{position:absolute;left:anchor(--a right);width:60px;font-size:20px;line-height:1}"
         "#b::first-line,#c::first-line{font-size:40px}</style><div id=a></div>"
         "<div id=b>a b c d e f g h</div><div id=c>a b c</div>");
    for (int i = 0; i < 40; i++) {
        js("a.style.width = 100 + Math.random() * 9 + 'px'; b.style.color = b.style.color ? '' : "
           "'red'; c.textContent += 'x '");
        page_update_rendering(P);
    }
    CHECK(rect("b").h >= 60 && rect("b").h < 200);
}

/**
 * Check that a paragraph of one endless word in many pieces does not take time beyond measure.
 * @return (void)
 */
static void t_endless_word(void) {
    load(AROUND PAGE "p{hyphens:auto;width:300px}</style><p lang=en id=p></p><script>"
                     "p.innerHTML = '<b>hyphenationhyphenation</b>'.repeat(4000)</script>");
    const f64 from = now_ms();
    CHECK(rect("p").h > 0);
    CHECK(now_ms() - from < 5000);
}

/**
 * Check timelines whose element goes to another document and dies there, or dies in its own.
 * @return (void)
 */
static void t_leaving(void) {
    load(AROUND PAGE "div{height:50px;overflow:auto}i{display:block;height:200px}</style>"
                     "<b id=x>x</b><b id=y>y</b>");
    js("const kf = {opacity: [0, 1]};"
       "const make = () => { const d = document.createElement('div');"
       "d.append(document.createElement('i')); document.body.append(d); return d }");
    for (int i = 0; i < 12; i++) {
        js("(() => { const d = make(), e = make(), o = "
           "document.implementation.createHTMLDocument();"
           "x.animate(kf, {timeline: new ScrollTimeline({source: d})});"
           "y.animate(kf, {timeline: new ViewTimeline({subject: e.firstChild})});"
           "o.body.append(d); e.remove() })()");
        settle();
        js_gc(browser_runtime(B));
        settle();
    }
    JS("x.getAnimations().every(a => a.timeline.currentTime === null)", "true");
    js("for (const a of document.getAnimations()) a.cancel()");
    settle();
    JS("document.getAnimations().length", "0");
}

/**
 * Check that a page at rest stays at rest: scroll-driven animations ask for no frames.
 * @return (void)
 */
static void t_rest(void) {
    load(AROUND PAGE "#a{animation:k linear both;animation-timeline:scroll()}"
                     "@keyframes k{to{opacity:0}}</style><div id=a>x</div>");
    for (int i = 0; i < 5; i++) {
        os_sleep(20);
        settle();
    }
    CHECK(page_next_wake(P) > now_ms() + 200);
}

/**
 * Lay out, scroll and point at pages with random values of the properties of both features.
 * @return (void)
 */
static void t_fuzz(void) {
    static const char* const parts[] = {
        "position:absolute;",
        "position:fixed;",
        "position-anchor:--a;",
        "position-anchor:--b;",
        "anchor-name:--a;",
        "anchor-name:--b,--a;",
        "anchor-scope:all;",
        "position-area:top left;",
        "position-area:self-end span-all;",
        "position-area:center;",
        "position-try:most-width flip-block,flip-start,--t flip-x,--u;",
        "position-visibility:no-overflow;",
        "left:anchor(right);",
        "right:calc(anchor(--b 30%,1px)*1e9);",
        "top:max(anchor(top),anchor(--a self-end,3px));",
        "bottom:anchor(outside,anchor(--c end));",
        "width:anchor-size(--b height);",
        "min-height:calc(anchor-size(width)/0);",
        "align-self:anchor-center;",
        "writing-mode:vertical-rl;",
        "direction:rtl;",
        "display:none;",
        "display:contents;",
        "display:flex;",
        "display:inline;",
        "columns:2;",
        "overflow:scroll;",
        "overflow-x:clip;",
        "height:900px;",
        "width:40px;",
        "transform:scale(0) rotate(9deg);",
        "animation:k linear both;",
        "animation:k 1s infinite reverse,n 2s 3;",
        "animation-timeline:view(inline 10px -200%);",
        "animation-timeline:scroll(self x),--s;",
        "animation-timeline:--s;",
        "animation-range:exit 200% entry -3px;",
        "animation-range:contain calc(1px + 5%) scroll;",
        "scroll-timeline:--s,--r x;",
        "view-timeline:--s inline auto 9%;",
        "timeline-scope:--s;",
        "scroll-padding:50%;",
        "position:sticky;top:5px;bottom:30%;",
        "position:sticky;top:1e20px;",
        "view-timeline:--s;view-timeline-inset:1e15px -1e16px;",
        "margin:auto;inset:0;",
        "hyphens:auto;width:9px;"};
    static const char* const acts[] = {
        "e%u.animate({opacity:[0,1]},{timeline:new ViewTimeline({subject:e%u}),rangeEnd:'exit'})",
        "e%u.animate({height:['9px','9em']},{timeline:new "
        "ScrollTimeline({source:e%u}),duration:9})",
        "e%u.getAnimations().map(a => a.timeline = new ViewTimeline({subject:e%u, inset:'9%%'}))",
        "e%u.getAnimations().map((a, i) => [_ => a.reverse(), _ => a.finish(), _ => a.pause()][i "
        "%% "
        "3]()); e%u.remove()",
        "document.getAnimations().map(a => a.effect = new KeyframeEffect(e%u, {top:['0','9px']}, "
        "9)); e%u.remove()",
        "document.getAnimations().map(a => [a.startTime = a.startTime, a.currentTime, "
        "a.rangeStart, "
        "a.timeline && a.timeline.currentTime, a.playbackRate = -2]); e%u.append(e%u)",
        "for (const a of e%u.getAnimations()) a.timeline = e%u.timeline || document.timeline"};
    static const char* const tags[] = {"div", "span", "div popover=manual", "p",
                                       "input type=range"};
    u32 r                           = 4711;
#define RND() (r = r * 1664525 + 1013904223, r >> 8)
    const int rounds = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 60;
    for (int i = 0; i < rounds; i++) {
        Buf b = {0};
        buf_puts(&b, S("<style>@position-try --t{left:anchor(--b left);inset-block-end:2px}"
                       "@position-try --u{position-area:end;width:9px}"
                       "input::-webkit-slider-thumb{position:absolute;anchor-name:--b;width:9%}"
                       "input:hover::-webkit-slider-runnable-track{display:none}"
                       "p::first-line{font-size:30px}div::first-letter{float:left}"
                       "@keyframes k{entry 5%{width:9px}to{transform:none;height:99px}}"
                       "@keyframes n{exit 0%,cover 300%{opacity:0;left:4px}}</style>"));
        for (int k = 0; k < 9; k++) {
            buf_printf(&b, "<%s id=e%d style='", tags[RND() % ARRAY_LEN(tags)], k);
            for (u32 n = RND() % 7; n--;)
                buf_puts(&b, str_c(parts[RND() % ARRAY_LEN(parts)]));
            buf_puts(&b, S("'>x"));
        }
        buf_putc(&b, 0);
        load(b.p);
        for (int k = 0; k < 5; k++) {
            Buf line = {0};
            buf_printf(&line, "e%u.style.cssText += '%s';", (u32)k,
                       parts[RND() % ARRAY_LEN(parts)]);
            const u32 one = RND() % 9;
            buf_printf(&line, "e%u.scrollTop = %u;", one, RND() % 300);
            buf_printf(&line, "scrollBy(9, %u);", RND() % 200);
            buf_printf(&line, "try{e%u.showPopover({source: ", RND() % 9);
            buf_printf(&line, "e%u})}catch(x){}", RND() % 9);
            buf_puts(&line, S("try{"));
            const char* act = acts[RND() % ARRAY_LEN(acts)];
            const u32 who   = RND() % 9;
            buf_printf(&line, act, who, RND() % 9);
            buf_puts(&line, S("}catch(x){}"));
            buf_putc(&line, 0);
            js(line.p);
            buf_free(&line);
            page_run(P, 20);
            const f32 x = (f32)(RND() % 800);
            at(x, (f32)(RND() % 600));
        }
        buf_free(&b);
    }
#undef RND
}

/**
 * Test anchor positioning and scroll-driven animations in a page.
 * @return (int)
 */
int main(void) {
    setup();
    t_places();
    t_options();
    t_shadow();
    t_margins();
    t_popover();
    t_scrolling();
    t_script();
    t_sticky();
    t_far();
    t_first_line();
    t_endless_word();
    t_leaving();
    t_rest();
    t_fuzz();
    teardown();
    TEST_DONE();
}
