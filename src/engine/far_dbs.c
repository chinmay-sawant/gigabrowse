#include "far.h"
#include "os.h"
#include <pthread.h>
#include <stdio.h>

enum {
    FILE_MOST   = 1 << 30,
    UNKEPT_MOST = 256 << 20,
    HEAD_MOST   = 1 << 20,
    FILES_MOST  = 1000,
    ID_LONG     = 32,
    KEY_MOST    = 4096
};

/**
 * Read a file from its beginning.
 * @param path (const char*)
 * @param most (size_t)
 * @param out (Buf*) added to
 * @return (u64) the size of it, 0: there is none
 */
static u64 begin_of(const char* path, size_t most, Buf* out) {
    OsStat st;
    FILE* f = fopen(path, "rb");
    if (!f)
        return 0;
    const u64 size = os_stat_fd(fileno(f), &st) && st.file ? st.size : 0;
    const size_t n = (size_t)MIN(size, most);
    buf_reserve(out, n + 1);
    out->n += fread(out->p + out->n, 1, n, f);
    fclose(f);
    return size;
}

/**
 * Write a new file in the place of an old one, or to the end of one.
 * @param path (const char*)
 * @param at (u64) 0: a new one
 * @param bytes (Str)
 * @return (void)
 */
static void put_into(const char* path, u64 at, Str bytes) {
    OsStat st;
    Buf tmp = {0};
    buf_printf(&tmp, "%s.new", path);
    buf_putc(&tmp, 0);
    FILE* f = fopen(at ? path : tmp.p, at ? "r+b" : "wb");
    bool ok = f && (!at ||
                    (os_stat_fd(fileno(f), &st) && st.size >= at && !fseek(f, (long)at, SEEK_SET)));
    ok      = ok && fwrite(bytes.p, 1, bytes.n, f) == bytes.n;
    if (f && fclose(f))
        ok = false;
    if (!at && !(ok && os_rename(tmp.p, path)))
        os_remove(tmp.p);
    buf_free(&tmp);
}

/**
 * Find the folder of the databases of a profile, which is made when it is not there.
 * @param dir (Str)
 * @param out (Buf*) gets a NUL
 * @return (void)
 */
static void folder(Str dir, Buf* out) {
    buf_printf(out, STR_FMT "/idb", STR_ARG(dir));
    buf_putc(out, 0);
    os_make_dir(out->p);
}

/**
 * Take a key of Browser.unkept_dbs apart.
 * @param s (Str)
 * @param id (Str*)
 * @return (Str) the storage key
 */
static Str key_of(Str s, Str* id) {
    const ptrdiff_t at = str_find_ch(s, '\n');
    *id                = str_sub(s, at < 0 ? s.n : (size_t)at + 1, s.n);
    return str_sub(s, 0, at < 0 ? s.n : (size_t)at);
}

/**
 * Return what is in memory under a name, which is made when it is not there.
 * @param b (Browser*)
 * @param name (Str)
 * @param make (bool)
 * @return (Buf*) or NULL
 */
static Buf* unkept(Browser* b, Str name, bool make) {
    Buf* had = map_get(&b->unkept_dbs, name);
    if (!had && make)
        map_set(&b->unkept_dbs, name, had = xcalloc(1, sizeof *had));
    return had;
}

/**
 * Write into memory as into a file.
 * @param b (Browser*)
 * @param name (Str) in Browser.unkept_dbs
 * @param at (u64)
 * @param bytes (Str)
 * @return (void)
 */
static void unkept_write(Browser* b, Str name, u64 at, Str bytes) {
    size_t all = bytes.n;
    for (size_t i = 0; i < b->unkept_dbs.cap; i++)
        if (b->unkept_dbs.ents[i].used)
            all += ((const Buf*)b->unkept_dbs.ents[i].val)->n;
    if (all > UNKEPT_MOST)
        return;
    Buf* to = unkept(b, name, true);
    if (at > to->n)
        return;
    to->n = (size_t)at;
    buf_puts(to, bytes);
}

/**
 * Add a file to a list as WebDbFiles.list has it.
 * @param size (u64)
 * @param bytes (Str) the beginning
 * @param out (Buf*)
 * @return (void)
 */
static void put_head(u64 size, Str bytes, Buf* out) {
    const u32 n = (u32)web_idb_head(bytes);
    if (!n)
        return;
    buf_put(out, &size, sizeof size);
    buf_put(out, &n, sizeof n);
    buf_put(out, bytes.p, n);
}

/**
 * List the databases of a storage key.
 * @param b (Browser*)
 * @param dir (Str) of the profile, or empty
 * @param key (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void list(Browser* b, Str dir, Str key, Buf* out) {
    int left = FILES_MOST;
    for (size_t i = 0; i < b->unkept_dbs.cap; i++) {
        Str id;
        const MapEnt* e = &b->unkept_dbs.ents[i];
        if (e->used && str_eq(key_of(e->key, &id), key) && left-- > 0)
            put_head(((const Buf*)e->val)->n, buf_str(e->val), out);
    }
    if (!dir.n)
        return;
    Buf path = {0}, one = {0};
    if (web_idb_path(dir, key, S("00000000000000000000000000000000"), &path)) {
        const Str whole   = str_c(path.p);
        const size_t name = (size_t)(strrchr(path.p, '/') - path.p);
        const Str start   = str_sub(whole, name + 1, whole.n - ID_LONG - 3);
        path.p[name]      = 0;
        OsDir* d          = os_dir_open(path.p);
        path.p[name]      = '/';
        for (const char* e; left > 0 && (e = os_dir_next(d));) {
            if (!str_starts(str_c(e), start) || !str_ends(str_c(e), S(".db")))
                continue;
            Buf at = {0};
            buf_printf(&at, STR_FMT "%s", STR_ARG(str_sub(whole, 0, name + 1)), e);
            buf_putc(&at, 0);
            one.n          = 0;
            const u64 size = begin_of(at.p, HEAD_MOST, &one);
            put_head(size, buf_str(&one), out);
            buf_free(&at);
            left--;
        }
        os_dir_close(d);
    }
    buf_free(&one);
    buf_free(&path);
}

/**
 * Give a renderer files of its databases, or write them. False when only one that was taken over
 * would ask.
 * @param pr (FarProcess*)
 * @param q (const FmAsk*)
 * @param out (Buf*)
 * @return (bool)
 */
bool far_dbs(FarProcess* pr, const FmAsk* q, Buf* out) {
    Browser* b    = pr->b;
    const Str dir = net_profile_dir(b->net), id = q->what == FAR_DB_READ ? q->b : q->top;
    Buf key = {0}, path = {0}, name = {0};
    bool ok = far_own_key(pr, q->a, &key);
    if (ok && dir.n) {
        Str bare = buf_str(&key);
        net_key_serial(&bare);
        key.n = bare.n;
    }
    ok = ok && (q->what == FAR_DB_LIST || web_idb_path(dir, buf_str(&key), id, &path));
    if (!ok) {
        buf_free(&key);
        return false;
    }
    buf_puts(&pr->now, q->b);
    buf_printf(&name, STR_FMT "\n" STR_FMT, STR_ARG(buf_str(&key)), STR_ARG(id));
    const Buf* had  = unkept(b, buf_str(&name), false);
    const bool kept = dir.n && !had && net_site_kept(b->net, buf_str(&key));
    if (q->what == FAR_DB_LIST) {
        list(b, dir, buf_str(&key), out);
    } else if (q->what == FAR_DB_READ) {
        if (had)
            buf_puts(out, buf_str(had));
        else if (dir.n)
            begin_of(path.p, FILE_MOST, out);
    } else if (q->what == FAR_DB_DROP) {
        if (had)
            buf_free(unkept(b, buf_str(&name), false));
        if (dir.n)
            os_remove(path.p);
    } else if (q->n + pr->now.n < FILE_MOST &&
               (q->n || web_idb_is_of(buf_str(&pr->now), buf_str(&key)))) {
        if (kept) {
            Buf at = {0};
            folder(dir, &at);
            put_into(path.p, q->n, buf_str(&pr->now));
            buf_free(&at);
        } else {
            unkept_write(b, buf_str(&name), q->n, buf_str(&pr->now));
        }
    }
    buf_free(&key);
    buf_free(&path);
    buf_free(&name);
    return true;
}

/**
 * Write the databases whose sites may keep things from now on.
 * @param b (Browser*)
 * @return (void)
 */
void far_dbs_keep(Browser* b) {
    const Str dir = net_profile_dir(b->net);
    for (size_t i = 0; dir.n && i < b->unkept_dbs.cap; i++) {
        const MapEnt* e = &b->unkept_dbs.ents[i];
        Str id;
        const Str key = e->used ? key_of(e->key, &id) : S("");
        if (!e->used || !net_site_kept(b->net, key))
            continue;
        Buf* had = e->val;
        Buf path = {0}, at = {0};
        folder(dir, &at);
        if (had->n && web_idb_path(dir, key, id, &path))
            put_into(path.p, 0, buf_str(had));
        buf_free(&path);
        buf_free(&at);
        buf_free(had);
        free(had);
        Str gone = {str_dupz(e->key), e->key.n};
        map_del(&b->unkept_dbs, gone);
        free((char*)gone.p);
        i = (size_t)-1;
    }
}

/**
 * Forget the databases of a site that are in memory.
 * @param b (Browser*)
 * @param site (Str) empty: every site
 * @return (void)
 */
void far_dbs_forget(Browser* b, Str site) {
    for (size_t i = 0; i < b->unkept_dbs.cap; i++) {
        const MapEnt* e = &b->unkept_dbs.ents[i];
        Str id;
        if (e->used && net_key_of_site(key_of(e->key, &id), site))
            buf_free(e->val);
    }
}

typedef struct Change {
    Str key, id;
    u64 at;
    Buf bytes;
    bool drop;
} Change;

static struct {
    pthread_mutex_t mu;
    pthread_t main;
    VEC(Change) changes;
    Map copies;
    bool workers;
} dbs = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Return the name of a copy.
 * @param key (Str)
 * @param id (Str)
 * @param out (Buf*)
 * @return (Str)
 */
static Str name_of(Str key, Str id, Buf* out) {
    buf_printf(out, STR_FMT "\n" STR_FMT, STR_ARG(key), STR_ARG(id));
    return buf_str(out);
}

/**
 * Ask the browser for a file.
 * @param key (Str)
 * @param id (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void ask_file(Str key, Str id, Buf* out) {
    far_dbs_send();
    far_child_ask(NULL, (FmAsk){.what = FAR_DB_READ, .a = key, .b = id}, out);
}

/**
 * WebDbFiles.read.
 * @param key (Str)
 * @param id (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool f_read(Str key, Str id, Buf* out) {
    if (pthread_equal(pthread_self(), dbs.main)) {
        ask_file(key, id, out);
        return out->n;
    }
    Buf name = {0};
    pthread_mutex_lock(&dbs.mu);
    const Buf* had = map_get(&dbs.copies, name_of(key, id, &name));
    if (had)
        buf_puts(out, buf_str(had));
    pthread_mutex_unlock(&dbs.mu);
    buf_free(&name);
    return out->n;
}

/**
 * Note a change of a file, for the browser and for workers.
 * @param c (Change) its strings are copied, its bytes taken
 * @return (void)
 */
static void change(Change c) {
    Buf name = {0};
    c.key    = (Str){str_dupz(c.key), c.key.n};
    c.id     = (Str){str_dupz(c.id), c.id.n};
    pthread_mutex_lock(&dbs.mu);
    Buf* had = map_get(&dbs.copies, name_of(c.key, c.id, &name));
    if (!had && dbs.workers && !c.drop)
        map_set(&dbs.copies, buf_str(&name), had = xcalloc(1, sizeof *had));
    if (had && c.at <= had->n) {
        had->n = (size_t)c.at;
        buf_puts(had, buf_str(&c.bytes));
    }
    vec_push(&dbs.changes, c);
    pthread_mutex_unlock(&dbs.mu);
    buf_free(&name);
}

/**
 * WebDbFiles.write.
 * @param key (Str)
 * @param id (Str)
 * @param at (u64)
 * @param bytes (Str)
 * @return (void)
 */
static void f_write(Str key, Str id, u64 at, Str bytes) {
    Change c = {.key = key, .id = id, .at = at};
    buf_puts(&c.bytes, bytes);
    change(c);
}

/**
 * WebDbFiles.drop.
 * @param key (Str)
 * @param id (Str)
 * @return (void)
 */
static void f_drop(Str key, Str id) { change((Change){.key = key, .id = id, .drop = true}); }

/**
 * WebDbFiles.list. A worker hears of the files that there were when it began, and of its own.
 * @param key (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void f_list(Str key, Buf* out) {
    if (pthread_equal(pthread_self(), dbs.main)) {
        far_dbs_send();
        far_child_ask(NULL, (FmAsk){.what = FAR_DB_LIST, .a = key}, out);
        return;
    }
    pthread_mutex_lock(&dbs.mu);
    for (size_t i = 0; i < dbs.copies.cap; i++) {
        Str id;
        const MapEnt* e = &dbs.copies.ents[i];
        if (e->used && str_eq(key_of(e->key, &id), key))
            put_head(((const Buf*)e->val)->n, buf_str(e->val), out);
    }
    pthread_mutex_unlock(&dbs.mu);
}

/**
 * Send the browser what has changed in files.
 * @return (void)
 */
void far_dbs_send(void) {
    for (;;) {
        pthread_mutex_lock(&dbs.mu);
        const bool any = dbs.changes.n;
        Change c       = any ? dbs.changes.p[0] : (Change){0};
        if (any)
            vec_remove(&dbs.changes, 0);
        pthread_mutex_unlock(&dbs.mu);
        if (!any)
            return;
        const Str left = far_send_parts(far_child.c, buf_str(&c.bytes));
        if (c.at + c.bytes.n < FILE_MOST)
            far_child_send(NULL, FM_TELL,
                           &(FmAsk){.what = c.drop ? FAR_DB_DROP : FAR_DB_WRITE,
                                    .n    = (u32)c.at,
                                    .a    = c.key,
                                    .top  = c.id,
                                    .b    = left});
        free((char*)c.key.p);
        free((char*)c.id.p);
        buf_free(&c.bytes);
    }
}

/**
 * Tell whether other threads may change files here at any time.
 * @return (bool)
 */
bool far_dbs_threads(void) { return dbs.workers; }

/**
 * Get the files of a storage key, for a worker that is about to begin.
 * @param key (Str)
 * @return (void)
 */
void far_dbs_fetch(Str key) {
    Buf ids = {0};
    if (!key.n || str_eq(key, S("null")) || key.n > KEY_MOST ||
        !pthread_equal(pthread_self(), dbs.main))
        return;
    dbs.workers = true;
    web_idb_ids(key, &ids);
    for (size_t at = 0; at + ID_LONG <= ids.n; at += ID_LONG) {
        const Str id = str_sub(buf_str(&ids), at, at + ID_LONG);
        Buf name = {0}, *b = xcalloc(1, sizeof *b);
        ask_file(key, id, b);
        pthread_mutex_lock(&dbs.mu);
        Buf* old = map_get(&dbs.copies, name_of(key, id, &name));
        if (old)
            buf_free(old);
        free(old);
        map_set(&dbs.copies, buf_str(&name), b);
        pthread_mutex_unlock(&dbs.mu);
        buf_free(&name);
    }
    buf_free(&ids);
}

/**
 * Have the databases of this process kept by the browser.
 * @return (void)
 */
void far_dbs_install(void) {
    static const WebDbFiles files = {.read          = f_read,
                                     .write         = f_write,
                                     .drop          = f_drop,
                                     .list          = f_list,
                                     .before_thread = far_dbs_fetch};
    dbs.main                      = pthread_self();
    web_idb_elsewhere(&files);
}
