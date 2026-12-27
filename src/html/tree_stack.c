#include "tree_int.h"

#define SP (C_SPECIAL | C_LI_STOP)
#define SC (C_SCOPE | C_LIST | C_BUTTON)
static const u16 tag_class[T_view + 1] = {
#define X(t) [T_##t] = SP,
    X(article) X(aside) X(base) X(basefont) X(bgsound) X(blockquote) X(br) X(center) X(col) X(dir)
        X(details) X(dl) X(embed) X(fieldset) X(figcaption) X(figure) X(footer) X(form) X(frame)
            X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(header) X(hgroup) X(hr) X(iframe) X(img) X(input)
                X(keygen) X(link) X(listing) X(main) X(menu) X(meta) X(nav) X(noembed) X(noframes)
                    X(noscript) X(param) X(plaintext) X(pre) X(script) X(search) X(section)
                        X(source) X(style) X(summary) X(textarea) X(title) X(track) X(wbr) X(xmp)
#undef X
                            [T_address] = C_SPECIAL,
    [T_div]                             = C_SPECIAL,
    [T_p]                               = C_SPECIAL | C_IMPLIED | C_THOROUGH,
    [T_applet]                          = SP | SC,
    [T_marquee]                         = SP | SC,
    [T_object]                          = SP | SC,
    [T_select]                          = SP | SC,
    [T_html]                            = SP | SC | C_TABLE | C_MODE,
    [T_table]                           = SP | SC | C_TABLE | C_MODE,
    [T_template]                        = SP | SC | C_TABLE | C_MODE,
    [T_caption]                         = SP | SC | C_MODE | C_THOROUGH,
    [T_td]                              = SP | SC | C_MODE | C_THOROUGH,
    [T_th]                              = SP | SC | C_MODE | C_THOROUGH,
    [T_ol]                              = SP | C_LIST,
    [T_ul]                              = SP | C_LIST,
    [T_button]                          = SP | C_BUTTON,
    [T_head]                            = SP | C_MODE,
    [T_body]                            = SP | C_MODE,
    [T_frameset]                        = SP | C_MODE,
    [T_colgroup]                        = SP | C_MODE | C_THOROUGH,
    [T_tr]                              = SP | C_MODE | C_THOROUGH,
    [T_tbody]                           = SP | C_MODE | C_THOROUGH,
    [T_tfoot]                           = SP | C_MODE | C_THOROUGH,
    [T_thead]                           = SP | C_MODE | C_THOROUGH,
    [T_dd]                              = SP | C_IMPLIED | C_THOROUGH,
    [T_dt]                              = SP | C_IMPLIED | C_THOROUGH,
    [T_li]                              = SP | C_IMPLIED | C_THOROUGH,
    [T_optgroup]                        = C_IMPLIED | C_THOROUGH,
    [T_option]                          = C_IMPLIED | C_THOROUGH,
    [T_rb]                              = C_IMPLIED | C_THOROUGH,
    [T_rp]                              = C_IMPLIED | C_THOROUGH,
    [T_rt]                              = C_IMPLIED | C_THOROUGH,
    [T_rtc]                             = C_IMPLIED | C_THOROUGH,
};

/**
 * Return the C_* class bits of an element.
 * @param e (const Element*)
 * @return (u16)
 */
u16 tree_class(const Element* e) {
    if (e->ns == NS_HTML)
        return (e->tag <= T_view ? tag_class[e->tag] : 0) | C_HTML;
    if (e->ns == NS_SVG)
        return e->tag == T_foreignObject || e->tag == T_desc || e->tag == T_title
                   ? SP | SC | C_HTML_POINT
                   : 0;
    if (e->ns != NS_MATHML)
        return 0;
    static Atom mi, mo, mn, ms, mtext, annotation;
    if (!mi) {
        mi         = ATOM("mi");
        mo         = ATOM("mo");
        mn         = ATOM("mn");
        ms         = ATOM("ms");
        mtext      = ATOM("mtext");
        annotation = ATOM("annotation-xml");
    }
    Atom t = e->tag;
    if (t == mi || t == mo || t == mn || t == ms || t == mtext)
        return SP | SC | C_MATH_TEXT;
    return t == annotation ? SP | SC | C_ANNOTATION | (tree_html_point(e) ? C_HTML_POINT : 0) : 0;
}

/**
 * Add an empty index list and return its tag id.
 * @param p (P*)
 * @return (u32)
 */
static u32 new_tid(P* p) {
    vec_push(&p->tags, (IdxList){0});
    return (u32)p->tags.n - 1;
}

/**
 * Return the tag id of an element, a new one for a name seen first.
 * @param p (P*)
 * @param e (const Element*)
 * @return (u32)
 */
static u32 tid_of(P* p, const Element* e) {
    while (p->tags.n <= T_view)
        vec_push(&p->tags, (IdxList){0});
    if (e->ns == NS_HTML && e->tag <= T_view)
        return e->tag;
    u64* v = amap_put(e->ns == NS_HTML ? &p->html_tids : &p->foreign_tids,
                      e->ns == NS_HTML ? e->tag : atom_lower(atom_str(e->tag)));
    if (!*v)
        *v = new_tid(p);
    return (u32)*v;
}

/**
 * Return the topmost stack index with a tag id, or -1.
 * @param p (const P*)
 * @param tid (u32)
 * @return (i32)
 */
static i32 last_of(const P* p, u32 tid) {
    const IdxList* l = &p->tags.p[tid];
    return l->n ? l->p[l->n - 1] : -1;
}

/**
 * Return the index of the topmost open HTML element with this tag, or -1.
 * @param p (const P*)
 * @param tag (Atom)
 * @return (i32)
 */
i32 stack_last(const P* p, Atom tag) {
    if (tag <= T_view)
        return p->tags.n ? last_of(p, tag) : -1;
    u64* v = amap_get(&p->html_tids, tag);
    return v ? last_of(p, (u32)*v) : -1;
}

/**
 * Return the index of the topmost open foreign element with this lowercase tag, or -1.
 * @param p (const P*)
 * @param lower (Atom)
 * @return (i32)
 */
i32 stack_last_foreign(const P* p, Atom lower) {
    u64* v = amap_get(&p->foreign_tids, lower);
    return v ? last_of(p, (u32)*v) : -1;
}

/**
 * Return the position of the first index in the list that is not below i.
 * @param l (const IdxList*)
 * @param i (i32)
 * @return (size_t)
 */
static size_t idx_pos(const IdxList* l, i32 i) {
    size_t lo = 0, hi = l->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (l->p[m] < i)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

/**
 * Enter stack index i into the list of a tag id.
 * @param p (P*)
 * @param tid (u32)
 * @param i (i32)
 * @return (void)
 */
static void idx_add(P* p, u32 tid, i32 i) {
    IdxList* l = &p->tags.p[tid];
    size_t at  = idx_pos(l, i);
    vec_insert(l, at, i);
}

/**
 * Remove stack index i from the list of a tag id; it must be there.
 * @param p (P*)
 * @param tid (u32)
 * @param i (i32)
 * @return (void)
 */
static void idx_del(P* p, u32 tid, i32 i) {
    IdxList* l = &p->tags.p[tid];
    size_t at  = idx_pos(l, i);
    vec_remove(l, at);
}

/**
 * Compute the nearest boundary entries of stack entry i from the entry below.
 * @param p (P*)
 * @param i (i32)
 * @param out (i32[B_COUNT])
 * @return (void)
 */
static void set_near(P* p, i32 i, i32 out[B_COUNT]) {
    const Open* o = &p->stack.p[i];
    for (int k = 0; k < B_COUNT; k++)
        out[k] = o->cls >> k & 1 ? i : i ? p->stack.p[i - 1].near[k] : -1;
}

/**
 * Recomputes from lo; past hi it stops as soon as nothing changes.
 * @param p (P*)
 * @param lo (i32)
 * @param hi (i32)
 * @return (void)
 */
static void refresh_near(P* p, i32 lo, i32 hi) {
    for (i32 i = lo; i < (i32)p->stack.n; i++) {
        i32 near[B_COUNT];
        set_near(p, i, near);
        if (i > hi && !memcmp(near, p->stack.p[i].near, sizeof near))
            return;
        memcpy(p->stack.p[i].near, near, sizeof near);
    }
}

/**
 * Pin an element and mark it as open.
 * @param e (Element*)
 * @return (void)
 */
static void enter(Element* e) {
    pin(e);
    ((ElementX*)e)->on_stack = true;
}

/**
 * Mark an element as closed, tell the hook and unpin it.
 * @param p (P*)
 * @param e (Element*)
 * @return (void)
 */
static void leave(P* p, Element* e) {
    ((ElementX*)e)->on_stack = false;
    if (p->hooks.element_done)
        p->hooks.element_done(p->hooks.ud, e);
    else if (e->tag == T_select && e->ns == NS_HTML && !p->ctx && !p->dead)
        select_parsed(e);
    unpin(e);
}

/**
 * Push an element onto the stack of open elements and pin it.
 * @param p (P*)
 * @param e (Element*)
 * @return (void)
 */
void stack_push(P* p, Element* e) {
    u32 tid = tid_of(p, e);
    vec_push(&p->stack, (Open){.e = e, .tid = tid, .cls = tree_class(e)});
    i32 i = top(p);
    set_near(p, i, p->stack.p[i].near);
    vec_push(&p->tags.p[tid], i);
    enter(e);
}

/**
 * Drop removed entries from the top of the stack.
 * @param p (P*)
 * @return (void)
 */
static void trim(P* p) {
    while (p->stack.n && !cur(p)->e)
        p->stack.n--;
}

/**
 * Pop the current node; the stack must not be empty.
 * @param p (P*)
 * @return (void)
 */
void stack_pop(P* p) {
    Open o = vec_pop(&p->stack);
    p->tags.p[o.tid].n--;
    trim(p);
    leave(p, o.e);
}

/**
 * Pop entry i and everything above it.
 * @param p (P*)
 * @param i (i32)
 * @return (void)
 */
void stack_pop_to(P* p, i32 i) {
    while (top(p) >= i)
        stack_pop(p);
}

/**
 * Remove entry i, leaving a hole when it is not the top one.
 * @param p (P*)
 * @param i (i32)
 * @return (void)
 */
void stack_drop(P* p, i32 i) {
    if (i == top(p)) {
        stack_pop(p);
        return;
    }
    Open* o    = &p->stack.p[i];
    Element* e = o->e;
    idx_del(p, o->tid, i);
    o->e   = NULL;
    o->cls = 0;
    refresh_near(p, i, i);
    leave(p, e);
}

/**
 * Return the stack index of an element, or -1.
 * @param p (const P*)
 * @param e (const Element*)
 * @return (i32)
 */
i32 open_stack_find(const P* p, const Element* e) {
    if (!((const ElementX*)e)->on_stack)
        return -1;
    for (i32 i = top(p); i >= 0;) {
        if (p->stack.p[i].e == e)
            return i;
        const IdxList* l = e->ns == NS_HTML && e->tag <= T_view ? &p->tags.p[e->tag] : NULL;
        if (!l) {
            i--;
            continue;
        }
        for (size_t k = l->n; k-- > 0;)
            if (p->stack.p[l->p[k]].e == e)
                return l->p[k];
        return -1;
    }
    return -1;
}

/**
 * Replace entries lo..hi by kept, aligned to hi; the entries before them become holes.
 * @param p (P*)
 * @param lo (i32)
 * @param hi (i32)
 * @param kept (Element* const*)
 * @param nkept (size_t)
 * @return (void)
 */
void stack_rearrange(P* p, i32 lo, i32 hi, Element* const* kept, size_t nkept) {
    for (i32 i = lo; i <= hi; i++) {
        Open* o = &p->stack.p[i];
        if (o->e) {
            idx_del(p, o->tid, i);
            ((ElementX*)o->e)->on_stack = false;
        }
    }
    for (size_t k = 0; k < nkept; k++)
        enter(kept[k]);
    VEC(Element*) gone = {0};
    for (i32 i = lo; i <= hi; i++)
        if (p->stack.p[i].e)
            vec_push(&gone, p->stack.p[i].e);
    i32 first = hi + 1 - (i32)nkept;
    for (i32 i = lo; i <= hi; i++) {
        Element* e = i >= first ? kept[i - first] : NULL;
        Open* o    = &p->stack.p[i];
        *o         = (Open){.e = e};
        if (!e)
            continue;
        o->tid            = tid_of(p, e);
        p->stack.p[i].cls = tree_class(e);
        idx_add(p, p->stack.p[i].tid, i);
    }
    refresh_near(p, lo, hi);
    for (size_t k = 0; k < gone.n; k++) {
        if (((ElementX*)gone.p[k])->on_stack)
            unpin(gone.p[k]);
        else {
            ((ElementX*)gone.p[k])->on_stack = true;
            leave(p, gone.p[k]);
        }
    }
    vec_free(&gone);
}

/**
 * Copy a start tag token with its attribute values; free it with saved_unref.
 * @param tag (Atom)
 * @param a (const TokAttr*)
 * @param n (size_t)
 * @return (SavedTag*)
 */
SavedTag* saved_tag(Atom tag, const TokAttr* a, size_t n) {
    size_t bytes = 0;
    for (size_t i = 0; i < n; i++)
        bytes += a[i].value.n;
    SavedTag* t = xmalloc(sizeof *t + n * sizeof *a + bytes);
    *t          = (SavedTag){.refs = 1, .tag = tag, .hash = tag, .n = n};
    char* q     = (char*)(t->attrs + n);
    for (size_t i = 0; i < n; i++) {
        t->attrs[i] = (TokAttr){a[i].name, {q, a[i].value.n}};
        if (a[i].value.n)
            memcpy(q, a[i].value.p, a[i].value.n);
        q += a[i].value.n;
        t->hash += (str_hash(a[i].value) ^ a[i].name) * 0x9E3779B97F4A7C15ull;
    }
    return t;
}

/**
 * Release a reference to a saved tag; NULL is allowed.
 * @param t (SavedTag*)
 * @return (void)
 */
void saved_unref(SavedTag* t) {
    if (t && !--t->refs)
        free(t);
}

/**
 * Tell whether two tags have the same name and attributes, in any order.
 * @param a (const SavedTag*)
 * @param b (const SavedTag*)
 * @return (bool)
 */
static bool same_tag(const SavedTag* a, const SavedTag* b) {
    if (a->tag != b->tag || a->hash != b->hash || a->n != b->n)
        return false;
    for (size_t i = 0; i < a->n; i++) {
        bool ok = false;
        for (size_t j = 0; j < b->n && !ok; j++)
            ok = a->attrs[i].name == b->attrs[j].name &&
                 str_eq(a->attrs[i].value, b->attrs[j].value);
        if (!ok)
            return false;
    }
    return true;
}

enum { FMT_LIMIT = 512 };

/**
 * Add a formatting element with its token, which the list then owns (Noah's Ark clause).
 * @param p (P*)
 * @param e (Element*)
 * @param t (SavedTag*)
 * @return (void)
 */
void fmt_push(P* p, Element* e, SavedTag* t) {
    int same = 0, count = 0;
    size_t earliest = 0, i = p->fmt.n;
    while (i > 0 && p->fmt.p[i - 1].e) {
        i--;
        count++;
        if (same_tag(p->fmt.p[i].tok, t)) {
            same++;
            earliest = i;
        }
    }
    if (same >= 3)
        fmt_remove(p, earliest);
    else if (count >= FMT_LIMIT)
        fmt_remove(p, i);
    pin(e);
    ((ElementX*)e)->in_formatting = true;
    vec_push(&p->fmt, (Fmt){e, t});
}

/**
 * Add a marker to the list of active formatting elements.
 * @param p (P*)
 * @return (void)
 */
void fmt_marker(P* p) { vec_push(&p->fmt, (Fmt){0}); }

/**
 * Remove entry i of the list and release its element and token.
 * @param p (P*)
 * @param i (size_t)
 * @return (void)
 */
void fmt_remove(P* p, size_t i) {
    Fmt f = p->fmt.p[i];
    vec_remove(&p->fmt, i);
    if (f.e) {
        ((ElementX*)f.e)->in_formatting = false;
        unpin(f.e);
    }
    saved_unref(f.tok);
}

/**
 * Remove the entries up to and including the last marker.
 * @param p (P*)
 * @return (void)
 */
void fmt_clear_to_marker(P* p) {
    while (p->fmt.n) {
        bool marker = !vec_last(&p->fmt).e;
        fmt_remove(p, p->fmt.n - 1);
        if (marker)
            return;
    }
}

/**
 * Return the index of an element in the list of active formatting elements, or -1.
 * @param p (const P*)
 * @param e (const Element*)
 * @return (i32)
 */
i32 fmt_index(const P* p, const Element* e) {
    if (((const ElementX*)e)->in_formatting)
        for (size_t i = p->fmt.n; i-- > 0;)
            if (p->fmt.p[i].e == e)
                return (i32)i;
    return -1;
}

/**
 * Return the last formatting element with this tag after the last marker, or -1.
 * @param p (const P*)
 * @param tag (Atom)
 * @return (i32)
 */
i32 fmt_last(const P* p, Atom tag) {
    for (size_t i = p->fmt.n; i-- > 0 && p->fmt.p[i].e;)
        if (p->fmt.p[i].tok->tag == tag)
            return (i32)i;
    return -1;
}
