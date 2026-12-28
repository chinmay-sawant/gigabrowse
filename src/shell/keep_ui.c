#include "keep_ui.h"
#include "export_ui.h"
#include "keep_find.h"
#include "keep_index.h"
#include "marks.h"
#include "seek.h"
#include "pages_priv.h"
#include "sync.h"
#include <math.h>
#include <stdio.h>

#define WAIT_MS 30000.0

enum { MESSAGE_MOST = 100 << 20, PIC_W = 360, PIC_H = 225, TRIES = 4 };

typedef struct Asked {
    KeepAskWhat what;
    u32 ticket;
    int tab;
    Page* page;
    u32 doc;
    char* url;
    bool here;
    KeepSaid said;
    Arena mem;
    f64 t0;
} Asked;

typedef struct Watched {
    int tab, tries;
    f64 due;
} Watched;

f64 keep_settle_ms = 900;

#define READ_MS 1000.0
#define SOON_MS 100
#define OWN "about:kept?page="

static struct {
    VEC(Asked*) asked;
    VEC(Watched) watched;
    VEC(int) reading;
    Map sites;
    u32 sites_gen;
    u64 sites_shut;
    bool sites_known;
    u32 last;
    Surface* picture;
} g_keep;

/**
 * Tell whether there is a page in a tab that can be kept.
 * @param t (const Tab*) or NULL
 * @return (bool)
 */
bool keep_can(const Tab* t) { return t && t->win && !t->print && is_web_url(str_c(t->url)); }

/**
 * Find the bookmark of an address; without what comes after #, if there is none with it.
 * @param url (Str)
 * @return (int) or -1
 */
int kept_find(Str url) {
    const int i          = profile_mark_find(&app.prof, url);
    const ptrdiff_t hash = str_find_ch(url, '#');
    return i < 0 && hash > 0 ? profile_mark_find(&app.prof, str_sub(url, 0, (size_t)hash)) : i;
}

/**
 * Give the space of a tab a name that lasts, if what is kept in it may be found only while it is
 * open.
 * @param t (const Tab*)
 * @return (u64) 0: it has no lock
 */
static u64 space_of(const Tab* t) {
    Settings* s = &app_home()->prof.set;
    if (!tab_quiet(t) || t->space < 0 || (size_t)t->space >= s->spaces.n)
        return 0;
    Space* x = &s->spaces.p[t->space];
    if (!x->id) {
        char now[40];
        snprintf(now, sizeof now, "%.3f", wall_ms());
        x->id = sync_hash(str_c(x->name), str_c(now), (u64)t->space);
        profile_save_settings(&app_home()->prof);
    }
    return x->id;
}

/**
 * Return what is known about a bookmark, begun if there is nothing.
 * @param t (const Tab*) where it is open
 * @param url (Str) of the bookmark
 * @return (Keep*) on the disk once keeps_put was called
 */
Keep* keep_of(const Tab* t, Str url) {
    Keeps* k = keeps_all();
    Keep* x  = keeps_find(k, url);
    if (!x) {
        x        = keeps_get(k, url);
        x->space = space_of(t);
    }
    return x;
}

/**
 * Forget a question.
 * @param i (size_t)
 * @return (void)
 */
static void drop(size_t i) {
    Asked* a = g_keep.asked.p[i];
    vec_remove(&g_keep.asked, i);
    keep_said_free(&a->said);
    arena_free(&a->mem);
    free(a->url);
    free(a);
}

/**
 * Ask something of the page of a tab.
 * @param t (Tab*)
 * @param url (Str) of the bookmark it is for
 * @param ask (KeepAsk*) its ticket is made here
 * @return (void)
 */
static void ask(Tab* t, Str url, KeepAsk* ask) {
    Page* p = tab_web_page(t);
    if (!p || app.in_page)
        return;
    for (size_t i = g_keep.asked.n; i-- > 0;)
        if (g_keep.asked.p[i]->tab == t->id && g_keep.asked.p[i]->what == ask->what)
            drop(i);
    ask->ticket = ++g_keep.last;
    Asked* a    = xcalloc(1, sizeof *a);
    *a          = (Asked){.what   = ask->what,
                          .ticket = ask->ticket,
                          .tab    = t->id,
                          .page   = p,
                          .doc    = page_document_id(p),
                          .url    = str_dupz(url),
                          .t0     = now_ms()};
    vec_push(&g_keep.asked, a);
    if (page_is_far(p)) {
        Buf b = {0};
        keep_ask_pack(&(Pack){.out = &b}, ask);
        page_host_call(p, HOST_KEEP, buf_str(&b), false, NULL);
        buf_free(&b);
    } else {
        PG(keep_far_make(p, ask, &a->said));
        a->here = true;
    }
    plat_wake();
}

/**
 * Take what a renderer says, if it was asked.
 * @param ud (void*) Tab
 * @param what (HostTopic)
 * @param bytes (Str)
 * @param out (Buf*) not used
 * @return (void)
 */
void keep_told(void* ud, HostTopic what, Str bytes, Buf* out) {
    UNUSED(out);
    const Tab* t = ud;
    Arena mem    = {0};
    KeepSaid s   = {0};
    Pack in      = {.in = bytes, .mem = &mem};
    if (what != HOST_KEEP || bytes.n > MESSAGE_MOST)
        return;
    keep_said_pack(&in, &s);
    for (size_t i = 0; !in.bad && i < g_keep.asked.n; i++) {
        Asked* a = g_keep.asked.p[i];
        if (a->here || a->tab != t->id || a->ticket != s.ticket || a->what != s.what)
            continue;
        a->said = s;
        a->mem  = mem;
        a->here = true;
        plat_wake();
        return;
    }
    keep_said_free(&s);
    arena_free(&mem);
}

/**
 * Have a copy made of the page of a tab.
 * @param t (Tab*)
 * @param url (Str) of the bookmark
 * @return (void)
 */
void keep_copy_now(Tab* t, Str url) {
    if (export_can(t))
        ask(t, url, &(KeepAsk){.what = KEEP_ASK_COPY});
}

/**
 * Tell whether a copy for a bookmark is being made.
 * @param url (Str)
 * @return (bool)
 */
bool keep_copying(Str url) {
    for (size_t i = 0; i < g_keep.asked.n; i++)
        if (g_keep.asked.p[i]->what == KEEP_ASK_COPY && str_eq(str_c(g_keep.asked.p[i]->url), url))
            return true;
    return false;
}

/**
 * Show the highlights of a page in it.
 * @param t (Tab*)
 * @param x (const Keep*)
 * @return (void)
 */
static void show_highs(Tab* t, const Keep* x) {
    KeepAsk a = {.what = KEEP_ASK_HIGHS};
    for (size_t i = 0; i < x->highs.n; i++)
        vec_push(&a.highs, ((PageMark){str_c(x->highs.p[i].text), str_c(x->highs.p[i].before),
                                       str_c(x->highs.p[i].after)}));
    ask(t, str_c(x->url), &a);
    vec_free(&a.highs);
}

/**
 * Bring the tabs that show a page up to date with its highlights.
 * @param url (Str)
 * @return (void)
 */
void keep_marks_again(Str url) {
    const Keep* x = keeps_find(keeps_all(), url);
    static const Keep none;
    KEEP_APP;
    EACH_APP(a) {
        app_enter(a);
        for (size_t i = 0; i < a->wins.n; i++)
            for (size_t k = 0; k < a->wins.p[i]->tabs.n; k++) {
                Tab* t      = a->wins.p[i]->tabs.p[k];
                const int m = t->page ? kept_find(str_c(t->url)) : -1;
                if (m >= 0 && str_eq(str_c(app.prof.marks.p[m].url), url))
                    show_highs(t, x ? x : &(Keep){.url = (char*)url.p, .highs = none.highs});
            }
    }
}

/**
 * Keep the page of a tab at once.
 * @param t (Tab*)
 * @return (Str) the address of its bookmark, borrowed from the tab
 */
static Str keep_page(Tab* t) {
    const Str url = str_c(t->url);
    const int was = kept_find(url);
    if (was >= 0)
        return str_c(app.prof.marks.p[was].url);
    profile_mark_add(&app.prof, url, tab_called(t), -1);
    if (!app.prof.incognito) {
        Keep* x = keep_of(t, url);
        x->when = floor(wall_ms());
        x->read = x->gone = 0;
        keeps_put(keeps_all(), x);
        if (app.prof.set.keep_copies && !x->copied)
            keep_copy_now(t, url);
    }
    marks_changed();
    return url;
}

/**
 * Do what Command-D is for: keep the page and say so on a card; for one that is kept, show the
 * card with the keyboard in the line for the note.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void keep_toggle(Win* w, Tab* t) {
    if (!keep_can(t)) {
        plat_beep();
        return;
    }
    const bool fresh = kept_find(str_c(t->url)) < 0;
    const Str url    = keep_page(t);
    kept_open(w, t, url, 0, fresh);
    if (!fresh)
        kept_focus(w);
}

/**
 * Mark the selected text of a page for good.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void keep_highlight(Win* w, Tab* t) {
    if (!keep_can(t) || !export_can(t) || t->reader) {
        win_toast(w, "Text of this page cannot be highlighted", 0);
        return;
    }
    ask(t, str_c(t->url), &(KeepAsk){.what = KEEP_ASK_TEXT});
}

/**
 * Open the line for a note about the highlight that was made last (button of the message).
 * @param w (Win*)
 * @return (void)
 */
static void note_last(Win* w) {
    const Tab* t  = win_tab(w);
    const int i   = t ? kept_find(str_c(t->url)) : -1;
    const Keep* x = i >= 0 ? keeps_find(keeps_all(), str_c(app.prof.marks.p[i].url)) : NULL;
    if (!x || !x->highs.n)
        return;
    kept_open(w, t, str_c(x->url), (int)x->highs.n, false);
    kept_focus(w);
}

/**
 * Take the selection as a highlight.
 * @param w (Win*)
 * @param t (Tab*)
 * @param s (const KeepSaid*)
 * @return (void)
 */
static void take_high(Win* w, Tab* t, const KeepSaid* s) {
    if (!s->ok || !s->high.n || s->high.n > KEEP_HIGH_MOST) {
        win_toast(w, s->ok ? "This is too long for a highlight" : "No text is selected", 0);
        return;
    }
    KeepHigh h = {.text   = str_dupz(s->high),
                  .before = str_dupz(str_cut(s->before, KEEP_ROUND_MOST)),
                  .after  = str_dupz(str_cut(s->after, KEEP_ROUND_MOST)),
                  .note   = str_dupz(S("")),
                  .when   = floor(wall_ms())};
    char* url  = str_dupz(keep_page(t));
    Keep* x    = keep_of(t, str_c(url));
    size_t was = x->highs.n;
    for (size_t i = 0; i < x->highs.n; i++)
        if (!strcmp(x->highs.p[i].text, h.text) && !strcmp(x->highs.p[i].before, h.before))
            was = i;
    if (was < x->highs.n) {
        keep_high_cut(x, was);
        win_toast(w, "Highlight removed", 0);
    } else if (keep_high_add(x, &h))
        win_toast_call(w, "Highlighted", "Add Note", note_last);
    else
        win_toast(w, "This page has as many highlights as can be kept", 0);
    keeps_put(keeps_all(), x);
    keep_marks_again(str_c(url));
    pages_touch(LIB_BOOKMARKS);
    keep_high_free(&h);
    free(url);
}

/**
 * plat_last_frame: take a small picture of the upper part of a page.
 * @param t (Tab*)
 * @param s (const Surface*)
 * @return (void)
 */
static void shot(Tab* t, const Surface* s) {
    UNUSED(t);
    const f32 w = (f32)s->w, h = MIN((f32)s->h, w * PIC_H / PIC_W);
    if (s->w < PIC_W / 2 || s->h < PIC_H / 2)
        return;
    g_keep.picture = surface_new(PIC_W, PIC_H);
    if (!g_keep.picture)
        return;
    Canvas* c = canvas_new(g_keep.picture);

    const f32 k = MIN(PIC_W / w, 1.f * PIC_H / h);
    canvas_fill_rect(c, (Rect){0, 0, PIC_W, PIC_H}, &(Paint){.color = {1, 1, 1, 1}});
    canvas_draw_image(c, s, (Rect){0, 0, w, h}, (Rect){(PIC_W - w * k) / 2, 0, w * k, h * k}, true);
    canvas_free(c);
}

/**
 * Write a picture of what a tab shows, small enough to be kept.
 * @param t (Tab*)
 * @param out (Buf*) a JPEG, or nothing
 * @return (void)
 */
static void take_picture(Tab* t, Buf* out) {
    plat_last_frame(t, shot);
    for (int quality = 72; g_keep.picture && quality > 20; quality -= 20) {
        out->n = 0;
        if (!jpeg_encode(g_keep.picture, quality, out) || out->n <= KEEP_PIC_MOST)
            break;
    }
    out->n = out->n <= KEEP_PIC_MOST ? out->n : 0;
    surface_free(g_keep.picture);
    g_keep.picture = NULL;
}

/**
 * Tell the kind of a page by its address, if that says it.
 * @param url (Str)
 * @param kind (KeepKind) what the page looks like
 * @return (KeepKind)
 */
static KeepKind kind_by_url(Str url, KeepKind kind) {
    static const char* const files[] = {".pdf", ".zip", ".dmg", ".docx", ".xlsx", ".pptx", ".csv"};

    static const struct {
        const char* host;
        KeepKind kind;
    } known[] = {{"youtube.com", KEEP_VIDEO},
                 {"vimeo.com", KEEP_VIDEO},
                 {"github.com", KEEP_CODE},
                 {"gitlab.com", KEEP_CODE},
                 {"codeberg.org", KEEP_CODE}};

    size_t end = url.n;
    for (size_t i = 0; i < end; i++)
        if (url.p[i] == '?' || url.p[i] == '#')
            end = i;
    const Str path = str_sub(url, 0, end), site = url_site_of(url);
    for (size_t i = 0; i < ARRAY_LEN(files); i++) {
        const size_t n = strlen(files[i]);
        if (path.n > n && str_ieq(str_sub(path, path.n - n, path.n), str_c(files[i])))
            return KEEP_FILE;
    }
    for (size_t i = 0; i < ARRAY_LEN(known) && kind != KEEP_ARTICLE; i++) {
        const size_t n = strlen(known[i].host);
        if (site.n >= n && str_eq(str_sub(site, site.n - n, site.n), str_c(known[i].host)))
            return known[i].kind;
    }
    return kind;
}

/**
 * Keep the copy that a page has given.
 * @param t (Tab*)
 * @param a (const Asked*)
 * @return (void)
 */
static void take_copy(Tab* t, const Asked* a) {
    const Export* e = &a->said.text;
    const Str url   = str_c(a->url);
    if (!a->said.ok || profile_mark_find(&app.prof, url) < 0)
        return;
    Buf text = {0}, pic = {0}, title = {0};
    size_t at = 0;
    export_finish(str_cut(e->text, KEEP_TEXT_MOST), &at, url, INFINITY, &text);
    if (!a->said.typed)
        take_picture(t, &pic);
    Keeps* k = keeps_all();
    Keep* x  = keep_of(t, url);
    x->kind  = kind_by_url(url, a->said.kind);
    buf_puts(&title, e->article && e->title.n ? e->title : tab_called(t));
    keep_copy_write(k, x,
                    &(KeepCopy){.title   = buf_str(&title),
                                .byline  = e->byline,
                                .date    = e->date,
                                .text    = buf_str(&text),
                                .picture = buf_str(&pic),
                                .article = e->article,
                                .cut     = e->text.n > KEEP_TEXT_MOST});
    pages_touch(LIB_BOOKMARKS);
    for (size_t i = 0; i < app.wins.n; i++)
        if (kept_on(app.wins.p[i]))
            win_dirty(app.wins.p[i], DIRTY(L_POPUP));
    buf_free(&title);
    buf_free(&text);
    buf_free(&pic);
}

/**
 * Write the address of the page that shows a copy.
 * @param x (const Keep*)
 * @param out (Buf*)
 * @return (void)
 */
void keep_copy_url(const Keep* x, Buf* out) {
    buf_printf(out, "about:kept?page=%llx", (unsigned long long)x->file);
}

/**
 * Show the copy of a page in a new tab.
 * @param w (Win*)
 * @param url (Str) of the bookmark
 * @return (void)
 */
void keep_show_copy(Win* w, Str url) {
    const Keep* x = keeps_find(keeps_all(), url);
    if (!x || !x->copied || keep_shut(x))
        return;
    Buf to = {0};
    keep_copy_url(x, &to);
    win_open(w, buf_str(&to), true, w->active + 1);
    buf_free(&to);
}

typedef void Offer(void* ud, const Bookmark* m, KeepHit* h);

/**
 * Find a few kept pages by what is in them.
 * @param typed (Str)
 * @param most (int)
 * @param offer (Offer*)
 * @param ud (void*)
 * @return (void)
 */
static void look_inside(Str typed, int most, Offer* offer, void* ud) {
    enum { LETTERS = 3, LOOK = 8 };

    KeepHits hits = {0};
    KeepQuery q;
    if (typed.n < LETTERS || !app.prof.marks.n)
        return;
    keeps_search(typed, LOOK, 0, &hits);
    keep_query_parse(&q, typed);
    for (size_t i = 0; i < hits.n && most > 0; i++) {
        KeepHit* h = &hits.p[i];
        if (h->in == FOUND_NAME || !keep_passage(&q, h))
            continue;
        offer(ud, &app.prof.marks.p[h->mark], h);
        most--;
    }
    keep_query_free(&q);
    keep_hits_free(&hits);
}

/**
 * Offer: a row below the address field, unless the page is open in a tab that is listed.
 * @param ud (void*) Omnibox
 * @param m (const Bookmark*)
 * @param h (KeepHit*)
 * @return (void)
 */
static void offer_row(void* ud, const Bookmark* m, KeepHit* h) {
    Omnibox* o = ud;
    for (int i = 0; i < o->n; i++)
        if (o->s[i].kind == SUG_TAB && !strcmp(o->s[i].url, m->url))
            return;
    omni_offer(o, SUG_KEPT, str_c(m->title), str_c(m->url), 0, 58);
    for (int i = 0; i < o->n; i++)
        if (o->s[i].kind == SUG_KEPT && !o->s[i].note && !strcmp(o->s[i].url, m->url)) {
            o->s[i].note = h->passage;
            h->passage   = NULL;
        }
}

/**
 * Offer kept pages in which what was typed is found.
 * @param w (Win*)
 * @param typed (Str)
 * @return (void)
 */
void keeps_offer(Win* w, Str typed) { look_inside(typed, 2, offer_row, &w->omni); }

/**
 * Offer: a row of Command-K.
 * @param ud (void*) SeekList
 * @param m (const Bookmark*)
 * @param h (KeepHit*)
 * @return (void)
 */
static void seek_row(void* ud, const Bookmark* m, KeepHit* h) {
    seek_add(ud, (SeekRow){.group = SEEK_KEEPS,
                           .kind  = SEEK_PAGE,
                           .icon  = IC_STAR_FULL,
                           .score = SEEK_FAIR,
                           .title = m->title,
                           .note  = h->passage,
                           .url   = m->url});
}

/**
 * SeekSource: kept pages in which what was typed is found.
 * @param q (Seek*)
 * @param out (SeekList*)
 * @return (void)
 */
void keeps_seek(Seek* q, SeekList* out) { look_inside(q->all, 4, seek_row, out); }

/**
 * Offer the copy of a page that could not be loaded.
 * @param into (Element*)
 * @param url (Str)
 * @return (void)
 */
void kept_offer(Element* into, Str url) {
    const int i   = kept_find(url);
    const Keep* x = i < 0 ? NULL : keeps_find(keeps_all(), str_c(app.prof.marks.p[i].url));
    if (!x || !x->copied || keep_shut(x))
        return;
    Buf to = {0};
    keep_copy_url(x, &to);
    link_to(into, "btn alt", buf_str(&to), S("Open Kept Copy"));
    buf_free(&to);
}

/**
 * Look at the page of a tab in a moment, as it is another one now.
 * @param t (Tab*)
 * @return (void)
 */
void keep_watch(Tab* t) {
    const Str url = str_c(t->url);
    if (!t->win || (!str_starts(url, S(OWN)) && (!is_web_url(url) || kept_find(url) < 0)))
        return;
    for (size_t i = g_keep.watched.n; i-- > 0;)
        if (g_keep.watched.p[i].tab == t->id)
            vec_remove(&g_keep.watched, i);
    vec_push(&g_keep.watched, ((Watched){t->id, 0, now_ms() + MIN(SOON_MS, keep_settle_ms)}));
}

/**
 * Open the copy of the page in front (button of the message).
 * @param w (Win*)
 * @return (void)
 */
static void open_copy(Win* w) {
    const Tab* t = win_tab(w);
    const int i  = t ? kept_find(str_c(t->url)) : -1;
    if (i >= 0)
        keep_show_copy(w, str_c(app.prof.marks.p[i].url));
}

/**
 * Follow the reading of an unread page that was opened.
 * @param t (const Tab*)
 * @param x (const Keep*) or NULL
 * @return (void)
 */
static void begin_reading(const Tab* t, const Keep* x) {
    if (!keep_unread(x))
        return;
    for (size_t i = 0; i < g_keep.reading.n; i++)
        if (g_keep.reading.p[i] == t->id)
            return;
    vec_push(&g_keep.reading, t->id);
}

/**
 * Look at a page that is kept and has been opened: show its highlights, and make a copy if it has
 * none.
 * @param t (Tab*)
 * @param tries (int) how often that was done
 * @return (bool) again in a while: it may still be building itself
 */
static bool look_at(Tab* t, int tries) {
    const Str at = str_c(t->url);
    const int i  = t->failed || !t->page ? -1 : kept_find(at);
    if (str_starts(at, S(OWN)) && t->page) {
        const Keep* own = keeps_by_file(keeps_all(), id_of(str_sub(at, sizeof OWN - 1, at.n)));
        if (own && own->highs.n && !keep_shut(own))
            show_highs(t, own);
        return false;
    }
    if (i < 0)
        return false;
    const Str url     = str_c(app.prof.marks.p[i].url);
    const Keep* x     = keeps_find(keeps_all(), url);
    const bool wanted = export_can(t) && !app.prof.incognito && app.prof.set.keep_copies &&
                        (!x || !x->copied) && !keep_copying(url);
    if (wanted && tries)
        keep_copy_now(t, url);
    if (!x || (!x->highs.n && !x->copied))
        return wanted && !tries;
    if (!tries)
        begin_reading(t, x);
    show_highs(t, x);
    return x->highs.n > 0 || (wanted && !tries);
}

/**
 * Deal with an answer about highlights: look again later if some were not found, and offer the
 * copy when the page is gone.
 * @param w (Win*)
 * @param t (Tab*)
 * @param a (const Asked*)
 * @return (void)
 */
static void highs_shown(Win* w, Tab* t, const Asked* a) {
    const Keep* x = keeps_find(keeps_all(), str_c(a->url));
    if (!x)
        return;
    if ((a->said.status == 404 || a->said.status == 410) && x->copied && win_tab(w) == t) {
        win_toast_call(w, "This page is gone, but you have a copy of it", "Open Kept Copy",
                       open_copy);
        return;
    }
    if (a->said.found >= x->highs.n)
        for (size_t i = g_keep.watched.n; i-- > 0;)
            if (g_keep.watched.p[i].tab == t->id && g_keep.watched.p[i].tries)
                vec_remove(&g_keep.watched, i);
}

/**
 * Find the window with a tab, and make its App the one at work.
 * @param id (int)
 * @param t (Tab**)
 * @return (Win*) or NULL
 */
static Win* window_of(int id, Tab** t) {
    EACH_APP(a)
    for (size_t i = 0; i < a->wins.n; i++) {
        Win* w = a->wins.p[i];
        for (size_t k = 0; k <= w->tabs.n; k++) {
            *t = k < w->tabs.n ? w->tabs.p[k] : w->peek;
            if (*t && (*t)->id == id) {
                app_enter(a);
                return w;
            }
        }
    }
    return NULL;
}

/**
 * Tell which spaces are shut, as one number.
 * @return (u64)
 */
static u64 shut_now(void) {
    const Settings* s = &app_home()->prof.set;
    u64 h             = 0;
    for (size_t i = 0; i < s->spaces.n; i++)
        h = h * 31 + (space_shut((int)i) ? (u64)s->spaces.p[i].id + 1 : 0);
    return h;
}

/**
 * Count the pages of each site that are kept, when the bookmarks have changed.
 * @return (void)
 */
static void count_sites(void) {
    const u64 shut = shut_now();
    if (g_keep.sites_known && g_keep.sites_gen == app.prof.marks_gen && g_keep.sites_shut == shut)
        return;
    map_free(&g_keep.sites);
    g_keep.sites       = (Map){0};
    g_keep.sites_known = true;
    g_keep.sites_gen   = app.prof.marks_gen;
    g_keep.sites_shut  = shut;
    for (size_t i = 0; i < app.prof.marks.n; i++) {
        const Str url = str_c(app.prof.marks.p[i].url), site = site_of(url);
        if (site.n && !keep_hides(url))
            map_set(&g_keep.sites, site, (void*)((uintptr_t)map_get(&g_keep.sites, site) + 1));
    }
}

/**
 * Tell how many pages of a site are kept, without counting: painting asks this.
 * @param url (Str)
 * @return (int)
 */
int keep_of_site(Str url) {
    const Str site = g_keep.sites_known && g_keep.sites_shut == shut_now() ? site_of(url) : S("");
    return site.n ? (int)(uintptr_t)map_get(&g_keep.sites, site) : 0;
}

/**
 * Tell whether the end of the page of a tab is in sight.
 * @param t (const Tab*)
 * @return (bool)
 */
static bool at_end(const Tab* t) {
    enum { NEAR_END = 120 };

    Rect all;
    f32 x, y, w, h, dpr;
    page_scroll_pos(t->page, &x, &y);
    page_viewport(t->page, &w, &h, &dpr);
    return page_extent(t->page, &all) && h > 0 && y + h >= all.y + all.h - NEAR_END;
}

/**
 * Mark pages as read once their end was in sight.
 * @param now (f64)
 * @return (f64) when to come again
 */
static f64 read_on(f64 now) {
    f64 next = INFINITY;
    for (size_t i = g_keep.reading.n; i-- > 0;) {
        KEEP_APP;
        Tab* t        = NULL;
        Win* w        = window_of(g_keep.reading.p[i], &t);
        const int m   = w && t->page && !t->failed ? kept_find(str_c(t->url)) : -1;
        const Keep* x = m < 0 ? NULL : keeps_find(keeps_all(), str_c(app.prof.marks.p[m].url));
        if (!keep_unread(x)) {
            vec_remove(&g_keep.reading, i);
            continue;
        }
        if (win_tab(w) != t) {
            next = MIN(next, now + 10 * READ_MS);
            continue;
        }
        next = MIN(next, now + READ_MS);
        if (t->loading || now - t->t_load < 3 * READ_MS || !at_end(t))
            continue;
        ((Keep*)x)->read = floor(wall_ms());
        keeps_put(keeps_all(), x);
        pages_touch(LIB_BOOKMARKS);
        vec_remove(&g_keep.reading, i);
    }
    return next;
}

/**
 * Take over the answers that have come.
 * @param now (f64)
 * @return (f64) when to come again
 */
static f64 answers(f64 now) {
    f64 next = INFINITY;
    for (size_t i = g_keep.asked.n; i-- > 0;) {
        KEEP_APP;
        Asked* a        = g_keep.asked.p[i];
        Tab* t          = NULL;
        Win* w          = window_of(a->tab, &t);
        Page* p         = w ? tab_web_page(t) : NULL;
        const bool same = p && p == a->page && page_document_id(p) == a->doc;
        if (same && !a->here && now - a->t0 < WAIT_MS) {
            next = MIN(next, a->t0 + WAIT_MS);
            continue;
        }
        if (same && a->here) {
            if (a->what == KEEP_ASK_COPY)
                take_copy(t, a);
            else if (a->what == KEEP_ASK_HIGHS)
                highs_shown(w, t, a);
            else {
                const KeepSaid s = a->said;
                vec_remove(&g_keep.asked, i);
                take_high(w, t, &s);
                vec_push(&g_keep.asked, a);
                drop(g_keep.asked.n - 1);
                return now;
            }
        }
        drop(i);
    }
    return next;
}

/**
 * Go on with what was asked of pages, and look at those that were opened.
 * @param now (f64)
 * @return (f64) when to come again; INFINITY when nothing is to do
 */
f64 keep_pump(f64 now) {
    f64 next = g_keep.asked.n ? answers(now) : INFINITY;
    if (app.wins.n && app.prof.marks.n && now - frame_log.launched > 3000)
        count_sites();
    next = MIN(next, read_on(now));
    for (size_t i = g_keep.watched.n; i-- > 0;) {
        KEEP_APP;
        Watched* x = &g_keep.watched.p[i];
        if (now < x->due) {
            next = MIN(next, x->due);
            continue;
        }
        Tab* t      = NULL;
        Win* w      = window_of(x->tab, &t);
        const int n = x->tries++;
        x->due      = now + keep_settle_ms * (n + 2);
        next        = MIN(next, x->due);
        if (w && t->loading && n < TRIES * 4)
            continue;
        if (!w || !look_at(t, n) || n + 1 >= TRIES)
            vec_remove(&g_keep.watched, i);
        next = MIN(next, now + 1);
    }
    for (size_t i = 0; i < app.wins.n; i++)
        next = MIN(next, kept_tick(app.wins.p[i], now));
    if (keeps_there() && index_pump(keeps_all(), false))
        next = MIN(next, now + 50);
    return next;
}

/**
 * Forget all questions, as the browser ends.
 * @return (void)
 */
void keep_ends(void) {
    while (g_keep.asked.n)
        drop(g_keep.asked.n - 1);
    vec_free(&g_keep.watched);
    vec_free(&g_keep.reading);
    map_free(&g_keep.sites);
    g_keep.sites_known = false;
}
