#include "sw_push.h"

/**
 * Name the state of a version as pages know it.
 * @param v (const SwVersion*) or NULL
 * @return (const char*) or NULL
 */
static const char* state_of(const SwVersion* v) {
    return !v                                             ? NULL
           : v->state == WE_ServiceWorkerState_installing ? "installing"
           : v->state == WE_ServiceWorkerState_installed  ? "waiting"
           : v->state == WE_ServiceWorkerState_activating ? "activating"
           : v->state == WE_ServiceWorkerState_activated  ? "active"
           : v->state == WE_ServiceWorkerState_redundant  ? "redundant"
                                                          : "parsed";
}

/**
 * Tell whether a registration belongs to the site of a page.
 * @param r (const SwReg*)
 * @param w (Web*)
 * @return (bool)
 */
static bool is_of(const SwReg* r, Web* w) {
    Buf key = {0};
    web_storage_key(w, &key);
    const bool is = !r->gone && str_eq(r->key, buf_str(&key));
    buf_free(&key);
    return is;
}

/**
 * Call fn for the registrations of a site.
 * @param w (Web*) of a page
 * @param fn (void (*)(void* ud, const WebSwRow* r))
 * @param ud (void*)
 * @return (void)
 */
void web_look_workers(Web* w, void (*fn)(void* ud, const WebSwRow* r), void* ud) {
    const SwHost* h = sw_host(page_browser(w->page), false);
    for (size_t i = 0; h && i < h->regs.n; i++) {
        const SwReg* r = h->regs.p[i];
        if (!is_of(r, w))
            continue;
        WebSwRow row = {.id         = r->id,
                        .scope      = r->scope,
                        .installing = state_of(r->at[SW_INSTALLING]),
                        .waiting    = state_of(r->at[SW_WAITING]),
                        .active     = state_of(r->at[SW_ACTIVE])};
        for (int k = SW_INSTALLING; k < SW_GONE; k++) {
            const SwVersion* v = r->at[k];
            if (!v)
                continue;
            row.url = v->url;
            row.runs |= v->th != NULL;
            row.fetches = v->fetches;
        }
        fn(ud, &row);
    }
}

/**
 * Have a registration of a site updated or removed, or its worker stopped or put in charge.
 * @param w (Web*) of a page
 * @param id (u64) WebSwRow.id
 * @param what (WebSwWish)
 * @return (bool) false when it is not there
 */
bool web_change_worker(Web* w, u64 id, WebSwWish what) {
    SwHost* h = sw_host(page_browser(w->page), false);
    SwReg* r  = h ? sw_reg(h, id) : NULL;
    if (!r || !is_of(r, w))
        return false;
    if (what == WEB_SW_REMOVE) {
        sw_unregister(r);
    } else if (what == WEB_SW_UPDATE) {
        const SwCmd c = {.kind = SWC_UPDATE};
        sw_job_add(h, &c, r);
    } else if (what == WEB_SW_STOP) {
        for (int k = SW_INSTALLING; k < SW_GONE; k++)
            if (r->at[k] && r->at[k]->th)
                sw_halt(h, r->at[k]);
    } else if (r->at[SW_WAITING]) {
        r->at[SW_WAITING]->skip = true;
        sw_try(r);
    }
    web_kept(w);
    return true;
}
