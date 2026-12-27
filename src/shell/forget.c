#include "pick.h"
#include "shelf.h"
#include "window_priv.h"

typedef struct Look {
    const Traces* t;
    Map urls;
    size_t gone;
    bool changed;
} Look;

/**
 * Tell whether an address is one of those removed.
 * @param l (Look*)
 * @param url (Str)
 * @param title (Str)
 * @return (bool)
 */
static bool is_meant(Look* l, Str url, Str title) {
    Words* w = l->t->words;
    return map_has(&l->urls, url) || (w && words_score(w, title, url) > 0);
}

/**
 * Tell whether a tab, its history or its home is one of the pages removed.
 * @param l (Look*)
 * @param x (const SessTab*)
 * @return (bool)
 */
static bool touches(Look* l, const SessTab* x) {
    bool yes = is_meant(l, str_c(x->url ? x->url : ""), str_c(x->title ? x->title : "")) ||
               (x->home && is_meant(l, str_c(x->home), S("")));
    for (size_t i = 0; i < x->trail.n && !yes; i++)
        yes = is_meant(l, x->trail.p[i].url, S(""));
    return yes;
}

/**
 * Take pages out of the history of a tab, and a home that is one of them.
 * @param l (Look*)
 * @param x (SessTab*)
 * @return (bool) something was taken out
 */
static bool strip_past(Look* l, SessTab* x) {
    size_t n = 0, had = x->trail.n;
    int at = -1;
    for (size_t i = 0; i < had; i++) {
        PageStop s = x->trail.p[i];
        if (is_meant(l, s.url, S(""))) {
            free((char*)s.url.p);
            continue;
        }
        if ((int)i == x->at)
            at = (int)n;
        x->trail.p[n++] = s;
    }
    x->trail.n = n;
    x->at      = at;
    bool home  = x->home && is_meant(l, str_c(x->home), S(""));
    if (home) {
        free(x->home);
        free(x->home_title);
        x->home = x->home_title = NULL;
    }
    return home || n < had;
}

/**
 * Free a tab of a record.
 * @param x (SessTab*)
 * @return (void)
 */
static void drop_tab(SessTab* x) {
    SessWin w = {0};
    Session s = {0};
    vec_push(&w.tabs, *x);
    vec_push(&s, w);
    session_free(&s);
}

/**
 * Take tabs and pages of their history out of a window of a record.
 * @param l (Look*)
 * @param w (SessWin*)
 * @return (bool) something was taken out
 */
static bool strip_window(Look* l, SessWin* w) {
    VEC(int) to = {0};
    size_t n = 0, had = w->tabs.n;
    bool any = false;
    for (size_t i = 0; i < had; i++) {
        SessTab x = w->tabs.p[i];
        if (is_meant(l, str_c(x.url), str_c(x.title))) {
            drop_tab(&x);
            vec_push(&to, -1);
            continue;
        }
        any |= strip_past(l, &x);
        vec_push(&to, (int)n);
        w->tabs.p[n++] = x;
    }
    w->tabs.n = n;
    split_renumber(w, to.p, to.n);
    w->active = (size_t)w->active < had ? MAX(0, to.p[w->active]) : 0;
    vec_free(&to);
    l->gone += had - n;
    return any || n < had;
}

/**
 * Keep an entry as it is now for Undo, unless an earlier state of it is kept already.
 * @param c (const ClosedTab*)
 * @return (void)
 */
static void keep_entry(const ClosedTab* c) {
    ClosedList* l = &app.shelf.cleared;
    for (size_t i = 0; i < l->n; i++)
        if (l->p[i].id == c->id)
            return;
    ClosedTab was;
    archive_copy(c, &was);
    vec_push(l, was);
}

/**
 * Take pages out of an entry (ArchivePick). Undo gets it as it was.
 * @param c (ClosedTab*)
 * @param ud (void*) Look
 * @return (bool) nothing is left of it
 */
static bool strip_entry(ClosedTab* c, void* ud) {
    Look* l = ud;
    if (c->when < l->t->to)
        return false;
    if (!c->folder && is_meant(l, str_c(c->url), closed_title(c))) {
        keep_entry(c);
        l->gone++;
        return true;
    }
    bool any = !c->folder && touches(l, &c->past);
    for (size_t i = 0; c->folder && i < closed_tabs(c) && !any; i++)
        any = touches(l, &c->folder->s.p[0].tabs.p[i]);
    if (!any)
        return false;
    keep_entry(c);
    l->changed = true;
    if (!c->folder) {
        strip_past(l, &c->past);
        return false;
    }
    strip_window(l, &c->folder->s.p[0]);
    return !closed_tabs(c);
}

/**
 * Keep the text of a backup for Undo, unless an earlier one is kept already.
 * @param when (f64)
 * @return (void)
 */
static void keep_copy(f64 when) {
    OldCopies* v = &app.shelf.copies;
    for (size_t i = 0; i < v->n; i++)
        if (v->p[i].when == when)
            return;
    OldCopy c = {.when = when};
    if (backup_text(when, &c.text))
        vec_push(v, c);
    else
        buf_free(&c.text);
}

/**
 * Take pages out of a backup, or delete it when it is of the time that is to be forgotten or has
 * nothing left.
 * @param l (Look*)
 * @param when (f64)
 * @return (bool) it is gone as a whole
 */
static bool strip_copy(Look* l, f64 when) {
    Backup b     = {0};
    bool changed = false, whole = when >= l->t->from && when < l->t->to;
    size_t left = 0;
    if (!whole && when >= l->t->to && backup_read(when, &b)) {
        for (size_t i = 0; i < b.s.n; i++) {
            changed |= strip_window(l, &b.s.p[i]);
            left += b.s.p[i].tabs.n + b.s.p[i].folders.n;
        }
    }
    if (whole || changed)
        keep_copy(when);
    if (whole || (changed && !left))
        backup_delete(when);
    else if (changed)
        backup_write(&b);
    backup_free(&b);
    return whole;
}

/**
 * Take what was removed from the history out of the archive and the backups too.
 * @param t (const Traces*)
 * @param more (bool) Undo is to bring back what went before as well
 * @param copies (size_t*) how many backups are gone as a whole
 * @return (size_t) how many tabs and folders left the archive
 */
size_t traces_forget(const Traces* t, bool more, size_t* copies) {
    Look l          = {.t = t};
    ClosedList out  = {0};
    BackupTimes all = {0};
    if (!more)
        traces_drop();
    for (size_t i = 0; i < app.wins.n; i++)
        pick_forget(app.wins.p[i]);
    for (size_t i = 0; i < t->pages->n; i++)
        map_set(&l.urls, str_c(t->pages->p[i]->url), &l);
    size_t n = archive_forget_time(t->from, t->to, &out);
    for (size_t i = 0; i < out.n; i++)
        keep_entry(&out.p[i]);
    archive_drop_list(&out);
    archive_forget(strip_entry, &l, &out);
    archive_drop_list(&out);
    if (l.changed)
        archive_changed();
    n += l.gone;
    *copies = 0;
    backup_flush();
    backup_times(&all);
    for (size_t i = 0; i < all.n; i++)
        *copies += strip_copy(&l, all.p[i]);
    if (all.n)
        app.shelf.copied = 0;
    vec_free(&all);
    map_free(&l.urls);
    return n;
}

/**
 * Bring back what the last removals took out of the archive and the backups.
 * @return (void)
 */
void traces_restore(void) {
    OldCopies* v = &app.shelf.copies;
    archive_unforget(&app.shelf.cleared);
    for (size_t i = 0; i < v->n; i++)
        backup_put(v->p[i].when, buf_str(&v->p[i].text));
    traces_drop();
}

/**
 * Forget what Undo would bring back.
 * @return (void)
 */
void traces_drop(void) {
    archive_drop_list(&app.shelf.cleared);
    for (size_t i = 0; i < app.shelf.copies.n; i++)
        buf_free(&app.shelf.copies.p[i].text);
    vec_free(&app.shelf.copies);
}
