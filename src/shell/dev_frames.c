#include "dev.h"
#include <math.h>
#include <stdlib.h>

/**
 * Append a Frame.
 * @param p (Page*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_frame(Page* p, Buf* out) {
    Buf id = {0}, url = {0}, up = {0};
    Document* d  = page_document(p);
    const Tab* t = dev_side->single ? NULL : dev_tab_of(p);
    dev_frame_id(p, &id);
    if (t && t->page == p && dev_net_holds(t->id))
        buf_putc(&url, ':');
    else
        dev_url(p, &url);
    dev_put(out, "{'id':%s,'loaderId':'%f','url':%s,'domainAndRegistry':'','securityOrigin':%s,",
            buf_str(&id), (f64)dev_doc(p)->loader, buf_str(&url), page_origin(p));
    dev_put(out,
            "'mimeType':%s,'secureContextType':'Secure','crossOriginIsolatedContextType':"
            "'NotIsolated','gatedAPIFeatures':[]",
            d && d->content_type.n ? d->content_type : S("text/html"));
    if (page_parent(p)) {
        dev_frame_id(page_parent(p), &up);
        dev_put(out, ",'parentId':%s,'name':%s", buf_str(&up), page_name(p));
    }
    buf_putc(out, '}');
    buf_free(&id);
    buf_free(&url);
    buf_free(&up);
}

/**
 * Append a FrameTree.
 * @param p (Page*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_tree(Page* p, Buf* out) {
    buf_puts(out, S("{\"frame\":"));
    put_frame(p, out);
    if (page_nframes(p)) {
        buf_puts(out, S(",\"childFrames\":["));
        for (int i = 0; i < page_nframes(p); i++) {
            if (i)
                buf_putc(out, ',');
            put_tree(page_frame(p, i), out);
        }
        buf_putc(out, ']');
    }
    buf_putc(out, '}');
}

/**
 * Page.getFrameTree, Page.getResourceTree.
 * @param c (DevCall*)
 * @return (void)
 */
static void frame_tree(DevCall* c) {
    buf_puts(&c->out, S("{\"frameTree\":"));
    put_tree(c->t->page, &c->out);
    buf_putc(&c->out, '}');
}

/**
 * Page.getResourceTree: the documents only.
 * @param c (DevCall*)
 * @return (void)
 */
static void resource_tree(DevCall* c) {
    buf_puts(&c->out, S("{\"frameTree\":{\"frame\":"));
    put_frame(c->t->page, &c->out);
    buf_puts(&c->out, S(",\"resources\":[]}}"));
}

static void frame_event(Tab* t, Page* p, const char* method);

typedef struct Trip {
    int client, session;
    f64 id;
    u32 page;
    u64 loader;
} Trip;

static VEC(Trip) trips;

/**
 * Answer Page.navigate for a frame.
 * @param p (Page*)
 * @param error (const char*) NULL: its document has come
 * @param saved (bool) it was a file
 * @return (void)
 */
static void answer_trips(Page* p, const char* error, bool saved) {
    for (size_t i = trips.n; i-- > 0;) {
        if (trips.p[i].page != page_serial(p))
            continue;
        Trip t = trips.p[i];
        Buf b = {0}, id = {0};
        if (!error)
            t.loader = dev_doc(p)->loader;
        vec_remove(&trips, i);
        dev_frame_id(p, &id);
        dev_put(&b, "{'frameId':%s,'loaderId':'%f'", buf_str(&id), (f64)t.loader);
        if (error)
            dev_put(&b, ",'errorText':%z", error);
        if (saved)
            dev_put(&b, ",'isDownload':true");
        buf_putc(&b, '}');
        dev_reply(t.client, t.session, t.id, buf_str(&b), S(""));
        buf_free(&b);
        buf_free(&id);
    }
}

/**
 * A document has come: answer who waits for it.
 * @param p (Page*)
 * @return (void)
 */
void dev_arrived(Page* p) { answer_trips(p, page_failed(p) ? dev_side->failure(p) : NULL, false); }

/**
 * DocumentHooks.over: answer who waits for a document that will not come.
 * @param p (Page*)
 * @param saved (bool)
 * @return (void)
 */
void dev_nav_over(Page* p, bool saved) {
    Tab* t = dev.on ? dev_tab_of(p) : NULL;
    if (!t)
        return;
    dev_coming(p, 0);
    answer_trips(p, "net::ERR_ABORTED", saved);
    if (page_document(p))
        frame_event(t, p, "Page.frameStoppedLoading");
}

/**
 * A session ends: nobody waits for its navigations any more.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_trips_end(const DevSession* s) {
    for (size_t i = trips.n; i-- > 0;)
        if (trips.p[i].session == s->serial)
            vec_remove(&trips, i);
    if (!trips.n)
        vec_free(&trips);
}

/**
 * Tell whether two addresses differ in their fragments at most.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool same_document(Str a, Str b) {
    ptrdiff_t i = str_find_ch(a, '#'), k = str_find_ch(b, '#');
    return k >= 0 && str_eq(i < 0 ? a : str_sub(a, 0, (size_t)i), str_sub(b, 0, (size_t)k));
}

/**
 * Page.navigate.
 * @param c (DevCall*)
 * @return (void)
 */
static void navigate(DevCall* c) {
    Str url = json_text(c->p, "url");
    Page* p = dev_frame(c->t, json_text(c->p, "frameId"));
    Url u;
    if (!url_parse(url, NULL, &u)) {
        dev_fail(c, "Cannot navigate to invalid URL");
        return;
    }
    if (!dev_may_open(&u))
        dev_fail(c, "This address is not for tools");
    else if (!p)
        dev_fail(c, "No frame for given id found");
    else {
        Buf was = {0}, id = {0};
        dev_url(p, &was);
        dev_frame_id(p, &id);
        const bool same = same_document(buf_str(&was), u.href);
        dev.going       = true;
        page_refers(p, json_text(c->p, "referrer"));
        if (p == c->t->page)
            dev_side->goes(c->t, u.href);
        else
            DEV_PG(page_navigate(p, u.href));
        dev.going = false;
        if (same)
            dev_put(&c->out, "{'frameId':%s}", buf_str(&id));
        else {
            vec_push(&trips, ((Trip){.client  = c->s->client->serial,
                                     .session = c->s->serial,
                                     .id      = c->id,
                                     .page    = page_serial(p),
                                     .loader  = dev_next_loader(p, 0)}));
            c->later = true;
        }
        buf_free(&was);
        buf_free(&id);
    }
    url_free(&u);
}

/**
 * Send Page.lifecycleEvent.
 * @param t (Tab*)
 * @param p (Page*)
 * @param name (const char*)
 * @return (void)
 */
void dev_lifecycle(Tab* t, Page* p, const char* name) {
    if (!dev_wants(t->id, DEV_LIFE))
        return;
    Buf b = {0}, id = {0};
    dev_frame_id(p, &id);
    dev_put(&b, "{'frameId':%s,'loaderId':'%f','name':%z,'timestamp':%f}", buf_str(&id),
            (f64)dev_doc(p)->loader, name, dev_stamp());
    dev_emit(t->id, DEV_LIFE, "Page.lifecycleEvent", buf_str(&b));
    buf_free(&b);
    buf_free(&id);
}

/**
 * Send an event that is about nothing but a frame.
 * @param t (Tab*)
 * @param p (Page*)
 * @param method (const char*)
 * @return (void)
 */
static void frame_event(Tab* t, Page* p, const char* method) {
    Buf b = {0}, id = {0};
    dev_frame_id(p, &id);
    dev_put(&b, "{'frameId':%s}", buf_str(&id));
    dev_emit(t->id, DEV_PAGE, method, buf_str(&b));
    buf_free(&b);
    buf_free(&id);
}

/**
 * Send Page.frameNavigated for the document that a frame shows now.
 * @param t (Tab*)
 * @param p (Page*)
 * @return (void)
 */
static void navigated(Tab* t, Page* p) {
    Buf b = {0};
    buf_puts(&b, S("{\"type\":\"Navigation\",\"frame\":"));
    put_frame(p, &b);
    buf_putc(&b, '}');
    dev_emit(t->id, DEV_PAGE, "Page.frameNavigated", buf_str(&b));
    buf_free(&b);
}

/**
 * DocumentHooks.frame: tell tools of a frame that came or goes.
 * @param ud (void*) Browser
 * @param p (Page*)
 * @param what (FrameChange)
 * @return (void)
 */
void dev_frame_is(void* ud, Page* p, FrameChange what) {
    UNUSED(ud);
    Tab* t = dev.on ? dev_tab_of(p) : NULL;
    Buf b = {0}, id = {0}, up = {0};
    if (!t)
        return;
    dev_frame_id(p, &id);
    dev_frame_id(page_parent(p), &up);
    if (what == FRAME_NEW) {
        dev_put(&b, "{'frameId':%s,'parentFrameId':%s}", buf_str(&id), buf_str(&up));
        dev_emit(t->id, DEV_PAGE, "Page.frameAttached", buf_str(&b));
    } else if (what == FRAME_BLANK) {
        static const char* const past[] = {"DOMContentLoaded", "load", "networkAlmostIdle",
                                           "networkIdle"};
        frame_event(t, p, "Page.frameStartedLoading");
        navigated(t, p);
        dev_lifecycle(t, p, "commit");
        dev_runtime_start(p);
        for (size_t i = 0; i < ARRAY_LEN(past); i++)
            dev_lifecycle(t, p, past[i]);
        frame_event(t, p, "Page.frameStoppedLoading");
    } else {
        dev_doc_gone(page_serial(p), page_document_id(p));
        dev_put(&b, "{'frameId':%s,'reason':'remove'}", buf_str(&id));
        dev_emit(t->id, DEV_PAGE, "Page.frameDetached", buf_str(&b));
    }
    buf_free(&b);
    buf_free(&id);
    buf_free(&up);
}

/**
 * Tell tools that a page goes elsewhere by itself.
 * @param tab (int)
 * @param frame (Str)
 * @param url (Str)
 * @return (void)
 */
void dev_say_going(int tab, Str frame, Str url) {
    Buf b = {0};
    if (dev.going)
        return;
    dev_put(&b, "{'frameId':%s,'reason':'scriptInitiated','url':%s,'disposition':'currentTab'}",
            frame, url);
    dev_emit(tab, DEV_PAGE, "Page.frameRequestedNavigation", buf_str(&b));
    buf_free(&b);
}

/**
 * Tell tools that a page and its frames are back as they were: to them it is a navigation.
 * @param t (Tab*)
 * @param p (Page*)
 * @return (void)
 */
static void is_back(Tab* t, Page* p) {
    static const char* const past[] = {"DOMContentLoaded", "load", "networkAlmostIdle",
                                       "networkIdle"};
    frame_event(t, p, "Page.frameStartedLoading");
    dev_lifecycle(t, p, "init");
    dev_ctx_drop(page_serial(p), page_document_id(p));
    navigated(t, p);
    dev_lifecycle(t, p, "commit");
    dev_runtime_back(p);
    for (int i = 0; i < page_nframes(p); i++)
        is_back(t, page_frame(p, i));
    for (size_t i = 0; i < ARRAY_LEN(past); i++)
        dev_lifecycle(t, p, past[i]);
    frame_event(t, p, "Page.frameStoppedLoading");
}

/**
 * Tell tools how far a document has come.
 * @param t (Tab*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @return (void)
 */
void dev_page_phase(Tab* t, Page* p, DocPhase phase) {
    Buf b = {0};
    switch (phase) {
    case DOC_STARTED:
        dev_arrived(p);
        frame_event(t, p, "Page.frameStartedLoading");
        dev_lifecycle(t, p, "init");
        navigated(t, p);
        dev_lifecycle(t, p, "commit");
        dev_runtime_start(p);
        if (!page_parent(p)) {
            dev_sheets_drop(0, 0, t->id);
            dev_dom_reset(t->id);
        }
        break;
    case DOC_CONTENT:
        dev_put(&b, "{'timestamp':%f}", dev_stamp());
        if (!page_parent(p))
            dev_emit(t->id, DEV_PAGE, "Page.domContentEventFired", buf_str(&b));
        dev_lifecycle(t, p, "DOMContentLoaded");
        break;
    case DOC_COMPLETE:
        dev_put(&b, "{'timestamp':%f}", dev_stamp());
        if (!page_parent(p))
            dev_emit(t->id, DEV_PAGE, "Page.loadEventFired", buf_str(&b));
        dev_lifecycle(t, p, "load");
        dev_lifecycle(t, p, "networkAlmostIdle");
        dev_lifecycle(t, p, "networkIdle");
        frame_event(t, p, "Page.frameStoppedLoading");
        break;
    case DOC_BACK:
        if (page_parent(p))
            break;
        is_back(t, p);
        dev_sheets_drop(0, 0, t->id);
        dev_dom_reset(t->id);
        break;
    case DOC_MOVED: {
        Buf id = {0}, url = {0};
        dev_frame_id(p, &id);
        dev_url(p, &url);
        dev_put(&b, "{'frameId':%s,'url':%s,'navigationType':'historyApi'}", buf_str(&id),
                buf_str(&url));
        dev_emit(t->id, DEV_PAGE, "Page.navigatedWithinDocument", buf_str(&b));
        buf_free(&id);
        buf_free(&url);
        break;
    }
    default:
        break;
    }
    buf_free(&b);
}

/**
 * Page.getLayoutMetrics.
 * @param c (DevCall*)
 * @return (void)
 */
static void metrics(DevCall* c) {
    f32 w, h, dpr, x, y;
    Rect all = {0};
    DEV_PG(page_update_rendering(c->t->page); page_extent(c->t->page, &all));
    page_viewport(c->t->page, &w, &h, &dpr);
    page_scroll_pos(c->t->page, &x, &y);
    Buf b = {0};
    for (int css = 0; css < 2; css++)
        dev_put(&b,
                "%r%z:{'pageX':%f,'pageY':%f,'clientWidth':%f,'clientHeight':%f},%z:{'offsetX':0,"
                "'offsetY':0,'pageX':%f,'pageY':%f,'clientWidth':%f,'clientHeight':%f,'scale':1,"
                "'zoom':1},%z:{'x':0,'y':0,'width':%f,'height':%f}",
                css ? S(",") : S(""), css ? "cssLayoutViewport" : "layoutViewport", (f64)x, (f64)y,
                (f64)w, (f64)h, css ? "cssVisualViewport" : "visualViewport", (f64)x, (f64)y,
                (f64)w, (f64)h, css ? "cssContentSize" : "contentSize", (f64)MAX(all.w, w),
                (f64)MAX(all.h, h));
    dev_put(&c->out, "{%r}", buf_str(&b));
    buf_free(&b);
}

/**
 * Page.enable.
 * @param c (DevCall*)
 * @return (void)
 */
static void enable(DevCall* c) { c->s->on |= DEV_PAGE; }

/**
 * Page.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void disable(DevCall* c) { c->s->on &= ~(u32)(DEV_PAGE | DEV_LIFE); }

/**
 * Send the lifecycle events that a page has had already.
 * @param t (Tab*)
 * @param p (Page*)
 * @return (void)
 */
static void past_life(Tab* t, Page* p) {
    Str state = page_ready_state(p);
    dev_lifecycle(t, p, "commit");
    if (!str_eq(state, S("loading")))
        dev_lifecycle(t, p, "DOMContentLoaded");
    if (str_eq(state, S("complete"))) {
        dev_lifecycle(t, p, "load");
        dev_lifecycle(t, p, "networkAlmostIdle");
        dev_lifecycle(t, p, "networkIdle");
    }
    for (int i = 0; i < page_nframes(p); i++)
        past_life(t, page_frame(p, i));
}

/**
 * Page.setLifecycleEventsEnabled.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_lifecycle(DevCall* c) {
    c->s->on &= ~(u32)DEV_LIFE;
    if (!json_true(c->p, "enabled"))
        return;
    c->s->on |= DEV_LIFE;
    past_life(c->t, c->t->page);
}

/**
 * Page.addScriptToEvaluateOnNewDocument.
 * @param c (DevCall*)
 * @return (void)
 */
static void add_boot(DevCall* c) {
    Str world    = json_text(c->p, "worldName");
    const int id = ++dev.serials;
    dev_boot_add(c->s, id, json_text(c->p, "source"), world);
    dev_put(&c->out, "{'identifier':'%d'}", id);
    if (json_true(c->p, "runImmediately"))
        dev_boot_now(c->t->page, &vec_last(&c->s->boots));
}

/**
 * Page.removeScriptToEvaluateOnNewDocument.
 * @param c (DevCall*)
 * @return (void)
 */
static void remove_boot(DevCall* c) {
    int id = 0;
    for (size_t i = 0; i < json_text(c->p, "identifier").n && i < 9; i++)
        id = id * 10 + (json_text(c->p, "identifier").p[i] - '0');
    for (size_t i = c->s->boots.n; i-- > 0;)
        if (c->s->boots.p[i].id == id) {
            free(c->s->boots.p[i].source);
            free(c->s->boots.p[i].world);
            vec_remove(&c->s->boots, i);
        }
}

/**
 * Page.createIsolatedWorld.
 * @param c (DevCall*)
 * @return (void)
 */
static void isolated_world(DevCall* c) {
    Page* p   = dev_frame(c->t, json_text(c->p, "frameId"));
    DevCtx* x = p ? dev_ctx(p, dev_world(json_text(c->p, "worldName"))) : NULL;
    if (x)
        dev_put(&c->out, "{'executionContextId':%d}", x->id);
    else
        dev_fail(c, "No frame for given id found");
}

/**
 * Page.setDocumentContent.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_content(DevCall* c) {
    Page* p = dev_frame(c->t, json_text(c->p, "frameId"));
    if (!p) {
        dev_fail(c, "No frame for given id found");
        return;
    }
    DEV_PG(page_document_put(p, json_text(c->p, "html")));
}

/**
 * Performance.getMetrics: how much memory scripts use, and how many nodes and frames there are.
 * @param c (DevCall*)
 * @return (void)
 */
static void performance(DevCall* c) {
    int nodes   = 0;
    Document* d = page_document(c->t->page);
    for (Node* n = d ? &d->n : NULL; n; n = node_next(n, &d->n))
        nodes++;
    dev_put(&c->out,
            "{'metrics':[{'name':'Timestamp','value':%f},{'name':'Documents','value':%d},"
            "{'name':'Frames','value':%d},{'name':'Nodes','value':%d},"
            "{'name':'JSHeapUsedSize','value':%f},{'name':'JSHeapTotalSize','value':%f}]}",
            dev_stamp(), 1 + page_nframes(c->t->page), 1 + page_nframes(c->t->page), nodes,
            (f64)js_heap_used(browser_runtime(dev_side->browser(c->t))),
            (f64)js_heap_used(browser_runtime(dev_side->browser(c->t))));
}

const DevMethod dev_frame_methods[] = {{"Page.enable", enable},
                                       {"Page.disable", disable},
                                       {"Page.getFrameTree", frame_tree},
                                       {"Page.getResourceTree", resource_tree},
                                       {"Page.navigate", navigate},
                                       {"Page.setLifecycleEventsEnabled", set_lifecycle},
                                       {"Page.addScriptToEvaluateOnNewDocument", add_boot},
                                       {"Page.removeScriptToEvaluateOnNewDocument", remove_boot},
                                       {"Page.createIsolatedWorld", isolated_world},
                                       {"Page.setDocumentContent", set_content},
                                       {"Page.getLayoutMetrics", metrics},
                                       {"Performance.getMetrics", performance},
                                       {0}};
