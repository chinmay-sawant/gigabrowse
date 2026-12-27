#include "idb.h"

typedef struct Look {
    OpenReq q;
    Buf origin;
    Db* db;
} Look;

/**
 * Tell whether a site has a database of this name. The lock is held.
 * @param dir (Str)
 * @param origin (Str)
 * @param name (Str)
 * @return (bool)
 */
static bool is_there(Str dir, Str origin, Str name) {
    DbInfos l = {0};
    bool is   = false;
    idb_list(dir, origin, &l);
    for (size_t i = 0; i < l.n; i++) {
        is |= str_eq(l.p[i].name, name);
        free((char*)l.p[i].name.p);
    }
    vec_free(&l);
    return is;
}

/**
 * Connect to a database that is there. Takes the lock, which look_end gives back.
 * @param w (Web*)
 * @param name (Str)
 * @param out (Look*)
 * @return (bool) false: there is none, or somebody changes it right now; look_end is due anyway
 */
static bool look_begin(Web* w, Str name, Look* out) {
    *out = (Look){0};
    idb_lock();
    const Str dir = web_profile_dir(w);
    if (!idb_origin(w, &out->origin) || !is_there(dir, buf_str(&out->origin), name))
        return false;
    out->db = idb_db(dir, buf_str(&out->origin), name);
    if (out->db->queue.n)
        return false;
    out->q.w  = w;
    out->q.id = idb_id();
    out->q.in = web_inbox_ref(web_inbox(w));
    idb_open(out->db, &out->q);
    return out->q.conn != NULL;
}

/**
 * End a connection.
 * @param l (Look*)
 * @return (void)
 */
static void look_end(Look* l) {
    if (l->q.conn) {
        idb_conn_close(l->q.conn);
        idb_conn_free(l->q.conn);
    }
    if (l->q.in)
        web_inbox_unref(l->q.in);
    buf_free(&l->origin);
    idb_unlock();
}

/**
 * Write the path of keys as a tool shows it.
 * @param k (const KeyPath*)
 * @param out (Buf*)
 * @return (Str)
 */
static Str path_text(const KeyPath* k, Buf* out) {
    out->n = 0;
    for (size_t i = 0; k->set && i < k->p.n; i++) {
        if (i)
            buf_puts(out, S(", "));
        buf_puts(out, k->p.p[i]);
    }
    return buf_str(out);
}

/**
 * List the databases of a site, or what is in one of them.
 * @param w (Web*)
 * @param name (const Str*) NULL: list the databases
 * @param fn (void (*)(void* ud, const WebDbPart* p))
 * @param ud (void*)
 * @return (void)
 */
void web_look_dbs(Web* w, const Str* name, void (*fn)(void* ud, const WebDbPart* p), void* ud) {
    Buf b = {0};
    if (!name) {
        DbInfos l = {0};
        idb_lock();
        if (idb_origin(w, &b))
            idb_list(web_profile_dir(w), buf_str(&b), &l);
        idb_unlock();
        for (size_t i = 0; i < l.n; i++) {
            fn(ud, &(WebDbPart){.name = l.p[i].name, .version = l.p[i].version});
            free((char*)l.p[i].name.p);
        }
        vec_free(&l);
        buf_free(&b);
        return;
    }
    Look l;
    if (look_begin(w, *name, &l))
        for (size_t i = 0; i < l.db->stores.n; i++) {
            const Store* s = l.db->stores.p[i];
            WebDbPart p    = {.name    = *name,
                              .version = l.db->version,
                              .store   = s->name,
                              .path    = path_text(&s->kp, &b),
                              .count   = s->t.count,
                              .counts  = s->autoinc};
            fn(ud, &p);
            for (size_t k = 0; k < s->ix.n; k++) {
                const Index* x = s->ix.p[k];
                p.index        = x->name;
                p.path         = path_text(&x->kp, &b);
                p.count        = x->t.count;
                p.unique       = x->unique;
                p.multi        = x->multi;
                fn(ud, &p);
            }
        }
    look_end(&l);
    buf_free(&b);
}

/**
 * Find the n-th entry of a tree.
 * @param t (const Tree*)
 * @param n (u64)
 * @return (Pos)
 */
static Pos nth(const Tree* t, u64 n) {
    Pos p = {0, 0};
    while (p.c < t->c.n && n >= t->c.p[p.c]->n)
        n -= t->c.p[p.c++]->n;
    p.i = p.c < t->c.n ? (u32)n : 0;
    return p;
}

typedef struct Copy {
    Buf key, id, value;
    bool has;
} Copy;

/**
 * Show the records of a store or an index. They are copied first: nothing may be made for scripts
 * while the lock is held.
 * @param w (Web*) entered
 * @param of (const WebDbPart*) its name and store, and index unless that is empty
 * @param skip (u64)
 * @param most (u32)
 * @param fn (void (*)(void* ud, const WebDbRow* r)) must not run scripts
 * @param ud (void*)
 * @return (i64) how many there are, -1: it is not there, or somebody changes it right now
 */
i64 web_look_rows(Web* w, const WebDbPart* of, u64 skip, u32 most,
                  void (*fn)(void* ud, const WebDbRow* r), void* ud) {
    Look l;
    i64 all        = -1;
    VEC(Copy) got  = {0};
    const bool ok  = look_begin(w, of->name, &l);
    Store* s       = ok ? idb_store_find(l.db, of->store) : NULL;
    const Index* x = s && of->index.n ? idb_index_find(s, of->index) : NULL;
    const Tree* t  = x ? &x->t : s && !of->index.n ? &s->t : NULL;
    if (t) {
        Pos p = nth(t, skip);
        all   = (i64)t->count;
        for (Ent* e; most-- && (e = tree_at(t, p)); p = tree_next(t, p)) {
            const Str pk   = x ? str_n(e->b + e->split, e->kn - e->split) : ent_key(e);
            const Ent* rec = x ? tree_get(&s->t, pk) : e;
            Copy c         = {.has = rec != NULL};
            buf_puts(&c.key, x ? str_n(e->b, e->split) : pk);
            buf_puts(&c.id, pk);
            if (rec)
                buf_puts(&c.value, ent_val(rec));
            vec_push(&got, c);
        }
    }
    look_end(&l);
    for (size_t i = 0; i < got.n; i++) {
        Copy* c    = &got.p[i];
        WebDbRow r = {.key     = idb_key_js(w, buf_str(&c->key)),
                      .primary = idb_key_js(w, buf_str(&c->id)),
                      .value   = c->has ? web_value_load(w, buf_str(&c->value)) : JS_UNDEFINED,
                      .id      = buf_str(&c->id)};
        if (js_is_exception(r.value)) {
            js_take_exception(w->cx);
            r.value = JS_UNDEFINED;
        }
        fn(ud, &r);
        buf_free(&c->key);
        buf_free(&c->id);
        buf_free(&c->value);
    }
    vec_free(&got);
    return all;
}

/**
 * Delete one record of a store, or all.
 * @param l (Look*)
 * @param s (Store*)
 * @param id (const Str*) NULL: all
 * @return (const char*) why not, or NULL
 */
static const char* drop_rows(Look* l, Store* s, const Str* id) {
    Tx* t = idb_tx_new(l->q.conn, TX_RW);
    vec_push(&t->scope, s);
    idb_tx_queue(t);
    if (!t->started) {
        idb_tx_abort(t);
        return "The page is working on this store. Try again";
    }
    Buf pk = {0}, tmp = {0};
    if (id)
        idb_drop_record(t, s, *id, &tmp);
    for (Ent* e; !id && (e = tree_at(&s->t, (Pos){0, 0}));) {
        pk.n = 0;
        buf_puts(&pk, ent_key(e));
        idb_drop_record(t, s, buf_str(&pk), &tmp);
    }
    buf_free(&pk);
    buf_free(&tmp);
    if (idb_tx_commit(t))
        return NULL;
    idb_tx_abort(t);
    return "The change could not be written";
}

/**
 * Delete a database, the records of a store, or one of them.
 * @param w (Web*)
 * @param name (Str)
 * @param store (const Str*) NULL: the whole database
 * @param id (const Str*) WebDbRow.id, or NULL
 * @return (const char*) why not, or NULL
 */
const char* web_drop_db(Web* w, Str name, const Str* store, const Str* id) {
    const char* why = "The database is not there, or the page is changing it";
    Look l;
    const bool ok = look_begin(w, name, &l);
    Store* s      = ok && store ? idb_store_find(l.db, *store) : NULL;
    if (s)
        why = drop_rows(&l, s, id);
    look_end(&l);
    if (ok && !store) {
        Buf o = {0};
        idb_lock();
        if (idb_origin(w, &o)) {
            OpenReq* q = xcalloc(1, sizeof *q);
            q->del     = true;
            Db* db     = idb_db(web_profile_dir(w), buf_str(&o), name);
            idb_open(db, q);
            why = NULL;
        }
        idb_unlock();
        buf_free(&o);
    }
    return why;
}
