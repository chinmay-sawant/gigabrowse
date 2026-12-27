#include "../../src/shell/kit.h"
#include "../../src/shell/marks.h"
#include "../../src/shell/picture.h"
#include "../engine/server.h"
#include "../test.h"
#include "image.h"
#include "../scratch.h"
#include <sys/stat.h>
#include <unistd.h>

#define PDF "Content-Disposition: attachment; filename=\"report.csv\"\r\n"

static const Route routes[] = {
    {"/form", "text/html",
     "<title>Form</title><form method=post action=/report><input name=a value='1 2'></form>"
     "<form method=get action=/query><input name=q value=x></form>",
     0, 200, NULL, 0},
    {"/report", "text/csv", "a,b\n1,2\n", 0, 200, PDF, 4},
    {"/query", "application/x-thing", "@binary", 0, 200, NULL, 70000},
    {"/long", "text/html",
     "<title>Long: a/b</title><body style='margin:0'><div style='position:fixed;top:0;width:100%;"
     "height:20px;background:#f00'></div><div style='height:40000px;background:linear-gradient("
     "#0f0,#00f)'></div><div style='height:50px;background:#000'></div>",
     0, 200, NULL, 0},
    {"/tall", "text/html",
     "<title>Tall</title><body style='margin:0'><div style='position:fixed;top:0;width:100%;"
     "height:20px;background:#f00'></div><div style='height:15000px;background:linear-gradient("
     "#0f0,#00f)'></div><div style='height:50px;background:#000'></div>",
     0, 200, NULL, 0},
    {"/endless", "text/html",
     "<title>Endless</title><body style='margin:0'><div style='height:30000000px'></div>"
     "<div style='height:30000000px'></div>",
     0, 200, NULL, 0},
    {"/loop", "text/html",
     "<title>Loop</title><p id=p>x</p><script>addEventListener('click',()=>{for(;;);});"
     "addEventListener('keydown',()=>/(a+)+$/.test('a'.repeat(50)+'b'));let n=0;"
     "setInterval(()=>n++,1)</script>",
     0, 200, NULL, 0},
    {0}};

static int posts, asks;

/**
 * Count the requests that forms make.
 * @param head (const char*)
 * @return (void)
 */
static void seen(const char* head) {
    if (!strncmp(head, "POST ", 5))
        __sync_fetch_and_add(&posts, 1);
    if (!strncmp(head, "GET /query", 10) || !strncmp(head, "GET /report", 11))
        __sync_fetch_and_add(&asks, 1);
}

/**
 * Show a page of the server in the active tab.
 * @param path (const char*)
 * @return (Page*)
 */
static Page* visit(const char* path) {
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s", srv_port, path);
    win_navigate(app_front(), str_c(url));
    page_run(win_tab(app_front())->page, 8000);
    return win_tab(app_front())->page;
}

/**
 * Check the result of a script as text.
 * @param p (Page*)
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(Page* p, const char* js, const char* want) {
    Buf b = {0};
    page_eval(p, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Submit a form of the page and wait for the download that comes of it.
 * @param n (int) which form
 * @return (Download*) or NULL
 */
static Download* submit(int n) {
    const size_t had = app.prof.dls.n;
    char js[60];
    snprintf(js, sizeof js, "void document.forms[%d].submit()", n);
    eval(visit("/form"), js, "undefined");
    for (f64 end = now_ms() + 20000; now_ms() < end; usleep(1000)) {
        app_pump(1);
        if (app.prof.dls.n > had && vec_last(&app.prof.dls)->state != DL_ACTIVE)
            break;
    }
    CHECK(app.prof.dls.n == had + 1);
    return app.prof.dls.n > had ? vec_last(&app.prof.dls) : NULL;
}

/**
 * Check that the answer to a form is saved without asking for it again.
 * @return (void)
 */
static void answers(void) {
    Buf b       = {0};
    Download* d = submit(0);
    CHECK(posts == 1 && asks == 0);
    if (d) {
        CHECK(d->state == DL_DONE && d->once && str_ends(str_c(d->path), S("/report.csv")));
        CHECK(file_read(d->path, &b));
        CHECK_STR(buf_str(&b), S("a,b\n1,2\n"));
        const size_t n = app.prof.dls.n;
        app_download_again(d);
        for (int i = 0; i < 100; i++, usleep(1000))
            app_pump(1);
        CHECK(app.prof.dls.n == n && posts == 1 && asks == 0);
    }
    CHECK_STR(str_c(win_tab(app_front())->title), S("Form"));
    d = submit(1);
    CHECK(posts == 1 && asks == 1);
    b.n = 0;
    if (d) {
        CHECK(d->state == DL_DONE && !d->once && file_read(d->path, &b));
        CHECK(str_eq(buf_str(&b), srv_binary));
    }
    buf_free(&b);
}

/**
 * Check that a form sent from a private window leaves nothing with the ordinary windows, on disk or
 * in memory, but the file that was asked for.
 * @param prof (const char*) folder of the profile
 * @return (void)
 */
static void private_answers(const char* prof) {
    const size_t had = app.prof.dls.n;
    char list[300], url[100];
    Buf before = {0}, after = {0};
    snprintf(list, sizeof list, "%s/downloads", prof);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/form", srv_port);
    CHECK(file_read(list, &before) && before.n);
    Tab* t = private_window(str_c(url));
    CHECK(t);
    if (t) {
        app_enter(app_private());
        const int sent    = posts;
        const Download* d = submit(0);
        CHECK(posts == sent + 1 && d && d->state == DL_DONE);
        CHECK(app_home()->prof.dls.n == had);
        private_end();
    }
    CHECK(!app_private() && app.prof.dls.n == had);
    CHECK(file_read(list, &after));
    CHECK_STR(buf_str(&after), buf_str(&before));
    buf_free(&before);
    buf_free(&after);
}

/**
 * Let the browser work until a file is there.
 * @param path (const char*)
 * @return (bool)
 */
static bool wait_file(const char* path) {
    struct stat st;
    for (f64 end = now_ms() + 60000; now_ms() < end; usleep(1000)) {
        app_pump(1);
        if (!stat(path, &st))
            return true;
    }
    return false;
}

/**
 * Return the color of a pixel without its alpha.
 * @param im (const Image*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 pixel(const Image* im, int x, int y) {
    const Surface* s = im->frames[0].s;
    return s->px[(size_t)y * (size_t)s->stride + (size_t)x] & 0xFFFFFF;
}

/**
 * Return how many bytes the pixels of a PNG file unpack to.
 * @param f (Str)
 * @return (size_t) 0 when it is damaged
 */
static size_t unpacked(Str f) {
    Buf z = {0}, raw = {0};
    for (size_t i = 8; i + 12 <= f.n;) {
        const u8* c    = (const u8*)f.p + i;
        const size_t n = (size_t)c[0] << 24 | (size_t)c[1] << 16 | (size_t)c[2] << 8 | c[3];
        if (n > f.n - i - 12)
            break;
        if (!memcmp(c + 4, "IDAT", 4))
            buf_put(&z, c + 8, n);
        i += n + 12;
    }
    const size_t n = inflate_zlib(buf_str(&z), &raw, (size_t)4 << 30) ? raw.n : 0;
    buf_free(&z);
    buf_free(&raw);
    return n;
}

/**
 * Take a picture of a whole page, scrolled down before, and check its size.
 * @param path (const char*) of the page
 * @param file (const char*) that comes of it
 * @param high (int) CSS pixels
 * @param out (Buf*) the picture
 * @return (void)
 */
static void whole(const char* path, const char* file, int high, Buf* out) {
    Win* w      = app_front();
    Page* p     = visit(path);
    const int k = (int)w->dpr;
    int iw = 0, ih = 0;
    bool on;
    page_scroll_to(p, 0, 5000, false);
    page_run(p, 500);
    CHECK(win_command_enabled(w, CMD_PICTURE, &on));
    win_command(w, CMD_PICTURE);
    chrome_layout(w);
    CHECK(picture_covers(w) && !rect_empty(picture_rect(w, PC_SAVE)));
    picture_press(w, PC_WHOLE);
    picture_press(w, PC_SAVE);
    CHECK(!picture_covers(w));
    CHECK(wait_file(file) && file_read(file, out));
    CHECK(image_size(buf_str(out), &iw, &ih));
    CHECK(iw >= k * (int)w->g.page.w - 20 * k && ih == high * k);
    f32 x = 0, y = 0;
    page_scroll_pos(p, &x, &y);
    CHECK(y == 5000);
}

/**
 * Check pictures of all of a very long page, and what is in one of a length that can be read here.
 * @param home (const char*)
 * @return (void)
 */
static void whole_pages(const char* home) {
    char path[300];
    Buf b  = {0};
    int iw = 0, ih = 0;
    snprintf(path, sizeof path, "%s/Downloads/Long  a b.png", home);
    whole("/long", path, 40050, &b);
    CHECK(image_size(buf_str(&b), &iw, &ih));
    CHECK(unpacked(buf_str(&b)) == (size_t)ih * ((size_t)iw * 3 + 1));
    b.n = 0;
    snprintf(path, sizeof path, "%s/Downloads/Tall.png", home);
    whole("/tall", path, 15050, &b);
    Image* im = image_decode(buf_str(&b));
    CHECK(im != NULL);
    if (im) {
        CHECK(pixel(im, 50, 5) == 0xFF0000 && pixel(im, 50, im->h - 5) == 0);
        bool once = true;
        for (int y = 80; y < im->h - 120; y += 7)
            once &= (pixel(im, 50, y) >> 16) < 16;
        CHECK(once);
        image_free(im);
    }
    buf_free(&b);
}

/**
 * Check that the unfinished picture of a private page lies in no folder of the user, and that the
 * picture takes the place of no file that came meanwhile. "Tall.png" is there already.
 * @param home (const char*)
 * @return (void)
 */
static void private_picture(const char* home) {
    char url[100], path[300];
    struct stat st;
    snprintf(url, sizeof url, "http://127.0.0.1:%d/tall", srv_port);
    Tab* t = private_window(str_c(url));
    CHECK(t);
    if (!t)
        return;
    app_enter(app_private());
    Win* w = app_front();
    page_run(t->page, 8000);
    app_pump(1);
    picture_open(w);
    picture_press(w, PC_WHOLE);
    picture_press(w, PC_SAVE);
    CHECK(!picture_can(win_tab(w)));
    snprintf(path, sizeof path, "%s/Downloads/Tall (2).png.download", home);
    CHECK(!os_exists(path));
    *strstr(path, ".download") = 0;
    FILE* f                    = fopen(path, "wbx");
    CHECK(f && fputs("other", f) >= 0 && fclose(f) == 0);
    snprintf(path, sizeof path, "%s/Downloads/Tall (2) (2).png", home);
    CHECK(wait_file(path));
    snprintf(path, sizeof path, "%s/Downloads/Tall (2).png", home);
    CHECK(stat(path, &st) == 0 && st.st_size == 5);
    private_end();
}

/**
 * Check that no page can fill the disk by saying that it is of any length.
 * @param home (const char*)
 * @return (void)
 */
static void too_long(const char* home) {
    char path[300];
    struct stat st;
    Win* w = app_front();
    visit("/endless");
    win_command(w, CMD_PICTURE);
    picture_press(w, PC_WHOLE);
    picture_press(w, PC_SAVE);
    for (f64 end = now_ms() + 15000; now_ms() < end && !picture_can(win_tab(w)); usleep(1000))
        app_pump(1);
    CHECK(picture_can(win_tab(w)));
    snprintf(path, sizeof path, "%s/Downloads/Endless.png", home);
    CHECK(stat(path, &st) != 0);
    snprintf(path, sizeof path, "%s/Downloads/Endless.png.download", home);
    CHECK(stat(path, &st) != 0);
}

/**
 * Check that a bookmark of the bar which is dragged when the list changes or its window closes is
 * let go without harm.
 * @return (void)
 */
static void dragged(void) {
    Win* w     = app_front();
    Profile* p = &app.prof;
    for (int i = 0; i < 3; i++) {
        char url[] = "https://0.example/";
        url[8] += (char)i;
        profile_mark_add(p, str_c(url), str_n(url + 8, 1), -1);
    }
    p->set.sidebar       = false;
    p->set.bookmarks_bar = true;
    chrome_layout(w);
    CHECK(w->g.marks.n == 3);
    if (w->g.marks.n != 3)
        return;
    const f32 far = w->g.marks.p[2].x + w->g.marks.p[2].w + 50;
    marks_press(w, 0, 15);
    CHECK(marks_drag(w, far) && marks_drop(w));
    CHECK_STR(str_c(p->marks.p[2].title), S("0"));
    marks_press(w, 0, 15);
    CHECK(marks_drag(w, far));
    profile_mark_del(p, 0);
    CHECK(marks_drop(w));
    CHECK_STR(str_c(p->marks.p[0].title), S("2"));
    marks_press(w, 0, 15);
    CHECK(marks_drag(w, far));
    marks_gone(w);
    CHECK(!marks_drag(w, far) && !marks_drop(w));
    while (p->marks.n)
        profile_mark_del(p, 0);
    p->set.bookmarks_bar = false;
    p->set.sidebar       = true;
    chrome_layout(w);
}

/**
 * Check a picture of an area, to the clipboard, and what the keys do.
 * @return (void)
 */
static void areas(void) {
    Win* w      = app_front();
    const int k = (int)w->dpr;
    Buf b       = {0};
    int iw = 0, ih = 0;
    bool on;
    win_command(w, CMD_PICTURE);
    const Rect g = w->g.page;
    CHECK(picture_down(w, g.x, g.y, 0) && picture_drag(w, g.x + 100, g.y + 60) && picture_up(w));
    picture_press(w, PC_COPY);
    for (f64 end = now_ms() + 20000; now_ms() < end; usleep(1000)) {
        app_pump(1);
        b.n = 0;
        plat_clip_read(&b);
        if (b.n)
            break;
    }
    CHECK(image_size(buf_str(&b), &iw, &ih) && iw == 100 * k && ih == 60 * k);
    win_command(w, CMD_PICTURE);
    KeyInfo key = {.key = S("Tab"), .code = S("Tab"), .shift = true};
    CHECK(picture_key(w, &key, true));
    CHECK(picture_key(w, &key, true));
    key.shift = false;
    key.key   = S("Enter");
    CHECK(picture_key(w, &key, true) && picture_chosen(PC_AREA));
    key.key = S("Escape");
    CHECK(picture_key(w, &key, true) && !picture_covers(w));
    CHECK(!picture_key(w, &key, true));
    CHECK(win_command_enabled(w, CMD_SHARE, &on));
    visit("/form");
    win_navigate(w, S("about:version"));
    page_run(win_tab(w)->page, 2000);
    CHECK(!win_command_enabled(w, CMD_SHARE, &on));
    buf_free(&b);
}

static int asked, reply;
static Page* stuck_page;

/**
 * Stand in for the user at the notice: say `reply` once enough time has passed.
 * @param p (Page*)
 * @param ms (f64)
 * @return (int)
 */
static int user(Page* p, f64 ms) {
    asked++;
    CHECK(p == stuck_page && ms >= 1000);
    if (reply == STUCK_WAIT) {
        reply = STUCK_STOP;
        return STUCK_WAIT;
    }
    return reply;
}

/**
 * Check that a script and a regular expression without end can be stopped, that nothing of the page
 * runs afterwards, and that it lives again after a reload.
 * @return (void)
 */
static void endless(void) {
    char url[100];
    Browser* b = browser_new(&(BrowserConfig){.stuck = user});
    Page* p    = page_new(b, &(PageHost){0}, 400, 300, 1);
    stuck_page = p;
    snprintf(url, sizeof url, "http://127.0.0.1:%d/loop", srv_port);
    page_navigate(p, str_c(url));
    page_run(p, 8000);
    const KeyInfo key = {.key = S("a"), .code = S("KeyA")};
    for (int i = 0; i < 2; i++) {
        const f64 t0 = now_ms();
        asked        = 0;
        reply        = i ? STUCK_STOP : STUCK_WAIT;
        if (i)
            page_key(p, &key, true);
        else {
            MouseInfo m = {.x = 5, .y = 5, .buttons = 1, .detail = 1};
            page_mouse_button(p, &m, true);
            m.buttons = 0;
            page_mouse_button(p, &m, false);
        }
        CHECK(asked == (i ? 1 : 2) && now_ms() - t0 >= (i ? 900 : 1900));
        eval(p, "n", "Error: script was stopped");
        for (int k = 0; k < 50; k++, usleep(1000))
            page_step(p, 1);
        CHECK(asked == (i ? 1 : 2));
        page_reload(p, false);
        page_run(p, 5000);
        eval(p, "n>=0", "true");
    }
    page_free(p);
    browser_free(b);
}

/**
 * Check that the bar for pictures goes with its window.
 * @return (void)
 */
static void closed_window(void) {
    Win* w = win_new(NULL, false);
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/form", srv_port);
    win_open(w, str_c(url), true, -1);
    page_run(win_tab(w)->page, 8000);
    picture_open(w);
    CHECK(picture_covers(w));
    win_free(w);
    CHECK(!picture_covers(w));
    app_pump(1);
    visit("/form");
    picture_open(app_front());
    CHECK(picture_covers(app_front()));
    picture_open(app_front());
    CHECK(!picture_covers(app_front()));
}

/**
 * Check when the notice about a page comes and goes, and what keys and clicks do to it.
 * @return (void)
 */
static void notice(void) {
    Win* w     = app_front();
    Page* p    = visit("/form");
    bool leave = false;
    CHECK(app_stuck(p, 2000) == STUCK_GO_ON && !stuck_shown());
    CHECK(app_stuck(p, 9000) == STUCK_GO_ON && stuck_shown());
    CHECK(stuck_key(SK_PRESS) == STUCK_WAIT);
    CHECK(stuck_key(SK_NEXT) == STUCK_GO_ON && stuck_key(SK_PRESS) == STUCK_STOP);
    CHECK(stuck_key(SK_STOP) == STUCK_STOP);
    const Rect r = stuck_drawn(w);
    const f32 x = r.x + r.w - 28 - 30, y = r.y + r.h - 28 - 30;
    CHECK(stuck_pointer(w, 1, x, y, &leave) == STUCK_GO_ON && !leave);
    CHECK(stuck_pointer(w, -1, x, y, &leave) == STUCK_WAIT);
    CHECK(stuck_pointer(w, 1, x, y, &leave) == STUCK_GO_ON);
    CHECK(stuck_pointer(w, -1, r.x + 40, r.y + 40, &leave) == STUCK_GO_ON && !leave);
    f32 row = 0;
    while (row < w->h && chrome_hit(w, 60, row).kind != H_TAB)
        row += 5;
    CHECK(stuck_pointer(w, 1, 60, row, &leave) == STUCK_STOP && leave);
    stuck_over();
    CHECK(!stuck_shown() && rect_empty(stuck_drawn(w)));
}

/**
 * Test these with a home folder and a server of their own.
 * @return (int)
 */
int main(void) {
    alarm(400);
    char dir[] = "/tmp/cbeveXXXXXX", home[100], prof[100];
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    snprintf(home, sizeof home, "%s/home", dir);
    snprintf(prof, sizeof prof, "%s/profile", dir);
    os_make_dir(home);
    setenv("HOME", home, 1);
    Buf many = {0};
    for (int i = 0; i < 300000; i++)
        buf_putc(&many, (char)(i * 7 ^ i >> 8));
    srv_binary = buf_str(&many);
    srv_seen   = seen;
    srv_start(routes);
    CHECK(app_init(prof, false, &busy));
    app_open_initial((const Str[]){S("about:blank")}, 1);
    win_resize(app_front(), 900, 700, 2);
    answers();
    private_answers(prof);
    whole_pages(home);
    private_picture(home);
    too_long(home);
    dragged();
    areas();
    closed_window();
    endless();
    notice();
    app_free();
    buf_free(&many);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
