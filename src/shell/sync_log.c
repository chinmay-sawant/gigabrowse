#include "sync.h"
#include <math.h>
#include <stdio.h>

#define RECORDS_MAX 200000
#define KEY_MAX 80
#define VALUE_MAX (1u << 20)

enum { R_DEAD = 1, R_AWAY = 2, R_HERE = 4 };

/**
 * Return the record of a key.
 * @param l (const SyncLog*)
 * @param key (const char*)
 * @return (SyncRec*) or NULL
 */
SyncRec* sync_find(const SyncLog* l, const char* key) { return map_get(&l->ix, str_c(key)); }

/**
 * Free a record, overwriting its value, which may be a password.
 * @param r (SyncRec*)
 * @return (void)
 */
static void rec_free(SyncRec* r) {
    secret_free(&r->val);
    free(r->key);
    free(r);
}

/**
 * Append an empty record.
 * @param l (SyncLog*)
 * @param key (const char*)
 * @return (SyncRec*)
 */
static SyncRec* rec_new(SyncLog* l, const char* key) {
    SyncRec* r = xcalloc(1, sizeof *r);
    r->key     = str_dupz(str_c(key));
    map_set(&l->ix, str_c(key), r);
    vec_push(&l->recs, r);
    return r;
}

/**
 * Free all records.
 * @param l (SyncLog*) is empty afterwards
 * @return (void)
 */
void sync_free(SyncLog* l) {
    for (size_t i = 0; i < l->recs.n; i++)
        rec_free(l->recs.p[i]);
    vec_free(&l->recs);
    map_free(&l->ix);
    *l = (SyncLog){0};
}

/**
 * Take a record away without telling the other devices.
 * @param l (SyncLog*)
 * @param i (size_t) its index; the last record takes its place
 * @return (void)
 */
void sync_forget(SyncLog* l, size_t i) {
    SyncRec* r = l->recs.p[i];
    map_del(&l->ix, str_c(r->key));
    l->recs.p[i] = vec_last(&l->recs);
    l->recs.n--;
    rec_free(r);
    l->changed = true;
}

/**
 * Count one more change by this device.
 * @param l (SyncLog*)
 * @param r (SyncRec*)
 * @return (void)
 */
static void count_up(SyncLog* l, SyncRec* r) {
    int i = 0;
    while (i < r->ncounts && r->counts[i].dev != l->me)
        i++;
    if (i == SYNC_DEVICES) {
        i = 0;
        for (int k = 1; k < r->ncounts; k++)
            i = r->counts[k].n < r->counts[i].n ? k : i;
        r->counts[i] = (SyncCount){l->me, 0};
    } else if (i == r->ncounts)
        r->counts[r->ncounts++] = (SyncCount){l->me, 0};
    r->counts[i].n++;
    r->stamp   = l->settling ? r->stamp : MAX(floor(wall_ms()), r->stamp + 1);
    r->by      = l->me;
    l->changed = true;
}

/**
 * Note what something is now.
 * @param l (SyncLog*)
 * @param key (const char*)
 * @param val (Str)
 * @return (SyncRec*) NULL when it cannot be told to others
 */
SyncRec* sync_put(SyncLog* l, const char* key, Str val) {
    SyncRec* r = sync_find(l, key);
    if (r)
        r->here = true;
    if (r && r->away)
        return r;
    if (r && !r->dead && str_eq(buf_str(&r->val), val))
        return r;
    if (val.n > VALUE_MAX || (!r && l->recs.n >= RECORDS_MAX))
        return NULL;
    r        = r ? r : rec_new(l, key);
    r->here  = true;
    r->val.n = 0;
    buf_puts(&r->val, val);
    r->dead = false;
    count_up(l, r);
    return r;
}

/**
 * Note that something is not here any more. If it never was, it was not deleted: there was no room
 * for it, or this version cannot show it.
 * @param l (SyncLog*)
 * @param r (SyncRec*)
 * @return (void)
 */
void sync_kill(SyncLog* l, SyncRec* r) {
    if (r->dead || r->away || !r->here)
        return;
    r->here = false;
    if (l->waking && r->key[0] != 'h') {
        r->away = true;
        return;
    }
    r->dead = true;
    if (r->key[0] == 'h' || r->key[0] == 'p')
        buf_free(&r->val);
    count_up(l, r);
}

/**
 * Split a value into its fields.
 * @param r (const SyncRec*)
 * @param hold (Buf*) gets a copy with the fields in it; to be freed after use
 * @param f (Str*)
 * @param max (int)
 * @return (int) how many there are; the rest of f is empty
 */
int sync_fields(const SyncRec* r, Buf* hold, Str* f, int max) {
    size_t pos = 0;
    for (int i = 0; i < max; i++)
        f[i] = S("");
    hold->n = 0;
    buf_reserve(hold, r->val.n + 1);
    buf_puts(hold, buf_str(&r->val));
    return next_rec(hold, &pos, f, max);
}

/**
 * Append fields as a value.
 * @param out (Buf*)
 * @param n (int)
 * @param f (const Str*)
 * @return (void)
 */
void sync_value(Buf* out, int n, const Str* f) {
    put_rec(out, n, f);
    out->n--;
}

/**
 * Return how often a device has changed a record.
 * @param r (const SyncRec*)
 * @param dev (u64)
 * @return (u32)
 */
static u32 count_of(const SyncRec* r, u64 dev) {
    for (int i = 0; i < r->ncounts; i++)
        if (r->counts[i].dev == dev)
            return r->counts[i].n;
    return 0;
}

/**
 * Tell whether a version has all changes that another one has.
 * @param a (const SyncRec*)
 * @param b (const SyncRec*)
 * @return (bool)
 */
static bool covers(const SyncRec* a, const SyncRec* b) {
    for (int i = 0; i < b->ncounts; i++)
        if (count_of(a, b->counts[i].dev) < b->counts[i].n)
            return false;
    return true;
}

/**
 * Tell whether a version made apart from another one goes before it, on all devices alike.
 * @param a (const SyncRec*)
 * @param b (const SyncRec*)
 * @return (bool)
 */
static bool before(const SyncRec* a, const SyncRec* b) {
    if (a->dead != b->dead && a->key[0] != 'h')
        return b->dead;
    if (a->stamp != b->stamp)
        return a->stamp > b->stamp;
    if (a->by != b->by)
        return a->by > b->by;
    return str_cmp(buf_str(&a->val), buf_str(&b->val)) > 0;
}

/**
 * Make one text of two notes, unless one has the other in it.
 * @param a (Str)
 * @param b (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void join_notes(Str a, Str b, Buf* out) {
    buf_puts(out, str_find(b, a) >= 0 ? b : a);
    if (b.n && a.n && str_find(a, b) < 0 && str_find(b, a) < 0) {
        buf_putc(out, '\n');
        buf_puts(out, b);
    }
}

enum { L_ORIGIN, L_USER, L_PASS, L_NOTE, L_OLD, L_MADE, L_USED, L_CHANGED, L_CODE, L_FIELDS };

/**
 * Make one login of two. Nobody can tell which password the site takes, so both stay: the one
 * changed last, and the other as the previous one, or in the note when that place is taken.
 * @param win (SyncRec*) gets it
 * @param lose (const SyncRec*)
 * @return (void)
 */
static void meet_logins(SyncRec* win, const SyncRec* lose) {
    Buf ha = {0}, hb = {0}, note = {0}, out = {0};
    Str a[L_FIELDS], b[L_FIELDS];
    sync_fields(win, &ha, a, L_FIELDS);
    sync_fields(lose, &hb, b, L_FIELDS);
    if (to_num(b[L_CHANGED]) > to_num(a[L_CHANGED]))
        for (int i = L_PASS; i < L_FIELDS; i++) {
            Str t = a[i];
            a[i]  = b[i];
            b[i]  = t;
        }
    join_notes(a[L_NOTE], b[L_NOTE], &note);
    const Str others[] = {b[L_PASS], b[L_OLD]};
    for (size_t i = 0; i < ARRAY_LEN(others); i++) {
        Str p = others[i];
        if (!p.n || str_eq(p, a[L_PASS]) || str_eq(p, a[L_OLD]) || str_find(buf_str(&note), p) >= 0)
            continue;
        if (!a[L_OLD].n)
            a[L_OLD] = p;
        else if (i == 0)
            buf_printf(&note, "%sPassword on another device: " STR_FMT, note.n ? "\n" : "",
                       STR_ARG(p));
    }
    if (!a[L_CODE].n)
        a[L_CODE] = b[L_CODE];
    a[L_NOTE] = buf_str(&note);
    a[L_USED] = to_num(b[L_USED]) > to_num(a[L_USED]) ? b[L_USED] : a[L_USED];
    sync_value(&out, L_FIELDS, a);
    if (out.n <= VALUE_MAX) {
        secret_free(&win->val);
        win->val = out;
    } else
        secret_free(&out);
    secret_free(&ha);
    secret_free(&hb);
    secret_free(&note);
}

/**
 * Keep the address of a bookmark that lost against another one of the same record: as a bookmark of
 * its own, beside it, which every device makes alike.
 * @param l (SyncLog*)
 * @param win (const SyncRec*)
 * @param lose (const SyncRec*)
 * @return (void)
 */
static void keep_address(SyncLog* l, const SyncRec* win, const SyncRec* lose) {
    Buf ha = {0}, hb = {0};
    Str a[SYNC_NODE_FIELDS], b[SYNC_NODE_FIELDS];
    sync_fields(win, &ha, a, SYNC_NODE_FIELDS);
    sync_fields(lose, &hb, b, SYNC_NODE_FIELDS);
    const bool pages = !str_eq(a[NODE_FOLDER], S("1")) && !str_eq(b[NODE_FOLDER], S("1"));
    if (pages && !str_eq(a[NODE_WHAT], b[NODE_WHAT]) && l->recs.n < RECORDS_MAX) {
        char key[32];
        sync_node_key(key, win->key[0], sync_hash(str_c(win->key), b[NODE_WHAT], 0));
        if (!sync_find(l, key)) {
            SyncRec* r = rec_new(l, key);
            buf_puts(&r->val, buf_str(&lose->val));
            r->stamp     = lose->stamp;
            r->by        = lose->by;
            r->away      = true;
            r->ncounts   = 1;
            r->counts[0] = (SyncCount){lose->by, 1};
        }
    }
    buf_free(&ha);
    buf_free(&hb);
}

/**
 * Make one version of two that were made apart.
 * @param l (SyncLog*)
 * @param r (SyncRec*) one of them, gets it
 * @param o (SyncRec*) the other
 * @return (void)
 */
static void meet(SyncLog* l, SyncRec* r, SyncRec* o) {
    SyncRec all = {0};
    for (int i = 0; i < r->ncounts; i++)
        all.counts[all.ncounts++] =
            (SyncCount){r->counts[i].dev, MAX(r->counts[i].n, count_of(o, r->counts[i].dev))};
    for (int i = 0; i < o->ncounts && all.ncounts < SYNC_DEVICES; i++)
        if (!count_of(r, o->counts[i].dev))
            all.counts[all.ncounts++] = o->counts[i];
    SyncRec *win = before(r, o) ? r : o, *lose = win == r ? o : r;
    const bool same = r->dead == o->dead && str_eq(buf_str(&r->val), buf_str(&o->val));
    if (!same && !win->dead && !lose->dead) {
        if (*r->key == 'p')
            meet_logins(win, lose);
        else if (*r->key == 'b' || *r->key == 't')
            keep_address(l, win, lose);
    }
    if (win == o) {
        Buf v  = r->val;
        r->val = o->val;
        o->val = v;
    }
    r->away |= !same;
    r->dead    = win->dead;
    r->by      = win->by;
    r->stamp   = MAX(r->stamp, o->stamp);
    r->ncounts = all.ncounts;
    memcpy(r->counts, all.counts, sizeof all.counts);
}

/**
 * Take over a version from another device.
 * @param l (SyncLog*)
 * @param o (SyncRec*) its value may be taken
 * @return (void)
 */
static void take(SyncLog* l, SyncRec* o) {
    SyncRec* r = sync_find(l, o->key);
    if (!r) {
        if (l->recs.n >= RECORDS_MAX)
            return;
        r       = rec_new(l, o->key);
        r->away = !o->dead;
    } else if (covers(r, o)) {
        const bool twins =
            covers(o, r) && (r->dead != o->dead || !str_eq(buf_str(&r->val), buf_str(&o->val)));
        if (!twins || !before(o, r))
            return;
        r->away = true;
    } else if (!covers(o, r)) {
        meet(l, r, o);
        l->changed = true;
        return;
    } else
        r->away |= r->dead != o->dead || !str_eq(buf_str(&r->val), buf_str(&o->val));
    secret_free(&r->val);
    r->val     = o->val;
    o->val     = (Buf){0};
    r->dead    = o->dead;
    r->by      = o->by;
    r->stamp   = o->stamp;
    r->ncounts = o->ncounts;
    memcpy(r->counts, o->counts, sizeof r->counts);
    l->changed = true;
}

/**
 * Append a number.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int) bytes
 * @return (void)
 */
static void put_int(Buf* b, u64 v, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(v >> (8 * i)));
}

/**
 * Take a number.
 * @param s (Str*) moves on, or becomes a null string at its end
 * @param n (int)
 * @return (u64)
 */
static u64 get_int(Str* s, int n) {
    u64 v = 0;
    if (!s->p || s->n < (size_t)n) {
        *s = (Str){0};
        return 0;
    }
    for (int i = 0; i < n; i++)
        v |= (u64)(u8)s->p[i] << (8 * i);
    *s = str_n(s->p + n, s->n - (size_t)n);
    return v;
}

/**
 * Take a text.
 * @param s (Str*) as in get_int
 * @param n (u64)
 * @return (Str)
 */
static Str get_text(Str* s, u64 n) {
    if (!s->p || s->n < n) {
        *s = (Str){0};
        return S("");
    }
    Str t = str_n(s->p, (size_t)n);
    *s    = str_n(s->p + n, s->n - (size_t)n);
    return t;
}

/**
 * Append all records.
 * @param l (const SyncLog*)
 * @param own (bool) for a file of this device, which also says what the profile lacks
 * @param out (Buf*)
 * @return (void)
 */
void sync_write(const SyncLog* l, bool own, Buf* out) {
    put_int(out, l->recs.n, 4);
    for (size_t i = 0; i < l->recs.n; i++) {
        const SyncRec* r = l->recs.p[i];
        const size_t n   = strlen(r->key);
        put_int(out,
                (r->dead ? R_DEAD : 0) | (own && r->away ? R_AWAY : 0) |
                    (own && r->here ? R_HERE : 0),
                1);
        put_int(out, n, 1);
        buf_put(out, r->key, n);
        put_int(out, (u64)MAX(r->stamp, 0), 8);
        put_int(out, r->by, 8);
        put_int(out, r->ncounts, 1);
        for (int k = 0; k < r->ncounts; k++) {
            put_int(out, r->counts[k].dev, 8);
            put_int(out, r->counts[k].n, 4);
        }
        put_int(out, r->val.n, 4);
        buf_puts(out, buf_str(&r->val));
    }
}

/**
 * Take one record out of bytes.
 * @param s (Str*) as in get_int
 * @param flags (u64*)
 * @param key (char*) KEY_MAX + 1 bytes
 * @param r (SyncRec*) empty; its value is a copy
 * @return (bool)
 */
static bool rec_read(Str* s, u64* flags, char* key, SyncRec* r) {
    *flags = get_int(s, 1);
    u64 n  = get_int(s, 1);
    Str k  = get_text(s, n);
    if (!s->p || n < 2 || n > KEY_MAX || memchr(k.p, 0, n))
        return false;
    memcpy(key, k.p, n);
    key[n]          = 0;
    r->key          = key;
    const u64 stamp = get_int(s, 8);
    r->stamp        = (f64)MIN(stamp, 1ull << 52);
    r->by           = get_int(s, 8);
    n               = get_int(s, 1);
    r->dead         = *flags & R_DEAD;
    if (n > SYNC_DEVICES)
        return false;
    r->ncounts = (u8)n;
    for (u64 i = 0; i < n; i++) {
        r->counts[i].dev = get_int(s, 8);
        r->counts[i].n   = (u32)get_int(s, 4);
        for (u64 k = 0; k < i; k++)
            if (r->counts[k].dev == r->counts[i].dev)
                return false;
    }
    n     = get_int(s, 4);
    Str v = n <= VALUE_MAX ? get_text(s, n) : S("");
    if (!s->p || n > VALUE_MAX)
        return false;
    buf_puts(&r->val, v);
    return true;
}

/**
 * Merge records.
 * @param l (SyncLog*)
 * @param data (Str) as sync_write has made it
 * @param own (bool) it was made with that; l has to be empty
 * @return (bool) false when it is damaged; then nothing of it was taken
 */
bool sync_read(SyncLog* l, Str data, bool own) {
    for (int go = 0; go < 2; go++) {
        Str s = data;
        u64 n = get_int(&s, 4);
        if (!s.p || n > RECORDS_MAX)
            return false;
        for (u64 i = 0; i < n; i++) {
            char key[KEY_MAX + 1];
            u64 flags;
            SyncRec r = {0};
            bool ok   = rec_read(&s, &flags, key, &r);
            if (ok && go) {
                take(l, &r);
                if (own) {
                    SyncRec* mine = sync_find(l, key);
                    mine->away    = flags & R_AWAY;
                    mine->here    = flags & R_HERE;
                }
            }
            secret_free(&r.val);
            if (!ok)
                return false;
        }
        if (s.n)
            return false;
    }
    l->changed &= !own;
    return true;
}
