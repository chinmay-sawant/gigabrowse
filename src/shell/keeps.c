#include "keeps.h"
#include "keep_copy.h"
#include "keep_index.h"
#include "marks.h"
#include "os.h"
#include "sync.h"
#include "window_priv.h"
#include <errno.h>
#include <stdio.h>

#define FOLDER "keeps"
#define LIST FOLDER "/list"
#define BEFORE "bookmarks.before-keeps"
#define DAY_MS 864e5
#define STAY_DAYS 30

enum {
    FIXED    = 11,
    PER_HIGH = KEEP_HIGH_FIELDS,
    FIELDS   = FIXED + PER_HIGH * KEEP_HIGHS_MOST + 1,
    SUM      = 8
};

static struct {
    Keeps k;
    bool there;
} g_keeps;

/**
 * Free the texts of a highlight.
 * @param h (KeepHigh*)
 * @return (void)
 */
void keep_high_free(KeepHigh* h) {
    free(h->text);
    free(h->before);
    free(h->after);
    free(h->note);
    *h = (KeepHigh){0};
}

/**
 * Free what is known about a page.
 * @param x (Keep*)
 * @return (void)
 */
static void keep_free(Keep* x) {
    for (size_t i = 0; i < x->highs.n; i++)
        keep_high_free(&x->highs.p[i]);
    vec_free(&x->highs);
    free(x->url);
    free(x->note);
    free(x);
}

/**
 * Add a highlight.
 * @param x (Keep*)
 * @param h (const KeepHigh*) whose texts are copied
 * @return (bool) false: the same is there, or there are too many
 */
bool keep_high_add(Keep* x, const KeepHigh* h) {
    const Str text = str_c(h->text);
    if (!text.n || text.n > KEEP_HIGH_MOST || x->highs.n >= KEEP_HIGHS_MOST)
        return false;
    for (size_t i = 0; i < x->highs.n; i++) {
        const KeepHigh* o = &x->highs.p[i];
        if (!strcmp(o->text, h->text) && !strcmp(o->before, h->before) &&
            !strcmp(o->after, h->after))
            return false;
    }
    vec_push(&x->highs, (KeepHigh){.text   = str_dupz(text),
                                   .before = str_dupz(str_cut(str_c(h->before), KEEP_ROUND_MOST)),
                                   .after  = str_dupz(str_cut(str_c(h->after), KEEP_ROUND_MOST)),
                                   .note   = str_dupz(str_cut(str_c(h->note), KEEP_NOTE_MOST)),
                                   .when   = h->when});
    return true;
}

/**
 * Take a highlight away.
 * @param x (Keep*)
 * @param i (size_t)
 * @return (void)
 */
void keep_high_cut(Keep* x, size_t i) {
    if (i >= x->highs.n)
        return;
    keep_high_free(&x->highs.p[i]);
    vec_remove(&x->highs, i);
}

/**
 * Tell whether a page was kept in a space that is shut now, so that nothing may name it.
 * @param x (const Keep*) or NULL
 * @return (bool)
 */
bool keep_shut(const Keep* x) {
    const Settings* s = &app_home()->prof.set;
    for (size_t i = 0; x && x->space && i < s->spaces.n; i++)
        if ((s->spaces.p[i].id == x->space || x->space == KEEP_SOME_LOCK) && space_shut((int)i))
            return true;
    return false;
}

/**
 * Tell whether a bookmark may not be named now.
 * @param url (Str)
 * @return (bool)
 */
bool keep_hides(Str url) {
    const Settings* s = &app_home()->prof.set;
    bool any          = false;
    for (size_t i = 0; i < s->spaces.n; i++)
        any |= s->spaces.p[i].lock && space_shut((int)i);
    return any && url.n && keep_shut(keeps_find(keeps_all(), url));
}

/**
 * Find what is known about a page.
 * @param k (const Keeps*)
 * @param url (Str)
 * @return (Keep*) or NULL
 */
Keep* keeps_find(const Keeps* k, Str url) { return url.n ? map_get(&k->ix, url) : NULL; }

/**
 * Find a page by the name of its copy.
 * @param k (const Keeps*)
 * @param file (u64)
 * @return (Keep*) or NULL
 */
Keep* keeps_by_file(const Keeps* k, u64 file) {
    for (size_t i = 0; file && i < k->all.n; i++)
        if (k->all.p[i]->file == file)
            return k->all.p[i];
    return NULL;
}

/**
 * Find what is known about a page, or begin with it.
 * @param k (Keeps*)
 * @param url (Str)
 * @return (Keep*)
 */
Keep* keeps_get(Keeps* k, Str url) {
    Keep* x = keeps_find(k, url);
    if (x)
        return x;
    x       = xcalloc(1, sizeof *x);
    x->url  = str_dupz(url);
    x->note = str_dupz(S(""));
    vec_push(&k->all, x);
    map_set(&k->ix, url, x);
    return x;
}

/**
 * Give a page a name for its copy that no other has.
 * @param k (const Keeps*)
 * @param x (Keep*)
 * @return (void)
 */
static void name_file(const Keeps* k, Keep* x) {
    if (x->file)
        return;
    u64 name = stable_hash(str_c(x->url));
    while (!name || keeps_by_file(k, name))
        name++;
    x->file = name;
}

/**
 * Take a page out of the table.
 * @param k (Keeps*)
 * @param x (Keep*) freed
 * @return (void)
 */
static void forget(Keeps* k, Keep* x) {
    map_del(&k->ix, str_c(x->url));
    for (size_t i = 0; i < k->all.n; i++)
        if (k->all.p[i] == x) {
            vec_remove(&k->all, i);
            break;
        }
    keep_free(x);
}

/**
 * Append a line with its checksum.
 * @param out (Buf*)
 * @param line (Str) with its end
 * @return (void)
 */
static void put_line(Buf* out, Str line) {
    buf_printf(out, "%08x\t", (unsigned)(u32)stable_hash(str_sub(line, 0, line.n - 1)));
    buf_puts(out, line);
}

/**
 * Append a record, sealed when it is about a space with a lock.
 * @param k (const Keeps*)
 * @param out (Buf*)
 * @param f (const Str*)
 * @param n (int)
 * @param quiet (bool)
 * @return (void)
 */
static void put_sum_rec(const Keeps* k, Buf* out, const Str* f, int n, bool quiet) {
    Buf line = {0}, box = {0};
    put_rec(&line, n, f);
    if (quiet && !session_seal(k->dir, buf_str(&line), &box)) {
        LOGW("keeps", "something about a locked space could not be saved");
        line.n = 0;
    } else if (quiet) {
        line.n = 0;
        put_rec(&line, 2, (Str[]){S("sealed"), buf_str(&box)});
    }
    if (line.n)
        put_line(out, buf_str(&line));
    buf_free(&line);
    buf_free(&box);
}

/**
 * Write the highlights of a page as fields.
 * @param x (const Keep*)
 * @param f (Str*) KEEP_HIGH_FIELDS for each
 * @param when (char (*)[32]) one for each, for the times
 * @return (int) the number of fields
 */
int keep_highs_put(const Keep* x, Str* f, char (*when)[32]) {
    int n = 0;
    for (size_t i = 0; i < x->highs.n; i++) {
        const KeepHigh* h = &x->highs.p[i];
        snprintf(when[i], sizeof when[i], "%.0f", h->when);
        f[n++] = str_c(h->text);
        f[n++] = str_c(h->before);
        f[n++] = str_c(h->after);
        f[n++] = str_c(h->note);
        f[n++] = str_c(when[i]);
    }
    return n;
}

/**
 * Give a page the highlights that fields say, in the place of those that it has.
 * @param x (Keep*)
 * @param f (const Str*)
 * @param n (int) the number of fields
 * @return (void)
 */
void keep_highs_take(Keep* x, const Str* f, int n) {
    while (x->highs.n)
        keep_high_cut(x, x->highs.n - 1);
    for (int i = 0; i + PER_HIGH <= n; i += PER_HIGH) {
        KeepHigh h = {.text   = str_dupz(f[i]),
                      .before = str_dupz(f[i + 1]),
                      .after  = str_dupz(f[i + 2]),
                      .note   = str_dupz(f[i + 3]),
                      .when   = to_wall_ms(f[i + 4])};
        keep_high_add(x, &h);
        keep_high_free(&h);
    }
}

/**
 * Append all that is known about a page; one field more says that it is in doubt.
 * @param k (const Keeps*)
 * @param x (const Keep*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_keep(const Keeps* k, const Keep* x, Buf* out) {
    char num[5][32], id[2][24], (*when)[32] = xcalloc(x->highs.n + 1, sizeof *when);
    Str* f           = xcalloc(FIXED + PER_HIGH * x->highs.n + 1, sizeof *f);
    const f64 vals[] = {x->when, x->read, x->gone, x->copied, x->bytes};
    int n            = 0;
    f[n++]           = S("k");
    f[n++]           = str_c(x->url);
    for (int i = 0; i < 5; i++) {
        snprintf(num[i], sizeof num[i], "%.0f", vals[i]);
        f[n++] = str_c(num[i]);
    }
    snprintf(id[0], sizeof id[0], "%llx", (unsigned long long)x->file);
    snprintf(id[1], sizeof id[1], "%llx", (unsigned long long)x->space);
    f[n++] = str_c(id[0]);
    f[n++] = str_c(id[1]);
    f[n++] = str_c((const char*[]){"page", "article", "video", "file", "code"}[x->kind]);
    f[n++] = str_c(x->note);
    n += keep_highs_put(x, f + n, when);
    if (x->doubt)
        f[n++] = S("doubt");
    put_sum_rec(k, out, f, n, x->space != 0);
    free(f);
    free(when);
}

/**
 * Append a saved search.
 * @param k (const Keeps*)
 * @param v (const KeepView*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_view(const Keeps* k, const KeepView* v, Buf* out) {
    char id[24];
    snprintf(id, sizeof id, "%llx", (unsigned long long)v->id);
    put_sum_rec(k, out, (Str[]){S("v"), str_c(id), str_c(v->name), str_c(v->query)}, 4, false);
}

/**
 * Return the kind that a word stands for.
 * @param s (Str)
 * @return (KeepKind)
 */
static KeepKind kind_of(Str s) {
    static const char* const names[KEEP_KINDS] = {"page", "article", "video", "file", "code"};
    for (int i = 0; i < KEEP_KINDS; i++)
        if (str_eq(s, str_c(names[i])))
            return (KeepKind)i;
    return KEEP_PAGE;
}

/**
 * Take over a line about a page.
 * @param k (Keeps*)
 * @param f (const Str*)
 * @param n (int)
 * @return (void)
 */
static void read_keep(Keeps* k, const Str* f, int n) {
    Keep* x   = keeps_get(k, f[1]);
    x->when   = to_wall_ms(f[2]);
    x->read   = to_wall_ms(f[3]);
    x->gone   = to_wall_ms(f[4]);
    x->copied = to_wall_ms(f[5]);
    x->bytes  = (u32)CLAMP(to_num(f[6]), 0, 1e9);
    x->file   = id_of(f[7]);
    x->space  = id_of(f[8]);
    x->kind   = kind_of(f[9]);
    x->doubt  = (n - FIXED) % PER_HIGH == 1;
    set_z(&x->note, str_cut(f[10], KEEP_NOTE_MOST));
    keep_highs_take(x, f + FIXED, n - FIXED);
}

/**
 * Put a saved search into the list, in the place of the one with its number.
 * @param k (Keeps*)
 * @param id (u64)
 * @param name (Str) both empty: take it out
 * @param query (Str)
 * @return (void)
 */
static void set_view(Keeps* k, u64 id, Str name, Str query) {
    for (size_t i = 0; i < k->views.n; i++) {
        KeepView* v = &k->views.p[i];
        if (v->id != id)
            continue;
        set_z(&v->name, name);
        set_z(&v->query, query);
        if (!name.n && !query.n) {
            free(v->name);
            free(v->query);
            vec_remove(&k->views, i);
        }
        return;
    }
    if (name.n || query.n)
        vec_push(&k->views, (KeepView){id, str_dupz(name), str_dupz(query)});
}

/**
 * Take over the fields of a line.
 * @param k (Keeps*)
 * @param f (const Str*)
 * @param n (int)
 * @return (bool) false: this version does not know what it is
 */
static bool read_fields(Keeps* k, const Str* f, int n) {
    if (n >= FIXED && str_eq(f[0], S("k")) && f[1].n)
        read_keep(k, f, n);
    else if (n == 2 && str_eq(f[0], S("x"))) {
        Keep* x = keeps_find(k, f[1]);
        if (x)
            forget(k, x);
    } else if (n == 4 && str_eq(f[0], S("v")))
        set_view(k, id_of(f[1]), f[2], f[3]);
    else
        return false;
    return true;
}

/**
 * Take over a line whose checksum was right.
 * @param k (Keeps*)
 * @param line (Str) without its end
 * @return (void)
 */
static void read_line(Keeps* k, Str line) {
    static Str f[FIELDS];
    Buf text = {0}, inner = {0};
    size_t pos = 0;
    buf_puts(&text, line);
    int n      = next_rec(&text, &pos, f, FIELDS);
    bool known = false;
    if (n == 2 && str_eq(f[0], S("sealed"))) {
        if (session_unseal(k->dir, f[1], &inner)) {
            pos   = 0;
            n     = next_rec(&inner, &pos, f, FIELDS);
            known = read_fields(k, f, n);
        }
    } else
        known = read_fields(k, f, n);
    if (!known)
        vec_push(&k->strange, str_dupz(line));
    buf_free(&text);
    buf_free(&inner);
}

/**
 * Read all lines; one that is damaged puts every page before it in doubt.
 * @param k (Keeps*)
 * @param b (Str)
 * @return (void)
 */
static void read_lines(Keeps* k, Str b) {
    for (size_t at = 0; at < b.n;) {
        const ptrdiff_t len = str_find_ch(str_sub(b, at, b.n), '\n');
        const Str line      = str_sub(b, at, len < 0 ? b.n : at + (size_t)len);
        char sum[SUM + 1]   = "";
        const Str rest      = str_sub(line, MIN(line.n, SUM + 1), line.n);
        snprintf(sum, sizeof sum, "%08x", (unsigned)(u32)stable_hash(rest));
        if (len >= 0 && rest.n && line.p[SUM] == '\t' && !memcmp(line.p, sum, SUM)) {
            read_line(k, rest);
            k->lines++;
        } else if (line.n) {
            k->stale = k->lost = true;
            for (size_t i = 0; i < k->all.n; i++)
                k->all.p[i]->doubt = true;
        }
        at += line.n + 1;
    }
}

/**
 * Return the path of something in the folder.
 * @param k (const Keeps*)
 * @param name (const char*)
 * @return (char*) the caller frees it
 */
char* keeps_path(const Keeps* k, const char* name) {
    Buf b = {0};
    buf_printf(&b, "%s/" FOLDER "/%s", k->dir, name);
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Make the folder.
 * @param k (const Keeps*)
 * @return (bool)
 */
static bool make_folder(const Keeps* k) {
    char* dir     = keeps_path(k, "");
    const bool ok = os_make_dir(dir);
    free(dir);
    return ok;
}

/**
 * Write the whole file, at one stroke.
 * @param k (Keeps*)
 * @return (bool) false: the old one is still there, and saving.c tries again
 */
bool keeps_write(Keeps* k) {
    if (!k->dir)
        return true;
    Buf b      = {0};
    char* path = keeps_path(k, "list");
    for (size_t i = 0; i < k->all.n; i++)
        put_keep(k, k->all.p[i], &b);
    for (size_t i = 0; i < k->views.n; i++)
        put_view(k, &k->views.p[i], &b);
    for (size_t i = 0; i < k->strange.n; i++) {
        Buf line = {0};
        buf_printf(&line, "%s\n", k->strange.p[i]);
        put_line(&b, buf_str(&line));
        buf_free(&line);
    }
    errno         = 0;
    const bool ok = make_folder(k) && file_replace(path, buf_str(&b), true);
    saving_done("keeps", ok ? 0 : errno ? errno : EIO);
    k->stale = !ok;
    k->lines = k->all.n + k->views.n + k->strange.n;
    buf_free(&b);
    free(path);
    return ok;
}

/**
 * Append a line to the file, all of it or nothing, and wait until it is on the disk.
 * @param k (Keeps*)
 * @param line (Str)
 * @return (bool)
 */
static bool append(Keeps* k, Str line) {
    k->gen++;
    if (!k->dir || !line.n)
        return true;
    if (k->stale || k->lines > 2 * (k->all.n + k->views.n + k->strange.n) + 200)
        return keeps_write(k);
    char* path = keeps_path(k, "list");
    errno      = 0;
    const int fd =
        make_folder(k) ? os_open(path, OS_WRITE | OS_CREATE | OS_APPEND | OS_NOFOLLOW) : -1;
    OsStat was;
    const bool known = fd >= 0 && os_stat_fd(fd, &was);
    const bool ok    = known && os_write(fd, line.p, line.n) && os_sync(fd);
    const int why    = ok ? 0 : errno ? errno : EIO;
    if (!ok && known && !os_cut(fd, was.size))
        LOGW("keeps", "half a line stays in the list; it is left out when it is read");
    if (fd >= 0)
        os_close(fd);
    k->stale = !ok;
    k->lines++;
    saving_done("keeps", why);
    free(path);
    return ok;
}

/**
 * Write down what is known about a page.
 * @param k (Keeps*)
 * @param x (const Keep*) of its table
 * @return (bool) false: it is written later
 */
bool keeps_put(Keeps* k, const Keep* x) {
    Buf b = {0};
    name_file(k, (Keep*)x);
    put_keep(k, x, &b);
    const bool ok = append(k, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Forget a page with its copy, for good.
 * @param k (Keeps*)
 * @param url (Str)
 * @return (void)
 */
void keeps_drop(Keeps* k, Str url) {
    Keep* x = keeps_find(k, url);
    if (!x)
        return;
    Buf b = {0};
    put_sum_rec(k, &b, (Str[]){S("x"), str_c(x->url)}, 2, x->space != 0);
    keep_copy_drop(k, x);
    index_gone(k, x->file);
    forget(k, x);
    append(k, buf_str(&b));
    buf_free(&b);
}

/**
 * Take what is known about a page over to another address.
 * @param k (Keeps*)
 * @param from (Str)
 * @param to (Str)
 * @return (bool) false: nothing is known, or the other one has something already
 */
bool keeps_move(Keeps* k, Str from, Str to) {
    Keep* x = keeps_find(k, from);
    if (!x || !to.n || keeps_find(k, to))
        return false;
    map_del(&k->ix, from);
    set_z(&x->url, to);
    map_set(&k->ix, to, x);
    return keeps_write(k);
}

/**
 * Save a search, or change one.
 * @param k (Keeps*)
 * @param id (u64) 0: a new one
 * @param name (Str)
 * @param query (Str)
 * @return (u64) its number
 */
u64 keeps_view_put(Keeps* k, u64 id, Str name, Str query) {
    Buf b = {0};
    if (!id) {
        id = sync_hash(name, query, 0);
        for (size_t i = 0; i < k->views.n; i++)
            if (k->views.p[i].id == id)
                id = sync_hash(name, query, id);
    }
    name = name.n ? name : query;
    set_view(k, id, name, query);
    for (size_t i = 0; i < k->views.n; i++)
        if (k->views.p[i].id == id)
            put_view(k, &k->views.p[i], &b);
    append(k, buf_str(&b));
    buf_free(&b);
    return id;
}

/**
 * Forget a saved search.
 * @param k (Keeps*)
 * @param id (u64)
 * @return (void)
 */
void keeps_view_drop(Keeps* k, u64 id) {
    Buf b = {0};
    set_view(k, id, S(""), S(""));
    put_view(k, &(KeepView){id, (char[]){""}, (char[]){""}}, &b);
    append(k, buf_str(&b));
    buf_free(&b);
}

/**
 * Read the list of a profile.
 * @param k (Keeps*) written over
 * @param dir (const char*) of the profile; NULL: in memory only
 * @return (void)
 */
void keeps_read(Keeps* k, const char* dir) {
    Buf b = {0};
    *k    = (Keeps){.dir = dir ? str_dupz(str_c(dir)) : NULL};
    if (!dir)
        return;
    const Profile p = {.dir = k->dir};
    if (load_file(&p, LIST, &b))
        read_lines(k, buf_str(&b));
    else
        k->lost = true;
    buf_free(&b);
}

/**
 * Free a list.
 * @param k (Keeps*)
 * @return (void)
 */
void keeps_free(Keeps* k) {
    index_close(k);
    for (size_t i = 0; i < k->all.n; i++)
        keep_free(k->all.p[i]);
    for (size_t i = 0; i < k->views.n; i++) {
        free(k->views.p[i].name);
        free(k->views.p[i].query);
    }
    for (size_t i = 0; i < k->strange.n; i++)
        free(k->strange.p[i]);
    vec_free(&k->all);
    vec_free(&k->views);
    vec_free(&k->strange);
    map_free(&k->ix);
    free(k->dir);
    *k = (Keeps){0};
}

/**
 * Copy the bookmarks as they were before anything was kept in this way.
 * @param p (const Profile*)
 * @return (void)
 */
void keeps_before(const Profile* p) {
    if (!p->dir)
        return;
    char *list = profile_path(p, LIST), *to = profile_path(p, BEFORE),
         *from = profile_path(p, "bookmarks");
    Buf b      = {0};
    if (!os_exists(list) && !os_exists(to) && file_read(from, &b) && b.n &&
        !file_replace(to, buf_str(&b), false))
        LOGW("keeps", "the old bookmarks could not be copied");
    buf_free(&b);
    free(list);
    free(to);
    free(from);
}

/**
 * Compare with the bookmarks.
 * @param k (Keeps*)
 * @param p (const Profile*)
 * @return (void)
 */
void keeps_tidy(Keeps* k, const Profile* p) {
    Map have      = {0};
    const f64 now = wall_ms();
    bool news     = false;
    for (size_t i = 0; i < p->marks.n; i++)
        map_set(&have, str_c(p->marks.p[i].url), k);
    for (size_t i = k->all.n; i-- > 0;) {
        Keep* x           = k->all.p[i];
        const bool marked = map_has(&have, str_c(x->url));
        if (!marked && x->gone && now - x->gone > STAY_DAYS * DAY_MS) {
            keeps_drop(k, str_c(x->url));
            continue;
        }
        const f64 gone = marked ? 0 : x->gone ? x->gone : now;
        news |= gone != x->gone;
        x->gone = gone;
    }
    if (news)
        keeps_write(k);
    map_free(&have);
    char* old = profile_path(p, BEFORE);
    OsStat st;
    if (k->all.n && os_stat(old, &st) && now - (f64)st.mtime * 1000 > STAY_DAYS * DAY_MS)
        os_remove(old);
    free(old);
}

/**
 * Return what the user keeps.
 * @return (Keeps*)
 */
Keeps* keeps_all(void) {
    const Profile* p = &app_home()->prof;
    if (g_keeps.there)
        return &g_keeps.k;
    g_keeps.there = true;
    keeps_read(&g_keeps.k, p->dir);
    if (p->dir) {
        if (g_keeps.k.lost)
            keep_copies_found(&g_keeps.k);
        keeps_tidy(&g_keeps.k, p);
    }
    return &g_keeps.k;
}

/**
 * Tell whether the list was read in this run.
 * @return (bool)
 */
bool keeps_there(void) { return g_keeps.there; }

/**
 * Write the list again, after that did not work.
 * @param p (Profile*) not used: there is one list
 * @return (void)
 */
void keeps_save(Profile* p) {
    UNUSED(p);
    if (g_keeps.there)
        keeps_write(&g_keeps.k);
}

/**
 * Before the end: what lost its bookmark in this run goes for good, as nothing can bring it back
 * any more.
 * @return (void)
 */
void keeps_flush(void) {
    if (!g_keeps.there)
        return;
    Keeps* k         = &g_keeps.k;
    const Profile* p = &app_home()->prof;
    Map have         = {0};
    for (size_t i = 0; i < p->marks.n; i++)
        map_set(&have, str_c(p->marks.p[i].url), k);
    for (size_t i = k->all.n; i-- > 0;) {
        const Keep* x = k->all.p[i];
        if (!x->gone && !map_has(&have, str_c(x->url)))
            keeps_drop(k, str_c(x->url));
    }
    map_free(&have);
}

/**
 * Forget the list, as the profile is closed.
 * @return (void)
 */
void keeps_close(void) {
    if (!g_keeps.there)
        return;
    keeps_flush();
    keeps_free(&g_keeps.k);
    g_keeps.there = false;
}
