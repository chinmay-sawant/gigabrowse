#include "kit.h"
#include "net.h"
#include <math.h>

#define TOP 42.f
#define ROW 50.f
#define ROW_HELD 100.f
#define HOST_MAX 32

/**
 * Return the height of a row.
 * @param i (int) index of its download
 * @return (f32)
 */
static f32 row_h(int i) { return dl_asks(app.prof.dls.p[i]) ? ROW_HELD : ROW; }

/**
 * Return how many rows the panel shows, the newest download first.
 * @param w (const Win*)
 * @param h (f32*) set to the height of the panel; NULL: do not care
 * @return (int)
 */
int dl_rows(const Win* w, f32* h) {
    int n = (int)app.prof.dls.n, k = 0;
    f32 y = TOP;
    for (; k < MIN(n, DLP_ROWS) && (!k || y + row_h(n - 1 - k) < w->h - 90); k++)
        y += row_h(n - 1 - k);
    if (h)
        *h = y + 6;
    return k;
}

/**
 * Return where a row of the panel or one of its buttons is.
 * @param w (const Win*)
 * @param h (HitId) H_DL_ROW, H_DL_ACTION, H_DL_PAUSE, H_DL_KEEP or H_DL_DELETE
 * @return (Rect) empty when it is not shown
 */
Rect dl_rect(const Win* w, HitId h) {
    Rect p = w->g.dlp;
    int n = (int)app.prof.dls.n, row = n - 1 - h.i;
    if (rect_empty(p) || h.i < 0 || row < 0 || row >= dl_rows(w, NULL))
        return (Rect){0};
    f32 y = p.y + TOP;
    for (int i = n - 1; i > h.i; i--)
        y += row_h(i);
    Rect r    = {p.x + 6, y, p.w - 12, row_h(h.i)};
    bool held = dl_asks(app.prof.dls.p[h.i]);
    if (h.kind == H_DL_ROW)
        return r;
    if (h.kind == H_DL_ACTION)
        return held ? (Rect){0} : (Rect){r.x + r.w - 34, r.y + 11, 28, 28};
    if (h.kind == H_DL_PAUSE)
        return dl_can_pause(app.prof.dls.p[h.i]) ? (Rect){r.x + r.w - 62, r.y + 11, 28, 28}
                                                 : (Rect){0};
    f32 bw = (r.w - 42 - 12 - 8) / 2, bx = r.x + 42 + (h.kind == H_DL_KEEP ? bw + 8 : 0);
    return held ? (Rect){bx, r.y + 67, bw, 26} : (Rect){0};
}

/**
 * Return what is at a point of the panel.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
HitId dl_hit(const Win* w, f32 x, f32 y) {
    static const u8 kinds[] = {H_DL_KEEP, H_DL_DELETE, H_DL_PAUSE, H_DL_ROW};
    if (in(w->g.dl_all, x, y))
        return (HitId){H_DL_ALL, 0};
    for (int k = 0, rows = dl_rows(w, NULL); k < rows; k++)
        for (size_t j = 0; j < ARRAY_LEN(kinds); j++) {
            HitId h = {kinds[j], (int)app.prof.dls.n - 1 - k};
            Rect r  = dl_rect(w, h);
            if (!in(r, x, y))
                continue;
            if (h.kind == H_DL_ROW && x > r.x + r.w - 36 && row_h(h.i) == ROW)
                h.kind = H_DL_ACTION;
            return h;
        }
    return (HitId){H_DLP, 0};
}

/**
 * Tell whether a control is a row of the panel of downloads or one of its buttons.
 * @param kind (u8)
 * @return (bool)
 */
bool dl_part(u8 kind) {
    return kind == H_DL_ROW || kind == H_DL_ACTION || kind == H_DL_KEEP || kind == H_DL_DELETE ||
           kind == H_DL_PAUSE;
}

/**
 * Tell whether a download waits for the user: a whole one for Keep or Delete, one that was cut off
 * for Resume or Remove.
 * @param d (const Download*)
 * @return (bool)
 */
bool dl_asks(const Download* d) { return d->state == DL_HELD || d->state == DL_STOPPED; }

/**
 * Return what a button of a download that waits says.
 * @param d (const Download*)
 * @param yes (bool) the one that goes on with it
 * @return (const char*)
 */
const char* dl_verb(const Download* d, bool yes) {
    if (d->state == DL_HELD)
        return yes ? "Keep" : "Delete";
    return !yes ? "Remove" : d->tag && *d->tag ? "Resume" : "Start Over";
}

/**
 * Return what a download that waits asks, for those who hear it.
 * @param d (const Download*)
 * @return (const char*)
 */
const char* held_question(const Download* d) {
    if (d->state == DL_HELD)
        return "Keep or delete it?";
    return d->tag && *d->tag ? "Resume or remove it?" : "Start over or remove it?";
}

/**
 * Return how many downloads wait for an answer, without those that the user has paused.
 * @return (int)
 */
int dl_waiting(void) {
    int n = 0;
    for (size_t i = 0; i < app.prof.dls.n; i++)
        n += dl_asks(app.prof.dls.p[i]) && !app.prof.dls.p[i]->paused;
    return n;
}

/**
 * Append how long the rest of a running download takes.
 * @param d (const Download*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_rest(const Download* d, Buf* out) {
    f64 s = ceil((f64)(d->total - d->got) / d->rate);
    if (d->total <= 0 || s < 0 || s > 86400)
        return;
    if (s < 60)
        buf_printf(out, tr(" \xC2\xB7 %.0f s left"), s);
    else if (s < 3600)
        buf_printf(out, tr(" \xC2\xB7 %.0f min left"), ceil(s / 60));
    else
        buf_printf(out, tr(" \xC2\xB7 %.1f h left"), s / 3600);
}

/**
 * Append how far a running download is: "61.2 MB of 158 MB", then speed and time left when known.
 * @param d (const Download*)
 * @param out (Buf*)
 * @return (void)
 */
void dl_progress(const Download* d, Buf* out) {
    size_text(out, d->got);
    if (d->total > 0) {
        buf_puts(out, tr_text(S(" of ")));
        size_text(out, d->total);
    }
    if (d->rate < 1)
        return;
    buf_puts(out, S(" \xC2\xB7 "));
    size_text(out, (i64)d->rate);
    buf_puts(out, S("/s"));
    put_rest(d, out);
}

/**
 * Append what a download is and from which host: "Disk image from example.org". The host is spelled
 * as in the address bar, where letters of other alphabets cannot pose as Latin ones, and of a long
 * one only the site is told, as a row would cut off the end that counts.
 * @param d (const Download*)
 * @param out (Buf*)
 * @return (void)
 */
void held_words(const Download* d, Buf* out) {
    Str host = d->host ? str_c(d->host) : url_host_of(str_c(d->url));
    Str site = psl_registrable_domain(host);
    if (d->state == DL_STOPPED) {
        size_text(out, d->got);
        if (d->total > 0) {
            buf_puts(out, tr_text(S(" of ")));
            size_text(out, d->total);
        }
    } else
        file_words(d->verdict, out);
    if (!host.n)
        return;
    buf_puts(out, tr_text(S(" from ")));
    buf_puts(out, host.n > HOST_MAX && site.n ? site : host);
}

/**
 * Append a sentence about what a file could do, or about why it was cut off.
 * @param d (const Download*)
 * @param out (Buf*)
 * @return (void)
 */
void held_hint(const Download* d, Buf* out) {
    if (d->state != DL_STOPPED)
        buf_puts(out, str_c(file_hint(d->verdict)));
    else if (d->paused)
        buf_puts(out, tr_text(S("Paused.")));
    else if (d->err)
        buf_printf(out, tr("It was cut off: %.80s."),
                   strstr(d->err, "connection") ? tr("the connection was lost") : d->err);
    else
        buf_puts(out, tr_text(S("It was cut off when the browser ended.")));
}

/**
 * Draw a button of a row.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param h (HitId)
 * @param s (Str)
 * @return (void)
 */
static void paint_choice(Win* w, Canvas* c, const Theme* t, HitId h, Str s) {
    Rect r = dl_rect(w, h);
    ui_rrect(c, r, 7, t->hover);
    paint_hot(w, c, t, r, 7, h.kind, h.i);
    if (app.more_contrast)
        ui_border(c, r, 7, 1 / w->dpr, t->text);
    ui_text(c, r, s, (TextStyle){12, 500, false}, t->text, TX_CENTER);
}

/**
 * Draw the row of a download that waits: what it is, what it can do, and the two buttons.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int) index of the download
 * @return (void)
 */
void paint_held(Win* w, Canvas* c, const Theme* t, int i) {
    const Download* d = app.prof.dls.p[i];
    Rect r            = dl_rect(w, (HitId){H_DL_ROW, i});
    const char* slash = strrchr(d->path, '/');
    Buf b             = {0};
    bool trick        = d->state == DL_HELD && d->verdict.trick;
    f32 tx = r.x + 42, tw = r.w - 42 - 12;
    held_words(d, &b);
    ui_icon(c, d->state == DL_HELD ? IC_WARN : IC_FILE, r.x + 21, r.y + 24, 20,
            trick ? t->bad : t->text);
    ui_text(c, (Rect){tx, r.y + 7, tw, 18}, str_c(slash ? slash + 1 : d->path), T_BODY, t->text,
            TX_FADE);
    ui_text(c, (Rect){tx, r.y + 25, tw, 18}, buf_str(&b), T_SMALL, t->text, TX_FADE);
    b.n = 0;
    held_hint(d, &b);
    ui_text(c, (Rect){tx, r.y + 42, tw, 18}, buf_str(&b), T_SMALL, trick ? t->bad : t->dim,
            TX_FADE);
    paint_choice(w, c, t, (HitId){H_DL_DELETE, i}, str_c(dl_verb(d, false)));
    paint_choice(w, c, t, (HitId){H_DL_KEEP, i}, str_c(dl_verb(d, true)));
    buf_free(&b);
}
