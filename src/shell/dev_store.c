#include "dev.h"
#include <stdio.h>
#include <stdlib.h>

enum { PAGE_ROWS = 50, PAGE_ROWS_MAX = 200 };

#define ANSWER_MAX_BYTES ((size_t)16 << 20)

static VEC(int) g_changed;

typedef struct Work {
    DevCall* c;
    Page* p;
    Web* w;
    int ctx, n;
    Buf* out;
} Work;

/**
 * WebWatch.kept: remember it, as a page may store something a thousand times in a row.
 * @param tab (int)
 * @return (void)
 */
void dev_store_changed(int tab) {
    if (!dev_wants(tab, DEV_STORE))
        return;
    for (size_t i = 0; i < g_changed.n; i++)
        if (g_changed.p[i] == tab)
            return;
    vec_push(&g_changed, tab);
}

/**
 * Tell tools which tabs have stored something.
 * @return (void)
 */
void dev_store_turn(void) {
    while (g_changed.n)
        dev_emit(vec_pop(&g_changed), DEV_STORE, "DOMStorage.storageChanged", S("{}"));
    vec_free(&g_changed);
}

/**
 * Append the storage key of a document, without the number of its browser.
 * @param w (Web*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_key(Web* w, Buf* out) {
    Buf b = {0};
    web_storage_key(w, &b);
    Str key = buf_str(&b);
    net_key_serial(&key);
    buf_puts(out, key);
    buf_free(&b);
}

/**
 * Find the first document with a storage key, or an origin, in a page and its frames.
 * @param p (Page*)
 * @param key (Str)
 * @return (Page*) or NULL
 */
static Page* with_key(Page* p, Str key) {
    Buf b = {0};
    if (page_web(p))
        put_key(page_web(p), &b);
    const bool is = b.n && str_eq(buf_str(&b), key);
    buf_free(&b);
    if (is)
        return p;
    for (int i = 0; i < page_nframes(p); i++) {
        Page* f = with_key(page_frame(p, i), key);
        if (f)
            return f;
    }
    return NULL;
}

/**
 * Do a call in the realm of the document that it names by its frame or its storage key.
 * @param c (DevCall*) fails when there is none
 * @param frame (Str) or empty
 * @param fn (void (*)(Web* w, JSContext* cx, void* ud)) gets a Work
 * @return (void)
 */
static void work_in(DevCall* c, Str frame, void (*fn)(Web* w, JSContext* cx, void* ud)) {
    const Json* id = json_get(c->p, "storageId");
    const Json* of = id ? id : c->p;
    Str key        = json_text(of, "storageKey");
    if (!key.n)
        key = json_text(of, "securityOrigin");
    if (str_ends(key, S("/")))
        key.n--;
    Page* p = frame.n || !key.n ? dev_frame(c->t, frame) : with_key(c->t->page, key);
    Web* w  = p ? page_web(p) : NULL;
    if (!w) {
        dev_fail(c, "Frame tree node for given storage not found");
        return;
    }
    Work k = {.c = c, .p = p, .w = w, .ctx = dev_ctx(p, NULL)->id, .out = &c->out};
    DEV_PG(page_call_in(p, w, fn, &k));
}

/**
 * Append the documents of a tab that have stores of their own.
 * @param t (const Tab*)
 * @param p (Page*)
 * @param out (Buf*)
 * @param n (int*) how many there are already
 * @return (void)
 */
static void put_sites(const Tab* t, Page* p, Buf* out, int* n) {
    Web* w  = page_web(p);
    Buf key = {0}, frame = {0}, url = {0};
    if (w)
        put_key(w, &key);
    if (key.n && !str_eq(buf_str(&key), S("null")) && with_key(t->page, buf_str(&key)) == p) {
        dev_frame_id(p, &frame);
        dev_url(p, &url);
        dev_put(out, "%r{'frameId':%s,'storageKey':%s,'origin':%s,'url':%s}",
                (*n)++ ? S(",") : S(""), buf_str(&frame), buf_str(&key), page_origin(p),
                buf_str(&url));
    }
    Buf* const all[] = {&key, &frame, &url};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        buf_free(all[i]);
    for (int i = 0; i < page_nframes(p); i++)
        put_sites(t, page_frame(p, i), out, n);
}

/**
 * DOMStorage.getSites: the documents of the page whose stores are apart, the page itself first.
 * @param c (DevCall*)
 * @return (void)
 */
static void get_sites(DevCall* c) {
    int n = 0;
    buf_puts(&c->out, S("{\"sites\":["));
    put_sites(c->t, c->t->page, &c->out, &n);
    buf_puts(&c->out, S("]}"));
}

/**
 * DOMStorage.enable: tools hear when something was stored, here or by the other domains.
 * @param c (DevCall*)
 * @return (void)
 */
static void enable(DevCall* c) { c->s->on |= DEV_STORE; }

/**
 * DOMStorage.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void disable(DevCall* c) { c->s->on &= ~(u32)DEV_STORE; }

/**
 * Tell whether a call is about sessionStorage.
 * @param c (const DevCall*)
 * @return (bool)
 */
static bool of_session(const DevCall* c) {
    const Json* id = json_get(c->p, "storageId");
    return !json_true(id ? id : c->p, "isLocalStorage");
}

/**
 * Append an item.
 * @param ud (void*) Work
 * @param key (Str)
 * @param value (Str)
 * @return (void)
 */
static void put_item(void* ud, Str key, Str value) {
    Work* k = ud;
    if (k->out->n < ANSWER_MAX_BYTES)
        dev_put(k->out, "%r[%s,%s]", k->n++ ? S(",") : S(""), key, value);
}

/**
 * DOMStorage.getDOMStorageItems.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void items_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    UNUSED(cx);
    buf_puts(k->out, S("{\"entries\":["));
    if (!web_look_area(w, of_session(k->c), put_item, k))
        dev_fail(k->c, "This document may not store anything");
    buf_puts(k->out, S("]}"));
}

/**
 * DOMStorage.setDOMStorageItem.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void set_in(Web* w, JSContext* cx, void* ud) {
    const Work* k   = ud;
    const Str value = json_text(k->c->p, "value");
    UNUSED(cx);
    if (!web_change_area(w, of_session(k->c), json_text(k->c->p, "key"), &value))
        dev_fail(k->c, "There is no room for this");
}

/**
 * DOMStorage.removeDOMStorageItem.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void remove_in(Web* w, JSContext* cx, void* ud) {
    const Work* k = ud;
    UNUSED(cx);
    web_change_area(w, of_session(k->c), json_text(k->c->p, "key"), NULL);
}

/**
 * DOMStorage.clear.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void clear_in(Web* w, JSContext* cx, void* ud) {
    UNUSED(cx);
    web_clear_area(w, of_session(((const Work*)ud)->c));
}

/**
 * Append the name of a database.
 * @param ud (void*) Work
 * @param p (const WebDbPart*)
 * @return (void)
 */
static void put_db(void* ud, const WebDbPart* p) {
    Work* k = ud;
    dev_put(k->out, "%r%s", k->n++ ? S(",") : S(""), p->name);
}

/**
 * IndexedDB.requestDatabaseNames.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void dbs_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    UNUSED(cx);
    buf_puts(k->out, S("{\"databaseNames\":["));
    web_look_dbs(w, NULL, put_db, k);
    buf_puts(k->out, S("]}"));
}

/**
 * Append the path of keys.
 * @param path (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_path(Str path, Buf* out) {
    if (path.n)
        dev_put(out, "'keyPath':{'type':'string','string':%s}", path);
    else
        dev_put(out, "'keyPath':{'type':'null'}");
}

/**
 * Append a store, or an index of the store before it.
 * @param ud (void*) Work
 * @param p (const WebDbPart*)
 * @return (void)
 */
static void put_part(void* ud, const WebDbPart* p) {
    Work* k      = ud;
    const bool x = p->index.p != NULL;
    if (!x && k->n)
        buf_puts(k->out, S("]},"));
    if (!x) {
        if (!k->n)
            dev_put(k->out, "'version':%f,'objectStores':[", (f64)p->version);
        dev_put(k->out, "{'name':%s,'autoIncrement':%b,'count':%f,", p->store, p->counts,
                (f64)p->count);
        put_path(p->path, k->out);
        buf_puts(k->out, S(",\"indexes\":["));
        k->n = 1;
        return;
    }
    dev_put(k->out, "%r{'name':%s,'unique':%b,'multiEntry':%b,", k->n++ > 1 ? S(",") : S(""),
            p->index, p->unique, p->multi);
    put_path(p->path, k->out);
    buf_putc(k->out, '}');
}

/**
 * IndexedDB.requestDatabase.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void db_in(Web* w, JSContext* cx, void* ud) {
    Work* k        = ud;
    const Str name = json_text(k->c->p, "databaseName");
    UNUSED(cx);
    dev_put(k->out, "{'databaseWithObjectStores':{'name':%s,", name);
    web_look_dbs(w, &name, put_part, k);
    if (k->n)
        buf_puts(k->out, S("]}]}}"));
    else
        buf_puts(k->out, S("\"objectStores\":[]}}"));
}

/**
 * Append a record.
 * @param ud (void*) Work
 * @param r (const WebDbRow*)
 * @return (void)
 */
static void put_row(void* ud, const WebDbRow* r) {
    Work* k       = ud;
    JSContext* cx = web_context(k->w);
    DevShape how  = {.preview = true, .group = S("store")};
    if (k->out->n > ANSWER_MAX_BYTES)
        return;
    buf_puts(k->out, k->n++ ? S(",{\"key\":") : S("{\"key\":"));
    dev_remote(cx, k->ctx, r->key, &how, k->out);
    buf_puts(k->out, S(",\"primaryKey\":"));
    dev_remote(cx, k->ctx, r->primary, &how, k->out);
    buf_puts(k->out, S(",\"value\":"));
    dev_remote(cx, k->ctx, r->value, &how, k->out);
    buf_puts(k->out, S(",\"id\":\""));
    base64_put(r->id, k->out);
    buf_puts(k->out, S("\"}"));
}

/**
 * Return which rows a call wants.
 * @param c (const DevCall*)
 * @param skip (u64*)
 * @return (u32) how many
 */
static u32 rows_of(const DevCall* c, u64* skip) {
    *skip = (u64)CLAMP(json_num(c->p, "skipCount", 0), 0, 1e15);
    return (u32)CLAMP(json_num(c->p, "pageSize", PAGE_ROWS), 1, PAGE_ROWS_MAX);
}

/**
 * IndexedDB.requestData.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void data_in(Web* w, JSContext* cx, void* ud) {
    Work* k            = ud;
    const Json* p      = k->c->p;
    const WebDbPart of = {.name  = json_text(p, "databaseName"),
                          .store = json_text(p, "objectStoreName"),
                          .index = json_text(p, "indexName")};
    u64 skip;
    const u32 most = rows_of(k->c, &skip);
    UNUSED(cx);
    dev_release(k->ctx, "store", 0);
    buf_puts(k->out, S("{\"objectStoreDataEntries\":["));
    const i64 all = web_look_rows(w, &of, skip, most, put_row, k);
    dev_put(k->out, "],'hasMore':%b,'total':%f}", all > (i64)skip + k->n, (f64)MAX(all, 0));
    if (all < 0)
        dev_fail(k->c, "The store is not there, or the page is changing its database");
}

/**
 * IndexedDB.deleteDatabase, clearObjectStore and deleteObjectStoreEntries.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void drop_in(Web* w, JSContext* cx, void* ud) {
    const Work* k    = ud;
    const Json* p    = k->c->p;
    const Str store  = json_text(p, "objectStoreName");
    const bool all   = str_eq(k->c->method, S("IndexedDB.deleteDatabase"));
    const bool row   = str_eq(k->c->method, S("IndexedDB.deleteObjectStoreEntries"));
    const Json* one  = row ? json_get(p, "id") : NULL;
    Buf raw          = {0};
    const char* fail = NULL;
    UNUSED(cx);
    if (row && (!one || !base64_decode_forgiving(one->text, &raw)))
        fail = "Records are deleted one by one, by the id that requestData gave";
    const Str id = buf_str(&raw);
    if (!fail)
        fail = web_drop_db(w, json_text(p, "databaseName"), all ? NULL : &store, one ? &id : NULL);
    if (fail)
        dev_fail(k->c, "%s", fail);
    buf_free(&raw);
}

/**
 * Split the id of a cache: that of its frame, a colon, its name.
 * @param c (const DevCall*)
 * @param frame (Str*)
 * @return (Str) the name
 */
static Str cache_of(const DevCall* c, Str* frame) {
    const Str id       = json_text(c->p, "cacheId");
    const ptrdiff_t at = str_find_ch(id, ':');
    *frame             = at < 0 ? S("") : str_sub(id, 0, (size_t)at);
    return at < 0 ? id : str_sub(id, (size_t)at + 1, id.n);
}

/**
 * Append a cache.
 * @param ud (void*) Work
 * @param r (const WebCacheRow*)
 * @return (void)
 */
static void put_cache(void* ud, const WebCacheRow* r) {
    Work* k = ud;
    Buf id = {0}, key = {0};
    dev_frame_id(k->p, &id);
    buf_putc(&id, ':');
    buf_puts(&id, r->cache);
    put_key(k->w, &key);
    dev_put(k->out,
            "%r{'cacheId':%s,'securityOrigin':%s,'storageKey':%s,'cacheName':%s,'count':%f}",
            k->n++ ? S(",") : S(""), buf_str(&id), page_origin(k->p), buf_str(&key), r->cache,
            (f64)r->size);
    buf_free(&id);
    buf_free(&key);
}

/**
 * CacheStorage.requestCacheNames.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void caches_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    UNUSED(cx);
    buf_puts(k->out, S("{\"caches\":["));
    web_look_caches(w, NULL, 0, 0, put_cache, k);
    buf_puts(k->out, S("]}"));
}

/**
 * Append a response in a cache.
 * @param ud (void*) Work
 * @param r (const WebCacheRow*)
 * @return (void)
 */
static void put_cached(void* ud, const WebCacheRow* r) {
    Work* k = ud;
    dev_put(k->out,
            "%r{'id':'%f','requestURL':%s,'requestMethod':%s,'requestHeaders':[],"
            "'responseTime':0,'responseStatus':%d,'responseStatusText':'','responseType':'basic',"
            "'size':%f,'responseHeaders':[",
            k->n++ ? S(",") : S(""), (f64)r->id, r->url, r->method, r->status, (f64)r->size);
    for (size_t i = 0; i < r->headers->n; i++)
        dev_put(k->out, "%r{'name':%s,'value':%s}", i ? S(",") : S(""), r->headers->p[i].name,
                r->headers->p[i].value);
    buf_puts(k->out, S("]}"));
}

/**
 * CacheStorage.requestEntries.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void cached_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    Str frame;
    const Str name = cache_of(k->c, &frame);
    u64 skip;
    const u32 most = rows_of(k->c, &skip);
    UNUSED(cx);
    buf_puts(k->out, S("{\"cacheDataEntries\":["));
    web_look_caches(w, &name, skip, most, put_cached, k);
    dev_put(k->out, "],'returnCount':%d}", k->n);
}

typedef struct Sought {
    Str url;
    u64 id;
    bool found;
} Sought;

/**
 * Note the number of the response that was asked for with an address.
 * @param ud (void*) Sought
 * @param r (const WebCacheRow*)
 * @return (void)
 */
static void seek_url(void* ud, const WebCacheRow* r) {
    Sought* s = ud;
    if (!s->found && str_eq(r->url, s->url)) {
        s->found = true;
        s->id    = r->id;
    }
}

/**
 * Return the number of the response that a call names, by its id or its address.
 * @param k (const Work*)
 * @param name (Str) of the cache
 * @param url (const char*) the member with the address
 * @param id (u64*)
 * @return (bool) false when there is none, and the call fails
 */
static bool cached_id(const Work* k, Str name, const char* url, u64* id) {
    const Str given = json_text(k->c->p, "id");
    Sought s        = {.url = json_text(k->c->p, url)};
    char z[24];
    if (given.n) {
        snprintf(z, sizeof z, STR_FMT, (int)MIN(given.n, 20), given.p);
        s.id    = strtoull(z, NULL, 10);
        s.found = true;
    } else
        web_look_caches(k->w, &name, 0, UINT32_MAX, seek_url, &s);
    *id = s.id;
    if (!s.found)
        dev_fail(k->c, "The cache has no such response");
    return s.found;
}

/**
 * CacheStorage.requestCachedResponse.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void response_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    Str frame;
    const Str name = cache_of(k->c, &frame);
    Buf b          = {0};
    u64 id;
    UNUSED(cx);
    if (!cached_id(k, name, "requestURL", &id))
        return;
    if (!web_look_cached(w, name, id, &b))
        dev_fail(k->c, "The response is not there any more");
    else if (b.n > ANSWER_MAX_BYTES)
        dev_fail(k->c, "The response is too large to be shown");
    buf_puts(k->out, S("{\"response\":{\"body\":\""));
    if (!k->c->err.n)
        base64_put(buf_str(&b), k->out);
    buf_puts(k->out, S("\"}}"));
    buf_free(&b);
}

/**
 * CacheStorage.deleteCache.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void drop_cache_in(Web* w, JSContext* cx, void* ud) {
    Str frame;
    UNUSED(cx);
    web_drop_cached(w, cache_of(((const Work*)ud)->c, &frame), NULL);
}

/**
 * CacheStorage.deleteEntry.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void drop_cached_in(Web* w, JSContext* cx, void* ud) {
    const Work* k = ud;
    Str frame;
    const Str name = cache_of(k->c, &frame);
    u64 id;
    UNUSED(cx);
    if (cached_id(k, name, "request", &id))
        web_drop_cached(w, name, &id);
}

/**
 * Append a registration.
 * @param ud (void*) Work
 * @param r (const WebSwRow*)
 * @return (void)
 */
static void put_worker(void* ud, const WebSwRow* r) {
    Work* k = ud;
    dev_put(k->out,
            "%r{'registrationId':'%f','scopeURL':%s,'scriptURL':%s,'installing':%z,'waiting':%z,"
            "'active':%z,'running':%b,'fetches':%b}",
            k->n++ ? S(",") : S(""), (f64)r->id, r->scope, r->url,
            r->installing ? r->installing : "", r->waiting ? r->waiting : "",
            r->active ? r->active : "", r->runs, r->fetches);
}

/**
 * ServiceWorker.getRegistrations.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void workers_in(Web* w, JSContext* cx, void* ud) {
    Work* k = ud;
    UNUSED(cx);
    buf_puts(k->out, S("{\"registrations\":["));
    web_look_workers(w, put_worker, k);
    buf_puts(k->out, S("]}"));
}

typedef struct Scope {
    Str scope;
    u64 id;
} Scope;

/**
 * Note the number of the registration with a scope.
 * @param ud (void*) Scope
 * @param r (const WebSwRow*)
 * @return (void)
 */
static void seek_scope(void* ud, const WebSwRow* r) {
    Scope* s = ud;
    if (str_eq(r->scope, s->scope))
        s->id = r->id;
}

/**
 * Change the registration that a call names by its scope.
 * @param w (Web*)
 * @param c (DevCall*)
 * @param what (WebSwWish)
 * @return (void)
 */
static void change(Web* w, DevCall* c, WebSwWish what) {
    Scope s = {.scope = json_text(c->p, "scopeURL")};
    web_look_workers(w, seek_scope, &s);
    if (!s.id || !web_change_worker(w, s.id, what))
        dev_fail(c, "There is no service worker with this scope");
}

/**
 * ServiceWorker.updateRegistration.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void update_in(Web* w, JSContext* cx, void* ud) {
    UNUSED(cx);
    change(w, ((const Work*)ud)->c, WEB_SW_UPDATE);
}

/**
 * ServiceWorker.unregister.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void unregister_in(Web* w, JSContext* cx, void* ud) {
    UNUSED(cx);
    change(w, ((const Work*)ud)->c, WEB_SW_REMOVE);
}

/**
 * ServiceWorker.stopWorker: it starts again with the next event.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void stop_in(Web* w, JSContext* cx, void* ud) {
    UNUSED(cx);
    change(w, ((const Work*)ud)->c, WEB_SW_STOP);
}

/**
 * ServiceWorker.skipWaiting.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Work
 * @return (void)
 */
static void skip_in(Web* w, JSContext* cx, void* ud) {
    UNUSED(cx);
    change(w, ((const Work*)ud)->c, WEB_SW_SKIP);
}

static const struct {
    const char* name;
    void (*fn)(Web* w, JSContext* cx, void* ud);
} g_works[] = {{"DOMStorage.getDOMStorageItems", items_in},
               {"DOMStorage.setDOMStorageItem", set_in},
               {"DOMStorage.removeDOMStorageItem", remove_in},
               {"DOMStorage.clear", clear_in},
               {"IndexedDB.requestDatabaseNames", dbs_in},
               {"IndexedDB.requestDatabase", db_in},
               {"IndexedDB.requestData", data_in},
               {"IndexedDB.deleteDatabase", drop_in},
               {"IndexedDB.clearObjectStore", drop_in},
               {"IndexedDB.deleteObjectStoreEntries", drop_in},
               {"CacheStorage.requestCacheNames", caches_in},
               {"CacheStorage.requestEntries", cached_in},
               {"CacheStorage.requestCachedResponse", response_in},
               {"CacheStorage.deleteCache", drop_cache_in},
               {"CacheStorage.deleteEntry", drop_cached_in},
               {"ServiceWorker.getRegistrations", workers_in},
               {"ServiceWorker.updateRegistration", update_in},
               {"ServiceWorker.unregister", unregister_in},
               {"ServiceWorker.stopWorker", stop_in},
               {"ServiceWorker.skipWaiting", skip_in}};

/**
 * Do one of the methods above.
 * @param c (DevCall*)
 * @return (void)
 */
static void run_work(DevCall* c) {
    Str frame = json_text(c->p, "frameId");
    if (json_get(c->p, "cacheId"))
        cache_of(c, &frame);
    for (size_t i = 0; i < ARRAY_LEN(g_works); i++)
        if (str_eq(c->method, str_c(g_works[i].name)))
            work_in(c, frame, g_works[i].fn);
}

/**
 * Do nothing: IndexedDB.enable and its like have nothing to switch.
 * @param c (DevCall*)
 * @return (void)
 */
static void nothing(DevCall* c) { UNUSED(c); }

const DevMethod dev_store_methods[] = {{"DOMStorage.enable", enable},
                                       {"DOMStorage.disable", disable},
                                       {"DOMStorage.getSites", get_sites},
                                       {"IndexedDB.enable", nothing},
                                       {"IndexedDB.disable", nothing},
                                       {"ServiceWorker.enable", nothing},
                                       {"ServiceWorker.disable", nothing},
                                       {"DOMStorage.getDOMStorageItems", run_work},
                                       {"DOMStorage.setDOMStorageItem", run_work},
                                       {"DOMStorage.removeDOMStorageItem", run_work},
                                       {"DOMStorage.clear", run_work},
                                       {"IndexedDB.requestDatabaseNames", run_work},
                                       {"IndexedDB.requestDatabase", run_work},
                                       {"IndexedDB.requestData", run_work},
                                       {"IndexedDB.deleteDatabase", run_work},
                                       {"IndexedDB.clearObjectStore", run_work},
                                       {"IndexedDB.deleteObjectStoreEntries", run_work},
                                       {"CacheStorage.requestCacheNames", run_work},
                                       {"CacheStorage.requestEntries", run_work},
                                       {"CacheStorage.requestCachedResponse", run_work},
                                       {"CacheStorage.deleteCache", run_work},
                                       {"CacheStorage.deleteEntry", run_work},
                                       {"ServiceWorker.getRegistrations", run_work},
                                       {"ServiceWorker.updateRegistration", run_work},
                                       {"ServiceWorker.unregister", run_work},
                                       {"ServiceWorker.stopWorker", run_work},
                                       {"ServiceWorker.skipWaiting", run_work},
                                       {0}};
