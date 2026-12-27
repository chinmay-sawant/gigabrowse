#include "danger.h"
#include "os.h"
#include "popular.h"
#include <openssl/sha.h>
#include <pthread.h>
#include <stdio.h>

enum { FIRST = 1 << 16, SALT = 16, PATH_PARTS = 8, PASSES_MAX = 1000, MAGIC = 0x31474e44 };

#define TABLE_MAX (8u << 20)

typedef struct Head {
    u32 magic, n, kind, zero;
    u64 sum;
    f64 when;
    u8 salt[SALT];
} Head;

struct DangerTable {
    Head h;
    u32* first;
    u32* rest;
};

static struct {
    pthread_mutex_t lock;
    DangerTable* lists[DANGER_LISTS];
    char* files[DANGER_LISTS];
    Map passes[2];
    bool off;
    bool encrypted;
} g_danger = {.lock = PTHREAD_MUTEX_INITIALIZER};

/**
 * Return the first 48 bits of the salted hash of a key.
 * @param salt (const u8*)
 * @param key (Str) longer ones are cut
 * @return (u64)
 */
static u64 hash_key(const u8* salt, Str key) {
    u8 in[SALT + 2048], out[SHA256_DIGEST_LENGTH];
    size_t n = MIN(key.n, sizeof in - SALT);
    memcpy(in, salt, SALT);
    memcpy(in + SALT, key.p, n);
    SHA256(in, SALT + n, out);
    u64 h = 0;
    for (int i = 0; i < 6; i++)
        h = h << 8 | out[i];
    return h;
}

/**
 * Return the checksum of a table.
 * @param t (const DangerTable*)
 * @return (u64)
 */
static u64 checksum(const DangerTable* t) {
    u64 sum = 14695981039346656037ull;
    u8 head[sizeof(Head)];
    memcpy(head, &t->h, sizeof head);
    memset(head + offsetof(Head, sum), 0, sizeof t->h.sum);
    for (size_t i = 0; i < sizeof head; i++)
        sum = (sum ^ head[i]) * 1099511628211ull;
    for (size_t i = 0; i <= FIRST; i++)
        sum = (sum ^ t->first[i]) * 1099511628211ull;
    for (size_t i = 0; i < t->h.n; i++)
        sum = (sum ^ t->rest[i]) * 1099511628211ull;
    return sum;
}

/**
 * Order hashes, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_value(const void* a, const void* b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return (x > y) - (x < y);
}

/**
 * Make an empty table with room for n entries.
 * @param n (u32)
 * @return (DangerTable*)
 */
static DangerTable* table_new(u32 n) {
    DangerTable* t = xcalloc(1, sizeof *t);
    t->first       = xcalloc(FIRST + 1, sizeof *t->first);
    t->rest        = xcalloc(MAX(n, 1u), sizeof *t->rest);
    t->h.magic     = MAGIC;
    t->h.n         = n;
    return t;
}

/**
 * Free a table; NULL is allowed.
 * @param t (DangerTable*)
 * @return (void)
 */
void danger_free(DangerTable* t) {
    if (!t)
        return;
    free(t->first);
    free(t->rest);
    free(t);
}

/**
 * Return how many addresses a table knows.
 * @param t (const DangerTable*) or NULL
 * @return (size_t)
 */
size_t danger_count(const DangerTable* t) { return t ? t->h.n : 0; }

/**
 * Tell whether a table has a key.
 * @param t (const DangerTable*)
 * @param key (Str)
 * @return (bool)
 */
static bool table_has(const DangerTable* t, Str key) {
    u64 h  = hash_key(t->h.salt, key);
    u32 lo = t->first[h >> 32], hi = t->first[(h >> 32) + 1], want = (u32)h;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (t->rest[mid] == want)
            return true;
        if (t->rest[mid] < want)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

/**
 * Append the key of an address below its host: host, port and path, in small letters as the lists
 * are, without "www." and the slash at the end.
 * @param u (const Url*)
 * @param rest (Str) path and query, or a part of them
 * @param out (Buf*)
 * @return (void)
 */
static void page_key(const Url* u, Str rest, Buf* out) {
    Str host = u->host;
    if (str_starts(host, S("www.")))
        host = str_sub(host, 4, host.n);
    buf_puts(out, host);
    if (u->port >= 0)
        buf_printf(out, ":%d", u->port);
    while (rest.n && rest.p[rest.n - 1] == '/')
        rest.n--;
    for (size_t i = 0; i < rest.n; i++)
        buf_putc(out, (char)ch_lower(rest.p[i]));
}

/**
 * Return path and query of an address, as one piece.
 * @param u (const Url*)
 * @return (Str)
 */
static Str path_and_query(const Url* u) {
    size_t n = u->path.n + (u->has_query ? u->query.n + 1 : 0);
    return str_n(u->path.p, n);
}

/**
 * Tell whether a host is made of numbers.
 * @param host (Str)
 * @return (bool)
 */
static bool is_address(Str host) {
    size_t i = host.n;
    while (i && ch_digit(host.p[i - 1]))
        i--;
    return host.n && (host.p[0] == '[' || (i < host.n && (!i || host.p[i - 1] == '.')));
}

/**
 * Tell whether a whole host may be called bad. Not when it is one that many know, and not when it
 * is a suffix like github.io below which strangers have their sites.
 * @param host (Str)
 * @return (bool)
 */
static bool may_accuse(Str host) {
    if (is_address(host))
        return true;
    Str site = psl_registrable_domain(host);
    if (str_starts(host, S("www.")))
        host = str_sub(host, 4, host.n);
    return site.n && !known_site(site) && !popular(host);
}

typedef struct Keys {
    VEC(u64) v;
    u8 salt[SALT];
    size_t bad;
    Buf plain, key;
} Keys;

/**
 * Take in an entry of a list: a host, or an address without its scheme.
 * @param k (Keys*)
 * @param s (Str)
 * @return (void)
 */
static void take_entry(Keys* k, Str s) {
    Url u       = {0};
    k->plain.n  = 0;
    k->key.n    = 0;
    bool scheme = str_find(s, S("://")) > 0;
    buf_puts(&k->plain, scheme ? S("") : S("http://"));
    for (ptrdiff_t amp; (amp = str_find(s, S("&amp;"))) >= 0; s = str_sub(s, (size_t)amp + 5, s.n))
        buf_puts(&k->plain, str_sub(s, 0, (size_t)amp + 1));
    buf_puts(&k->plain, s);
    if (str_find_ch(s, ' ') >= 0 || !url_parse(buf_str(&k->plain), NULL, &u) ||
        !str_starts(u.scheme, S("http")) || (!is_address(u.host) && str_find_ch(u.host, '.') < 0)) {
        k->bad++;
        url_free(&u);
        return;
    }
    Str rest = path_and_query(&u);
    if (rest.n > 1)
        page_key(&u, rest, &k->key);
    else if (may_accuse(u.host))
        buf_puts(&k->key, u.host);
    if (k->key.n)
        vec_push(&k->v, hash_key(k->salt, buf_str(&k->key)));
    url_free(&u);
}

/**
 * Take in a line of a list: a host, an address, or a rule like ||host/path^$all; comments begin
 * with # or !.
 * @param k (Keys*)
 * @param s (Str)
 * @return (void)
 */
static void take_line(Keys* k, Str s) {
    s = str_trim(s);
    if (!s.n || s.p[0] == '#' || s.p[0] == '!' || s.p[0] == '[')
        return;
    if (str_starts(s, S("||"))) {
        size_t end = s.n;
        while (end > 2 && s.p[end - 1] != '^')
            end--;
        s = end > 2 ? str_sub(s, 2, end - 1) : S(" ");
    }
    take_entry(k, s);
}

/**
 * Make a table of the text of a list.
 * @param text (Str)
 * @param kind (DangerKind)
 * @param when (f64) wall_ms
 * @param bad (size_t*) the number of lines that make no sense
 * @param stop (const atomic_bool*) set by another thread to end this early; or NULL
 * @return (DangerTable*)
 */
DangerTable* danger_compile(Str text, DangerKind kind, f64 when, size_t* bad,
                            const atomic_bool* stop) {
    Keys k = {0};
    os_random(k.salt, SALT);
    while (text.n && k.v.n < TABLE_MAX && !(stop && atomic_load(stop))) {
        ptrdiff_t nl = str_find_ch(text, '\n');
        size_t end   = nl < 0 ? text.n : (size_t)nl;
        take_line(&k, str_sub(text, 0, end));
        text = str_sub(text, end + 1, text.n);
    }
    if (k.v.n)
        qsort(k.v.p, k.v.n, sizeof *k.v.p, by_value);
    size_t n = 0;
    for (size_t i = 0; i < k.v.n; i++)
        if (!i || k.v.p[i] != k.v.p[i - 1])
            k.v.p[n++] = k.v.p[i];
    DangerTable* t = table_new((u32)n);
    t->h.kind      = kind;
    t->h.when      = when;
    memcpy(t->h.salt, k.salt, SALT);
    for (size_t i = 0; i < n; i++) {
        t->rest[i] = (u32)k.v.p[i];
        t->first[(k.v.p[i] >> 32) + 1]++;
    }
    for (size_t i = 0; i < FIRST; i++)
        t->first[i + 1] += t->first[i];
    t->h.sum = checksum(t);
    *bad     = k.bad;
    vec_free(&k.v);
    buf_free(&k.plain);
    buf_free(&k.key);
    return t;
}

/**
 * Read a table; anything that is not exactly what danger_store wrote counts as none.
 * @param path (const char*)
 * @return (DangerTable*) or NULL
 */
DangerTable* danger_load(const char* path) {
    Head h;
    OsStat st;
    const size_t index = (FIRST + 1) * sizeof(u32);
    FILE* f            = fopen(path, "rb");
    if (!f)
        return NULL;
    DangerTable* t = NULL;
    if (os_stat_fd(fileno(f), &st) && fread(&h, sizeof h, 1, f) == 1 && h.magic == MAGIC &&
        h.n <= TABLE_MAX && h.kind <= DANGER_MIXED && h.when >= 0 && h.when < 1e15 &&
        st.size == sizeof h + index + h.n * sizeof(u32)) {
        t    = table_new(h.n);
        t->h = h;
        if (fread(t->first, index, 1, f) != 1 ||
            fread(t->rest, sizeof(u32), h.n, f) != (size_t)h.n || checksum(t) != h.sum) {
            danger_free(t);
            t = NULL;
        }
    }
    fclose(f);
    for (size_t i = 0; t && i <= FIRST; i++)
        if (t->first[i] > t->h.n) {
            danger_free(t);
            t = NULL;
        }
    return t;
}

/**
 * Write a table to a file, in place of the old one only when all of it is written.
 * @param t (const DangerTable*)
 * @param path (const char*)
 * @return (bool)
 */
bool danger_store(const DangerTable* t, const char* path) {
    Buf part = {0};
    buf_printf(&part, "%s.part", path);
    buf_putc(&part, 0);
    FILE* f = fopen(part.p, "wb");
    bool ok = f && fwrite(&t->h, sizeof t->h, 1, f) == 1 &&
              fwrite(t->first, sizeof(u32), FIRST + 1, f) == FIRST + 1 &&
              fwrite(t->rest, sizeof(u32), t->h.n, f) == t->h.n;
    if (f)
        ok &= !fclose(f);
    ok = ok && os_rename(part.p, path);
    if (f && !ok)
        os_remove(part.p);
    buf_free(&part);
    return ok;
}

/**
 * Find the part of an address that a table has: its host, a domain that is in, or the page.
 * @param t (const DangerTable*)
 * @param u (const Url*) http or https
 * @param key (Buf*) gets that part
 * @return (bool)
 */
bool danger_has(const DangerTable* t, const Url* u, Buf* key) {
    Str site = psl_registrable_domain(u->host);
    for (Str h = u->host; h.n >= MAX(site.n, 1);) {
        if (table_has(t, h)) {
            buf_puts(key, h);
            return true;
        }
        ptrdiff_t dot = site.n ? str_find_ch(h, '.') : -1;
        if (dot < 0)
            break;
        h = str_sub(h, (size_t)dot + 1, h.n);
    }
    Str rest   = path_and_query(u);
    size_t was = key->n;
    int parts  = 0;
    for (size_t i = 1; i <= rest.n && rest.n > 1 && parts < PATH_PARTS; i++) {
        bool end = i == rest.n || rest.p[i] == '/' || rest.p[i] == '?' || rest.p[i] == '&';
        if (!end)
            continue;
        if (++parts == PATH_PARTS)
            i = rest.n;
        key->n = was;
        page_key(u, str_sub(rest, 0, i), key);
        if (table_has(t, str_sub(buf_str(key), was, key->n)))
            return true;
    }
    key->n = was;
    return false;
}

/**
 * Return a list, read now if it was not needed before. With the lock held.
 * @param list (int)
 * @return (const DangerTable*) or NULL
 */
static const DangerTable* list_at(int list) {
    char* path = g_danger.files[list];
    if (path)
        g_danger.lists[list] = danger_load(path);
    free(path);
    g_danger.files[list] = NULL;
    return g_danger.lists[list];
}

/**
 * Put a table in the place of a list.
 * @param list (int) below DANGER_LISTS
 * @param t (DangerTable*) handed over; or NULL
 * @return (void)
 */
void danger_use(int list, DangerTable* t) {
    pthread_mutex_lock(&g_danger.lock);
    DangerTable* old     = g_danger.lists[list];
    g_danger.lists[list] = t;
    free(g_danger.files[list]);
    g_danger.files[list] = NULL;
    pthread_mutex_unlock(&g_danger.lock);
    danger_free(old);
}

/**
 * Name the file of a list. It is read when an address is first checked.
 * @param list (int) below DANGER_LISTS
 * @param path (const char*)
 * @return (void)
 */
void danger_open(int list, const char* path) {
    danger_use(list, NULL);
    pthread_mutex_lock(&g_danger.lock);
    g_danger.files[list] = str_dupz(str_c(path));
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * Tell what is in a list.
 * @param list (int) below DANGER_LISTS
 * @param when (f64*) gets when its text came, 0 for none
 * @return (size_t) the number of addresses
 */
size_t danger_size(int list, f64* when) {
    pthread_mutex_lock(&g_danger.lock);
    const DangerTable* t = list_at(list);
    size_t n             = t ? t->h.n : 0;
    *when                = t ? t->h.when : 0;
    pthread_mutex_unlock(&g_danger.lock);
    return n;
}

/**
 * Turn all warnings on or off.
 * @param on (bool)
 * @return (void)
 */
void danger_switch(bool on) {
    pthread_mutex_lock(&g_danger.lock);
    g_danger.off = !on;
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * Ask before a page opens without encryption, or no longer.
 * @param on (bool)
 * @return (void)
 */
void danger_only_encrypted(bool on) {
    pthread_mutex_lock(&g_danger.lock);
    g_danger.encrypted = on;
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * Add something to what is passed, or take it away.
 * @param m (Map*)
 * @param key (Str)
 * @param on (bool)
 * @return (void)
 */
static void pass(Map* m, Str key, bool on) {
    pthread_mutex_lock(&g_danger.lock);
    if (!on)
        map_del(m, key);
    else if (m->n < PASSES_MAX)
        map_set(m, key, (void*)1);
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * No longer warn of something, until the browser is closed, or warn again.
 * @param key (Str) what of an address is on a list, or "lookalike " and a domain
 * @param on (bool)
 * @return (void)
 */
void danger_pass(Str key, bool on) { pass(&g_danger.passes[0], key, on); }

/**
 * Do the same for private windows only.
 * @param key (Str)
 * @param on (bool)
 * @return (void)
 */
void danger_pass_private(Str key, bool on) { pass(&g_danger.passes[1], key, on); }

/**
 * Forget what was passed in private windows.
 * @return (void)
 */
void danger_forget_private(void) {
    pthread_mutex_lock(&g_danger.lock);
    map_free(&g_danger.passes[1]);
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * Forget the lists and what was passed.
 * @return (void)
 */
void danger_forget(void) {
    for (int i = 0; i < DANGER_LISTS; i++)
        danger_use(i, NULL);
    danger_forget_private();
    pthread_mutex_lock(&g_danger.lock);
    map_free(&g_danger.passes[0]);
    g_danger.off = g_danger.encrypted = false;
    pthread_mutex_unlock(&g_danger.lock);
}

/**
 * Tell what is wrong with an address, with the lock held.
 * @param u (const Url*)
 * @param top (bool) it is for the document of a tab, whose address people read
 * @param passes (const Map*)
 * @param why (Buf*) empty; left with anything when nothing is wrong
 * @return (bool)
 */
static bool accuse(const Url* u, bool top, const Map* passes, Buf* why) {
    static const char* const names[] = {"phishing ", "malware ", "threat "};
    for (int i = 0; i < DANGER_LISTS; i++) {
        const DangerTable* t = list_at(i);
        if (!t)
            continue;
        why->n = 0;
        buf_puts(why, str_c(names[t->h.kind]));
        size_t key = why->n;
        if (danger_has(t, u, why) && !map_has(passes, str_sub(buf_str(why), key, why->n)))
            return true;
    }
    const char* meant = top ? lookalike(u->host) : NULL;
    if (!meant)
        return false;
    why->n = 0;
    buf_printf(why, "lookalike " STR_FMT, STR_ARG(psl_registrable_domain(u->host)));
    if (map_has(passes, buf_str(why)))
        return false;
    buf_printf(why, " %s", meant);
    return true;
}

/**
 * Tell whether an address leads out of the user's own network without encryption, with the lock
 * held.
 * @param u (const Url*)
 * @param passes (const Map*)
 * @param why (Buf*) gets "plain" and the host
 * @return (bool)
 */
static bool unencrypted(const Url* u, const Map* passes, Buf* why) {
    if (!str_eq(u->scheme, S("http")) || host_is_inside(u->host))
        return false;
    why->n = 0;
    buf_printf(why, "plain " STR_FMT, STR_ARG(u->host));
    return !map_has(passes, buf_str(why));
}

/**
 * Check an address before it is asked for.
 * @param url (Str)
 * @param top (bool)
 * @param passes (const Map*) read with the lock held
 * @param why (Buf*) empty; gets what is wrong
 * @return (bool) true: do not go there
 */
static bool check(Str url, bool top, const Map* passes, Buf* why) {
    Url u = {0};
    if (!url_parse(url, NULL, &u))
        return false;
    if (str_ends(u.host, S(".")))
        u.host.n--;
    pthread_mutex_lock(&g_danger.lock);
    bool bad = (!g_danger.off && accuse(&u, top, passes, why)) ||
               (g_danger.encrypted && top && unencrypted(&u, passes, why));
    pthread_mutex_unlock(&g_danger.lock);
    if (!bad)
        why->n = 0;
    url_free(&u);
    return bad;
}

/**
 * Check an address before an ordinary window asks for it.
 * @param url (Str)
 * @param top (bool)
 * @param why (Buf*) empty; gets what is wrong
 * @return (bool) true: do not go there
 */
bool danger_guard(Str url, bool top, Buf* why) { return check(url, top, &g_danger.passes[0], why); }

/**
 * Check an address before a private window asks for it.
 * @param url (Str)
 * @param top (bool)
 * @param why (Buf*) empty; gets what is wrong
 * @return (bool) true: do not go there
 */
bool danger_guard_private(Str url, bool top, Buf* why) {
    return check(url, top, &g_danger.passes[1], why);
}
