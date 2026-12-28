#include "cachedisk.h"
#include "os.h"
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>

static const char MAGIC[] = "CBCACHE1";

enum { MAGIC_N = 8, START = 12, HEAD_MAX = 4 << 20, FILES_MAX = 100000 };

static const WebCacheFiles* away;

/**
 * Have another process keep the files from now on.
 * @param f (const WebCacheFiles*)
 * @return (void)
 */
void web_cache_elsewhere(const WebCacheFiles* f) { away = f; }

/**
 * Tell whether another process has the files.
 * @return (bool)
 */
bool cache_is_away(void) { return away != NULL; }

/**
 * Tell whether the caches of a key may have files.
 * @param dir (Str) of the profile
 * @param key (Str)
 * @return (bool)
 */
bool cache_may_keep(Str dir, Str key) { return away ? away->may(key) : web_idb_may_keep(dir, key); }

/**
 * Take the path of a file that another process has apart.
 * @param path (const char*) the key, a line feed, and the number
 * @param key (Str*)
 * @return (u64) the number
 */
static u64 away_id(const char* path, Str* key) {
    const char* at = strrchr(path, '\n');
    *key           = str_n(path, at ? (size_t)(at - path) : 0);
    return at ? strtoull(at + 1, NULL, 16) : 0;
}

/**
 * Delete a file.
 * @param path (const char*)
 * @return (void)
 */
void cache_remove(const char* path) {
    Str key;
    if (!away)
        os_remove(path);
    else {
        const u64 id = away_id(path, &key);
        away->write(key, id, S(""));
    }
}

/**
 * Append a string with its length.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void cache_put_str(Buf* b, Str s) {
    u32 n = (u32)s.n;
    buf_put(b, &n, 4);
    buf_puts(b, s);
}

/**
 * Take n bytes; zeros when there are fewer left.
 * @param r (CacheIn*)
 * @param out (void*)
 * @param n (size_t)
 * @return (void)
 */
void cache_take(CacheIn* r, void* out, size_t n) {
    memset(out, 0, n);
    r->bad |= r->s.n < n;
    if (r->bad)
        return;
    memcpy(out, r->s.p, n);
    r->s = str_sub(r->s, n, r->s.n);
}

/**
 * Take a string with its length.
 * @param r (CacheIn*)
 * @return (Str) borrowed
 */
Str cache_take_str(CacheIn* r) {
    u32 n;
    cache_take(r, &n, 4);
    r->bad |= r->s.n < n;
    if (r->bad)
        return S("");
    Str s = str_sub(r->s, 0, n);
    r->s  = str_sub(r->s, n, r->s.n);
    return s;
}

/**
 * Return a malloc'd copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str own(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Free a record, and its file.
 * @param r (CacheRec*)
 * @return (void)
 */
void cache_rec_free(CacheRec* r) {
    if (r->path)
        cache_remove(r->path);
    free(r->path);
    free((char*)r->method.p);
    free((char*)r->url.p);
    free((char*)r->text.p);
    free((char*)r->resp_url.p);
    headers_free(&r->req);
    headers_free(&r->resp);
    buf_free(&r->body);
    free(r);
}

/**
 * Append the NUL-terminated path of what is kept for a key.
 * @param dir (Str) of the profile
 * @param place (const char*) folder in it
 * @param key (Str)
 * @param out (Buf*)
 * @return (void)
 */
void cache_folder(Str dir, const char* place, Str key, Buf* out) {
    u8 h[SHA256_DIGEST_LENGTH];
    SHA256((const u8*)key.p, key.n, h);
    buf_printf(out, STR_FMT "/%s/", STR_ARG(dir), place);
    for (int i = 0; i < 16; i++)
        buf_printf(out, "%02x", h[i]);
    buf_putc(out, 0);
}

/**
 * Append headers with their number.
 * @param b (Buf*)
 * @param h (const Headers*)
 * @return (void)
 */
static void put_headers(Buf* b, const Headers* h) {
    u32 n = (u32)h->n;
    buf_put(b, &n, 4);
    for (size_t i = 0; i < h->n; i++) {
        cache_put_str(b, h->p[i].name);
        cache_put_str(b, h->p[i].value);
    }
}

/**
 * Take headers with their number.
 * @param r (CacheIn*)
 * @param h (Headers*)
 * @return (void)
 */
static void take_headers(CacheIn* r, Headers* h) {
    u32 n;
    cache_take(r, &n, 4);
    for (u32 i = 0; i < n && !r->bad; i++) {
        Str name = cache_take_str(r), value = cache_take_str(r);
        if (!r->bad)
            headers_add(h, name, value);
    }
}

/**
 * Write a file under another name first; false when it could not be done.
 * @param path (const char*)
 * @param head (Str)
 * @param body (Str)
 * @return (bool)
 */
bool cache_write_file(const char* path, Str head, Str body) {
    Buf tmp = {0};
    buf_printf(&tmp, "%s.tmp", path);
    buf_putc(&tmp, 0);
    os_remove(tmp.p);
    const int fd = os_open(tmp.p, OS_WRITE | OS_CREATE | OS_NEW | OS_NOFOLLOW);
    bool ok      = fd >= 0 && os_write(fd, head.p, head.n) && os_write(fd, body.p, body.n);
    if (fd >= 0)
        ok = os_close(fd) && ok;
    ok = ok && os_rename(tmp.p, path);
    if (!ok && fd >= 0)
        os_remove(tmp.p);
    buf_free(&tmp);
    return ok;
}

/**
 * Make the folder of a storage key and note the key in it, if that is not there.
 * @param folder (const char*)
 * @param key (Str)
 * @return (bool)
 */
static bool make_folder(const char* folder, Str key) {
    Buf p = {0};
    buf_printf(&p, "%s/key", folder);
    buf_putc(&p, 0);
    bool ok = os_exists(p.p);
    if (!ok) {
        char* cut          = str_dupz(str_c(folder));
        *strrchr(cut, '/') = 0;
        os_make_dir(cut);
        os_make_dir(folder);
        ok = cache_write_file(p.p, key, S(""));
        free(cut);
    }
    buf_free(&p);
    return ok;
}

/**
 * Write a cache, r being NULL, or a record of one.
 * @param folder (const char*)
 * @param key (Str)
 * @param id (u64) not used in this folder before
 * @param shelf (Str) name of the cache
 * @param r (const CacheRec*) or NULL
 * @return (char*) the path, malloc'd; NULL when it could not be written
 */
char* cache_write(const char* folder, Str key, u64 id, Str shelf, const CacheRec* r) {
    static const CacheRec none;
    const CacheRec* x = r ? r : &none;
    u8 flags[4]       = {r != NULL, x->type, x->redirected, x->has_body};
    i32 status        = x->status;
    u64 body          = x->body.n;
    Buf b = {0}, path = {0};
    buf_put(&b, MAGIC, MAGIC_N);
    buf_put(&b, "\0\0\0\0", 4);
    buf_put(&b, flags, 4);
    buf_put(&b, &x->place, 8);
    buf_put(&b, &body, 8);
    buf_put(&b, &status, 4);
    cache_put_str(&b, shelf);
    cache_put_str(&b, x->method);
    cache_put_str(&b, x->url);
    cache_put_str(&b, x->text);
    cache_put_str(&b, x->resp_url);
    put_headers(&b, &x->req);
    put_headers(&b, &x->resp);
    u32 head = (u32)(b.n - START);
    memcpy(b.p + MAGIC_N, &head, 4);
    if (away)
        buf_printf(&path, STR_FMT "\n%016llx", STR_ARG(key), (unsigned long long)id);
    else
        buf_printf(&path, "%s/%016llx", folder, (unsigned long long)id);
    buf_putc(&path, 0);
    bool ok = b.n - START <= HEAD_MAX;
    if (ok && away) {
        buf_puts(&b, buf_str(&x->body));
        ok = away->write(key, id, buf_str(&b));
    } else if (ok)
        ok = make_folder(folder, key) && cache_write_file(path.p, buf_str(&b), buf_str(&x->body));
    buf_free(&b);
    if (ok)
        return path.p;
    buf_free(&path);
    return NULL;
}

/**
 * Read the head of a file and check that all of it is there.
 * @param path (const char*)
 * @param out (Buf*) gets what follows START
 * @param body (u64*) length of the body
 * @return (int) a descriptor at the body, or -1
 */
static int open_file(const char* path, Buf* out, u64* body) {
    char start[START];
    u32 n = 0;
    OsStat st;
    int fd  = os_open(path, OS_READ | OS_NOFOLLOW);
    bool ok = fd >= 0 && os_stat_fd(fd, &st) && st.file && os_read(fd, start, START) == START &&
              !memcmp(start, MAGIC, MAGIC_N);
    if (ok)
        memcpy(&n, start + MAGIC_N, 4);
    ok = ok && n >= 24 && n <= HEAD_MAX;
    if (ok) {
        buf_reserve(out, n);
        ok     = os_read(fd, out->p, n) == (ptrdiff_t)n;
        out->n = ok ? n : 0;
    }
    if (ok) {
        memcpy(body, out->p + 12, 8);
        ok = st.size == START + (u64)n + *body;
    }
    if (ok)
        return fd;
    if (fd >= 0)
        os_close(fd);
    return -1;
}

/**
 * Take in the head of a file.
 * @param b (Buf*) freed
 * @param path (const char*)
 * @param f (CacheFile*) gets everything but id
 * @return (bool) false: it is damaged
 */
static bool take_head(Buf* b, const char* path, CacheFile* f) {
    u64 body    = 0;
    CacheRec* r = xcalloc(1, sizeof *r);
    CacheIn in  = {buf_str(b), false};
    u8 flags[4];
    i32 status;
    cache_take(&in, flags, 4);
    cache_take(&in, &r->place, 8);
    cache_take(&in, &body, 8);
    cache_take(&in, &status, 4);
    f->shelf      = own(cache_take_str(&in));
    r->refs       = 1;
    r->type       = flags[1];
    r->redirected = flags[2];
    r->has_body   = flags[3];
    r->status     = status;
    r->method     = own(cache_take_str(&in));
    r->url        = own(cache_take_str(&in));
    r->text       = own(cache_take_str(&in));
    r->resp_url   = own(cache_take_str(&in));
    take_headers(&in, &r->req);
    take_headers(&in, &r->resp);
    r->size = (size_t)body + r->url.n + 512;
    f->rec  = r;
    if (!in.bad && (r->url.n > 0) == flags[0] && r->type <= WE_ResponseType_opaqueredirect) {
        r->path = str_dupz(str_c(path));
        buf_free(b);
        return true;
    }
    cache_rec_free(r);
    free((char*)f->shelf.p);
    buf_free(b);
    return false;
}

/**
 * Take in what a file says, but for the body.
 * @param path (const char*)
 * @param f (CacheFile*) gets everything but id
 * @return (bool) false when it is damaged
 */
static bool read_file(const char* path, CacheFile* f) {
    Buf b    = {0};
    u64 body = 0;
    int fd   = open_file(path, &b, &body);
    if (fd < 0) {
        buf_free(&b);
        return false;
    }
    os_close(fd);
    return take_head(&b, path, f);
}

/**
 * Order files by number.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_id(const void* a, const void* b) {
    const u64 x = ((const CacheFile*)a)->id, y = ((const CacheFile*)b)->id;
    return x < y ? -1 : x > y;
}

/**
 * Read what the files of a key say that another process has.
 * @param key (Str)
 * @param out (CacheFiles*)
 * @return (void)
 */
static void scan_away(Str key, CacheFiles* out) {
    Buf all = {0};
    away->scan(key, &all);
    CacheIn in = {buf_str(&all), false};
    while (in.s.n && out->n < FILES_MAX) {
        CacheFile f = {0};
        Buf b = {0}, path = {0};
        cache_take(&in, &f.id, 8);
        buf_puts(&b, cache_take_str(&in));
        if (in.bad)
            break;
        buf_printf(&path, STR_FMT "\n%016llx", STR_ARG(key), (unsigned long long)f.id);
        buf_putc(&path, 0);
        if (take_head(&b, path.p, &f))
            vec_push(out, f);
        buf_free(&path);
    }
    buf_free(&all);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_id);
}

/**
 * Read all of a folder, without the bodies, in the order in which it was written; what is damaged
 * is deleted.
 * @param folder (const char*)
 * @param key (Str) its storage key
 * @param out (CacheFiles*) of records to free with cache_rec_free, which deletes the file
 * @return (void)
 */
void cache_scan(const char* folder, Str key, CacheFiles* out) {
    if (away) {
        scan_away(key, out);
        return;
    }
    OsDir* d = os_dir_open(folder);
    for (const char* e; out->n < FILES_MAX && (e = os_dir_next(d));) {
        if (e[0] == '.' || !strcmp(e, "key"))
            continue;
        Buf p = {0};
        buf_printf(&p, "%s/%s", folder, e);
        buf_putc(&p, 0);
        char* end;
        CacheFile f = {.id = strtoull(e, &end, 16)};
        if (*end || strlen(e) != 16 || !read_file(p.p, &f))
            os_remove(p.p);
        else
            vec_push(out, f);
        buf_free(&p);
    }
    os_dir_close(d);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_id);
}

/**
 * Append the body of a record, from its file if it has one; false when that is gone or damaged.
 * @param r (const CacheRec*)
 * @param out (Buf*)
 * @return (bool)
 */
bool cache_body(const CacheRec* r, Buf* out) {
    if (!r->path) {
        buf_puts(out, buf_str(&r->body));
        return true;
    }
    if (away) {
        Str key;
        const u64 id = away_id(r->path, &key);
        return away->read(key, id, out);
    }
    Buf head = {0};
    u64 left = 0;
    int fd   = open_file(r->path, &head, &left);
    buf_free(&head);
    if (fd < 0)
        return false;
    buf_reserve(out, (size_t)left);
    for (ptrdiff_t n;
         left && (n = os_read(fd, out->p + out->n, (size_t)MIN(left, 1u << 30))) > 0;) {
        out->n += (size_t)n;
        left -= (u64)n;
    }
    os_close(fd);
    return !left;
}

/**
 * Add up the files of a folder, and delete them and it with drop.
 * @param folder (const char*)
 * @param drop (bool)
 * @return (u64) bytes
 */
static u64 folder_size(const char* folder, bool drop) {
    u64 sum  = 0;
    OsDir* d = os_dir_open(folder);
    for (const char* e; (e = os_dir_next(d));) {
        OsStat st;
        Buf p = {0};
        buf_printf(&p, "%s/%s", folder, e);
        buf_putc(&p, 0);
        if (strcmp(e, "key") && os_stat(p.p, &st))
            sum += st.size;
        if (drop)
            os_remove(p.p);
        buf_free(&p);
    }
    os_dir_close(d);
    if (drop)
        os_remove_dir(folder);
    return sum;
}

/**
 * Add up the files of a site, or of every site when it is empty; drop deletes them too. Any thread
 * may ask, but drop only with the lock of the caches held.
 * @param dir (Str) of the profile
 * @param site (Str)
 * @param drop (bool)
 * @return (u64) bytes
 */
u64 cache_files_site(Str dir, Str site, bool drop) {
    u64 sum = 0;
    Buf all = {0};
    buf_printf(&all, STR_FMT "/caches", STR_ARG(dir));
    buf_putc(&all, 0);
    OsDir* d = os_dir_open(all.p);
    for (const char* e; (e = os_dir_next(d));) {
        if (e[0] == '.')
            continue;
        Buf p = {0}, key = {0};
        buf_printf(&p, "%s/%s", all.p, e);
        size_t n = p.n;
        buf_puts(&p, S("/key"));
        buf_putc(&p, 0);
        bool named = file_read(p.p, &key);
        p.p[n]     = 0;
        if (!site.n || (named && net_key_of_site(buf_str(&key), site)))
            sum += folder_size(p.p, drop);
        buf_free(&key);
        buf_free(&p);
    }
    os_dir_close(d);
    buf_free(&all);
    return sum;
}

/**
 * Append the path of a file, or of the folder of a key.
 * @param dir (Str) of the profile
 * @param key (Str)
 * @param id (u64) 0: the folder
 * @param out (Buf*) gets a NUL
 * @return (void)
 */
static void path_for(Str dir, Str key, u64 id, Buf* out) {
    cache_folder(dir, "caches", key, out);
    if (!id)
        return;
    out->n--;
    buf_printf(out, "/%016llx", (unsigned long long)id);
    buf_putc(out, 0);
}

/**
 * Append what the files of a key say: the number of each, and its head with its length.
 * @param dir (Str)
 * @param key (Str)
 * @param out (Buf*)
 * @return (bool) true
 */
bool web_cache_heads(Str dir, Str key, Buf* out) {
    Buf folder = {0};
    path_for(dir, key, 0, &folder);
    OsDir* d = os_dir_open(folder.p);
    int n    = 0;
    for (const char* e; n < FILES_MAX && (e = os_dir_next(d));) {
        char* end;
        const u64 id = strtoull(e, &end, 16);
        Buf p = {0}, head = {0};
        u64 body = 0;
        if (*end || strlen(e) != 16)
            continue;
        path_for(dir, key, id, &p);
        const int fd = open_file(p.p, &head, &body);
        if (fd >= 0) {
            os_close(fd);
            buf_put(out, &id, 8);
            cache_put_str(out, buf_str(&head));
            n++;
        } else
            os_remove(p.p);
        buf_free(&p);
        buf_free(&head);
    }
    os_dir_close(d);
    buf_free(&folder);
    return true;
}

/**
 * Append the body of a response.
 * @param dir (Str)
 * @param key (Str)
 * @param id (u64)
 * @param out (Buf*)
 * @return (bool)
 */
bool web_cache_file(Str dir, Str key, u64 id, Buf* out) {
    Buf p = {0};
    path_for(dir, key, MAX(id, 1), &p);
    const bool ok = cache_body(&(CacheRec){.path = p.p}, out);
    buf_free(&p);
    return ok;
}

/**
 * Tell whether a key may have files.
 * @param dir (Str)
 * @param key (Str)
 * @return (bool)
 */
bool web_cache_may(Str dir, Str key) { return web_idb_may_keep(dir, key); }

/**
 * Write a file, or delete it.
 * @param dir (Str)
 * @param key (Str)
 * @param id (u64)
 * @param bytes (Str) all of it; empty: it goes
 * @return (bool)
 */
bool web_cache_put(Str dir, Str key, u64 id, Str bytes) {
    Buf p = {0}, folder = {0};
    path_for(dir, key, MAX(id, 1), &p);
    path_for(dir, key, 0, &folder);
    bool ok = true;
    if (!bytes.n)
        os_remove(p.p);
    else
        ok = bytes.n > START && !memcmp(bytes.p, MAGIC, MAGIC_N) && make_folder(folder.p, key) &&
             cache_write_file(p.p, bytes, S(""));
    buf_free(&p);
    buf_free(&folder);
    return ok;
}
