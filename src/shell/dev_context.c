#include "dev.h"
#include "os.h"
#include "permit.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct Bound {
    int client, context;
} Bound;

static VEC(Bound) g_bound;
static int g_listens;

/**
 * Append the id of a context.
 * @param context (int) App.context, 0: that of the ordinary windows
 * @param out (Buf*)
 * @return (void)
 */
void dev_context_id(int context, Buf* out) { buf_printf(out, "C%031X", (u32)context); }

/**
 * Find the App that a call is about: that of its browserContextId, or of the ordinary windows.
 * @param c (DevCall*) fails when there is none
 * @return (App*) or NULL
 */
App* dev_context_of(DevCall* c) {
    const Str id = json_text(c->p, "browserContextId");
    if (!id.n)
        return c->t ? c->t->win->owner : app_home();
    char z[33] = "";
    if (id.n == 32 && id.p[0] == 'C')
        snprintf(z, sizeof z, STR_FMT, STR_ARG(id));
    const int number = *z ? (int)strtoul(z + 24, NULL, 16) : -1;
    App* a           = number ? context_by(number) : app_home();
    if (!a)
        dev_fail(c, "Failed to find browser context with id " STR_FMT,
                 STR_ARG(str_sub(id, 0, MIN(id.n, 100))));
    return a;
}

/**
 * Target.createBrowserContext.
 * @param c (DevCall*)
 * @return (void)
 */
static void create(DevCall* c) {
    const Str proxy = json_text(c->p, "proxyServer");
    if (proxy.n && (proxy.n >= sizeof app.prof.set.proxy || !net_proxy_ok(proxy))) {
        dev_fail(c, "The proxy must be http://host:port or socks5://host:port");
        return;
    }
    App* a = context_new();
    if (!a) {
        dev_fail(c, "Too many browser contexts");
        return;
    }
    if (proxy.n && !net_set_proxy_past(browser_net(a->b), json_text(c->p, "proxyBypassList"))) {
        context_end(a);
        dev_fail(c,
                 "proxyBypassList can have <local> and names with *, http://, https:// and a port");
        return;
    }
    if (json_true(c->p, "disposeOnDetach"))
        vec_push(&g_bound, (Bound){c->s->client->serial, a->context});
    if (c->s->client->own_certs)
        net_own_certs(browser_net(a->b), true);
    if (proxy.n) {
        proxy_choose(&a->prof.set, 0, proxy);
        net_set_proxy(browser_net(a->b), proxy);
    }
    Buf id = {0};
    dev_context_id(a->context, &id);
    dev_put(&c->out, "{'browserContextId':%s}", buf_str(&id));
    buf_free(&id);
}

/**
 * Target.getBrowserContexts: those that tools have made.
 * @param c (DevCall*)
 * @return (void)
 */
static void list(DevCall* c) {
    Buf id = {0};
    int n  = 0;
    buf_puts(&c->out, S("{\"browserContextIds\":["));
    EACH_APP(a) {
        if (!a->context || a->ends)
            continue;
        id.n = 0;
        dev_context_id(a->context, &id);
        dev_put(&c->out, "%r%s", n++ ? S(",") : S(""), buf_str(&id));
    }
    id.n = 0;
    dev_context_id(0, &id);
    dev_put(&c->out, "],'defaultBrowserContextId':%s}", buf_str(&id));
    buf_free(&id);
}

/**
 * Forget which tool a context ends with.
 * @param context (int)
 * @return (void)
 */
static void unbind(int context) {
    for (size_t i = g_bound.n; i-- > 0;)
        if (g_bound.p[i].context == context)
            vec_remove(&g_bound, i);
    if (!g_bound.n)
        vec_free(&g_bound);
}

/**
 * Target.disposeBrowserContext.
 * @param c (DevCall*)
 * @return (void)
 */
static void dispose(DevCall* c) {
    App* a = dev_context_of(c);
    if (a && !a->context)
        dev_fail(c, "The usual browser context cannot be disposed of");
    else if (a) {
        VEC(int) tabs = {0};
        for (size_t i = 0; i < a->wins.n; i++)
            for (size_t k = 0; k < a->wins.p[i]->tabs.n; k++)
                vec_push(&tabs, a->wins.p[i]->tabs.p[k]->id);
        unbind(a->context);
        context_end(a);
        for (size_t i = 0; i < tabs.n; i++)
            dev_target_gone(tabs.p[i]);
        vec_free(&tabs);
    }
}

/**
 * A tool has gone, and its contexts go with it.
 * @param c (const DevClient*)
 * @return (void)
 */
void dev_contexts_leave(const DevClient* c) {
    for (size_t i = g_bound.n; i-- > 0;) {
        if (i >= g_bound.n || g_bound.p[i].client != c->serial)
            continue;
        App* a = context_by(g_bound.p[i].context);
        vec_remove(&g_bound, i);
        if (a)
            context_end(a);
    }
}

/**
 * Look up what a permission of the protocol is here.
 * @param name (Str)
 * @param known (bool*) false: there is no such permission in the protocol
 * @return (int) Permission, or -1 when we have none that is like it
 */
static int permission_of(Str name, bool* known) {
    static const struct {
        const char* name;
        int what;
    } all[] = {{"geolocation", PERM_LOCATION},
               {"notifications", PERM_NOTIFY},
               {"videoCapture", PERM_CAMERA},
               {"audioCapture", PERM_MICROPHONE},
               {"displayCapture", PERM_SCREEN},
               {"clipboardReadWrite", PERM_CLIPBOARD},
               {"clipboardSanitizedWrite", -1},
               {"midi", -1},
               {"midiSysex", -1},
               {"backgroundSync", -1},
               {"backgroundFetch", -1},
               {"sensors", -1},
               {"paymentHandler", -1},
               {"storageAccess", -1},
               {"localFonts", -1},
               {"localNetworkAccess", PERM_DEVICES},
               {"localNetwork", PERM_DEVICES},
               {"loopbackNetwork", PERM_DEVICES},
               {"wakeLockScreen", -1},
               {"wakeLockSystem", -1},
               {"durableStorage", PERM_STORAGE},
               {"idleDetection", -1},
               {"nfc", -1},
               {"windowManagement", -1},
               {"topLevelStorageAccess", -1},
               {"protectedMediaIdentifier", -1}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (str_eq(name, str_c(all[i].name)))
            return *known = true, all[i].what;
    *known = false;
    return -1;
}

/**
 * Forget what tools have allowed and refused in an App.
 * @param a (App*)
 * @return (void)
 */
static void permits_clear(App* a) {
    Grants* g = a->prof.grants;
    for (size_t i = g ? g->list.n : 0; i-- > 0;)
        if (g->list.p[i].session) {
            free(g->list.p[i].origin);
            vec_remove(&g->list, i);
        }
}

/**
 * Browser.grantPermissions: the site has these and no others, until the end of this run.
 * @param c (DevCall*)
 * @return (void)
 */
static void grant(DevCall* c) {
    App* a        = dev_context_of(c);
    const Json* l = json_get(c->p, "permissions");
    const Str url = json_text(c->p, "origin");
    u32 allowed   = 0;
    Buf origin    = {0};
    for (const Json* e = l ? l->child : NULL; a && e; e = e->next) {
        bool known;
        const int what = permission_of(e->text, &known);
        if (!known) {
            dev_fail(c, "Unknown permission type: " STR_FMT,
                     STR_ARG(str_sub(e->text, 0, MIN(e->text.n, 100))));
            return;
        }
        allowed |= what >= 0 ? PERM_BIT(what) : 0;
    }
    if (!a)
        return;
    static const u8 ours[] = {PERM_LOCATION,  PERM_NOTIFY, PERM_CAMERA,  PERM_MICROPHONE,
                              PERM_CLIPBOARD, PERM_SCREEN, PERM_STORAGE, PERM_DEVICES};
    const Str of           = url.n ? permit_origin(url, &origin) : ALL_SITES;
    if (!of.n)
        dev_fail(c, "Permission can't be granted to opaque origins.");
    KEEP_APP;
    app_enter(a);
    for (size_t i = 0; of.n && i < ARRAY_LEN(ours); i++)
        permit_set(&a->prof, of,
                   &(Grant){.what    = ours[i],
                            .state   = allowed & PERM_BIT(ours[i]) ? PERM_ALLOW : PERM_BLOCK,
                            .exact   = true,
                            .session = true});
    buf_free(&origin);
}

/**
 * Browser.setPermission: one of them, by the name that pages know.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_permission(DevCall* c) {
    static const struct {
        const char* name;
        int what;
    } all[] = {{"geolocation", PERM_LOCATION},
               {"notifications", PERM_NOTIFY},
               {"push", PERM_NOTIFY},
               {"camera", PERM_CAMERA},
               {"microphone", PERM_MICROPHONE},
               {"display-capture", PERM_SCREEN},
               {"clipboard-read", PERM_CLIPBOARD},
               {"clipboard-write", PERM_CLIPBOARD},
               {"persistent-storage", PERM_STORAGE}};

    App* a         = dev_context_of(c);
    const Str name = json_text(json_get(c->p, "permission"), "name");
    const Str set = json_text(c->p, "setting"), url = json_text(c->p, "origin");
    int what   = -1;
    Buf origin = {0};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (str_eq(name, str_c(all[i].name)))
            what = all[i].what;
    if (!a)
        return;
    const Str of = url.n && !str_eq(url, S("*")) ? permit_origin(url, &origin) : ALL_SITES;
    if (what < 0 || !of.n) {
        dev_fail(c, what < 0 ? "This permission is not supported"
                             : "Permission can't be granted to opaque origins.");
    } else {
        KEEP_APP;
        app_enter(a);
        permit_set(&a->prof, of,
                   &(Grant){.what    = (u8)what,
                            .state   = str_eq(set, S("granted"))  ? PERM_ALLOW
                                       : str_eq(set, S("denied")) ? PERM_BLOCK
                                                                  : PERM_ASK,
                            .exact   = true,
                            .session = true});
    }
    buf_free(&origin);
}

/**
 * Browser.resetPermissions.
 * @param c (DevCall*)
 * @return (void)
 */
static void reset(DevCall* c) {
    App* a = dev_context_of(c);
    if (!a)
        return;
    KEEP_APP;
    app_enter(a);
    permits_clear(a);
    permits_touch();
}

/**
 * Make a name that nothing else has, as UUIDs are written.
 * @return (char*) to be freed
 */
char* dev_guid(void) {
    u8 b[16];
    char z[40];
    os_random(b, sizeof b);
    snprintf(z, sizeof z, "%02x%02x%02x%02x-%02x%02x-4%x%02x-8%x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6] & 15, b[7], b[8] & 15, b[9], b[10], b[11],
             b[12], b[13], b[14], b[15]);
    return str_dupz(str_c(z));
}

/**
 * Browser.setDownloadBehavior.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_downloads(DevCall* c) {
    static const char* const hows[] = {"default", "deny", "allow", "allowAndName"};
    App* a                          = dev_context_of(c);
    const Str how = json_text(c->p, "behavior"), dir = json_text(c->p, "downloadPath");
    int k = 0;
    while (k < (int)ARRAY_LEN(hows) && !str_eq(how, str_c(hows[k])))
        k++;
    if (!a)
        return;
    if (k == (int)ARRAY_LEN(hows) || (k >= SAVES_THERE && (!dir.n || dir.p[0] != '/'))) {
        dev_fail(c, k < (int)ARRAY_LEN(hows) ? "downloadPath not provided"
                                             : "This behavior is not known");
        return;
    }
    a->dl_how = (u8)k;
    free(a->dl_dir);
    a->dl_dir = k >= SAVES_THERE ? str_dupz(dir) : NULL;
    if (a->dl_dir && !os_make_dirs(a->dl_dir))
        dev_fail(c, "The folder cannot be used");
    g_listens = json_true(c->p, "eventsEnabled") ? c->s->serial : 0;
}

/**
 * Browser.cancelDownload.
 * @param c (DevCall*)
 * @return (void)
 */
static void cancel(DevCall* c) {
    App* a = dev_context_of(c);
    if (!a)
        return;
    KEEP_APP;
    app_enter(a);
    for (size_t i = 0; i < a->prof.dls.n; i++)
        if (a->prof.dls.p[i]->guid &&
            str_eq(str_c(a->prof.dls.p[i]->guid), json_text(c->p, "guid"))) {
            app_download_cancel(a->prof.dls.p[i]);
            return;
        }
}

/**
 * Tell who wants to hear of downloads that one begins.
 * @param s (DevSession*)
 * @param tab (int) Tab.id
 * @param guid (const char*)
 * @param url (Str)
 * @param name (Str)
 * @return (void)
 */
static void say_begins(DevSession* s, int tab, const char* guid, Str url, Str name) {
    Buf b = {0}, id = {0};
    dev_target_id(DEV_TARGET, tab, &id);
    dev_put(&b, "{'frameId':%s,'guid':%z,'url':%s,'suggestedFilename':%s}", buf_str(&id), guid, url,
            name);
    dev_emit_to(s, "Browser.downloadWillBegin", buf_str(&b));
    buf_free(&b);
    buf_free(&id);
}

/**
 * Tell how far a download is, once it is known which page wants it and what it is called.
 * @param d (Download*)
 * @return (void)
 */
void dev_download(Download* d) {
    DevSession* s = d->guid && g_listens ? dev_session_by(g_listens) : NULL;
    if (!s || !d->tab || d->said_over)
        return;
    const bool over = d->state != DL_ACTIVE, done = d->state == DL_DONE;
    if (!d->said) {
        d->said = true;
        say_begins(s, d->tab, d->guid, str_c(d->url), str_c(d->sent));
    }
    d->said_over = over;
    Buf b        = {0};
    dev_put(&b, "{'guid':%z,'totalBytes':%f,'receivedBytes':%f,'state':%z", d->guid,
            (f64)MAX(d->total, d->got), (f64)d->got,
            done   ? "completed"
            : over ? "canceled"
                   : "inProgress");
    if (done)
        dev_put(&b, ",'filePath':%z", d->path);
    buf_putc(&b, '}');
    dev_emit_to(s, "Browser.downloadProgress", buf_str(&b));
    buf_free(&b);
}

/**
 * Refuse a download when a tool wants none, and tell it.
 * @param t (const Tab*)
 * @param url (Str)
 * @param name (Str)
 * @return (bool) false: it may begin
 */
bool dev_download_refused(const Tab* t, Str url, Str name) {
    if (app.dl_how != SAVES_NONE)
        return false;
    DevSession* s = g_listens ? dev_session_by(g_listens) : NULL;
    char* guid    = dev_guid();
    Buf b         = {0};
    if (s) {
        say_begins(s, t->id, guid, url, name);
        dev_put(&b, "{'guid':%z,'totalBytes':0,'receivedBytes':0,'state':'canceled'}", guid);
        dev_emit_to(s, "Browser.downloadProgress", buf_str(&b));
    }
    buf_free(&b);
    free(guid);
    return true;
}

const DevMethod dev_context_methods[] = {{"Target.createBrowserContext", create},
                                         {"Target.getBrowserContexts", list},
                                         {"Target.disposeBrowserContext", dispose},
                                         {"Browser.grantPermissions", grant},
                                         {"Browser.setPermission", set_permission},
                                         {"Browser.resetPermissions", reset},
                                         {"Browser.setDownloadBehavior", set_downloads},
                                         {"Browser.cancelDownload", cancel},
                                         {0}};
