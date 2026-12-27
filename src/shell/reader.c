#include "keep_ui.h"
#include "dev_far.h"
#include "export_ui.h"
#include "print.h"
#include "reader_page.h"
#include "webax_far.h"
#include "ext_far.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>

#define AGAIN_MS 1e4

struct Reader {
    ReaderPage at;
    Document* under;
    char* go;
};

/**
 * Write the look that the user has chosen, as ReaderPage has it.
 * @param out (char[40])
 * @return (Str)
 */
static Str look_text(char out[40]) {
    static const char* const themes[] = {"auto", "light", "sepia", "dark"};
    const Settings* set               = &app.prof.set;
    snprintf(out, 40, "%s s%d %s", themes[set->reader_theme], set->reader_size,
             set->reader_sans ? "sans" : "serif");
    return str_c(out);
}

/**
 * PageHost.build_page: fill the reader page from the page of the tab.
 * @param ud (void*) Tab
 * @param pg (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool build(void* ud, Page* pg, Document* d, Str url, Str err) {
    Reader* r = ((Tab*)ud)->reader;
    return r && reader_page_build(&r->at, pg, d);
}

/**
 * PageHost.follow: keep where a link leads; reader_step goes there when no page is on the stack.
 * A part of the page that is not in the article is shown in the page.
 * @param ud (void*) Tab
 * @param url (Str)
 * @return (bool) false for a place in the reader page itself
 */
static bool follow(void* ud, Str url) {
    Tab* t  = ud;
    Buf go  = {0};
    bool on = t->reader && reader_page_follow(&t->reader->at, url, &go);
    if (on) {
        set_z(&t->reader->go, buf_str(&go));
        plat_wake();
    }
    buf_free(&go);
    return on;
}

/**
 * PageHost.status: the address of a hovered link, but not of a control of ours.
 * @param ud (void*) Tab
 * @param s (Str)
 * @return (void)
 */
static void status(void* ud, Str s) {
    Tab* t = ud;
    if (!t->win)
        return;
    set_z(&t->status, str_starts(s, S("about:")) ? S("") : str_sub(s, 0, 2000));
    win_dirty(t->win, DIRTY(L_STATUS));
}

/**
 * Return the page of the web that a tab holds, also when the reader covers it.
 * @param t (const Tab*)
 * @return (Page*) or NULL
 */
Page* tab_web_page(const Tab* t) {
    return t->reader ? t->reader->at.under : t->print ? t->print->under : t->page;
}

/**
 * Free the reader of a tab, if it has one, and give the tab its page back.
 * @param t (Tab*)
 * @return (void)
 */
void reader_drop(Tab* t) {
    Reader* r = t->reader;
    if (!r)
        return;
    PG(page_free(t->page));
    t->page   = r->at.under;
    t->reader = NULL;
    art_pairs_free(&r->at.pairs);
    free(r->go);
    free(r);
}

/**
 * Give the page of a tab what it missed while another one was in its place.
 * @param t (Tab*) in a window
 * @return (void)
 */
void take_place(Tab* t) {
    Win* w    = t->win;
    bool here = win_tab(w) == t;
    t->pw     = 0;
    tab_fit(t);
    PG(page_set_dark(t->page, w->dark);
       page_focus(t->page, here && w->key && w->focus == FOCUS_PAGE));
    if (!t->win)
        return;
    set_z(&t->status, S(""));
    if (here) {
        w->page_down = false;
        w->buttons   = 0;
        plat_ime_reset(w);
        plat_ax_changed(w);
        plat_ax_loaded(w);
    }
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
}

/**
 * Leave the reader of a tab, if it is on, for the page as it was, at the same place of the text.
 * @param t (Tab*) in a window; no page may be on the stack
 * @return (void)
 */
void reader_close(Tab* t) {
    Reader* r = t->reader;
    if (!r)
        return;
    if (win_tab(t->win) == t)
        find_close(t->win);
    PG(page_resize(r->at.under, t->pw, t->ph, t->win->dpr);
       if (page_document(r->at.under) == r->under) page_is_far(t->page)
           ? (void)page_reader(t->page, NULL, READER_BACK, S(""))
           : reader_page_back(&r->at));
    if (!t->win)
        return;
    reader_drop(t);
    take_place(t);
}

/**
 * PageHost.block: refuse what the page of the tab may not load either. That was counted when the
 * page asked for it.
 * @param ud (void*) Tab
 * @param url (Str)
 * @param dest (Str)
 * @return (bool)
 */
static bool refuse(void* ud, Str url, Str dest) {
    Str of = tab_url(ud);
    return block_on(of) && block_wants(of, url, dest);
}

/**
 * Return the callbacks of the reader page of a tab.
 * @param t (Tab*)
 * @return (PageHost)
 */
static PageHost reader_host(Tab* t) {
    PageHost h = tab_host(t);
    return (PageHost){.ud            = t,
                      .status        = status,
                      .cursor        = h.cursor,
                      .invalidate    = h.invalidate,
                      .video         = h.video,
                      .open          = h.open,
                      .console       = h.console,
                      .download_from = h.download_from,
                      .clipboard     = h.clipboard,
                      .scale         = h.scale,
                      .context_menu  = h.context_menu,
                      .block         = refuse,
                      .build_page    = build,
                      .follow        = follow,
                      .of_renderer   = export_told};
}

/**
 * Have the renderer of the page below build the reader page.
 * @param r (Reader*)
 * @return (bool) false: there is no article
 */
static bool open_far(Reader* r) {
    const ReaderGot got = page_reader(r->at.page, r->at.under, READER_OPEN, str_c(r->at.look));
    r->at.part          = got == READER_PART;
    return got != READER_NONE;
}

/**
 * Show the article of the page of a tab in the reader; say so when there is none. Scripts of that
 * page can close the tab in between: then it is freed with the reader.
 * @param t (Tab*) in a window, without a reader
 * @return (void)
 */
static void reader_open(Tab* t) {
    PageHost h = reader_host(t);
    Reader* r  = NULL;
    Page* p    = NULL;
    bool web = is_web_url(str_c(t->url)), some = false;

    t->read_again = false;
    if (web)
        PG(page_update_rendering(t->page));
    if (web && t->win)
        PG(p = page_new(tab_browser(t), &h, t->pw, t->ph, t->win->dpr));
    if (p) {
        r         = xcalloc(1, sizeof *r);
        r->at     = (ReaderPage){.under = t->page, .page = p};
        r->under  = page_document(t->page);
        t->reader = r;
        t->page   = p;
        look_text(r->at.look);
        PG(page_set_dark(p, t->win->dark); page_show(p, t->shown);
           some = page_is_far(r->at.under) ? open_far(r) : reader_page_open(&r->at));
    }
    if (!t->win)
        return;
    if (!some) {
        reader_drop(t);
        win_toast(t->win, "There is no article on this page", 0);
        return;
    }
    if (win_tab(t->win) == t)
        find_close(t->win);
    if (t->win)
        take_place(t);
}

/**
 * Return the size of the text in readers, in percent of the one to begin with.
 * @return (int)
 */
int reader_percent(void) {
    static const int px[SIZES] = {SIZE_0, SIZE_1, SIZE_2, SIZE_3, SIZE_4, SIZE_5};
    return (int)lroundf(100.f * (f32)px[app.prof.set.reader_size] / (f32)px[READER_SIZE]);
}

/**
 * Choose another text size, within what there is.
 * @param size (int)
 * @return (void)
 */
static void set_size(int size) { app.prof.set.reader_size = CLAMP(size, 0, SIZES - 1); }

/**
 * Show the reader of a tab in the look that was chosen.
 * @param t (const Tab*) or NULL
 * @return (void)
 */
static void restyle(const Tab* t) {
    char look[40];
    if (!t || !t->reader || t->print)
        return;
    if (page_is_far(t->page))
        PG(page_reader(t->page, NULL, READER_LOOK, look_text(look)));
    else
        PG(reader_page_look(&t->reader->at, look_text(look)));
}

/**
 * Keep the look that was chosen, and show it in all readers.
 * @return (void)
 */
static void look_changed(void) {
    profile_save_settings(&app.prof);
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            restyle(w->tabs.p[k]);
        restyle(w->peek);
        win_dirty(w, DIRTY_PAGES);
    }
}

/**
 * Carry out what a control of the bar says.
 * @param act (Str)
 * @return (void)
 */
static void act_on(Str act) {
    Settings* set = &app.prof.set;
    int n         = act.n ? act.p[act.n - 1] - '0' : 0;
    if (str_eq(act, S("size+")) || str_eq(act, S("size-")))
        set_size(set->reader_size + (act.p[4] == '+' ? 1 : -1));
    else if (str_starts(act, S("theme")))
        set->reader_theme = CLAMP(n, 0, 3);
    else if (str_starts(act, S("font")))
        set->reader_sans = n == 1;
    look_changed();
}

/**
 * Carry out a command that is about the reader, or that means something else while it is on.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) false when it is still to be carried out, by the page, which then is there again
 */
bool reader_command(Win* w, int cmd) {
    Tab* t = win_tab(w);
    if (!t || !t->page || app.in_page || (cmd != CMD_READER && !t->reader))
        return false;
    switch (cmd) {
    case CMD_READER:
        if (t->reader)
            reader_close(t);
        else
            reader_open(t);
        return true;
    case CMD_ZOOM_IN:
    case CMD_ZOOM_OUT:
        set_size(app.prof.set.reader_size + (cmd == CMD_ZOOM_IN ? 1 : -1));
        look_changed();
        return true;
    case CMD_ZOOM_RESET:
        set_size(READER_SIZE);
        look_changed();
        return true;
    case CMD_BACK:
    case CMD_FORWARD:
    case CMD_RELOAD:
    case CMD_RELOAD_HARD:
    case CMD_STOP:
    case CMD_STYLE_SITE:
    case CMD_HIDE_ELEMENT:
        reader_close(t);
        return !t->win;
    default:
        return false;
    }
}

/**
 * Have the page of a tab looked at again, whether it has an article.
 * @param t (Tab*)
 * @return (void)
 */
void reader_recheck(Tab* t) {
    t->article_due   = now_ms();
    t->article_tries = 0;
}

/**
 * Tell whether a tab is on its way back to the reader, or to the page it had in the last run: what
 * it has meanwhile is not shown.
 * @param t (const Tab*)
 * @param ground (Color*) what to show, as the reader will look; may be NULL
 * @return (bool)
 */
bool reader_veil(const Tab* t, Color* ground) {
    if (ground_waits(t, ground))
        return true;
    if (!t->read_again || !t->page || t->reader || !t->win)
        return false;
    int theme = app.prof.set.reader_theme;
    if (ground)
        *ground = theme == 2                               ? col_hex(0xf7f0e2)
                  : theme == 3 || (!theme && t->win->dark) ? col_hex(0x1b1b1d)
                                                           : col_hex(0xfdfdfc);
    return true;
}

/**
 * Tell whether what a tab shows has changed since it was painted.
 * @param t (Tab*) with a page
 * @return (bool)
 */
bool tab_needs_paint(Tab* t) { return !reader_veil(t, NULL) && page_needs_paint(t->page); }

/**
 * Tell whether a video beneath the page of a tab has another picture.
 * @param t (Tab*) with a page
 * @return (bool)
 */
bool tab_video_news(Tab* t) { return !reader_veil(t, NULL) && page_video_news(t->page); }

/**
 * Tell whether a tab can return to the reader, or has to show its page: the article is there, all
 * of the page is, or it takes too long.
 * @param t (const Tab*) with a page
 * @param now (f64) now_ms()
 * @return (bool)
 */
static bool can_read_again(const Tab* t, f64 now) {
    return !t->loading || now - t->t_load > AGAIN_MS ||
           (t->article && !t->pending && t->article_doc == page_document(t->page));
}

/**
 * PageHost.of_renderer.
 * @param ud (void*) Tab
 * @param from (Page*) the page of the tab, or a frame with a renderer of its own
 * @param what (HostTopic)
 * @param bytes (Str)
 * @param out (Buf*) or NULL
 * @return (void)
 */
void far_host_told(void* ud, Page* from, HostTopic what, Str bytes, Buf* out) {
    const Tab* t     = ud;
    const bool shown = t->page && page_top(from) == t->page;
    if (shown && what == HOST_AX_NEWS)
        webax_far_told(from, bytes);
    else if (shown && what == HOST_EXT)
        ext_far_said(from, bytes, out);
    else if (from == t->page && what == HOST_DEV)
        dev_far_said(from, bytes, out);
    else if (page_top(from) == from && what == HOST_KEEP)
        keep_told(ud, what, bytes, out);
    else
        export_told(ud, from, what, bytes, out);
}

/**
 * PageHost.article: a page that is far looks like an article, or no longer.
 * @param ud (void*) Tab
 * @param is (bool)
 * @return (void)
 */
void article_told(void* ud, bool is) {
    Tab* t         = ud;
    Page* p        = tab_web_page(t);
    t->article     = is && is_web_url(str_c(t->url));
    t->article_doc = p ? page_document(p) : NULL;
    if (t->win)
        win_dirty(t->win, DIRTY(L_CHROME));
}

/**
 * Look for an article in the page of a tab: once it is there, and a few times after that.
 * @param t (Tab*)
 * @return (f64) when to look again
 */
static f64 look(Tab* t) {
    f64 now = now_ms();
    if (win_layer(t) == L__N)
        return INFINITY;
    if (t->read_again && can_read_again(t, now)) {
        t->read_again = false;
        win_dirty(t->win, DIRTY_PAGES);
        if ((t->article || !t->loading) && !t->failed)
            reader_open(t);
        return 0;
    }
    if (page_is_far(t->page)) {
        if (t->article && t->article_doc != page_document(t->page)) {
            t->article = false;
            win_dirty(t->win, DIRTY(L_CHROME));
        }
        return INFINITY;
    }
    if (t->article_due <= 0)
        return INFINITY;
    if (now < t->article_due)
        return t->article_due;
    Document* d = page_document(t->page);
    bool was    = t->article;
    if (d != t->article_doc) {
        t->article_doc  = d;
        t->article_seen = 0;
        t->article      = false;
    }
    if (!d || !is_web_url(str_c(t->url)) || page_pdf(t->page, NULL)) {
        t->article     = false;
        t->article_due = 0;
    } else if (d->version != t->article_seen && !str_eq(page_ready_state(t->page), S("loading"))) {
        ArtScan s = {0};
        art_scan(&s, d);
        t->article = art_is_article(&s);
        art_scan_free(&s);
        t->article_seen = d->version;
    }
    f64 took = now_ms() - now;
    if (t->article_due > 0)
        t->article_due = t->loading               ? now + MAX(400, took * 40)
                         : t->article_tries++ < 3 ? now + 900 * t->article_tries
                                                  : 0;
    if (was != t->article)
        win_dirty(t->win, DIRTY(L_CHROME));
    if (t->read_again && t->article)
        return 0;
    return t->article_due > 0 ? t->article_due : INFINITY;
}

/**
 * Go where a link of the reader leads, or carry out what a control says.
 * @param t (Tab*)
 * @param u (Str)
 * @return (void)
 */
static void go_on(Tab* t, Str u) {
    if (str_starts(u, S("about:reader?t="))) {
        act_on(str_sub(u, 15, u.n));
        return;
    }
    Str base    = str_c(t->url);
    ptrdiff_t h = str_find_ch(u, '#'), b = str_find_ch(base, '#');
    if (h >= 0 && str_eq(str_sub(u, 0, (size_t)h), str_sub(base, 0, b < 0 ? base.n : (size_t)b)))
        reader_close(t);
    if (t->win)
        PG(page_navigate(tab_web_page(t), u));
}

/**
 * Do what is due for the reader of a tab: go on with the page below, follow a link, and look
 * whether a page has an article.
 * @param t (Tab*) in a window, with a page
 * @param budget (f64) ms
 * @return (f64) when to call again
 */
f64 reader_step(Tab* t, f64 budget) {
    Reader* r = t->reader;
    if (!r)
        return look(t);
    Page* under = r->at.under;
    if (page_document(under) == r->under)
        PG(page_step(under, budget / 4));
    if (!t->win)
        return INFINITY;
    if (page_document(under) != r->under) {
        reader_close(t);
        return 0;
    }
    if (r->go) {
        char* go = r->go;
        r->go    = NULL;
        go_on(t, str_c(go));
        free(go);
        return 0;
    }
    if (r->at.part &&
        !(page_is_far(under) ? t->loading : str_eq(page_ready_state(under), S("loading")))) {
        reader_close(t);
        if (t->win)
            reader_open(t);
        return 0;
    }
    return page_next_wake(under);
}
