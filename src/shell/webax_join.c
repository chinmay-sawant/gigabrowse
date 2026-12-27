#include "shell.h"
#include "webax_far.h"

enum { TAG_AT = 48, DEEP_MAX = 6, JOINED = 4 };

typedef struct Part {
    u32 page;
    u64 stamp;
    f32 dx, dy;
} Part;

typedef struct From {
    u32 part, at;
} From;

typedef struct Joined {
    u32 page;
    u64 stamp;
    VEC(Part) parts;
    VEC(From) items;
    VEC(From) text;
} Joined;

static Joined g_joined[JOINED];

/**
 * Mark a node as one of a frame: addresses leave the upper bits free.
 * @param n (const Node*) or NULL
 * @param page (const Page*) of the frame
 * @return (const Node*) only compared
 */
static const Node* tagged(const Node* n, const Page* page) {
    const u64 tag = (u64)(page_serial(page) & 0x7fff) + 1;
    return n ? (const Node*)(uintptr_t)(((u64)(uintptr_t)n & ((1ull << TAG_AT) - 1)) |
                                        tag << TAG_AT)
             : NULL;
}

/**
 * Find the page that a tag stands for.
 * @param p (Page*)
 * @param tag (u64)
 * @return (Page*) or NULL
 */
static Page* page_tagged(Page* p, u64 tag) {
    for (int i = 0, n = page_nframes(p); i < n; i++) {
        Page* f = page_frame(p, i);
        if (page_is_far(f) && (u64)(page_serial(f) & 0x7fff) + 1 == tag)
            return f;
        Page* in = page_tagged(f, tag);
        if (in)
            return in;
    }
    return NULL;
}

/**
 * Find the page that has a node, and its name there.
 * @param p (Page*) of the tab
 * @param node (const Node**) loses its tag
 * @return (Page*) NULL: it is gone
 */
static Page* owner(Page* p, const Node** node) {
    const u64 n = (u64)(uintptr_t)*node, tag = n >> TAG_AT;
    if (!tag)
        return p;
    *node = (const Node*)(uintptr_t)(n & ((1ull << TAG_AT) - 1));
    return page_tagged(p, tag);
}

/**
 * Mix the number of a frame into that of a list.
 * @param h (u64)
 * @param stamp (u64)
 * @return (u64)
 */
static u64 mixed(u64 h, u64 stamp) { return (h ^ stamp) * 0x100000001B3ull + 1; }

/**
 * Make room in the text of a list and let its items follow.
 * @param l (WebAx*)
 * @param i (int) the item that gets the text
 * @param n (u32)
 * @return (u32) where the room is
 */
static u32 widen(WebAx* l, int i, u32 n) {
    const u32 at = l->p[i].at + l->p[i].n;
    for (int k = 0; k < (int)l->n; k++) {
        WebAxItem* it = &l->p[k];
        const bool in = k <= i && it->end > i;
        if (in)
            it->n += n;
        else if (it->at > at || (it->at == at && k > i))
            it->at += n;
    }
    return at;
}

/**
 * Put the list of a frame into that of the page around it, behind the item of the frame.
 * @param l (WebAx*)
 * @param j (Joined*)
 * @param i (int) the item of the frame
 * @param in (WebAx*) emptied
 * @param sub (Joined*) emptied
 * @param f (const Page*) of the frame
 * @return (void)
 */
static void splice(WebAx* l, Joined* j, int i, WebAx* in, Joined* sub, const Page* f) {
    f32 sx, sy;
    page_scroll_pos((Page*)(uintptr_t)f, &sx, &sy);
    const f32 dx = l->p[i].r.x - sx, dy = l->p[i].r.y - sy;
    const u32 at = widen(l, i, (u32)in->text.n), part = (u32)j->parts.n;
    const int n = (int)in->n, behind = l->p[i].end;
    for (size_t k = 0; k < in->text.n; k++) {
        vec_insert(&l->text, at + k, in->text.p[k]);
        vec_insert(&j->text, at + k, ((From){part + sub->text.p[k].part, sub->text.p[k].at}));
    }
    for (int k = 0; k < (int)l->n; k++) {
        l->p[k].end += k <= i && l->p[k].end > i ? n : l->p[k].end > i ? n : 0;
        l->p[k].up += l->p[k].up > i ? n : 0;
    }
    for (int k = 0; k < n; k++) {
        WebAxItem it = in->p[k];
        it.at += at;
        it.up = it.up < 0 ? i : it.up + behind;
        it.end += behind;
        it.r.x += dx;
        it.r.y += dy;
        if (!((u64)(uintptr_t)it.node >> TAG_AT))
            it.node = tagged(it.node, f);
        vec_insert(l, (size_t)(behind + k), it);
        vec_insert(&j->items, (size_t)(behind + k),
                   ((From){part + sub->items.p[k].part, sub->items.p[k].at}));
    }
    for (size_t k = 0; k < sub->parts.n; k++) {
        Part x = sub->parts.p[k];
        x.dx += dx;
        x.dy += dy;
        vec_push(&j->parts, x);
    }
    l->full |= in->full;
}

/**
 * Forget where a joined list comes from.
 * @param j (Joined*)
 * @return (void)
 */
static void forget(Joined* j) {
    vec_free(&j->parts);
    vec_free(&j->items);
    vec_free(&j->text);
    *j = (Joined){0};
}

/**
 * Get the list of a page with all that is in its frames.
 * @param p (Page*)
 * @param out (WebAx*) empty
 * @param j (Joined*) empty
 * @param depth (int)
 * @return (void)
 */
static void gather(Page* p, WebAx* out, Joined* j, int depth) {
    webax_one_collect(p, out);
    vec_push(&j->parts, ((Part){.page = page_serial(p), .stamp = out->stamp}));
    for (u32 i = 0; i < out->n; i++)
        vec_push(&j->items, ((From){0, i}));
    for (u32 i = 0; i < out->text.n; i++)
        vec_push(&j->text, ((From){0, i}));
    for (int i = 0; i < (int)out->n && depth < DEEP_MAX; i++) {
        Page* f = out->p[i].frame ? page_in_frame(p, out->p[i].frame) : NULL;
        if (!f)
            continue;
        out->p[i].frame = 0;
        WebAx in        = {0};
        Joined sub      = {0};
        gather(f, &in, &sub, depth + 1);
        out->stamp = mixed(out->stamp, in.stamp);
        for (size_t k = 0; k < in.n; k++) {
            const char** const words[] = {
                &in.p[k].label, &in.p[k].value, &in.p[k].help, &in.p[k].error, &in.p[k].hint,
                &in.p[k].url,   &in.p[k].lang,  &in.p[k].says, &in.p[k].keys,  &in.p[k].current};
            for (size_t w = 0; w < ARRAY_LEN(words); w++)
                if (*words[w])
                    *words[w] = arena_str(&out->strings, str_c(*words[w])).p;
        }
        splice(out, j, i, &in, &sub, f);
        webax_free(&in);
        forget(&sub);
    }
}

/**
 * webax_collect of a page that is far.
 * @param p (Page*)
 * @param out (WebAx*) empty
 * @return (void)
 */
void webax_far_collect(Page* p, WebAx* out) {
    static size_t next;
    Joined j = {0};
    gather(p, out, &j, 0);
    j.page   = page_serial(p);
    j.stamp  = out->stamp;
    size_t i = 0;
    while (i < JOINED && g_joined[i].page != j.page)
        i++;
    i = i < JOINED ? i : next++ % JOINED;
    forget(&g_joined[i]);
    if (j.parts.n > 1)
        g_joined[i] = j;
    else
        forget(&j);
}

/**
 * Mix the numbers of the frames of a page into its own, in the order of the list.
 * @param p (Page*)
 * @param now (bool)
 * @param own (u64)
 * @param j (const Joined*) which frames count
 * @param part (size_t*) that of p, then the next one
 * @return (u64)
 */
static u64 stamp_of(Page* p, bool now, u64 own, const Joined* j, size_t* part) {
    ++*part;
    while (j && *part < j->parts.n) {
        Page* f = browser_page(page_browser(p), j->parts.p[*part].page);
        if (!f || page_parent(f) != p)
            break;
        WebAxWatch w;
        webax_one_watch(f, &w, now);
        own = mixed(own, stamp_of(f, now, w.stamp, j, part));
    }
    return own;
}

/**
 * Find where the list of a page comes from.
 * @param p (const Page*)
 * @param stamp (u64) of the list, 0: any
 * @return (const Joined*) NULL: from that page alone
 */
static const Joined* joined_of(const Page* p, u64 stamp) {
    for (size_t i = 0; i < JOINED; i++)
        if (g_joined[i].page == page_serial(p) && (!stamp || g_joined[i].stamp == stamp))
            return &g_joined[i];
    return NULL;
}

/**
 * webax_watch of a page that is far.
 * @param p (Page*)
 * @param out (WebAxWatch*)
 * @param now (bool)
 * @return (void)
 */
void webax_far_watch(Page* p, WebAxWatch* out, bool now) {
    WebAxWatch top;
    size_t part = 0;
    Page* f     = page_with_keys(p);
    webax_one_watch(p, &top, now);
    *out = top;
    if (f != p) {
        webax_one_watch(f, out, now);
        out->focus  = tagged(out->focus, f);
        out->active = tagged(out->active, f);
        out->anchor = tagged(out->anchor, f);
        out->caret  = tagged(out->caret, f);
        out->incomplete |= top.incomplete;
    }
    out->stamp = stamp_of(p, now, top.stamp, joined_of(p, 0), &part);
}

/**
 * Turn a place in the text of one page into one in the joined text.
 * @param j (const Joined*)
 * @param part (u32)
 * @param at (u32)
 * @return (u32)
 */
static u32 text_out(const Joined* j, u32 part, u32 at) {
    u32 last = 0;
    for (u32 i = 0; i < j->text.n; i++) {
        if (j->text.p[i].part != part)
            continue;
        if (j->text.p[i].at >= at)
            return i;
        last = i + 1;
    }
    return last;
}

/**
 * Put a question about a joined list to the page that has the place.
 * @param j (const Joined*)
 * @param p (Page*) of the tab
 * @param q (WebAxAsk*) changed into what that page knows
 * @param part (u32*) gets which page it is
 * @return (Page*) NULL: it is gone, or the place is in two
 */
static Page* target(const Joined* j, Page* p, WebAxAsk* q, u32* part) {
    const bool field = q->what == WEBAX_ASK_FIELD_RANGE || q->what == WEBAX_ASK_FIELD_SELECT ||
                       q->what == WEBAX_ASK_FIELD_RECT;
    *part = 0;
    if (field) {
        if (q->item >= j->items.n)
            return NULL;
        *part   = j->items.p[q->item].part;
        q->item = j->items.p[q->item].at;
    } else if (q->what == WEBAX_ASK_SELECTION) {
        const u32 keys = page_serial(page_with_keys(p));
        for (u32 i = 0; i < j->parts.n; i++)
            *part = j->parts.p[i].page == keys ? i : *part;
    } else if (q->what != WEBAX_ASK_POINT) {
        if (!j->text.n)
            return NULL;
        const From a = j->text.p[MIN(q->a, j->text.n - 1)];
        const u32 b  = q->b ? MIN(q->b, (u32)j->text.n) - 1 : 0;
        *part        = a.part;
        if (q->what != WEBAX_ASK_LINE && q->b > q->a) {
            if (j->text.p[b].part != a.part)
                return NULL;
            q->b = j->text.p[b].at + 1;
        } else {
            q->b = a.at;
        }
        q->a = q->a < j->text.n ? a.at : a.at + 1;
    }
    const Part* x = &j->parts.p[*part];
    q->stamp[0]   = (u32)x->stamp;
    q->stamp[1]   = (u32)(x->stamp >> 32);
    return browser_page(page_browser(p), x->page);
}

/**
 * Ask about a place in a list of a page that is far.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param q (WebAxAsk) without the stamp
 * @param out (WebAxAnswer*)
 * @return (bool) false: no answer, or it is no
 */
bool webax_far_ask(const WebAx* l, Page* p, WebAxAsk q, WebAxAnswer* out) {
    const Joined* j = joined_of(p, l->stamp);
    const bool acts = q.what == WEBAX_ASK_SELECT || q.what == WEBAX_ASK_FIELD_SELECT;
    u32 part        = 0;
    q.stamp[0]      = (u32)l->stamp;
    q.stamp[1]      = (u32)(l->stamp >> 32);
    Page* of        = j ? target(j, p, &q, &part) : p;
    *out            = (WebAxAnswer){0};
    if (!of || !webax_one_ask(of, q, acts, out))
        return false;
    j = j ? joined_of(p, l->stamp) : NULL;
    if (!j)
        return true;
    out->r.x += j->parts.p[part].dx;
    out->r.y += j->parts.p[part].dy;
    if (q.what == WEBAX_ASK_POINT || q.what == WEBAX_ASK_SELECTION || q.what == WEBAX_ASK_LINE) {
        const bool some = out->b > out->a;
        out->a          = text_out(j, part, out->a);
        out->b          = some ? text_out(j, part, out->b - 1) + 1 : out->a;
    }
    return true;
}

/**
 * Ask for a stretch of the text of a list.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param q (WebAxAsk)
 * @param from (u32*)
 * @param to (u32*)
 * @return (bool) false: no answer, or there is none
 */
bool webax_far_span(const WebAx* l, Page* p, WebAxAsk q, u32* from, u32* to) {
    WebAxAnswer a;
    const bool ok = webax_far_ask(l, p, q, &a);
    *to           = MIN(a.b, (u32)l->text.n);
    *from         = MIN(a.a, *to);
    return ok;
}

/**
 * webax_reveal of a page that is far.
 * @param p (Page*)
 * @param n (const Node*)
 * @return (void)
 */
void webax_far_reveal(Page* p, const Node* n) {
    WebAxAnswer a;
    Page* of = owner(p, &n);
    if (of)
        webax_one_ask(of, (WebAxAsk){.what = WEBAX_ASK_REVEAL, .node = (uintptr_t)n}, false, &a);
}

/**
 * webax_press of a page that is far.
 * @param p (Page*)
 * @param n (const Node*)
 * @param focus_only (bool)
 * @param x (f32*)
 * @param y (f32*)
 * @return (WebAxPress)
 */
WebAxPress webax_far_press(Page* p, const Node* n, bool focus_only, f32* x, f32* y) {
    WebAxAnswer a;
    Page* of         = owner(p, &n);
    const WebAxAsk q = {.what = WEBAX_ASK_PRESS, .node = (uintptr_t)n, .a = focus_only};
    if (!of || !webax_one_ask(of, q, true, &a))
        return WEBAX_GONE;
    *x = a.r.x;
    *y = a.r.y;
    page_place_in_tab(of, x, y);
    return a.a == WEBAX_CLICK ? WEBAX_CLICK : WEBAX_DONE;
}

/**
 * webax_aim of a page that is far.
 * @param p (Page*)
 * @param n (const Node*)
 * @param out (WebAxAim*)
 * @return (bool)
 */
bool webax_far_aim(Page* p, const Node* n, WebAxAim* out) {
    WebAxAnswer a;
    Page* of = owner(p, &n);
    if (!of ||
        !webax_one_ask(of, (WebAxAsk){.what = WEBAX_ASK_AIM, .node = (uintptr_t)n}, false, &a))
        return false;
    *out = (WebAxAim){a.r.x, a.r.y, a.a & 1, a.a >> 1 & 1, a.a >> 2 & 1};
    page_place_in_tab(of, &out->x, &out->y);
    return true;
}

/**
 * webax_use of a page that is far.
 * @param p (Page*)
 * @param n (const Node*)
 * @param what (WebAxUse)
 * @param step (int)
 * @param text (Str)
 * @return (bool)
 */
bool webax_far_use(Page* p, const Node* n, WebAxUse what, int step, Str text) {
    WebAxAnswer a;
    Page* of         = owner(p, &n);
    const WebAxAsk q = {
        .what = WEBAX_ASK_USE, .node = (uintptr_t)n, .a = what, .b = (u32)step, .text = text};
    return of && webax_one_ask(of, q, true, &a);
}
