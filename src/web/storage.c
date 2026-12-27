#include "event.h"
#include <pthread.h>

#define QUOTA (5u << 20)

typedef struct Area {
    Str origin;
    Page* top;
    Map items;
    size_t units;
    Net* net;
    bool dirty, queued, gone, kept;
    VEC(Str) keys;
    bool sorted;
    struct Area* next;
} Area;

typedef struct Store {
    WebObj o;
    Area* area;
} Store;

/**
 * Return the size of an item in UTF-16 code units, the unit of the quota.
 * @param k (Str)
 * @param v (Str)
 * @return (size_t)
 */
static size_t item_units(Str k, Str v) { return utf8_to_utf16_len(k) + utf8_to_utf16_len(v); }

/**
 * Remove and free all items of the area.
 * @param a (Area*)
 * @return (void)
 */
static void drop_items(Area* a) {
    for (size_t i = 0; i < a->items.cap; i++)
        if (a->items.ents[i].used)
            free(a->items.ents[i].val);
    map_free(&a->items);
    a->keys.n = 0;
    a->sorted = false;
    a->units  = 0;
}

/**
 * Append the name that an area is stored under. Those of one tab are only stored where this
 * process does not have them for as long as the tab lives: see net_is_elsewhere.
 * @param a (const Area*)
 * @param out (Buf*)
 * @return (void)
 */
static void store_name(const Area* a, Buf* out) {
    if (a->top)
        buf_printf(out, "%u%c", page_serial(a->top), WEB_SESSION_MARK);
    buf_puts(out, a->origin);
}

/**
 * Write a changed area to its file; areas without one stay in memory.
 * @param a (Area*)
 * @return (void)
 */
static void flush(Area* a) {
    a->queued = false;
    if (!a->dirty || !a->net)
        return;
    if (!a->kept && !net_site_kept(a->net, a->origin))
        return;
    a->kept  = true;
    a->dirty = false;
    Buf name = {0};
    store_name(a, &name);
    store_save(a->net, buf_str(&name), &a->items);
    buf_free(&name);
}

/**
 * A page is about to let go of its realm: the network object may be gone right after.
 * @param w (Web*)
 * @return (void)
 */
void web_storage_flush(Web* w) {
    for (Area* a = w->rt->areas; a; a = a->next)
        if (a->dirty)
            flush(a);
}

/**
 * Free all storage areas of a runtime that ends.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_storage_rt_free(WebRT* rt) {
    for (Area *a = rt->areas, *next; a; a = next) {
        next = a->next;
        drop_items(a);
        vec_free(&a->keys);
        free((char*)a->origin.p);
        free(a);
    }
    rt->areas = NULL;
}

/**
 * Empty the session areas of a closed tab; the structs stay, Storage objects may use them.
 * @param jrt (JSRuntime*)
 * @param top (Page*)
 * @return (void)
 */
void web_session_end(JSRuntime* jrt, Page* top) {
    for (Area* a = web_rt(jrt)->areas; a; a = a->next)
        if (a->top == top) {
            drop_items(a);
            a->top  = NULL;
            a->gone = true;
        }
}

/**
 * Tell whether a storage key is of a site in one browser.
 * @param key (Str)
 * @param serial (u32) of net_serial()
 * @param site (Str) empty: every site
 * @return (bool)
 */
bool web_key_in(Str key, u32 serial, Str site) {
    return net_key_serial(&key) == serial && net_key_of_site(key, site);
}

/**
 * Add up localStorage, IndexedDB and caches of a site; drop deletes them, and sessionStorage too.
 * @param rt (JSRuntime*)
 * @param net (Net*) or NULL
 * @param site (Str) registrable domain, or a host without one; empty for every site
 * @param drop (bool)
 * @return (u64) bytes
 */
u64 web_site_data(JSRuntime* rt, Net* net, Str site, bool drop) {
    for (Area* a = web_rt(rt)->areas; a; a = a->next) {
        if (!net_key_of_site(a->origin, site))
            continue;
        if (drop) {
            drop_items(a);
            a->dirty = false;
        } else
            flush(a);
    }
    u32 serial = net_serial(net);
    u64 sum    = net ? net_site_storage(net, site, drop) : 0;
    sum += web_idb_site(net ? net_profile_dir(net) : S(""), serial, site, drop);
    sum += web_sw_site(net, site, drop);
    return sum + web_caches_site(net ? net_profile_dir(net) : S(""), serial, site, drop);
}

static pthread_mutex_t over_mu = PTHREAD_MUTEX_INITIALIZER;
static VEC(u32) over;

/**
 * Delete the databases and caches of a browser that is apart, as it ends.
 * @param serial (u32) of net_serial()
 * @return (void)
 */
void web_browser_over(u32 serial) {
    pthread_mutex_lock(&over_mu);
    vec_push(&over, serial);
    pthread_mutex_unlock(&over_mu);
    web_idb_site(S(""), serial, S(""), true);
    web_caches_over(serial);
}

/**
 * Delete what a worker has stored since its browser ended: its thread stops only some time later,
 * and those of its own workers later still.
 * @param key (Str) its storage key
 * @return (void)
 */
void web_worker_over(Str key) {
    u32 serial = net_key_serial(&key);
    bool drop  = false;
    pthread_mutex_lock(&over_mu);
    for (size_t i = 0; serial && i < over.n; i++)
        drop |= over.p[i] == serial;
    pthread_mutex_unlock(&over_mu);
    if (!drop)
        return;
    web_idb_site(S(""), serial, S(""), true);
    web_caches_over(serial);
}

/**
 * Add up what a site keeps in a profile directory, and its caches. Any thread may ask.
 * @param profile (Str)
 * @param serial (u32) net_serial() of the browser
 * @param site (Str)
 * @return (u64) bytes
 */
u64 web_site_size(Str profile, u32 serial, Str site) {
    return net_site_files(profile, site, false) + web_idb_site(profile, serial, site, false) +
           web_caches_site(profile, serial, site, false) + sw_files_site(profile, site, false);
}

/**
 * Give the session areas of a tab to another one.
 * @param jrt (JSRuntime*)
 * @param from (Page*) compared only
 * @param to (Page*)
 * @return (void)
 */
void web_session_move(JSRuntime* jrt, Page* from, Page* to) {
    for (Area* a = web_rt(jrt)->areas; a; a = a->next)
        if (a->top == from)
            a->top = to;
}

/**
 * Let what pages below a host store outlive the session, and write what had to wait for that.
 * @param rt (JSRuntime*)
 * @param dir (Str) of the profile
 * @param host (Str)
 * @return (void)
 */
void web_keep_site(JSRuntime* rt, Str dir, Str host) {
    web_idb_keep(dir, host);
    web_caches_keep(dir);
    web_sw_keep(dir);
    for (Area* a = web_rt(rt)->areas; a; a = a->next)
        flush(a);
}

/**
 * Clear localStorage, IndexedDB and caches of every origin, in memory and in the profile.
 * @param rt (JSRuntime*)
 * @param net (Net*)
 * @return (void)
 */
void web_clear_site_data(JSRuntime* rt, Net* net) {
    web_site_data(rt, net, S(""), true);
    for (Area* a = web_rt(rt)->areas; a; a = a->next)
        a->kept = false;
    web_idb_forget(net_profile_dir(net));
}

/**
 * Create an empty area owned by the runtime; top is the tab of a session area, else NULL.
 * @param rt (WebRT*)
 * @param origin (Str)
 * @param top (Page*)
 * @return (Area*)
 */
static Area* area_new(WebRT* rt, Str origin, Page* top) {
    Area* a          = xcalloc(1, sizeof *a);
    a->origin        = (Str){str_dupz(origin), origin.n};
    a->top           = top;
    a->next          = rt->areas;
    return rt->areas = a;
}

/**
 * A window opened by script starts with a copy of its opener's session.
 * @param w (Web*)
 * @return (void)
 */
void web_session_copy(Web* w) {
    Page *p = w->page, *from = p && !page_parent(p) ? page_opener(p) : NULL;
    if (!from)
        return;
    for (Area* a = w->rt->areas; a; a = a->next)
        if (a->top == p)
            return;
    from = page_top(from);
    for (Area *a = w->rt->areas, *stop = a; a; a = a->next)
        if (a->top == from && !a->gone) {
            UNUSED(stop);
            Area* b = area_new(w->rt, a->origin, p);
            for (size_t i = 0; i < a->items.cap; i++)
                if (a->items.ents[i].used)
                    map_set(&b->items, a->items.ents[i].key,
                            store_value(*(Str*)a->items.ents[i].val));
            b->units = a->units;
            b->net   = a->net;
            b->kept  = a->kept;
            b->dirty = b->net != NULL;
        }
}

/**
 * Find or load the area for the storage key of me; throws SecurityError and returns NULL.
 * @param w (WCall*)
 * @param me (Web*)
 * @param session (bool)
 * @return (Area*)
 */
static Area* area_of(WCall* w, Web* me, bool session) {
    Buf o = {0};
    web_storage_key(me, &o);
    if (me->doc && str_starts(me->doc->url, S("file:")) && me->page &&
        !page_sandboxed_origin(me->page)) {
        o.n = 0;
        buf_puts(&o, S("file://"));
    }
    if (!me->page || str_eq(buf_str(&o), S("null"))) {
        bool data = me->doc && str_starts(me->doc->url, S("data:"));
        buf_free(&o);
        web_fail(w, "SecurityError", "%s",
                 data ? "Storage is disabled inside 'data:' URLs."
                      : "Access is denied for this document.");
        return NULL;
    }
    Page* top = session ? page_top(me->page) : NULL;
    Area* a   = me->rt->areas;
    while (a && (a->gone || a->top != top || !str_eq(a->origin, buf_str(&o))))
        a = a->next;
    if (!a) {
        a          = area_new(me->rt, buf_str(&o), top);
        Browser* b = page_browser(me->page);
        a->net     = b && (!session || net_is_elsewhere(browser_net(b))) ? browser_net(b) : NULL;
        Buf name   = {0};
        store_name(a, &name);
        if (a->net)
            a->kept = store_load(a->net, buf_str(&name), &a->items) || net_is_elsewhere(a->net);
        buf_free(&name);
        for (size_t i = 0; i < a->items.cap; i++)
            if (a->items.ents[i].used)
                a->units += item_units(a->items.ents[i].key, *(Str*)a->items.ents[i].val);
    }
    buf_free(&o);
    return a;
}

/**
 * Return the Storage object of window w for this area, always the same one.
 * @param w (Web*)
 * @param a (Area*)
 * @return (JSValue)
 */
static JSValue store_js(Web* w, Area* a) {
    static const char kl, ks;
    const char* k = a->top ? &ks : &kl;
    JSValue v     = *web_same(w, w, WI_Window, k);
    if (v)
        return v;
    Store* s                             = web_obj_new(w, WI_Storage, sizeof *s);
    s->area                              = a;
    return *web_same(w, w, WI_Window, k) = s->o.self;
}

/**
 * Implement the localStorage and sessionStorage getters.
 * @param w (WCall*)
 * @param session (bool)
 * @return (JSValue)
 */
static JSValue get_store(WCall* w, bool session) {
    Area* a = area_of(w, w->self, session);
    return a ? store_js(w->self, a) : JS_EXCEPTION;
}

WEB_GET(WindowLocalStorage, localStorage) { return get_store(w, false); }

WEB_GET(WindowSessionStorage, sessionStorage) { return get_store(w, true); }

/**
 * Return the bytes that the origin of w uses in localStorage, two for each code unit.
 * @param w (Web*)
 * @return (f64)
 */
f64 web_storage_usage(Web* w) {
    f64 n = 0;
    Buf o = {0};
    web_storage_key(w, &o);
    for (Area* a = w->rt->areas; a; a = a->next)
        if (!a->top && str_eq(a->origin, buf_str(&o)))
            n += 2.0 * (f64)a->units;
    buf_free(&o);
    return n;
}

/**
 * Task: fire a storage event; d holds key, old value, new value, url and storage area.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void notify_task(Web* w, JSValue d, void* ud) {
    JSValue s   = js_get_index(w->cx, d, 4);
    WebEvent* e = web_event_new(w, WI_StorageEvent, S("storage"), (EventInit){0});
    static const char* const names[] = {"key", "oldValue", "newValue", "url"};
    for (u32 i = 0; i < 4; i++)
        web_event_set(e, names[i], js_get_index(w->cx, d, i));
    web_event_set(e, "storageArea", s);
    web_dispatch(w, web_window(w), e);
}

/**
 * Queue a storage event in every other window that shares the area; NULL strings mean null.
 * @param from (Web*)
 * @param a (Area*)
 * @param key (const Str*)
 * @param old (const Str*)
 * @param now (const Str*)
 * @return (void)
 */
static void notify(Web* from, Area* a, const Str* key, const Str* old, const Str* now) {
    WebRT* rt = from->rt;
    if (rt->webs.n < 2 || !web_has_listener(from, S("storage")))
        return;
    for (size_t i = 0; i < rt->webs.n; i++) {
        Web* w = rt->webs.p[i];
        if (w == from || w->dead || w->resting || !w->page || !w->doc ||
            (a->top && page_top(w->page) != a->top))
            continue;
        Buf o = {0};
        web_storage_key(w, &o);
        bool same = str_eq(buf_str(&o), a->origin) ||
                    (str_eq(a->origin, S("file://")) && str_starts(w->doc->url, S("file:")));
        buf_free(&o);
        if (!same)
            continue;
        JSValue v[5] = {key ? web_str(w, *key) : JS_NULL, old ? web_str(w, *old) : JS_NULL,
                        now ? web_str(w, *now) : JS_NULL,
                        web_str(w, from->doc ? from->doc->url : S("")), store_js(w, a)};
        web_post_task(w, notify_task, js_array(w->cx, v, 5), NULL, 0);
    }
}

/**
 * Task: write the area in ud, which lives as long as the runtime, to its file.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void flush_task(Web* w, JSValue d, void* ud) { flush(ud); }

/**
 * Mark the area dirty and queue one write to its file 50 ms from now.
 * @param w (Web*)
 * @param a (Area*)
 * @return (void)
 */
static void changed(Web* w, Area* a) {
    a->dirty = true;
    web_kept(w);
    if (a->net && !a->queued) {
        a->queued = true;
        web_post_task(w, flush_task, JS_UNDEFINED, a, 50);
    }
}

/**
 * Set an item and notify other windows; returns 1, or 0 if it would exceed the quota.
 * @param w (WCall*)
 * @param me (Web*)
 * @param a (Area*)
 * @param k (Str)
 * @param v (Str)
 * @return (int)
 */
static int set_item(WCall* w, Web* me, Area* a, Str k, Str v) {
    Str* old = map_get(&a->items, k);
    if (old && str_eq(*old, v))
        return 1;
    size_t was = old ? item_units(k, *old) : 0, now = item_units(k, v);
    if (a->units - was + now > QUOTA && now > was)
        return 0;
    a->units += now - was;
    if (!old)
        a->sorted = false;
    map_set(&a->items, k, store_value(v));
    changed(me, a);
    notify(me, a, &k, old, &v);
    free(old);
    return 1;
}

/**
 * Remove an item and notify other windows; false if there was none.
 * @param me (Web*)
 * @param a (Area*)
 * @param k (Str)
 * @return (bool)
 */
static bool remove_item(Web* me, Area* a, Str k) {
    Str* old = map_get(&a->items, k);
    if (!old)
        return false;
    a->units -= item_units(k, *old);
    a->sorted = false;
    changed(me, a);
    notify(me, a, &k, old, NULL);
    map_del(&a->items, k);
    free(old);
    return true;
}

/**
 * Compare two keys for qsort.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int by_key(const void* x, const void* y) { return str_cmp(*(const Str*)x, *(const Str*)y); }

/**
 * Bring the sorted key list of the area up to date.
 * @param a (Area*)
 * @return (void)
 */
static void sort_keys(Area* a) {
    if (a->sorted)
        return;
    a->keys.n = 0;
    for (size_t i = 0; i < a->items.cap; i++)
        if (a->items.ents[i].used)
            vec_push(&a->keys, a->items.ents[i].key);
    if (a->keys.n)
        qsort(a->keys.p, a->keys.n, sizeof(Str), by_key);
    a->sorted = true;
}

/**
 * Empty an area and notify other windows; nothing happens when it is empty.
 * @param me (Web*)
 * @param a (Area*)
 * @return (void)
 */
static void wipe(Web* me, Area* a) {
    if (!a->items.n)
        return;
    drop_items(a);
    changed(me, a);
    notify(me, a, NULL, NULL, NULL);
}

/**
 * Find the area of a page without leaving an exception.
 * @param w (Web*)
 * @param session (bool)
 * @return (Area*) or NULL
 */
static Area* area_seen(Web* w, bool session) {
    WCall c = {.w = w, .cx = w->cx};
    Area* a = area_of(&c, w, session);
    if (!a)
        js_take_exception(w->cx);
    arena_free(&c.ar);
    return a;
}

/**
 * Call fn for each item of an area, by key.
 * @param w (Web*)
 * @param session (bool)
 * @param fn (void (*)(void* ud, Str key, Str value))
 * @param ud (void*)
 * @return (bool) false: the page may have none
 */
bool web_look_area(Web* w, bool session, void (*fn)(void* ud, Str key, Str value), void* ud) {
    Area* a = area_seen(w, session);
    if (!a)
        return false;
    sort_keys(a);
    for (size_t i = 0; i < a->keys.n; i++)
        fn(ud, a->keys.p[i], *(const Str*)map_get(&a->items, a->keys.p[i]));
    return true;
}

/**
 * Set or remove an item as a script would; all windows of the site hear of it.
 * @param w (Web*)
 * @param session (bool)
 * @param key (Str)
 * @param value (const Str*) NULL: remove it
 * @return (bool) false when there is no room
 */
bool web_change_area(Web* w, bool session, Str key, const Str* value) {
    Area* a = area_seen(w, session);
    if (!a)
        return false;
    if (value)
        return set_item(NULL, w, a, key, *value);
    remove_item(w, a, key);
    return true;
}

/**
 * Remove all items of an area.
 * @param w (Web*)
 * @param session (bool)
 * @return (void)
 */
void web_clear_area(Web* w, bool session) {
    Area* a = area_seen(w, session);
    if (a)
        wipe(w, a);
}

#define AREA (((Store*)w->self)->area)
#define SELF_WEB (((WebObj*)w->self)->w)

/**
 * Named getter of Storage: the value of an item, JS_EMPTY if there is none.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue named(Web* w, void* self, Str name) {
    Str* v = map_get(&((Store*)self)->area->items, name);
    return v ? web_str(w, *v) : JS_EMPTY;
}

/**
 * Named setter of Storage: 1 if set, -1 if it threw (conversion or QuotaExceededError).
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @param v (JSValue)
 * @return (int)
 */
static int set_named(Web* w, void* self, Str name, JSValue v) {
    Arena a = {0};
    Str s   = js_to_str(w->cx, v, &a);
    int r   = -1;
    if (s.p) {
        Buf b = {0};
        buf_puts(&b, s);
        r = set_item(NULL, ((WebObj*)self)->w, ((Store*)self)->area, name,
                     b.p ? buf_str(&b) : S(""));
        buf_free(&b);
        if (!r) {
            web_throw_dom(w->cx, "QuotaExceededError",
                          "Failed to set the '" STR_FMT
                          "' property on 'Storage': Setting the value of '" STR_FMT
                          "' exceeded the quota.",
                          STR_ARG(name), STR_ARG(name));
            r = -1;
        }
    }
    arena_free(&a);
    return r;
}

/**
 * Named deleter of Storage: 1 if the item was there, else 0.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (int)
 */
static int del_named(Web* w, void* self, Str name) {
    return remove_item(((WebObj*)self)->w, ((Store*)self)->area, name);
}

/**
 * Pass the keys of the area to the sink in sorted order.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void names(Web* w, void* self, WebNameSink add, void* ud) {
    Area* a = ((Store*)self)->area;
    sort_keys(a);
    for (size_t i = 0; i < a->keys.n; i++)
        add(ud, a->keys.p[i]);
}

static const WebLegacy store_legacy = {
    .named = named, .set_named = set_named, .del_named = del_named, .names = names};
WEB_CLASS(Storage, .legacy = &store_legacy);
WEB_EXPOSE(StorageEvent)

WEB_GET(Storage, length) { return js_number((f64)AREA->items.n); }

WEB_OP(Storage, key) {
    sort_keys(AREA);
    return w->a[0].u < AREA->keys.n ? web_str(w->w, AREA->keys.p[w->a[0].u]) : JS_NULL;
}

WEB_OP(Storage, getItem) {
    Str* v = map_get(&AREA->items, w->a[0].s);
    return v ? web_str(w->w, *v) : JS_NULL;
}

WEB_OP(Storage, setItem) {
    if (!set_item(w, SELF_WEB, AREA, w->a[0].s, w->a[1].s))
        return web_fail(w, "QuotaExceededError",
                        "Setting the value of '" STR_FMT "' exceeded the quota.",
                        STR_ARG(w->a[0].s));
    return JS_UNDEFINED;
}

WEB_OP(Storage, removeItem) {
    remove_item(SELF_WEB, AREA, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_OP(Storage, clear) {
    wipe(SELF_WEB, AREA);
    return JS_UNDEFINED;
}
