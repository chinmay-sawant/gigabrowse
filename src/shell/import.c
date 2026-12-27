#include "foldtree.h"
#include "import.h"
#include "window_priv.h"
#include "os.h"
#include <errno.h>
#include <stdio.h>

#define PROFILES_MAX 32
#define TABS_MAX 20000
#define TEXT_MAX ((u64)64 << 20)

static const struct {
    const char* name;
    u8 kind;
} sources[] = {
    {"Arc", FROM_ARC},       {"Brave", FROM_CHROMIUM},   {"Chrome", FROM_CHROMIUM},
    {"Edge", FROM_CHROMIUM}, {"Firefox", FROM_GECKO},    {"Helium", FROM_CHROMIUM},
    {"Safari", FROM_SAFARI}, {"Vivaldi", FROM_CHROMIUM}, {"Zen", FROM_GECKO},
};

/**
 * Return the name of a browser we can read, or NULL after the last.
 * @param i (int)
 * @return (const char*)
 */
const char* import_source(int i) {
    return i >= 0 && i < (int)ARRAY_LEN(sources) ? sources[i].name : NULL;
}

/**
 * Tell whether what comes from a browser is spaces and pinned tabs instead of bookmarks.
 * @param i (int)
 * @return (bool)
 */
bool import_has_spaces(int i) { return import_source(i) && sources[i].kind == FROM_ARC; }

/**
 * Return what kind of browser one is.
 * @param i (int) import_source knows it
 * @return (SourceKind)
 */
SourceKind import_kind(int i) { return sources[i].kind; }

/**
 * Join the parts of a path; the caller frees it.
 * @param dir (const char*)
 * @param name (const char*)
 * @return (char*)
 */
char* import_join(const char* dir, const char* name) {
    Buf b = {0};
    buf_printf(&b, "%s/%s", dir, name);
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Return the folder in which a browser keeps its files; the caller frees it.
 * @param i (int)
 * @return (char*) NULL when that browser does not exist for this system
 */
char* import_dir(int i) {
    const char* below = os_app_folder(sources[i].name);
    return below ? import_join(os_folder(OS_HOME), below) : NULL;
}

/**
 * Tell whether the folder of a browser exists; nothing in it is looked at.
 * @param i (int)
 * @return (bool)
 */
bool import_installed(int i) {
    if (!import_source(i))
        return false;
    char* dir = import_dir(i);
    OsStat st;
    bool ok = dir && os_stat(dir, &st) && st.dir;
    free(dir);
    return ok;
}

typedef struct Job {
    Import im;
    bool history;
    ImportFiles files;
} Job;

/**
 * Make the folder for copies, which only this user can enter.
 * @param f (ImportFiles*)
 * @return (void)
 */
void import_files_begin(ImportFiles* f) {
    if (!os_temp_dir("cbimport", &f->dir))
        buf_free(&f->dir);
}

/**
 * Remove the folder for copies.
 * @param f (ImportFiles*)
 * @return (void)
 */
void import_files_end(ImportFiles* f) {
    if (f->dir.n)
        os_remove_dir(f->dir.p);
    buf_free(&f->dir);
}

/**
 * Map a copy of a file of another browser; what went wrong is noted in f.
 * @param f (ImportFiles*)
 * @param dir (const char*)
 * @param name (const char*)
 * @param max (u64) size, or 0 for any
 * @param out (Str*) released by import_unload; empty for an empty file
 * @return (bool)
 */
bool import_load(ImportFiles* f, const char* dir, const char* name, u64 max, Str* out) {
    *out       = (Str){0};
    char* path = import_join(dir, name);
    int fd     = os_open(path, OS_READ);
    free(path);
    if (fd < 0) {
        f->denied |= errno == EPERM || errno == EACCES;
        return false;
    }
    OsStat st;
    int copy = -1;
    if (f->dir.n && os_stat_fd(fd, &st) && st.file) {
        char* to = import_join(f->dir.p, "copy");
        copy     = os_copy_nameless(fd, to);
        free(to);
    }
    bool ok = copy >= 0 && os_stat_fd(copy, &st) && (!max || st.size <= max);
    if (ok && st.size) {
        const void* p = os_map(copy, (size_t)st.size);
        ok            = p != NULL;
        if (ok)
            *out = str_n(p, (size_t)st.size);
    }
    if (copy >= 0)
        os_close(copy);
    os_close(fd);
    f->damaged |= !ok;
    return ok;
}

/**
 * Release a file that import_load mapped.
 * @param s (Str)
 * @return (void)
 */
void import_unload(Str s) {
    if (s.n)
        os_unmap(s.p, s.n);
}

/**
 * Read a file without a log beside it, if it is there.
 * @param job (Job*)
 * @param dir (const char*)
 * @param name (const char*)
 * @param read (bool (*)(Import*, Str))
 * @return (void)
 */
static void read_text(Job* job, const char* dir, const char* name, bool (*read)(Import*, Str)) {
    Str s;
    if (!import_load(&job->files, dir, name, TEXT_MAX, &s))
        return;
    job->files.damaged |= !read(&job->im, s);
    import_unload(s);
}

/**
 * Read a database and its write-ahead log, if it is there.
 * @param job (Job*)
 * @param dir (const char*)
 * @param name (const char*)
 * @param kind (SourceKind)
 * @return (void)
 */
static void read_database(Job* job, const char* dir, const char* name, SourceKind kind) {
    Str db, wal;
    if (!import_load(&job->files, dir, name, 0, &db))
        return;
    char log[64];
    snprintf(log, sizeof log, "%s-wal", name);
    import_load(&job->files, dir, log, 0, &wal);
    bool ok = kind == FROM_GECKO    ? import_gecko(&job->im, db, wal, job->history)
              : kind == FROM_SAFARI ? import_safari_history(&job->im, db, wal)
                                    : import_chromium_history(&job->im, db, wal);
    job->files.damaged |= !ok;
    import_unload(db);
    import_unload(wal);
}

/**
 * Order names; Default comes before the numbered profiles.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * List what is in a folder.
 * @param f (ImportFiles*) gets a note when that is refused
 * @param dir (const char*)
 * @param out (ImportNames*) sorted, without what is hidden; the caller frees each
 * @return (bool) false when there is no such folder
 */
bool import_list(ImportFiles* f, const char* dir, ImportNames* out) {
    OsDir* d = os_dir_open(dir);
    if (!d) {
        f->denied |= errno == EPERM || errno == EACCES;
        return false;
    }
    for (const char* name; (name = os_dir_next(d));)
        if (name[0] != '.')
            vec_push(out, str_dupz(str_c(name)));
    os_dir_close(d);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_name);
    return true;
}

/**
 * Read all profiles in a folder.
 * @param job (Job*)
 * @param base (const char*)
 * @param kind (SourceKind) FROM_CHROMIUM, FROM_ARC for only the history, or FROM_GECKO
 * @return (void)
 */
static void read_profiles(Job* job, const char* base, SourceKind kind) {
    ImportNames list = {0};
    int used         = 0;
    import_list(&job->files, base, &list);
    for (size_t i = 0; i < list.n; i++) {
        Str name  = str_c(list.p[i]);
        char* dir = import_join(base, list.p[i]);
        bool ours =
            kind == FROM_GECKO || str_eq(name, S("Default")) || str_starts(name, S("Profile "));
        if (ours && used++ < PROFILES_MAX) {
            if (kind == FROM_GECKO)
                read_database(job, dir, "places.sqlite", kind);
            if (kind == FROM_CHROMIUM) {
                read_text(job, dir, "Bookmarks", import_chromium_marks);
                read_text(job, dir, "AccountBookmarks", import_chromium_marks);
            }
            if (kind != FROM_GECKO && job->history)
                read_database(job, dir, "History", kind);
        }
        free(dir);
        free(list.p[i]);
    }
    vec_free(&list);
}

/**
 * Read what a browser keeps.
 * @param job (Job*)
 * @param source (int)
 * @return (void)
 */
static void read_source(Job* job, int source) {
    SourceKind kind = sources[source].kind;
    char* base      = import_dir(source);
    char* inner     = import_join(base, kind == FROM_ARC ? "User Data" : "Profiles");
    if (kind == FROM_ARC)
        read_text(job, base, "StorableSidebar.json", import_arc_sidebar);
    if (kind == FROM_ARC && job->history)
        read_profiles(job, inner, kind);
    if (kind == FROM_GECKO)
        read_profiles(job, inner, kind);
    if (kind == FROM_CHROMIUM)
        read_profiles(job, base, kind);
    if (kind == FROM_SAFARI)
        read_text(job, base, "Bookmarks.plist", import_safari_marks);
    if (kind == FROM_SAFARI && job->history)
        read_database(job, base, "History.db", kind);
    free(inner);
    free(base);
}

/**
 * Add the bookmarks whose addresses are not bookmarked yet, in their folders, after those there
 * are.
 * @param p (Profile*)
 * @param im (const Import*)
 * @param n (ImportCount*)
 * @return (void)
 */
static void add_marks(Profile* p, const Import* im, ImportCount* n) {
    Map have         = {0};
    VEC(MarkNew) add = {0};
    for (size_t i = 0; i < p->marks.n; i++)
        map_set(&have, str_c(p->marks.p[i].url), p);
    for (size_t i = 0; i < im->marks.n; i++) {
        const ImportItem* it = &im->marks.p[i];
        Str url              = str_c(it->url);
        if (map_has(&have, url)) {
            n->known++;
            continue;
        }
        map_set(&have, url, p);
        vec_push(&add, (MarkNew){it->url, it->title, it->folder});
    }
    map_free(&have);
    n->added = add.n;
    if (add.n) {
        marks_merge(p, im->dirs.p, im->dirs.n, add.p, add.n);
        marks_changed();
    }
    vec_free(&add);
}

/**
 * Tell whether the one nameless space holds pinned tabs or folders, so that it deserves a name of
 * its own.
 * @return (bool)
 */
static bool any_pinned(void) {
    for (size_t i = 0; i < app.wins.n; i++) {
        if (app.wins.p[i]->folders.list.n)
            return true;
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->pinned && !app.wins.p[i]->tabs.p[k]->fav)
                return true;
    }
    return false;
}

/**
 * Return the space with a name, making it when there is none; the last one when there is no room.
 * The nameless space of a new profile becomes the first that is made.
 * @param s (const Space*)
 * @param r (ImportReport*)
 * @return (int)
 */
static int take_space(const Space* s, ImportReport* r) {
    Settings* set = &app.prof.set;
    if (!set->spaces.n && any_pinned())
        vec_push(&set->spaces, (Space){.name = str_dupz(S("Home")), .color = 0});
    for (size_t i = 0; i < set->spaces.n; i++)
        if (str_ieq(str_c(set->spaces.p[i].name), str_c(s->name))) {
            r->spaces.known++;
            return (int)i;
        }
    if (set->spaces.n >= SPACE_MAX) {
        r->no_room++;
        return SPACE_MAX - 1;
    }
    vec_push(&set->spaces, (Space){.name = str_dupz(str_c(s->name)), .color = s->color});
    r->spaces.added++;
    return (int)set->spaces.n - 1;
}

typedef struct Adding {
    Win* w;
    const Import* im;
    ImportReport* r;
    int* space;
    Folder** folder;
    Map tabs;
    Map folders;
    Map names;
    int pins[SPACE_MAX];
    Buf key;
} Adding;

/**
 * Return one of the numbers in a map and add to it.
 * @param m (Map*)
 * @param key (Str)
 * @param by (int)
 * @return (int) the number before
 */
static int tally(Map* m, Str key, int by) {
    intptr_t n = (intptr_t)map_get(m, key);
    map_set(m, key, (void*)(n + by));
    return (int)n;
}

/**
 * Write the key of a folder into a->key: folders with one name in the same place are told apart by
 * their order.
 * @param a (Adding*)
 * @param space (int)
 * @param up (const Folder*) or NULL
 * @param name (Str)
 * @return (Str)
 */
static Str folder_key(Adding* a, int space, const Folder* up, Str name) {
    a->key.n = 0;
    buf_printf(&a->key, "%d %d ", space, up ? up->id : 0);
    buf_puts(&a->key, name);
    int nth = tally(&a->names, buf_str(&a->key), 1);
    buf_printf(&a->key, "\n%d", nth);
    return buf_str(&a->key);
}

/**
 * Write the key of a pinned tab into a->key.
 * @param a (Adding*)
 * @param space (int)
 * @param url (const char*)
 * @return (Str)
 */
static Str tab_key(Adding* a, int space, const char* url) {
    a->key.n = 0;
    buf_printf(&a->key, "%d ", space);
    buf_puts(&a->key, str_c(url));
    return buf_str(&a->key);
}

/**
 * Find out what is there, so that the same import can be made again and adds only what is new.
 * @param a (Adding*)
 * @return (void)
 */
static void look_around(Adding* a) {
    for (size_t k = 0; k < app.wins.n; k++)
        for (size_t i = 0; i < app.wins.p[k]->tabs.n; i++) {
            const Tab* t = app.wins.p[k]->tabs.p[i];
            if (!t->pinned || t->fav)
                continue;
            tally(&a->tabs, tab_key(a, t->space, t->home ? t->home : t->url), 1);
            a->pins[t->space] += app.wins.p[k] == a->w;
        }
    for (size_t i = 0; i < a->w->folders.list.n; i++) {
        Folder* f = a->w->folders.list.p[i];
        map_set(&a->folders, folder_key(a, f->space, f->up, str_c(f->name)), f);
    }
    map_free(&a->names);
    a->names = (Map){0};
}

/**
 * Take over a folder, closed, or the one that is there from an earlier time. One that would be too
 * deep stands beside the one it was in.
 * @param a (Adding*)
 * @param i (size_t)
 * @return (void)
 */
static void add_folder(Adding* a, size_t i) {
    const ImportFolder* x = &a->im->folders.p[i];
    int space             = a->space[x->space];
    Folder* up            = x->up ? a->folder[x->up - 1] : NULL;
    Str name              = folder_fit_name(str_c(x->name));
    name                  = name.n ? name : S("Folder");
    while (up && level_in(up) >= FOLDER_DEPTH)
        up = up->up;
    if (up && up->space != space)
        up = NULL;
    Str key      = folder_key(a, space, up, name);
    a->folder[i] = map_get(&a->folders, key);
    if (!a->folder[i] && a->w->folders.list.n < FOLDER_LIMIT)
        a->folder[i] = folder_add(a->w, name, up, space, a->pins[space], true);
    else if (!a->folder[i])
        a->folder[i] = up;
}

/**
 * Take over a pinned tab without loading it.
 * @param a (Adding*)
 * @param it (const ImportItem*)
 * @return (Tab*) NULL when it is there from an earlier time
 */
static Tab* add_tab(Adding* a, const ImportItem* it) {
    int space = a->space[it->space];
    Str key   = tab_key(a, space, it->url);
    if ((intptr_t)map_get(&a->tabs, key) > 0) {
        tally(&a->tabs, key, -1);
        a->r->tabs.known++;
        return NULL;
    }
    Tab* t    = tab_make(a->w, str_c(it->url), str_c(it->title));
    t->fresh  = false;
    t->pinned = true;
    t->home   = str_dupz(str_c(it->url));
    set_z(&t->home_title, str_c(it->title));
    t->space  = space;
    t->seen   = SEEN_NEVER;
    t->behind = true;
    t->folder = it->folder ? a->folder[it->folder - 1] : NULL;
    a->r->tabs.added++;
    a->pins[space]++;
    return t;
}

/**
 * Remove the folders that were made again only for tabs which turned out to be elsewhere already.
 * @param a (Adding*)
 * @param old (size_t) folders of the window before the import
 * @return (void)
 */
static void drop_empty(Adding* a, size_t old) {
    size_t n   = a->im->folders.n;
    int* held  = xcalloc(n + 1, sizeof *held);
    bool* drop = xcalloc(n + 1, sizeof *drop);
    Map fresh  = {0};
    for (size_t i = old; i < a->w->folders.list.n; i++)
        map_set(&fresh, str_n((char*)&a->w->folders.list.p[i], sizeof(Folder*)), a);
    for (size_t i = 0; i < a->im->tabs.n; i++)
        for (size_t f = a->im->tabs.p[i].folder; f; f = a->im->folders.p[f - 1].up)
            held[f]++;
    for (size_t i = 1; i <= n; i++) {
        size_t up = a->im->folders.p[i - 1].up;
        Folder* f = a->folder[i - 1];
        bool made = map_has(&fresh, str_n((char*)&f, sizeof f));
        drop[i]   = held[i] ? made && !f->n : drop[up];
        if (drop[i] && made) {
            map_del(&fresh, str_n((char*)&f, sizeof f));
            folder_free(a->w, f);
        }
    }
    map_free(&fresh);
    free(held);
    free(drop);
}

/**
 * Take over a favorite; the windows get their tabs for it later.
 * @param it (const ImportItem*)
 * @param r (ImportReport*)
 * @return (bool) false when there is no room for it
 */
static bool add_fav(const ImportItem* it, ImportReport* r) {
    const Settings* set = &app.prof.set;
    for (size_t i = 0; i < set->favs.n; i++)
        if (str_eq(str_c(set->favs.p[i].url), str_c(it->url))) {
            r->favs.known++;
            return true;
        }
    if (!fav_push(&app.prof.set, str_c(it->url), str_c(it->title), -1))
        return false;
    r->favs.added++;
    return true;
}

/**
 * Make the spaces and put the pinned tabs into them and their folders, without loading any page.
 * @param w (Win*)
 * @param im (const Import*)
 * @param r (ImportReport*)
 * @return (void)
 */
static void add_tabs(Win* w, const Import* im, ImportReport* r) {
    Adding a       = {.w = w, .im = im, .r = r};
    VEC(Tab*) made = {0};
    size_t f       = 0;
    a.space        = xcalloc(im->spaces.n + 1, sizeof *a.space);
    a.folder       = xcalloc(im->folders.n + 1, sizeof *a.folder);
    for (size_t i = 0; i < im->spaces.n; i++)
        a.space[i] = take_space(&im->spaces.p[i], r);
    w->drag.on = false;
    folder_drop(w);
    size_t folders = w->folders.list.n;
    look_around(&a);
    for (size_t i = 0; i <= im->tabs.n; i++) {
        for (; f < im->folders.n && im->folders.p[f].at <= i; f++)
            add_folder(&a, f);
        const ImportItem* it = i < im->tabs.n ? &im->tabs.p[i] : NULL;
        bool fav             = it && it->fav && add_fav(it, r);
        Tab* t               = it && !fav ? add_tab(&a, it) : NULL;
        if (t)
            vec_push(&made, t);
    }
    tabs_take(w, made.p, made.n);
    folders_tidy(w);
    drop_empty(&a, folders);
    vec_free(&made);
    buf_free(&a.key);
    map_free(&a.tabs);
    map_free(&a.folders);
    map_free(&a.names);
    free(a.space);
    free(a.folder);
    favs_fit();
    if (r->tabs.added + r->spaces.added + r->favs.added || w->folders.list.n > folders)
        spaces_changed();
}

/**
 * Take over what was read and end the job.
 * @param p (Profile*)
 * @param job (Job*)
 * @param from (const char*)
 * @return (ImportReport)
 */
static ImportReport finish(Profile* p, Job* job, const char* from) {
    Import* im     = &job->im;
    ImportReport r = {.from     = from,
                      .damaged  = job->files.damaged || job->files.denied,
                      .other    = im->other,
                      .unpinned = im->unpinned};
    Win* w         = app_front();
    if (!im->marks.n && !im->hist.n && !im->spaces.n)
        r.state = job->files.denied ? IMPORT_DENIED : IMPORT_NOTHING;
    for (size_t i = TABS_MAX; i < im->tabs.n; i++) {
        im->tabs.p[i].folder = 0;
        vec_push(&im->marks, im->tabs.p[i]);
    }
    im->tabs.n = MIN(im->tabs.n, (size_t)TABS_MAX);
    add_marks(p, im, &r.marks);
    import_sort_history(im);
    r.pages.added = profile_add_history(p, im->hist.p, im->hist.n, &r.pages.known);
    if (r.pages.added)
        pages_touch(LIB_HISTORY);
    r.older =
        im->older || (r.pages.added + r.pages.known < im->hist.n && p->hist.n >= IMPORT_PAGES);
    if (w && im->spaces.n)
        add_tabs(w, im, &r);
    import_files_end(&job->files);
    import_free(&job->im);
    return r;
}

/**
 * Read a browser and take over what is new.
 * @param p (Profile*)
 * @param source (int)
 * @param history (bool) the pages visited, too
 * @return (ImportReport)
 */
ImportReport import_run(Profile* p, int source, bool history) {
    if (!import_installed(source))
        return (ImportReport){.state = IMPORT_NOTHING, .from = import_source(source)};
    Job job = {.history = history};
    import_files_begin(&job.files);
    read_source(&job, source);
    return finish(p, &job, sources[source].name);
}

/**
 * Read a bookmark file and take over what is new.
 * @param p (Profile*)
 * @param path (Str)
 * @return (ImportReport)
 */
ImportReport import_file(Profile* p, Str path) {
    Job job = {0};
    char* z = str_dupz(path);
    import_files_begin(&job.files);
    read_text(&job, "", z, import_html);
    free(z);
    job.files.damaged |= job.files.denied;
    job.files.denied = false;
    return finish(p, &job, "the File");
}

typedef struct Choice {
    Profile* p;
    ImportReport r;
} Choice;

/**
 * Read the file that was chosen in the open panel.
 * @param ud (void*) Choice*
 * @param path (Str)
 * @return (void)
 */
static void on_file(void* ud, Str path) {
    Choice* c = ud;
    c->r      = import_file(c->p, path);
}

/**
 * Ask for a bookmark file and read it.
 * @param p (Profile*)
 * @return (ImportReport)
 */
ImportReport import_choose(Profile* p) {
    Choice c = {.p = p, .r = {.state = IMPORT_CANCELED}};
    if (app_front())
        plat_open_panel(app_front(), false, false, S(".html,.htm"), on_file, &c);
    return c.r;
}
