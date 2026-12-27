#include "ext.h"
#include "engine.h"
#include <stdio.h>

typedef struct Call {
    u32 n;
    JSValue then;
} Call;

typedef struct Listener {
    u32 n;
    u64 port;
    char name[48];
    JSValue fn;
} Listener;

typedef struct Port {
    u64 n;
    JSValue obj;
} Port;

typedef struct Ask {
    u64 n;
    int waits;
} Ask;

struct ExtCtx {
    JSValue self;
    Web* w;
    JSContext* cx;
    JSRuntime* rt;
    ExtShared* sh;
    u32 id, next, nports;
    CtxKind kind;
    char base[80];
    JSValue* root;
    JSValue error;
    VEC(Call) calls;
    VEC(Listener) listeners;
    VEC(Port) ports;
    VEC(Ask) asks;
};

static CtxHost g_host;
static _Thread_local VEC(ExtCtx*) contexts;
static _Thread_local JSRuntime* class_rt;
static _Thread_local u32 class_id;

typedef struct ApiSpace {
    const char* name;
    ExtPerm perm;
    u8 kinds;
    const char *calls, *events;
} ApiSpace;

enum { OWN = CTX_PAGE | CTX_WORKER, ALL = OWN | CTX_SCRIPT, FREE = EP__N };

static const ApiSpace spaces[] = {
    {"runtime", FREE, OWN,
     "sendMessage connect= getURL= getManifest= getPlatformInfo getContexts openOptionsPage reload "
     "setUninstallURL requestUpdateCheck getBackgroundPage=",
     "onMessage onConnect onInstalled onStartup onSuspend onSuspendCanceled onUpdateAvailable "
     "onMessageExternal onConnectExternal onRestartRequired"},
    {"runtime", FREE, CTX_SCRIPT,
     "sendMessage connect= getURL= getManifest=", "onMessage onConnect"},
    {"extension", FREE, OWN,
     "getURL= getBackgroundPage= getViews= isAllowedFileSchemeAccess isAllowedIncognitoAccess", ""},
    {"extension", FREE, CTX_SCRIPT, "getURL=", ""},
    {"i18n", FREE, ALL, "getMessage= getUILanguage= getAcceptLanguages detectLanguage", ""},
    {"dom", FREE, ALL, "openOrClosedShadowRoot=", ""},
    {"storage", EP_STORAGE, ALL, "", "onChanged"},
    {"storage.local", EP_STORAGE, ALL, "get set remove clear getKeys getBytesInUse setAccessLevel",
     "onChanged"},
    {"storage.sync", EP_STORAGE, ALL, "get set remove clear getKeys getBytesInUse setAccessLevel",
     "onChanged"},
    {"storage.session", EP_STORAGE, ALL,
     "get set remove clear getKeys getBytesInUse setAccessLevel", "onChanged"},
    {"storage.managed", EP_STORAGE, ALL, "get getKeys getBytesInUse", "onChanged"},
    {"tabs", FREE, OWN,
     "query get getCurrent create update remove move reload duplicate goBack goForward discard "
     "highlight sendMessage connect= captureVisibleTab getZoom setZoom getZoomSettings "
     "setZoomSettings detectLanguage executeScript* insertCSS* removeCSS*",
     "onCreated onUpdated onActivated onRemoved onMoved onReplaced onHighlighted onAttached "
     "onDetached onZoomChange"},
    {"windows", FREE, OWN, "get getAll getCurrent getLastFocused create update remove",
     "onCreated onRemoved onFocusChanged onBoundsChanged"},
    {"scripting", EP_SCRIPTING, OWN,
     "executeScript insertCSS removeCSS registerContentScripts unregisterContentScripts "
     "getRegisteredContentScripts updateContentScripts",
     ""},
    {"action", FREE, OWN,
     "setIcon setTitle getTitle setBadgeText getBadgeText setBadgeBackgroundColor "
     "getBadgeBackgroundColor setBadgeTextColor getBadgeTextColor setPopup getPopup enable disable "
     "isEnabled openPopup getUserSettings",
     "onClicked onUserSettingsChanged"},
    {"contextMenus", EP_MENUS, OWN, "create= update remove removeAll", "onClicked"},
    {"commands", FREE, OWN, "getAll", "onCommand"},
    {"alarms", EP_ALARMS, OWN, "create get getAll clear clearAll", "onAlarm"},
    {"cookies", EP_COOKIES, OWN, "get getAll set remove getAllCookieStores", "onChanged"},
    {"permissions", FREE, OWN, "contains getAll request remove", "onAdded onRemoved"},
    {"notifications", EP_NOTIFY, OWN, "create update clear getAll getPermissionLevel",
     "onClicked onButtonClicked onClosed onPermissionLevelChanged onShowSettings"},
    {"declarativeNetRequest", EP_DNR, OWN,
     "updateEnabledRulesets getEnabledRulesets updateDynamicRules getDynamicRules "
     "updateSessionRules getSessionRules updateStaticRules getDisabledRuleIds "
     "getAvailableStaticRuleCount isRegexSupported testMatchOutcome setExtensionActionOptions "
     "getMatchedRules",
     "onRuleMatchedDebug"},
    {"webRequest", EP_WEB_REQUEST, OWN, "handlerBehaviorChanged",
     "onBeforeRequest onBeforeSendHeaders onSendHeaders onHeadersReceived onAuthRequired "
     "onBeforeRedirect onResponseStarted onCompleted onErrorOccurred onActionIgnored"},
    {"webNavigation", EP_WEB_NAV, OWN, "getFrame getAllFrames",
     "onBeforeNavigate onCommitted onDOMContentLoaded onCompleted onErrorOccurred "
     "onCreatedNavigationTarget onHistoryStateUpdated onReferenceFragmentUpdated onTabReplaced"},
    {"offscreen", EP_OFFSCREEN, OWN, "createDocument closeDocument hasDocument", ""},
    {"idle", EP_IDLE, OWN, "queryState setDetectionInterval getAutoLockDelay", "onStateChanged"},
    {"management", FREE, OWN, "getSelf", ""},
    {"history", EP_HISTORY, OWN, "search getVisits addUrl deleteUrl", "onVisited onVisitRemoved"},
    {"bookmarks", EP_BOOKMARKS, OWN, "getTree getChildren get getRecent search create remove",
     "onCreated onRemoved onChanged onMoved onChildrenReordered onImportBegan onImportEnded"},
    {"topSites", EP_TOP_SITES, OWN, "get", ""},
    {"sessions", EP_SESSIONS, OWN, "getRecentlyClosed restore getDevices", "onChanged"},
    {"search", EP_SEARCH, OWN, "query", ""},
    {"downloads", EP_DOWNLOADS, OWN, "download search", "onCreated onChanged onErased"},
    {"fontSettings", EP_FONTS, OWN, "getFontList", ""},
    {"privacy.network.networkPredictionEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.network.webRTCIPHandlingPolicy", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.services.passwordSavingEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.services.autofillEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.services.autofillAddressEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.services.autofillCreditCardEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
    {"privacy.websites.hyperlinkAuditingEnabled", EP_PRIVACY, OWN, "get set clear", "onChange"},
};

static const char* const words[][3] = {
    {"runtime", "OnInstalledReason", "install update chrome_update shared_module_update"},
    {"runtime", "ContextType",
     "TAB POPUP BACKGROUND OFFSCREEN_DOCUMENT SIDE_PANEL DEVELOPER_TOOLS"},
    {"runtime", "PlatformOs", "mac win android cros linux openbsd fuchsia"},
    {"runtime", "PlatformArch", "arm arm64 x86-32 x86-64 mips mips64"},
    {"scripting", "ExecutionWorld", "ISOLATED MAIN"},
    {"tabs", "TabStatus", "unloaded loading complete"},
    {"tabs", "MutedInfoReason", "user capture extension"},
    {"tabs", "WindowType", "normal popup panel app devtools"},
    {"windows", "WindowType", "normal popup panel app devtools"},
    {"windows", "WindowState", "normal minimized maximized fullscreen locked-fullscreen"},
    {"windows", "CreateType", "normal popup panel"},
    {"contextMenus", "ContextType",
     "all page frame selection link editable image video audio launcher browser_action page_action "
     "action"},
    {"contextMenus", "ItemType", "normal checkbox radio separator"},
    {"storage", "AccessLevel", "TRUSTED_CONTEXTS TRUSTED_AND_UNTRUSTED_CONTEXTS"},
    {"idle", "IdleState", "active idle locked"},
    {"notifications", "TemplateType", "basic image list progress"},
    {"notifications", "PermissionLevel", "granted denied"},
    {"offscreen", "Reason",
     "TESTING AUDIO_PLAYBACK IFRAME_SCRIPTING DOM_SCRAPING BLOBS DOM_PARSER USER_MEDIA "
     "DISPLAY_MEDIA WEB_RTC CLIPBOARD LOCAL_STORAGE WORKERS BATTERY_STATUS MATCH_MEDIA "
     "GEOLOCATION"},
    {"declarativeNetRequest", "RuleActionType",
     "block redirect allow upgradeScheme modifyHeaders allowAllRequests"},
    {"declarativeNetRequest", "HeaderOperation", "append set remove"},
    {"declarativeNetRequest", "DomainType", "firstParty thirdParty"},
    {"declarativeNetRequest", "RequestMethod",
     "connect delete get head options patch post put other"},
    {"declarativeNetRequest", "ResourceType",
     "main_frame sub_frame stylesheet script image font object xmlhttprequest ping csp_report "
     "media "
     "websocket webtransport webbundle other"},
    {"webRequest", "ResourceType",
     "main_frame sub_frame stylesheet script image font object xmlhttprequest ping csp_report "
     "media "
     "websocket webbundle other"},
    {"webRequest", "OnBeforeRequestOptions", "blocking requestBody extraHeaders"},
    {"webRequest", "OnBeforeSendHeadersOptions", "requestHeaders blocking extraHeaders"},
    {"webRequest", "OnSendHeadersOptions", "requestHeaders extraHeaders"},
    {"webRequest", "OnHeadersReceivedOptions", "blocking responseHeaders extraHeaders"},
    {"webRequest", "OnCompletedOptions", "responseHeaders extraHeaders"},
};

static const struct {
    const char *space, *name;
    int value;
} numbers[] = {
    {"tabs", "TAB_ID_NONE", -1},
    {"tabs", "TAB_INDEX_NONE", -1},
    {"tabs", "MAX_CAPTURE_VISIBLE_TAB_CALLS_PER_SECOND", 2},
    {"windows", "WINDOW_ID_NONE", -1},
    {"windows", "WINDOW_ID_CURRENT", -2},
    {"storage.local", "QUOTA_BYTES", 10485760},
    {"storage.session", "QUOTA_BYTES", 10485760},
    {"storage.sync", "QUOTA_BYTES", 102400},
    {"storage.sync", "QUOTA_BYTES_PER_ITEM", 8192},
    {"storage.sync", "MAX_ITEMS", 512},
    {"storage.sync", "MAX_WRITE_OPERATIONS_PER_MINUTE", 120},
    {"storage.sync", "MAX_WRITE_OPERATIONS_PER_HOUR", 1800},
    {"contextMenus", "ACTION_MENU_TOP_LEVEL_LIMIT", 6},
    {"webRequest", "MAX_HANDLER_BEHAVIOR_CHANGED_CALLS_PER_10_MINUTES", 20},
    {"declarativeNetRequest", "GUARANTEED_MINIMUM_STATIC_RULES", 30000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_DYNAMIC_RULES", 30000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_UNSAFE_DYNAMIC_RULES", 5000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_SESSION_RULES", 5000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_UNSAFE_SESSION_RULES", 5000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_DYNAMIC_AND_SESSION_RULES", 30000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_REGEX_RULES", 1000},
    {"declarativeNetRequest", "MAX_NUMBER_OF_STATIC_RULESETS", 100},
    {"declarativeNetRequest", "MAX_NUMBER_OF_ENABLED_STATIC_RULESETS", 50},
};

/**
 * Make a message.
 * @param kind (WireKind)
 * @param ctx (u32)
 * @param n (u64)
 * @param name (Str)
 * @param body (Str)
 * @return (ExtWire*) one block for free()
 */
ExtWire* wire_new(WireKind kind, u32 ctx, u64 n, Str name, Str body) {
    ExtWire* m = xmalloc(sizeof *m + name.n + body.n + 1);
    char* text = (char*)(m + 1);
    if (name.n)
        memcpy(text, name.p, name.n);
    if (body.n)
        memcpy(text + name.n, body.p, body.n);
    text[name.n + body.n] = 0;
    *m      = (ExtWire){.kind = (u8)kind, .ctx = ctx, .n = n, .name = str_n(text, name.n)};
    m->body = str_n(text + name.n, body.n);
    return m;
}

/**
 * Find a context of this thread.
 * @param id (u32)
 * @return (ExtCtx*) or NULL
 */
static ExtCtx* ctx_find(u32 id) {
    for (size_t i = 0; i < contexts.n; i++)
        if (contexts.p[i]->id == id)
            return contexts.p[i];
    return NULL;
}

/**
 * Return the number of a context.
 * @param c (const ExtCtx*)
 * @return (u32)
 */
u32 ctx_id(const ExtCtx* c) { return c->id; }

/**
 * Mark what a context holds.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void ctx_trace(JSTracer* t, void* p) {
    ExtCtx* c = p;
    js_trace(t, c->error);
    for (size_t i = 0; i < c->calls.n; i++)
        js_trace(t, c->calls.p[i].then);
    for (size_t i = 0; i < c->listeners.n; i++)
        js_trace(t, c->listeners.p[i].fn);
    for (size_t i = 0; i < c->ports.n; i++)
        js_trace(t, c->ports.p[i].obj);
}

/**
 * Free a context that no function refers to any more.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void ctx_finalize(JSRuntime* rt, void* p) {
    ExtCtx* c = p;
    UNUSED(rt);
    for (size_t i = 0; i < contexts.n; i++)
        if (contexts.p[i] == c) {
            vec_remove(&contexts, i);
            break;
        }
    vec_free(&c->calls);
    vec_free(&c->listeners);
    vec_free(&c->ports);
    vec_free(&c->asks);
    shared_unref(c->sh);
    free(c);
}

static const JSClassDef ctx_class = {
    .name = "Object", .finalize = ctx_finalize, .trace = ctx_trace};

/**
 * Close a context: its functions throw from now on, and nothing reaches its listeners.
 * @param c (ExtCtx*)
 * @return (void)
 */
void ctx_close(ExtCtx* c) {
    if (!c->w)
        return;
    js_unroot(c->rt, c->root);
    c->w           = NULL;
    c->calls.n     = 0;
    c->listeners.n = 0;
    c->ports.n     = 0;
    for (size_t i = 0; i < contexts.n; i++)
        if (contexts.p[i] == c) {
            vec_remove(&contexts, i);
            break;
        }
    if (!contexts.n)
        vec_free(&contexts);
}

/**
 * Say who has the contexts of this program.
 * @param h (const CtxHost*)
 * @return (void)
 */
void ctx_host(const CtxHost* h) { g_host = *h; }

/**
 * The browser ends, and the engine of this thread with it: the next one may have the same address.
 * @return (void)
 */
void ctx_end(void) { class_rt = NULL; }

/**
 * Return the context of a function of the chrome object; throws when it is closed.
 * @param c (const JSCall*)
 * @return (ExtCtx*) or NULL
 */
static ExtCtx* ctx_of(const JSCall* c) {
    ExtCtx* x = js_opaque(js_closure_get(c->callee, 0), class_id);
    if (x && x->w && !atomic_load(&x->sh->gone))
        return x;
    js_throw_error(c->cx, JS_ERROR, "Extension context invalidated.");
    return NULL;
}

/**
 * Return a text that a function carries.
 * @param c (const JSCall*)
 * @param i (int)
 * @param out (char*) room for 64
 * @return (Str)
 */
static Str carried(const JSCall* c, int i, char* out) {
    Arena a = {0};
    Str s   = js_to_str(c->cx, js_closure_get(c->callee, i), &a);
    s.n     = MIN(s.n, 63);
    memcpy(out, s.p, s.n);
    out[s.n] = 0;
    arena_free(&a);
    return str_n(out, s.n);
}

/**
 * Send a message to the browser.
 * @param c (ExtCtx*)
 * @param kind (WireKind)
 * @param n (u64)
 * @param name (Str)
 * @param body (Str)
 * @return (void)
 */
static void send(ExtCtx* c, WireKind kind, u64 n, Str name, Str body) {
    g_host.up(wire_new(kind, c->id, n, name, body));
}

/**
 * Append a value as JSON; nothing for undefined and what JSON does not have.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (bool) false when it threw
 */
static bool to_json(JSContext* cx, JSValue v, Buf* out) {
    Arena a   = {0};
    JSValue s = js_json_stringify(cx, v);
    if (js_is_string(s))
        buf_puts(out, js_to_str(cx, s, &a));
    arena_free(&a);
    return !js_is_exception(s);
}

/**
 * Find a listener by its function.
 * @param c (ExtCtx*)
 * @param port (u64)
 * @param name (Str)
 * @param fn (JSValue)
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t listener_find(ExtCtx* c, u64 port, Str name, JSValue fn) {
    for (size_t i = 0; i < c->listeners.n; i++)
        if (c->listeners.p[i].port == port && str_eq(str_c(c->listeners.p[i].name), name) &&
            c->listeners.p[i].fn == fn)
            return i;
    return SIZE_MAX;
}

/**
 * Return the port that the event of a function belongs to.
 * @param k (const JSCall*)
 * @return (u64) 0 for an event of the chrome object
 */
static u64 event_port(const JSCall* k) { return (u64)js_as_number(js_closure_get(k->callee, 2)); }

/**
 * Event.addListener(function, ...options): the browser hears of it unless it is about a port.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue ev_add(JSCall* k) {
    char name[64];
    ExtCtx* c  = ctx_of(k);
    JSValue fn = js_argn(k, 0);
    if (!c)
        return JS_EXCEPTION;
    if (!js_is_function(fn))
        return js_throw_error(k->cx, JS_TYPE_ERROR, "The listener must be a function.");
    Str event      = carried(k, 1, name);
    const u64 port = event_port(k);
    if (listener_find(c, port, event, fn) != SIZE_MAX)
        return JS_UNDEFINED;
    Listener l = {.n = ++c->next, .port = port, .fn = fn};
    snprintf(l.name, sizeof l.name, "%s", name);
    Buf rest = {0};
    if (!port && to_json(k->cx, js_array(k->cx, k->argv + 1, (u32)MAX(k->argc - 1, 0)), &rest))
        send(c, WIRE_LISTEN, l.n, event, buf_str(&rest));
    buf_free(&rest);
    vec_push(&c->listeners, l);
    return js_has_exception(k->cx) ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * Event.removeListener(function).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue ev_remove(JSCall* k) {
    char name[64];
    ExtCtx* c = ctx_of(k);
    if (!c)
        return JS_EXCEPTION;
    const size_t i = listener_find(c, event_port(k), carried(k, 1, name), js_argn(k, 0));
    if (i == SIZE_MAX)
        return JS_UNDEFINED;
    if (!c->listeners.p[i].port)
        send(c, WIRE_UNLISTEN, c->listeners.p[i].n, S(""), S(""));
    vec_remove(&c->listeners, i);
    return JS_UNDEFINED;
}

/**
 * Event.hasListener(function), or hasListeners() with magic 1.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue ev_has(JSCall* k) {
    char name[64];
    ExtCtx* c = ctx_of(k);
    if (!c)
        return JS_EXCEPTION;
    Str event = carried(k, 1, name);
    if (!k->magic)
        return js_bool(listener_find(c, event_port(k), event, js_argn(k, 0)) != SIZE_MAX);
    for (size_t i = 0; i < c->listeners.n; i++)
        if (c->listeners.p[i].port == event_port(k) && str_eq(str_c(c->listeners.p[i].name), event))
            return JS_TRUE;
    return JS_FALSE;
}

/**
 * Define a function that knows its context and up to two more values.
 * @param c (ExtCtx*)
 * @param obj (JSValue)
 * @param name (Str)
 * @param fn (JSNative)
 * @param a (JSValue)
 * @param b (JSValue)
 * @param magic (int)
 * @return (void)
 */
static void put_fn(ExtCtx* c, JSValue obj, Str name, JSNative fn, JSValue a, JSValue b, int magic) {
    const JSValue caps[] = {c->self, a, b};
    js_put(c->cx, obj, name, js_closure(c->cx, name, fn, 0, magic, caps, 3));
}

/**
 * Make an event object.
 * @param c (ExtCtx*)
 * @param name (Str) with its namespace
 * @param port (u64) 0 for an event of the chrome object
 * @return (JSValue)
 */
static JSValue event_new(ExtCtx* c, Str name, u64 port) {
    JSValue obj = js_object(c->cx), n = js_string(c->cx, name), p = js_number((f64)port);
    put_fn(c, obj, S("addListener"), ev_add, n, p, 0);
    put_fn(c, obj, S("removeListener"), ev_remove, n, p, 0);
    put_fn(c, obj, S("hasListener"), ev_has, n, p, 0);
    put_fn(c, obj, S("hasListeners"), ev_has, n, p, 1);
    return obj;
}

/**
 * Port.postMessage(value).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue port_post(JSCall* k) {
    ExtCtx* c   = ctx_of(k);
    const u64 n = c ? (u64)js_as_number(js_closure_get(k->callee, 1)) : 0;
    size_t i    = 0;
    if (!c)
        return JS_EXCEPTION;
    while (i < c->ports.n && c->ports.p[i].n != n)
        i++;
    if (i == c->ports.n)
        return js_throw_error(k->cx, JS_ERROR, "Attempting to use a disconnected port object");
    Buf b = {0};
    if (to_json(k->cx, js_argn(k, 0), &b))
        send(c, WIRE_SAY, n, S(""), b.n ? buf_str(&b) : S("null"));
    buf_free(&b);
    return js_has_exception(k->cx) ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * Forget a port and its listeners.
 * @param c (ExtCtx*)
 * @param n (u64)
 * @return (bool) false when it was closed before
 */
static bool port_drop(ExtCtx* c, u64 n) {
    for (size_t i = c->listeners.n; i-- > 0;)
        if (c->listeners.p[i].port == n)
            vec_remove(&c->listeners, i);
    for (size_t i = 0; i < c->ports.n; i++)
        if (c->ports.p[i].n == n) {
            vec_remove(&c->ports, i);
            return true;
        }
    return false;
}

/**
 * Port.disconnect().
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue port_close(JSCall* k) {
    ExtCtx* c   = ctx_of(k);
    const u64 n = c ? (u64)js_as_number(js_closure_get(k->callee, 1)) : 0;
    if (!c)
        return JS_EXCEPTION;
    if (port_drop(c, n))
        send(c, WIRE_HANGUP, n, S(""), S(""));
    return JS_UNDEFINED;
}

/**
 * Make a port object.
 * @param c (ExtCtx*)
 * @param n (u64)
 * @param name (JSValue)
 * @param sender (JSValue) JS_UNDEFINED on the side that opened it
 * @return (JSValue)
 */
static JSValue port_new(ExtCtx* c, u64 n, JSValue name, JSValue sender) {
    JSValue obj = js_object(c->cx), num = js_number((f64)n);
    js_put(c->cx, obj, S("name"), name);
    if (!js_is_undefined(sender))
        js_put(c->cx, obj, S("sender"), sender);
    js_put(c->cx, obj, S("onMessage"), event_new(c, S("message"), n));
    js_put(c->cx, obj, S("onDisconnect"), event_new(c, S("disconnect"), n));
    put_fn(c, obj, S("postMessage"), port_post, num, JS_UNDEFINED, 0);
    put_fn(c, obj, S("disconnect"), port_close, num, JS_UNDEFINED, 0);
    vec_push(&c->ports, (Port){n, obj});
    return obj;
}

/**
 * runtime.connect(id?, info?) and tabs.connect(tab, info?): the port is there at once.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_connect(JSCall* k) {
    char name[64];
    ExtCtx* c = ctx_of(k);
    if (!c)
        return JS_EXCEPTION;
    const u64 n  = port_number(c->id, ++c->nports);
    JSValue info = js_argn(k, k->argc > 1 ? 1 : 0), label = JS_UNDEFINED;
    if (js_is_object(info))
        label = js_get(k->cx, info, S("name"));
    if (js_is_exception(label))
        return JS_EXCEPTION;
    Buf args = {0};
    if (to_json(k->cx, js_array(k->cx, k->argv, (u32)k->argc), &args))
        send(c, WIRE_CALL, n, carried(k, 1, name), buf_str(&args));
    buf_free(&args);
    return port_new(c, n, js_is_string(label) ? label : js_string(k->cx, S("")), JS_UNDEFINED);
}

/**
 * Handle a rejection nobody wants to hear of.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue done_nothing(JSCall* k) {
    UNUSED(k);
    return JS_UNDEFINED;
}

/**
 * Return the pixels of an ImageData object as {w, h, rgba} with the bytes in hexadecimal.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue) JS_UNDEFINED when it is none
 */
static JSValue pixels_of(JSContext* cx, JSValue v) {
    u8* p    = NULL;
    size_t n = 0;
    i32 w = 0, h = 0;
    if (!js_is_object(v) || !js_buffer_bytes(js_get(cx, v, S("data")), &p, &n, NULL, NULL) ||
        !js_to_i32(cx, js_get(cx, v, S("width")), &w) ||
        !js_to_i32(cx, js_get(cx, v, S("height")), &h) || w <= 0 || h <= 0 || w > 256 || h > 256 ||
        n < (size_t)w * (size_t)h * 4)
        return JS_UNDEFINED;
    Buf hex     = {0};
    JSValue out = js_object(cx);
    buf_reserve(&hex, n * 2);
    for (size_t i = 0; i < (size_t)w * (size_t)h * 4; i++) {
        buf_putc(&hex, "0123456789abcdef"[p[i] >> 4]);
        buf_putc(&hex, "0123456789abcdef"[p[i] & 15]);
    }
    js_put(cx, out, S("w"), js_int(w));
    js_put(cx, out, S("h"), js_int(h));
    js_put(cx, out, S("rgba"), js_string(cx, buf_str(&hex)));
    buf_free(&hex);
    return out;
}

/**
 * Replace what JSON cannot carry in the first argument of a call: the function of executeScript by
 * its text, pictures by their pixels.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue plain_argument(JSContext* cx, Str name, JSValue v) {
    const bool icon = str_ends(name, S(".setIcon"));
    if (!js_is_object(v) || (!icon && !str_eq(name, S("scripting.executeScript"))))
        return v;
    JSValue out = js_object(cx), keys = js_own_keys(cx, v);
    for (i64 i = 0, n = js_length(cx, keys); i < n; i++) {
        JSValue key = js_get_index(cx, keys, (u32)i);
        js_set_v(cx, out, key, js_get_v(cx, v, key));
    }
    JSValue fn = js_get(cx, v, S("func"));
    if (js_is_undefined(fn))
        fn = js_get(cx, v, S("function"));
    if (js_is_function(fn))
        js_put(cx, out, S("func"), js_to_string(cx, fn));
    JSValue data = js_get(cx, v, S("imageData"));
    if (!icon || !js_is_object(data))
        return out;
    JSValue one = pixels_of(cx, data), list = js_array(cx, NULL, 0);
    keys = js_is_undefined(one) ? js_own_keys(cx, data) : js_array(cx, NULL, 0);
    for (i64 i = 0, n = js_length(cx, keys); i < n && i < 16; i++) {
        JSValue x = pixels_of(cx, js_get_v(cx, data, js_get_index(cx, keys, (u32)i)));
        if (!js_is_undefined(x))
            js_array_push(cx, list, x);
    }
    if (!js_is_undefined(one))
        js_array_push(cx, list, one);
    js_put(cx, out, S("imageData"), list);
    return out;
}

/**
 * Send a call to the browser.
 * @param k (JSCall*)
 * @param c (ExtCtx*)
 * @param name (Str)
 * @param argv (const JSValue*)
 * @param argc (int)
 * @return (JSValue) a promise, or undefined when the last argument is a callback
 */
static JSValue call_browser(JSCall* k, ExtCtx* c, Str name, const JSValue* argv, int argc) {
    JSValue then = argc && js_is_function(argv[argc - 1]) ? argv[argc - 1] : JS_UNDEFINED;
    JSValue args = js_array(k->cx, NULL, 0);
    Buf body     = {0};
    argc -= !js_is_undefined(then);
    for (int i = 0; i < argc; i++)
        js_array_push(k->cx, args, i ? argv[i] : plain_argument(k->cx, name, argv[i]));
    if (js_has_exception(k->cx) || !to_json(k->cx, args, &body)) {
        buf_free(&body);
        return JS_EXCEPTION;
    }
    JSValue result = JS_UNDEFINED;
    if (js_is_undefined(then)) {
        then = result = js_promise_new(k->cx);
        if (c->sh->m.version < 3)
            js_promise_then(k->cx, then, JS_UNDEFINED,
                            js_function(k->cx, S(""), done_nothing, 0, 0, NULL));
    }
    vec_push(&c->calls, (Call){++c->next, then});
    send(c, WIRE_CALL, c->next, name, buf_str(&body));
    buf_free(&body);
    return result;
}

/**
 * Any function that the browser carries out.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_call(JSCall* k) {
    char name[64];
    ExtCtx* c = ctx_of(k);
    return c ? call_browser(k, c, carried(k, 1, name), k->argv, k->argc) : JS_EXCEPTION;
}

/**
 * runtime.getURL(path).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_url(JSCall* k) {
    ExtCtx* c = ctx_of(k);
    Arena a   = {0};
    Buf b     = {0};
    if (!c)
        return JS_EXCEPTION;
    Str path = js_to_str(k->cx, js_argn(k, 0), &a);
    buf_puts(&b, str_c(c->base));
    buf_puts(&b, str_starts(path, S("/")) ? S("") : S("/"));
    buf_puts(&b, path);
    JSValue v = js_has_exception(k->cx) ? JS_EXCEPTION : js_string(k->cx, buf_str(&b));
    buf_free(&b);
    arena_free(&a);
    return v;
}

/**
 * runtime.getManifest().
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_manifest(JSCall* k) {
    ExtCtx* c = ctx_of(k);
    return c ? js_json_parse(k->cx, c->sh->m.text) : JS_EXCEPTION;
}

typedef struct TextList {
    Arena a;
    Str s[9];
    int n;
} TextList;

/**
 * Collect a substitution of a message.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*) a TextList
 * @return (bool)
 */
static bool add_text_item(JSContext* cx, JSValue item, void* ud) {
    TextList* l = ud;

    if (l->n < 9)
        l->s[l->n++] = js_to_str(cx, item, &l->a);
    return !js_has_exception(cx);
}

/**
 * i18n.getMessage(name, substitutions?).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_message(JSCall* k) {
    struct {
        Arena a;
        Str s[9];
        int n;
    } l = {0};

    ExtCtx* c = ctx_of(k);
    Buf b     = {0};
    if (!c)
        return JS_EXCEPTION;
    JSValue subs = js_argn(k, 1);
    if (js_is_array(k->cx, subs))
        js_iterate(k->cx, subs, add_text_item, &l);
    else if (!js_is_nullish(subs))
        add_text_item(k->cx, subs, &l);
    manifest_message(&c->sh->m.messages, js_to_str(k->cx, js_argn(k, 0), &l.a), l.s, l.n, &b);
    JSValue v = js_has_exception(k->cx) ? JS_EXCEPTION : js_string(k->cx, buf_str(&b));
    buf_free(&b);
    arena_free(&l.a);
    return v;
}

/**
 * i18n.getUILanguage().
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_language(JSCall* k) { return js_string(k->cx, S("en-US")); }

/**
 * dom.openOrClosedShadowRoot(element).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_shadow(JSCall* k) {
    ExtCtx* c = ctx_of(k);
    Node* n   = web_unwrap_node(js_argn(k, 0));
    if (!c)
        return JS_EXCEPTION;
    if (!n || n->type != NODE_ELEMENT)
        return js_throw_error(k->cx, JS_TYPE_ERROR, "The argument must be an element.");
    return web_wrap_node(c->w, ((Element*)n)->shadow);
}

/**
 * extension.getBackgroundPage(), or with magic 1 runtime.getBackgroundPage(callback?).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_background(JSCall* k) {
    ExtCtx* c = ctx_of(k);
    Web* w    = NULL;
    if (!c)
        return JS_EXCEPTION;
    JSValue v = g_host.windows && g_host.windows(c->sh->id, S("background"), &w, 1)
                    ? js_global(web_context(w))
                    : JS_NULL;
    if (k->magic == 0)
        return v;
    if (js_is_function(js_argn(k, 0)))
        return js_call(k->cx, js_argn(k, 0), JS_UNDEFINED, 1, &v);
    return js_promise_resolve(k->cx, v);
}

/**
 * extension.getViews({type?}).
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_views(JSCall* k) {
    ExtCtx* c = ctx_of(k);
    Web* w[32];
    Arena a = {0};
    if (!c)
        return JS_EXCEPTION;
    JSValue out = js_array(k->cx, NULL, 0), info = js_argn(k, 0);
    JSValue type   = js_is_object(info) ? js_get(k->cx, info, S("type")) : JS_UNDEFINED;
    const Str kind = js_is_string(type) ? js_to_str(k->cx, type, &a) : S("");
    const int n    = g_host.windows ? g_host.windows(c->sh->id, kind, w, 32) : 0;
    for (int i = 0; i < n; i++)
        js_array_push(k->cx, out, js_global(web_context(w[i])));
    arena_free(&a);
    return out;
}

/**
 * contextMenus.create(properties, callback?), which returns the id at once.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue do_menu(JSCall* k) {
    ExtCtx* c    = ctx_of(k);
    JSValue info = js_argn(k, 0);
    if (!c)
        return JS_EXCEPTION;
    if (!js_is_object(info))
        return js_throw_error(k->cx, JS_TYPE_ERROR, "The first argument must be an object.");
    JSValue id = js_get(k->cx, info, S("id"));
    if (js_is_nullish(id)) {
        id = js_int((i32)++c->next);
        js_set(k->cx, info, S("id"), id);
    }
    call_browser(k, c, S("contextMenus.create"), k->argv, k->argc);
    return js_has_exception(k->cx) ? JS_EXCEPTION : id;
}

static const struct {
    const char* name;
    JSNative fn;
    int magic;
} here[] = {{"getURL", do_url, 0},
            {"getManifest", do_manifest, 0},
            {"getMessage", do_message, 0},
            {"getUILanguage", do_language, 0},
            {"openOrClosedShadowRoot", do_shadow, 0},
            {"getViews", do_views, 0},
            {"connect", do_connect, 0},
            {"create", do_menu, 0}};

static JSValue make_space(ExtCtx* c, Str name);

/**
 * Take the next word off a list.
 * @param s (Str*)
 * @return (Str) empty at the end
 */
static Str next_word(Str* s) {
    *s       = str_trim(*s);
    size_t n = 0;
    while (n < s->n && s->p[n] != ' ')
        n++;
    Str w = str_sub(*s, 0, n);
    *s    = str_sub(*s, n, s->n);
    return w;
}

/**
 * Tell whether a context can have a namespace at some time.
 * @param c (const ExtCtx*)
 * @param s (const ApiSpace*)
 * @param now (bool) or has it now
 * @return (bool)
 */
static bool space_open(const ExtCtx* c, const ApiSpace* s, bool now) {
    const u64 perms = now ? atomic_load(&c->sh->perms) : c->sh->m.perms | c->sh->m.optional;
    u64 want        = s->perm == EP__N ? 0 : EPB_OF(s->perm);
    if (s->perm == EP_DNR)
        want |= EPB(DNR_HOSTS);
    if (!strcmp(s->name, "action") && !c->sh->m.action)
        return false;
    return s->kinds & c->kind && (!want || perms & want);
}

/**
 * Getter of a part of the chrome object, made when it is first looked at and allowed.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue get_space(JSCall* k) {
    char name[64];
    ExtCtx* c = js_opaque(js_closure_get(k->callee, 0), class_id);
    if (!c || !c->w)
        return JS_UNDEFINED;
    Str full  = carried(k, 1, name);
    JSValue v = make_space(c, full);
    if (js_is_undefined(v))
        return v;
    size_t at = full.n;
    while (at && full.p[at - 1] != '.')
        at--;
    js_define(k->cx, js_closure_get(k->callee, 2), str_sub(full, at, full.n), v,
              JS_ENUMERABLE | JS_CONFIGURABLE | JS_WRITABLE);
    return v;
}

/**
 * Getter of runtime.lastError.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue get_error(JSCall* k) {
    const ExtCtx* c = js_opaque(js_closure_get(k->callee, 0), class_id);
    return c && c->error ? c->error : JS_UNDEFINED;
}

/**
 * Add the functions and events of a row of the table.
 * @param c (ExtCtx*)
 * @param obj (JSValue)
 * @param s (const ApiSpace*)
 * @param prefix (Str) what the browser calls it
 * @return (void)
 */
static void put_members(ExtCtx* c, JSValue obj, const ApiSpace* s, Str prefix) {
    char full[96];
    for (int events = 0; events < 2; events++) {
        Str list = str_c(events ? s->events : s->calls);
        for (Str w = next_word(&list); w.n; w = next_word(&list)) {
            const char mark = strchr("=*", w.p[w.n - 1]) ? w.p[w.n - 1] : 0;
            w.n -= mark != 0;
            if (mark == '*' && c->sh->m.version > 2)
                continue;
            snprintf(full, sizeof full, STR_FMT "." STR_FMT, STR_ARG(prefix), STR_ARG(w));
            JSNative fn = do_call;
            int magic   = 0;
            for (size_t i = 0; mark == '=' && i < ARRAY_LEN(here); i++)
                if (str_eq(str_c(here[i].name), w)) {
                    fn    = here[i].fn;
                    magic = here[i].magic;
                }
            if (mark == '=' && str_eq(w, S("getBackgroundPage"))) {
                fn    = do_background;
                magic = str_eq(prefix, S("runtime"));
            }
            if (events)
                js_put(c->cx, obj, w, event_new(c, str_c(full), 0));
            else
                put_fn(c, obj, w, fn, js_string(c->cx, str_c(full)), JS_UNDEFINED, magic);
        }
    }
}

static const char* const late[] = {"sendNativeMessage", "connectNative"};

/**
 * Getter of a function in `late`, for extensions that ask for the permission later.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue get_late(JSCall* k) {
    ExtCtx* c = js_opaque(js_closure_get(k->callee, 0), class_id);
    if (!c || !c->w || !(atomic_load(&c->sh->perms) & EPB(NATIVE)))
        return JS_UNDEFINED;
    JSValue obj = js_closure_get(k->callee, 1);
    for (size_t i = 0; i < ARRAY_LEN(late); i++) {
        char full[48];
        snprintf(full, sizeof full, "runtime.%s", late[i]);
        const JSValue caps[] = {c->self, js_string(k->cx, str_c(full)), JS_UNDEFINED};
        JSValue fn = js_closure(k->cx, str_c(late[i]), i ? do_connect : do_call, 0, 0, caps, 3);
        js_define(k->cx, obj, str_c(late[i]), fn, JS_ENUMERABLE | JS_CONFIGURABLE | JS_WRITABLE);
    }
    return js_get(k->cx, obj, str_c(late[k->magic]));
}

/**
 * Add the constants of a namespace.
 * @param c (ExtCtx*)
 * @param obj (JSValue)
 * @param name (Str)
 * @return (void)
 */
static void put_constants(ExtCtx* c, JSValue obj, Str name) {
    for (size_t i = 0; i < ARRAY_LEN(numbers); i++)
        if (str_eq(str_c(numbers[i].space), name))
            js_put(c->cx, obj, str_c(numbers[i].name), js_int(numbers[i].value));
    for (size_t i = 0; i < ARRAY_LEN(words); i++) {
        if (!str_eq(str_c(words[i][0]), name))
            continue;
        JSValue o = js_object(c->cx);
        Str list  = str_c(words[i][2]);
        for (Str w = next_word(&list); w.n; w = next_word(&list)) {
            char key[48];
            size_t n = 0;
            for (size_t k = 0; k < w.n && n + 2 < sizeof key; k++) {
                if (k && w.p[k] >= 'A' && w.p[k] <= 'Z' && w.p[k - 1] >= 'a')
                    key[n++] = '_';
                key[n++] = w.p[k] == '-' ? '_' : (char)(w.p[k] >= 'a' ? w.p[k] - 32 : w.p[k]);
            }
            js_put(c->cx, o, str_n(key, n), js_string(c->cx, w));
        }
        js_put(c->cx, obj, str_c(words[i][1]), o);
    }
}

/**
 * Define the parts below a namespace, to be made on demand.
 * @param c (ExtCtx*)
 * @param obj (JSValue)
 * @param name (Str) empty for the chrome object itself
 * @return (bool) false when there are none
 */
static bool put_spaces(ExtCtx* c, JSValue obj, Str name) {
    bool any = false;
    for (size_t i = 0; i < ARRAY_LEN(spaces); i++) {
        Str full = str_c(spaces[i].name);
        if (!space_open(c, &spaces[i], false) ||
            (name.n && (!str_starts(full, name) || full.n <= name.n || full.p[name.n] != '.')))
            continue;
        const size_t from    = name.n ? name.n + 1 : 0;
        ptrdiff_t dot        = str_find_ch(str_sub(full, from, full.n), '.');
        Str child            = dot < 0 ? full : str_sub(full, 0, from + (size_t)dot);
        const JSValue caps[] = {c->self, js_string(c->cx, child), obj};
        js_define_accessor(c->cx, obj, str_sub(child, from, child.n),
                           js_closure(c->cx, S(""), get_space, 0, 0, caps, 3), JS_UNDEFINED,
                           JS_ENUMERABLE | JS_CONFIGURABLE);
        any = true;
    }
    return any;
}

/**
 * Make a namespace.
 * @param c (ExtCtx*)
 * @param name (Str) other names for one are known, too
 * @return (JSValue) undefined when the extension may not have it now
 */
static JSValue make_space(ExtCtx* c, Str name) {
    JSValue obj = js_object(c->cx);
    Str real =
        str_eq(name, S("browserAction")) || str_eq(name, S("pageAction")) ? S("action") : name;
    bool any = put_spaces(c, obj, real);
    for (size_t i = 0; i < ARRAY_LEN(spaces); i++)
        if (str_eq(str_c(spaces[i].name), real) && space_open(c, &spaces[i], true)) {
            put_members(c, obj, &spaces[i], real);
            any = true;
        }
    if (!any)
        return JS_UNDEFINED;
    put_constants(c, obj, real);
    const JSValue caps[] = {c->self};
    if (str_eq(real, S("runtime")))
        js_put(c->cx, obj, S("id"), js_string(c->cx, str_c(c->sh->id)));
    for (size_t i = 0; str_eq(real, S("runtime")) && c->kind != CTX_SCRIPT &&
                       (c->sh->m.perms | c->sh->m.optional) & EPB(NATIVE) && i < ARRAY_LEN(late);
         i++) {
        const JSValue own[] = {c->self, obj};
        js_define_accessor(c->cx, obj, str_c(late[i]),
                           js_closure(c->cx, S(""), get_late, 0, (int)i, own, 2), JS_UNDEFINED,
                           JS_ENUMERABLE | JS_CONFIGURABLE);
    }
    if (str_eq(real, S("runtime")) || str_eq(real, S("extension")))
        js_define_accessor(c->cx, obj, S("lastError"),
                           js_closure(c->cx, S(""), get_error, 0, 0, caps, 1), JS_UNDEFINED,
                           JS_ENUMERABLE | JS_CONFIGURABLE);
    if (str_eq(real, S("extension")))
        js_put(c->cx, obj, S("inIncognitoContext"), JS_FALSE);
    return obj;
}

/**
 * Give a window or a worker its chrome object.
 * @param w (Web*)
 * @param sh (ExtShared*)
 * @param id (u32) never used before
 * @param kind (CtxKind)
 * @param base (Str) what getURL puts before a path
 * @return (ExtCtx*) until ctx_close
 */
ExtCtx* ctx_new(Web* w, ExtShared* sh, u32 id, CtxKind kind, Str base) {
    JSContext* cx = web_context(w);
    JSRuntime* rt = js_runtime(cx);
    if (class_rt != rt) {
        class_rt = rt;
        class_id = js_new_class(rt, &ctx_class);
    }
    ExtCtx* c = xcalloc(1, sizeof *c);
    *c        = (ExtCtx){.w = w, .cx = cx, .rt = rt, .sh = shared_ref(sh), .id = id, .kind = kind};
    snprintf(c->base, sizeof c->base, STR_FMT, STR_ARG(base));
    c->self = js_object_class(cx, class_id, c, JS_NULL);
    c->root = js_root(rt, c->self);
    vec_push(&contexts, c);
    JSValue chrome = js_object(cx);
    put_spaces(c, chrome, S(""));
    static const char* const old[] = {"browserAction", "pageAction"};
    for (size_t i = 0; sh->m.version < 3 && i < 2 && sh->m.action && kind != CTX_SCRIPT; i++) {
        js_delete(cx, chrome, S("action"));
        js_put(cx, chrome, str_c(old[i]), make_space(c, str_c(old[i])));
    }
    js_put(cx, js_global(cx), S("chrome"), chrome);
    return c;
}

/**
 * Report an exception that a listener or callback left behind.
 * @param c (ExtCtx*)
 * @return (void)
 */
static void report(ExtCtx* c) {
    if (js_has_exception(c->cx) && c->w)
        web_dispatch_error(c->w, js_take_exception(c->cx));
}

/**
 * Return the value of a JSON text, undefined for an empty one.
 * @param cx (JSContext*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue from_json(JSContext* cx, Str s) {
    JSValue v = s.n ? js_json_parse(cx, s) : JS_UNDEFINED;
    if (!js_is_exception(v))
        return v;
    js_take_exception(cx);
    return JS_UNDEFINED;
}

/**
 * Settle a call.
 * @param c (ExtCtx*)
 * @param m (const ExtWire*) the value in JSON, or why there is none
 * @return (void)
 */
static void on_reply(ExtCtx* c, const ExtWire* m) {
    size_t i = 0;
    while (i < c->calls.n && c->calls.p[i].n != m->n)
        i++;
    if (i == c->calls.n)
        return;
    const bool ok    = m->kind == WIRE_REPLY;
    const JSValue fn = c->calls.p[i].then;
    JSValue v        = ok ? from_json(c->cx, m->body) : JS_UNDEFINED;
    vec_remove(&c->calls, i);
    const Str why = ok ? S("The message port closed before a response was received.") : m->body;
    if (!ok || (str_eq(m->name, S("none")) && js_is_function(fn))) {
        js_throw_error(c->cx, JS_ERROR, STR_FMT, STR_ARG(why));
        c->error = js_take_exception(c->cx);
    }
    if (js_is_function(fn))
        js_call(c->cx, fn, JS_UNDEFINED, ok, &v);
    else if (ok)
        js_resolve(c->cx, fn, v);
    else
        js_reject(c->cx, fn, c->error);
    c->error = 0;
    report(c);
}

/**
 * Answer a question, unless it was answered.
 * @param c (ExtCtx*)
 * @param n (u64) of the question
 * @param v (JSValue)
 * @return (void)
 */
static void answer(ExtCtx* c, u64 n, JSValue v) {
    for (size_t i = 0; i < c->asks.n; i++)
        if (c->asks.p[i].n == n) {
            Buf b = {0};
            vec_remove(&c->asks, i);
            to_json(c->cx, v, &b);
            send(c, WIRE_ANSWER, n, S("said"), buf_str(&b));
            buf_free(&b);
            return;
        }
}

/**
 * One more will answer a question later: its listener returned true, or a promise.
 * @param c (ExtCtx*)
 * @param n (u64) of the question
 * @return (void)
 */
static void will_answer(ExtCtx* c, u64 n) {
    for (size_t i = 0; i < c->asks.n; i++)
        c->asks.p[i].waits += c->asks.p[i].n == n;
}

/**
 * One of those who were to answer a question will not. When it was the last one there is no answer.
 * @param c (ExtCtx*)
 * @param n (u64) of the question
 * @return (void)
 */
static void no_answer(ExtCtx* c, u64 n) {
    for (size_t i = 0; i < c->asks.n; i++)
        if (c->asks.p[i].n == n && --c->asks.p[i].waits <= 0) {
            vec_remove(&c->asks, i);
            send(c, WIRE_ANSWER, n, S(""), S(""));
            return;
        }
}

/**
 * The function that a listener of onMessage answers with. It is also called with what the promise
 * of a listener came to, where nothing means no answer.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue send_response(JSCall* k) {
    ExtCtx* c        = js_opaque(js_closure_get(k->callee, 0), class_id);
    const u64 n      = (u64)js_as_number(js_closure_get(k->callee, 1));
    const JSValue as = js_closure_get(k->callee, 2);
    if (!c || !c->w)
        return JS_UNDEFINED;
    if (as == JS_NULL || (as == JS_TRUE && js_is_undefined(js_argn(k, 0))))
        no_answer(c, n);
    else
        answer(c, n, js_argn(k, 0));
    return js_has_exception(k->cx) ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * Make a function that answers a question.
 * @param c (ExtCtx*)
 * @param n (u64) of the question
 * @param as (JSValue) false: what a listener gets; true: for the value of its promise; null: for
 *     the failure of that
 * @return (JSValue)
 */
static JSValue responder(ExtCtx* c, u64 n, JSValue as) {
    const JSValue caps[] = {c->self, js_number((f64)n), as};
    return js_closure(c->cx, S(""), send_response, 1, 0, caps, 3);
}

/**
 * Call the listeners of an event.
 * @param c (ExtCtx*)
 * @param port (u64)
 * @param name (Str)
 * @param only (u32) the number of the one to call, or 0
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param ask (u64) number of the question that it is, or 0
 * @return (void)
 */
static void fire(ExtCtx* c, u64 port, Str name, u32 only, int argc, const JSValue* argv, u64 ask) {
    u32 last = c->next;
    for (u32 done = 0;;) {
        const Listener* l = NULL;
        for (size_t i = 0; i < c->listeners.n; i++) {
            const Listener* x = &c->listeners.p[i];
            if (x->n > done && x->n <= last && x->port == port && (!only || x->n == only) &&
                str_eq(str_c(x->name), name) && (!l || x->n < l->n))
                l = x;
        }
        if (!l)
            return;
        done      = l->n;
        JSValue v = js_call(c->cx, l->fn, JS_UNDEFINED, argc, argv);
        if (ask && js_is_promise(v)) {
            will_answer(c, ask);
            js_promise_then(c->cx, v, responder(c, ask, JS_TRUE), responder(c, ask, JS_NULL));
        } else if (ask && v == JS_TRUE)
            will_answer(c, ask);
        if (c->w)
            web_microtasks(c->w);
        report(c);
    }
}

/**
 * Deliver an event.
 * @param c (ExtCtx*)
 * @param m (const ExtWire*)
 * @return (void)
 */
static void on_event(ExtCtx* c, const ExtWire* m) {
    JSValue list = from_json(c->cx, m->body), argv[6];
    int argc     = js_is_object(list) ? (int)MIN(js_length(c->cx, list), 5) : 0;
    for (int i = 0; i < argc; i++)
        argv[i] = js_get_index(c->cx, list, (u32)i);
    if (str_ends(m->name, S(".onConnect"))) {
        argv[0] = port_new(c, m->n, js_get(c->cx, argv[0], S("name")),
                           js_get(c->cx, argv[0], S("sender")));
        fire(c, 0, m->name, 0, 1, argv, 0);
        return;
    }
    if (!m->n) {
        fire(c, 0, m->name, m->only, argc, argv, 0);
        return;
    }
    vec_push(&c->asks, ((Ask){m->n, 1}));
    argv[argc++] = responder(c, m->n, JS_FALSE);
    fire(c, 0, m->name, m->only, argc, argv, m->n);
    no_answer(c, m->n);
}

/**
 * Deliver what the other side of a port said, or that it is gone.
 * @param c (ExtCtx*)
 * @param m (const ExtWire*)
 * @return (void)
 */
static void on_port(ExtCtx* c, const ExtWire* m) {
    size_t i = 0;
    while (i < c->ports.n && c->ports.p[i].n != m->n)
        i++;
    if (i == c->ports.n)
        return;
    JSValue argv[2] = {JS_UNDEFINED, c->ports.p[i].obj};
    if (m->kind == WIRE_SAY) {
        argv[0] = from_json(c->cx, m->body);
        fire(c, m->n, S("message"), 0, 2, argv, 0);
        return;
    }
    if (m->body.n) {
        js_throw_error(c->cx, JS_ERROR, STR_FMT, STR_ARG(m->body));
        c->error = js_take_exception(c->cx);
    }
    fire(c, m->n, S("disconnect"), 0, 1, argv + 1, 0);
    c->error = 0;
    port_drop(c, m->n);
}

/**
 * Take a message of the browser.
 * @param w (Web*)
 * @param wire (void*) an ExtWire, freed
 * @return (void)
 */
void ctx_wire(Web* w, void* wire) {
    ExtWire* m = wire;
    ExtCtx* c  = ctx_find(m->ctx);
    UNUSED(w);
    if (c && m->kind == WIRE_KILL)
        ctx_close(c);
    else if (c && c->w) {
        JSValue hold = c->self;
        switch (m->kind) {
        case WIRE_REPLY:
        case WIRE_FAIL:
            on_reply(c, m);
            break;
        case WIRE_EVENT:
            on_event(c, m);
            break;
        case WIRE_SAY:
        case WIRE_HANGUP:
            on_port(c, m);
            break;
        default:
            break;
        }
        __asm__ volatile("" : : "r"(hold));
    }
    free(m);
}

/**
 * Call one listener now.
 * @param ctx (u32) of this thread
 * @param listener (u32)
 * @param args (Str) a list in JSON
 * @param result (Buf*) gets what it returned, in JSON
 * @return (bool) false when there is no such listener
 */
bool ctx_ask(u32 ctx, u32 listener, Str args, Buf* result) {
    ExtCtx* c = ctx_find(ctx);
    for (size_t i = 0; c && c->w && i < c->listeners.n; i++) {
        if (c->listeners.p[i].n != listener)
            continue;
        JSValue fn = c->listeners.p[i].fn, list = from_json(c->cx, args);
        JSValue arg = js_is_object(list) ? js_get_index(c->cx, list, 0) : JS_UNDEFINED;
        JSValue v   = js_call(c->cx, fn, JS_UNDEFINED, 1, &arg);
        if (!js_is_exception(v) && js_is_object(v))
            to_json(c->cx, v, result);
        if (c->w)
            web_microtasks(c->w);
        report(c);
        return true;
    }
    return false;
}

/**
 * The value of a script is there, or with magic 1 it failed.
 * @param k (JSCall*)
 * @return (JSValue)
 */
static JSValue script_done(JSCall* k) {
    const u64 n = (u64)js_as_number(js_closure_get(k->callee, 0));
    Buf b       = {0};
    if (k->magic) {
        Arena a = {0};
        buf_puts(&b, js_to_str(k->cx, js_argn(k, 0), &a));
        arena_free(&a);
    } else
        to_json(k->cx, js_argn(k, 0), &b);
    if (js_has_exception(k->cx))
        js_take_exception(k->cx);
    g_host.up(wire_new(WIRE_ANSWER, 0, n, k->magic ? S("threw") : S("said"), buf_str(&b)));
    buf_free(&b);
    return JS_UNDEFINED;
}

/**
 * Run a script, or call a function, in a window; its value is the answer to a question.
 * @param w (Web*)
 * @param c (ExtCtx*) NULL in the world of the page itself
 * @param n (u64) of the question, or 0
 * @param code (Str)
 * @param url (Str) what it is called in the console
 * @param function (bool) code is a function
 * @param args (Str) for the function, a list in JSON
 * @return (void)
 */
void ctx_run(Web* w, ExtCtx* c, u64 n, Str code, Str url, bool function, Str args) {
    JSContext* cx = web_context(w);
    JSValue v, argv[32];
    if (function) {
        Buf b = {0};
        buf_puts(&b, S("("));
        buf_puts(&b, code);
        buf_puts(&b, S("\n)"));
        JSValue list = from_json(cx, args);
        int argc     = js_is_object(list) ? (int)MIN(js_length(cx, list), 32) : 0;
        for (int i = 0; i < argc; i++)
            argv[i] = js_get_index(cx, list, (u32)i);
        v = js_eval(cx, buf_str(&b), url, 1, JS_EVAL_SCRIPT);
        v = js_is_exception(v) ? v : js_call(cx, v, JS_UNDEFINED, argc, argv);
        buf_free(&b);
    } else
        v = js_eval(cx, code, url, 1, JS_EVAL_SCRIPT);
    JSValue err = js_is_exception(v) ? js_take_exception(cx) : JS_UNDEFINED;
    if (js_is_exception(v))
        web_dispatch_error(w, err);
    if (n) {
        const JSValue caps[] = {js_number((f64)n)};
        JSValue ok           = js_closure(cx, S(""), script_done, 1, 0, caps, 1);
        JSValue no           = js_closure(cx, S(""), script_done, 1, 1, caps, 1);
        if (js_is_exception(v))
            js_call(cx, no, JS_UNDEFINED, 1, &err);
        else
            js_promise_then(cx, js_promise_resolve(cx, v), ok, no);
    }
    if (!c || c->w)
        web_microtasks(w);
}
