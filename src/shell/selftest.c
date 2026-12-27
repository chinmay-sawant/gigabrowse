#include "shell.h"
#include "motion.h"
#include <stdio.h>

static const struct {
    const char *title, *url;
} pages[] = {
    {"Rasterizing curves without tears", "https://www.example.org/notes/rasterizing-curves"},
    {"clang: Block Implementation Specification",
     "https://clang.llvm.org/docs/Block-ABI-Apple.html"},
    {"Hacker News", "https://news.ycombinator.com/"},
    {"Wikipedia, the free encyclopedia", "https://en.wikipedia.org/wiki/Main_Page"},
    {"HTML Standard", "https://html.spec.whatwg.org/multipage/parsing.html#parsing-main-inhtml"},
    {"日本語の組版 – W3C", "https://www.w3.org/TR/jlreq/"},
    {"MDN Web Docs", "https://developer.mozilla.org/en-US/"},
};

/**
 * Append a tab with the made-up page number i to a window.
 * @param w (Win*)
 * @param i (int)
 * @return (Tab*)
 */
static Tab* mk_tab(Win* w, int i) {
    Tab* t      = xcalloc(1, sizeof *t);
    size_t k    = (size_t)i % ARRAY_LEN(pages);
    t->win      = w;
    t->url      = str_dupz(str_c(pages[k].url));
    t->title    = str_dupz(str_c(pages[k].title));
    t->status   = str_dupz(S(""));
    t->security = 1;
    field_set(&t->addr, str_c(t->url), false);
    vec_push(&w->tabs, t);
    return t;
}

/**
 * Fill the profile, in memory only, with made-up history, bookmarks and icons.
 * @return (void)
 */
static void fake_profile(void) {
    app        = (App){.prof = {.lock_fd = -1, .hist_fd = -1}};
    Profile* p = &app.prof;
    profile_open(p, NULL, NULL);
    for (size_t i = 0; i < ARRAY_LEN(pages); i++)
        for (size_t k = 0; k <= i; k++)
            profile_visit(p, str_c(pages[i].url), str_c(pages[i].title), k == 2);
    profile_visit(p, S("https://en.wikipedia.org/wiki/Bresenham%27s_line_algorithm"),
                  S("Bresenham's line algorithm - Wikipedia"), false);
    profile_visit(p, S("https://github.com/llvm/llvm-project"),
                  S("llvm/llvm-project: The LLVM Project"), true);
    static const char* const marks[][2] = {
        {"https://news.ycombinator.com/", "Hacker News"},
        {"https://en.wikipedia.org/", "Wikipedia"},
        {"https://html.spec.whatwg.org/", "HTML Standard"},
        {"https://tc39.es/ecma262/", "ECMA-262"},
        {"https://drafts.csswg.org/", "CSS Drafts"},
        {"https://github.com/", "GitHub"},
        {"https://www.unicode.org/reports/tr14/", "Line Breaking (UAX #14)"}};
    for (size_t i = 0; i < ARRAY_LEN(marks); i++)
        profile_mark_add(p, str_c(marks[i][0]), str_c(marks[i][1]), -1);
    static const u32 cols[]          = {0xff6600, 0x3b7dd8, 0x2f8f6b, 0x24292f};
    static const char* const hosts[] = {"https://news.ycombinator.com/",
                                        "https://html.spec.whatwg.org/", "https://clang.llvm.org/",
                                        "https://github.com/"};
    for (size_t i = 0; i < ARRAY_LEN(cols); i++) {
        Surface* s = surface_new(32, 32);
        if (!s)
            continue;
        Canvas* c = canvas_new(s);
        ui_rrect(c, (Rect){0, 0, 32, 32}, 7, col_hex(cols[i]));
        ui_icon(c, (Icon[]){IC_UP, IC_FILE, IC_CHECK, IC_STAR_FULL}[i], 16, 16, 24,
                (Color){1, 1, 1, 1});
        canvas_free(c);
        profile_set_icon(p, str_c(hosts[i]), s);
        surface_free(s);
    }
}

/**
 * Add made-up downloads: done, failed, active, two that wait for an answer,
 * and one that was cut off.
 * @return (void)
 */
static void fake_downloads(void) {
    static const struct {
        const char* name;
        i64 got, total;
        u8 st;
        const char* err;
    } d[] = {{"ecma-262-15th-edition.pdf", 9400000, 9400000, DL_DONE, NULL},
             {"checksums.txt", 0, -1, DL_FAILED, "server error 404"},
             {"llvm-project-21.1.0.src.tar.xz", 61200000, 158000000, DL_ACTIVE, NULL},
             {"Invoice 2026.pdf.app.zip", 2100000, 2100000, DL_HELD, NULL},
             {"Installer 146.0.dmg", 141000000, 141000000, DL_HELD, NULL},
             {"debian-13.2.0-arm64-netinst.iso", 412000000, 702000000, DL_STOPPED, NULL}};

    for (size_t i = 0; i < ARRAY_LEN(d); i++) {
        Download* x = xcalloc(1, sizeof *x);
        Buf b       = {0};
        buf_printf(&b, "/Users/me/Downloads/%s", d[i].name);
        x->path = str_dupz(buf_str(&b));
        buf_free(&b);
        x->url   = str_dupz(S("https://example.org/x"));
        x->got   = d[i].got;
        x->total = d[i].total;
        x->state = d[i].st;
        x->fd    = -1;
        x->t0    = now_ms() - 7400;
        if (d[i].st == DL_STOPPED)
            x->tag = str_dupz(S("x"));
        if (d[i].st == DL_HELD)
            x->verdict = i == 3 ? (FileVerdict){FK_APP, true, TRICK_NAME}
                                : (FileVerdict){FK_DISK, false, TRICK_NONE};
        if (d[i].err)
            x->err = str_dupz(str_c(d[i].err));
        vec_push(&app.prof.dls, x);
    }
}

/**
 * Give each tab a copy of the icon of its site.
 * @param w (Win*)
 * @return (void)
 */
static void icons_for(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        const Surface* s = profile_icon(&app.prof, str_c(w->tabs.p[i]->url));
        if (s) {
            Surface* c = surface_new(s->w, s->h);
            if (!c)
                continue;
            Canvas* k = canvas_new(c);
            canvas_draw_image(k, s, (Rect){0, 0, (f32)s->w, (f32)s->h},
                              (Rect){0, 0, (f32)s->w, (f32)s->h}, true);
            canvas_free(k);
            w->tabs.p[i]->icon = c;
        }
    }
}

static const char* const scenes[] = {"normal", "omnibox",  "find",    "downloads", "crowded",
                                     "newtab", "inactive", "sidebar", "command",   "site"};

/**
 * Set up a window with the sidebar: pinned tabs, two spaces, a message, perhaps the command bar.
 * @param w (Win*)
 * @param command (bool)
 * @return (void)
 */
static void side_scene(Win* w, bool command) {
    app.prof.set.sidebar = true;
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Reading")), .color = 1});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .color = 3});
    for (size_t i = 2; i < 4 && i < w->tabs.n; i++)
        tab_pin(w->tabs.p[i], true);
    w->active          = 2;
    Tab* t             = w->tabs.p[2];
    t->blocked         = 12;
    w->tabs.p[3]->seen = 0;
    w->hover           = (HitId){H_TAB, 3};
    if (command) {
        bar_open(w, BAR_NEW_TAB);
        field_set(&w->cmd, S("s"), false);
        win_insert_text(w, S("p"));
    } else {
        win_toast(w, "Closed 4 tabs", 4);
    }
}

/**
 * Open the card about the site of the active tab, with made-up facts.
 * @param w (Win*)
 * @return (void)
 */
static void site_scene(Win* w) {
    static const char* const ads[] = {"https://securepubads.g.doubleclick.net/",
                                      "https://www.google-analytics.com/",
                                      "https://cdn.taboola.com/", "https://c.amazon-adsystem.com/"};
    Tab* t                         = win_tab(w);
    for (size_t i = 0; i < 9; i++)
        block_note(t, str_c(ads[i % 5 * i % ARRAY_LEN(ads)]));
    app.prof.set.block = true;
    site_open(w, H_SECURITY);
    w->site.cookies = 14;
    w->site.stored  = 341000;
    w->site.proven  = true;
    w->site.cert    = (NetCert){"Let's Encrypt", 1803945600000};
}

/**
 * Free a window of a scene with its tabs.
 * @param w (Win*)
 * @return (void)
 */
static void drop_window(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* x = w->tabs.p[i];
        free(x->url);
        free(x->title);
        free(x->status);
        if (x->icon)
            surface_free(x->icon);
        field_free(&x->addr);
        free(x->home);
        free(x->home_title);
        free(x);
    }
    vec_free(&w->tabs);
    vec_free(&w->g.marks);
    omni_clear(&w->omni);
    field_free(&w->find);
    field_free(&w->cmd);
    free(w->toast.text);
    free(w);
}

/**
 * Paint a window in one of the scenes, W by H points at dpr, and free it again.
 * @param c (Canvas*)
 * @param scene (const char*)
 * @param W (f32)
 * @param H (f32)
 * @param dpr (f32)
 * @param dark (bool)
 * @return (void)
 */
static void paint_scene(Canvas* c, const char* scene, f32 W, f32 H, f32 dpr, bool dark) {
    fake_profile();
    app.prof.set.sidebar = false;
    app.dark             = dark;
    Win* w               = xcalloc(1, sizeof *w);
    w->w                 = W;
    w->h                 = H;
    w->dpr               = dpr;
    w->key               = strcmp(scene, "inactive") != 0;
    w->dark              = dark;
    w->mx = w->my = -1;
    w->focus      = FOCUS_PAGE;
    int n         = !strcmp(scene, "crowded") ? 18 : !strcmp(scene, "newtab") ? 3 : 4;
    for (int i = 0; i < n; i++)
        mk_tab(w, i);
    icons_for(w);
    Tab* t = w->tabs.p[0];
    if (!strcmp(scene, "normal")) {
        w->tabs.p[2]->loading = true;
        w->hover              = (HitId){H_TAB, 1};
        t->status             = str_dupz(S("https://en.wikipedia.org/wiki/B%C3%A9zier_curve"));
        profile_mark_add(&app.prof, str_c(t->url), S("Curves"), 0);
    } else if (!strcmp(scene, "omnibox")) {
        w->focus = FOCUS_ADDR;
        field_set(&t->addr, S("w"), false);
        Buf comp      = {0};
        t->addr_dirty = true;
        omni_update(&w->omni, &app.prof, S("w"), true, &comp);
        buf_puts(&t->addr.text, buf_str(&comp));
        t->addr.anchor = (u32)t->addr.text.n;
        buf_free(&comp);
        w->hover = (HitId){H_SUG, 2};
    } else if (!strcmp(scene, "downloads")) {
        fake_downloads();
        w->dl_open = true;
        w->hover   = (HitId){H_DL_ROW, 0};
    } else if (!strcmp(scene, "find")) {
        w->find_open = true;
        w->focus     = FOCUS_FIND;
        field_set(&w->find, S("curve"), false);
        w->find_n   = 12;
        w->find_i   = 3;
        w->active   = 1;
        t           = w->tabs.p[1];
        t->security = 0;
        free(t->url);
        t->url      = str_dupz(S("http://neverssl.com/online/"));
        t->loading  = true;
        t->progress = t->bar = .55f;
        t->bar_a             = 1;
    } else if (!strcmp(scene, "crowded")) {
        w->active             = 6;
        w->tabs.p[6]->loading = true;
        w->fullscreen         = true;
    } else if (!strcmp(scene, "newtab")) {
        w->active = 2;
        t         = w->tabs.p[2];
        free(t->url);
        free(t->title);
        t->url   = str_dupz(S("about:newtab"));
        t->title = str_dupz(S("New Tab"));
        field_set(&t->addr, S(""), false);
        w->focus = FOCUS_ADDR;
    } else if (!strcmp(scene, "sidebar") || !strcmp(scene, "command"))
        side_scene(w, !strcmp(scene, "command"));
    else if (!strcmp(scene, "site"))
        site_scene(w);
    chrome_layout(w);
    w->last_anim = 0;
    chrome_settle(w);
    glow_settle(w);
    Theme th = ui_theme(dark, true, app.accent);
    Mat base = canvas_transform(c);
    Paint pg = paint_color(dark ? col_hex(0x1c1c1e) : col_hex(0xffffff));
    Paint bg = paint_color(chrome_theme(w).bg);
    canvas_fill_rect(c, (Rect){0, 0, W, H}, &bg);
    Path round = {0};
    f32 rad    = chrome_radius(w, L_PAGE);
    path_rrect(&round, w->g.page, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_fill_path(c, &round, false, &pg);
    path_free(&round);
    f32 y = w->g.page.y + 44, left = w->g.page.x + 60;
    ui_text(c, (Rect){left, y, W - 60 - left, 34}, S("Rasterizing curves without tears"),
            (TextStyle){26, 650, false}, dark ? col_hex(0xf1f1f3) : col_hex(0x1d1d1f), TX_FADE);
    y += 48;
    static const char* const body[] = {
        ("A curve is flattened into line segments until no segment strays more than a fraction of "
         "a pixel"),
        "from the true shape. Coverage is then accumulated per scanline and resolved to alpha,",
        "so that neighbouring shapes meet without seams."};
    for (size_t i = 0; i < ARRAY_LEN(body); i++, y += 25)
        ui_text(c, (Rect){left, y, W - 60 - left, 22}, str_c(body[i]), (TextStyle){15, 400, false},
                th.dim, TX_FADE);
    static const LayerId order[] = {L_CHROME,  L_STATUS, L_FIND,  L_BOOST, L_LOGIN, L_PASSKEY,
                                    L_PICTURE, L_AGENT,  L_POPUP, L_TIP,   L_TOAST, L_STUCK};
    canvas_set_transform(c, base);
    for (size_t i = 0; i < ARRAY_LEN(order); i++) {
        Rect r = chrome_layer_rect(w, order[i]);
        if (rect_empty(r))
            continue;
        canvas_save(c);
        canvas_clip_rect(c, r);
        chrome_paint(w, order[i], c);
        canvas_restore(c);
    }
    if (!w->fullscreen)
        for (int i = 0; i < 3; i++)
            ui_rrect(c, (Rect){14 + 20 * (f32)i, 13, 14, 14}, 7,
                     w->key ? col_hex((u32[]){0xff5f57, 0xfebc2e, 0x28c840}[i])
                     : dark ? col_hex(0x4a4b50)
                            : col_hex(0xcfd0d3));
    drop_window(w);
    profile_close(&app.prof);
}

/**
 * Write a picture to a PNG file; false on failure.
 * @param path (const char*)
 * @param s (const Surface*)
 * @return (bool)
 */
static bool save_png(const char* path, const Surface* s) {
    Buf b   = {0};
    bool ok = png_encode(s, &b) && file_write(path, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Write a PNG of a scene, all of them for NULL, light on the left and dark on the right.
 * @param png (const char*)
 * @param scene (const char*)
 * @param w (int)
 * @param h (int)
 * @param scale (f32)
 * @return (bool)
 */
bool shell_selftest_ui(const char* png, const char* scene, int w, int h, f32 scale) {
    int only = -1;
    if (scene) {
        for (size_t i = 0; i < ARRAY_LEN(scenes); i++)
            if (!strcmp(scene, scenes[i]))
                only = (int)i;
        if (only < 0) {
            fprintf(stderr, "unknown scene %s; known:", scene);
            for (size_t i = 0; i < ARRAY_LEN(scenes); i++)
                fprintf(stderr, " %s", scenes[i]);
            fputc('\n', stderr);
            return false;
        }
    }
    if (w < 420)
        w = 960;
    if (h < 240)
        h = 400;
    if (!(scale > 0) || scale > 4)
        scale = 2;
    int rows = only >= 0 ? 1 : (int)ARRAY_LEN(scenes), gap = 24, sw = 2 * w + 3 * gap,
        sh     = rows * h + (rows + 1) * gap;
    Surface* s = surface_new((int)((f32)sw * scale), (int)((f32)sh * scale));
    if (!s)
        return false;
    Canvas* c = canvas_new(s);
    canvas_clear(c, col_hex(0x8e939c));
    for (int r = 0; r < rows; r++)
        for (int d = 0; d < 2; d++) {
            f32 x = (f32)(gap + d * (w + gap)), y = (f32)(gap + r * (h + gap));
            Path p = {0};
            path_rrect(&p, (Rect){0, 0, (f32)w, (f32)h}, (f32[8]){12, 12, 12, 12, 12, 12, 12, 12});
            canvas_save(c);
            canvas_set_transform(c, (Mat){scale, 0, 0, scale, x * scale, y * scale});
            canvas_clip_path(c, &p, false);
            paint_scene(c, scenes[only >= 0 ? only : r], (f32)w, (f32)h, scale, d == 1);
            canvas_restore(c);
            path_free(&p);
        }
    canvas_free(c);
    bool ok = save_png(png, s);
    surface_free(s);
    return ok;
}

/**
 * Write the application icon as a PNG of size by size pixels; false on failure.
 * @param png (const char*)
 * @param size (int)
 * @return (bool)
 */
bool shell_write_icon(const char* png, int size) {
    Surface* s = surface_new(size, size);
    if (!s)
        return false;
    Canvas* c = canvas_new(s);
    ui_app_icon(c, (f32)size);
    canvas_free(c);
    bool ok = save_png(png, s);
    surface_free(s);
    return ok;
}
