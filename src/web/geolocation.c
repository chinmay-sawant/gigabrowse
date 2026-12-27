#include "permissions.h"
#include <math.h>

typedef struct GeoError {
    WebObj o;
    u16 code;
    const char* text;
} GeoError;

typedef struct GeoPlace {
    WebObj o;
    GeoFix fix;
} GeoPlace;

WEB_CLASS(Geolocation, .trace = NULL);
WEB_CLASS(GeolocationPosition, .trace = NULL);
WEB_CLASS(GeolocationCoordinates, .trace = NULL);
WEB_CLASS(GeolocationPositionError, .trace = NULL);

#define FOREVER 0xFFFFFFFF

WEB_GET(Navigator, geolocation) {
    return ((WebObj*)web_obj_new(w->w, WI_Geolocation, sizeof(WebObj)))->self;
}

/**
 * Return the request with a number, or NULL when it is over.
 * @param w (Web*)
 * @param id (i32)
 * @return (GeoWait*) valid until the list changes
 */
static GeoWait* wait_of(Web* w, i32 id) {
    WebGrants* g = web_grants(w);
    for (size_t i = 0; i < g->waits.n; i++)
        if (g->waits.p[i].id == id)
            return &g->waits.p[i];
    return NULL;
}

/**
 * End a request; the search for the position ends with the last one.
 * @param w (Web*)
 * @param id (i32)
 * @return (void)
 */
static void wait_end(Web* w, i32 id) {
    WebGrants* g = web_grants(w);
    bool more    = false;
    for (size_t i = g->waits.n; i-- > 0;)
        if (g->waits.p[i].id == id)
            vec_remove(&g->waits, i);
        else
            more |= g->waits.p[i].allowed;
    if (!more && w->page)
        page_locate(w->page, false);
}

/**
 * Tell a request that there is no position; only one that was refused ends a watch.
 * @param w (Web*)
 * @param id (i32)
 * @param code (int) of GeolocationPositionError
 * @return (void)
 */
static void wait_fail(Web* w, i32 id, int code) {
    static const char* const texts[] = {"", "User denied Geolocation", "The position is not known",
                                        "Timeout expired"};
    const GeoWait* q                 = wait_of(w, id);
    if (!q)
        return;
    JSValue fail = q->fail;
    if (!q->watch || code == 1)
        wait_end(w, id);
    if (!js_is_function(fail))
        return;
    GeoError* e = web_obj_new(w, WI_GeolocationPositionError, sizeof *e);
    e->code     = (u16)code;
    e->text     = w->secure || code != 1
                      ? texts[code]
                      : "Only secure origins are allowed (see: https://goo.gl/Y0ZkNV).";
    JSValue v   = e->o.self;
    web_call_report(w, fail, JS_UNDEFINED, 1, &v);
    HOLD(fail);
}

/**
 * Give a request its position.
 * @param w (Web*)
 * @param id (i32)
 * @return (void)
 */
static void wait_give(Web* w, i32 id) {
    GeoWait* q = wait_of(w, id);
    if (!q)
        return;
    q->turn++;
    JSValue ok = q->ok;
    if (!q->watch)
        wait_end(w, id);
    GeoPlace* p = web_obj_new(w, WI_GeolocationPosition, sizeof *p);
    p->fix      = web_grants(w)->fix;
    JSValue v   = p->o.self;
    web_call_report(w, ok, JS_UNDEFINED, 1, &v);
    HOLD(ok);
}

/**
 * Task: a request has waited long enough, unless it got something in the meantime.
 * @param w (Web*)
 * @param turn (JSValue) that it was at
 * @param ud (void*) its number
 * @return (void)
 */
static void geo_timeout(Web* w, JSValue turn, void* ud) {
    const GeoWait* q = wait_of(w, (i32)(intptr_t)ud);
    f64 at           = 0;
    if (q && js_to_number(w->cx, turn, &at) && q->turn == (u32)at)
        wait_fail(w, q->id, 3);
}

/**
 * Task: give a request the position that is known already.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*) its number
 * @return (void)
 */
static void geo_known(Web* w, JSValue data, void* ud) { wait_give(w, (i32)(intptr_t)ud); }

/**
 * WebAskFn: begin to look for the position, or refuse.
 * @param w (Web*)
 * @param id (JSValue)
 * @param granted (u32)
 * @return (void)
 */
static void geo_answer(Web* w, JSValue id, u32 granted) {
    f64 n = 0;
    js_to_number(w->cx, id, &n);
    GeoWait* q = wait_of(w, (i32)n);
    if (!q)
        return;
    if (!granted) {
        wait_fail(w, q->id, 1);
        return;
    }
    const WebGrants* g = web_grants(w);
    void* tag          = (void*)(intptr_t)q->id;
    q->allowed         = true;
    if (g->have_fix && wall_ms() - g->fix.when <= q->max_age) {
        web_post_task(w, geo_known, JS_UNDEFINED, tag, 0);
        if (!q->watch)
            return;
    } else if (q->timeout < FOREVER)
        web_post_task(w, geo_timeout, js_number(q->turn), tag, q->timeout);
    page_locate(w->page, true);
}

/**
 * A position came, or the news that there is none.
 * @param w (Web*)
 * @param f (const GeoFix*)
 * @return (void)
 */
void web_located(Web* w, const GeoFix* f) {
    WebGrants* g = web_grants(w);
    VEC(i32) ids = {0};
    if (!f->error) {
        g->fix      = *f;
        g->have_fix = true;
    }
    for (size_t i = 0; i < g->waits.n; i++)
        if (g->waits.p[i].allowed)
            vec_push(&ids, g->waits.p[i].id);
    web_enter(w);
    for (size_t i = 0; i < ids.n && !w->dead && w->grants; i++)
        if (f->error)
            wait_fail(w, ids.p[i], CLAMP(f->error, 1, 3));
        else
            wait_give(w, ids.p[i]);
    web_leave(w);
    vec_free(&ids);
}

/**
 * End all requests when the user has taken the permission back.
 * @param w (Web*)
 * @return (void)
 */
void web_geo_changed(Web* w) {
    if (web_permission(w, PERM_LOCATION) == PERM_ALLOW)
        return;
    web_grants(w)->have_fix = false;
    for (size_t i = 0; w->grants && i < w->grants->waits.n;) {
        size_t n = w->grants->waits.n;
        if (w->grants->waits.p[i].allowed)
            wait_fail(w, w->grants->waits.p[i].id, 1);
        i += w->grants && w->grants->waits.n >= n;
    }
}

/**
 * Begin a request.
 * @param w (WCall*)
 * @param watch (bool)
 * @return (i32) its number
 */
static i32 geo_begin(WCall* w, bool watch) {
    WebGrants* g       = web_grants(w->w);
    const WVal* d      = w->a[2].dict;
    const WVal* limit  = &d[WD_PositionOptions_timeout];
    const WVal* oldest = &d[WD_PositionOptions_maximumAge];
    if (g->waits.n >= 1000)
        return 0;
    GeoWait q = {.id      = ++g->geo_id,
                 .watch   = watch,
                 .ok      = w->a[0].v,
                 .fail    = w->a[1].has ? w->a[1].v : JS_NULL,
                 .timeout = limit->u,
                 .max_age = oldest->u};
    vec_push(&g->waits, q);
    web_ask(w->w, PERM_BIT(PERM_LOCATION), geo_answer, js_int(q.id));
    return q.id;
}

WEB_OP(Geolocation, getCurrentPosition) {
    geo_begin(w, false);
    return JS_UNDEFINED;
}

WEB_OP(Geolocation, watchPosition) { return js_int(geo_begin(w, true)); }

WEB_OP(Geolocation, clearWatch) {
    const GeoWait* q = wait_of(w->w, w->a[0].i);
    if (q && q->watch)
        wait_end(w->w, q->id);
    return JS_UNDEFINED;
}

#define PLACE (((GeoPlace*)w->self)->fix)

WEB_GET(GeolocationPosition, coords) {
    static const char k;
    JSValue v = *web_same(w->w, w->self, WI_GeolocationPosition, &k);
    if (!v) {
        GeoPlace* p = web_obj_new(w->w, WI_GeolocationCoordinates, sizeof *p);
        p->fix      = PLACE;
        v           = p->o.self;
        *web_same(w->w, w->self, WI_GeolocationPosition, &k) = v;
    }
    return v;
}

WEB_GET(GeolocationPosition, timestamp) { return js_number(floor(PLACE.when)); }

/**
 * Return a number, or null when it is not known.
 * @param v (f64)
 * @return (JSValue)
 */
static JSValue known(f64 v) { return isfinite(v) ? js_number(v) : JS_NULL; }

WEB_GET(GeolocationCoordinates, latitude) { return js_number(PLACE.lat); }

WEB_GET(GeolocationCoordinates, longitude) { return js_number(PLACE.lon); }

WEB_GET(GeolocationCoordinates, accuracy) { return js_number(PLACE.accuracy); }

WEB_GET(GeolocationCoordinates, altitude) { return known(PLACE.alt); }

WEB_GET(GeolocationCoordinates, altitudeAccuracy) { return known(PLACE.alt_accuracy); }

WEB_GET(GeolocationCoordinates, heading) { return known(PLACE.heading); }

WEB_GET(GeolocationCoordinates, speed) { return known(PLACE.speed); }

WEB_OP(GeolocationPosition, toJSON) { return web_default_tojson(w); }

WEB_OP(GeolocationCoordinates, toJSON) { return web_default_tojson(w); }

WEB_GET(GeolocationPositionError, code) { return js_int(((GeoError*)w->self)->code); }

WEB_GET(GeolocationPositionError, message) {
    return web_str(w->w, str_c(((GeoError*)w->self)->text));
}
