#include "shell.h"
#include "webax_far.h"

enum { ITEMS_MOST = 60000, TEXT_MOST = 32 << 20, CELLS_MOST = 1 << 20 };

/**
 * Write or read a number of 64 bits.
 * @param p (Pack*)
 * @param v (u64)
 * @return (u64)
 */
static u64 wide(Pack* p, u64 v) {
    pack_raw(p, &v, sizeof v);
    return v;
}

/**
 * Write or read the name of a node, which nobody follows here.
 * @param p (Pack*)
 * @param n (const Node**)
 * @return (void)
 */
static void node(Pack* p, const Node** n) { *n = (const Node*)(uintptr_t)wide(p, (uintptr_t)*n); }

/**
 * Write or read a rectangle.
 * @param p (Pack*)
 * @param r (Rect*)
 * @return (void)
 */
static void rect(Pack* p, Rect* r) {
    r->x = pack_f32(p, r->x);
    r->y = pack_f32(p, r->y);
    r->w = pack_f32(p, r->w);
    r->h = pack_f32(p, r->h);
}

/**
 * Write or read a number that may be less than 0.
 * @param p (Pack*)
 * @param v (int)
 * @param most (int) and -most at the other end
 * @return (int)
 */
static int whole(Pack* p, int v, int most) {
    v = CLAMP(v, -most, most);
    pack_raw(p, &v, sizeof v);
    return CLAMP(v, -most, most);
}

/**
 * Write or read a question.
 * @param p (Pack*)
 * @param a (WebAxAsk*)
 * @return (void)
 */
void webax_pack_ask(Pack* p, WebAxAsk* a) {
    PACK_NUM(p, a->what, WEBAX_ASKS - 1);
    a->node = wide(p, a->node);
    PACK_NUM(p, a->stamp[0], UINT32_MAX);
    PACK_NUM(p, a->stamp[1], UINT32_MAX);
    PACK_NUM(p, a->item, UINT32_MAX);
    PACK_NUM(p, a->a, UINT32_MAX);
    PACK_NUM(p, a->b, UINT32_MAX);
    a->x = pack_f32(p, a->x);
    a->y = pack_f32(p, a->y);
    pack_text(p, &a->text);
}

/**
 * Write or read an answer.
 * @param p (Pack*)
 * @param a (WebAxAnswer*)
 * @return (void)
 */
void webax_pack_answer(Pack* p, WebAxAnswer* a) {
    PACK_FLAG(p, a->ok);
    PACK_NUM(p, a->a, UINT32_MAX);
    PACK_NUM(p, a->b, UINT32_MAX);
    rect(p, &a->r);
}

/**
 * Write or read what is watched.
 * @param p (Pack*)
 * @param w (WebAxWatch*)
 * @return (void)
 */
void webax_pack_watch(Pack* p, WebAxWatch* w) {
    w->stamp = wide(p, w->stamp);
    node(p, &w->focus);
    node(p, &w->active);
    node(p, &w->anchor);
    node(p, &w->caret);
    PACK_NUM(p, w->anchor_off, UINT32_MAX);
    PACK_NUM(p, w->caret_off, UINT32_MAX);
    w->field = wide(p, w->field);
    w->range = wide(p, w->range);
    PACK_FLAG(p, w->types);
    PACK_FLAG(p, w->edits);
    PACK_FLAG(p, w->incomplete);
}

/**
 * Write or read an item.
 * @param p (Pack*)
 * @param it (WebAxItem*)
 * @return (void)
 */
static void item(Pack* p, WebAxItem* it) {
    const char** const words[] = {&it->label, &it->value, &it->help, &it->error, &it->hint,
                                  &it->url,   &it->lang,  &it->says, &it->keys,  &it->current};
    int* const places[]        = {&it->row, &it->col, &it->rows, &it->cols, &it->pos, &it->count};
    PACK_NUM(p, it->role, WAX_LINE);
    PACK_NUM(p, it->level, 255);
    PACK_FLAG(p, it->on);
    PACK_FLAG(p, it->disabled);
    PACK_FLAG(p, it->focused);
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        pack_z(p, words[i]);
    it->label = it->label ? it->label : "";
    it->value = it->value ? it->value : "";
    rect(p, &it->r);
    node(p, &it->node);
    PACK_NUM(p, it->aria, ARIA__N - 1);
    it->up  = whole(p, it->up, ITEMS_MOST);
    it->end = whole(p, it->end, ITEMS_MOST);
    PACK_NUM(p, it->is, UINT32_MAX);
    for (size_t i = 0; i < ARRAY_LEN(places); i++)
        *places[i] = whole(p, *places[i], CELLS_MOST);
    it->sort = (i8)whole(p, it->sort, 1);
    it->min  = pack_f32(p, it->min);
    it->max  = pack_f32(p, it->max);
    it->now  = pack_f32(p, it->now);
    PACK_NUM(p, it->at, TEXT_MOST);
    PACK_NUM(p, it->n, TEXT_MOST);
    PACK_NUM(p, it->frame, UINT32_MAX);
}

/**
 * Tell whether an item lies where it says: behind the one it is in, not beyond its end, and with a
 * text that is there.
 * @param l (const WebAx*)
 * @param i (int)
 * @return (bool)
 */
static bool fits(const WebAx* l, int i) {
    const WebAxItem* it = &l->p[i];
    const int end       = it->up < 0 ? (int)l->n : it->up < i ? l->p[it->up].end : -1;
    return it->up >= -1 && it->end > i && it->end <= end && it->at <= l->text.n &&
           it->n <= l->text.n - it->at;
}

/**
 * Write or read a list of items without the places of its text in the document.
 * @param p (Pack*)
 * @param l (WebAx*) empty when read; free with webax_free also when it is bad
 * @return (void)
 */
void webax_pack_items(Pack* p, WebAx* l) {
    const u32 n = pack_u32(p, (u32)l->n, ITEMS_MOST), text = pack_u32(p, (u32)l->text.n, TEXT_MOST);
    l->far |= !p->out;
    l->stamp = wide(p, l->stamp);
    PACK_FLAG(p, l->full);
    p->bad |= !p->out && p->in.n < text * sizeof(u16);
    for (u32 i = 0; !p->out && i < text && !p->bad; i++)
        vec_push(&l->text, 0);
    if (!p->bad && text)
        pack_raw(p, l->text.p, text * sizeof(u16));
    for (u32 i = 0; i < n && !p->bad; i++) {
        if (!p->out)
            vec_push(l, (WebAxItem){0});
        item(p, &l->p[i]);
    }
    for (u32 i = 0; !p->out && i < l->n && !p->bad; i++)
        p->bad = !fits(l, (int)i);
}

/**
 * Put a question to the renderer of a page.
 * @param p (Page*)
 * @param q (WebAxAsk)
 * @param acted (bool) it is something that the user does
 * @param out (Buf*)
 * @return (bool)
 */
static bool ask(Page* p, WebAxAsk q, bool acted, Buf* out) {
    Buf b = {0};
    webax_pack_ask(&(Pack){.out = &b}, &q);
    const bool ok = page_host_call(p, HOST_AX, buf_str(&b), acted, out);
    buf_free(&b);
    return ok;
}

/**
 * Get the list of one page, without the frames that have processes of their own.
 * @param p (Page*)
 * @param out (WebAx*) empty
 * @return (void)
 */
void webax_one_collect(Page* p, WebAx* out) {
    Buf b = {0};
    if (ask(p, (WebAxAsk){.what = WEBAX_ASK_ITEMS}, false, &b)) {
        Pack r = {.in = buf_str(&b), .mem = &out->strings};
        webax_pack_items(&r, out);
        if (r.bad)
            webax_free(out);
    }
    buf_free(&b);
}

typedef struct Heard {
    u32 page;
    char bytes[2 * sizeof(WebAxWatch)];
    size_t n;
} Heard;

static Heard g_heard[32];

/**
 * Take over what a renderer says about the focus of its page.
 * @param p (const Page*)
 * @param bytes (Str)
 * @return (void)
 */
void webax_far_told(const Page* p, Str bytes) {
    static size_t next;
    const u32 page = page_serial(p);
    size_t i       = 0;
    while (i < ARRAY_LEN(g_heard) && g_heard[i].page != page)
        i++;
    if (bytes.n > sizeof g_heard->bytes)
        return;
    Heard* h = &g_heard[i < ARRAY_LEN(g_heard) ? i : next++ % ARRAY_LEN(g_heard)];
    *h       = (Heard){.page = page, .n = bytes.n};
    memcpy(h->bytes, bytes.p, bytes.n);
}

/**
 * Look at what has the focus in one page.
 * @param p (Page*)
 * @param out (WebAxWatch*)
 * @param now (bool)
 * @return (void)
 */
void webax_one_watch(Page* p, WebAxWatch* out, bool now) {
    Buf b  = {0};
    Pack r = {.in = S("")};
    for (size_t i = 0; i < ARRAY_LEN(g_heard); i++)
        if (g_heard[i].page == page_serial(p))
            r.in = str_n(g_heard[i].bytes, g_heard[i].n);
    if (now)
        r.in = ask(p, (WebAxAsk){.what = WEBAX_ASK_WATCH}, false, &b) ? buf_str(&b) : S("");
    webax_pack_watch(&r, out);
    if (r.bad)
        *out = (WebAxWatch){0};
    buf_free(&b);
}

/**
 * Put a question to one page and read the answer.
 * @param p (Page*)
 * @param q (WebAxAsk)
 * @param acted (bool)
 * @param out (WebAxAnswer*)
 * @return (bool)
 */
bool webax_one_ask(Page* p, WebAxAsk q, bool acted, WebAxAnswer* out) {
    Buf b = {0};
    *out  = (WebAxAnswer){0};
    ask(p, q, acted, &b);
    Pack r = {.in = buf_str(&b)};
    webax_pack_answer(&r, out);
    buf_free(&b);
    return !r.bad && out->ok;
}
