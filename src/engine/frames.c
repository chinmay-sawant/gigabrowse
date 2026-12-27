#include "internal.h"

/**
 * Turn a sandbox attribute or directive into SB_ flags; SB_ON is always among them.
 * @param list (Str)
 * @return (u32)
 */
u32 sandbox_parse(Str list) {
    static const struct {
        const char* n;
        u32 f;
    } flags[] = {{"allow-scripts", SB_SCRIPTS},
                 {"allow-same-origin", SB_SAME_ORIGIN},
                 {"allow-forms", SB_FORMS},
                 {"allow-popups", SB_POPUPS},
                 {"allow-top-navigation", SB_TOP},
                 {"allow-top-navigation-by-user-activation", SB_TOP_USER},
                 {"allow-modals", SB_MODALS},
                 {"allow-popups-to-escape-sandbox", SB_ESCAPE},
                 {"allow-storage-access-by-user-activation", SB_STORAGE},
                 {"allow-pointer-lock", SB_POINTER_LOCK},
                 {"allow-downloads", SB_DOWNLOADS}};

    u32 f = SB_ON;
    for (size_t i = 0; i < list.n;) {
        while (i < list.n && ch_ws((u8)list.p[i]))
            i++;
        size_t j = i;
        while (j < list.n && !ch_ws((u8)list.p[j]))
            j++;
        for (size_t k = 0; k < ARRAY_LEN(flags); k++)
            if (str_ieq(str_sub(list, i, j), str_c(flags[k].n)))
                f |= flags[k].f;
        i = j;
    }
    return f;
}

/**
 * Return what two sandboxes leave together; 0 is none.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
u32 sandbox_both(u32 a, u32 b) { return a && b ? (a & b) | SB_ON : a | b; }

/**
 * Return the flags for a frame: those of its attribute that its parent has too.
 * @param e (const Element*)
 * @param parent (const Page*)
 * @return (u32)
 */
static u32 sandbox_of(const Element* e, const Page* parent) {
    Attr* a = el_attr(e, A_sandbox);
    return sandbox_both(sandbox_both(parent->sandbox, parent->csp_sandbox),
                        a ? sandbox_parse(a->value) : 0);
}

/**
 * Tell whether a frame may show url below up: neither too deep nor a page inside itself.
 * @param up (const Page*)
 * @param url (Str)
 * @return (bool)
 */
static bool may_load(const Page* up, Str url) {
    int depth = 0, same = 0;
    ptrdiff_t h = str_find_ch(url, '#');
    if (h >= 0)
        url.n = (size_t)h;
    for (; up; up = up->parent, depth++) {
        Str u = up->v->url.href;
        h     = str_find_ch(u, '#');
        if (h >= 0)
            u.n = (size_t)h;
        same += str_eq(u, url) && !str_starts(u, S("about:"));
    }
    return depth < MAX_FRAME_DEPTH && same < 2;
}

/**
 * Tell whether e lies within 1250 px of what is in sight.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
static bool near_view(View* v, Element* e) {
    Box* b = box_of(&e->n);
    if (!b)
        return false;
    Rect r = box_page_rect(b, true);
    f32 w, h;
    page_view_size(v->p, &w, &h);
    return r.y < v->sy + h + 1250 && r.y + r.h > v->sy - 1250 && r.x < v->sx + w + 1250 &&
           r.x + r.w > v->sx - 1250;
}

/**
 * Load what the attributes of a frame element name into its page, or put off a lazy frame.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Page*)
 * @return (void)
 */
static void navigate(View* v, Element* e, Page* c) {
    ElX* x = elx(v, e, true);
    if (!x->frame_lazy && e->tag == T_iframe && v->scripting &&
        str_ieq(el_get(e, A_loading), S("lazy")) && c->v->initial && !c->nav && !near_view(v, e)) {
        x->frame_lazy = true;
        v->force      = true;
        return;
    }
    x->frame_lazy = false;
    Attr* doc     = e->tag == T_iframe ? el_attr(e, A_srcdoc) : NULL;
    if (doc) {
        Nav* n  = nav_html(c, doc->value, S("about:srcdoc"));
        n->base = own(v->doc->base_url);
        nav_like(n, v->site, v->csp);
        n->creator_embed    = v->embed;
        n->creator_isolates = v->isolates;
        n->creator_keyed    = v->site_keyed;
        n->creator_beyond   = v->beyond;
        n->mode =
            c->v->initial || v->stage != ST_LOADED || str_eq(c->v->url.href, S("about:srcdoc"))
                ? HIST_REPLACE
                : HIST_PUSH;
        set_own(&n->referrer, v->url.href);
        nav_start(n);
        return;
    }
    Arena a = {0};
    Str src = str_trim(el_get(e, e->tag == T_object ? A_data : A_src)),
        u   = src.n ? view_url_of(v, &a, src) : (Str){0};
    if (!u.p || str_eq(u, S("about:blank"))) {
        if (c->v->initial && !c->nav)
            view_fire(v, e, "load");
        else
            nav_go(c, v->p, S("about:blank"), HIST_REPLACE);
    } else if (may_load(v->p, u))
        nav_go(c, v->p, u, c->v->initial || view_incomplete(c->v) ? HIST_REPLACE : HIST_PUSH);
    arena_free(&a);
}

/**
 * Count the frames below a page.
 * @param p (const Page*)
 * @return (size_t)
 */
static size_t frames_below(const Page* p) {
    size_t n = p->frames.n;
    for (size_t i = 0; i < p->frames.n; i++)
        n += frames_below(p->frames.p[i]);
    return n;
}

/**
 * Create and load the page of a frame element that came into the document.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void frame_inserted(View* v, Element* e) {
    ElX* x = elx(v, e, true);
    if (x->frame || frames_below(root_of(v->p)) >= MAX_FRAMES ||
        v->b->dead_pages.n >= MAX_DEAD_FRAMES || !may_load(v->p, S("")))
        return;
    x->frame = page_new_child(v, e, sandbox_of(e, v->p));
    set_own(&x->frame->name, el_get(e, A_name).n ? el_get(e, A_name) : S(""));
    navigate(v, e, x->frame);
    if (x->frame && !x->frame->nav && v->b->hooks.frame)
        v->b->hooks.frame(v->b->hooks.ud, x->frame, FRAME_BLANK);
}

/**
 * Follow a changed src, srcdoc or sandbox attribute of a frame element.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void frame_attr(View* v, Element* e) {
    ElX* x = elx(v, e, false);
    if (x && x->frame) {
        x->frame->sandbox = sandbox_of(e, v->p);
        x->frame_lazy     = false;
        navigate(v, e, x->frame);
    }
}

/**
 * Drop the page of a frame element that left the document.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void frame_removed(View* v, Element* e) {
    ElX* x = elx(v, e, false);
    if (!x || !x->frame)
        return;
    Page* c  = x->frame;
    x->frame = NULL;
    if (live(c->v) && c->v->web)
        web_navigation_gone(c->v->web);
    page_drop(c);
}

/**
 * The child's load event is over: its element gets one too.
 * @param c (Page*)
 * @return (void)
 */
void frame_loaded(Page* c) {
    Element* e = c->frame_el;
    View* up   = c->parent->v;
    View* v    = c->v;
    if (!e || !live(up) || !up->web || v->load_muted)
        return;
    v->telling_load = true;
    web_dispatch_simple(up->web, &e->n, S("load"), (EventInit){0});
    if (!c->dead && c->v == v)
        v->telling_load = false;
}

/**
 * After layout of v: tell the children how large they are and which color scheme to prefer.
 * @param v (View*)
 * @return (void)
 */
void frames_layout(View* v) {
    for (size_t i = 0; i < v->p->frames.n; i++) {
        Page* c                 = v->p->frames.p[i];
        Box* b                  = c->frame_el ? box_of(&c->frame_el->n) : NULL;
        Rect r                  = b ? box_content_rect(b) : (Rect){0};
        const ComputedStyle* cs = c->frame_el ? c->frame_el->style : NULL;
        if (cs)
            page_set_dark(c, cs->color_scheme ? cs->dark : view_prefers_dark(v));
        int w = (int)lroundf(r.w * v->p->zoom), h = (int)lroundf(r.h * v->p->zoom);
        if (c->away)
            c->zoom = v->p->zoom;
        if (b && (c->w != MAX(1, w) || c->hgt != MAX(1, h) || c->dpr != v->p->dpr ||
                  c->zoom != v->p->zoom)) {
            c->zoom = v->p->zoom;
            page_resize(c, w, h, v->p->dpr);
        }
        if (c->away)
            away_size(c, b ? w : 0, b ? h : 0);
    }
}

/**
 * After layout and scrolling: lazy frames that came near.
 * @param v (View*)
 * @return (void)
 */
void frames_lazy(View* v) {
    for (size_t i = 0; i < v->p->frames.n; i++) {
        Page* c = v->p->frames.p[i];
        ElX* x  = c->frame_el ? elx(v, c->frame_el, false) : NULL;
        if (!x || !x->frame_lazy || !near_view(v, c->frame_el) || (c->v && c->v->refresh.on))
            continue;
        navigate(v, c->frame_el, c);
    }
}

/**
 * Change what an <object> or <embed> shows and lay it out again.
 * @param v (View*)
 * @param x (ElX*)
 * @param s (ObjState)
 * @return (void)
 */
static void obj_state(View* v, ElX* x, ObjState s) {
    if (x->obj == OBJ_FRAME && s != OBJ_FRAME)
        frame_removed(v, x->el);
    x->obj = s;
    node_dirty_layout(&x->el->n);
    v->force = true;
}

/**
 * Choose picture, frame or fallback by the response to the request of an <object>.
 * @param q (Req*)
 * @param err (const char*)
 * @return (void)
 */
static void object_done(Req* q, const char* err) {
    View* v    = q->v;
    Element* e = q->ud;
    ElX* x     = elx(v, e, false);
    if (!x)
        return;
    x->obj_req = NULL;
    if (!live(v) || !e->n.in_document)
        return;
    Str t = net_mime_sniff(q->type.n ? q->type : el_get(e, A_type), buf_str(&q->body), q->nosniff,
                           NULL);
    if (!req_ok(q, err)) {
        obj_state(v, x, OBJ_NONE);
        view_fire(v, e, "error");
        return;
    }
    if (str_starts(t, S("image/"))) {
        obj_state(v, x, OBJ_IMAGE);
        img_changed(v, e);
        return;
    }
    if (str_eq(t, S("text/html")) || str_eq(t, S("application/xhtml+xml")) ||
        str_eq(t, S("text/xml")) || str_eq(t, S("application/xml")) || str_eq(t, S("text/plain")) ||
        str_eq(t, S("application/pdf"))) {
        obj_state(v, x, OBJ_FRAME);
        if (!x->frame)
            frame_inserted(v, e);
        else
            navigate(v, e, x->frame);
        return;
    }
    obj_state(v, x, OBJ_NONE);
    view_fire(v, e, "error");
}

/**
 * Queue an <object> or <embed> to be loaded anew; it stays pinned until then.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void object_changed(View* v, Element* e) {
    for (size_t i = 0; i < v->obj_q.n; i++)
        if (v->obj_q.p[i] == e)
            return;
    e->n.pins++;
    vec_push(&v->obj_q, e);
}

/**
 * Cancel the request of an <object> or <embed> and drop its frame.
 * @param v (View*)
 * @param x (ElX*)
 * @return (void)
 */
void object_gone(View* v, ElX* x) {
    if (x->obj_req) {
        Req* q     = x->obj_req;
        x->obj_req = NULL;
        req_cancel(q);
    }
    if (x->obj == OBJ_FRAME)
        frame_removed(v, x->el);
    x->obj = OBJ_NONE;
}

/**
 * Start loading the queued <object> and <embed> elements; false when there was nothing.
 * @param v (View*)
 * @return (bool)
 */
bool objects_flush(View* v) {
    if (!v->obj_q.n || v->dead)
        return false;
    VEC(Element*) q = {0};
    memcpy(&q, &v->obj_q, sizeof q);
    memset(&v->obj_q, 0, sizeof v->obj_q);
    for (size_t i = 0; i < q.n; i++) {
        Element* e = q.p[i];
        if (e->n.doc == v->doc) {
            ElX* x = elx(v, e, true);
            object_gone(v, x);
            Arena a = {0};
            Str src = str_trim(el_get(e, e->tag == T_object ? A_data : A_src)),
                u   = src.n && e->n.in_document ? view_url_of(v, &a, src) : (Str){0};
            if (u.p && may_load(v->p, u)) {
                x->obj = OBJ_LOADING;
                x->obj_req =
                    req_start(v,
                              &(ReqOpts){.url      = u,
                                         .dest     = str_c(e->tag == T_object ? "object" : "embed"),
                                         .mode     = MODE_NO_CORS,
                                         .cred     = CRED_INCLUDE,
                                         .priority = 2,
                                         .blocks   = true,
                                         .el       = e},
                              object_done, e);
            }
            node_dirty_layout(&e->n);
            arena_free(&a);
        }
        e->n.pins--;
    }
    vec_free(&q);
    return true;
}
