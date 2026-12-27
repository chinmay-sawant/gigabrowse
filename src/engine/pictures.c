#include "cssc.h"
#include "internal.h"

enum { MAX_NAMED = 1024, MAX_PIXELS = 64 << 20, UPDATE_MS = 4000 };

typedef struct Named {
    Atom name;
    Atom* classes;
    int nclasses;
    ElementShot was, is;
    bool had;
    Surface* picture;
    Rect part;
    u8 writing_mode, direction;
    Element* now;
    Element *group, *old;
    Element* now_box;
} Named;

struct Pictures {
    enum { PICTURES_DUE, PICTURES_HELD, PICTURES_SHOWN } phase;

    Element* root;

    VEC(Named) named;
    VEC(Element*) auto_named;
    f32 w, h;
    u32 id;
    size_t pixels;
    const char* wrong;
    Surface* still;
    f64 t0;
    Site* site;
};

/**
 * Read a list of CSS identifiers.
 * @param s (Str)
 * @param n (int*)
 * @return (Atom*) the caller's; NULL when there is none
 */
static Atom* idents(Str s, int* n) {
    VEC(Atom) v = {0};
    size_t at   = 0;
    for (Atom a; (a = css_next_ident(s, &at));)
        vec_push(&v, a);
    *n = (int)v.n;
    return v.p;
}

/**
 * Return a name for an element that asks for one of its own: the same whenever it is asked for.
 * @param k (Pictures*)
 * @param e (Element*)
 * @param by_id (bool) `auto`: its id will do
 * @return (Atom)
 */
static Atom own_name(Pictures* k, Element* e, bool by_id) {
    Buf b = {0};
    if (by_id && e->id) {
        buf_puts(&b, S("-ua-auto-id-"));
        buf_puts(&b, atom_str(e->id));
    } else {
        size_t i = 0;
        while (i < k->auto_named.n && k->auto_named.p[i] != e)
            i++;
        if (i == k->auto_named.n) {
            e->n.pins++;
            vec_push(&k->auto_named, e);
        }
        buf_printf(&b, "-ua-auto-%zu", i);
    }
    const Atom a = atom(buf_str(&b));
    buf_free(&b);
    return a;
}

/**
 * Return the view-transition-name an element has.
 * @param k (Pictures*)
 * @param e (Element*)
 * @return (Atom)
 */
static Atom name_of(Pictures* k, Element* e) {
    const Str s      = style_text(e->style, PROP_view_transition_name);
    size_t at        = 0;
    const bool by_id = str_eq(s, S("auto"));
    return by_id || str_eq(s, S("match-element")) ? own_name(k, e, by_id) : css_next_ident(s, &at);
}

/**
 * Return the entry of a name, or NULL.
 * @param k (Pictures*)
 * @param name (Atom)
 * @return (Named*)
 */
static Named* named(Pictures* k, Atom name) {
    for (size_t i = 0; i < k->named.n; i++)
        if (k->named.p[i].name == name)
            return &k->named.p[i];
    return NULL;
}

/**
 * Find the entry of a box, or NULL.
 * @param v (const View*)
 * @param e (const Element*)
 * @return (Named*)
 */
static Named* named_by_box(const View* v, const Element* e) {
    for (size_t i = 0; v->pictures && i < v->pictures->named.n; i++) {
        Named* n = &v->pictures->named.p[i];
        if (n->old == e || n->now_box == e)
            return n;
    }
    return NULL;
}

typedef struct Visit {
    View* v;
    PaintOpts o;
    f32 scale;
} Visit;

/**
 * Note an element that has a name: where it is, and what it is to be called.
 * @param ud (void*) the Visit
 * @param e (Element*)
 * @return (void)
 */
static void note_old(void* ud, Element* e) {
    const Visit* t = ud;
    Pictures* k    = t->v->pictures;
    Named n        = {.name = name_of(k, e)};
    if (k->wrong || !paint_shot_of(t->v->l, e, &t->o, &n.was))
        return;
    if (named(k, n.name) || k->named.n >= MAX_NAMED) {
        k->wrong = "two elements have the same view-transition-name";
        return;
    }
    const ComputedStyle* cs = e->style;
    n.classes               = idents(style_text(cs, PROP_view_transition_class), &n.nclasses);
    n.writing_mode          = cs->writing_mode;
    n.direction             = cs->direction;
    n.had                   = true;
    n.now                   = e;
    e->state |= EL_CAPTURED;
    vec_push(&k->named, n);
}

/**
 * Cut a side down to a length, and keep what is nearest to the middle of what is in sight.
 * @param at (f32*)
 * @param len (f32*)
 * @param seen (f32) where that begins
 * @param most (f32) three times its length
 * @return (void)
 */
static void nearest(f32* at, f32* len, f32 seen, f32 most) {
    if (*len <= most)
        return;
    *at  = CLAMP(seen, *at, *at + *len - most);
    *len = most;
}

/**
 * Return what is worth painting of an element: no more than its surroundings of what is in sight.
 * @param s (const ElementShot*)
 * @param w (f32) of the viewport
 * @param h (f32)
 * @return (Rect)
 */
static Rect worth(const ElementShot* s, f32 w, f32 h) {
    Mat back;
    if (!mat_invert(s->m, &back))
        return (Rect){0};
    const Rect near = mat_rect(back, (Rect){-w, -h, 3 * w, 3 * h});
    Rect r          = s->ink;
    nearest(&r.x, &r.w, near.x, near.w);
    nearest(&r.y, &r.h, near.y, near.h);
    return r;
}

/**
 * Paint what is behind the page of a tab, which belongs to the picture of its root element.
 * @param v (View*)
 * @param e (const Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
static void ground(View* v, const Element* e, Canvas* c, Rect r) {
    if (v->p->parent || e != doc_element(v->doc))
        return;
    const Paint p = paint_color(base_color(v));
    canvas_fill_rect(c, r, &p);
}

/**
 * Tell whether there is room for one more picture, and count it.
 * @param k (Pictures*)
 * @param w (f32)
 * @param h (f32)
 * @return (bool)
 */
static bool room(Pictures* k, f32 w, f32 h) {
    if (!((f64)w * (f64)h <= (f64)(MAX_PIXELS - k->pixels)))
        return false;
    k->pixels += (size_t)w * (size_t)h;
    return true;
}

/**
 * Take the picture of an element as it is now.
 * @param t (const Visit*)
 * @param n (Named*)
 * @return (bool) false when that takes too much memory
 */
static bool take(const Visit* t, Named* n) {
    Pictures* k   = t->v->pictures;
    const f32 s   = t->scale;
    const Rect in = worth(&n->was, k->w, k->h);
    const f32 x = floorf(in.x * s), y = floorf(in.y * s), w = ceilf((in.x + in.w) * s) - x,
              h = ceilf((in.y + in.h) * s) - y;
    if (rect_empty(in) || !(w >= 1) || !(h >= 1))
        return true;
    n->picture = room(k, w, h) ? surface_new((int)w, (int)h) : NULL;
    if (!n->picture)
        return false;
    n->part   = (Rect){x / s, y / s, w / s, h / s};
    Canvas* c = canvas_new_recorded(n->picture);
    canvas_concat(c, (Mat){s, 0, 0, s, -x, -y});
    ground(t->v, n->now, c, in);
    paint_shot(t->v->l, c, n->now, &t->o);
    canvas_free(c);
    return true;
}

/**
 * Prepare to look for named elements in a document that is laid out.
 * @param v (View*)
 * @param h (PaintHooks*) used by the result
 * @return (Visit)
 */
static Visit visit_of(View* v, PaintHooks* h) {
    Visit t = {.v = v, .scale = root_of(v->p)->dpr * root_of(v->p)->zoom};
    page_opts(v, h, &t.o);
    return t;
}

/**
 * Take a picture of a whole frame: the page around it goes on being painted while it is held.
 * @param t (const Visit*)
 * @return (bool) false when that takes too much memory
 */
static bool take_still(const Visit* t) {
    Pictures* k = t->v->pictures;
    const f32 w = ceilf(k->w * t->scale), h = ceilf(k->h * t->scale);
    if (!(w >= 1) || !(h >= 1))
        return true;
    k->still = room(k, w, h) ? surface_new((int)w, (int)h) : NULL;
    if (!k->still)
        return false;
    Canvas* c = canvas_new_recorded(k->still);
    paint_page(t->v->l, c, &t->o);
    canvas_free(c);
    return true;
}

/**
 * Draw a frame as it was when it began to be held.
 * @param v (const View*)
 * @param c (Canvas*) the corner of the frame is at 0,0
 * @return (bool) false when it is not held
 */
bool pictures_still(const View* v, Canvas* c) {
    const Surface* s = pictures_hold(v) ? v->pictures->still : NULL;
    if (s)
        canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h},
                          (Rect){0, 0, v->pictures->w, v->pictures->h}, true);
    return s != NULL;
}

/**
 * Take pictures of all named elements as they are, before the page changes.
 * @param v (View*)
 * @return (const char*) why that is not possible, or NULL
 */
static const char* take_all(View* v) {
    Pictures* k = v->pictures;
    PaintHooks h;
    const Visit t = visit_of(v, &h);
    page_view_size(v->p, &k->w, &k->h);
    highlights_collect(v);
    if (is_inner(v->p) && !take_still(&t))
        k->wrong = "the pictures would take too much memory";
    paint_named(v->l, note_old, (void*)(uintptr_t)&t);
    for (size_t i = 0; i < k->named.n && !k->wrong; i++)
        if (!take(&t, &k->named.p[i]))
            k->wrong = "the pictures would take too much memory";
    for (size_t i = 0; i < k->named.n; i++) {
        k->named.p[i].now->state &= ~(u32)EL_CAPTURED;
        k->named.p[i].now = NULL;
    }
    return k->wrong;
}

/**
 * Note an element that has a name after the change.
 * @param ud (void*) the Visit
 * @param e (Element*)
 * @return (void)
 */
static void note_new(void* ud, Element* e) {
    const Visit* t = ud;
    Pictures* k    = t->v->pictures;
    ElementShot s;
    if (k->wrong || !paint_shot_of(t->v->l, e, &t->o, &s))
        return;
    const Atom name = name_of(k, e);
    Named* n        = named(k, name);
    if ((n && n->now) || k->named.n >= MAX_NAMED) {
        k->wrong = "two elements have the same view-transition-name";
        return;
    }
    if (!n) {
        vec_push(&k->named, (Named){.name = name});
        n = &vec_last(&k->named);
    }
    free(n->classes);
    n->classes = idents(style_text(e->style, PROP_view_transition_class), &n->nclasses);
    n->is      = s;
    n->now     = e;
    e->n.pins++;
}

/**
 * Return a matrix as the value of `transform` that maps the box at the origin like it, although
 * the origin of the transform is the middle of the box.
 * @param s (const ElementShot*)
 * @return (Mat)
 */
static Mat about_middle(const ElementShot* s) {
    const f32 x = s->w / 2, y = s->h / 2;
    Mat m = s->m;
    m.e += m.a * x + m.c * y - x;
    m.f += m.b * x + m.d * y - y;
    return m;
}

typedef struct Place {
    CVal transform[14], width[2], height[2], mode[2], direction[2], animation[2];
    CDecl d[7];
} Place;

/**
 * Write down where a group is.
 * @param p (Place*) filled in; its parts point to each other
 * @param s (const ElementShot*)
 * @return (void)
 */
static void place(Place* p, const ElementShot* s) {
    const Mat m     = about_middle(s);
    const f32 v[]   = {m.a, m.b, m.c, m.d, m.e, m.f};
    *p              = (Place){.width = {PX(s->w)}, .height = {PX(s->h)}};
    p->transform[0] = (CVal){.t = CV_FN, .kw = KW_matrix};
    for (int i = 0; i < 6; i++) {
        p->transform[1 + 2 * i] = (CVal)NUM(v[i]);
        p->transform[2 + 2 * i] = i < 5 ? (CVal)COMMA : (CVal){.t = CV_CLOSE};
    }
    p->d[0] = (CDecl){PROP_width, false, p->width};
    p->d[1] = (CDecl){PROP_height, false, p->height};
    p->d[2] = (CDecl){PROP_transform, false, p->transform};
}

/**
 * Say how a group looks: where it is now or, when nothing is there any more, was; and where it
 * comes from. Who wants less motion gets the change without the way.
 * @param v (View*)
 * @param n (const Named*)
 * @param first (bool) the transition begins
 * @return (void)
 */
static void place_group(View* v, const Named* n, bool first) {
    static const char* const modes[] = {"horizontal-tb", "vertical-rl", "vertical-lr",
                                        "sideways-rl", "sideways-lr"};
    const bool moves                 = n->old && n->now_box && !v->p->b->less_motion;
    const ComputedStyle* cs          = n->now ? n->now->style : NULL;
    const u8 mode                    = cs ? cs->writing_mode : n->writing_mode,
             dir                     = cs ? cs->direction : n->direction;
    Buf name                         = {0};
    Place to, from;
    place(&to, n->now ? &n->is : &n->was);
    to.mode[0]      = (CVal)IDENT(modes[MIN(mode, ARRAY_LEN(modes) - 1)]);
    to.direction[0] = (CVal){.t = CV_KW, .kw = dir ? KW_rtl : KW_ltr};
    to.d[3]         = (CDecl){PROP_writing_mode, false, to.mode};
    to.d[4]         = (CDecl){PROP_direction, false, to.direction};
    if (moves) {
        buf_puts(&name, S("-ua-view-transition-group-anim-"));
        buf_puts(&name, atom_str(n->name));
        to.animation[0] = (CVal)IDENT(atom_str(atom(buf_str(&name))).p);
        to.d[5]         = (CDecl){PROP_animation_name, false, to.animation};
    }
    place(&from, &n->was);
    from.d[3] = (CDecl){0};
    style_transition_part(v->se, n->group, to.d, moves && first ? from.d : NULL);
    buf_free(&name);
}

/**
 * Make the element that stands for one pseudo-element.
 * @param v (View*)
 * @param kind (u8) TRANSITION_*
 * @param n (const Named*) NULL for the root
 * @param parent (Element*) or NULL
 * @return (Element*)
 */
static Element* box_new(View* v, u8 kind, const Named* n, Element* parent) {
    Element* e    = el_new(v->doc, NS_HTML, ATOM("-ua-view-transition"));
    e->transition = kind;
    e->n.pins++;
    if (n) {
        e->id       = n->name;
        e->nclasses = n->nclasses;
        e->classes  = n->nclasses ? xmalloc((size_t)n->nclasses * sizeof(Atom)) : NULL;
        if (n->nclasses)
            memcpy(e->classes, n->classes, (size_t)n->nclasses * sizeof(Atom));
    }
    if (parent)
        node_append(&parent->n, &e->n);
    return e;
}

static const CDecl apart[] = {D(isolation, KW(isolate)), {0}}, plain[] = {{0}},
                   leaving[]      = {D(animation_name, IDENT("-ua-view-transition-fade-out")), {0}},
                   coming[]       = {D(animation_name, IDENT("-ua-view-transition-fade-in")), {0}},
                   leaving_both[] = {D(animation_name, IDENT("-ua-view-transition-fade-out"), COMMA,
                                       IDENT("-ua-mix-blend-mode-plus-lighter")),
                                     {0}},
                   coming_both[]  = {D(animation_name, IDENT("-ua-view-transition-fade-in"), COMMA,
                                       IDENT("-ua-mix-blend-mode-plus-lighter")),
                                     {0}};

/**
 * Make the boxes of all names and hang them in the document.
 * @param v (View*)
 * @return (void)
 */
static void build(View* v) {
    Pictures* k   = v->pictures;
    Element* root = box_new(v, TRANSITION_ROOT, NULL, NULL);
    root->state |= EL_OVERLAY;
    root->top_order = UINT32_MAX;
    for (size_t i = 0; i < k->named.n; i++) {
        Named* n        = &k->named.p[i];
        const bool both = n->had && n->now;
        n->group        = box_new(v, TRANSITION_GROUP, n, root);
        Element* pair   = box_new(v, TRANSITION_PAIR, n, n->group);
        style_transition_part(v->se, pair, both ? apart : plain, NULL);
        if (n->had) {
            n->old = box_new(v, TRANSITION_OLD, n, pair);
            style_transition_part(v->se, n->old, both ? leaving_both : leaving, NULL);
        }
        if (n->now) {
            n->now_box = box_new(v, TRANSITION_NEW, n, pair);
            style_transition_part(v->se, n->now_box, both ? coming_both : coming, NULL);
            n->now->state |= EL_CAPTURED;
        }
    }
    k->root = root;
    doc_set_transition(v->doc, root);
    for (size_t i = 0; i < k->named.n; i++)
        place_group(v, &k->named.p[i], true);
}

/**
 * Begin a view transition: pictures of the document are taken in the next frame, and nothing is
 * painted from then on until page_transition_show.
 * @param p (Page*)
 * @return (void)
 */
void page_transition_begin(Page* p) {
    page_transition_end(p);
    static _Atomic u32 ids;
    p->v->pictures     = xcalloc(1, sizeof *p->v->pictures);
    p->v->pictures->id = ++ids;
    p->v->pictures->t0 = now_ms();
    page_mark_dirty(p);
}

/**
 * Tell script that the page has had its time to change.
 * @param v (View*)
 * @param t (Task*) with the number of the transition
 * @return (void)
 */
static void late(View* v, Task* t) {
    char id[24];
    if (!v->web || !pictures_hold(v))
        return;
    snprintf(id, sizeof id, "%u", v->pictures->id);
    if (str_eq(t->s, str_c(id)))
        web_transition_over(v->web, S("the page took too long to change"));
}

/**
 * Tell script that the pictures are taken, or that there can be none.
 * @param v (View*)
 * @param t (Task*)
 * @return (void)
 */
static void taken(View* v, Task* t) {
    if (v->web && v->pictures)
        web_transition_taken(v->web, t->s.n ? t->s : (Str){0});
}

/**
 * Tell whether a document is not painted because its transition waits for the page to change.
 * @param v (const View*)
 * @return (bool)
 */
bool pictures_hold(const View* v) { return v->pictures && v->pictures->phase == PICTURES_HELD; }

/**
 * Tell whether a document needs a frame for its transition.
 * @param v (const View*)
 * @return (bool)
 */
bool pictures_due(const View* v) { return v->pictures && v->pictures->phase != PICTURES_HELD; }

/**
 * Show the boxes with the pictures, now that the page has changed.
 * @param p (Page*)
 * @return (const char*) why that is not possible, or NULL
 */
const char* page_transition_show(Page* p) {
    View* v     = p->v;
    Pictures* k = v->pictures;
    PaintHooks h;
    f32 w, hh;
    if (!k || k->phase != PICTURES_HELD)
        return "there is no transition";
    page_update_rendering(p);
    if (p->v != v || v->pictures != k || !doc_element(v->doc))
        return "the document is gone";
    page_view_size(p, &w, &hh);
    if (w != k->w || hh != k->h)
        return "the size of the window has changed";
    const Visit t = visit_of(v, &h);
    paint_named(v->l, note_new, (void*)(uintptr_t)&t);
    if (k->wrong)
        return k->wrong;
    k->phase = PICTURES_SHOWN;
    build(v);
    page_mark_dirty(p);
    return NULL;
}

/**
 * Free the pictures of a document that no longer shows them.
 * @param v (View*)
 * @return (void)
 */
void pictures_free(View* v) {
    Pictures* k = v->pictures;
    if (!k)
        return;
    v->pictures = NULL;
    for (size_t i = 0; i < v->tasks.n; i++)
        if (v->tasks.p[i].fn == late)
            v->tasks.p[i].due = 0;
    pictures_drop(k);
}

/**
 * Free pictures, wherever they are.
 * @param k (Pictures*) NULL is allowed
 * @return (void)
 */
void pictures_drop(Pictures* k) {
    if (!k)
        return;
    for (size_t i = 0; i < k->named.n; i++) {
        Named* n = &k->named.p[i];
        if (n->now) {
            n->now->state &= ~(u32)EL_CAPTURED;
            n->now->n.pins--;
        }
        surface_free(n->picture);
        free(n->classes);
    }
    for (size_t i = 0; i < k->auto_named.n; i++)
        k->auto_named.p[i]->n.pins--;
    vec_free(&k->auto_named);
    vec_free(&k->named);
    site_unref(k->site);
    surface_free(k->still);
    free(k);
}

/**
 * Take pictures of a document as it is, for the one that comes after it.
 * @param v (View*)
 * @param since (f64) when that one began to take its place
 * @return (Pictures*) the caller's; NULL when that is not possible
 */
Pictures* pictures_take(View* v, f64 since) {
    page_transition_begin(v->p);
    Pictures* k = v->pictures;
    k->t0       = since;
    if (web_wants_frame(v->web))
        web_run_animation_frames(v->web, now_ms());
    if (live(v))
        page_update_rendering(v->p);
    if (v->pictures != k || !live(v) || !layout_root(v->l) || take_all(v)) {
        pictures_free(v);
        return NULL;
    }
    v->pictures = NULL;
    k->phase    = PICTURES_HELD;
    k->site     = site_ref(v->site);

    for (size_t i = 0; i < k->auto_named.n; i++)
        k->auto_named.p[i]->n.pins--;
    vec_free(&k->auto_named);
    for (size_t i = 0; i < k->named.n; i++) {
        const Str name = atom_str(k->named.p[i].name);
        if (str_starts(name, S("-ua-auto-")) && !str_starts(name, S("-ua-auto-id-"))) {
            Buf b = {0};
            buf_printf(&b, "-ua-gone-%zu", i);
            k->named.p[i].name = atom(buf_str(&b));
            buf_free(&b);
        }
    }
    return k;
}

/**
 * Tell whether pictures are of a document of an origin.
 * @param k (const Pictures*)
 * @param s (const Site*)
 * @return (bool)
 */
bool pictures_across(const Pictures* k, const Site* s) { return site_same(k->site, s); }

/**
 * Give a document the pictures of the one before it, for page_transition_show.
 * @param v (View*)
 * @param k (Pictures*) its own from now on, or freed
 * @return (bool) false when the user has waited too long for it
 */
bool pictures_give(View* v, Pictures* k) {
    if (now_ms() - k->t0 > UPDATE_MS) {
        pictures_drop(k);
        return false;
    }
    pictures_free(v);
    v->pictures = k;
    return true;
}

/**
 * End the view transition of a document: it is shown as it is.
 * @param p (Page*)
 * @return (void)
 */
void page_transition_end(Page* p) {
    View* v = p->v;
    if (!v->pictures)
        return;
    Element* root = v->pictures->root;
    if (root) {
        style_transition_gone(v->se, root);
        doc_set_transition(v->doc, NULL);
        v->force = true;
        for (Node* n = &root->n; n; n = node_next(n, &root->n))
            n->pins--;
    }
    pictures_free(v);
    page_mark_dirty(p);
}

/**
 * Set whether :active-view-transition matches, and the types for its functional form.
 * @param p (Page*)
 * @param on (bool)
 * @param types (const Atom*)
 * @param n (int)
 * @return (void)
 */
void page_transition_types(Page* p, bool on, const Atom* types, int n) {
    Document* d = p->v->doc;
    free(d->transition_types);
    d->in_transition     = on;
    d->ntransition_types = n;
    d->transition_types  = n ? xmalloc((size_t)n * sizeof *types) : NULL;
    if (n)
        memcpy(d->transition_types, types, (size_t)n * sizeof *types);
    style_transition_changed(p->v->se);
    p->v->force = true;
    page_mark_dirty(p);
}

/**
 * Bring the boxes to where the elements are now.
 * @param v (View*)
 * @return (const char*) why the transition cannot go on, or NULL
 */
static const char* follow(View* v) {
    Pictures* k = v->pictures;
    PaintHooks h;
    const Visit t = visit_of(v, &h);
    f32 w, hh;
    page_view_size(v->p, &w, &hh);
    if (w != k->w || hh != k->h)
        return "the size of the window has changed";
    if (!v->doc->transition)
        return "the root element is gone";
    bool moved = false;
    for (size_t i = 0; i < k->named.n; i++) {
        Named* n = &k->named.p[i];
        ElementShot s;
        if (!n->now)
            continue;
        if (!n->now->n.in_document || !paint_shot_of(v->l, n->now, &t.o, &s))
            return "an element that is part of it is gone";
        if (s.w == n->is.w && s.h == n->is.h && !memcmp(&s.m, &n->is.m, sizeof s.m)) {
            n->is.ink = s.ink;
            continue;
        }
        const bool sized = s.w != n->is.w || s.h != n->is.h;
        n->is            = s;
        place_group(v, n, false);
        if (sized)
            node_dirty_layout(&n->now_box->n);
        moved = true;
    }
    if (moved)
        view_update(v);
    return NULL;
}

/**
 * Tell whether an animation of the boxes goes on.
 * @param v (View*)
 * @return (bool)
 */
static bool moving(View* v) {
    StyleAnim* a[64];
    const int n = style_anims(v->se, v->doc->transition, true, a, ARRAY_LEN(a));
    if (n > (int)ARRAY_LEN(a))
        return true;
    for (int i = 0; i < n; i++) {
        AnimInfo info;
        style_anim_info(a[i], &info);
        if (info.pending || info.state == ANIM_RUNNING || info.state == ANIM_PAUSED)
            return true;
    }
    return false;
}

/**
 * Do what a frame has to do for the view transition of a document, which is laid out.
 * @param v (View*)
 * @return (void)
 */
void pictures_frame(View* v) {
    Pictures* k = v->pictures;
    if (!k || !v->web || k->phase == PICTURES_HELD || !layout_root(v->l))
        return;
    if (k->phase == PICTURES_DUE) {
        const char* wrong = take_all(v);
        k->phase          = PICTURES_HELD;
        view_post(v, taken, NULL, str_c(wrong ? wrong : ""), 0);
        char id[24];
        snprintf(id, sizeof id, "%u", k->id);
        view_post(v, late, NULL, str_c(id), UPDATE_MS);
        return;
    }
    const char* wrong = follow(v);
    if (wrong || !moving(v))
        web_transition_over(v->web, str_c(wrong));
}

/**
 * Layout hook: tell how large the picture in a box is.
 * @param v (const View*)
 * @param e (const Element*)
 * @param o (ReplacedInfo*)
 * @return (bool) false for a box without one
 */
bool pictures_size(const View* v, const Element* e, ReplacedInfo* o) {
    const Named* n = named_by_box(v, e);
    if (!n)
        return false;
    const ElementShot* s = e->transition == TRANSITION_OLD ? &n->was : &n->is;
    *o                   = (ReplacedInfo){.has_w = true, .has_h = true, .w = s->w, .h = s->h};
    return true;
}

/**
 * Paint hook: draw the picture that belongs into a box, or the element itself.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect) for the border box of what is shown; the rest lies around it
 * @return (void)
 */
void pictures_paint(View* v, Element* e, Canvas* c, Rect r) {
    const Named* n       = named_by_box(v, e);
    const bool old       = e->transition == TRANSITION_OLD;
    const ElementShot* s = n ? old ? &n->was : &n->is : NULL;
    if (!s || !(s->w > 0) || !(s->h > 0) || (old && !n->picture))
        return;
    const Rect part = paint_view_box(e->style, s->w, s->h);
    const Rect to =
        paint_whole_of(part, canvas_snap(c, img_fit(v, e, r, part.w, part.h)), s->w, s->h);
    canvas_save(c);
    canvas_concat(c, (Mat){to.w / s->w, 0, 0, to.h / s->h, to.x, to.y});
    if (old)
        canvas_draw_image(c, n->picture, (Rect){0, 0, (f32)n->picture->w, (f32)n->picture->h},
                          n->part, true);
    else {
        PaintHooks h;
        PaintOpts o;
        page_opts(v, &h, &o);
        if (n->now == doc_element(v->doc))
            canvas_clip_rect(c, s->ink);
        ground(v, n->now, c, s->ink);
        paint_shot(v->l, c, n->now, &o);
    }
    canvas_restore(c);
}
