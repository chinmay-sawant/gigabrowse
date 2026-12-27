#include "internal.h"

/**
 * Return what a tab pretends.
 * @param p (const Page*) the page of a tab or a frame in it; NULL: nothing
 * @return (const PageActs*) borrowed
 */
const PageActs* page_acts(const Page* p) {
    static const PageActs none = {.motion = -1, .contrast = -1, .forced = -1};
    const Page* top            = p ? top_of((Page*)p) : NULL;
    return top && top->acts ? top->acts : &none;
}

/**
 * Free what a page pretends.
 * @param p (Page*)
 * @return (void)
 */
void acts_free(Page* p) {
    if (!p->acts)
        return;
    drop_own(&p->acts->agent);
    drop_own(&p->acts->languages);
    drop_own(&p->acts->platform);
    free(p->acts);
    p->acts = NULL;
}

/**
 * Have something count as done by the user, for a tool that wants it to.
 * @param p (Page*) or a frame
 * @return (void)
 */
void page_acted(Page* p) {
    if (p && !p->dead)
        view_activated(p->v);
}

/**
 * Have the next navigation of a page say where it comes from.
 * @param p (Page*) or a frame
 * @param from (Str) empty: from nowhere, as usual
 * @return (void)
 */
void page_refers(Page* p, Str from) {
    if (p && !p->dead)
        set_own(&p->refers, from);
}

/**
 * Let the documents of a tab follow what it pretends now.
 * @param p (Page*)
 * @param was_offline (bool)
 * @return (void)
 */
static void follow(Page* p, bool was_offline) {
    ViewList vs = {0};
    views_of(p, &vs);
    for (size_t i = 0; i < vs.n; i++) {
        View* v = vs.p[i];
        if (v->dead)
            continue;
        if (p->acts->no_scripts && v->stage == ST_PARSING)
            v->scripting = false;
        if (p->acts->no_csp && v->csp) {
            csp_unref(v->csp);
            v->csp = NULL;
        }
        env_changed(v->p, false);
        if (v->web && was_offline != p->acts->offline)
            web_dispatch_simple(v->web, NULL, was_offline ? S("online") : S("offline"),
                                (EventInit){0});
    }
    vec_free(&vs);
}

/**
 * Have a tab pretend something, all of it anew.
 * @param p (Page*) the page of a tab
 * @param a (const PageActs*) copied; NULL: nothing any more
 * @return (void)
 */
void page_act(Page* p, const PageActs* a) {
    static const PageActs none = {.motion = -1, .contrast = -1, .forced = -1};
    const bool was             = page_acts(p)->offline;
    if (!p || p->dead || p->parent || (!a && !p->acts))
        return;
    PageActs now  = a ? *a : none;
    now.agent     = own(now.agent);
    now.languages = own(now.languages);
    now.platform  = own(now.platform);
    acts_free(p);
    p->acts  = xcalloc(1, sizeof *p->acts);
    *p->acts = now;
    engine_enter(p->b);
    follow(p, was);
    if (now.focused)
        page_focus(p, true);
    if (now.placed)
        page_located(p, &now.fix);
    engine_leave(p->b);
}
