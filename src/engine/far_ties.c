#include "far.h"

typedef struct FarTie {
    u32 id;
    Far *by, *at;
} FarTie;

static VEC(FarTie) g_ties;

/**
 * Tell a renderer what becomes of a tie.
 * @param f (Far*) its page
 * @param id (u32)
 * @param is (FarTieIs)
 * @param by (u32) the number of the page that has opened it, when that is what comes to know, else
 * 0
 * @return (void)
 */
static void say(Far* f, u32 id, FarTieIs is, u32 by) {
    far_send(f, FM_CALL, &(FmCall){.what = FAR_TIED, .a = id, .b = is, .c = by});
}

/**
 * Tell whether the two ends of a tie are in different processes.
 * @param t (const FarTie*)
 * @return (bool)
 */
static bool is_wide(const FarTie* t) { return t->by->pr != t->at->pr; }

/**
 * Note that a script has opened a window.
 * @param by (Far*) its page
 * @param at (Far*) what is in the window
 * @return (void)
 */
void far_tie(Far* by, Far* at) {
    static u32 last;
    vec_push(&g_ties, ((FarTie){++last ? last : ++last, by, at}));
}

/**
 * Tell whether a page is in a window that a script has opened, and that is still there.
 * @param f (const Far*)
 * @return (bool)
 */
bool far_tied(const Far* f) {
    for (size_t i = 0; i < g_ties.n; i++)
        if (g_ties.p[i].at == f)
            return true;
    return false;
}

/**
 * Tell both renderers that a window goes from one to the other.
 * @param old (Far*) still there
 * @param now (Far*) that its renderer has not heard of yet
 * @return (void)
 */
void far_tie_moves(Far* old, Far* now) {
    for (size_t i = 0; i < g_ties.n; i++) {
        FarTie* t = &g_ties.p[i];
        if (t->at != old)
            continue;
        say(old, t->id, is_wide(t) ? TIE_OVER : TIE_AWAY, 0);
        t->at = now;
        say(now, t->id, TIE_HERE, t->by->number);
    }
}

/**
 * End the ties of a page that goes from its process.
 * @param f (const Far*)
 * @return (void)
 */
void far_ties_end(const Far* f) {
    for (size_t i = g_ties.n; i-- > 0;) {
        const FarTie t = g_ties.p[i];
        if (t.by != f && t.at != f)
            continue;
        vec_remove(&g_ties, i);
        if (is_wide(&t)) {
            say(t.by, t.id, TIE_OVER, 0);
            say(t.at, t.id, TIE_OVER, 0);
        }
    }
}

/**
 * Return the other end of a tie.
 * @param f (const Far*) of the renderer that names it
 * @param id (u32)
 * @param opened (bool*) that is the window which was opened
 * @return (Far*) NULL: it is gone, or not one of that renderer
 */
static Far* across(const Far* f, u32 id, bool* opened) {
    for (size_t i = 0; i < g_ties.n; i++) {
        const FarTie* t = &g_ties.p[i];
        if (t->id != id || !is_wide(t) || (f->pr != t->by->pr && f->pr != t->at->pr))
            continue;
        *opened = f->pr == t->by->pr;
        Far* to = *opened ? t->at : t->by;
        return to->leaving ? NULL : to;
    }
    return NULL;
}

/**
 * Do what a page wants of a window at the other end of a tie, beside sending it elsewhere.
 * @param f (Far*)
 * @param m (const FmAsk*)
 * @param all (Str) its block
 * @return (bool) false: only one that was taken over says that
 */
bool far_tie_tell(Far* f, const FmAsk* m, Str all) {
    bool opened = false;
    Far* to     = across(f, m->n, &opened);
    if (m->what == FAR_TIE_POST)
        return far_bring(f, to, m, (FarPosted){.bytes = all}, 0);
    PageHost* h = to && opened ? far_host(to) : NULL;
    if (h && h->close) {
        to->p->closing = true;
        h->close(h->ud);
    }
    return true;
}

/**
 * Send the window at the other end of a tie elsewhere, unless it is a frame.
 * @param f (Far*)
 * @param m (const FmGo*) whose address was judged
 * @param body (Str)
 * @return (void)
 */
void far_tie_goes(Far* f, const FmGo* m, Str body) {
    bool opened = false;
    Far* to     = across(f, m->tie, &opened);
    if (!to || (!opened && (far_up(to) || page_in_sandbox(f->p))))
        return;
    nav_far(to->p, m->url, m->method, m->type, body,
            (FarOrigin){.referrer = far_speaks_for(f->pr, m->referrer) ? m->referrer : S(""),
                        .policy   = m->policy,
                        .replace  = m->how != HIST_PUSH,
                        .held     = true,
                        .by       = f->p});
}
