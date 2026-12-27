#include "pick.h"
#include "same.h"
#include "shelf.h"
#include "live.h"
#include "spaces.h"
#include "window_priv.h"
#include "os.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>

#define FILE_NAME "archive"
#define LAST CLOSED_MAX
#define ARCHIVE_MAX 20000
#define TITLE_KEEP 500
#define LAST_TIME 253402214400000.0
#define LONG_AGO 1.7e12

/**
 * Tell whether closed tabs are written to the disk.
 * @return (bool)
 */
static bool on_disk(void) {
    return app.prof.dir && !app.prof.incognito && app.prof.set.archive != ARCHIVE_NEVER &&
           !app.shelf.sealed;
}

/**
 * Free what is kept of a closed tab or folder.
 * @param c (ClosedTab*)
 * @return (void)
 */
static void closed_free(ClosedTab* c) {
    free(c->url);
    free(c->title);
    free(c->name);
    free(c->path);
    free(c->past.home);
    free(c->past.home_title);
    folder_forget(c->folder);
    sleep_trail_free(&c->past);
}

/**
 * Free a list of closed tabs.
 * @param l (ClosedList*)
 * @return (void)
 */
void archive_drop_list(ClosedList* l) {
    for (size_t i = 0; i < l->n; i++)
        closed_free(&l->p[i]);
    vec_free(l);
}

/**
 * Tell whether a space has a lock, open or not.
 * @param i (int)
 * @return (bool)
 */
static bool has_lock(int i) {
    const Settings* s = &app.prof.set;
    return i >= 0 && (size_t)i < s->spaces.n && s->spaces.p[i].lock;
}

/**
 * Append the lines of an entry but the last.
 * @param c (const ClosedTab*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_plain(const ClosedTab* c, Buf* b) {
    char when[32], n[3][16];
    snprintf(when, sizeof when, "%.0f", c->when);
    snprintf(n[0], sizeof n[0], "%d", c->space);
    snprintf(n[1], sizeof n[1], "%d", c->at);
    snprintf(n[2], sizeof n[2], "%zu", c->folder ? c->folder->row : 0);
    put_rec(b, 6,
            (Str[]){S("a"), str_c(when), str_c(n[0]), str_c(n[1]), str_c(n[2]),
                    str_c(c->path ? c->path : "")});
    if (c->folder)
        session_put(NULL, b, &c->folder->s);
    else {
        SessTab x = c->past;
        SessWin w = {.space = c->space};
        Session s = {0};
        x.url     = c->url;
        x.title   = c->title;
        x.name    = c->name;
        x.space   = c->space;
        x.folder  = 0;
        x.mate    = -1;
        x.jar     = c->jar_own ? c->jar + 1 : 0;
        vec_push(&w.tabs, x);
        vec_push(&s, w);
        session_put(NULL, b, &s);
        vec_free(&w.tabs);
        vec_free(&s);
    }
}

/**
 * Append an entry as it is in the file. What is of a space with a lock is sealed like its open
 * tabs are in the session file.
 * @param c (const ClosedTab*)
 * @param b (Buf*)
 * @return (bool) false when it cannot be sealed: nothing was appended
 */
static bool put_entry(const ClosedTab* c, Buf* b) {
    if (!has_lock(c->space))
        put_plain(c, b);
    else {
        Buf lines = {0}, box = {0};
        put_plain(c, &lines);
        bool ok = session_seal(app.prof.dir, buf_str(&lines), &box);
        if (ok)
            put_rec(b, 3, (Str[]){S("a"), S("sealed"), buf_str(&box)});
        buf_free(&lines);
        buf_free(&box);
        if (!ok)
            return false;
    }
    buf_puts(b, S("z\n"));
    return true;
}

/**
 * Read an entry that is not sealed.
 * @param text (Buf) from its first line to the one before "z"; changed
 * @param c (ClosedTab*)
 * @return (bool) false when it is damaged
 */
static bool get_lines(Buf text, ClosedTab* c) {
    Str f[6];
    size_t pos = 0;
    Session s  = {0};
    if (next_rec(&text, &pos, f, 6) != 6)
        return false;
    *c      = (ClosedTab){.when  = strtod(f[1].p, NULL),
                          .space = CLAMP(atoi(f[2].p), 0, SPACE_MAX - 1),
                          .at    = atoi(f[3].p),
                          .path  = f[5].n ? str_dupz(f[5]) : NULL};
    int row = atoi(f[4].p);
    text.p += pos;
    text.n -= MIN(pos, text.n);
    session_parse(&app.prof, &text, &s);
    SessWin* w = s.n == 1 ? &s.p[0] : NULL;
    if (!w || !(c->when > 0 && c->when < LAST_TIME) || (!w->folders.n && w->tabs.n != 1)) {
        session_free(&s);
        free(c->path);
        return false;
    }
    if (w->folders.n) {
        c->folder  = xcalloc(1, sizeof *c->folder);
        *c->folder = (ClosedFolder){.s = s, .row = (size_t)MAX(row, 0)};
        c->title   = str_dupz(str_c(w->folders.p[0].name));
        c->url     = str_dupz(S(""));
        return true;
    }
    c->past     = w->tabs.p[0];
    c->url      = c->past.url;
    c->title    = c->past.title;
    c->name     = c->past.name;
    c->jar_own  = c->past.jar > 0;
    c->jar      = c->jar_own ? c->past.jar - 1 : 0;
    c->past.url = c->past.title = c->past.name = NULL;
    w->tabs.n                                  = 0;
    session_free(&s);
    return true;
}

/**
 * Read an entry.
 * @param text (Buf) from its first line to the one before "z"; changed
 * @param c (ClosedTab*)
 * @return (bool) false when it is damaged
 */
static bool get_entry(Buf text, ClosedTab* c) {
    if (!str_starts(buf_str(&text), S("a\tsealed\t")))
        return get_lines(text, c);
    Buf open = {0};
    Str box  = str_trim(str_sub(buf_str(&text), 9, text.n));
    bool ok  = session_unseal(app.prof.dir, box, &open);
    ok       = ok && get_lines((Buf){.p = open.p, .n = open.n}, c);
    buf_free(&open);
    return ok;
}

/**
 * Copy an entry.
 * @param c (const ClosedTab*)
 * @param out (ClosedTab*)
 * @return (void)
 */
void archive_copy(const ClosedTab* c, ClosedTab* out) {
    Buf b = {0};
    put_plain(c, &b);
    if (!get_lines(b, out))
        *out = (ClosedTab){.url = str_dupz(str_c(c->url)), .title = str_dupz(str_c(c->title))};
    out->id   = c->id;
    out->when = c->when;
    out->off  = c->off;
    out->view = c->view;
    out->pane = c->pane;
    out->plan = c->plan;
    buf_free(&b);
}

/**
 * Tell whether an entry belongs on the disk: pages of our own are only there to be reopened.
 * @param c (const ClosedTab*)
 * @return (bool)
 */
static bool is_kept(const ClosedTab* c) {
    return c->folder || !str_starts(str_c(c->url), S("about:"));
}

/**
 * Write the whole archive; entries before the last ones are kept without their history. When that
 * fails the old file stays, and it is tried again later.
 * @return (void)
 */
static void save_all(void) {
    Buf b         = {0};
    ClosedList* l = &app.closed;
    if (!app.shelf.loaded || !app.prof.dir || app.prof.incognito || app.shelf.sealed)
        return;
    VEC(size_t) at = {0};
    for (size_t i = 0; i < l->n; i++) {
        size_t off = b.n;
        bool in    = on_disk() && is_kept(&l->p[i]) && put_entry(&l->p[i], &b);
        vec_push(&at, in ? off : OFF_DISK);
    }
    app.shelf.unsaved = !profile_write(&app.prof, FILE_NAME, buf_str(&b));
    for (size_t i = 0; i < l->n && !app.shelf.unsaved; i++)
        l->p[i].off = at.p[i];
    vec_free(&at);
    buf_free(&b);
}

/**
 * Add the last entry to the file: all of it, or nothing.
 * @return (void)
 */
static void append_last(void) {
    ClosedTab* c = &vec_last(&app.closed);
    if (app.shelf.unsaved) {
        save_all();
        return;
    }
    Buf b = {0};
    if (!put_entry(c, &b))
        return;
    char* path = profile_path(&app.prof, FILE_NAME);
    int fd     = os_open(path, OS_WRITE | OS_CREATE | OS_APPEND | OS_NOFOLLOW);
    OsStat st;
    bool there = fd >= 0 && os_stat_fd(fd, &st), ok = there && os_write(fd, b.p, b.n);
    if (ok)
        c->off = (size_t)st.size;
    else {
        LOGW("shell", "could not add to the archive: %s", strerror(errno));
        app.shelf.unsaved = true;
        if (there && !os_cut(fd, st.size))
            LOGW("shell", "archive: %s", strerror(errno));
    }
    if (fd >= 0)
        os_close(fd);
    free(path);
    buf_free(&b);
}

/**
 * Take an entry that has just left the list out of the file too: the end of the file is cut off,
 * anything else means writing it anew.
 * @param off (size_t) where it is
 * @return (void)
 */
static void erase_entry(size_t off) {
    if (off == OFF_DISK && !app.shelf.unsaved)
        return;
    size_t i = app.closed.n;
    while (i && app.closed.p[i - 1].off == OFF_DISK)
        i--;
    bool last = !app.shelf.unsaved && (!i || app.closed.p[i - 1].off < off);
    if (last) {
        char* path   = profile_path(&app.prof, FILE_NAME);
        const int fd = os_open(path, OS_WRITE | OS_NOFOLLOW);
        last         = fd >= 0 && os_cut(fd, off);
        if (fd >= 0)
            os_close(fd);
        free(path);
    }
    if (!last)
        save_all();
}

/**
 * Read all entries of the file; half a one, as a crash leaves it, is left out.
 * @param b (Buf*) changed
 * @param out (ClosedList*)
 * @return (bool) false when something was left out
 */
static bool parse_file(Buf* b, ClosedList* out) {
    size_t start = OFF_DISK, whole = 0;
    bool good = true;
    for (size_t at = 0; at < b->n;) {
        const char *p = b->p + at, *e = memchr(p, '\n', b->n - at);
        size_t n = e ? (size_t)(e - p) : b->n - at;
        if (n > 2 && p[0] == 'a' && p[1] == '\t') {
            good &= start == OFF_DISK;
            start = at;
        } else if (n == 1 && *p == 'z' && e && start != OFF_DISK) {
            ClosedTab c;
            if (get_entry((Buf){.p = b->p + start, .n = at - start}, &c)) {
                c.off = start;
                c.id  = ++app.shelf.ids;
                vec_push(out, c);
            } else
                good = false;
            start = OFF_DISK;
            whole = at + 2;
        }
        at += n + 1;
    }
    return good && whole == b->n;
}

/**
 * Drop the history of the entry that has just fallen behind the last ones.
 * @param l (ClosedList*)
 * @param i (size_t)
 * @return (void)
 */
static void drop_trail(ClosedList* l, size_t i) {
    ClosedTab* c = &l->p[i];
    sleep_trail_free(&c->past);
    c->past.at = -1;
    for (size_t k = 0; c->folder && k < c->folder->s.p[0].tabs.n; k++) {
        sleep_trail_free(&c->folder->s.p[0].tabs.p[k]);
        c->folder->s.p[0].tabs.p[k].at = -1;
    }
}

/**
 * Return what was closed, the last one last, and read it first if that was not done yet.
 * @return (const ClosedList*)
 */
const ClosedList* archive_all(void) {
    Shelf* s = &app.shelf;
    Buf b    = {0};
    if (s->loaded || app.prof.incognito || !app.prof.dir || app.prof.set.archive == ARCHIVE_NEVER)
        s->loaded = true;
    if (s->loaded)
        return &app.closed;
    s->loaded  = true;
    char* path = profile_path(&app.prof, FILE_NAME);
    if (!profile_read(&app.prof, FILE_NAME, &b))
        s->sealed = os_exists(path);
    free(path);
    bool good = parse_file(&b, &app.closed);
    buf_free(&b);
    for (size_t i = 0; i + LAST < app.closed.n; i++)
        drop_trail(&app.closed, i);
    if (!good)
        save_all();
    return &app.closed;
}

/**
 * Tell whether an entry can be listed now.
 * @param c (const ClosedTab*)
 * @return (bool)
 */
bool archive_shows(const ClosedTab* c) { return is_kept(c) && !space_shut(c->space); }

/**
 * Note that the pages about the archive are not up to date.
 * @return (void)
 */
void archive_touch(void) {
    app.shelf.gen++;
    pages_touch(LIB_ARCHIVE);
}

/**
 * Take the messages away that offer to bring closed tabs back: the list of these changes, and the
 * button would bring back others.
 * @return (void)
 */
static void undo_expire(void) {
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        if (w->toast.undo <= 0)
            continue;
        w->toast.undo  = 0;
        w->toast.until = now_ms();
        win_dirty(w, DIRTY_UI);
    }
}

/**
 * Take the oldest entries out when there are too many.
 * @return (void)
 */
static void keep_few(void) {
    ClosedList* l = &app.closed;
    size_t most = on_disk() ? ARCHIVE_MAX : LAST, drop = l->n > most ? l->n - most : 0;
    if (!drop)
        return;
    if (on_disk())
        drop += ARCHIVE_MAX / 20;
    for (size_t i = 0; i < drop; i++)
        closed_free(&l->p[i]);
    memmove(l->p, l->p + drop, (l->n - drop) * sizeof *l->p);
    l->n -= drop;
    if (on_disk())
        save_all();
}

/**
 * Put what was closed into the archive, but nothing of private windows.
 * @param c (ClosedTab) all it has is taken over
 * @return (void)
 */
void closed_push(ClosedTab c) {
    if (app.prof.incognito) {
        closed_free(&c);
        return;
    }
    archive_all();
    undo_expire();
    f64 now = wall_ms();
    c.when  = now < LONG_AGO && app.closed.n ? MAX(now, vec_last(&app.closed).when) : now;
    c.id    = ++app.shelf.ids;
    c.off   = OFF_DISK;
    vec_push(&app.closed, c);
    if (app.closed.n > LAST)
        drop_trail(&app.closed, app.closed.n - 1 - LAST);
    if (on_disk() && is_kept(&c))
        append_last();
    keep_few();
    archive_touch();
}

/**
 * Put a tab into the archive that is on record only, unless it is empty.
 * @param x (SessTab*) taken over
 * @return (void)
 */
void remember_record(SessTab* x) {
    ClosedTab c = {.url     = x->url,
                   .title   = x->title,
                   .name    = x->name,
                   .space   = x->space,
                   .at      = -1,
                   .jar     = MAX(0, x->jar - 1),
                   .jar_own = x->jar > 0,
                   .past    = *x};
    c.past.url = c.past.title = c.past.name = NULL;
    if (!*c.url || x->fav || pages_is_new_tab(str_c(c.url)))
        closed_free(&c);
    else
        closed_push(c);
}

/**
 * Remember a tab that is being closed, unless it is empty, private or a favorite, which stays.
 * @param t (const Tab*)
 * @return (void)
 */
void remember_closed(const Tab* t) {
    remember_closed_at(t, t->win && !t->win->quick ? tabs_find(t->win, t) : -1);
}

/**
 * Put a tab that is being closed into the archive, unless it is empty or private.
 * @param t (const Tab*)
 * @param at (int) where it stood in its window, or -1
 * @return (void)
 */
void remember_closed_at(const Tab* t, int at) {
    if (t->fav || !tab_may_return(t))
        return;
    ClosedTab c = {.tab   = t->id,
                   .url   = str_dupz(str_c(t->url)),
                   .title = str_dupz(str_sub(tab_called(t), 0, TITLE_KEEP)),
                   .space = t->space,
                   .at    = at,
                   .jar   = t->jar,
                   .path  = folder_lines(split_head(t)->folder),
                   .view  = t->view,
                   .pane  = split_pane(t),
                   .past  = {.pinned = t->pinned,
                             .home   = t->pinned && t->home ? str_dupz(str_c(t->home)) : NULL,
                             .till   = t->till,
                             .seen   = t->seen,
                             .mate   = -1,
                             .at     = -1},
                   .name  = t->name ? str_dupz(str_c(t->name)) : NULL};
    c.jar_own   = t->jar_own;
    if (t->split)
        c.plan = t->split->plan;
    if (t->pinned && t->home_title)
        c.past.home_title = str_dupz(str_c(t->home_title));
    sleep_trail(same_home((Tab*)t), &c.past);
    live_note(t, &c.past);
    closed_push(c);
}

/**
 * Return what an entry is called.
 * @param c (const ClosedTab*)
 * @return (Str) empty when it has no title
 */
Str closed_title(const ClosedTab* c) { return str_trim(str_c(c->name ? c->name : c->title)); }

/**
 * Return how many tabs an entry brings back.
 * @param c (const ClosedTab*)
 * @return (size_t)
 */
size_t closed_tabs(const ClosedTab* c) { return c->folder ? c->folder->s.p[0].tabs.n : 1; }

/**
 * Rate an entry for what is searched: a folder by its name and by the best tab in it.
 * @param c (ClosedTab*)
 * @param w (Words*)
 * @return (f32) 0 when it does not match
 */
f32 closed_score(ClosedTab* c, Words* w) {
    if (!c->folder && !words_may(w, &c->pairs, c->name ? c->name : c->title, c->url))
        return 0;
    f32 best = words_score(w, closed_title(c), str_c(c->url));
    for (size_t i = 0; c->folder && i < closed_tabs(c); i++) {
        const SessTab* x = &c->folder->s.p[0].tabs.p[i];
        best = MAX(best, words_score(w, str_c(x->name ? x->name : x->title), str_c(x->url)));
    }
    return best;
}

/**
 * Return the place of an entry in the list.
 * @param id (int)
 * @return (int) -1 when it is gone
 */
int archive_index(int id) {
    const ClosedList* l = archive_all();
    for (size_t i = l->n; i-- > 0;)
        if (l->p[i].id == id)
            return (int)i;
    return -1;
}

/**
 * Add the sites of all entries, whose icons are still needed.
 * @param sites (Map*)
 * @return (void)
 */
void archive_sites(Map* sites) {
    const ClosedList* l = archive_all();
    for (size_t i = 0; i < l->n; i++) {
        map_set(sites, url_site_of(str_c(l->p[i].url)), NULL);
        for (size_t k = 0; l->p[i].folder && k < closed_tabs(&l->p[i]); k++)
            map_set(sites, url_site_of(str_c(l->p[i].folder->s.p[0].tabs.p[k].url)), NULL);
    }
}

/**
 * Delete the icon files that only these entries needed.
 * @param l (const ClosedList*)
 * @param from (size_t) the first of them
 * @return (void)
 */
static void forget_icons(const ClosedList* l, size_t from) {
    HistList gone      = {0};
    VEC(HistEnt) sites = {0};
    for (size_t i = from; i < l->n; i++) {
        vec_push(&sites, (HistEnt){.url = l->p[i].url});
        for (size_t k = 0; l->p[i].folder && k < closed_tabs(&l->p[i]); k++)
            vec_push(&sites, (HistEnt){.url = l->p[i].folder->s.p[0].tabs.p[k].url});
    }
    for (size_t i = 0; i < sites.n; i++)
        vec_push(&gone, &sites.p[i]);
    profile_forget_icons(&app.prof, &gone);
    vec_free(&gone);
    vec_free(&sites);
}

/**
 * Take the entries that pick chooses out of the archive, on disk too.
 * @param pick (ArchivePick*)
 * @param ud (void*)
 * @param out (ClosedList*) gets them, for archive_unforget or archive_drop_list
 * @return (size_t) how many
 */
size_t archive_forget(ArchivePick* pick, void* ud, ClosedList* out) {
    archive_all();
    ClosedList* l = &app.closed;
    size_t kept = 0, before = out->n;
    for (size_t i = 0; i < l->n; i++)
        if (pick(&l->p[i], ud))
            vec_push(out, l->p[i]);
        else
            l->p[kept++] = l->p[i];
    l->n = kept;
    if (out->n == before)
        return 0;
    save_all();
    forget_icons(out, before);
    archive_touch();
    return out->n - before;
}

/**
 * Tell whether an entry is from a certain time (ArchivePick).
 * @param c (ClosedTab*)
 * @param ud (void*) f64[2]
 * @return (bool)
 */
static bool from_time(ClosedTab* c, void* ud) {
    const f64* t = ud;
    return c->when >= t[0] && c->when < t[1];
}

/**
 * Take what was closed in a time out of the archive, as archive_forget does.
 * @param from (f64) wall_ms
 * @param to (f64)
 * @param out (ClosedList*)
 * @return (size_t)
 */
size_t archive_forget_time(f64 from, f64 to, ClosedList* out) {
    return archive_forget(from_time, (f64[]){from, to}, out);
}

/**
 * Save entries that were changed in place.
 * @return (void)
 */
void archive_changed(void) {
    save_all();
    archive_touch();
}

/**
 * Write the files anew when a space has got a lock, or lost it.
 * @return (void)
 */
void archive_lock_changed(void) {
    archive_all();
    archive_changed();
    backup_seal();
}

/**
 * Order entries for qsort by the time they were closed.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_time(const void* a, const void* b) {
    const ClosedTab *x = a, *y = b;
    return x->when != y->when ? (x->when > y->when ? 1 : -1) : (x->id > y->id) - (x->id < y->id);
}

/**
 * Put entries back that were taken out, or changed.
 * @param l (ClosedList*) empty afterwards
 * @return (void)
 */
void archive_unforget(ClosedList* l) {
    if (!l->n)
        return;
    archive_all();
    for (size_t i = 0; i < l->n; i++) {
        int k = archive_index(l->p[i].id);
        if (k >= 0) {
            closed_free(&app.closed.p[k]);
            app.closed.p[k] = l->p[i];
        } else
            vec_push(&app.closed, l->p[i]);
    }
    vec_free(l);
    qsort(app.closed.p, app.closed.n, sizeof *app.closed.p, by_time);
    save_all();
    archive_touch();
}

/**
 * Erase the archive with what could still be undone.
 * @return (void)
 */
void archive_clear(void) {
    archive_all();
    archive_drop_list(&app.closed);
    archive_drop_list(&app.shelf.gone);
    for (size_t i = 0; i < app.wins.n; i++)
        pick_forget(app.wins.p[i]);
    traces_drop();
    for (int i = 0; app.prof.dir && i < 100; i++) {
        char name[40];
        snprintf(name, sizeof name, i ? FILE_NAME ".unreadable-%d" : FILE_NAME, i);
        char* path = profile_path(&app.prof, name);
        os_remove(path);
        free(path);
    }
    app.shelf.sealed = false;
    save_all();
    archive_touch();
}

/**
 * Follow the setting for how long closed tabs are kept: the file goes or comes with it. What is
 * too old goes with the next look, so that a slip can be taken back.
 * @return (void)
 */
void archive_kept_changed(void) {
    archive_all();
    keep_few();
    save_all();
    archive_touch();
    shelf_look();
}

/**
 * Tell whether an entry was kept for long enough (ArchivePick).
 * @param c (ClosedTab*)
 * @param ud (void*) f64: how long
 * @return (bool)
 */
static bool is_over(ClosedTab* c, void* ud) { return wall_ms() - c->when > *(f64*)ud; }

/**
 * Take out what was kept for as long as the user wants, and write what could not be written before.
 * @return (void)
 */
void archive_expire(void) {
    static const f64 days[] = {[ARCHIVE_30] = 30, [ARCHIVE_90] = 90, [ARCHIVE_YEAR] = 365};
    ClosedList old          = {0};
    archive_all();
    if (app.prof.set.archive > ARCHIVE_NEVER && app.prof.set.archive < ARCHIVE_ALWAYS) {
        f64 ms = days[app.prof.set.archive] * DAY_MS;
        archive_forget(is_over, &ms, &old);
        archive_drop_list(&old);
    }
    if (app.shelf.unsaved)
        save_all();
}

/**
 * Follow the removal of a space, whose tabs belong to another one now, also those that only Undo
 * would bring back.
 * @param i (int)
 * @param to (int)
 * @return (void)
 */
void archive_space_gone(int i, int to) {
    archive_all();
    ClosedList* in[] = {&app.closed, &app.shelf.gone, &app.shelf.cleared};
    for (size_t l = 0; l < ARRAY_LEN(in); l++)
        for (size_t k = 0; k < in[l]->n; k++) {
            ClosedTab* c = &in[l]->p[k];
            c->space     = c->space == i ? to : c->space > i ? c->space - 1 : c->space;
        }
    save_all();
    archive_touch();
}

/**
 * Return the names of a folder and of those around it for ClosedTab.path, the outermost first.
 * @param f (const Folder*) or NULL
 * @return (char*) NULL when there is none
 */
char* folder_lines(const Folder* f) {
    const Folder* up[FOLDER_DEPTH + 1];
    int n = 0;
    Buf b = {0};
    for (; f && n <= FOLDER_DEPTH; f = f->up)
        up[n++] = f;
    if (!n)
        return NULL;
    while (n--) {
        buf_puts(&b, str_c(up[n]->name));
        if (n)
            buf_putc(&b, '\n');
    }
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Find a folder by the names of folder_lines.
 * @param w (const Win*)
 * @param space (int)
 * @param path (const char*) or NULL
 * @return (Folder*) the deepest of them that is there, or NULL
 */
Folder* folder_at(const Win* w, int space, const char* path) {
    Folder* in = NULL;
    for (Str rest = str_c(path ? path : ""); rest.n;) {
        ptrdiff_t end = str_find_ch(rest, '\n');
        Str name      = end < 0 ? rest : str_sub(rest, 0, (size_t)end);
        Folder* next  = NULL;
        rest          = end < 0 ? S("") : str_sub(rest, (size_t)end + 1, rest.n);
        for (size_t i = 0; i < w->folders.list.n && !next; i++) {
            Folder* f = w->folders.list.p[i];
            if (f->up == in && f->space == space && str_eq(str_c(f->name), name))
                next = f;
        }
        if (!next)
            break;
        in = next;
    }
    return in;
}

/**
 * Pin a tab that came back where it was pinned, in its folder if that is still there. One that was
 * kept until a time that is over gets one more day.
 * @param t (Tab*)
 * @param c (const ClosedTab*)
 * @return (void)
 */
static void pin_back(Tab* t, const ClosedTab* c) {
    Win* w   = t->win;
    int rank = 0;
    for (int i = 0; i < (int)w->tabs.n; i++)
        rank += w->tabs.p[i] != t && is_pin(w->tabs.p[i], t->space) && i < c->at;
    tabs_place(w, t, true, c->at < 0 ? INT_MAX : rank);
    if (c->past.home)
        set_z(&t->home, str_c(c->past.home));
    if (c->past.home_title)
        set_z(&t->home_title, str_c(c->past.home_title));
    t->till    = c->past.till > 0 ? MAX(c->past.till, day_end(wall_ms(), 1)) : 0;
    Folder* in = folder_at(w, t->space, c->path);
    if (in && t->folder != in)
        folder_put(w, in, t);
    else if (!in && t->folder)
        folder_take_out(w, t);
}

/**
 * Make a tab that came back without going there; it gets its page when it is looked at.
 * @param w (Win*)
 * @param from (const Tab*) whose space and sign-ins it gets
 * @param c (const ClosedTab*)
 * @param at (int)
 * @return (Tab*)
 */
static Tab* tab_quietly(Win* w, const Tab* from, const ClosedTab* c, int at) {
    SessTab x = c->past;
    x.url     = c->url;
    x.title   = c->title;
    x.space   = c->space;
    x.pinned  = false;
    x.home    = NULL;
    Tab* t    = tab_from(w, &x);
    tab_follow(t, from);
    t->seen = wall_ms();
    tab_insert(w, t, at);
    session_touch();
    win_dirty(w, DIRTY_UI);
    return t;
}

/**
 * Open what was closed where it was.
 * @param w (Win*)
 * @param c (ClosedTab*) out of the list; freed
 * @param show (bool) go there
 * @param asleep (bool) else it gets its page when it is looked at
 * @return (Tab*) NULL for a folder or an entry of a feed, or when the tab closed itself
 */
Tab* closed_back(Win* w, ClosedTab* c, bool show, bool asleep) {
    Tab* t = NULL;
    if (c->space >= space_count())
        c->space = w->space;
    const Tab from = {.space = c->space,
                      .jar   = c->jar_own && jar_used(c->jar) ? c->jar : space_jar(c->space)};
    if (show)
        space_select(w, c->space);
    if (c->folder && (!w->tabs.n || !win_tab(w)->page))
        win_open(w, S(""), true, -1);
    if (c->folder)
        folder_back(w, c, show);
    else if (!live_back(w, c, show)) {
        int at = c->at <= (int)w->tabs.n ? c->at : -1;
        t      = show || !asleep || w->quick || !w->tabs.n
                     ? tab_open_at(w, &from, str_c(c->url), &c->past, show, at)
                     : tab_quietly(w, &from, c, at);
        if (t && c->name)
            tab_name_set(t, str_c(c->name));
        if (t && c->past.pinned && !t->win->quick)
            pin_back(t, c);
        t = t && t->win ? t : NULL;
        if (t && c->view)
            split_rejoin(t->win, t, c);
    }
    closed_free(c);
    return t;
}

/**
 * Return ClosedTab.path for a tab in a folder in the archive.
 * @param c (const ClosedTab*) the folder
 * @param in (int) number of the folder in it that the tab is in, or 0
 * @return (char*) the caller frees it
 */
static char* path_in(const ClosedTab* c, int in) {
    const SessWin* w = &c->folder->s.p[0];
    int up[FOLDER_DEPTH + 1], n = 0;
    Buf b = {0};
    in    = in > 0 && (size_t)in <= w->folders.n ? in : 1;
    for (; in && n <= FOLDER_DEPTH; in = w->folders.p[in - 1].up)
        up[n++] = in;
    buf_puts(&b, str_c(c->path ? c->path : ""));
    while (n--) {
        if (b.n)
            buf_putc(&b, '\n');
        buf_puts(&b, str_c(w->folders.p[up[n] - 1].name));
    }
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Take one tab out of a folder in the archive; the folder goes with its last one.
 * @param c (ClosedTab*) the folder
 * @param part (int)
 * @param out (ClosedTab*)
 * @return (bool) false when it has no such tab
 */
static bool take_part(ClosedTab* c, int part, ClosedTab* out) {
    SessWin* w = &c->folder->s.p[0];
    if (part < 0 || (size_t)part >= w->tabs.n)
        return false;
    SessTab x   = w->tabs.p[part];
    VEC(int) to = {0};
    for (int i = 0; i < (int)w->tabs.n; i++)
        vec_push(&to, i == part ? -1 : i - (i > part));
    vec_remove(&w->tabs, (size_t)part);
    split_renumber(w, to.p, to.n);
    vec_free(&to);
    *out          = (ClosedTab){.url   = x.url,
                                .title = x.title,
                                .name  = x.name,
                                .space = c->space,
                                .at    = -1,
                                .jar   = MAX(0, x.jar - 1),
                                .path  = path_in(c, x.folder),
                                .past  = x};
    out->past.url = out->past.title = out->past.name = NULL;
    out->past.mate                                   = -1;
    out->jar_own                                     = x.jar > 0;
    return true;
}

/**
 * Make a tab of a folder in the archive an entry of its own, closed at the same time.
 * @param id (int) of the folder
 * @param part (int)
 * @return (int) its id; 0 when there is no such tab
 */
int archive_split(int id, int part) {
    int i = archive_index(id);
    ClosedTab c;
    if (i < 0 || !app.closed.p[i].folder || !take_part(&app.closed.p[i], part, &c))
        return 0;
    c.id   = ++app.shelf.ids;
    c.when = app.closed.p[i].when;
    c.off  = OFF_DISK;
    if (closed_tabs(&app.closed.p[i]))
        vec_insert(&app.closed, (size_t)i + 1, c);
    else {
        closed_free(&app.closed.p[i]);
        app.closed.p[i] = c;
    }
    save_all();
    archive_touch();
    return c.id;
}

/**
 * Bring an entry of the archive back, which leaves it then.
 * @param w (Win*)
 * @param id (int)
 * @param part (int) only this tab of a folder; or -1
 * @param show (bool)
 * @param asleep (bool) as in closed_back
 * @return (bool) false when it was not there any more
 */
bool archive_back(Win* w, int id, int part, bool show, bool asleep) {
    int i = archive_index(id);
    if (i < 0 || app.in_page || space_shut(app.closed.p[i].space))
        return false;
    undo_expire();
    ClosedTab c = app.closed.p[i];
    if (part >= 0) {
        if (!c.folder || !take_part(&app.closed.p[i], part, &c))
            return false;
        if (!closed_tabs(&app.closed.p[i])) {
            closed_free(&app.closed.p[i]);
            vec_remove(&app.closed, (size_t)i);
        }
        save_all();
    } else {
        vec_remove(&app.closed, (size_t)i);
        erase_entry(c.off);
    }
    archive_touch();
    pick_returned(c.tab);
    closed_back(w, &c, show, asleep);
    return true;
}

/**
 * Bring back the tab or folder that was closed last, if there is one, but nothing that a lock
 * hides.
 * @param w (Win*)
 * @param foreground (bool)
 * @param asleep (bool) a tab in the background gets its page when it is shown
 * @return (void)
 */
void reopen_tab(Win* w, bool foreground, bool asleep) {
    size_t i = archive_all()->n;
    while (i > 0 && space_shut(app.closed.p[i - 1].space))
        i--;
    if (i)
        archive_back(w, app.closed.p[i - 1].id, -1, foreground, asleep);
}

/**
 * Free all that archive, backups and tasks hold; the files stay.
 * @return (void)
 */
void shelf_free(void) {
    backup_flush();
    archive_drop_list(&app.closed);
    archive_drop_list(&app.shelf.gone);
    traces_drop();
    vec_free(&app.shelf.tasks);
    app.shelf = (Shelf){0};
}
