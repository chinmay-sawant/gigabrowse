#include "far.h"
#include "input.h"

struct Away {
    FarAddress at;
    bool own;
    u32 tie;
    bool opened;
    bool loaded;
    Str asked;
    Buf told;
};

typedef struct Clan {
    FarKins k;
    Arena mem;
    VEC(u32) others;
} Clan;

static VEC(Clan*) g_clans;

typedef struct Awaited {
    u32 number, tie, by;
} Awaited;

static VEC(Awaited) g_awaited;

static Page* window_at(Clan* c, FarAddress a);
static void give_opener(FarView* v);

/**
 * Find a page of a tab by its number.
 * @param c (const Clan*)
 * @param number (u32)
 * @return (const FarKin*) or NULL
 */
static const FarKin* kin_of(const Clan* c, u32 number) {
    for (u32 i = 0; number && i < c->k.n; i++)
        if (c->k.p[i].number == number)
            return &c->k.p[i];
    return NULL;
}

/**
 * Find a frame of a page.
 * @param k (const FarKin*) or NULL
 * @param serial (u32)
 * @return (const FarNode*) or NULL
 */
static const FarNode* node_of(const FarKin* k, u32 serial) {
    for (u32 i = 0; k && serial && i < k->n; i++)
        if (k->p[i].serial == serial)
            return &k->p[i];
    return NULL;
}

/**
 * Find what is known of the tab that has a page.
 * @param number (u32)
 * @return (Clan*) or NULL
 */
static Clan* clan_of(u32 number) {
    for (size_t i = 0; i < g_clans.n; i++)
        if (kin_of(g_clans.p[i], number))
            return g_clans.p[i];
    return NULL;
}

/**
 * Tell whether a page stands for one of another process.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_is_away(const Page* p) { return p && p->away; }

/**
 * Tell whether what is around a page is in other processes.
 * @param p (const Page*)
 * @param seen (Rect*) gets what can be seen of it, in px of its view; may be NULL
 * @return (bool)
 */
bool page_is_root(const Page* p, Rect* seen) {
    if (seen)
        *seen = p->sight;
    return p->root;
}

/**
 * Give a page that stands for another one the origin of that.
 * @param p (Page*)
 * @param origin (Str)
 * @return (void)
 */
void page_stands_for(Page* p, Str origin) {
    View* v = p->v;
    Url u;
    if (!url_parse(origin, NULL, &u) && !url_parse(S("about:blank"), NULL, &u))
        return;
    site_unref(v->site);
    v->site = str_starts(origin, S("http")) ? site_of_url(&u) : site_opaque();
    url_free(&v->url);
    v->url = u;
    set_own(&v->doc->url, u.href);
    set_own(&v->doc->base_url, u.href);
    v->initial = false;
}

/**
 * Give such a page the rest of what documents below it depend on.
 * @param p (Page*)
 * @param is (u32) FarKinIs
 * @param features (Str)
 * @param name (Str)
 * @return (void)
 */
static void describe(Page* p, u32 is, Str features, Str name) {
    View* v       = p->v;
    v->isolates   = is & KIN_ISOLATES;
    v->embed      = (u8)(is / KIN_EMBED & 3);
    v->site_keyed = is & KIN_KEYED;
    set_own(&v->features, features);
    set_own(&p->name, name);
}

/**
 * Put an element for a frame into a page that stands for another one: policies are asked of it.
 * @param up (Page*)
 * @param p (Page*) in up
 * @param name (Str) that the element gives it
 * @return (void)
 */
static void hang(Page* up, Page* p, Str name) {
    Element *body = doc_body(up->v->doc), *e = el_new(up->v->doc, NS_HTML, T_iframe);
    if (name.n)
        el_set(e, A_name, name);
    node_append(&body->n, &e->n);
    p->frame_el = e;
}

/**
 * Return the page for a frame of a page of another process, made at first use.
 * @param c (Clan*)
 * @param k (const FarKin*)
 * @param n (const FarNode*) NULL: the page itself, which is that of a tab
 * @return (Page*) NULL when something around it is gone
 */
static Page* other(Clan* c, const FarKin* k, const FarNode* n) {
    Browser* b          = far_child.b;
    const FarAddress at = {k->number, n ? n->serial : 0};
    for (size_t i = 0; i < c->others.n; i++) {
        Page* p = browser_page(b, c->others.p[i]);
        if (p && p->away && p->away->at.number == at.number && p->away->at.serial == at.serial)
            return p;
    }
    Page* up = n ? window_at(c, (FarAddress){k->number, n->up}) : NULL;
    if (n && !up)
        return NULL;
    Page* p  = page_stand_in_new(b, up, n ? n->origin : k->origin);
    p->away  = xcalloc(1, sizeof *p->away);
    *p->away = (Away){.at = at, .loaded = true};
    view_unobserve(p->v);
    describe(p, n ? n->is : k->is, n ? n->features : k->features, n ? n->name : k->name);
    if (up)
        hang(up, p, n->named ? n->name : S(""));
    else {
        p->w   = (int)c->k.w;
        p->hgt = (int)c->k.h;
    }
    vec_push(&c->others, p->serial);
    return p;
}

/**
 * Return the page here that stands for a window of a tab, or is it.
 * @param c (Clan*)
 * @param a (FarAddress)
 * @return (Page*) NULL: it is gone
 */
static Page* window_at(Clan* c, FarAddress a) {
    const FarKin* k  = kin_of(c, a.number);
    const FarNode* n = node_of(k, a.serial);
    const FarView* v = far_view_of(n && n->child ? n->child : a.number);
    if (!k)
        return NULL;
    if (v && v->p && (!a.serial || (n && n->child)))
        return v->p;
    if (v && v->p && !(n && n->child)) {
        Page* p = browser_page(far_child.b, a.serial);
        return p && root_of(p) == v->p ? p : NULL;
    }
    if (!a.serial && k->in.number)
        return window_at(c, k->in);
    v = far_view_of(a.number);
    if (v && v->p) {
        Page* p = browser_page(far_child.b, a.serial);
        return p && root_of(p) == v->p ? p : NULL;
    }
    return n || !a.serial ? other(c, k, n) : NULL;
}

/**
 * Take a page out of what is around it.
 * @param p (Page*)
 * @return (void)
 */
static void detach(Page* p) {
    Page* up = p->parent;
    for (size_t i = 0; up && i < up->frames.n; i++)
        if (up->frames.p[i] == p) {
            vec_remove(&up->frames, i);
            break;
        }
    if (p->frame_el && p->frame_el->n.parent)
        node_remove(&p->frame_el->n);
    p->frame_el = NULL;
    p->parent   = NULL;
}

/**
 * Put a page here that is a frame into its place among those that stand for the others.
 * @param c (Clan*)
 * @param v (FarView*)
 * @return (void)
 */
static void attach(Clan* c, FarView* v) {
    const FarKin* k = kin_of(c, v->number);
    Page* p         = v->p;
    if (!k || !k->in.number || !p)
        return;
    const FarNode* n = node_of(kin_of(c, k->in.number), k->in.serial);
    Page* up         = window_at(c, (FarAddress){k->in.number, n ? n->up : 0});
    if (!up || up == p)
        return;
    if (p->parent != up) {
        detach(p);
        p->parent = up;
        p->root   = true;
        p->group  = up->group;
        vec_push(&up->frames, p);
        hang(up, p, n && n->named ? n->name : S(""));
    }
    if (n && n->named)
        el_set(p->frame_el, A_name, n->name);
    el_set(p->frame_el, ATOM("allow"), k->allow);
    el_set(p->frame_el, A_src, k->src);
    if (k->fills)
        el_set(p->frame_el, ATOM("allowfullscreen"), S(""));
    if (k->bare)
        el_set(p->frame_el, ATOM("credentialless"), S(""));
    if (!page_name(p).n && k->name.n)
        page_set_name(p, k->name);
}

/**
 * Bring the pages that stand for others up to date, and drop those whose frames are gone.
 * @param c (Clan*)
 * @return (void)
 */
static void refresh(Clan* c) {
    for (size_t i = c->others.n; i-- > 0;) {
        Page* p          = browser_page(far_child.b, c->others.p[i]);
        const FarKin* k  = p && p->away ? kin_of(c, p->away->at.number) : NULL;
        const FarNode* n = k ? node_of(k, p->away->at.serial) : NULL;
        if (!k || (p->away->at.serial && !n)) {
            if (p)
                page_drop(p);
            vec_remove(&c->others, i);
            continue;
        }
        if (!n) {
            p->w   = (int)c->k.w;
            p->hgt = (int)c->k.h;
        }
        const FarKin* in = n && n->child ? kin_of(c, n->child) : NULL;
        const Str origin = in ? in->origin : n ? n->origin : k->origin;
        if (!str_eq(p->v->site->ser, origin.n ? origin : S("null")))
            page_stands_for(p, origin);
        describe(p,
                 in  ? in->is
                 : n ? n->is
                     : k->is,
                 in  ? in->features
                 : n ? n->features
                     : k->features,
                 n ? n->name : k->name);
    }
}

/**
 * Have the bare frames of a tab go by one name in all processes: the first that any of them took.
 * @param c (Clan*)
 * @return (void)
 */
static void name_bare(Clan* c) {
    const Page* top = window_at(c, (FarAddress){c->k.tab, 0});
    if (top && c->k.bare.n)
        set_own(&top->v->bare_part, c->k.bare);
}

/**
 * Take in which pages and frames a tab has.
 * @param bytes (Str)
 * @return (void)
 */
static void take_kin(Str bytes) {
    Clan* c = NULL;
    FarKins k;
    Arena mem = {0};
    Pack p    = {.in = bytes, .mem = &mem};
    far_pack_kins(&p, &k);
    if (p.bad || !k.n) {
        arena_free(&mem);
        return;
    }
    for (size_t i = 0; i < g_clans.n && !c; i++)
        c = g_clans.p[i]->k.tab == k.tab ? g_clans.p[i] : NULL;
    if (!c) {
        c = xcalloc(1, sizeof *c);
        vec_push(&g_clans, c);
    }
    engine_enter(far_child.b);
    arena_free(&c->mem);
    c->mem = mem;
    c->k   = k;

    for (u32 i = 0; i < k.n; i++) {
        FarView* v = far_view_of(k.p[i].number);
        if (v) {
            v->kin_told = true;
            attach(c, v);
        }
    }
    refresh(c);
    name_bare(c);
    engine_leave(far_child.b);
}

/**
 * Take in what the browser says of the pages in a tab.
 * @param parts (Str)
 * @param rest (Str)
 * @return (void)
 */
void away_kin(Str parts, Str rest) {
    Buf all = {0};
    buf_puts(&all, parts);
    buf_puts(&all, rest);
    take_kin(buf_str(&all));
    buf_free(&all);
}

/**
 * A page was made for a number that the browser has given out: it may be a frame.
 * @param v (FarView*)
 * @return (void)
 */
void away_view_made(FarView* v) {
    give_opener(v);
    Clan* c = clan_of(v->number);
    if (!c)
        return;
    v->kin_told = true;
    attach(c, v);
    name_bare(c);
    mask_draw(v->p);
}

/**
 * A page has gone: forget the tabs that nothing here is part of any more.
 * @return (void)
 */
void away_view_gone(void) {
    for (size_t i = g_clans.n; i-- > 0;) {
        Clan* c   = g_clans.p[i];
        bool here = false;
        for (u32 k = 0; k < c->k.n && !here; k++) {
            const FarView* v = far_view_of(c->k.p[k].number);
            here             = v && v->p;
        }
        if (here)
            continue;
        vec_remove(&g_clans, i);
        engine_enter(far_child.b);
        for (size_t k = 0; k < c->others.n; k++) {
            Page* p = browser_page(far_child.b, c->others.p[k]);
            if (p)
                page_drop(p);
        }
        engine_leave(far_child.b);
        vec_free(&c->others);
        arena_free(&c->mem);
        free(c);
    }
}

/**
 * A page that is a frame goes together with what is around it: the browser closes it in a moment.
 * @param p (Page*)
 * @return (void)
 */
void away_root_gone(Page* p) {
    FarView* v = far_view_at(p);
    if (v) {
        if (far_child.host && far_child.host->gone)
            far_child.host->gone(p);
        v->p = NULL;
    }
    drop_own(&p->allow);
}

/**
 * Return how many frames a page has that stands for another one.
 * @param p (const Page*)
 * @return (int)
 */
int away_nframes(const Page* p) {
    const Clan* c      = clan_of(p->away->at.number);
    const FarKin* k    = c ? kin_of(c, p->away->at.number) : NULL;
    u32 up             = p->away->at.serial;
    int n              = 0;
    const FarNode* own = node_of(k, up);
    if (own && own->child) {
        k  = kin_of(c, own->child);
        up = 0;
    }
    for (u32 i = 0; k && i < k->n; i++)
        n += k->p[i].up == up;
    return n;
}

/**
 * Return a frame of a page that stands for another one.
 * @param p (const Page*)
 * @param i (int)
 * @return (Page*) or NULL
 */
Page* away_frame(const Page* p, int i) {
    Clan* c            = clan_of(p->away->at.number);
    const FarKin* k    = c ? kin_of(c, p->away->at.number) : NULL;
    u32 up             = p->away->at.serial;
    const FarNode* own = node_of(k, up);
    if (own && own->child) {
        k  = kin_of(c, own->child);
        up = 0;
    }
    for (u32 j = 0; k && j < k->n; j++)
        if (k->p[j].up == up && !i--)
            return window_at(c, (FarAddress){k->number, k->p[j].serial});
    return NULL;
}

/**
 * Say something about a frame.
 * @param c (Page*) a frame of a document here that is away
 * @param what (u32) FarTell
 * @param a (Str)
 * @param b (Str)
 * @return (void)
 */
static void say(Page* c, u32 what, Str a, Str b) {
    const FarView* v = far_view_at(c);
    if (v)
        far_child_tell(v, what, c->serial, a, b);
}

/**
 * Say what others may know of a document.
 * @param v (const View*)
 * @return (u32) FarKinIs
 */
static u32 kin_is(const View* v) {
    return (v->isolates ? KIN_ISOLATES : 0) | v->embed * KIN_EMBED |
           (v->site_keyed ? KIN_KEYED : 0);
}

/**
 * Collect the frames of a page.
 * @param p (Page*)
 * @param k (FarKin*) with room for FAR_NODES_MAX
 * @param up (u32)
 * @return (void)
 */
static void collect(Page* p, FarKin* k, u32 up) {
    for (int i = 0; i < page_nframes(p) && k->n < FAR_NODES_MAX; i++) {
        Page* c = page_frame(p, i);
        if (!c || c->dead || c->root)
            continue;
        const Str by = c->frame_el ? el_get(c->frame_el, A_name) : S("");
        k->p[k->n++] = (FarNode){.serial   = c->serial,
                                 .up       = up,
                                 .child    = c->away != NULL,
                                 .is       = kin_is(c->v),
                                 .named    = by.n && str_eq(by, page_name(c)),
                                 .name     = page_name(c),
                                 .origin   = c->v->site->ser,
                                 .features = c->v->features};
        if (!c->away)
            collect(c, k, c->serial);
    }
}

/**
 * Tell the browser which frames a page has, if it wants to know and they are others than before.
 * @param v (FarView*)
 * @param now (bool) it needs to know, as the document of one is asked for
 * @return (void)
 */
void away_report(FarView* v, bool now) {
    if (!v->p || !(now || v->kin_told))
        return;
    Arena a       = {0};
    const View* w = v->p->v;
    FarKin k      = {.number   = v->number,
                     .is       = kin_is(w),
                     .origin   = w->site->ser,
                     .features = w->features,
                     .name     = page_name(v->p)};
    Buf b         = {0};
    k.p           = arena_array(&a, FarNode, FAR_NODES_MAX);
    collect(v->p, &k, 0);
    far_pack_kin(&(Pack){.out = &b}, &k);
    if (!str_eq(buf_str(&b), buf_str(&v->kin))) {
        far_child_tell(v, FAR_KIN, 0, S(""), buf_str(&b));
        v->kin.n = 0;
        buf_puts(&v->kin, buf_str(&b));
    }
    buf_free(&b);
    arena_free(&a);
}

/**
 * Append how large a frame is, what can be seen of it and what its element allows.
 * @param c (Page*)
 * @param w (int) points of its view, 0: it is not shown
 * @param h (int)
 * @param out (Buf*) FarBox
 * @return (void)
 */
static void about(Page* c, int w, int h, Buf* out) {
    Element* e     = c->frame_el;
    Box* box       = e ? box_of(&e->n) : NULL;
    const View* up = c->parent->v;
    FarBox b       = {.w       = (u32)CLAMP(w, 1, 32767),
                      .h       = (u32)CLAMP(h, 1, 32767),
                      .zoom    = c->zoom,
                      .shown   = box != NULL && w > 0 && h > 0,
                      .dark    = c->dark,
                      .sandbox = c->sandbox,
                      .name    = page_name(c)};
    if (e) {
        b.fills = el_has(e, ATOM("allowfullscreen"));
        b.allow = el_get(e, ATOM("allow"));
        b.src   = el_get(e, A_src);
    }
    if (box) {
        Rect r = box_page_rect(box, true), in = box_content_rect(box), all = {0};
        r = (Rect){r.x + in.x - up->sx, r.y + in.y - up->sy, in.w, in.h};
        page_view_size(up->p, &all.w, &all.h);
        if (up->p->root)
            all = rect_intersect(all, up->p->sight);
        const Rect seen = rect_intersect(r, all);
        if (!rect_empty(seen))
            b.seen = (Rect){seen.x - r.x, seen.y - r.y, seen.w, seen.h};
    }
    far_pack_box(&(Pack){.out = out}, &b);
}

/**
 * Append what the browser has to know of a frame before its document comes.
 * @param c (Page*)
 * @param out (Buf*) FarBox
 * @return (void)
 */
void away_about(Page* c, Buf* out) { about(c, c->w, c->hgt, out); }

/**
 * Tell the browser how a frame lies in the page now, if that has changed.
 * @param c (Page*) that is away
 * @param w (int) points of its view, 0: it is not shown
 * @param h (int)
 * @return (void)
 */
void away_size(Page* c, int w, int h) {
    Buf out = {0};
    if (!c->away->own)
        return;
    about(c, w, h, &out);
    if (!str_eq(buf_str(&out), buf_str(&c->away->told))) {
        c->away->told.n = 0;
        buf_puts(&c->away->told, buf_str(&out));
        say(c, FAR_BOX, S(""), buf_str(&out));
    }
    buf_free(&out);
}

/**
 * Tell whether the policy of the page around a frame has no place for the origin that its document
 * turned out to have, after redirects or when the frame went on by itself.
 * @param n (const Nav*)
 * @param origin (Str)
 * @return (bool)
 */
static bool is_barred(const Nav* n, Str origin) {
    View* up = n->p->parent->v;
    return live(up) && !str_eq(origin, S("null")) &&
           !csp_url(up, S("iframe"), origin, NULL, false, n->url);
}

/**
 * Tell whether a frame has a document elsewhere that is still coming in.
 * @param p (const Page*)
 * @return (bool)
 */
bool away_waits(const Page* p) { return p->away && !p->away->loaded; }

/**
 * A frame gets a document here, or goes: it is not away any more, if it was.
 * @param p (Page*)
 * @return (void)
 */
void away_end(Page* p) {
    Away* a = p->away;
    if (!a)
        return;
    if (a->own)
        say(p, FAR_LOST, S(""), S(""));
    p->away = NULL;
    drop_own(&a->asked);
    buf_free(&a->told);
    free(a);
}

/**
 * Replace the document of a page by an empty one that stands for another.
 * @param p (Page*)
 * @param origin (Str) of the other
 * @return (View*) the old one, dropped
 */
static View* view_stand_in(Page* p, Str origin) {
    View* old      = p->v;
    Site* s        = site_opaque();
    View* v        = view_new(p, S("about:blank"), s, DOC_HTML, (Str){0});
    p->csp_sandbox = 0;
    site_unref(s);
    v->scripting = false;
    page_blank(v);
    view_drop(old);
    p->v = v;
    page_stands_for(p, origin);
    view_unobserve(v);
    return old;
}

/**
 * Put an empty page into the place of a document that another process has got.
 * @param n (Nav*) ready
 * @return (bool) false: nobody else has it
 */
bool away_commit(Nav* n) {
    static const Str mark = S(FAR_ELSEWHERE);
    Page* p               = n->p;
    if (is_inner(p) && str_eq(n->err, S(FAR_NOWHERE))) {
        p->nav = NULL;
        nav_drop(n);
        page_loading(p, false, 1);
        return true;
    }
    if (!is_inner(p) || !str_starts(n->err, mark))
        return false;
    const Str origin = str_sub(n->err, mark.n, n->err.n);
    if (is_barred(n, origin)) {
        say(p, FAR_LOST, S(""), S(""));
        set_own(&n->err, S("blocked: content security policy"));
        return false;
    }
    if (!nav_leave(n))
        return true;
    p->nav    = NULL;
    View* old = view_stand_in(p, origin);
    Away* a   = xcalloc(1, sizeof *a);
    if (p->away) {
        drop_own(&p->away->asked);
        buf_free(&p->away->told);
        free(p->away);
    }
    p->away  = a;
    a->own   = true;
    a->asked = own(n->url);
    history_commit(p, n, p->v);
    set_own(&page_entry(p)->url, n->url);
    page_entry(p)->foreign = true;
    if (old->web)
        web_window_left(old->web);
    FarView* at = far_view_at(p);
    a->at       = (FarAddress){at ? at->number : 0, p->serial};
    nav_drop(n);
    away_size(p, p->w, p->hgt);
    p->parent->v->force = true;
    page_mark_dirty(p);
    return true;
}

/**
 * Handle a new address for a frame that is away, if that is only another part of its document.
 * @param p (Page*)
 * @param url (Str)
 * @param m (HistMode)
 * @return (bool) false: it is asked for as usual
 */
bool away_goes(Page* p, Str url, HistMode m) {
    const Away* a      = p->away;
    const ptrdiff_t to = str_find_ch(url, '#'), at = str_find_ch(a->asked, '#');
    if (!a->own || to < 0 || (m != HIST_PUSH && m != HIST_REPLACE) ||
        !str_eq(str_sub(url, 0, (size_t)to),
                str_sub(a->asked, 0, at < 0 ? a->asked.n : (size_t)at)))
        return false;
    say(p, FAR_PART, url, S(""));
    return true;
}

/**
 * Find the page that stands for the other end of a tie.
 * @param tie (u32)
 * @return (Page*) or NULL
 */
static Page* tied(u32 tie) {
    const Browser* b = far_child.b;
    for (size_t i = 0; i < b->pages.n; i++)
        if (b->pages.p[i]->away && b->pages.p[i]->away->tie == tie)
            return b->pages.p[i];
    return NULL;
}

/**
 * Take in what becomes of a tie.
 * @param number (u32) of a page, which may be still to come
 * @param q (const FmCall*)
 * @return (void)
 */
void away_tied(u32 number, const FmCall* q) {
    FarView* v = far_view_of(number);
    if (q->b == TIE_HERE) {
        for (size_t i = g_awaited.n; i-- > 0;)
            if (!tied(g_awaited.p[i].tie))
                vec_remove(&g_awaited, i);
        vec_push(&g_awaited, ((Awaited){number, q->a, q->c}));
    } else if (q->b == TIE_AWAY) {
        if (v)
            v->tie = q->a;
    } else {
        Page* p = tied(q->a);
        engine_enter(far_child.b);
        if (p)
            page_drop(p);
        engine_leave(far_child.b);
    }
}

/**
 * Return the page that stood for a window which comes back to this process.
 * @param number (u32) of the new page
 * @return (Page*) NULL: there is none
 */
Page* away_back(u32 number) {
    for (size_t i = 0; i < g_awaited.n; i++) {
        Page* p = g_awaited.p[i].number == number ? tied(g_awaited.p[i].tie) : NULL;
        if (!p)
            continue;
        vec_remove(&g_awaited, i);
        away_end(p);
        return p;
    }
    return NULL;
}

/**
 * Give a new page something that stands for who has opened its window, if somebody elsewhere has.
 * @param v (FarView*)
 * @return (void)
 */
static void give_opener(FarView* v) {
    for (size_t i = 0; i < g_awaited.n; i++) {
        if (g_awaited.p[i].number != v->number)
            continue;
        Page* by  = page_stand_in_new(far_child.b, NULL, S("null"));
        by->away  = xcalloc(1, sizeof *by->away);
        *by->away = (Away){.at = {g_awaited.p[i].by, 0}, .tie = g_awaited.p[i].tie, .loaded = true};
        view_unobserve(by->v);
        v->p->opener = by;
        vec_remove(&g_awaited, i);
        return;
    }
}

/**
 * Have the page of a window that goes on in another process stand for it, as scripts here have a
 * hold of it, unless its own last ones have ended that.
 * @param v (FarView*) about to go
 * @return (bool) false: nobody has
 */
bool away_stays(FarView* v) {
    Page* p = v->p;
    if (!v->tie || !p || p->dead || !p->opener)
        return false;
    engine_enter(p->b);
    view_unload_events(p->v, false);
    if (p->dead || !p->opener) {
        engine_leave(p->b);
        return p->dead;
    }
    if (p->nav)
        nav_drop(p->nav);
    p->nav          = NULL;
    p->away         = xcalloc(1, sizeof *p->away);
    *p->away        = (Away){.tie = v->tie, .opened = true, .loaded = true};
    p->h            = (PageHost){0};
    p->sandbox      = 0;
    const View* old = view_stand_in(p, S("null"));
    if (old->web)
        web_window_left(old->web);
    engine_leave(p->b);
    return true;
}

/**
 * Have the browser close a window that was opened here, when it stands for one of another process.
 * @param p (Page*)
 * @return (bool) false: its document is here
 */
bool away_close(Page* p) {
    if (!p->away)
        return false;
    const FarView* v = p->away->opened && p->opener ? far_view_at(p->opener) : NULL;
    if (v && !p->closing) {
        p->closing = true;
        far_child_tell(v, FAR_TIE_CLOSE, p->away->tie, S(""), S(""));
    }
    return true;
}

/**
 * Return the page whose script sends a window elsewhere that is at the other end of a tie.
 * @param p (const Page*) what stands for it
 * @return (const FarView*) or NULL
 */
static const FarView* sender(const Page* p) {
    if (p->away->opened)
        return p->opener ? far_view_at(p->opener) : NULL;
    for (size_t i = 0; i < far_child.views.n; i++)
        if (far_child.views.p[i]->p && far_child.views.p[i]->p->opener == p)
            return far_child.views.p[i];
    return NULL;
}

/**
 * Let the browser send a window somewhere that stands for one of another process.
 * @param n (const Nav*)
 * @return (bool) false: it is a frame of a document here, which asks for documents as always
 */
bool away_left(const Nav* n) {
    const Away* a    = n->p->away;
    const FarView* v = far_child.views.n ? far_child.views.p[0] : NULL;
    if (!a || a->own)
        return false;
    for (size_t i = 0; i < far_child.views.n; i++) {
        const FarView* x = far_child.views.p[i];
        if (x->p && !x->p->dead && top_of(x->p) == top_of(n->p) &&
            (!n->site || site_same(x->p->v->site, n->site)))
            v = x;
    }
    if (a->tie)
        v = sender(n->p);
    if (!v)
        return true;
    const Str body = far_send_parts(far_child.c, n->body);
    far_child_send(v, FM_GO,
                   &(FmGo){.url      = str_sub(n->url, 0, 128 << 10),
                           .method   = n->method,
                           .type     = str_sub(n->ctype, 0, 1024),
                           .referrer = str_sub(n->referrer, 0, 64 << 10),
                           .policy   = str_sub(n->policy, 0, 256),
                           .how      = n->mode == HIST_PUSH ? HIST_PUSH : HIST_REPLACE,
                           .steps    = 1000,
                           .number   = a->at.number,
                           .serial   = a->at.serial,
                           .tie      = a->tie,
                           .doc      = far_doc_now(v),
                           .body     = body});
    return true;
}

/**
 * Go to another entry of the document of a frame that is away.
 * @param p (Page*)
 * @param to (int) index in its history here
 * @return (void)
 */
void away_travel(Page* p, int to) {
    int first = to;
    while (first > 0 && p->hist.p[first - 1].doc == p->v->id)
        first--;
    const u32 at = (u32)(to - first);
    say(p, FAR_STEP, S(""), str_n((const char*)&at, sizeof at));
}

static bool g_painting;
static Surface* g_under;
static FarHoles g_holes;
static FarHole g_hole[FAR_HOLES_MAX];

/**
 * Leave a hole for the picture of a frame, which the browser has.
 * @param p (Page*)
 * @param c (Canvas*)
 * @param r (Rect) where it lies
 * @return (bool) false: its document is here
 */
bool away_paint(Page* p, Canvas* c, Rect r) {
    if (!p->away)
        return false;
    const Mat m = canvas_transform(c);
    f32 w, h, alpha;
    page_view_size(p, &w, &h);
    const f32 dpr = p->dpr * p->zoom;
    if (!g_painting || !(w > 0) || !(h > 0))
        return true;
    FarHole x = {.serial = p->serial, .alpha = 1};

    const Mat to = {r.w / w / dpr, 0, 0, r.h / h / dpr, r.x, r.y};
    x.at         = mat_mul(m, to);
    x.over       = !canvas_cut_keep(c, r, g_under, &x.clip, &alpha);
    x.alpha      = alpha;
    for (u32 i = 0; i < g_holes.n; i++)
        if (g_hole[i].serial == x.serial)
            return true;
    if (g_holes.n < FAR_HOLES_MAX)
        g_hole[g_holes.n++] = x;
    return true;
}

/**
 * Tell whether a page, or a frame of it whose document is here too, has one that is elsewhere.
 * @param p (const Page*)
 * @return (bool)
 */
bool away_any(const Page* p) {
    for (size_t i = 0; i < p->frames.n; i++)
        if (p->frames.p[i]->away || away_any(p->frames.p[i]))
            return true;
    return false;
}

/**
 * A page is about to be gone through and painted for the browser: note where frames lie.
 * @param v (FarView*) whose picture on the screen it is, NULL: it is another picture
 * @return (void)
 */
void away_begin(FarView* v) {
    g_holes.n  = 0;
    g_painting = true;
    g_under    = v && v->under.px ? &v->under : NULL;
}

/**
 * Append a picture that is painted for the browser at other times, on paper or of all of a page,
 * and where the frames lie in it that only the browser has.
 * @param s (const Surface*) painted since away_begin
 * @param out (Buf*)
 * @return (void)
 */
void away_still(const Surface* s, Buf* out) {
    g_painting = false;
    g_holes.p  = g_hole;
    for (int y = 0; y < s->h; y++)
        buf_put(out, s->px + (size_t)y * (size_t)s->stride, (size_t)s->w * 4);
    if (g_holes.n)
        far_pack_holes(&(Pack){.out = out}, &g_holes);
    g_holes.n = 0;
}

/**
 * Append where frames lie in the picture for the screen that was painted, if there are any.
 * @param v (const FarView*)
 * @param out (Buf*) FarHoles
 * @return (void)
 */
void away_holes(const FarView* v, Buf* out) {
    ViewList vs = {0};
    g_painting  = false;
    g_holes.p   = g_hole;
    views_of(v->p, &vs);
    for (size_t i = 0; i < vs.n; i++)
        if (vs.p[i]->p->frames.n)
            frames_layout(vs.p[i]);
    vec_free(&vs);
    if (g_holes.n)
        far_pack_holes(&(Pack){.out = out}, &g_holes);
    g_holes.n = 0;
}

/**
 * Tell the browser on which frame the mouse is, if on any, for the event that is handled now.
 * @param v (const FarView*)
 * @param c (const Page*) the frame, NULL: the mouse is on the page itself
 * @param s (const Spot*) or NULL
 * @return (void)
 */
static void pass(const FarView* v, const Page* c, const Spot* s) {
    Buf b     = {0};
    FarPass x = {.event = far_child.event};
    if (c) {
        x.x = s->x * c->zoom;
        x.y = s->y * c->zoom;
    }
    far_pack_pass(&(Pack){.out = &b}, &x);
    far_child_tell(v, FAR_PASS, c ? c->serial : 0, S(""), buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether something dragged over a page is on a frame whose document is elsewhere.
 * @param top (Page*)
 * @param m (const MouseInfo*)
 * @param frame (u32*) gets the frame then
 * @param at (Buf*) gets FarPass: where in the frame
 * @return (bool)
 */
bool away_drag(Page* top, const MouseInfo* m, u32* frame, Buf* at) {
    if (top->parent && !top->root)
        return false;
    const Spot s = spot_at(top, m->x / top->zoom, m->y / top->zoom);
    if (!s.away)
        return false;
    FarPass x = {.x = s.x * s.away->zoom, .y = s.y * s.away->zoom};
    *frame    = s.away->serial;
    far_pack_pass(&(Pack){.out = at}, &x);
    return true;
}

/**
 * While a button that went down on such a frame is held, all that the mouse does is for it.
 * @param top (Page*)
 * @param s (Spot*) filled in
 * @return (bool) false: none is
 */
bool away_held(Page* top, Spot* s) {
    const FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    Page* c          = v && v->held ? browser_page(top->b, v->held) : NULL;
    if (!c || !c->away || !c->frame_el || !live(c->parent->v))
        return false;
    *s = (Spot){.v    = c->parent->v,
                .el   = c->frame_el,
                .away = c,
                .x    = pointer_of(top)->x,
                .y    = pointer_of(top)->y};
    view_client(c->v, &s->x, &s->y);
    return true;
}

/**
 * A button goes up that went down on such a frame.
 * @param top (Page*)
 * @return (bool) false: it did not
 */
bool away_release(Page* top) {
    FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    Spot s;
    if (!v || !v->held)
        return false;
    if (away_held(top, &s))
        pass(v, s.away, &s);
    if (!pointer_of(top)->last.buttons)
        v->held = 0;
    return true;
}

/**
 * Hand an event of the mouse on when it is on a frame whose document is elsewhere.
 * @param top (Page*)
 * @param s (const Spot*) NULL: the mouse has left
 * @param real (bool) false: only the page has changed under the mouse
 * @return (bool) true: nobody here gets it
 */
bool away_mouse(Page* top, const Spot* s, bool real) {
    FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    if (!v || (v->over == 0 && !(s && s->away)))
        return false;
    if (s && s->away) {
        v->over = s->away->serial;
        if (real)
            pass(v, s->away, s);
        return true;
    }
    v->over = 0;
    pass(v, NULL, NULL);
    return false;
}

/**
 * A button goes down on a frame whose document is elsewhere: it gets the focus and the event.
 * @param top (Page*)
 * @param chord (bool) another button is held already
 * @param s (const Spot*)
 * @return (bool) false: it is no such frame
 */
bool away_press(Page* top, bool chord, const Spot* s) {
    FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    if (!v || chord || !s->away)
        return false;
    const u32 serial = s->away->serial;
    if (control_hooks.light_dismiss) {
        const Spot at = *s;
        View* w       = s->v;
        control_hooks.light_dismiss(w->p, NULL, &pointer_of(top)->last, true);
        const Page* c = browser_page(top->b, serial);
        if (!c || top->dead || c != at.away)
            return true;
    }
    if (live(s->v))
        view_activated(s->v);
    v->over = v->held = serial;
    away_focus(s->away, FOCUS_MOUSE);
    if (browser_page(top->b, serial))
        pass(v, s->away, s);
    return true;
}

/**
 * The wheel was turned in a page that is a frame, and nothing in it has moved: what is around it
 * may.
 * @param top (Page*)
 * @param dx (f32) CSS px
 * @param dy (f32)
 * @return (void)
 */
void away_chain(Page* top, f32 dx, f32 dy) {
    const Point by = {dx, dy};
    if (top->root)
        far_child_tell(far_view_at(top), FAR_CHAIN, 0, S(""), str_n((const char*)&by, sizeof by));
}

/**
 * Something in a page that is a frame is to be seen: what is around it scrolls.
 * @param root (Page*)
 * @return (void)
 */
void away_reveal(Page* root) {
    if (root->root)
        far_child_tell(far_view_at(root), FAR_REVEAL, 0, S(""), S(""));
}

/**
 * Tell the browser where the focus of a page is, if it does not know.
 * @param v (FarView*)
 * @param serial (u32) of a frame, 0: in the page itself
 * @param how (u32) 0, or 1 + forward: the Tab key brings it into the frame
 * @return (void)
 */
static void tell_focus(FarView* v, u32 serial, u32 how) {
    if (v->focus == serial && !how)
        return;
    v->focus = serial;
    far_child_tell(v, FAR_FOCUS, serial, S(""), str_n((const char*)&how, sizeof how));
}

/**
 * Give the focus to a frame if its document is elsewhere.
 * @param c (Page*) or NULL
 * @param how (FocusHow)
 * @return (bool) false: it is here
 */
bool away_focus(Page* c, FocusHow how) {
    FarView* v = c && c->away && c->away->own ? far_view_at(c) : NULL;
    if (!v)
        return false;
    const u32 serial = c->serial;
    focus_away(c);
    if (browser_page(far_child.b, serial))
        tell_focus(v, serial, how == FOCUS_KEY ? 2 - v->backwards : 0);
    return true;
}

/**
 * Note which way the Tab key goes, for a frame that it may lead into.
 * @param top (Page*)
 * @param forward (bool)
 * @return (void)
 */
void away_turns(Page* top, bool forward) {
    FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    if (v)
        v->backwards = !forward;
}

/**
 * The focus has moved in a page: what the user types goes there from now on, and to no frame.
 * @param top (Page*)
 * @param any (bool) something has it
 * @return (void)
 */
void away_focused(Page* top, bool any) {
    FarView* v = far_child.b == top->b ? far_view_at(top) : NULL;
    if (!v || top->dead || focused_view(top)->p->away)
        return;
    if (v->focus || (any && top->root && !top->focused)) {
        v->focus = UINT32_MAX;
        tell_focus(v, 0, 0);
    }
}

/**
 * Do what the browser wants of the Tab key in a page.
 * @param v (FarView*)
 * @param serial (u32) of the frame that has the focus and is at its end, or 0
 * @param forward (bool)
 * @param what (FarTabDo)
 * @return (u32) 1: the focus goes on outside of the page
 */
static u32 tab(FarView* v, u32 serial, bool forward, FarTabDo what) {
    Page *p = v->p, *c = browser_page(far_child.b, serial);
    View* from = c && c->away && root_of(c) == p ? c->parent->v : focused_view(p);
    bool out   = false;
    engine_enter(p->b);
    if (what == TAB_LOOK) {
        out = focus_ends(p, from, forward);
    } else if (what == TAB_CLEAR) {
        focus_set(p->v, NULL, FOCUS_KEY);
        v->focus = 0;
        if (p->root && live(p->v) && p->v->web)
            web_dispatch_simple(p->v->web, NULL, S("blur"), (EventInit){0});
    } else {
        if (!focus_step_from(p, from, forward, p->root ? &out : NULL))
            out = p->root;
        if (out) {
            focus_set(p->v, NULL, FOCUS_KEY);
            v->focus = 0;
        }
    }
    engine_leave(p->b);
    return out;
}

/**
 * Send a frame where the browser wants it: its document or another process has asked for that.
 * @param c (Page*)
 * @param url (Str) FAR_WAY and a number
 * @param replace (bool)
 * @return (void)
 */
static void send_to(Page* c, Str url, bool replace) {
    Nav* n      = nav_new(c, url);
    n->mode     = replace || c->v->initial ? HIST_REPLACE : HIST_PUSH;
    n->from_web = true;
    n->site     = site_ref(c->parent->v->site);
    nav_start(n);
}

/**
 * Take in something about a frame of a page.
 * @param v (FarView*)
 * @param q (const FmCall*)
 * @param text (Str)
 * @return (void)
 */
static void frame_news(FarView* v, const FmCall* q, Str text) {
    Page* c = browser_page(far_child.b, q->a);
    Point by;
    if (!c || root_of(c) != v->p || c == v->p || (!c->away && q->b != NEWS_GO))
        return;
    engine_enter(c->b);
    switch ((FrameNews)q->b) {
    case NEWS_LOADED:
        if (!c->away->loaded) {
            c->away->loaded = true;
            frame_loaded(c);
        }
        break;
    case NEWS_CRASHED:
        c->away->own = false;
        nav_crashed(c);
        break;
    case NEWS_GO:
        send_to(c, text, q->c);
        break;
    case NEWS_ENTRY:
        history_entry_elsewhere(c, text, q->c);
        break;
    case NEWS_FOCUS:
        v->focus = c->serial;
        focus_away(c);
        break;
    case NEWS_WHEEL:
        if (text.n == sizeof by) {
            memcpy(&by, text.p, sizeof by);
            if (!scroll_from(c->parent->v, &c->frame_el->n, by.x, by.y, false) && !v->p->dead)
                away_chain(v->p, by.x, by.y);
        }
        break;
    case NEWS_REVEAL:
        page_scroll_into_view(c->parent, c->frame_el, S("nearest"), S("nearest"), false);
        if (v->p && v->p->root)
            far_child_tell(v, FAR_REVEAL, 0, S(""), S(""));
        break;
    case NEWS_FILLS:
        if (page_web(c->parent))
            web_fullscreen_frame(page_web(c->parent), c->frame_el, q->c);
        break;
    }
    engine_leave(far_child.b);
}

/**
 * Hand a message to one of the windows here.
 * @param v (FarView*)
 * @param q (const FmCall*) for a frame in its page, or that; or it came by a tie
 * @param bytes (Str)
 * @return (void)
 */
static void posted(FarView* v, const FmCall* q, Str bytes) {
    Arena a     = {0};
    Pack p      = {.in = bytes, .mem = &a};
    FarPosted x = {0};
    Page* to    = q->a ? browser_page(far_child.b, q->a) : v->p;
    Page* tie   = q->b ? tied(q->b) : NULL;
    if (q->b)
        to = !tie ? NULL : tie->away->opened ? tie->opener : v->p;
    far_pack_posted(&p, &x);
    Clan* c = clan_of(v->number);
    if (!p.bad && to && root_of(to) == v->p && !to->away && to->v->scripting) {
        engine_enter(to->b);
        web_posted(page_web(to), &(WebPosted){.from   = tie ? tie
                                                        : c ? window_at(c, x.from)
                                                            : NULL,
                                              .origin = x.origin,
                                              .want   = x.want,
                                              .bytes  = x.bytes});
        engine_leave(far_child.b);
    }
    arena_free(&a);
}

/**
 * Do what the browser calls for about frames.
 * @param v (FarView*)
 * @param q (const FmCall*)
 * @param bytes (Str)
 * @param r (FmResult*)
 * @return (bool) false: that is not what it wants
 */
bool away_called(FarView* v, const FmCall* q, Str bytes, FmResult* r) {
    u64 id;
    switch ((FarCall)q->what) {
    case FAR_FRAME:
        frame_news(v, q, bytes);
        return true;
    case FAR_SEEN:
        if (bytes.n == sizeof(Rect)) {
            memcpy(&v->p->sight, bytes.p, sizeof(Rect));
            page_mark_dirty(v->p);
        }
        return true;
    case FAR_POSTED:
        posted(v, q, bytes);
        return true;
    case FAR_PORT_IS:
        if (bytes.n >= sizeof id) {
            memcpy(&id, bytes.p, sizeof id);
            web_port_got(id, str_sub(bytes, sizeof id, bytes.n), q->a);
        }
        return true;
    case FAR_TAB:
        r->a = q->c < TAB_DOS ? tab(v, q->a, q->b, (FarTabDo)q->c) : 0;
        return true;
    default:
        return false;
    }
}

/**
 * WebWires.post.
 * @param ud (void*)
 * @param to (Page*)
 * @param from (Page*)
 * @param origin (Str)
 * @param want (Str)
 * @param bytes (Str)
 * @return (void)
 */
static void post(void* ud, Page* to, Page* from, Str origin, Str want, Str bytes) {
    const FarView* v = far_view_at(from);
    Buf b            = {0};
    UNUSED(ud);
    if (!v || !to->away)
        return;
    if (to->away->tie) {
        const Str some = far_send_parts(far_child.c, bytes);
        far_child_send(v, FM_TELL,
                       &(FmAsk){.what = FAR_TIE_POST,
                                .n    = to->away->tie,
                                .doc  = far_doc_now(v),
                                .a    = want,
                                .top  = origin,
                                .b    = some});
        return;
    }
    const FarAddress ends[2] = {to->away->at, {v->number, from == v->p ? 0 : from->serial}};
    buf_put(&b, ends, sizeof ends);
    buf_puts(&b, bytes);
    const Str left = far_send_parts(far_child.c, buf_str(&b));
    far_child_send(
        v, FM_TELL,
        &(FmAsk){.what = FAR_POST, .doc = far_doc_now(v), .a = want, .top = origin, .b = left});
    buf_free(&b);
}

/**
 * WebWires.port.
 * @param ud (void*)
 * @param id (u64)
 * @param bytes (Str)
 * @param over (bool)
 * @return (void)
 */
static void port(void* ud, u64 id, Str bytes, bool over) {
    Buf b = {0};
    UNUSED(ud);
    buf_put(&b, &id, sizeof id);
    buf_puts(&b, bytes);
    const Str left = far_send_parts(far_child.c, buf_str(&b));
    far_child_send(NULL, FM_TELL, &(FmAsk){.what = FAR_PORT, .n = over, .b = left});
    buf_free(&b);
}

/**
 * Have what scripts send to windows elsewhere go to the browser.
 * @return (void)
 */
void away_install(void) { web_wires_use(&(WebWires){.post = post, .port = port}, far_child.net); }
