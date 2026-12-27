#include "standins.h"
#include "web.h"

typedef void (*Begin)(JSContext* cx, JSValue global);

static void begin_analytics(JSContext* cx, JSValue global);
static void begin_tags(JSContext* cx, JSValue global);
static void begin_gpt(JSContext* cx, JSValue global);
static void begin_adsense(JSContext* cx, JSValue global);
static void begin_ima(JSContext* cx, JSValue global);
static void begin_apstag(JSContext* cx, JSValue global);

typedef enum {
    FILE_TEXT,
    FILE_SCRIPT,
    FILE_STYLE,
    FILE_PAGE,
    FILE_JSON,
    FILE_PICTURE,
    FILE_SOUND,
    FILE_VAST,
    FILE_VMAP
} FileKind;

static const struct {
    Str name;
    FileKind kind;
    int n;
    Begin begin;
} files[] = {
    {S("noopjs"), FILE_SCRIPT, 0, NULL},
    {S("noop.js"), FILE_SCRIPT, 0, NULL},
    {S("abp-resource:blank-js"), FILE_SCRIPT, 0, NULL},
    {S("blank-js"), FILE_SCRIPT, 0, NULL},
    {S("nooptext"), FILE_TEXT, 0, NULL},
    {S("noop.txt"), FILE_TEXT, 0, NULL},
    {S("blank-text"), FILE_TEXT, 0, NULL},
    {S("noopcss"), FILE_STYLE, 0, NULL},
    {S("noop.css"), FILE_STYLE, 0, NULL},
    {S("blank-css"), FILE_STYLE, 0, NULL},
    {S("noopframe"), FILE_PAGE, 0, NULL},
    {S("noop.html"), FILE_PAGE, 0, NULL},
    {S("blank-html"), FILE_PAGE, 0, NULL},
    {S("noopjson"), FILE_JSON, 0, NULL},
    {S("noop.json"), FILE_JSON, 0, NULL},
    {S("1x1.gif"), FILE_PICTURE, 1, NULL},
    {S("1x1-transparent.gif"), FILE_PICTURE, 1, NULL},
    {S("1x1-transparent-gif"), FILE_PICTURE, 1, NULL},
    {S("2x2.png"), FILE_PICTURE, 2, NULL},
    {S("2x2-transparent-png"), FILE_PICTURE, 2, NULL},
    {S("3x2.png"), FILE_PICTURE, 3, NULL},
    {S("32x32.png"), FILE_PICTURE, 32, NULL},
    {S("32x32-transparent-png"), FILE_PICTURE, 32, NULL},
    {S("noopmp3-0.1s"), FILE_SOUND, 1, NULL},
    {S("noop-0.1s.mp3"), FILE_SOUND, 1, NULL},
    {S("blank-mp3"), FILE_SOUND, 1, NULL},
    {S("noopmp4-1s"), FILE_SOUND, 10, NULL},
    {S("noop-1s.mp4"), FILE_SOUND, 10, NULL},
    {S("blank-mp4"), FILE_SOUND, 10, NULL},
    {S("noopvast-2.0"), FILE_VAST, 2, NULL},
    {S("noopvast-3.0"), FILE_VAST, 3, NULL},
    {S("noopvast-4.0"), FILE_VAST, 4, NULL},
    {S("noopvmap-1.0"), FILE_VMAP, 1, NULL},
    {S("noop-vmap1.xml"), FILE_VMAP, 1, NULL},
    {S("google-analytics.com/analytics.js"), FILE_SCRIPT, 0, begin_analytics},
    {S("google-analytics_analytics.js"), FILE_SCRIPT, 0, begin_analytics},
    {S("google-analytics.com/ga.js"), FILE_SCRIPT, 0, begin_analytics},
    {S("google-analytics_ga.js"), FILE_SCRIPT, 0, begin_analytics},
    {S("googletagmanager.com/gtm.js"), FILE_SCRIPT, 0, begin_tags},
    {S("googletagmanager_gtm.js"), FILE_SCRIPT, 0, begin_tags},
    {S("googletagservices.com/gpt.js"), FILE_SCRIPT, 0, begin_gpt},
    {S("googletagservices_gpt.js"), FILE_SCRIPT, 0, begin_gpt},
    {S("googlesyndication.com/adsbygoogle.js"), FILE_SCRIPT, 0, begin_adsense},
    {S("googlesyndication_adsbygoogle.js"), FILE_SCRIPT, 0, begin_adsense},
    {S("google-ima.js"), FILE_SCRIPT, 0, begin_ima},
    {S("google-ima3"), FILE_SCRIPT, 0, begin_ima},
    {S("amazon_apstag.js"), FILE_SCRIPT, 0, begin_apstag},
};

typedef struct Due {
    u32 page;
    u64 url;
    Begin begin;
} Due;

enum { DUE_MAX = 256 };

static VEC(Due) g_due;

/**
 * Find a file by its name.
 * @param name (Str)
 * @return (int) index in files, -1 when we have none
 */
static int file_of(Str name) {
    for (size_t i = 0; i < ARRAY_LEN(files); i++)
        if (str_eq(files[i].name, name))
            return (int)i;
    return -1;
}

/**
 * Tell whether there is a file with a name.
 * @param name (Str)
 * @return (bool)
 */
bool standin_known(Str name) { return file_of(name) >= 0; }

/**
 * Append a number with its lowest byte first.
 * @param b (Buf*)
 * @param v (u32)
 * @param bytes (int)
 * @return (void)
 */
static void put_low(Buf* b, u32 v, int bytes) {
    for (int i = 0; i < bytes; i++)
        buf_putc(b, (char)(v >> 8 * i));
}

/**
 * Write a transparent GIF.
 * @param b (Buf*)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
static void gif_put(Buf* b, int w, int h) {
    static const u8 rest[] = {0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0x21, 0xF9, 4, 1,    0, 0, 0,   0,
                              0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0,    2,    2, 0x44, 1, 0, 0x3B};
    buf_puts(b, S("GIF89a"));
    put_low(b, (u32)w, 2);
    put_low(b, (u32)h, 2);
    buf_put(b, rest, sizeof rest);
}

/**
 * Write a silent sound.
 * @param b (Buf*)
 * @param tenths (int) of a second
 * @return (void)
 */
static void wav_put(Buf* b, int tenths) {
    const u32 rate = 8000, n = rate / 10 * (u32)tenths;
    buf_puts(b, S("RIFF"));
    put_low(b, 36 + n, 4);
    buf_puts(b, S("WAVEfmt "));
    put_low(b, 16, 4);
    put_low(b, 1, 2);
    put_low(b, 1, 2);
    put_low(b, rate, 4);
    put_low(b, rate, 4);
    put_low(b, 1, 2);
    put_low(b, 8, 2);
    buf_puts(b, S("data"));
    put_low(b, n, 4);
    for (u32 i = 0; i < n; i++)
        buf_putc(b, (char)0x80);
}

/**
 * Write a data: address with a file.
 * @param name (Str)
 * @param out (Buf*)
 * @return (bool) false when there is none with this name
 */
bool standin_file(Str name, Buf* out) {
    static const char* const types[] = {"text/plain", "text/javascript",  "text/css",
                                        "text/html",  "application/json", "image/gif",
                                        "audio/wav",  "application/xml",  "application/xml"};
    const int i                      = file_of(name);
    if (i < 0)
        return false;
    const FileKind kind = files[i].kind;
    const int n         = files[i].n;
    Buf body            = {0};
    if (kind == FILE_JSON)
        buf_puts(&body, S("{}"));
    else if (kind == FILE_PICTURE)
        gif_put(&body, n, n == 3 ? 2 : n);
    else if (kind == FILE_SOUND)
        wav_put(&body, n);
    else if (kind == FILE_VAST)
        buf_printf(&body, "<VAST version=\"%d.0\"/>", n);
    else if (kind == FILE_VMAP)
        buf_printf(&body, "<vmap:VMAP xmlns:vmap=\"%s\" version=\"1.0\"/>",
                   "http://www.iab.net/videosuite/vmap");
    buf_printf(out, "data:%s,", types[kind]);
    for (size_t k = 0; k < body.n; k++)
        buf_printf(out, "%%%02X", (u8)body.p[k]);
    buf_free(&body);
    return true;
}

/**
 * Remember that a page gets a file for a script, whose functions it needs once the file has run.
 * @param p (Page*)
 * @param url (Str)
 * @param name (Str)
 * @return (void)
 */
void standin_note(Page* p, Str url, Str name) {
    const int i = file_of(name);
    if (i < 0 || !files[i].begin)
        return;
    if (g_due.n >= DUE_MAX)
        vec_remove(&g_due, 0);
    vec_push(&g_due, ((Due){page_serial(p), str_hash(url), files[i].begin}));
}

/**
 * In the realm of a page: make the functions of a script.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) const Due*
 * @return (void)
 */
static void begin_in(Page* p, JSContext* cx, void* ud) {
    UNUSED(p);
    ((const Due*)ud)->begin(cx, js_global(cx));
    if (js_has_exception(cx))
        js_take_exception(cx);
}

/**
 * Find a script that a page has got a file for.
 * @param page (u32) page_serial
 * @param url (u64) its hash
 * @return (const Due*) or NULL
 */
static const Due* due_for(u32 page, u64 url) {
    for (size_t i = 0; i < g_due.n; i++)
        if (g_due.p[i].page == page && g_due.p[i].url == url)
            return &g_due.p[i];
    return NULL;
}

/**
 * PageHost.script_ran: a script has run; when it was one of ours, now come its functions.
 * @param p (Page*)
 * @param url (Str)
 * @return (void)
 */
void standin_ran(Page* p, Str url) {
    const u64 hash = g_due.n ? str_hash(url) : 0;
    const Due* own = g_due.n ? due_for(page_serial(p), hash) : NULL;
    if (!own && g_due.n)
        own = due_for(page_serial(page_top(p)), hash);
    if (!own)
        return;
    Due d = *own;
    vec_remove(&g_due, (size_t)(own - g_due.p));
    page_call(p, begin_in, &d);
}

/**
 * Forget the scripts of a page that is gone or shows another document.
 * @param page (u32) page_serial
 * @return (void)
 */
void standins_left(u32 page) {
    for (size_t i = g_due.n; i-- > 0;)
        if (g_due.p[i].page == page)
            vec_remove(&g_due, i);
    if (!g_due.n)
        vec_free(&g_due);
}

enum { GIVE_NOTHING, GIVE_THIS, GIVE_LIST, GIVE_NULL, GIVE_FALSE, GIVE_TEXT, GIVE_ZERO };

/**
 * Do nothing, and return what the caller goes on with.
 * @param c (JSCall*) magic: GIVE_
 * @return (JSValue)
 */
static JSValue give(JSCall* c) {
    switch (c->magic) {
    case GIVE_THIS:
        return c->this_val;
    case GIVE_LIST:
        return js_array(c->cx, NULL, 0);
    case GIVE_NULL:
        return JS_NULL;
    case GIVE_FALSE:
        return JS_FALSE;
    case GIVE_TEXT:
        return js_string(c->cx, S(""));
    case GIVE_ZERO:
        return js_int(0);
    default:
        return JS_UNDEFINED;
    }
}

/**
 * Return a value that was made before.
 * @param c (JSCall*) capture 0
 * @return (JSValue)
 */
static JSValue give_kept(JSCall* c) { return js_closure_get(c->callee, 0); }

/**
 * Give an object methods that do nothing.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param names (const char*) with spaces between them
 * @param what (int) GIVE_
 * @return (JSValue) o
 */
static JSValue methods(JSContext* cx, JSValue o, const char* names, int what) {
    Str rest = str_c(names);
    while (rest.n) {
        const ptrdiff_t gap = str_find_ch(rest, ' ');
        const Str one       = gap < 0 ? rest : str_sub(rest, 0, (size_t)gap);
        rest                = gap < 0 ? S("") : str_sub(rest, (size_t)gap + 1, rest.n);
        js_set(cx, o, one, js_function(cx, one, give, 0, what, NULL));
    }
    return o;
}

/**
 * Give an object a method that returns the same value each time.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param v (JSValue)
 * @return (void)
 */
static void kept_method(JSContext* cx, JSValue o, Str name, JSValue v) {
    js_set(cx, o, name, js_closure(cx, name, give_kept, 0, 0, &v, 1));
}

/**
 * Give an object names whose values are texts: constants of an interface.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param pairs (const char* const*) name, value, ..., NULL
 * @return (JSValue) o
 */
static JSValue texts(JSContext* cx, JSValue o, const char* const* pairs) {
    for (int i = 0; pairs[i]; i += 2)
        js_set(cx, o, str_c(pairs[i]), js_string(cx, str_c(pairs[i + 1])));
    return o;
}

/**
 * Call a function of the page, and leave its error to nobody.
 * @param cx (JSContext*)
 * @param fn (JSValue) anything
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
static void call(JSContext* cx, JSValue fn, int argc, const JSValue* argv) {
    if (js_is_function(fn))
        js_call(cx, fn, JS_UNDEFINED, argc, argv);
    if (js_has_exception(cx))
        js_take_exception(cx);
}

/**
 * Call a function of the page a little later, as an answer from a server would.
 * @param cx (JSContext*)
 * @param fn (JSValue)
 * @return (void)
 */
static void call_later(JSContext* cx, JSValue fn) {
    const JSValue args[] = {fn, js_int(1)};
    if (js_is_function(fn))
        call(cx, js_get(cx, js_global(cx), S("setTimeout")), 2, args);
}

/**
 * Run what a page has put into a queue so far, and what it adds from now on at once.
 * @param cx (JSContext*)
 * @param owner (JSValue)
 * @param name (Str)
 * @param push (JSNative)
 * @return (void)
 */
static void queue_run(JSContext* cx, JSValue owner, Str name, JSNative push) {
    const JSValue old = js_get(cx, owner, name), now = js_object(cx);
    const i64 n      = js_is_array(cx, old) ? js_length(cx, old) : 0;
    const JSValue fn = js_function(cx, S("push"), push, 1, 0, NULL);
    js_set(cx, now, S("push"), fn);
    js_set(cx, owner, name, now);
    for (i64 i = 0; i < n && i < 10000; i++) {
        const JSValue one = js_get_index(cx, old, (u32)i);
        call(cx, fn, 1, &one);
    }
}

/**
 * push of a queue of functions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue push_run(JSCall* c) {
    for (int i = 0; i < c->argc; i++)
        call(c->cx, c->argv[i], 0, NULL);
    return js_int(1);
}

/**
 * ga(...): run what waits for the counter, and say that the hit was sent.
 * @param c (JSCall*) capture 0: a tracker
 * @return (JSValue)
 */
static JSValue ga_fn(JSCall* c) {
    const JSValue tracker = js_closure_get(c->callee, 0), first = js_argn(c, 0),
                  last = c->argc ? c->argv[c->argc - 1] : JS_UNDEFINED;
    if (js_is_function(first))
        call(c->cx, first, 1, &tracker);
    else if (js_is_object(last))
        call_later(c->cx, js_get(c->cx, last, S("hitCallback")));
    return JS_UNDEFINED;
}

/**
 * Google Analytics: ga(), under the name the page has chosen, and _gaq.
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_analytics(JSContext* cx, JSValue global) {
    Arena a               = {0};
    const JSValue chosen  = js_get(cx, global, S("GoogleAnalyticsObject"));
    const Str name        = js_is_string(chosen) ? js_to_str(cx, chosen, &a) : S("ga");
    const JSValue tracker = methods(cx, js_object(cx), "get set send", GIVE_NOTHING);
    const JSValue old     = js_get(cx, global, name),
                  ga      = js_closure(cx, S("ga"), ga_fn, 0, 0, &tracker, 1);
    const JSValue waiting = js_is_object(old) ? js_get(cx, old, S("q")) : JS_UNDEFINED;
    kept_method(cx, ga, S("create"), tracker);
    kept_method(cx, ga, S("getByName"), tracker);
    methods(cx, ga, "getAll", GIVE_LIST);
    methods(cx, ga, "remove", GIVE_NOTHING);
    js_set(cx, ga, S("loaded"), JS_TRUE);
    js_put(cx, global, name, ga);
    const i64 n = js_is_array(cx, waiting) ? js_length(cx, waiting) : 0;
    for (i64 i = 0; i < n && i < 1000; i++) {
        const JSValue args = js_get_index(cx, waiting, (u32)i);
        JSValue argv[8];
        const i64 have = js_is_object(args) ? js_length(cx, args) : 0;
        int argc       = 0;
        for (; argc < have && argc < (int)ARRAY_LEN(argv); argc++)
            argv[argc] = js_get_index(cx, args, (u32)argc);
        call(cx, ga, argc, argv);
    }
    queue_run(cx, global, S("_gaq"), push_run);
    arena_free(&a);
}

/**
 * dataLayer.push(...): call what the page wants to be called after a tag.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue layer_push(JSCall* c) {
    for (int i = 0; i < c->argc; i++)
        if (js_is_object(c->argv[i])) {
            call_later(c->cx, js_get(c->cx, c->argv[i], S("eventCallback")));
            const JSValue last = js_get(c->cx, c->argv[i], S("2"));
            if (js_is_object(last))
                call_later(c->cx, js_get(c->cx, last, S("event_callback")));
        }
    return js_int(1);
}

/**
 * Google Tag Manager: the page is shown, and what waits for a tag goes on.
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_tags(JSContext* cx, JSValue global) {
    const JSValue layer = js_get(cx, global, S("dataLayer"));
    if (!js_is_array(cx, layer))
        return;
    const JSValue hide = js_get(cx, layer, S("hide"));
    if (js_is_object(hide))
        call(cx, js_get(cx, hide, S("end")), 0, NULL);
    js_set(cx, layer, S("push"), js_function(cx, S("push"), layer_push, 1, 0, NULL));
    const i64 n = js_length(cx, layer);
    for (i64 i = 0; i < n && i < 1000; i++) {
        const JSValue one = js_get_index(cx, layer, (u32)i);
        call(cx, js_get(cx, layer, S("push")), 1, &one);
    }
}

/**
 * googletag.defineSlot(path, size, id).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue slot_fn(JSCall* c) {
    const JSValue slot = js_object(c->cx);
    methods(c->cx, slot,
            "addService clearCategoryExclusions clearTargeting defineSizeMapping set "
            "setCategoryExclusion setClickUrl setCollapseEmptyDiv setConfig setForceSafeFrame "
            "setSafeFrameConfig setTargeting updateTargetingFromMap",
            GIVE_THIS);
    methods(c->cx, slot,
            "getAttributeKeys getCategoryExclusions getSizes getTargeting "
            "getTargetingKeys",
            GIVE_LIST);
    methods(c->cx, slot, "get getResponseInformation", GIVE_NULL);
    kept_method(c->cx, slot, S("getAdUnitPath"), js_argn(c, 0));
    kept_method(c->cx, slot, S("getSlotElementId"), js_argn(c, c->magic ? 1 : 2));
    return slot;
}

/**
 * googletag.sizeMapping().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue mapping_fn(JSCall* c) {
    const JSValue o = methods(c->cx, js_object(c->cx), "addSize", GIVE_THIS);
    return methods(c->cx, o, "build", GIVE_NULL);
}

/**
 * Google Publisher Tag: slots that stay empty.
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_gpt(JSContext* cx, JSValue global) {
    JSValue tag       = js_get(cx, global, S("googletag"));
    const JSValue ads = js_object(cx), other = js_object(cx);
    if (!js_is_object(tag)) {
        tag = js_object(cx);
        js_put(cx, global, S("googletag"), tag);
    }
    methods(
        cx, ads,
        "addEventListener clearCategoryExclusions clearTagForChildDirectedTreatment "
        "clearTargeting set setCategoryExclusion setCookieOptions setForceSafeFrame setLocation "
        "setPrivacySettings setPublisherProvidedId setRequestNonPersonalizedAds "
        "setSafeFrameConfig setTagForChildDirectedTreatment setTargeting setVideoContent",
        GIVE_THIS);
    methods(cx, ads,
            "clear collapseEmptyDivs defineOutOfPagePassback definePassback disableInitialLoad "
            "display enableAsyncRendering enableLazyLoad enableSingleRequest enableSyncRendering "
            "enableVideoAds refresh removeEventListener setCentering updateCorrelator",
            GIVE_NOTHING);
    methods(cx, ads, "getAttributeKeys getSlots getTargeting getTargetingKeys", GIVE_LIST);
    methods(cx, ads, "get", GIVE_NULL);
    methods(cx, ads, "isInitialLoadDisabled", GIVE_FALSE);
    methods(cx, other, "addEventListener setRefreshUnfilledSlots enableSyncLoading setContent",
            GIVE_THIS);
    kept_method(cx, tag, S("pubads"), ads);
    kept_method(cx, tag, S("companionAds"), other);
    kept_method(cx, tag, S("content"), other);
    js_set(cx, tag, S("defineSlot"), js_function(cx, S("defineSlot"), slot_fn, 3, 0, NULL));
    js_set(cx, tag, S("defineOutOfPageSlot"),
           js_function(cx, S("defineOutOfPageSlot"), slot_fn, 2, 1, NULL));
    js_set(cx, tag, S("sizeMapping"), js_function(cx, S("sizeMapping"), mapping_fn, 0, 0, NULL));
    methods(
        cx, tag,
        "destroySlots disablePublisherConsole display enableServices openConsole setAdIframeTitle "
        "setConfig",
        GIVE_NOTHING);
    methods(cx, tag, "getVersion", GIVE_TEXT);
    js_set(cx, tag, S("apiReady"), JS_TRUE);
    js_set(cx, tag, S("pubadsReady"), JS_TRUE);
    queue_run(cx, tag, S("cmd"), push_run);
}

/**
 * AdSense: the places stay empty.
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_adsense(JSContext* cx, JSValue global) {
    const JSValue o = methods(cx, js_object(cx), "push", GIVE_NOTHING);
    js_set(cx, o, S("loaded"), JS_TRUE);
    js_put(cx, global, S("adsbygoogle"), o);
}

/**
 * apstag.fetchBids(what, then): there are none.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue bids_fn(JSCall* c) {
    const JSValue none = js_array(c->cx, NULL, 0);
    call(c->cx, js_argn(c, 1), 1, &none);
    return JS_UNDEFINED;
}

/**
 * Amazon's auction.
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_apstag(JSContext* cx, JSValue global) {
    const JSValue o =
        methods(cx, js_object(cx), "init setDisplayBids renderImp rpa upa dpa", GIVE_NOTHING);
    methods(cx, o, "targetingKeys", GIVE_LIST);
    js_set(cx, o, S("fetchBids"), js_function(cx, S("fetchBids"), bids_fn, 2, 0, NULL));
    js_put(cx, global, S("apstag"), o);
}

/**
 * AdsLoader.addEventListener(type or types, listener, options, scope).
 * @param c (JSCall*) capture 0: the list
 * @return (JSValue)
 */
static JSValue ima_listen(JSCall* c) {
    const JSValue heard = js_closure_get(c->callee, 0), types = js_argn(c, 0);
    const bool many = js_is_array(c->cx, types);
    const i64 n     = many ? js_length(c->cx, types) : 1;
    for (i64 i = 0; i < n && i < 50; i++) {
        js_array_push(c->cx, heard, many ? js_get_index(c->cx, types, (u32)i) : types);
        js_array_push(c->cx, heard, js_argn(c, 1));
        js_array_push(c->cx, heard, js_argn(c, 3));
    }
    return JS_UNDEFINED;
}

/**
 * Tell the listeners of a loader that there are no ads: as after an empty answer of the server,
 * upon which a player goes on with the film.
 * @param c (JSCall*) captures: the list, the context of the request
 * @return (JSValue)
 */
static JSValue ima_none(JSCall* c) {
    JSContext* cx       = c->cx;
    const JSValue heard = js_closure_get(c->callee, 0), error = js_object(cx),
                  event = js_object(cx);
    kept_method(cx, error, S("getErrorCode"), js_int(1009));
    kept_method(cx, error, S("getVastErrorCode"), js_int(303));
    kept_method(cx, error, S("getType"), js_string(cx, S("adLoadError")));
    kept_method(cx, error, S("getMessage"), js_string(cx, S("The response has no ads.")));
    methods(cx, error, "getInnerError", GIVE_NULL);
    kept_method(cx, event, S("getError"), error);
    kept_method(cx, event, S("getUserRequestContext"), js_closure_get(c->callee, 1));
    js_set(cx, event, S("type"), js_string(cx, S("adError")));
    const JSValue want = js_string(cx, S("adError"));
    const i64 n        = js_length(cx, heard);
    for (i64 i = 0; i + 2 < n; i += 3)
        if (js_strict_equals(js_get_index(cx, heard, (u32)i), want)) {
            const JSValue fn = js_get_index(cx, heard, (u32)i + 1);
            if (js_is_function(fn))
                js_call(cx, fn, js_get_index(cx, heard, (u32)i + 2), 1, &event);
            if (js_has_exception(cx))
                js_take_exception(cx);
        }
    return JS_UNDEFINED;
}

/**
 * AdsLoader.requestAds(request, context).
 * @param c (JSCall*) capture 0: the list
 * @return (JSValue)
 */
static JSValue ima_request(JSCall* c) {
    const JSValue caps[] = {js_closure_get(c->callee, 0), js_argn(c, 1)};
    call_later(c->cx, js_closure(c->cx, S(""), ima_none, 0, 0, caps, 2));
    return JS_UNDEFINED;
}

/**
 * Give an object the settings of the player for ads.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (JSValue) o
 */
static JSValue ima_settings(JSContext* cx, JSValue o) {
    methods(cx, o,
            "setAutoPlayAdBreaks setCompanionBackfill setCookiesEnabled "
            "setDisableCustomPlaybackForIOS10Plus setFeatureFlags setLocale setNumRedirects "
            "setPlayerType setPlayerVersion setPpid setSessionId setVpaidAllowed setVpaidMode",
            GIVE_NOTHING);
    methods(cx, o, "isCookiesEnabled", GIVE_FALSE);
    methods(cx, o, "getLocale getPlayerType getPlayerVersion getPpid getCompanionBackfill",
            GIVE_TEXT);
    return methods(cx, o, "getNumRedirects", GIVE_ZERO);
}

enum { IMA_CONTAINER, IMA_LOADER, IMA_REQUEST, IMA_RENDERING, IMA_SETTINGS };

/**
 * new google.ima.AdsLoader(...) and its like.
 * @param c (JSCall*) magic: IMA_
 * @return (JSValue)
 */
static JSValue ima_new(JSCall* c) {
    JSContext* cx   = c->cx;
    const JSValue o = js_object(cx);
    if (c->magic == IMA_CONTAINER)
        methods(cx, o, "initialize destroy", GIVE_NOTHING);
    else if (c->magic == IMA_REQUEST)
        methods(cx, o, "setAdWillAutoPlay setAdWillPlayMuted setContinuousPlayback", GIVE_NOTHING);
    else if (c->magic == IMA_SETTINGS)
        ima_settings(cx, o);
    else if (c->magic == IMA_LOADER) {
        const JSValue heard = js_array(cx, NULL, 0);
        js_set(cx, o, S("addEventListener"),
               js_closure(cx, S("addEventListener"), ima_listen, 2, 0, &heard, 1));
        js_set(cx, o, S("requestAds"),
               js_closure(cx, S("requestAds"), ima_request, 2, 0, &heard, 1));
        methods(cx, o, "contentComplete destroy removeEventListener", GIVE_NOTHING);
        methods(cx, o, "getVersion", GIVE_TEXT);
        kept_method(cx, o, S("getSettings"), ima_settings(cx, js_object(cx)));
    }
    return o;
}

/**
 * The part of Google's interface for ads in films that pages build a player with. It answers each
 * request for ads with "there are none".
 * @param cx (JSContext*)
 * @param global (JSValue)
 * @return (void)
 */
static void begin_ima(JSContext* cx, JSValue global) {
    static const char* const events[] = {"AD_BREAK_READY",
                                         "adBreakReady",
                                         "AD_BUFFERING",
                                         "adBuffering",
                                         "AD_METADATA",
                                         "adMetadata",
                                         "AD_PROGRESS",
                                         "adProgress",
                                         "ALL_ADS_COMPLETED",
                                         "allAdsCompleted",
                                         "CLICK",
                                         "click",
                                         "COMPLETE",
                                         "complete",
                                         "CONTENT_PAUSE_REQUESTED",
                                         "contentPauseRequested",
                                         "CONTENT_RESUME_REQUESTED",
                                         "contentResumeRequested",
                                         "DURATION_CHANGE",
                                         "durationChange",
                                         "FIRST_QUARTILE",
                                         "firstQuartile",
                                         "IMPRESSION",
                                         "impression",
                                         "INTERACTION",
                                         "interaction",
                                         "LINEAR_CHANGED",
                                         "linearChanged",
                                         "LOADED",
                                         "loaded",
                                         "LOG",
                                         "log",
                                         "MIDPOINT",
                                         "midpoint",
                                         "PAUSED",
                                         "pause",
                                         "RESUMED",
                                         "resume",
                                         "SKIPPABLE_STATE_CHANGED",
                                         "skippableStateChanged",
                                         "SKIPPED",
                                         "skip",
                                         "STARTED",
                                         "start",
                                         "THIRD_QUARTILE",
                                         "thirdQuartile",
                                         "USER_CLOSE",
                                         "userClose",
                                         "VIDEO_CLICKED",
                                         "videoClicked",
                                         "VIDEO_ICON_CLICKED",
                                         "videoIconClicked",
                                         "VIEWABLE_IMPRESSION",
                                         "viewable_impression",
                                         "VOLUME_CHANGED",
                                         "volumeChange",
                                         "VOLUME_MUTED",
                                         "mute",
                                         NULL};
    static const char* const errors[] = {"AD_ERROR", "adError", NULL};
    static const char* const loaded[] = {"ADS_MANAGER_LOADED", "adsManagerLoaded", NULL};
    static const char* const kinds[]  = {"AD_LOAD", "adLoadError", "AD_PLAY", "adPlayError", NULL};
    static const char* const views[]  = {"FULLSCREEN", "fullscreen", "NORMAL", "normal", NULL};
    static const char* const parts[] = {"AD_ATTRIBUTION", "adAttribution", "COUNTDOWN", "countdown",
                                        NULL};

    static const struct {
        const char *name, *inner;
        const char* const* pairs;
    } sets[] = {{"AdEvent", "Type", events},
                {"AdErrorEvent", "Type", errors},
                {"AdsManagerLoadedEvent", "Type", loaded},
                {"AdError", "Type", kinds}};

    static const char* const made[] = {"AdDisplayContainer", "AdsLoader", "AdsRequest",
                                       "AdsRenderingSettings", "ImaSdkSettings"};
    JSValue google                  = js_get(cx, global, S("google"));
    const JSValue ima               = js_object(cx);
    if (!js_is_object(google)) {
        google = js_object(cx);
        js_put(cx, global, S("google"), google);
    }
    for (size_t i = 0; i < ARRAY_LEN(made); i++) {
        const Str name = str_c(made[i]);
        js_set(cx, ima, name,
               js_constructor(cx, name, ima_new, 0, (int)i, js_object(cx), JS_UNDEFINED));
    }
    for (size_t i = 0; i < ARRAY_LEN(sets); i++) {
        const JSValue o = js_object(cx);
        js_set(cx, o, str_c(sets[i].inner), texts(cx, js_object(cx), sets[i].pairs));
        js_set(cx, ima, str_c(sets[i].name), o);
    }
    js_set(cx, ima, S("ViewMode"), texts(cx, js_object(cx), views));
    js_set(cx, ima, S("UiElements"), texts(cx, js_object(cx), parts));
    const JSValue vpaid              = js_object(cx);
    static const char* const modes[] = {"DISABLED", "ENABLED", "INSECURE"};
    for (int i = 0; i < (int)ARRAY_LEN(modes); i++)
        js_set(cx, vpaid, str_c(modes[i]), js_int(i));
    js_set(cx, js_get(cx, ima, S("ImaSdkSettings")), S("VpaidMode"), vpaid);
    js_set(cx, ima, S("settings"), ima_settings(cx, js_object(cx)));
    js_set(cx, ima, S("VERSION"), js_string(cx, S("3.0.0")));
    js_set(cx, google, S("ima"), ima);
}
