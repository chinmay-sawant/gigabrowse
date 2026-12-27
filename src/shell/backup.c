#include "shelf.h"
#include "foldtree.h"
#include "spaces.h"
#include "window_priv.h"
#include "os.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>

#define FOLDER "backups"
#define NEWEST 3

/**
 * Return the name of a backup in the profile.
 * @param when (f64) wall_ms, whole seconds
 * @param out (char[48])
 * @return (const char*) out
 */
static const char* name_of(f64 when, char out[48]) {
    snprintf(out, 48, FOLDER "/session-%.0f", when / 1000);
    return out;
}

/**
 * Order times for qsort, the latest first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_age(const void* a, const void* b) {
    f64 x = *(const f64*)a, y = *(const f64*)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

/**
 * List the backups there are.
 * @param out (BackupTimes*) the latest first
 * @return (void)
 */
void backup_times(BackupTimes* out) {
    if (!app.prof.dir || app.prof.incognito)
        return;
    char* path = profile_path(&app.prof, FOLDER);
    OsDir* dir = os_dir_open(path);
    free(path);
    for (const char* name; (name = os_dir_next(dir));) {
        char* end;
        if (!str_starts(str_c(name), S("session-")) || !ch_digit(name[8]))
            continue;
        f64 s = (f64)strtoull(name + 8, &end, 10);
        if (!*end && s > 0 && s < 253402214400.0)
            vec_push(out, s * 1000);
    }
    os_dir_close(dir);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_age);
}

/**
 * Tell whether a session has anything worth a copy.
 * @param text (Str) of its file
 * @return (bool)
 */
static bool has_tabs(Str text) {
    return str_find(text, S("\nt\thttp")) >= 0 || str_find(text, S("\nt\tfile:")) >= 0 ||
           str_find(text, S("\nfolder\t")) >= 0;
}

/**
 * Tell whether a backup has the same session as another one.
 * @param when (f64) of a backup
 * @param text (Str) of the other
 * @return (bool)
 */
static bool same_as(f64 when, Str text) {
    Buf b     = {0};
    bool same = backup_text(when, &b) && str_eq(buf_str(&b), text);
    buf_free(&b);
    return same;
}

/**
 * Delete a backup.
 * @param when (f64)
 * @return (void)
 */
void backup_delete(f64 when) {
    char name[48];
    char* path = profile_path(&app.prof, name_of(when, name));
    os_remove(path);
    free(path);
}

/**
 * Write a backup.
 * @param when (f64)
 * @param text (Str)
 * @return (void)
 */
void backup_put(f64 when, Str text) {
    char name[48];
    bool lock = false;
    Buf box = {0}, line = {0};
    for (size_t i = 0; i < app.prof.set.spaces.n; i++)
        lock |= app.prof.set.spaces.p[i].lock > 0;
    if (lock) {
        if (!session_seal(app.prof.dir, text, &box)) {
            backup_delete(when);
            return;
        }
        put_rec(&line, 2, (Str[]){S("sealed"), buf_str(&box)});
        text = buf_str(&line);
        buf_free(&box);
    }
    char* path = profile_path(&app.prof, FOLDER);
    os_make_dir(path);
    free(path);
    profile_write(&app.prof, name_of(when, name), text);
    buf_free(&line);
}

/**
 * Read a backup as it was before it was sealed.
 * @param when (f64)
 * @param out (Buf*) empty
 * @return (bool) false when there is none, or it is not whole
 */
bool backup_text(f64 when, Buf* out) {
    char name[48];
    if (!profile_read(&app.prof, name_of(when, name), out))
        return false;
    if (str_starts(buf_str(out), S("sealed\t"))) {
        Buf open = {0};
        Str box  = str_trim(str_sub(buf_str(out), 7, out->n));
        if (!session_unseal(app.prof.dir, box, &open))
            open.n = 0;
        buf_free(out);
        *out = open;
    }
    return str_ends(buf_str(out), S("\nz\n"));
}

/**
 * Mark what a backup has of a space with a lock: a new name of that space must not reveal it.
 * @param b (Backup*)
 * @return (bool) something was not marked yet
 */
static bool mark_quiet(Backup* b) {
    bool hides[SPACE_MAX], news = false;
    for (int i = 0; i < SPACE_MAX; i++)
        hides[i] = backup_hides(b, i);
    for (size_t i = 0; i < b->s.n; i++) {
        SessWin* w = &b->s.p[i];
        for (size_t k = 0; k < w->tabs.n; k++) {
            SessTab* x = &w->tabs.p[k];
            bool on    = x->space >= 0 && x->space < SPACE_MAX && hides[x->space];
            news |= on && !x->quiet;
            x->quiet |= on;
        }
        for (size_t k = 0; k < w->folders.n; k++) {
            SessFolder* x = &w->folders.p[k];
            bool on       = x->space >= 0 && x->space < SPACE_MAX && hides[x->space];
            news |= on && !x->quiet;
            x->quiet |= on;
        }
    }
    return news;
}

/**
 * Seal the backups there are.
 * @return (void)
 */
void backup_seal(void) {
    BackupTimes all = {0};
    backup_flush();
    backup_times(&all);
    for (size_t i = 0; i < all.n; i++) {
        Buf b      = {0};
        Backup was = {0};
        if (backup_read(all.p[i], &was) && mark_quiet(&was))
            backup_write(&was);
        else if (backup_text(all.p[i], &b))
            backup_put(all.p[i], buf_str(&b));
        buf_free(&b);
        backup_free(&was);
    }
    vec_free(&all);
}

/**
 * Append the first lines of a backup, with the names of the spaces.
 * @param b (Buf*)
 * @param s (const Space*)
 * @param n (int)
 * @return (void)
 */
static void put_head(Buf* b, const Space* s, int n) {
    put_rec(b, 2, (Str[]){S("backup"), S("1")});
    for (int i = 0; i < n; i++) {
        char color[16];
        snprintf(color, sizeof color, "%d", s[i].color);
        put_rec(b, 4,
                (Str[]){S("place"), str_c(color), str_c(s[i].name), s[i].jar ? S("own") : S("")});
    }
}

/**
 * Write a backup that was changed.
 * @param b (const Backup*)
 * @return (void)
 */
void backup_write(const Backup* b) {
    Buf t = {0};
    put_head(&t, b->spaces.p, (int)b->spaces.n);
    session_put(&app.prof, &t, &b->s);
    buf_puts(&t, S("z\n"));
    backup_put(b->when, buf_str(&t));
    buf_free(&t);
}

/**
 * Write the copy that waits, unless the last one is the same.
 * @return (void)
 */
void backup_flush(void) {
    Shelf* s = &app.shelf;
    if (!s->copy.n)
        return;
    BackupTimes all = {0};
    backup_times(&all);
    if (!all.n || !same_as(all.p[0], buf_str(&s->copy)))
        backup_put(s->copied, buf_str(&s->copy));
    vec_free(&all);
    buf_free(&s->copy);
}

/**
 * Take a copy of the session, which waits for backup_flush, unless the last one is recent.
 * @param session (Str) as its file has it
 * @param every (f64) ms that have to be between two
 * @return (void)
 */
static void take(Str session, f64 every) {
    Shelf* s = &app.shelf;
    f64 now  = floor(wall_ms() / 1000) * 1000;
    if (!app.prof.dir || app.prof.incognito || fabs(now - s->copied) < every || !has_tabs(session))
        return;
    BackupTimes all = {0};
    backup_times(&all);
    s->copied = all.n ? all.p[0] : 0;
    vec_free(&all);
    if (fabs(now - s->copied) < every)
        return;
    s->copied  = now;
    s->copy.n  = 0;
    Space only = {.name = str_dupz(space_name(0)), .color = (u8)space_tint(0)};
    bool some  = app.prof.set.spaces.n > 0;
    put_head(&s->copy, some ? app.prof.set.spaces.p : &only, space_count());
    free(only.name);
    buf_puts(&s->copy, session);
    buf_puts(&s->copy, S("z\n"));
}

/**
 * Keep a copy of the session unless the last one is recent or the same.
 * @param session (Str) as its file has it
 * @param every (f64) ms that have to be between two
 * @return (void)
 */
void backup_offer(Str session, f64 every) {
    backup_flush();
    take(session, every);
    backup_flush();
}

/**
 * Take a copy of the session of the last run. Writing it can wait until the windows are there, but
 * not until the session is saved again.
 * @return (void)
 */
void backup_start(void) {
    Buf b = {0};
    if (app.prof.incognito || !profile_read(&app.prof, "session", &b))
        return;
    take(buf_str(&b), HOUR_MS);
    buf_free(&b);
}

/**
 * Read a backup.
 * @param when (f64)
 * @param out (Backup*) free it with backup_free
 * @return (bool) false when there is none, or it is not whole
 */
bool backup_read(f64 when, Backup* out) {
    Buf b      = {0};
    *out       = (Backup){.when = when};
    bool ok    = backup_text(when, &b);
    size_t pos = 0;
    Str f[4];
    while (ok && pos < b.n && (b.p[pos] == 'b' || b.p[pos] == 'p')) {
        int n = next_rec(&b, &pos, f, 4);
        if (n >= 3 && str_eq(f[0], S("place")) && out->spaces.n < SPACE_MAX)
            vec_push(&out->spaces, (Space){.name  = str_dupz(f[2]),
                                           .color = (u8)CLAMP(atoi(f[1].p), 0, SPACE_COLORS - 1),
                                           .jar   = n > 3 && f[3].n});
    }
    if (ok) {
        Buf rest = {.p = b.p + pos, .n = b.n - pos};
        session_parse(&app.prof, &rest, &out->s);
        size_t n = 0;
        for (size_t i = 0; i < out->s.n; i++)
            if (!out->s.p[i].same)
                out->s.p[n++] = out->s.p[i];
        out->s.n = n;
    }
    buf_free(&b);
    return ok && out->s.n;
}

/**
 * Free what backup_read has made.
 * @param b (Backup*)
 * @return (void)
 */
void backup_free(Backup* b) {
    for (size_t i = 0; i < b->spaces.n; i++)
        free(b->spaces.p[i].name);
    vec_free(&b->spaces);
    session_free(&b->s);
}

/**
 * Return the stretch of time of which one backup is kept: six hours on the first day, then a day,
 * then a week.
 * @param when (f64)
 * @param wall (f64) now
 * @return (f64) its number; 0: none is kept
 */
static f64 stretch(f64 when, f64 wall) {
    f64 age = wall - when;
    if (age > 35 * DAY_MS)
        return 0;
    f64 length = age < DAY_MS ? BACKUP_EVERY : age < 7 * DAY_MS ? DAY_MS : 7 * DAY_MS;
    return floor(when / length) + length;
}

/**
 * Delete the backups that are not needed any more.
 * @param wall (f64) wall_ms, which can be believed
 * @return (void)
 */
void backup_thin(f64 wall) {
    BackupTimes all = {0};
    size_t kept     = 0;
    backup_times(&all);
    for (size_t i = 0; i < all.n; i++) {
        f64 own = stretch(all.p[i], wall);
        if (i < NEWEST || (kept < BACKUP_MOST && own > 0 &&
                           (i + 1 == all.n || stretch(all.p[i + 1], wall) != own)))
            kept++;
        else
            backup_delete(all.p[i]);
    }
    vec_free(&all);
}

/**
 * Delete all backups, with any that could not be read or were not written to their end.
 * @return (void)
 */
void backup_erase(void) {
    buf_free(&app.shelf.copy);
    app.shelf.copied = 0;
    if (!app.prof.dir || app.prof.incognito)
        return;
    char* path = profile_path(&app.prof, FOLDER);
    Buf file   = {0};
    OsDir* dir = os_dir_open(path);
    for (const char* name; (name = os_dir_next(dir));)
        if (str_starts(str_c(name), S("session-"))) {
            file.n = 0;
            buf_printf(&file, "%s/%s", path, name);
            os_remove(file.p);
        }
    os_dir_close(dir);
    buf_free(&file);
    free(path);
}

/**
 * Tell whether a space of a backup has or had a lock, so that what is in it is not to be named.
 * @param b (const Backup*)
 * @param space (int)
 * @return (bool)
 */
bool backup_hides(const Backup* b, int space) {
    const Settings* now = &app.prof.set;
    for (size_t i = 0; space >= 0 && (size_t)space < b->spaces.n && i < now->spaces.n; i++)
        if (now->spaces.p[i].lock && !strcmp(now->spaces.p[i].name, b->spaces.p[space].name))
            return true;
    bool quiet = false;
    for (size_t i = 0; i < b->s.n; i++) {
        const SessWin* w = &b->s.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            quiet |= w->tabs.p[k].quiet && w->tabs.p[k].space == space;
        for (size_t k = 0; k < w->folders.n; k++)
            quiet |= w->folders.p[k].quiet && w->folders.p[k].space == space;
    }
    return quiet;
}

/**
 * Tell whether a backup has to stay as it is because a space is shut now: under another name what
 * is behind the lock would come to where all can see it.
 * @param b (const Backup*)
 * @return (bool)
 */
bool backup_locked(const Backup* b) {
    bool shut = false, hides = false;
    for (int i = 0; i < space_count(); i++)
        shut |= space_shut(i);
    for (int i = 0; i < SPACE_MAX; i++)
        hides |= backup_hides(b, i);
    return shut && hides;
}

/**
 * Return the space that stands for one of a backup: that of the same name, or a new one, with
 * sign-ins of its own and a lock if that one had them.
 * @param b (const Backup*)
 * @param i (int)
 * @return (int)
 */
static int space_like(const Backup* b, int i) {
    if ((size_t)i >= b->spaces.n)
        return MIN(i, space_count() - 1);
    Str name = str_c(b->spaces.p[i].name);
    for (int k = 0; k < space_count(); k++)
        if (str_eq(space_name(k), name))
            return k;
    if (b->spaces.n < 2 || space_count() >= SPACE_MAX || (!i && !app.prof.set.spaces.n))
        return 0;
    if (!app.prof.set.spaces.n)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    Space made = {.name  = str_dupz(name),
                  .color = b->spaces.p[i].color,
                  .jar   = b->spaces.p[i].jar ? jar_new() : 0,
                  .lock  = backup_hides(b, i) ? LOCK_USUAL : 0,
                  .open  = true,
                  .used  = wall_ms()};
    vec_push(&app.prof.set.spaces, made);
    spaces_changed();
    return space_count() - 1;
}

/**
 * Tell whether a folder of a record is another one or somewhere in it.
 * @param w (const SessWin*)
 * @param f (int) counted from 1; 0: none
 * @param in (int)
 * @return (bool)
 */
static bool is_in(const SessWin* w, int f, int in) {
    while (f > 0 && f != in && (size_t)f <= w->folders.n)
        f = w->folders.p[f - 1].up;
    return f == in;
}

/**
 * Tell whether two tabs of a record are in the same view.
 * @param w (const SessWin*)
 * @param a (int)
 * @param b (int)
 * @return (bool)
 */
static bool beside(const SessWin* w, int a, int b) {
    for (size_t i = 0; i < w->splits.n; i++) {
        const SessSplit* x = &w->splits.p[i];
        int in             = 0;
        for (int k = 0; k < x->plan.panes; k++)
            in += x->tab[k] == a || x->tab[k] == b;
        if (in > 1)
            return true;
    }
    return a == b;
}

/**
 * Return the folder that a tab of a record is in: of a view only the leading tab has it noted.
 * @param w (const SessWin*)
 * @param i (int)
 * @return (int) its number, or 0
 */
int backup_folder(const SessWin* w, int i) {
    int in = w->tabs.p[i].folder;
    for (size_t k = 0; in <= 0 && k < w->splits.n; k++) {
        const SessSplit* x = &w->splits.p[k];
        int there          = 0;
        bool own           = false;
        for (int j = 0; j < x->plan.panes; j++) {
            own |= x->tab[j] == i;
            if ((size_t)x->tab[j] < w->tabs.n)
                there = MAX(there, w->tabs.p[x->tab[j]].folder);
        }
        in = own ? there : in;
    }
    return MAX(in, 0);
}

/**
 * Tell whether a tab of a window of a backup is meant. The others of its view come with it, and
 * favorites are not a matter of windows.
 * @param w (const SessWin*) as it was
 * @param i (size_t)
 * @param part (BackupPart)
 * @return (bool)
 */
static bool tab_meant(const SessWin* w, size_t i, BackupPart part) {
    const SessTab* x = &w->tabs.p[i];
    if (x->fav || pages_is_new_tab(str_c(x->url)))
        return false;
    return (part.tab < 0 || beside(w, part.tab, (int)i)) &&
           (part.space < 0 || x->space == part.space) &&
           (part.folder <= 0 || is_in(w, backup_folder(w, (int)i), part.folder));
}

/**
 * Tell whether a folder of a window of a backup is meant.
 * @param w (const SessWin*)
 * @param i (size_t)
 * @param part (BackupPart)
 * @return (bool)
 */
static bool folder_meant(const SessWin* w, size_t i, BackupPart part) {
    return part.tab < 0 && (part.space < 0 || w->folders.p[i].space == part.space) &&
           (part.folder <= 0 || is_in(w, (int)i + 1, part.folder));
}

/**
 * Make a window of a backup fit what is open now: its spaces, and no tab goes at once because its
 * time was over long ago.
 * @param w (SessWin*)
 * @param places (const int*) the space for each of the backup
 * @return (void)
 */
static void make_fit(SessWin* w, const int* places) {
    f64 now  = wall_ms();
    w->space = places[CLAMP(w->space, 0, SPACE_MAX - 1)];
    for (size_t i = 0; i < w->tabs.n; i++) {
        SessTab* x = &w->tabs.p[i];
        x->space   = places[CLAMP(x->space, 0, SPACE_MAX - 1)];
        x->seen    = x->seen > SEEN_NEVER ? now : x->seen;
        x->till    = x->till > 0 ? MAX(x->till, day_end(now, 1)) : 0;
    }
    for (size_t i = 0; i < w->folders.n; i++) {
        SessFolder* f = &w->folders.p[i];
        f->space      = places[CLAMP(f->space, 0, SPACE_MAX - 1)];
        f->till       = f->till > 0 ? MAX(f->till, day_end(now, 1)) : 0;
    }
}

/**
 * Choose what is meant of a window; the numbers of folders and those in views follow.
 * @param from (const SessWin*)
 * @param part (BackupPart)
 * @param out (SessWin*) its texts are those of from
 * @return (void)
 */
static void choose(const SessWin* from, BackupPart part, SessWin* out) {
    int* folder = xcalloc(from->folders.n + 1, sizeof *folder);
    int* tab    = xcalloc(from->tabs.n + 1, sizeof *tab);
    for (size_t i = 0; i < from->folders.n; i++) {
        SessFolder f = from->folders.p[i];
        if (!folder_meant(from, i, part))
            continue;
        f.up = f.up > 0 && f.up <= (int)i ? folder[f.up] : 0;
        vec_push(&out->folders, f);
        folder[i + 1] = (int)out->folders.n;
    }
    for (size_t i = 0; i < from->tabs.n; i++) {
        SessTab x = from->tabs.p[i];
        tab[i]    = -1;
        if (!tab_meant(from, i, part))
            continue;
        tab[i]   = (int)out->tabs.n;
        x.folder = x.folder > 0 && (size_t)x.folder <= from->folders.n ? folder[x.folder] : 0;
        vec_push(&out->tabs, x);
    }
    for (size_t i = 0; i < from->splits.n; i++)
        vec_push(&out->splits, from->splits.p[i]);
    split_renumber(out, tab, from->tabs.n);
    free(folder);
    free(tab);
}

/**
 * Return the address of the tab that was on show.
 * @param w (const SessWin*)
 * @return (const char*) the very text that the record has; NULL when there is none
 */
static const char* active_url(const SessWin* w) {
    return w->active >= 0 && (size_t)w->active < w->tabs.n ? w->tabs.p[w->active].url : NULL;
}

/**
 * Bring a backup back: all of it in windows of its own, a part of it into an open one. What is open
 * stays as it is.
 * @param w (Win*) for a part
 * @param b (Backup*) changed
 * @param part (BackupPart)
 * @return (int) how many tabs came back
 */
int backup_restore(Win* w, Backup* b, BackupPart part) {
    int places[SPACE_MAX] = {0};
    bool used[SPACE_MAX]  = {0};
    int n                 = 0;
    bool whole            = part.space < 0 && part.folder <= 0 && part.tab < 0;
    for (size_t i = 0; i < b->s.n; i++) {
        SessWin some = {0};
        if (part.win >= 0 && (size_t)part.win != i)
            continue;
        choose(&b->s.p[i], part, &some);
        for (size_t k = 0; k < some.tabs.n + some.folders.n; k++) {
            int in = k < some.tabs.n ? some.tabs.p[k].space : some.folders.p[k - some.tabs.n].space;
            in     = CLAMP(in, 0, SPACE_MAX - 1);
            if (!used[in])
                places[in] = space_like(b, in);
            used[in] = true;
        }
        n += (int)some.tabs.n;
        if (whole && some.tabs.n) {
            some.frame  = b->s.p[i].frame;
            some.active = 0;
            for (size_t k = 0; k < some.tabs.n; k++)
                if (some.tabs.p[k].url == active_url(&b->s.p[i]))
                    some.active = (int)k;
            make_fit(&some, places);
            restore_window(&some, NULL);
        } else if (some.tabs.n || some.folders.n) {
            make_fit(&some, places);
            pins_add(w, &some);
        }
        vec_free(&some.tabs);
        vec_free(&some.folders);
        vec_free(&some.splits);
    }
    session_touch();
    return n;
}
