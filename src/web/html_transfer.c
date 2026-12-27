#include "forms.h"
#include "fetch.h"

JSValue web_blob_as_file(Web* w, const WebBlob* b, Str name);

typedef struct Datum {
    Str type;
    Str text;
    JSValue file;
} Datum;

typedef struct Transfer {
    WebObj o;
    VEC(Datum) v;
    VEC(JSValue) items;
    TransferMode mode;
    Str drop, allowed;
    u32 epoch;
    JSValue types;
    u32 types_epoch, files_epoch;
    JSValue files;
} Transfer;

/**
 * Copy s into a NUL-terminated string that the caller frees.
 * @param s (Str)
 * @return (Str)
 */
static Str dup(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Remove all data; items and lists that script holds become stale.
 * @param t (Transfer*)
 * @return (void)
 */
static void clear(Transfer* t) {
    for (size_t i = 0; i < t->v.n; i++) {
        free((char*)t->v.p[i].type.p);
        free((char*)t->v.p[i].text.p);
    }
    t->v.n = t->items.n = 0;
    t->epoch++;
}

/**
 * Tracer of DataTransfer: files, items and the cached lists.
 * @param k (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void tr_trace(JSTracer* k, void* p) {
    Transfer* t = p;
    for (size_t i = 0; i < t->v.n; i++)
        js_trace(k, t->v.p[i].file);
    for (size_t i = 0; i < t->items.n; i++)
        js_trace(k, t->items.p[i]);
    js_trace(k, t->types);
    js_trace(k, t->files);
}

/**
 * Finalizer of DataTransfer: free all data.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void tr_finalize(JSRuntime* rt, void* p) {
    Transfer* t = p;
    clear(t);
    vec_free(&t->v);
    vec_free(&t->items);
}

WEB_CLASS(DataTransfer, .trace = tr_trace, .finalize = tr_finalize);
#define TR ((Transfer*)w->self)

WEB_CTOR(DataTransfer) {
    Transfer* t = web_obj_new_ctor(w, sizeof *t);
    if (!t)
        return JS_EXCEPTION;
    t->mode    = TRANSFER_WRITE;
    t->drop    = S("none");
    t->allowed = S("none");
    return t->o.self;
}

WEB_GET(DataTransfer, dropEffect) { return web_str(w->w, TR->drop); }

WEB_SET(DataTransfer, dropEffect) {
    static const char* const v[] = {"none", "copy", "link", "move"};
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        if (str_eq(w->a[0].s, str_c(v[i])))
            TR->drop = str_c(v[i]);
    return JS_UNDEFINED;
}

WEB_GET(DataTransfer, effectAllowed) { return web_str(w->w, TR->allowed); }

WEB_SET(DataTransfer, effectAllowed) {
    static const char* const v[] = {"none",     "copy", "copyLink", "copyMove",     "link",
                                    "linkMove", "move", "all",      "uninitialized"};
    if (TR->mode == TRANSFER_WRITE)
        for (size_t i = 0; i < ARRAY_LEN(v); i++)
            if (str_eq(w->a[0].s, str_c(v[i])))
                TR->allowed = str_c(v[i]);
    return JS_UNDEFINED;
}

WEB_OP(DataTransfer, setDragImage) { return JS_UNDEFINED; }

/**
 * Normalize a format name: lower case, "text" and "url" as MIME types; url: it was "url".
 * @param w (WCall*)
 * @param f (Str)
 * @param url (bool*)
 * @return (Str)
 */
static Str format(WCall* w, Str f, bool* url) {
    Str s = web_lower(w, f);
    *url  = str_eq(s, S("url"));
    return str_eq(s, S("text")) ? S("text/plain") : *url ? S("text/uri-list") : s;
}

/**
 * Return the index of the string with this type, or -1.
 * @param t (Transfer*)
 * @param type (Str)
 * @return (ptrdiff_t)
 */
static ptrdiff_t find(Transfer* t, Str type) {
    for (size_t i = 0; i < t->v.n; i++)
        if (!t->v.p[i].file && str_eq(t->v.p[i].type, type))
            return (ptrdiff_t)i;
    return -1;
}

/**
 * Remove datum i and the item object for it.
 * @param t (Transfer*)
 * @param i (size_t)
 * @return (void)
 */
static void drop_item(Transfer* t, size_t i) {
    free((char*)t->v.p[i].type.p);
    free((char*)t->v.p[i].text.p);
    vec_remove(&t->v, i);
    if (i < t->items.n)
        vec_remove(&t->items, i);
    t->epoch++;
}

/**
 * Append a string (file 0) or a file; type and text are copied.
 * @param t (Transfer*)
 * @param type (Str)
 * @param text (Str)
 * @param file (JSValue)
 * @return (void)
 */
static void add_item(Transfer* t, Str type, Str text, JSValue file) {
    Datum d = {dup(type), dup(text), file};
    vec_push(&t->v, d);
    t->epoch++;
}

WEB_GET(DataTransfer, types) {
    Transfer* t = TR;
    if (t->types && t->types_epoch == t->epoch)
        return t->types;
    JSValue a  = js_array(w->cx, NULL, 0);
    bool files = false;
    for (size_t i = 0; i < t->v.n; i++)
        if (t->v.p[i].file)
            files = true;
        else
            js_array_push(w->cx, a, web_str(w->w, t->v.p[i].type));
    if (files)
        js_array_push(w->cx, a, web_str(w->w, S("Files")));
    t->types_epoch  = t->epoch;
    return t->types = web_frozen(w->w, a);
}

WEB_OP(DataTransfer, getData) {
    bool url;
    ptrdiff_t i = find(TR, format(w, w->a[0].s, &url));
    if (i < 0 || TR->mode == TRANSFER_SEALED)
        return web_str(w->w, S(""));
    Str s = TR->v.p[i].text;
    if (url) {
        while (s.n) {
            size_t e = 0;
            while (e < s.n && s.p[e] != '\n' && s.p[e] != '\r')
                e++;
            Str line = str_trim(str_sub(s, 0, e));
            if (line.n && line.p[0] != '#')
                return web_str(w->w, line);
            while (e < s.n && (s.p[e] == '\n' || s.p[e] == '\r'))
                e++;
            s = str_sub(s, e, s.n);
        }
        return web_str(w->w, S(""));
    }
    return web_str(w->w, s);
}

WEB_OP(DataTransfer, setData) {
    bool url;
    Str f = format(w, w->a[0].s, &url);
    if (TR->mode != TRANSFER_WRITE)
        return JS_UNDEFINED;
    ptrdiff_t i = find(TR, f);
    if (i >= 0)
        drop_item(TR, (size_t)i);
    add_item(TR, f, w->a[1].s, 0);
    return JS_UNDEFINED;
}

WEB_OP(DataTransfer, clearData) {
    bool url;
    if (TR->mode != TRANSFER_WRITE)
        return JS_UNDEFINED;
    if (w->a[0].has) {
        ptrdiff_t i = find(TR, format(w, w->a[0].s, &url));
        if (i >= 0)
            drop_item(TR, (size_t)i);
        return JS_UNDEFINED;
    }
    for (size_t i = TR->v.n; i-- > 0;)
        if (!TR->v.p[i].file)
            drop_item(TR, i);
    return JS_UNDEFINED;
}

WEB_GET(DataTransfer, files) {
    Transfer* t = TR;
    if (t->files && t->files_epoch == t->epoch)
        return t->files;
    VEC(JSValue) f = {0};
    for (size_t i = 0; t->mode != TRANSFER_SEALED && i < t->v.n; i++)
        if (t->v.p[i].file)
            vec_push(&f, t->v.p[i].file);
    t->files_epoch = t->epoch;
    t->files       = web_file_list(w->w, f.p, (u32)f.n);
    vec_free(&f);
    return t->files;
}

typedef struct Items {
    WebObj o;
    JSValue owner;
} Items;

/**
 * Tracer of DataTransferItemList: its DataTransfer.
 * @param k (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void items_trace(JSTracer* k, void* p) { js_trace(k, ((Items*)p)->owner); }

/**
 * Return the DataTransfer behind an item list.
 * @param items (void*)
 * @return (Transfer*)
 */
static Transfer* of(void* items) { return js_opaque_any(((Items*)items)->owner, NULL); }

typedef struct Item {
    WebObj o;
    JSValue owner, file;
    Str type, text;
} Item;

/**
 * Tracer of DataTransferItem: its DataTransfer and file.
 * @param k (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void item_trace(JSTracer* k, void* p) {
    js_trace(k, ((Item*)p)->owner);
    js_trace(k, ((Item*)p)->file);
}

/**
 * Finalizer of DataTransferItem: free its copies of type and text.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void item_finalize(JSRuntime* rt, void* p) {
    free((char*)((Item*)p)->type.p);
    free((char*)((Item*)p)->text.p);
}

WEB_CLASS(DataTransferItem, .trace = item_trace, .finalize = item_finalize);

/**
 * Return the number of items.
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 items_length(Web* w, void* p) { return (u32)of(p)->v.n; }

/**
 * Return item i, the same object each time, or JS_EMPTY.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue items_item(Web* w, void* p, u32 i) {
    Transfer* t = of(p);
    if (i >= t->v.n)
        return JS_EMPTY;
    while (t->items.n <= i)
        vec_push(&t->items, 0);
    if (t->items.p[i])
        return t->items.p[i];
    Item* x              = web_obj_new(w, WI_DataTransferItem, sizeof *x);
    Datum d              = t->v.p[i];
    x->owner             = t->o.self;
    x->file              = d.file;
    x->type              = dup(d.type);
    x->text              = dup(d.text);
    return t->items.p[i] = x->o.self;
}

static const WebLegacy items_legacy = {.length = items_length, .item = items_item};
WEB_CLASS(DataTransferItemList, .trace = items_trace, .legacy = &items_legacy);

WEB_GET(DataTransfer, items) {
    Items* x = web_obj_new(w->w, WI_DataTransferItemList, sizeof *x);
    x->owner = TR->o.self;
    return x->o.self;
}

WEB_GET(DataTransferItemList, length) { return js_int((i32)of(w->self)->v.n); }

WEB_OP(DataTransferItemList, add) {
    Transfer* t = of(w->self);
    if (t->mode != TRANSFER_WRITE)
        return JS_NULL;
    if (w->overload == 1 || w->a[0].kind == WT_IFACE)
        add_item(t, web_lower(w, ((WebBlob*)w->a[0].p)->type), S(""), w->a[0].v);
    else {
        Str type = web_lower(w, w->a[1].s);
        if (find(t, type) >= 0)
            return web_fail(w, "NotSupportedError", "An item already exists for type '%.*s'.",
                            STR_ARG(type));
        add_item(t, type, w->a[0].s, 0);
    }
    return items_item(w->w, w->self, (u32)t->v.n - 1);
}

WEB_OP(DataTransferItemList, remove) {
    Transfer* t = of(w->self);
    if (t->mode != TRANSFER_WRITE)
        return web_fail(w, "InvalidStateError", "The list is not writable.");
    if (w->a[0].u < t->v.n)
        drop_item(t, w->a[0].u);
    return JS_UNDEFINED;
}

WEB_OP(DataTransferItemList, clear) {
    if (of(w->self)->mode == TRANSFER_WRITE)
        clear(of(w->self));
    return JS_UNDEFINED;
}

#define IT ((Item*)w->self)

/**
 * Tell whether an item is still in its list; a removed one is disabled.
 * @param x (Item*)
 * @return (bool)
 */
static bool alive(Item* x) {
    Transfer* t = js_opaque_any(x->owner, NULL);
    for (size_t i = 0; i < t->items.n; i++)
        if (t->items.p[i] == x->o.self)
            return true;
    return false;
}

WEB_GET(DataTransferItem, kind) {
    return web_str(w->w, !alive(IT) ? S("") : IT->file ? S("file") : S("string"));
}

WEB_GET(DataTransferItem, type) { return web_str(w->w, alive(IT) ? IT->type : S("")); }

/**
 * Task: call back with a string; data is [callback, string].
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void tell(Web* w, JSValue data, void* ud) {
    JSValue s = js_get_index(w->cx, data, 1);
    web_call_report(w, js_get_index(w->cx, data, 0), JS_UNDEFINED, 1, &s);
}

/**
 * Tell whether script may read what is in an item now.
 * @param x (const Item*)
 * @return (bool)
 */
static bool readable(const Item* x) {
    const Transfer* t = js_opaque_any(x->owner, NULL);
    return t->mode != TRANSFER_SEALED;
}

WEB_OP(DataTransferItem, getAsString) {
    if (js_is_nullish(w->a[0].v) || IT->file || !alive(IT) || !readable(IT))
        return JS_UNDEFINED;
    JSValue s = web_str(w->w, IT->text), pair[2] = {w->a[0].v, s};
    web_post_task(w->w, tell, js_array(w->cx, pair, 2), NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(DataTransferItem, getAsFile) {
    return IT->file && alive(IT) && readable(IT) ? IT->file : JS_NULL;
}

/**
 * Make the DataTransfer of an engine event from n items; null when the page has no window.
 * @param p (Page*)
 * @param items (const DataItem*)
 * @param n (int)
 * @param writable (bool)
 * @return (JSValue)
 */
JSValue web_transfer_new(Page* p, const DataItem* items, int n, bool writable) {
    Web* w = page_web(p);
    if (!w)
        return JS_NULL;
    Transfer* t  = web_obj_new(w, WI_DataTransfer, sizeof *t);
    JSValue self = t->o.self;
    HOLD(self);
    t->mode    = writable ? TRANSFER_WRITE : TRANSFER_READ;
    t->drop    = S("none");
    t->allowed = S("uninitialized");
    for (int i = 0; i < n; i++) {
        JSValue f = 0;
        if (items[i].file) {
            const ControlFile* c = items[i].file;
            f                    = web_control_file(w, c);
            if (!f)
                continue;
        }
        add_item(t, items[i].type, items[i].data, f);
    }
    return self;
}

/**
 * Get datum i, borrowed; a file comes without content. False when there is none.
 * @param v (JSValue)
 * @param i (int)
 * @param out (DataItem*)
 * @return (bool)
 */
bool web_transfer_get(JSValue v, int i, DataItem* out) {
    Transfer* t = web_unwrap(v, WI_DataTransfer);
    if (!t || i < 0 || (size_t)i >= t->v.n)
        return false;
    static const ControlFile some;
    *out = (DataItem){t->v.p[i].type, t->v.p[i].text, t->v.p[i].file ? &some : NULL};
    return true;
}

/**
 * Change what script may do with a DataTransfer; lists that it holds are of no use then.
 * @param t (Transfer*)
 * @param mode (TransferMode)
 * @return (void)
 */
static void set_mode(Transfer* t, TransferMode mode) {
    t->epoch += t->mode != mode;
    t->mode = mode;
}

/**
 * Get the DataTransfer that a window may have of a drag: see ControlHooks.
 * @param p (Page*)
 * @param v (JSValue)
 * @param mode (TransferMode)
 * @return (JSValue)
 */
JSValue web_transfer_for(Page* p, JSValue v, TransferMode mode) {
    Transfer* from = web_unwrap(v, WI_DataTransfer);
    Web* w         = page_web(p);
    if (!from || !w)
        return JS_NULL;
    if (from->o.w == w) {
        set_mode(from, mode);
        return v;
    }
    JSValue mine = web_transfer_new(p, NULL, 0, false);
    Transfer* to = web_unwrap(mine, WI_DataTransfer);
    HOLD(mine);
    for (size_t i = 0; i < from->v.n; i++) {
        const Datum* d   = &from->v.p[i];
        const WebBlob* b = d->file ? web_unwrap(d->file, WI_Blob) : NULL;
        if (!d->file || b)
            add_item(to, d->type, d->text, b ? web_blob_as_file(w, b, b->name) : 0);
    }
    to->mode    = mode == TRANSFER_WRITE ? TRANSFER_READ : mode;
    to->drop    = from->drop;
    to->allowed = from->allowed;
    return mine;
}

/**
 * Take back what a window had of a drag during an event.
 * @param t (JSValue)
 * @param used (JSValue)
 * @return (void)
 */
void web_transfer_back(JSValue t, JSValue used) {
    Transfer *to = web_unwrap(t, WI_DataTransfer), *from = web_unwrap(used, WI_DataTransfer);
    if (to && from) {
        to->drop = from->drop;
        set_mode(from, TRANSFER_SEALED);
    }
}

/**
 * Get dropEffect and effectAllowed; unchanged when v is no DataTransfer.
 * @param v (JSValue)
 * @param drop (Str*)
 * @param allowed (Str*)
 * @return (void)
 */
void web_transfer_effect(JSValue v, Str* drop, Str* allowed) {
    Transfer* t = web_unwrap(v, WI_DataTransfer);
    if (t) {
        *drop    = t->drop;
        *allowed = t->allowed;
    }
}
