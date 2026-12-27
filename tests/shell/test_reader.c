#include "../../src/shell/access.h"
#include "../../src/shell/article.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"
#include <math.h>

#define P                                                                                          \
    "<p>The keeper climbed the stairs every evening, lit the lamp, and wrote in the book what "    \
    "the "                                                                                         \
    "weather had been, how much oil was left, and which ships had passed since the morning.</p>"
#define P4 P P P P
#define P16 P4 P4 P4 P4

/**
 * Return the tab in front.
 * @return (Tab*)
 */
static Tab* front(void) { return win_tab(app.wins.p[0]); }

/**
 * Let pages load and what is due happen.
 * @param rounds (int)
 * @return (void)
 */
static void rest(int rounds) {
    for (int i = 0; i < rounds; i++) {
        app_pump(4);
        win_frame(app.wins.p[0], now_ms());
        os_sleep(2);
    }
}

/**
 * Show markup in the front tab as if it had come from an address of the web.
 * @param html (Str)
 * @param url (const char*)
 * @return (Tab*)
 */
static Tab* show(Str html, const char* url) {
    Tab* t = front();
    if (t->reader)
        reader_close(t);
    set_z(&t->url, str_c(url));
    page_load_html(t->page, html, str_c(url));
    page_run(t->page, 3000);
    reader_recheck(t);
    rest(3);
    return t;
}

/**
 * Check the result of a script in the page that shows.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(front()->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Give the command that shows or hides the reader.
 * @return (void)
 */
static void toggle(void) {
    win_command(app.wins.p[0], CMD_READER);
    rest(2);
}

/**
 * Test what of a page gets into the reader.
 * @return (void)
 */
static void contents(void) {
    Tab* t = show(
        S("<!DOCTYPE html><html lang=en><title>The Lamp - Example Site</title>"
          "<meta name=author content='By Ann Reed'>"
          "<meta property='article:published_time' content='2026-03-09T10:00:00Z'>"
          "<nav><a href=/>Home</a> <a href=/a>News</a></nav>"
          "<main><h1>The Lamp</h1><div class=share-bar><a href=/s>Share this</a></div>" P4
          "<h2 id=tools>Tools <a href='#tools'>#</a></h2>" P
          "<ul><li>Oil<li>A <b>brush</b><ul><li>Soft</ul></ul>"
          "<ol start=3><li>Third</ol><blockquote><p>Keep it burning.</p></blockquote>"
          "<pre><span class=k>int</span> main(void)\n  return 0;</pre>"
          "<table><caption>Oil</caption><tr><th>Day<th>Pints<tr><td>1<td>4</table>"
          "<figure><img src='data:image/gif;base64,R0lGODlhAQABAAAAACw=' width=300 height=200>Ann "
          "Reed"
          "<figcaption>The tower</figcaption></figure>" P
          "<div class='related-stories'><a href=/r>Ten more towers you have to see now</a></div>" P
          "<p>See <a href='/more?a=1' onclick='x()' style='color:red'>more</a>, "
          "<a href='#tools'>tools</a>, <a href='javascript:alert(1)'>bad</a> and "
          "<a href='data:text/html,x'>worse</a>.</p>"
          "<script>window.a=1</script><iframe src=/ad></iframe><p dir=rtl lang=ar>" P
          "</main><footer>Copyright, <a href=/t>terms</a></footer>"),
        "https://t.example/lamp");
    CHECK(t->article && !t->reader);
    toggle();
    CHECK(t->reader && t->page != tab_web_page(t));
    eval("location.href+document.title", "about:readerThe Lamp");
    eval("document.querySelector('h1').textContent+'|'+document.querySelectorAll('h1').length",
         "The Lamp|1");
    eval("document.querySelector('.by').textContent", "Ann Reed \xC2\xB7 9 March 2026");
    eval("document.querySelector('.host').textContent", "t.example");
    eval("document.querySelector('h2').textContent.trim()+document.querySelector('h2').id",
         "Toolstools");
    eval("document.querySelector('article>ul').textContent", "OilA brushSoft");
    eval("document.querySelector('ol').start", "3");
    eval("document.querySelector('blockquote>p').textContent", "Keep it burning.");
    eval("document.querySelector('pre>code').textContent", "int main(void)\n  return 0;");
    eval("document.querySelector('.table caption').textContent+document.querySelectorAll('td')."
         "length",
         "Oil2");
    eval("document.querySelector('figcaption').textContent", "The tower Ann Reed");
    eval("/Share|Home|Ten more|Copyright/.test(document.body.textContent)", "false");
    eval("[...document.querySelectorAll('article p a')].map(a=>a.getAttribute('href')).join()",
         "https://t.example/more?a=1,#tools,,");
    eval("document.querySelectorAll('script,iframe,style,link,[onclick],article [style]').length",
         "0");
    toggle();
    CHECK(!t->reader && t->page == tab_web_page(t));
}

/**
 * Test formulas: a drawing, and MathML with a fraction, an index and a bracket.
 * @return (void)
 */
static void formulas(void) {
    show(S("<title>Sums</title><h1>Sums</h1>" P4
           "<p>Here <mjx-container><svg width=2ex height=1ex viewBox='0 0 9 9' onload='x()' "
           "style='vertical-align: -0.5ex; background:url(//b.example)'><defs><path id=g "
           "d='M0 0H9V9z'/></defs><g fill=currentColor stroke='url(//b.example)'><use href='#g'/>"
           "<use href='//b.example#g'/><image href='//b.example'/><script>x()</script></g></svg>"
           "</mjx-container> and <math display=block><mrow><mo>(</mo><mfrac><mi>a</mi><msub><mi>b"
           "</mi><mn>2</mn></msub></mfrac><mo>)</mo><mo>-</mo><mi>c</mi></mrow></math> end.</p>"),
         "https://t.example/sums");
    toggle();
    CHECK(front()->reader);
    eval("document.querySelectorAll('svg path').length+' '+document.querySelectorAll('svg use,svg "
         "image,svg script,[onload],[stroke]').length",
         "1 0");
    eval("document.querySelector('svg').getAttribute('style')", "vertical-align:-0.5ex");
    eval("document.querySelector('.mx').textContent", "(ab2)\xE2\x88\x92"
                                                      "c");
    eval("document.querySelector('.frac').children.length+document.querySelector('.frac sub')."
         "textContent",
         "22");
    eval("document.querySelectorAll('.fence').length", "2");
}

/**
 * Test pages that have no article, and one that is made to break things.
 * @return (void)
 */
static void others(void) {
    Buf b = {0};
    buf_puts(&b, S("<title>News</title>"));
    for (int i = 0; i < 40; i++)
        buf_printf(&b, "<h3><a href=/n%d>A story about the harbor and the town, part %d</a></h3>",
                   i, i);
    Tab* t = show(buf_str(&b), "https://t.example/news");
    CHECK(!t->article);
    toggle();
    CHECK(!t->reader);
    b.n = 0;
    for (int i = 0; i < 3000; i++)
        buf_puts(&b, i % 3 ? S("<div>") : S("<span>"));
    buf_puts(&b, S(P16));
    for (int i = 0; i < 600; i++)
        buf_puts(&b, S("<table><tr><td><ul><li>x"));
    t = show(buf_str(&b), "https://t.example/deep");
    toggle();
    if (t->reader)
        toggle();
    CHECK(!t->reader);
    buf_free(&b);
    show(S(""), "https://t.example/empty");
    toggle();
    CHECK(!t->reader);
}

/**
 * Test the controls, and that the look is kept in the settings file, also when that is damaged.
 * @param dir (const char*)
 * @return (void)
 */
static void looks(const char* dir) {
    Tab* t = show(S("<title>Long</title><h1>Long</h1>" P16), "https://t.example/long");
    CHECK(t->article);
    toggle();
    eval("document.documentElement.className", "auto s2 serif");
    static const char* const acts[][2] = {
        {"size+", "auto s3 serif"}, {"theme2", "sepia s3 serif"}, {"font1", "sepia s3 sans"}};
    for (size_t i = 0; i < ARRAY_LEN(acts); i++) {
        Buf js = {0};
        buf_printf(&js, "document.querySelector('a[href$=\"=%s\"]').click()", acts[i][0]);
        buf_putc(&js, 0);
        eval(js.p, "undefined");
        buf_free(&js);
        rest(2);
        eval("document.documentElement.className", acts[i][1]);
    }
    for (int i = 0; i < 9; i++)
        win_command(app.wins.p[0], CMD_ZOOM_IN);
    CHECK(app.prof.set.reader_size == 5);
    win_command(app.wins.p[0], CMD_ZOOM_RESET);
    CHECK(app.prof.set.reader_size == READER_SIZE && page_zoom(t->page) == 1);
    toggle();
    app_free();
    Profile p;
    CHECK(profile_open(&p, dir, NULL));
    CHECK(p.set.reader_theme == 2 && p.set.reader_sans && p.set.reader_size == READER_SIZE);
    profile_close(&p);
    char path[200];
    snprintf(path, sizeof path, "%s/settings", dir);
    FILE* f = fopen(path, "w");
    if (f) {
        fputs("reader-theme\t-7\nreader-size\t99999999999\nreader-font\nreader-font\t\x01\n", f);
        fclose(f);
    }
    CHECK(profile_open(&p, dir, NULL));
    CHECK(p.set.reader_theme == 0 && !p.set.reader_sans && p.set.reader_size == 5);
    profile_close(&p);
}

/**
 * Test that a tab in the reader sleeps as its page does, and wakes up in the reader at the same
 * place of the text.
 * @return (void)
 */
static void asleep(void) {
    Tab* t = show(S("<title>Way</title><h1>Way</h1>" P16 P16 P16), "https://t.example/sleep");
    Win* w = t->win;
    f32 x, y, y1;
    toggle();
    CHECK(t->reader);
    page_scroll_to(t->page, 0, 900, false);
    rest(1);
    page_scroll_pos(t->page, &x, &y);
    CHECK(y > 600 && !tab_may_sleep(t));
    Tab* other = win_open(w, S("about:version"), true, -1);
    rest(20);
    CHECK(t->reader && page_hidden(tab_web_page(t)) && page_hidden(t->page));
    CHECK(tab_may_sleep(t));
    SessTab kept = {.at = -1};
    sleep_trail(t, &kept);
    CHECK(kept.trail.n == 0);
    tab_sleep(t);
    CHECK(!t->page && !t->reader && t->memo && t->read_again);
    rest(3);
    win_select(w, tabs_find(w, t));
    CHECK(t->page && !t->memo && !t->reader);
    CHECK(t->article_due > 0);
    Color ground = {0};
    CHECK(reader_veil(t, &ground) && ground.r > .9f && !tab_needs_paint(t));
    w->dark = true;
    CHECK(reader_veil(t, &ground) && ground.r < .2f);
    w->dark = false;
    for (int i = 0; i < 400 && !t->reader; i++)
        rest(1);
    CHECK(t->reader && !t->read_again && !reader_veil(t, NULL));
    rest(3);
    page_scroll_pos(t->page, &x, &y1);
    CHECK(fabsf(y1 - y) < 80);
    toggle();
    rest(3);
    CHECK(!t->reader && t->page);
    win_select(w, tabs_find(w, other));
    rest(3);
    tab_sleep(t);
    CHECK(t->memo && !t->read_again);
    win_select(w, tabs_find(w, t));
    rest(20);
    CHECK(!t->reader && t->page);
    win_close_tab(w, tabs_find(w, other));
    rest(3);
}

/**
 * Test that a tab whose page has no article any more, or takes too long, is shown as it is.
 * @return (void)
 */
static void no_way_back(void) {
    Tab* t        = show(S("<title>Bare</title><p>Hello"), "https://t.example/bare");
    t->read_again = true;
    t->win->dirty = 0;
    CHECK(reader_veil(t, NULL));
    rest(3);
    CHECK(!t->read_again && !t->reader && !reader_veil(t, NULL));
    t->read_again = t->loading = true;
    t->t_load                  = now_ms();
    rest(3);
    CHECK(reader_veil(t, NULL));
    Win* w = t->win;
    f32 x = w->g.page.x + 40, y = w->g.page.y + 40;
    for (int seen = 0; seen < 2; seen++) {
        t->read_again = !seen;
        win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
        CHECK(w->page_down == seen && w->focus == FOCUS_PAGE);
        win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    }
    t->read_again = t->loading = true;
    t->t_load -= 2e4;
    rest(1);
    CHECK(!reader_veil(t, NULL) && !t->reader);
    t->loading = false;
}

/**
 * Test that the place in the text is kept, that history knows nothing, and that a link leaves.
 * @return (void)
 */
static void way_back(void) {
    Tab* t = show(S("<title>Way</title><h1>Way</h1>" P16 P16
                    "<p id=x>Go <a href='http://127.0.0.1:1/x'>on</a> from here.</p>" P16),
                  "https://t.example/way");
    int n  = page_history_length(t->page);
    f32 x, y, y1;
    page_scroll_to(t->page, 0, 700, false);
    rest(1);
    page_scroll_pos(t->page, &x, &y);
    toggle();
    page_scroll_pos(t->page, &x, &y1);
    CHECK(y1 > 300);
    toggle();
    page_scroll_pos(t->page, &x, &y1);
    CHECK(y > 600 && fabsf(y1 - y) < 1);
    toggle();
    eval("void document.querySelector('article a[href]').scrollIntoView({block:'center'})",
         "undefined");
    rest(1);
    toggle();
    page_scroll_pos(t->page, &x, &y1);
    CHECK(y1 > y);
    eval("var r=document.getElementById('x').getBoundingClientRect();r.top>0&&r.top<innerHeight",
         "true");
    CHECK(page_history_length(t->page) == n);
    toggle();
    CHECK(t->reader);
    eval("document.querySelector('article a[href]').click()", "undefined");
    for (int i = 0; i < 200 && t->reader; i++)
        rest(1);
    CHECK(!t->reader && t->page);
    rest(20);
    CHECK(str_starts(str_c(t->url), S("http://127.0.0.1:1/x")));
}

/**
 * Return the first picture of a page.
 * @param p (Page*)
 * @return (Surface*) or NULL
 */
static Surface* picture(Page* p) {
    int w, h;
    bool complete, broken;
    for (Node* n = &page_document(p)->n; n; n = node_next(n, NULL))
        if (el_is(n, T_img))
            return page_image_surface(p, (Element*)n, &w, &h, &complete, &broken);
    return NULL;
}

/**
 * Test pictures: they are those of the page and are not loaded again, the one of the author is not
 * put above the text, and that of a box of facts is.
 * @return (void)
 */
static void pictures(void) {
    Tab* t = show(S("<title>Seen</title><h1>Seen</h1>" P "<p><img width=300 height=200>" P4 P4
                    "<script>const c=document.createElement('canvas');c.width=300;c.height=200;"
                    "const x=c.getContext('2d');for(let i=0;i<300;i++){x.fillStyle='rgb('+i%256+',"
                    "9,'+i*7%256+')';x.fillRect(i,i%50,1,150)}"
                    "document.images[0].src=c.toDataURL()</script>"),
                  "https://t.example/seen");
    rest(20);
    Surface* s = picture(t->page);
    CHECK(s != NULL);
    toggle();
    CHECK(t->reader);
    rest(20);
    CHECK(s && picture(t->page) == s);
    toggle();
    CHECK(picture(t->page) == s);
    show(S("<title>The Fog</title><h1>The Fog</h1><main><aside class=author-box><img "
           "src=https://t.example/me.png width=900 height=900></aside>" P4 P4 "</main>"),
         "https://t.example/fog");
    toggle();
    eval("document.images.length", "0");
    show(S("<title>The Fog</title><h1>The Fog</h1><main><table class=infobox><tr><td><img "
           "src=https://t.example/fog.png width=250 height=200></table>" P4 P4 "</main>"),
         "https://t.example/fog");
    toggle();
    eval("document.images[0].getAttribute('src')", "https://t.example/fog.png");
}

/**
 * Test what may lead where: files are only for pages that are files, and a place that the article
 * lacks is shown in the page.
 * @return (void)
 */
static void links(void) {
    Tab* t = show(S("<title>Links</title><nav id=up>Up</nav><main><h1>Links to all of it</h1>" P4
                    "<p><a href='file:///etc/hosts'>file</a> and <a href='#up'>up</a> and "
                    "<a href='#here'>here</a>, all of them in one paragraph of the text.</p>" P4
                    "<h2 id=here>Here</h2>" P "</main>"),
                  "https://t.example/links");
    toggle();
    eval("[...document.querySelectorAll('article p a')].map(a=>a.getAttribute('href')).join()",
         ",#up,#here");
    eval("document.querySelector('article a[href=\"#here\"]').click()", "undefined");
    rest(4);
    CHECK(t->reader);
    eval("document.querySelector('article a[href=\"#up\"]').click()", "undefined");
    rest(4);
    CHECK(!t->reader && str_ends(str_c(t->url), S("/links#up")));
    show(S("<title>Sums</title><meta property=og:title content='Something else to click on'>"
           "<main><h1>Sums and ends</h1>" P4 "<p>A formula <span><math style='position:absolute;"
           "width:1px;height:1px;overflow:hidden'><mi>q</mi></math></span> in a sentence.</p>" P4
           "</main>"),
         "https://t.example/lone");
    toggle();
    eval("document.querySelector('h1').textContent", "Sums and ends");
    eval("document.querySelector('.mx').textContent", "q");
    toggle();
}

/**
 * Press and release Escape.
 * @param w (Win*)
 * @return (bool) whether the window has used it
 */
static bool escape(Win* w) {
    const KeyInfo k = {.key = S("Escape"), .code = S("Escape")};
    bool used       = win_key(w, &k, true);
    win_key(w, &k, false);
    rest(2);
    return used;
}

/**
 * Test the ways to leave, and pages that are gone, new or closed by their script below the reader.
 * @return (void)
 */
static void ends(void) {
    static const char page[] = "<title>Ends</title><h1>Ends</h1>" P16;
    Win* w                   = app.wins.p[0];
    Tab* t                   = show(str_c(page), "https://t.example/ends");
    w->focus                 = FOCUS_PAGE;
    CHECK(!escape(w));
    for (int i = 0; i < 7; i++)
        toggle();
    CHECK(t->reader && escape(w) && !t->reader);
    toggle();
    page_load_html(tab_web_page(t), S("<title>New</title><p>Nothing here."),
                   S("https://t.example/"));
    page_run(tab_web_page(t), 1000);
    rest(10);
    CHECK(!t->reader && !t->article);
    show(S(P16), "about:blank");
    toggle();
    CHECK(!t->reader && w->toast.text);
    static const char* const whens[] = {"addEventListener('blur',()=>close())",
                                        "new ResizeObserver(()=>{if(innerWidth<900)close()})"
                                        ".observe(document.documentElement)"};
    permit_set(&app.prof, ALL_SITES, &(Grant){.what = PERM_POPUPS, .state = PERM_ALLOW});
    for (size_t i = 0; i < ARRAY_LEN(whens); i++) {
        Buf b = {0};
        buf_printf(&b, "%s<script>%s</script>", page, whens[i]);
        size_t n = w->tabs.n;

        PG(page_key(t->page, &(KeyInfo){.key = S("a"), .code = S("KeyA")}, true));
        PG(page_open(t->page, S(""), S("_blank"), false, NULL));
        w->focus = FOCUS_PAGE;
        w->key   = true;
        rest(5);
        Tab* own = show(buf_str(&b), "https://t.example/closes");
        PG(page_focus(own->page, true));
        CHECK(w->tabs.n == n + 1);
        toggle();
        win_resize(w, 800, 600, 1);
        rest(5);
        if (w->tabs.n > n)
            toggle();
        rest(5);
        CHECK(w->tabs.n == n);
        win_resize(w, 1200, 800, 1);
        buf_free(&b);
    }
    w->key = false;
}

/**
 * Tell whether what assistive technology or a card calls a control has a text in it.
 * @param w (Win*)
 * @param h (HitId)
 * @param text (const char*)
 * @return (bool)
 */
static bool named(Win* w, HitId h, const char* text) {
    Buf b = {0};
    ax_name(w, h, &b);
    bool has = str_find(buf_str(&b), str_c(text)) >= 0;
    if (!has)
        fprintf(stderr, "got: " STR_FMT "\n", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return has;
}

/**
 * Test the reader with the rest of the window: the keyboard and assistive technology reach its
 * button, the count of refused requests stays, and the card about the site changes its text.
 * @return (void)
 */
static void around(void) {
    const HitId button = {H_READER, 0};
    Win* w             = app.wins.p[0];
    Tab* t = show(S("<title>Round</title><h1>Round</h1>" P16), "https://t.example/round");
    for (int side = 0; side < 2; side++) {
        app.prof.set.sidebar = side;
        chrome_layout(w);
        CHECK(!rect_empty(w->g.reader) && ax_parent_of(w, button).kind == H_GROUP);
        HitIds v = {0};
        access_list(w, H_READER, &v);
        CHECK(v.n == 1);
        vec_free(&v);
        access_enter(w, (HitId){H_STAR, 0});
        access_step(w, access_at(w), -1);
        CHECK(access_at(w).kind == H_READER);
    }
    CHECK(named(w, button, "Show reader"));
    block_note(t, S("https://ads.example/a.js"));
    access_edit(w, S("insertNewline"));
    rest(2);
    CHECK(t->reader && named(w, button, "Hide reader") && access_at(w).kind == H_READER);
    block_note(t, S("https://ads.example/b.js"));
    CHECK(t->blocked == 2);
    f32 zoom = page_zoom(tab_web_page(t));
    site_open(w, H_NONE);
    CHECK(named(w, (HitId){H_SITE, SITE_ZOOM_RESET}, "text in the reader is 100%"));
    site_press(w, SITE_ZOOM_IN);
    CHECK(app.prof.set.reader_size == READER_SIZE + 1);
    CHECK(named(w, (HitId){H_SITE, SITE_ZOOM_RESET}, "text in the reader is 111%"));
    site_press(w, SITE_ZOOM_RESET);
    CHECK(app.prof.set.reader_size == READER_SIZE && page_zoom(tab_web_page(t)) == zoom);
    win_focus(w, FOCUS_PAGE);
    toggle();
    CHECK(!t->reader && t->blocked == 2);
}

/**
 * Test the reader.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbreader"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 1);
    rest(3);
    contents();
    formulas();
    others();
    pictures();
    links();
    ends();
    around();
    asleep();
    no_way_back();
    way_back();
    looks(dir);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
