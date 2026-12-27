#include "dev.h"
#include <math.h>
#include <stdlib.h>

#define PIXELS_MAX ((f64)(1 << 28))

/**
 * Page.reload.
 * @param c (DevCall*)
 * @return (void)
 */
static void reload(DevCall* c) { PG(page_reload(c->t->page, json_true(c->p, "ignoreCache"))); }

/**
 * Page.stopLoading.
 * @param c (DevCall*)
 * @return (void)
 */
static void stop_loading(DevCall* c) { PG(page_stop(c->t->page)); }

/**
 * Page.getNavigationHistory.
 * @param c (DevCall*)
 * @return (void)
 */
static void history(DevCall* c) {
    PageStop stops[50];
    int at = -1, n = page_trail(c->t->page, stops, ARRAY_LEN(stops), &at);
    dev_put(&c->out, "{'currentIndex':%d,'entries':[", MAX(at, 0));
    for (int i = 0; i < n; i++)
        dev_put(&c->out,
                "%r{'id':%d,'url':%s,'userTypedURL':%s,'title':%z,'transitionType':'typed'}",
                i ? S(",") : S(""), i, stops[i].url, stops[i].url,
                i == at && c->t->title ? c->t->title : "");
    buf_puts(&c->out, S("]}"));
}

/**
 * Page.navigateToHistoryEntry.
 * @param c (DevCall*)
 * @return (void)
 */
static void to_entry(DevCall* c) {
    PageStop stops[50];
    int at = -1, n = page_trail(c->t->page, stops, ARRAY_LEN(stops), &at);
    int to = (int)json_num(c->p, "entryId", -1);
    if (to < 0 || to >= n)
        dev_fail(c, "No entry with passed id");
    else if (to != at)
        PG(page_go(c->t->page, to - at));
}

static struct {
    int tab;
    bool open, ok;
    char* text;
} dialog;

/**
 * Tell whether a dialog still waits for a tool.
 * @return (int)
 */
int dev_dialog_open(void) {
    return dialog.open && dev_theirs(dialog.tab, DEV_PAGE) ? dialog.tab : 0;
}

/**
 * plat_nest: go on waiting for the tool.
 * @return (bool)
 */
static bool still_open(void) { return dev_dialog_open() != 0; }

/**
 * Let a tool that has Page switched on answer a dialog of a page. Our own inspector leaves them to
 * the user.
 * @param t (Tab*)
 * @param kind (int) 0 alert, 1 confirm, 2 prompt, 3 leave
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*) gets the text of a prompt
 * @param answer (int*)
 * @return (bool) false: nobody is there to do so
 */
bool dev_dialog(Tab* t, int kind, Str msg, Str deflt, Buf* out, int* answer) {
    static const char* const kinds[] = {"alert", "confirm", "prompt", "beforeunload"};
    if (!dev.on || dialog.open || kind < 0 || kind > 3 || !dev_theirs(t->id, DEV_PAGE))
        return false;
    const int tab = t->id;
    Buf b         = {0};
    dialog.tab    = tab;
    dialog.open   = true;
    dialog.ok     = false;
    dev_put(&b, "{'url':%s,'message':%s,'type':%z,'hasBrowserHandler':false,'defaultPrompt':%s}",
            str_c(t->url), msg, kinds[kind], deflt);
    dev_emit(t->id, DEV_PAGE, "Page.javascriptDialogOpening", buf_str(&b));
    dev_say_stopped(t);
    plat_nest(still_open);
    *answer     = dialog.ok;
    dialog.open = false;
    if (dialog.ok && kind == 2 && out)
        buf_puts(out, dialog.text ? str_c(dialog.text) : deflt);
    b.n = 0;
    dev_put(&b, "{'result':%b,'userInput':%z}", dialog.ok, dialog.text ? dialog.text : "");
    dev_emit(tab, DEV_PAGE, "Page.javascriptDialogClosed", buf_str(&b));
    buf_free(&b);
    set_z(&dialog.text, S(""));
    return true;
}

/**
 * Page.handleJavaScriptDialog.
 * @param c (DevCall*)
 * @return (void)
 */
static void handle_dialog(DevCall* c) {
    if (!dialog.open || dialog.tab != c->t->id) {
        dev_fail(c, "No dialog is showing");
        return;
    }
    dialog.ok = json_true(c->p, "accept");
    set_z(&dialog.text, json_text(c->p, "promptText"));
    dialog.open = false;
}

/**
 * Append a picture as base64 in an answer.
 * @param c (DevCall*)
 * @param s (const Surface*)
 * @return (void)
 */
static void put_picture(DevCall* c, const Surface* s) {
    Str format = json_text(c->p, "format");
    Buf file   = {0};
    bool ok    = false;
    if (str_eq(format, S("jpeg")))
        ok = jpeg_encode(s, (int)json_num(c->p, "quality", 80), &file);
    else if (!format.n || str_eq(format, S("png")))
        ok = png_encode(s, &file);
    if (ok) {
        buf_puts(&c->out, S("{\"data\":\""));
        base64_put(buf_str(&file), &c->out);
        buf_puts(&c->out, S("\"}"));
    } else
        dev_fail(c, "Pictures can be png or jpeg");
    buf_free(&file);
}

/**
 * Page.captureScreenshot.
 * @param c (DevCall*)
 * @return (void)
 */
static void screenshot(DevCall* c) {
    Page* p          = c->t->page;
    const Json* clip = json_get(c->p, "clip");
    f32 w, h, dpr;
    page_viewport(p, &w, &h, &dpr);
    Rect part = {0, 0, w, h};
    f32 scale = dpr;
    if (clip) {
        part = (Rect){(f32)json_num(clip, "x", 0), (f32)json_num(clip, "y", 0),
                      (f32)json_num(clip, "width", 0), (f32)json_num(clip, "height", 0)};
        scale *= (f32)json_num(clip, "scale", 1);
    }
    const f64 wide = round((f64)part.w * scale), high = round((f64)part.h * scale);
    const bool fits =
        wide >= 1 && high >= 1 && wide <= 65535 && high <= 65535 && wide * high <= PIXELS_MAX;
    Surface* s = fits ? surface_new((int)wide, (int)high) : NULL;
    if (!s) {
        dev_fail(c, "Unable to capture screenshot");
        return;
    }
    if (clip)
        PG(page_update_rendering(p); page_paint_part(p, part, scale, s));
    else
        PG(page_update_rendering(p); page_paint(p, s));
    put_picture(c, s);
    surface_free(s);
}

typedef struct Size {
    int tab, client, w, h;
    f32 dpr, scale;
    bool fit;
} Size;

static VEC(Size) sizes;

/**
 * Look up the size that a tool gave the page of a tab.
 * @param t (const Tab*)
 * @param w (int*) changed only when there is one
 * @param h (int*)
 * @param dpr (f32*)
 * @return (bool)
 */
bool dev_size(const Tab* t, int* w, int* h, f32* dpr) {
    for (size_t i = 0; i < sizes.n; i++)
        if (sizes.p[i].tab == t->id) {
            if (sizes.p[i].w && sizes.p[i].h) {
                *w = sizes.p[i].w;
                *h = sizes.p[i].h;
            }
            if (sizes.p[i].dpr > 0)
                *dpr = sizes.p[i].dpr;
            return true;
        }
    return false;
}

/**
 * Make room for all of a page that has the size of a device: the middle of its place, smaller if it
 * has to be.
 * @param t (const Tab*) or NULL
 * @param area (Rect*)
 * @return (void)
 */
void dev_fit(const Tab* t, Rect* area) {
    enum { AROUND = 12 };

    for (size_t i = 0; t && i < sizes.n; i++) {
        Size* s = &sizes.p[i];
        if (s->tab != t->id || !s->fit || !s->w || !s->h)
            continue;
        const f32 w = MAX(40, area->w - 2 * AROUND), h = MAX(40, area->h - 2 * AROUND);
        s->scale     = MIN(1, MIN(w / (f32)s->w, h / (f32)s->h));
        const Rect r = {0, 0, roundf((f32)s->w * s->scale), roundf((f32)s->h * s->scale)};
        *area = (Rect){roundf(area->x + (area->w - r.w) / 2), roundf(area->y + (area->h - r.h) / 2),
                       r.w, r.h};
        return;
    }
}

/**
 * Return how large the page of a tab is shown.
 * @param t (const Tab*)
 * @return (f32) 1: as it is
 */
f32 dev_scale(const Tab* t) {
    for (size_t i = 0; i < sizes.n; i++)
        if (sizes.p[i].tab == t->id && sizes.p[i].fit && sizes.p[i].scale > 0)
            return sizes.p[i].scale;
    return 1;
}

/**
 * Take back the size that was given to the page of a tab.
 * @param tab (int)
 * @param client (int) 0: whoever gave it
 * @return (void)
 */
static void size_clear(int tab, int client) {
    for (size_t i = sizes.n; i-- > 0;)
        if (sizes.p[i].tab == tab && (!client || sizes.p[i].client == client))
            vec_remove(&sizes, i);
    Tab* t = dev_tab(tab);
    if (t)
        tab_fit(t);
}

/**
 * Emulation.setDeviceMetricsOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_metrics(DevCall* c) {
    f64 w = json_num(c->p, "width", 0), h = json_num(c->p, "height", 0),
        dpr = json_num(c->p, "deviceScaleFactor", 0);
    if (!(w >= 0 && w <= 16384 && h >= 0 && h <= 16384 && dpr >= 0 && dpr <= 8 &&
          w * h * MAX(dpr, 1) * MAX(dpr, 1) <= PIXELS_MAX)) {
        dev_fail(c, "Width, height or scale is out of range");
        return;
    }
    size_clear(c->t->id, 0);
    vec_push(&sizes, (Size){.tab    = c->t->id,
                            .client = c->s->client->serial,
                            .w      = (int)w,
                            .h      = (int)h,
                            .dpr    = (f32)dpr,
                            .scale  = 1,
                            .fit    = json_true(c->p, "fit") && c->s->client->ours});
    tab_fit(c->t);
}

/**
 * Emulation.clearDeviceMetricsOverride.
 * @param c (DevCall*)
 * @return (void)
 */
static void clear_metrics(DevCall* c) { size_clear(c->t->id, 0); }

typedef struct Stream {
    int client;
    Buf data;
    size_t at;
} Stream;

static VEC(Stream) streams;

/**
 * Forget the file that a tool was reading.
 * @param client (int) DevClient.serial
 * @return (void)
 */
static void drop_stream(int client) {
    for (size_t i = streams.n; i-- > 0;)
        if (streams.p[i].client == client) {
            buf_free(&streams.p[i].data);
            vec_remove(&streams, i);
        }
    if (!streams.n)
        vec_free(&streams);
}

/**
 * A session about a tab ends: undo what its tool did to the page.
 * @param s (DevSession*)
 * @return (void)
 */
void dev_page_gone(DevSession* s) {
    drop_stream(s->client->serial);
    if (s->kind != DEV_TARGET)
        return;
    size_clear(s->tab, s->client->serial);
    const Tab* t = dev_tab(s->tab);
    if (t && t->page && !s->client->ours)
        PG(page_set_dark(t->page, t->win->dark));
}

/**
 * Page.bringToFront.
 * @param c (DevCall*)
 * @return (void)
 */
static void to_front(DevCall* c) { win_select_tab(c->t->win, c->t); }

/**
 * Page.close.
 * @param c (DevCall*)
 * @return (void)
 */
static void close_page(DevCall* c) {
    const int id = c->t->id;
    dev_reply(c->s->client->serial, c->s->serial, c->id, S("{}"), S(""));
    c->later = true;
    if (!tab_may_leave(c->t))
        return;
    Tab* t = dev_tab(id);
    if (t)
        win_close_tab(t->win, tabs_find(t->win, t));
    dev_target_gone(id);
}

/**
 * Page.printToPDF, on paper of the given size in inches.
 * @param c (DevCall*)
 * @return (void)
 */
static void print_pdf(DevCall* c) {
    Page* p                          = c->t->page;
    PrintSetup set                   = {.w           = (f32)json_num(c->p, "paperWidth", 8.5) * 96,
                                        .h           = (f32)json_num(c->p, "paperHeight", 11) * 96,
                                        .landscape   = json_true(c->p, "landscape"),
                                        .scale       = (f32)json_num(c->p, "scale", 1),
                                        .backgrounds = json_true(c->p, "printBackground"),
                                        .margins     = PRINT_MARGINS_OWN};
    static const char* const sides[] = {"marginTop", "marginRight", "marginBottom", "marginLeft"};
    for (int i = 0; i < 4; i++)
        set.margin[i] = (f32)json_num(c->p, sides[i], .4) * 96;
    Buf out             = {0};
    bool ok             = false;
    const bool streamed = str_eq(json_text(c->p, "transferMode"), S("ReturnAsStream"));
    if (set.w < 20 || set.h < 20 || set.w > 20000 || set.h > 20000)
        dev_fail(c, "The paper has an odd size");
    else {
        PG(ok = page_print_begin(p, &set) && page_print_layout(p, &set) &&
                page_print_pdf(p, NULL, &out);
           page_print_end(p));
        if (!ok)
            dev_fail(c, "Printing failed");
    }
    if (ok && streamed) {
        drop_stream(c->s->client->serial);
        vec_push(&streams, (Stream){.client = c->s->client->serial, .data = out});
        out = (Buf){0};
        dev_put(&c->out, "{'data':'','stream':'1'}");
    } else if (ok) {
        buf_puts(&c->out, S("{\"data\":\""));
        base64_put(buf_str(&out), &c->out);
        buf_puts(&c->out, S("\"}"));
    }
    buf_free(&out);
}

/**
 * IO.read: the next part of the printed file.
 * @param c (DevCall*)
 * @return (void)
 */
static void read_stream(DevCall* c) {
    for (size_t i = 0; i < streams.n; i++)
        if (streams.p[i].client == c->s->client->serial) {
            Stream* s      = &streams.p[i];
            const size_t n = MIN(s->data.n - s->at, (size_t)3 << 20);
            dev_put(&c->out, "{'base64Encoded':true,'eof':%b,'data':'", s->at + n == s->data.n);
            base64_put(str_sub(buf_str(&s->data), s->at, s->at + n), &c->out);
            buf_puts(&c->out, S("\"}"));
            s->at += n;
            return;
        }
    dev_fail(c, "Invalid stream handle");
}

/**
 * IO.close.
 * @param c (DevCall*)
 * @return (void)
 */
static void close_stream(DevCall* c) { drop_stream(c->s->client->serial); }

/**
 * Do nothing, for what is so already.
 * @param c (DevCall*)
 * @return (void)
 */
static void nothing(DevCall* c) { UNUSED(c); }

/**
 * Log.enable.
 * @param c (DevCall*)
 * @return (void)
 */
static void log_enable(DevCall* c) { c->s->on |= DEV_LOG; }

/**
 * Log.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void log_disable(DevCall* c) { c->s->on &= ~(u32)DEV_LOG; }

/**
 * Security.setIgnoreCertificateErrors: for servers on this computer, and only in a context that a
 * tool has made. Those of all others are checked as ever.
 * @param c (DevCall*)
 * @return (void)
 */
static void any_certificate(DevCall* c) {
    const bool on = json_true(c->p, "ignore");
    if (c->t->win->owner->context)
        net_own_certs(browser_net(tab_browser(c->t)), on);
    else if (on)
        dev_fail(c, "Certificates are always checked outside of browser contexts");
}

const DevMethod dev_page_methods[] = {{"Page.reload", reload},
                                      {"Page.stopLoading", stop_loading},
                                      {"Page.getNavigationHistory", history},
                                      {"Page.navigateToHistoryEntry", to_entry},
                                      {"Page.bringToFront", to_front},
                                      {"Page.close", close_page},
                                      {"Page.captureScreenshot", screenshot},
                                      {"Page.printToPDF", print_pdf},
                                      {"IO.read", read_stream},
                                      {"IO.close", close_stream},
                                      {"Page.handleJavaScriptDialog", handle_dialog},
                                      {"Emulation.setDeviceMetricsOverride", set_metrics},
                                      {"Emulation.clearDeviceMetricsOverride", clear_metrics},
                                      {"Page.setFontFamilies", nothing},
                                      {"Security.setIgnoreCertificateErrors", any_certificate},
                                      {"Inspector.enable", nothing},
                                      {"Audits.enable", nothing},
                                      {"Audits.disable", nothing},
                                      {"Performance.enable", nothing},
                                      {"Performance.disable", nothing},
                                      {"Log.enable", log_enable},
                                      {"Log.disable", log_disable},
                                      {"Log.startViolationsReport", nothing},
                                      {0}};
