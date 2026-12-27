#include "input_page.h"

static const char* const deeds[] = {
    "b.moveBefore(a, b.firstChild)",
    "b.parentNode.moveBefore(a, b)",
    "a.remove()",
    "b.append(a)",
    "a.replaceChildren()",
    "a.innerHTML = '<input autofocus><div class=s><p>x<p>y</div>'",
    "a.className = 'sdfn t'[Math.random() * 6 | 0]",
    "a.style.height = (Math.random() * 400 | 0) + 'px'",
    "a.style.display = a.style.display ? '' : 'none'",
    "a.style.position = ['', 'fixed', 'sticky', 'absolute'][Math.random() * 4 | 0]",
    "a.scrollTop = Math.random() * 500",
    "a.scrollBy({top: 200, behavior: 'smooth'})",
    "a.scrollIntoView({behavior: 'smooth'})",
    "a.focus()",
    "scrollBy(0, Math.random() * 800 - 300)",
    "a.showModal ? a.showModal() : a.showPopover()",
    "a.close ? a.close() : a.hidePopover()",
    "a.popover = a.popover ? null : 'manual'",
    "a.onfocus = () => b.remove()",
    "a.ontransitionstart = () => a.replaceWith(b)",
    "a.id = 'z', location.hash = location.hash == '#z' ? 'y' : 'z'",
    "document.getAnimations().forEach(x => x.finish())",
    "document.implementation.createHTMLDocument('').body.append(a)",
    "frames[0].document.body.append(a)",
    "b.append(frames[0].document.body.lastChild)",
    "a.autofocus = true, b.append(a)",
    "a.style.fontSizeAdjust = Math.random() * 1e40",
};

/**
 * Let a page do random things and draw in between.
 * @param seed (u32)
 * @return (void)
 */
static void one_page(u32 seed) {
    load("<style>.s{height:90px;overflow:auto;container-type:scroll-state}.d{display:contents}"
         ".f{float:left}.n{display:none}dialog,.t{transition:all .02s allow-discrete,overlay .02s "
         "allow-discrete}@container scroll-state(scrollable:top){p{color:red}}</style>"
         "<div class=s><p>1<p>2<div class=s><p>3<p>4</div></div><dialog><p>5</dialog>"
         "<iframe srcdoc='<input autofocus>'></iframe><div><button>6</button><div popover><p>7"
         "</div></div><div style='height:2000px'></div>");
    js("window.r = 1; Math.random = () => (r = r * 16807 % 2147483647) / 2147483647");
    u32 at = seed * 2654435761u + 1;
    for (int i = 0; i < 60; i++) {
        char code[512];
        at ^= at << 13, at ^= at >> 17, at ^= at << 5;
        snprintf(code, sizeof code,
                 "try { const all = document.body.querySelectorAll('*'), a = all[%u %% all.length],"
                 " b = all[%u %% all.length]; %s } catch (e) {}",
                 at >> 8, at >> 4 & 0xFFF, deeds[at % ARRAY_LEN(deeds)]);
        js(code);
        if (at & 0x10000)
            page_run(P, at >> 20 & 15);
        if (at & 0x20000)
            page_update_rendering(P);
        if (!(at >> 27)) {
            Surface* s = surface_new(400, 300);
            page_paint(P, s);
            surface_free(s);
        }
    }
    page_run(P, 40);
}

/**
 * Run random pages.
 * @return (int)
 */
int main(void) {
    const char* more = getenv("FUZZ");
    setup();
    for (u32 seed = 1; seed <= (more ? (u32)atoi(more) : 60); seed++)
        one_page(seed);
    CHECK(P != NULL);
    teardown();
    TEST_DONE();
}
