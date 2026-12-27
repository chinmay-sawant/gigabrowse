#include "image.h"
#include "sw.h"

#define ICON_MAX (4u << 20)

enum { NOTES_MAX = 200 };

typedef struct SwShow {
    SwHost* h;
    u64 reg;
    SwNote note;
    WebInbox* reply;
    u32 ticket;
    NetRequest* r;
    Buf icon;
} SwShow;

/**
 * Copy a notification with its strings.
 * @param from (const SwNote*)
 * @param to (SwNote*)
 * @return (void)
 */
void sw_notes_copy(const SwNote* from, SwNote* to) {
    *to        = *from;
    Str* all[] = {&to->title, &to->body,  &to->tag,   &to->lang,
                  &to->icon,  &to->image, &to->badge, &to->data};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        *all[i] = sw_own(all[i]->p ? *all[i] : S(""));
}

/**
 * Forget a notification that is on the screen no more.
 * @param h (SwHost*)
 * @param i (size_t)
 * @return (void)
 */
static void forget(SwHost* h, size_t i) {
    sw_note_free(&h->notes.p[i]);
    vec_remove(&h->notes, i);
    vec_remove(&h->note_regs, i);
}

/**
 * Free a notification that waited for its icon.
 * @param s (SwShow*)
 * @return (void)
 */
static void show_free(SwShow* s) {
    for (size_t i = 0; i < s->h->shows.n; i++)
        if (s->h->shows.p[i] == s) {
            vec_remove(&s->h->shows, i);
            break;
        }
    if (s->r)
        net_cancel(s->r);
    sw_note_free(&s->note);
    web_inbox_unref(s->reply);
    buf_free(&s->icon);
    free(s);
}

/**
 * Put a notification on the screen, in place of one with the same tag.
 * @param s (SwShow*) gone afterwards
 * @return (void)
 */
static void show(SwShow* s) {
    SwHost* h      = s->h;
    SwTell* t      = sw_tell(SWT_REPLY);
    const SwReg* r = sw_reg(h, s->reg);
    Image* im      = s->icon.n ? image_decode(buf_str(&s->icon)) : NULL;
    if (r) {
        WebNotice n = {.origin   = r->origin,
                       .title    = s->note.title,
                       .body     = s->note.body,
                       .tag      = s->note.tag,
                       .url      = r->scope,
                       .silent   = s->note.silent > 0,
                       .renotify = s->note.renotify,
                       .stay     = s->note.stay,
                       .icon     = im && im->nframes ? im->frames[0].s : NULL};
        s->note.id  = browser_service_notify(h->b, &n);
    }
    if (im)
        image_free(im);
    if (s->note.id) {
        sw_reg(h, s->reg)->shown = now_ms();
        for (size_t i = h->notes.n; i-- > 0;)
            if (h->notes.n >= NOTES_MAX ? i == 0
                                        : s->note.tag.n && h->note_regs.p[i] == s->reg &&
                                              str_eq(h->notes.p[i].tag, s->note.tag))
                forget(h, i);
        vec_push(&h->notes, s->note);
        vec_push(&h->note_regs, s->reg);
        s->note = (SwNote){0};
    } else {
        t->error = "TypeError";
        t->text  = sw_own(S("The notification could not be shown."));
    }
    sw_reply_to(s->reply, s->ticket, t);
    show_free(s);
}

/**
 * Fetch callback: collect the icon, up to ICON_MAX.
 * @param ud (void*) SwShow*
 * @param c (Str)
 * @return (void)
 */
static void icon_data(void* ud, Str c) {
    SwShow* s = ud;
    if (s->icon.n + c.n <= ICON_MAX)
        buf_puts(&s->icon, c);
}

/**
 * Fetch callback: the icon is there, or will not come.
 * @param ud (void*) SwShow*
 * @param err (const char*)
 * @return (void)
 */
static void icon_done(void* ud, const char* err) {
    SwShow* s = ud;
    s->r      = NULL;
    if (err)
        s->icon.n = 0;
    show(s);
}

/**
 * showNotification(): fetch the icon first.
 * @param h (SwHost*)
 * @param c (SwCmd*) loses its note and its reply
 * @param r (const SwReg*)
 * @return (void)
 */
static void notify(SwHost* h, SwCmd* c, const SwReg* r) {
    if (browser_service_permission(h->b, r->origin, PERM_NOTIFY) != PERM_ALLOW ||
        !str_eq(r->top, r->origin)) {
        sw_reply(c, "TypeError", "No notification permission has been granted for this origin.");
        return;
    }
    if (!r->at[SW_ACTIVE]) {
        sw_reply(c, "TypeError", "The registration has no active worker.");
        return;
    }
    SwShow* s = xcalloc(1, sizeof *s);
    s->h      = h;
    s->reg    = r->id;
    s->note   = *c->note;
    *c->note  = (SwNote){0};
    s->reply  = web_inbox_ref(c->reply);
    s->ticket = c->ticket;
    vec_push(&h->shows, s);
    if (!s->note.icon.n) {
        show(s);
        return;
    }
    NetFetch f      = {.method   = S("GET"),
                       .url      = s->note.icon,
                       .dest     = S("image"),
                       .origin   = r->origin,
                       .referrer = r->at[SW_ACTIVE]->url,
                       .mode     = MODE_NO_CORS,
                       .cred     = CRED_INCLUDE,
                       .priority = -1};
    ServiceAsk ask  = {.url = r->at[SW_ACTIVE]->url, .top = r->top, .csp = r->at[SW_ACTIVE]->csp};
    NetCallbacks cb = {.ud = s, .data = icon_data, .done = icon_done};
    s->r            = browser_service_fetch(h->b, &ask, &f, &cb);
}

/**
 * getNotifications() and Notification.close().
 * @param h (SwHost*)
 * @param c (const SwCmd*)
 * @param r (const SwReg*)
 * @return (void)
 */
static void notes(SwHost* h, const SwCmd* c, const SwReg* r) {
    SwTell* t = sw_tell(SWT_REPLY);
    t->event  = r->id;
    for (size_t i = 0; i < h->notes.n; i++) {
        if (h->note_regs.p[i] != r->id)
            continue;
        if (c->kind == SWC_NOTES) {
            SwNote n;
            if (c->a.n && !str_eq(c->a, h->notes.p[i].tag))
                continue;
            sw_notes_copy(&h->notes.p[i], &n);
            vec_push(&t->notes, n);
        } else if (h->notes.p[i].id == c->note->id) {
            browser_service_unnotify(h->b, c->note->id);
            forget(h, i);
            break;
        }
    }
    sw_reply_to(c->reply, c->ticket, t);
}

/**
 * Something became of a notification.
 * @param b (Browser*)
 * @param id (u32)
 * @param e (NoticeEvent)
 * @return (bool) false: no service worker showed it
 */
bool web_sw_noticed(Browser* b, u32 id, NoticeEvent e) {
    SwHost* h = sw_host(b, false);
    size_t i  = 0;
    while (h && i < h->notes.n && h->notes.p[i].id != id)
        i++;
    if (!h || i == h->notes.n)
        return false;
    SwReg* r = sw_reg(h, h->note_regs.p[i]);
    if (r && r->at[SW_ACTIVE] && (e == NOTICE_CLICKED || e == NOTICE_CLOSED)) {
        SwEvent* v =
            sw_event_new(r->at[SW_ACTIVE], e == NOTICE_CLICKED ? SWE_NOTE_CLICK : SWE_NOTE_CLOSE);
        sw_notes_copy(&h->notes.p[i], &v->note);
        sw_send(r->at[SW_ACTIVE], v);
    }
    if (e == NOTICE_CLOSED || e == NOTICE_FAILED)
        forget(h, i);
    return true;
}

/**
 * A registration goes away, and its notifications with it.
 * @param h (SwHost*)
 * @param r (const SwReg*)
 * @return (void)
 */
void sw_notes_gone(SwHost* h, const SwReg* r) {
    for (size_t i = h->notes.n; i-- > 0;)
        if (h->note_regs.p[i] == r->id) {
            if (!h->ending)
                browser_service_unnotify(h->b, h->notes.p[i].id);
            forget(h, i);
        }
}

/**
 * Drop what waits here: the browser ends.
 * @param h (SwHost*)
 * @return (void)
 */
void sw_window_free(SwHost* h) {
    while (h->shows.n)
        show_free(h->shows.p[h->shows.n - 1]);
    while (h->notes.n)
        forget(h, h->notes.n - 1);
    while (h->openings.n)
        web_inbox_unref(vec_pop(&h->openings).reply);
    vec_free(&h->shows);
    vec_free(&h->notes);
    vec_free(&h->note_regs);
    vec_free(&h->openings);
}

/**
 * Answer with the client in a page once its next document is there.
 * @param h (SwHost*)
 * @param c (const SwCmd*)
 * @param r (const SwReg*)
 * @param p (Page*)
 * @return (void)
 */
static void await(SwHost* h, const SwCmd* c, const SwReg* r, Page* p) {
    vec_push(&h->openings, (SwOpening){page_serial(p), c->ticket, web_inbox_ref(c->reply), r->id});
}

/**
 * A document is there: answer who had it opened. Only one of the same origin is a client.
 * @param h (SwHost*)
 * @param w (Web*)
 * @return (void)
 */
void sw_opened(SwHost* h, Web* w) {
    for (size_t i = h->openings.n; i-- > 0;) {
        SwOpening o = h->openings.p[i];
        if (o.page != page_serial(w->page))
            continue;
        const SwReg* r = sw_reg(h, o.reg);
        vec_remove(&h->openings, i);
        sw_give_client(o.reply, o.ticket, r && sw_same_key(r, w) ? w : NULL);
        web_inbox_unref(o.reply);
    }
}

/**
 * openWindow(), focus() and navigate().
 * @param h (SwHost*)
 * @param c (const SwCmd*)
 * @param r (const SwReg*)
 * @return (void)
 */
static void windows(SwHost* h, const SwCmd* c, const SwReg* r) {
    Web* w = c->kind == SWC_OPEN ? NULL : sw_client_of(h, c->a);
    if (c->kind == SWC_OPEN) {
        Page* p = browser_service_open(h->b, NULL, c->b);
        if (p)
            await(h, c, r, p);
        else
            sw_reply(c, "TypeError", "No window could be opened.");
    } else if (!w || !sw_same_key(r, w))
        sw_reply(c, "TypeError", "The client is gone.");
    else if (c->kind == SWC_FOCUS) {
        bool there = browser_service_open(h->b, w->page, S(""));
        if (there)
            sw_give_client(c->reply, c->ticket, w);
        else
            sw_reply(c, "TypeError", "The window could not be brought to the front.");
    } else if (!w->sw || w->sw->ctl != r->id)
        sw_reply(c, "TypeError", "This service worker is not the client's active service worker.");
    else {
        await(h, c, r, w->page);
        page_navigate_from(w->page, w->page, c->b, false);
    }
}

/**
 * Do what a service worker asks about windows and notifications.
 * @param h (SwHost*)
 * @param c (SwCmd*)
 * @param r (SwReg*)
 * @return (void)
 */
void sw_window_cmd(SwHost* h, SwCmd* c, SwReg* r) {
    if (c->kind == SWC_NOTIFY)
        notify(h, c, r);
    else if (c->kind == SWC_NOTES || c->kind == SWC_NOTE_CLOSE)
        notes(h, c, r);
    else
        windows(h, c, r);
}
