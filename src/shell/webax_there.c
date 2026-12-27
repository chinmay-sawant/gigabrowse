#include "shell.h"
#include "webax_far.h"

enum { LISTENS_MS = 60000 };

typedef struct Kept {
    const Page* page;
    WebAx l;
    f64 asked;
    Buf told;
} Kept;

static VEC(Kept*) g_kept;

/**
 * Forget the list of a page.
 * @param p (const Page*)
 * @return (void)
 */
void webax_gone(const Page* p) {
    for (size_t i = 0; i < g_kept.n; i++)
        if (g_kept.p[i]->page == p) {
            webax_free(&g_kept.p[i]->l);
            buf_free(&g_kept.p[i]->told);
            free(g_kept.p[i]);
            vec_remove(&g_kept, i);
            return;
        }
}

/**
 * Find what is kept of a page, or begin with it.
 * @param p (const Page*)
 * @param make (bool)
 * @return (Kept*) NULL: nothing, without make
 */
static Kept* kept(const Page* p, bool make) {
    for (size_t i = 0; i < g_kept.n; i++)
        if (g_kept.p[i]->page == p)
            return g_kept.p[i];
    if (!make)
        return NULL;
    Kept* k = xcalloc(1, sizeof *k);
    k->page = p;
    vec_push(&g_kept, k);
    return k;
}

/**
 * Tell whether the list that the browser asks about is still good. A page that has changed is read
 * again: often what has changed is not in the list.
 * @param k (Kept*)
 * @param p (Page*)
 * @param stamp (u64) of the list of the browser
 * @return (bool)
 */
static bool good(Kept* k, Page* p, u64 stamp) {
    if (k->l.stamp != stamp)
        return false;
    if (webax_stamp(p) == stamp)
        return true;
    WebAx now = {0};
    webax_collect(p, &now);
    bool same = now.n == k->l.n && now.text.n == k->l.text.n &&
                (!now.text.n || !memcmp(now.text.p, k->l.text.p, now.text.n * sizeof *now.text.p));
    for (size_t i = 0; same && i < now.n; i++)
        same = now.p[i].node == k->l.p[i].node && now.p[i].at == k->l.p[i].at;
    if (!same) {
        webax_free(&now);
        return false;
    }
    webax_free(&k->l);
    k->l       = now;
    k->l.stamp = stamp;
    return true;
}

/**
 * Answer a question about a place in the list.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param q (const WebAxAsk*)
 * @param a (WebAxAnswer*)
 * @return (void)
 */
static void place(const WebAx* l, Page* p, const WebAxAsk* q, WebAxAnswer* a) {
    const int i    = (int)q->item;
    const u32 n    = (u32)l->text.n;
    const u32 from = MIN(q->a, n), to = MIN(q->b, n);
    a->ok = true;
    switch (q->what) {
    case WEBAX_ASK_BOUNDS:
        a->r = webax_bounds(l, p, from, to);
        return;
    case WEBAX_ASK_POINT:
        a->ok = webax_offset_at(l, p, q->x, q->y, &a->a);
        return;
    case WEBAX_ASK_SELECTION:
        a->ok = webax_selection(l, p, &a->a, &a->b);
        return;
    case WEBAX_ASK_SELECT:
        a->ok = webax_select(l, p, from, to);
        return;
    case WEBAX_ASK_LINE:
        webax_around(l, p, from, WEBAX_LINE, &a->a, &a->b);
        return;
    default:
        break;
    }
    if (q->item >= l->n)
        a->ok = false;
    else if (q->what == WEBAX_ASK_FIELD_RANGE)
        a->ok = webax_field_range(l, p, i, &a->a, &a->b);
    else if (q->what == WEBAX_ASK_FIELD_SELECT)
        a->ok = webax_field_select(l, p, i, q->a, q->b);
    else
        a->r = webax_field_rect(l, p, i, q->a, q->b);
}

/**
 * Answer the browser.
 * @param p (Page*)
 * @param ask (Str)
 * @param out (Buf*)
 * @return (void)
 */
void webax_answer(Page* p, Str ask, Buf* out) {
    WebAxAsk q    = {0};
    WebAxAnswer a = {0};
    WebAxWatch w;
    WebAxAim aim;
    Arena text = {0};
    Pack to    = {.out = out};
    webax_pack_ask(&(Pack){.in = ask, .mem = &text}, &q);
    const Node* node = (const Node*)(uintptr_t)q.node;
    Kept* k          = kept(p, true);
    k->asked         = now_ms();
    switch (q.what) {
    case WEBAX_ASK_ITEMS:
        webax_free(&k->l);
        webax_collect(p, &k->l);
        webax_pack_items(&to, &k->l);
        return;
    case WEBAX_ASK_WATCH:
        webax_watch(p, &w, true);
        webax_pack_watch(&to, &w);
        return;
    case WEBAX_ASK_REVEAL:
        webax_reveal(p, node);
        return;
    case WEBAX_ASK_AIM:
        a.ok = webax_aim(p, node, &aim);
        if (a.ok)
            a = (WebAxAnswer){.ok = true,
                              .a  = aim.seen | (u32)aim.reach << 1 | (u32)aim.file << 2,
                              .r  = {aim.x, aim.y, 0, 0}};
        break;
    case WEBAX_ASK_USE:
        a.ok =
            q.a < WEBAX_USES && webax_use_here(p, node, (WebAxUse)q.a, (int)MIN(q.b, 100), q.text);
        break;
    case WEBAX_ASK_PRESS:
        a.a  = webax_press(p, node, q.a, &a.r.x, &a.r.y);
        a.ok = a.a != WEBAX_GONE;
        break;
    default:
        if (good(k, p, (u64)q.stamp[1] << 32 | q.stamp[0]))
            place(&k->l, p, &q, &a);
        break;
    }
    webax_pack_answer(&to, &a);
    arena_free(&text);
}

/**
 * Tell somebody who listens to a page what is new in it.
 * @param p (Page*)
 * @return (void)
 */
void webax_news(Page* p) {
    Kept* k = kept(p, false);
    if (!k)
        return;
    if (now_ms() - k->asked > LISTENS_MS) {
        webax_gone(p);
        return;
    }
    WebAxWatch now;
    Buf b = {0};
    webax_watch(p, &now, true);
    webax_pack_watch(&(Pack){.out = &b}, &now);
    if (!str_eq(buf_str(&b), buf_str(&k->told))) {
        k->told.n = 0;
        buf_puts(&k->told, buf_str(&b));
        page_host_ask(p, HOST_AX_NEWS, buf_str(&b), NULL);
    }
    buf_free(&b);
}
