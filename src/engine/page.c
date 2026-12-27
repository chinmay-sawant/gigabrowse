#include "internal.h"
#include "far.h"
#include "print.h"

/**
 * Allocate a page without a document and list it; size and ratio are clamped.
 * @param b (Browser*)
 * @param parent (Page*)
 * @param h (const PageHost*)
 * @param w (int)
 * @param hgt (int)
 * @param dpr (f32)
 * @return (Page*)
 */
static Page* page_alloc(Browser* b, Page* parent, const PageHost* h, int w, int hgt, f32 dpr) {
    Page* p = xcalloc(1, sizeof *p);
    static u32 serials;
    p->b      = b;
    p->parent = parent;
    p->serial = ++serials;
    p->group  = parent ? parent->group : p->serial;
    if (h)
        p->h = *h;
    p->w       = CLAMP(w, 1, 32767);
    p->hgt     = CLAMP(hgt, 1, 32767);
    p->dpr     = dpr > 0 && dpr <= 16 ? dpr : 1;
    p->zoom    = 1;
    p->dark    = b->dark;
    p->focused = true;
    vec_push(&b->pages, p);
    return p;
}

/**
 * Give a document its elements at once: nobody ever waits for it.
 * @param v (View*)
 * @return (void)
 */
void page_blank(View* v) {
    Element* html = el_new(v->doc, NS_HTML, T_html);
    node_append(&v->doc->n, &html->n);
    node_append(&html->n, &el_new(v->doc, NS_HTML, T_head)->n);
    node_append(&html->n, &el_new(v->doc, NS_HTML, T_body)->n);
    v->doc->quirks = QUIRKS_YES;
    v->stage       = ST_LOADED;
    v->ready       = "complete";
    v->eof         = true;
}

/**
 * Give a new page its initial about:blank document, complete and in the history.
 * @param p (Page*)
 * @param site (Site*)
 * @param base (Str)
 * @return (void)
 */
static void first_view(Page* p, Site* site, Str base) {
    p->v       = view_new(p, S("about:blank"), site, DOC_HTML, base);
    View* v    = p->v;
    v->initial = true;
    page_blank(v);
    u32 step = root_of(p)->step;
    if (p->parent)
        for (size_t i = p->parent->hist.n; i-- > 0;)
            if (p->parent->hist.p[i].doc == p->parent->v->id)
                step = p->parent->hist.p[i].step;
    vec_push(&p->hist, (Entry){.url = own(S("about:blank")), .doc = v->id, .step = step});
}

/**
 * Create a tab showing about:blank; w and hgt are view points, dpr device pixels per point.
 * @param b (Browser*)
 * @param h (const PageHost*)
 * @param w (int)
 * @param hgt (int)
 * @param dpr (f32)
 * @return (Page*)
 */
Page* page_new(Browser* b, const PageHost* h, int w, int hgt, f32 dpr) {
    engine_enter(b);
    Page* p = page_alloc(b, NULL, h, w, hgt, dpr);
    Site* s = site_opaque();
    first_view(p, s, S("about:blank"));
    site_unref(s);
    mask_draw(p);
    engine_leave(b);
    return p;
}

/**
 * Create the page of a frame element, with the initial blank document of its parent's origin.
 * @param parent (View*)
 * @param el (Element*)
 * @param sandbox (u32)
 * @return (Page*)
 */
Page* page_new_child(View* parent, Element* el, u32 sandbox) {
    Page *up = parent->p, *p = page_alloc(up->b, up, NULL, 300, 150, up->dpr);
    p->zoom     = up->zoom;
    p->dark     = up->dark;
    p->sandbox  = sandbox;
    p->frame_el = el;
    vec_push(&up->frames, p);
    Site* s = sandbox && !(sandbox & SB_SAME_ORIGIN) ? site_opaque() : site_ref(parent->site);
    first_view(p, s, parent->doc->base_url);
    p->v->csp        = csp_ref(parent->csp);
    p->v->site_keyed = parent->site_keyed;
    p->v->beyond     = parent->beyond;
    p->v->bare       = frame_bare(p);
    site_unref(s);
    if (p->b->hooks.frame)
        p->b->hooks.frame(p->b->hooks.ud, p, FRAME_NEW);
    return p;
}

/**
 * Create a page that stands for one of another process.
 * @param b (Browser*)
 * @param parent (Page*) or NULL: it is that of a tab
 * @param origin (Str) of its document
 * @return (Page*)
 */
Page* page_stand_in_new(Browser* b, Page* parent, Str origin) {
    Page* p = page_alloc(b, parent, NULL, 1, 1, 1);
    Site* s = site_opaque();
    if (parent)
        vec_push(&parent->frames, p);
    first_view(p, s, S(""));
    site_unref(s);
    page_stands_for(p, origin);
    return p;
}

/**
 * Mark a page and its frames dead; they are freed when the outermost engine call returns.
 * @param p (Page*)
 * @return (void)
 */
void page_drop(Page* p) {
    if (p->dead)
        return;
    if (p->parent && p->b->hooks.frame)
        p->b->hooks.frame(p->b->hooks.ud, p, FRAME_GONE);
    far_drop(p);
    if (p->dead)
        return;
    if (p->root)
        away_root_gone(p);
    away_end(p);
    p->dead = true;
    pictures_drop(p->carried);
    p->carried = NULL;
    page_keep_site(p);
    if (p->nav) {
        nav_drop(p->nav);
        p->nav = NULL;
    }
    bfcache_free(p);
    acts_free(p);
    drop_own(&p->refers);
    if (p->v)
        view_drop(p->v);
    while (p->frames.n)
        page_drop(vec_last(&p->frames));
    Browser* b = p->b;
    for (size_t i = 0; i < b->pages.n; i++)
        if (b->pages.p[i] == p) {
            vec_remove(&b->pages, i);
            break;
        }
    for (size_t i = 0; i < b->pages.n; i++) {
        if (b->pages.p[i]->opener == p)
            b->pages.p[i]->opener = NULL;
        if (b->pages.p[i]->source == p)
            b->pages.p[i]->source = NULL;
    }
    if (p->parent)
        for (size_t i = 0; i < p->parent->frames.n; i++)
            if (p->parent->frames.p[i] == p) {
                vec_remove(&p->parent->frames, i);
                break;
            }
    p->frame_el = NULL;
    vec_push(&b->dead_pages, p);
}

/**
 * Close a tab: fire the unload events and drop it. Safe inside a callback of the page.
 * @param p (Page*)
 * @return (void)
 */
void page_free(Page* p) {
    if (!p || p->dead)
        return;
    Browser* b  = p->b;
    bool nested = b->depth > 0;
    engine_enter(b);
    if (!nested) {
        view_unload_events(p->v, false);
        far_drop(p);
    }
    p->h = (PageHost){0};
    if (b->leads == p)
        b->leads = NULL;
    page_drop(p);
    if (nested && !p->beside)
        b->kill = true;
    engine_leave(b);
}

/**
 * Have a page show what is in the document of another one: it asks for pictures as that one would
 * and shares those that are there.
 * @param p (Page*)
 * @param source (Page*) a tab, or NULL
 * @return (void)
 */
void page_set_source(Page* p, Page* source) { p->source = source; }

/**
 * Return the tab a page belongs to.
 * @param p (Page*)
 * @return (Page*)
 */
Page* top_of(Page* p) {
    while (p->parent)
        p = p->parent;
    return p;
}

/**
 * Return the outermost page around one whose surroundings are in this process.
 * @param p (Page*)
 * @return (Page*)
 */
Page* root_of(Page* p) {
    while (is_inner(p))
        p = p->parent;
    return p;
}

/**
 * Append the document of a page and those of its frames, parents first.
 * @param p (Page*)
 * @param out (ViewList*)
 * @return (void)
 */
static void views_add(Page* p, ViewList* out) {
    if (p->dead || !p->v)
        return;
    vec_push(out, p->v);
    for (size_t i = 0; i < p->frames.n; i++)
        if (!p->frames.p[i]->root)
            views_add(p->frames.p[i], out);
}

/**
 * Append the documents of a tab, parents before children; the caller frees the list.
 * @param top (Page*)
 * @param out (ViewList*)
 * @return (void)
 */
void views_of(Page* top, ViewList* out) { views_add(top, out); }

/**
 * Style hook: store the content size of a container; false when it has no box.
 * @param ud (void*)
 * @param e (Element*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
static bool container_size(void* ud, Element* e, f32* w, f32* h) {
    Box* b = box_of(&e->n);
    if (!b || !layout_root(((View*)ud)->l))
        return false;
    Rect r = box_content_rect(b);
    *w     = r.w;
    *h     = r.h;
    return true;
}

/**
 * Style hook: how far a scroll container is scrolled, for scroll-driven animations.
 * @param ud (void*)
 * @param q (const TimelineQuery*)
 * @param out (ScrollSpan*)
 * @return (bool)
 */
static bool scroll_span(void* ud, const TimelineQuery* q, ScrollSpan* out) {
    const View* v = ud;
    return v->l && layout_scroll_span(v->l, q, out);
}

/**
 * Style hook: how far sticky boxes would move the subject of a view timeline.
 * @param ud (void*)
 * @param q (const TimelineQuery*)
 * @param at (f64) the scroll offset
 * @return (f64)
 */
static f64 scroll_shift(void* ud, const TimelineQuery* q, f64 at) {
    const View* v = ud;
    return v->l ? layout_scroll_shift(v->l, q, at) : 0;
}

/**
 * Tell the style engine whether the page's security policy lets a style attribute work.
 * @param ud (void*)
 * @param e (Element*)
 * @param text (Str)
 * @return (bool)
 */
static bool style_attr_ok(void* ud, Element* e, Str text) {
    return page_csp_inline(((View*)ud)->p, CSP_INLINE_STYLE_ATTR, e, text);
}

/**
 * Create an empty document with its style and layout engines; url may be invalid.
 * @param p (Page*)
 * @param url (Str)
 * @param site (Site*)
 * @param kind (DocKind)
 * @param base (Str)
 * @return (View*)
 */
View* view_new(Page* p, Str url, Site* site, DocKind kind, Str base) {
    View* v      = xcalloc(1, sizeof *v);
    v->p         = p;
    v->b         = p->b;
    v->kind      = kind;
    v->id        = ++p->b->next_doc;
    v->ready     = "loading";
    v->t0        = now_ms();
    v->next_anim = INFINITY;
    v->site      = site_ref(site);
    if (!url_parse(url, NULL, &v->url))
        url_parse(S("about:blank"), NULL, &v->url);
    Document* d = v->doc = doc_new(kind != DOC_XML);
    set_own(&d->url, v->url.href);
    set_own(&d->base_url, base.n ? base : v->url.href);
    set_own(&v->last_modified, S(""));
    d->view      = v;
    v->scripting = kind != DOC_PDF && !sandboxed(p, SB_SCRIPTS) && !page_acts(p)->no_scripts;
    d->scripting = v->scripting;
    v->fs        = fontset_new();
    v->se        = style_engine_new(d, v->fs,
                                    &(StyleHooks){.ud             = v,
                                                  .container_size = container_size,
                                                  .timeline       = scroll_span,
                                                  .timeline_shift = scroll_shift,
                                                  .scroll_state   = scroll_state_of,
                                                  .inline_ok      = style_attr_ok});
    LayoutHooks lh;
    render_hooks(v, &lh, NULL);
    v->l = layout_new(d, v->se, v->fs, &lh);
    layout_set_poll(v->l, layout_polled, v);
    view_env(v);
    view_observe(v);
    ui_new(v);
    const PageHost* h = &root_of(p)->h;
    v->sheets_dirty = v->order_dirty = h->user_sheets || h->common_sheet;
    return v;
}

/**
 * Give the realm of v its PerformanceNavigationTiming entry.
 * @param v (View*)
 * @return (void)
 */
static void note_navigation(View* v) {
    if (!v->nav_res.start)
        return;
    v->nav_res.url = v->doc->url;
    v->nav_res.end = now_ms();
    web_note_navigation(v->web, &v->nav_res, v->nav_type, 0);
}

/**
 * Return the script realm of a document, created on first use; NULL when it is not live.
 * @param v (View*)
 * @return (Web*)
 */
Web* view_web(View* v) {
    if (!v || v->dead || v->p->v != v)
        return NULL;
    if (!v->web) {
        v->web = web_new(v->p, v->b->rt);
        note_navigation(v);
    }
    return v->web;
}

/**
 * HTML keeps the Window of an initial about:blank when a same-origin document replaces it: move the
 * realm, if there is one, from old to v, which is the current document of the page by now.
 * @param v (View*)
 * @param old (View*)
 * @return (void)
 */
void view_take_window(View* v, View* old) {
    if (!old->web)
        return;
    v->web   = old->web;
    old->web = NULL;
    web_window_reuse(v->web);
    note_navigation(v);
}

/**
 * The document stops being shown. Memory goes in view_free.
 * @param v (View*)
 * @return (void)
 */
void view_drop(View* v) {
    if (v->dead)
        return;
    view_phase(v, DOC_LEFT);
    v->dead = true;
    if (v->b->print && v == v->b->print->v)
        print_drop(v->b);
    view_forgo(v);
    while (v->reqs)
        req_abort(v->reqs, false);
    if (v->nav) {
        nav_drop(v->nav);
        v->nav = NULL;
    }
    while (v->p->v == v && v->p->frames.n)
        page_drop(vec_last(&v->p->frames));
    v->b->left |= !v->p->parent;
    vec_push(&v->b->dead_views, v);
}

/**
 * Free a document with all that belongs to it.
 * @param v (View*)
 * @return (void)
 */
void view_free(View* v) {
    if (v->hp)
        html_parser_free(v->hp);
    if (v->xp)
        xml_parser_free(v->xp);
    v->hp = NULL;
    v->xp = NULL;
    for (size_t i = 0; i < v->tasks.n; i++)
        free((char*)v->tasks.p[i].s.p);
    scripts_free(v);
    pdf_view_free(v);
    pictures_free(v);
    pictures_drop(v->arrived);
    drop_own(&v->came.url);
    drop_own(&v->came.key);
    drop_own(&v->came.id);
    paint_invalidate(v->l, NULL);
    layout_free(v->l);
    view_unobserve(v);
    ui_free(v);
    if (v->web)
        web_free(v->web);
    else
        web_document_gone(v->b->rt, v->doc);
    style_engine_free(v->se);
    for (u32 i = 0; i < v->cx; i++)
        for (ElX *x = v->xs[i], *n; x; x = n) {
            n = x->next;
            if (x->img)
                img_x_free(v, x);
            if (x->sheet)
                sheet_el_gone(v, x->sheet);
            free(x);
        }
    free(v->xs);
    sheets_free(v);
    preloads_free(v);
    images_free(v);
    v->doc->view = NULL;
    doc_free(v->doc);
    fontset_free(v->fs);
    site_unref(v->site);
    csp_unref(v->csp);
    url_free(&v->url);
    drop_own(&v->last_modified);
    drop_own(&v->referrer);
    drop_own(&v->policy);
    drop_own(&v->features);
    drop_own(&v->bare_part);
    drop_own(&v->refresh.url);
    buf_free(&v->in);
    vec_free(&v->tasks);
    vec_free(&v->obj_q);
    vec_free(&v->defer);
    vec_free(&v->inorder);
    vec_free(&v->async);
    vec_free(&v->scrolled);
    vec_free(&v->snappers);
    vec_free(&v->anchored);
    vec_free(&v->ways);
    vec_free(&v->scroll_ended);
    vec_free(&v->highlighted);
    free(v);
}

/**
 * Fire beforeunload in a page and its frames; true when one asks to stay.
 * @param p (Page*)
 * @return (bool)
 */
static bool objects_to_leaving(Page* p) {
    View* v = p->v;
    if (!live(v) || !v->web || v->stage == ST_PARSING)
        return false;
    v->in_unload++;
    bool objects = !web_dispatch_custom(v->web, NULL, S("BeforeUnloadEvent"), S("beforeunload"),
                                        (EventInit){.cancelable = true}, JS_UNDEFINED) &&
                   page_last_activation(p) != 0;
    for (size_t i = 0; i < p->frames.n && !p->dead; i++)
        objects |= objects_to_leaving(p->frames.p[i]);
    v->in_unload--;
    return objects;
}

/**
 * Ask the page, and if it objects the user, whether it may be left.
 * @param p (Page*)
 * @return (bool)
 */
bool page_may_leave(Page* p) {
    if (!p || p->dead || !p->v || p->v->in_unload)
        return true;
    if (p->far)
        return far_may_leave(p);
    Browser* b = p->b;
    engine_enter(b);
    Page* t = root_of(p);
    bool ok = !objects_to_leaving(p) || p->dead || !t->h.dialog ||
              page_dialog(p, 3, S(""), S(""), NULL) != 0;
    engine_leave(b);
    return ok;
}

/**
 * Fire a PageTransitionEvent at the window of a document that has a realm.
 * @param v (View*)
 * @param type (Str)
 * @param persisted (bool)
 * @return (void)
 */
void view_transition_event(View* v, Str type, bool persisted) {
    JSContext* cx = web_context(v->web);
    JSValue o     = js_object(cx);
    js_set(cx, o, S("persisted"), js_bool(persisted));
    web_dispatch_custom(v->web, NULL, S("PageTransitionEvent"), type, (EventInit){0}, o);
}

/**
 * Fire pagehide, visibilitychange and, unless the document will rest, unload; frames first.
 * @param v (View*)
 * @param rests (bool)
 * @return (void)
 */
void view_unload_events(View* v, bool rests) {
    if (!live(v))
        return;
    v->in_unload++;
    for (size_t i = 0; i < v->p->frames.n; i++)
        view_unload_events(v->p->frames.p[i]->v, rests);
    if (v->web && v->stage == ST_LOADED) {
        v->ready = v->ready ? v->ready : "complete";
        view_transition_event(v, S("pagehide"), rests);
        v->hidden = true;
        if (live(v) && !root_of(v->p)->hidden)
            web_dispatch_simple(v->web, &v->doc->n, S("visibilitychange"),
                                (EventInit){.bubbles = true});
        if (live(v) && !rests)
            web_dispatch_simple(v->web, NULL, S("unload"), (EventInit){0});
        v->hidden = rests;
    }
    v->in_unload--;
}

/**
 * Tell whether a page is hidden: it is out of sight, or unloads.
 * @param p (Page*)
 * @return (bool)
 */
bool page_hidden(Page* p) { return p && live(p->v) && (p->v->hidden || root_of(p)->hidden); }

/**
 * Hash the address of an element.
 * @param e (const Element*)
 * @return (u32)
 */
static u32 xhash(const Element* e) {
    return (u32)(((uintptr_t)e >> 4) * 0x9E3779B97F4A7C15ull >> 40);
}

/**
 * Return what the engine knows about an element; NULL when nothing, unless make is set.
 * @param v (View*)
 * @param e (Element*)
 * @param make (bool)
 * @return (ElX*)
 */
ElX* elx(View* v, Element* e, bool make) {
    if (v->cx)
        for (ElX* x = v->xs[xhash(e) & (v->cx - 1)]; x; x = x->next)
            if (x->el == e)
                return x;
    if (!make)
        return NULL;
    if (v->nx * 2 >= v->cx) {
        u32 oc  = v->cx;
        ElX** o = v->xs;
        v->cx   = MAX(64u, oc * 2);
        v->xs   = xcalloc(v->cx, sizeof *v->xs);
        for (u32 i = 0; i < oc; i++)
            for (ElX *x = o[i], *n; x; x = n) {
                n       = x->next;
                ElX** s = &v->xs[xhash(x->el) & (v->cx - 1)];
                x->next = *s;
                *s      = x;
            }
        free(o);
    }
    ElX *x = xcalloc(1, sizeof *x), **s = &v->xs[xhash(e) & (v->cx - 1)];
    x->el   = e;
    x->next = *s;
    *s      = x;
    v->nx++;
    return x;
}

/**
 * Remove and free the record of an element, whose parts are freed already.
 * @param v (View*)
 * @param x (ElX*)
 * @return (void)
 */
void elx_drop(View* v, ElX* x) {
    for (ElX** p = &v->xs[xhash(x->el) & (v->cx - 1)]; *p; p = &(*p)->next)
        if (*p == x) {
            *p = x->next;
            v->nx--;
            free(x);
            return;
        }
}

/**
 * Return the current document of a page.
 * @param p (Page*)
 * @return (Document*)
 */
Document* page_document(Page* p) { return p->v ? p->v->doc : NULL; }

/**
 * Return a number that stands for the current document alone, 0 for none.
 * @param p (const Page*)
 * @return (u32)
 */
u32 page_document_id(const Page* p) { return p->v ? p->v->id : 0; }

/**
 * Return the layout of the current document.
 * @param p (Page*)
 * @return (Layout*)
 */
Layout* page_layout(Page* p) { return p->v ? p->v->l : NULL; }

/**
 * Return the style engine of the current document.
 * @param p (Page*)
 * @return (StyleEngine*)
 */
StyleEngine* page_style(Page* p) { return p->v ? p->v->se : NULL; }

/**
 * Return the fonts of the current document.
 * @param p (Page*)
 * @return (FontSet*)
 */
FontSet* page_fonts(Page* p) { return p->v ? p->v->fs : NULL; }

/**
 * Return the script realm of a page, created on first use; NULL when the page is dead.
 * @param p (Page*)
 * @return (Web*)
 */
Web* page_web(Page* p) { return p->dead ? NULL : view_web(p->v); }

/**
 * Return the browser a page belongs to.
 * @param p (Page*)
 * @return (Browser*)
 */
Browser* page_browser(Page* p) { return p->b; }

/**
 * Return the URL of the current document; valid until the next navigation.
 * @param p (Page*)
 * @return (const Url*)
 */
const Url* page_url(Page* p) { return &p->v->url; }

/**
 * Return document.readyState.
 * @param p (Page*)
 * @return (Str)
 */
Str page_ready_state(Page* p) { return str_c(p->v->ready); }

/**
 * Return the page around a frame, or NULL for a tab.
 * @param p (Page*)
 * @return (Page*)
 */
Page* page_parent(Page* p) { return p->parent; }

/**
 * Return the tab a page belongs to.
 * @param p (Page*)
 * @return (Page*)
 */
Page* page_top(Page* p) { return top_of(p); }

/**
 * Return the element a frame hangs on, or NULL for a tab.
 * @param p (Page*)
 * @return (Element*)
 */
Element* page_frame_element(Page* p) { return p->frame_el; }

/**
 * Return the page an <iframe>, <frame>, <object> or <embed> shows, or NULL.
 * @param e (Element*)
 * @return (Page*)
 */
Page* page_of_frame(Element* e) {
    View* v = view_of(e->n.doc);
    ElX* x  = v ? elx(v, e, false) : NULL;
    return x ? x->frame : NULL;
}

/**
 * Return the number of frames in a page.
 * @param p (Page*)
 * @return (int)
 */
int page_nframes(Page* p) { return p->away ? away_nframes(p) : (int)p->frames.n; }

/**
 * window[i] and window.length go by tree order.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int frame_cmp(const void* a, const void* b) {
    const Element *x = (*(Page* const*)a)->frame_el, *y = (*(Page* const*)b)->frame_el;
    return x == y ? 0 : node_compare_position(&x->n, &y->n) & 4 ? -1 : 1;
}

/**
 * Return frame i of a page in tree order, or NULL.
 * @param p (Page*)
 * @param i (int)
 * @return (Page*)
 */
Page* page_frame(Page* p, int i) {
    if (p->away)
        return away_frame(p, i);
    if (i < 0 || (size_t)i >= p->frames.n)
        return NULL;
    qsort(p->frames.p, p->frames.n, sizeof *p->frames.p, frame_cmp);
    return p->frames.p[i];
}

/**
 * Return the name of a window, "" when it has none.
 * @param p (Page*)
 * @return (Str)
 */
Str page_name(Page* p) { return p->name.p ? p->name : S(""); }

/**
 * Set the name of a window.
 * @param p (Page*)
 * @param name (Str)
 * @return (void)
 */
void page_set_name(Page* p, Str name) { set_own(&p->name, name); }

/**
 * Return the page that opened this one, or NULL.
 * @param p (Page*)
 * @return (Page*)
 */
Page* page_opener(Page* p) { return p->opener; }

/**
 * Return the number of the tabs and frames that can get hold of each other.
 * @param p (const Page*)
 * @return (u64)
 */
u64 page_group(const Page* p) { return p->group; }

/**
 * Tell whether a page is gone or about to be closed by script.
 * @param p (Page*)
 * @return (bool)
 */
bool page_closed(Page* p) { return p->dead || p->closing; }

/**
 * Have the host close a tab for script, if script may: it opened it or it has no history.
 * @param p (Page*)
 * @return (void)
 */
void page_close(Page* p) {
    if (p->parent || p->dead || p->closing || (!p->opener && p->hist.n > 1))
        return;
    p->closing = true;
    if (p->h.close)
        p->h.close(p->h.ud);
}

/**
 * Return the serialized origin of a page, "null" when it is opaque.
 * @param p (Page*)
 * @return (Str)
 */
Str page_origin(Page* p) { return p->v->site->ser; }

/**
 * Return what the network is told of the tab that a page is in, see site_partition.
 * @param p (Page*)
 * @return (Str)
 */
Str page_top_origin(Page* p) { return partition_of(p, p->v->bare); }

/**
 * Return the number that identifies a page for good; 0 for NULL, as workers have none.
 * @param p (const Page*)
 * @return (u32)
 */
u32 page_serial(const Page* p) { return p ? p->serial : 0; }

/**
 * Hand a URL to the host to be saved to a file.
 * @param p (Page*)
 * @param url (Str)
 * @param name (Str) what the page suggests, may be empty
 * @param by (const Site*) the origin that caused it, NULL for the user
 * @return (void)
 */
void host_download(Page* p, Str url, Str name, const Site* by) {
    const PageHost* h = &root_of(p)->h;
    if (by && sandboxed(p, SB_DOWNLOADS)) {
        page_console(p, 3, S("A sandboxed document may not save files"), S(""), 0);
        return;
    }
    if (h->download_from)
        h->download_from(h->ud, url, name, by ? by->ser : S(""),
                         p->parent ? page_top_origin(p) : S(""));
    else if (h->download)
        h->download(h->ud, url, name);
}

/**
 * Return the number of the page's origin object: opaque origins are the same only if it is.
 * @param p (Page*)
 * @return (u64)
 */
u64 page_origin_serial(Page* p) { return p->v->site->serial; }

/**
 * Tell whether two pages have the same origin.
 * @param a (Page*)
 * @param b (Page*)
 * @return (bool)
 */
bool page_same_origin(Page* a, Page* b) {
    return a == b || (a->v && b->v && site_same(a->v->site, b->v->site));
}

/**
 * Tell whether the origin of a page is opaque.
 * @param p (Page*)
 * @return (bool)
 */
bool page_sandboxed_origin(Page* p) { return p->v->site->opaque; }

/**
 * Tell whether a frame attribute or a policy sandboxes a page, whatever it allows.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_in_sandbox(const Page* p) { return p->sandbox || p->csp_sandbox; }

/**
 * Return document.referrer.
 * @param p (Page*)
 * @return (Str)
 */
Str page_referrer(Page* p) { return p->v->referrer.p ? p->v->referrer : S(""); }

/**
 * Pass a console message on to the host.
 * @param p (Page*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
void page_console(Page* p, int level, Str text, Str file, int line) {
    Page* t = root_of(p);
    if (t->h.console)
        t->h.console(t->h.ud, level, text, file, line);
}

/**
 * Show a dialog of the page through the host and return its answer; 0 when it may not.
 * @param p (Page*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
int page_dialog(Page* p, int kind, Str msg, Str deflt, Buf* out) {
    Page* t = root_of(p);
    if (t->dead || !t->h.dialog || p->v->in_unload || sandboxed(p, SB_MODALS))
        return 0;
    if (kind < 3 && !site_same(p->v->site, top_of(p)->v->site)) {
        page_console(p, 2, S("A frame of another site may not show a dialog"), S(""), 0);
        return 0;
    }
    int r            = t->h.dialog(t->h.ud, kind, msg, deflt, out);
    p->b->task_start = now_ms();
    return r;
}

/**
 * Ask the user something that the browser itself wants to know. After a "no" a page cannot make
 * the same question come up again and again: only the user can, by going somewhere or by a click.
 * @param p (Page*)
 * @param kind (int) DIALOG_
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
int page_ask(Page* p, int kind, Str msg, Str deflt, Buf* out) {
    Page* t = root_of(p);
    if (t->dead || !t->h.dialog || (t->declined && page_last_activation(t) <= t->declined))
        return 0;
    int r            = t->h.dialog(t->h.ud, kind, msg, deflt, out);
    p->b->task_start = now_ms();
    t->declined      = r ? 0 : p->b->task_start;
    if (t->far) {
        t->go_set = false;
        t->go     = 0;
    }
    return r;
}

/**
 * Tell whether scripts run in the document.
 * @param p (Page*)
 * @return (bool)
 */
bool page_scripting(Page* p) { return p->v->scripting; }

/**
 * Return the parser document.write() may feed, or NULL.
 * @param p (Page*)
 * @return (HtmlParser*)
 */
HtmlParser* page_parser(Page* p) {
    View* v = p->v;
    return v->no_write || !v->hp || html_parser_done(v->hp) ? NULL : v->hp;
}

/**
 * Store the viewport size in CSS pixels and the device pixel ratio with zoom.
 * @param p (Page*)
 * @param w (f32*)
 * @param h (f32*)
 * @param dpr (f32*)
 * @return (void)
 */
void page_viewport(Page* p, f32* w, f32* h, f32* dpr) {
    page_view_size(p, w, h);
    if (dpr)
        *dpr = p->dpr * p->zoom;
}

/**
 * Do nothing: the event loop notices by itself when a load can finish.
 * @param p (Page*)
 * @return (void)
 */
void page_load_changed(Page* p) { UNUSED(p); }

/**
 * Return document.title, whitespace collapsed, and tell the host when it changed.
 * @param p (Page*)
 * @return (Str)
 */
Str page_title(Page* p) {
    if (p->far)
        return p->far->title;
    View* v    = p->v;
    Element *t = NULL, *root = doc_element(v->doc);
    if (root && el_is_svg(&root->n, T_svg)) {
        for (Element* e = el_first_child(&root->n); e && !t; e = el_next_sibling(e))
            if (el_is_svg(&e->n, T_title))
                t = e;
    } else
        for (Node* n = &v->doc->n; n && !t; n = node_next(n, &v->doc->n))
            if (el_is(n, T_title))
                t = (Element*)n;
    Buf raw = {0}, out = {0};
    if (t)
        for (Node* n = t->n.first; n; n = n->next)
            if (is_text(n))
                buf_puts(&raw, buf_str(&as_text(n)->data));
    for (size_t i = 0; i < raw.n; i++)
        if (!ch_ws((u8)raw.p[i]))
            buf_putc(&out, raw.p[i]);
        else if (out.n && out.p[out.n - 1] != ' ')
            buf_putc(&out, ' ');
    while (out.n && out.p[out.n - 1] == ' ')
        out.n--;
    if (!p->last_title.p || !str_eq(p->last_title, buf_str(&out))) {
        set_own(&p->last_title, out.n ? buf_str(&out) : S(""));
        if (!is_inner(p) && p->h.title)
            p->h.title(p->h.ud, p->last_title);
    }
    buf_free(&raw);
    buf_free(&out);
    return p->last_title;
}

/**
 * Tell the host the new URL of a tab and whether it is secure.
 * @param p (Page*)
 * @return (void)
 */
void page_url_changed(Page* p) {
    if (p->parent)
        return;
    if (p->h.url)
        p->h.url(p->h.ud, p->v->url.href);
    if (!p->dead && p->h.security)
        p->h.security(p->h.ud, p->v->is_error ? 0 : str_eq(p->v->url.scheme, S("https")) ? 1 : 0);
}

/**
 * Tell the host about load progress, 0 to 1, leaving out small steps. A frame moves the progress of
 * a page that is still loading; it neither ends that nor starts it again once the page is there.
 * @param p (Page*)
 * @param on (bool)
 * @param progress (f32)
 * @return (void)
 */
void page_loading(Page* p, bool on, f32 progress) {
    if (!on && p->far && p->far->busy)
        return;
    if (is_inner(p)) {
        p = root_of(p);
        if (!on || !p->loading)
            return;
    }
    if (p->loading == on && (!on || progress < p->progress + 0.02f))
        return;
    p->loading  = on;
    p->progress = on ? progress : 1;
    if (p->h.loading)
        p->h.loading(p->h.ud, on, p->progress);
}

/**
 * Run a script in a page and append its result, or the error, as text.
 * @param p (Page*)
 * @param js (Str)
 * @param result (Buf*)
 * @return (void)
 */
void page_eval(Page* p, Str js, Buf* result) {
    if (p->far) {
        if (!far_call(p, (FmCall){.what = FAR_EVAL, .text = js}, NULL, result, 20000))
            buf_puts(result, S("Error: the page does not answer"));
        return;
    }
    Browser* b = p->b;
    engine_enter(b);
    Web* w        = p->v->scripting ? page_web(p) : NULL;
    JSContext* cx = w ? web_context(w) : NULL;
    if (!cx)
        buf_puts(result, S("Error: scripting is off"));
    else {
        Arena a   = {0};
        JSValue r = js_eval(cx, js, S("eval"), 1, JS_EVAL_SCRIPT);
        Str s     = {0};
        if (!js_is_exception(r))
            s = js_is_symbol(r) ? S("Symbol()") : js_to_str(cx, r, &a);
        if (!s.p) {
            JSValue x = js_has_exception(cx) ? js_take_exception(cx) : JS_NULL;
            if (!js_is_null(x)) {
                s = js_to_str(cx, x, &a);
                if (!s.p && js_has_exception(cx))
                    js_take_exception(cx);
            }
            if (!s.p)
                s = S("Error: script was stopped");
        }
        buf_puts(result, s);
        arena_free(&a);
        if (live(p->v) && p->v->web == w)
            web_microtasks(w);
    }
    engine_leave(b);
}

/**
 * Run native code of the host in the realm of a page, then a microtask checkpoint. What the code
 * leaves pending is reported as an uncaught exception.
 * @param p (Page*)
 * @param fn (void (*)(Page* p, JSContext* cx, void* ud))
 * @param ud (void*)
 * @return (bool)
 */
bool page_call(Page* p, void (*fn)(Page* p, JSContext* cx, void* ud), void* ud) {
    Browser* b = p->b;
    engine_enter(b);
    Web* w        = p->v->scripting ? page_web(p) : NULL;
    JSContext* cx = w ? web_context(w) : NULL;
    if (cx) {
        fn(p, cx, ud);
        if (js_has_exception(cx))
            web_dispatch_error(w, js_take_exception(cx));
        if (live(p->v) && p->v->web == w)
            web_microtasks(w);
    }
    engine_leave(b);
    return cx != NULL;
}
