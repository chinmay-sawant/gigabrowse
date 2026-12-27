#include "dev.h"
#include <math.h>
#include <stdlib.h>
#include <time.h>

typedef struct Acting {
    int tab, client;
    PageActs a;
    char *agent, *languages, *platform, *locale, *zone;
    f64 slower;
    f64 used;
} Acting;

const DevDevice dev_devices[]   = {{"As the window is", 0, 0, 0, false},
                                   {"iPhone 17", 402, 874, 3, true},
                                   {"iPhone 17 Pro Max", 440, 956, 3, true},
                                   {"iPhone SE", 375, 667, 2, true},
                                   {"Pixel 10", 412, 923, 2.625f, true},
                                   {"Galaxy S25", 360, 780, 3, true},
                                   {"iPad mini", 744, 1133, 2, false},
                                   {"iPad Air", 820, 1180, 2, false},
                                   {"1280 \xC3\x97 800", 1280, 800, 2, false},
                                   {"1920 \xC3\x97 1080", 1920, 1080, 1, false},
                                   {0}};
const char dev_phone_agent[]    = "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, "
                                  "like Gecko) Chrome/140.0.0.0 Mobile Safari/537.36";
const char dev_paste_word[]     = "allow pasting";
const char dev_phone_platform[] = "Linux armv81";

static VEC(Acting) g_acting;

/**
 * Find what a tab pretends.
 * @param tab (int)
 * @return (Acting*) or NULL
 */
static Acting* acting(int tab) {
    for (size_t i = 0; i < g_acting.n; i++)
        if (g_acting.p[i].tab == tab)
            return &g_acting.p[i];
    return NULL;
}

/**
 * Return what the tab of a call pretends, to be changed; it is that of this tool from now on.
 * @param c (const DevCall*)
 * @return (Acting*) valid until the next call
 */
static Acting* begin(const DevCall* c) {
    Acting* x = acting(c->t->id);
    if (!x) {
        vec_push(&g_acting,
                 ((Acting){.tab = c->t->id, .a = {.motion = -1, .contrast = -1, .forced = -1}}));
        x = &vec_last(&g_acting);
    }
    x->client = c->s->client->serial;
    return x;
}

/**
 * Have the page of a tab follow what it is to pretend.
 * @param t (const Tab*)
 * @param x (Acting*)
 * @return (void)
 */
static void apply(const Tab* t, Acting* x) {
    x->a.agent     = str_c(x->agent);
    x->a.languages = str_c(x->languages);
    x->a.platform  = str_c(x->platform);
    DEV_PG(page_act(t->page, &x->a));
}

/**
 * Keep a text in place of another one; an empty one is none.
 * @param d (char**)
 * @param s (Str)
 * @return (void)
 */
static void keep(char** d, Str s) {
    free(*d);
    *d = s.n ? str_dupz(s) : NULL;
}

/**
 * Tell what the requests of a tab are to say of the browser.
 * @param tab (int)
 * @param agent (Str*) empty: as usual
 * @param languages (Str*) likewise
 * @return (bool) true: there is no network
 */
bool dev_acts_send(int tab, Str* agent, Str* languages) {
    const Acting* x = acting(tab);
    *agent          = x ? str_c(x->agent) : S("");
    *languages      = x ? str_c(x->languages) : S("");
    return x && x->a.offline;
}

/**
 * A session about a tab ends: the tab pretends nothing any more.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_acts_leave(const DevSession* s) {
    for (size_t i = g_acting.n; i-- > 0;) {
        Acting x = g_acting.p[i];
        if (x.tab != s->tab || x.client != s->client->serial)
            continue;
        vec_remove(&g_acting, i);
        const Tab* t = dev_tab(x.tab);
        if (t && t->page) {
            DEV_PG(page_act(t->page, NULL));
            if (t->win)
                DEV_PG(page_set_dark(t->page, t->win->dark));
            if (x.locale || x.zone)
                js_act(browser_runtime(dev_side->browser(t)), S(""), S(""));
        }
        free(x.agent);
        free(x.languages);
        free(x.platform);
        free(x.locale);
        free(x.zone);
    }
    if (!g_acting.n)
        vec_free(&g_acting);
}

/**
 * Emulation.setUserAgentOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_agent(DevCall* c) {
    Acting* x       = begin(c);
    const Str agent = json_text(c->p, "userAgent"), languages = json_text(c->p, "acceptLanguage");
    if (!header_value_ok(agent) || !header_value_ok(languages)) {
        dev_fail(c, "Invalid characters found in userAgent");
        return;
    }
    keep(&x->agent, agent);
    keep(&x->languages, languages);
    keep(&x->platform, json_text(c->p, "platform"));
    apply(c->t, x);
}

/**
 * Emulation.setLocaleOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_locale(DevCall* c) {
    Acting* x = begin(c);
    Buf tag   = {0};
    for (size_t i = 0; i < json_text(c->p, "locale").n; i++) {
        const char ch = json_text(c->p, "locale").p[i];
        buf_putc(&tag, ch == '_' ? '-' : ch);
    }
    keep(&x->locale, buf_str(&tag));
    buf_free(&tag);
    js_act(browser_runtime(dev_side->browser(c->t)), str_c(x->locale), str_c(x->zone));
}

/**
 * Emulation.setTimezoneOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_zone(DevCall* c) {
    Acting* x      = begin(c);
    const Str zone = json_text(c->p, "timezoneId");
    if (js_act(browser_runtime(dev_side->browser(c->t)), str_c(x->locale), zone))
        keep(&x->zone, zone);
    else
        dev_fail(c, "Invalid timezone ID");
}

/**
 * Emulation.setScriptExecutionDisabled.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_scripts(DevCall* c) {
    Acting* x       = begin(c);
    x->a.no_scripts = json_true(c->p, "value");
    apply(c->t, x);
}

/**
 * Read a feature that a medium has, lacks, or has as the user wants.
 * @param value (Str)
 * @param yes (const char*)
 * @return (i8)
 */
static i8 wish(Str value, const char* yes) { return value.n ? str_eq(value, str_c(yes)) : -1; }

/**
 * Emulation.setEmulatedMedia.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_media(DevCall* c) {
    Acting* x     = begin(c);
    const Json* f = json_get(c->p, "features");
    const Str is  = json_text(c->p, "media");
    int dark      = -1;
    x->a.print    = str_eq(is, S("print"));
    x->a.motion = x->a.contrast = x->a.forced = -1;
    for (const Json* e = f ? f->child : NULL; e; e = e->next) {
        const Str name = json_text(e, "name"), value = json_text(e, "value");
        if (str_eq(name, S("prefers-color-scheme")))
            dark = wish(value, "dark");
        else if (str_eq(name, S("prefers-reduced-motion")))
            x->a.motion = wish(value, "reduce");
        else if (str_eq(name, S("prefers-contrast")))
            x->a.contrast = wish(value, "more");
        else if (str_eq(name, S("forced-colors")))
            x->a.forced = wish(value, "active");
    }
    apply(c->t, x);
    if (c->t->win)
        DEV_PG(page_set_dark(c->t->page, dark < 0 ? c->t->win->dark : dark));
}

/**
 * Return the processor time that this thread has had, in ms.
 * @return (f64)
 */
static f64 thread_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (f64)t.tv_sec * 1e3 + (f64)t.tv_nsec / 1e6;
}

/**
 * A page has had its time: wait as long as a slower processor would have taken in addition. Only in
 * a renderer; pages of other tabs in it wait, too.
 * @param p (const Page*)
 * @return (void)
 */
void dev_slow(const Page* p) {
    enum { MOST = 4000 };

    if (!g_acting.n)
        return;
    const Tab* t = dev_tab_of(p);
    Acting* x    = t ? acting(t->id) : NULL;
    if (!x || !(x->slower > 1))
        return;
    const f64 took = thread_ms() - x->used, wait = MIN(took * (x->slower - 1), MOST);
    if (wait > 0) {
        const struct timespec rest = {(time_t)(wait / 1e3), (long)(fmod(wait, 1e3) * 1e6)};
        nanosleep(&rest, NULL);
    }
    x->used = thread_ms();
}

/**
 * Emulation.setCPUThrottlingRate.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_slower(DevCall* c) {
    const f64 rate = json_num(c->p, "rate", 1);
    if (!(rate >= 1 && rate <= 100)) {
        dev_fail(c, "Throttling rate must be at least 1");
        return;
    }
    Acting* x = begin(c);
    x->slower = rate;
    x->used   = thread_ms();
}

/**
 * Emulation.setTouchEmulationEnabled.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_touch(DevCall* c) {
    Acting* x  = begin(c);
    x->a.touch = json_true(c->p, "enabled");
    apply(c->t, x);
}

/**
 * Emulation.setFocusEmulationEnabled.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_focus(DevCall* c) {
    Acting* x    = begin(c);
    x->a.focused = json_true(c->p, "enabled");
    apply(c->t, x);
}

/**
 * Emulation.setGeolocationOverride: without a place there is none to be had.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_place(DevCall* c) {
    Acting* x    = begin(c);
    const f64 at = json_num(c->p, "latitude", NAN), by = json_num(c->p, "longitude", NAN);
    const bool is = isfinite(at) && isfinite(by);
    x->a.placed   = true;
    x->a.fix      = (GeoFix){.lat          = is ? CLAMP(at, -90, 90) : 0,
                             .lon          = is ? CLAMP(by, -180, 180) : 0,
                             .accuracy     = MAX(json_num(c->p, "accuracy", 0), 0),
                             .alt          = NAN,
                             .alt_accuracy = NAN,
                             .heading      = NAN,
                             .speed        = NAN,
                             .when         = wall_ms(),
                             .error        = is ? 0 : 2};
    apply(c->t, x);
}

/**
 * Emulation.clearGeolocationOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void clear_place(DevCall* c) {
    Acting* x   = begin(c);
    x->a.placed = false;
    apply(c->t, x);
}

/**
 * Emulation.setDefaultBackgroundColorOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_ground(DevCall* c) {
    const Json* k = json_get(c->p, "color");
    Acting* x     = begin(c);
    x->a.grounded = k != NULL;
    if (k) {
        const char* const parts[] = {"r", "g", "b"};
        for (int i = 0; i < 3; i++)
            x->a.ground[i] = (u8)CLAMP(json_num(k, parts[i], 0), 0, 255);
        x->a.ground[3] = (u8)lround(CLAMP(json_num(k, "a", 1), 0, 1) * 255);
    }
    apply(c->t, x);
}

/**
 * Page.setBypassCSP.
 * @param c (DevCall*)
 * @return (void)
 */
static void bypass_csp(DevCall* c) {
    Acting* x   = begin(c);
    x->a.no_csp = json_true(c->p, "enabled");
    apply(c->t, x);
}

/**
 * Network.setBypassServiceWorker.
 * @param c (DevCall*)
 * @return (void)
 */
static void bypass_service(DevCall* c) {
    Acting* x       = begin(c);
    x->a.no_service = json_true(c->p, "bypass");
    apply(c->t, x);
}

/**
 * Network.emulateNetworkConditions: whether there is a network, and how slow it is.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_network(DevCall* c) {
    Acting* x    = begin(c);
    x->a.offline = json_true(c->p, "offline");
    apply(c->t, x);
    if (dev_side->pace)
        dev_side->pace(c);
}

/**
 * Network.emulateNetworkConditionsByRule: only one rule for all addresses, as above.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_rules(DevCall* c) {
    const Json* l = json_get(c->p, "matchedNetworkConditions");
    const Json* e = l ? l->child : NULL;
    if (e && (e->next || json_text(e, "urlPattern").n)) {
        dev_fail(c, "Rules for some addresses only are not supported");
        return;
    }
    Acting* x    = begin(c);
    x->a.offline = e && json_true(e, "offline");
    apply(c->t, x);
    dev_put(&c->out, e ? "{'ruleIds':['1']}" : "{'ruleIds':[]}");
}

/**
 * Page.setInterceptFileChooserDialog.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_chooser(DevCall* c) { c->s->chooses = json_true(c->p, "enabled"); }

/**
 * Input.setInterceptDrags.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_drags(DevCall* c) {
    c->s->drags    = json_true(c->p, "enabled");
    c->s->dragging = false;
}

/**
 * Tell the tools that want to know that something in a page is being dragged now. The page has the
 * data; the tool only says where the mouse goes with it.
 * @param t (const Tab*)
 * @return (void)
 */
void dev_drags_look(const Tab* t) {
    EACH_SESSION(s)
    if (s->tab == t->id && s->drags && !s->dragging && page_drags(t->page)) {
        s->dragging = true;
        dev_emit_to(s, "Input.dragIntercepted",
                    S("{\"data\":{\"items\":[],\"dragOperationsMask\":19}}"));
    }
}

/**
 * Let a tool give the files that a page asks the user for.
 * @param p (Page*) of the tab
 * @param input (Element*)
 * @return (bool) false: no tool wants to
 */
bool dev_choose(Page* p, Element* input) {
    const Tab* t = dev.on ? dev_tab_of(p) : NULL;
    Page* at     = t ? dev_page_with(t, input->n.doc) : NULL;
    bool any     = false;
    EACH_SESSION(s) {
        if (!at || s->tab != t->id || !s->chooses)
            continue;
        Buf b = {0}, id = {0};
        dev_frame_id(at, &id);
        dev_put(&b, "{'frameId':%s,'mode':%z,'backendNodeId':%d}", buf_str(&id),
                el_has(input, A_multiple) ? "selectMultiple" : "selectSingle",
                dev_node_id(&input->n));
        dev_emit_to(s, "Page.fileChooserOpened", buf_str(&b));
        buf_free(&b);
        buf_free(&id);
        any = true;
    }
    return any;
}

const DevMethod dev_emulate_methods[] = {
    {"Page.setInterceptFileChooserDialog", set_chooser},
    {"Input.setInterceptDrags", set_drags},
    {"Emulation.setUserAgentOverride", set_agent},
    {"Network.setUserAgentOverride", set_agent},
    {"Emulation.setLocaleOverride", set_locale},
    {"Emulation.setTimezoneOverride", set_zone},
    {"Emulation.setScriptExecutionDisabled", set_scripts},
    {"Emulation.setEmulatedMedia", set_media},
    {"Emulation.setTouchEmulationEnabled", set_touch},
    {"Emulation.setCPUThrottlingRate", set_slower},
    {"Emulation.setFocusEmulationEnabled", set_focus},
    {"Emulation.setGeolocationOverride", set_place},
    {"Emulation.clearGeolocationOverride", clear_place},
    {"Emulation.setDefaultBackgroundColorOverride", set_ground},
    {"Page.setBypassCSP", bypass_csp},
    {"Network.setBypassServiceWorker", bypass_service},
    {"Network.emulateNetworkConditions", set_network},
    {"Network.overrideNetworkState", set_network},
    {"Network.emulateNetworkConditionsByRule", set_rules},
    {0}};
