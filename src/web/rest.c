#include "event.h"

/**
 * Tell whether the window listens for an event type.
 * @param w (const Web*)
 * @param type (Atom)
 * @return (bool)
 */
static bool window_listens(const Web* w, Atom type) {
    for (u32 i = 0; i < w->t.ls.n; i++)
        if (w->t.ls.p[i].type == type)
            return true;
    return false;
}

/**
 * Tell whether nothing outside notices when an object that the realm keeps alive stands still.
 * @param o (const WebObj*)
 * @return (bool)
 */
static bool stands_alone(const WebObj* o) {
    switch (o->iface) {
    case WI_AbortSignal:
    case WI_Animation:
    case WI_BroadcastChannel:
    case WI_CSSAnimation:
    case WI_CSSTransition:
    case WI_FontFace:
    case WI_FontFaceSet:
    case WI_IDBDatabase:
    case WI_MediaQueryList:
        return true;
    default:
        return false;
    }
}

/**
 * Tell whether a realm can be suspended: nothing it started is under way, no other document can
 * have to wait for it, and it does not count on being told of its end.
 * @param w (Web*)
 * @return (bool)
 */
bool web_can_rest(Web* w) {
    for (size_t i = 0; i < w->keep.n; i++)
        if (!stands_alone(w->keep.p[i]))
            return false;
    return !w->dead && !w->ops && !w->workers.n && !w->background && !w->fullscreen &&
           !web_authn_waits(w) && !web_audio_open(w) && !window_listens(w, ATOM("unload"));
}

/**
 * Suspend a realm, or let it go on; then it hears of cookies that changed meanwhile.
 * @param w (Web*)
 * @param on (bool)
 * @return (void)
 */
void web_rest(Web* w, bool on) {
    w->resting = on;
    web_messaging_rest(w, on);
    web_idb_rest(w, on);
    if (!on)
        web_cookies_changed(w);
}

/**
 * Tell whether something happened that a resting realm should have heard of, so that its document
 * must not come back as it is.
 * @param w (const Web*)
 * @return (bool)
 */
bool web_missed(const Web* w) { return web_messaging_missed(w) || web_idb_missed(w); }
