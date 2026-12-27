#include "cosmetic.h"
#include "dress.h"
#include "window_priv.h"
#include <math.h>

/**
 * Rule callback: collect the call of a scriptlet.
 * @param ud (void*) DressRules
 * @param s (Str) borrowed from the lists
 * @return (void)
 */
static void call_take(void* ud, Str s) { vec_push(&((DressRules*)ud)->calls, s); }

/**
 * Rule callback: collect a procedure.
 * @param ud (void*) DressRules
 * @param s (Str) borrowed from the lists
 * @return (void)
 */
static void procedure_take(void* ud, Str s) { vec_push(&((DressRules*)ud)->procedures, s); }

/**
 * Collect the rules for a document.
 * @param url (Str)
 * @param top (Str) the address of its tab
 * @param frame (bool) the sheets of the tab are about its own address, so it needs one more
 * @param out (DressRules*)
 * @return (bool) false: nothing is blocked there
 */
static bool rules_for(Str url, Str top, bool frame, DressRules* out) {
    *out = (DressRules){0};
    if (!url.n || !top.n || !block_on(top))
        return false;
    lists_each(url, HIDE_SCRIPT, call_take, out);
    lists_each(url, HIDE_PROCEDURE, procedure_take, out);
    out->sheet = frame ? lists_site_sheet(url) : NULL;
    return true;
}

/**
 * DocumentHooks: something happened to a document.
 * @param b (Browser*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @return (void)
 */
void cosmetic_phase(Browser* b, Page* p, DocPhase phase, u32 doc) {
    DressRules r;
    if (phase == DOC_STARTED && !page_failed(p) &&
        rules_for(dress_address(p), dress_address(page_top(p)), page_parent(p) != NULL, &r)) {
        dress_begin(app_now, b, p, doc, &r);
        dress_rules_free(&r);
    }
    if (dress_phase(b, p, phase, doc))
        plat_wake();
}

/**
 * DocumentHooks: a renderer wants the rules for a document.
 * @param p (Page*) the tab
 * @param url (Str)
 * @param frame (bool)
 * @param out (Buf*)
 * @return (void)
 */
void cosmetic_rules(Page* p, Str url, bool frame, Buf* out) {
    DressRules r;
    if (rules_for(url, page_url(p)->href, frame, &r)) {
        dress_rules_put(&r, out);
        dress_rules_free(&r);
    }
}

/**
 * Look at the documents of the App at work that have changed.
 * @param now (f64)
 * @return (f64) when to call again, in now_ms() time
 */
f64 cosmetic_pump(f64 now) {
    f64 next = INFINITY;
    PG(next = dress_pump(app_now, now));
    return next;
}

/**
 * Forget the documents of a browser that is about to go.
 * @param b (Browser*)
 * @return (void)
 */
void cosmetic_forget(Browser* b) { dress_forget(b); }
