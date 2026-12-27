#include "fetch.h"

/**
 * Tell whether a page is refused its cookies because it is a third party.
 * @param p (Page*)
 * @return (bool)
 */
bool web_cookies_refused(Page* p) {
    Url u;
    if (!url_parse(page_origin(p), NULL, &u))
        return false;
    bool r = cookies_frame_refused(browser_net(page_browser(p)), &u, page_top_origin(p));
    url_free(&u);
    return r;
}

/**
 * Return the page a document is shown in; NULL after throwing InvalidStateError.
 * @param w (WCall*)
 * @return (Page*)
 */
static Page* page_shown(WCall* w) {
    Web* me = web_of_node(NODE);
    if (web_active(me) && me->doc == DOC && page_browser(me->page))
        return me->page;
    web_fail(w, "InvalidStateError", "The document is not active.");
    return NULL;
}

WEB_OP(Document, hasStorageAccess) {
    Page* p = page_shown(w);
    if (!p)
        return JS_EXCEPTION;
    return web_resolved(w->w,
                        js_bool(web_of_node(NODE)->secure && !str_eq(page_origin(p), S("null")) &&
                                !web_cookies_refused(p)));
}

WEB_OP(Document, requestStorageAccess) {
    Page* p = page_shown(w);
    if (!p)
        return JS_EXCEPTION;
    if (!web_of_node(NODE)->secure)
        return web_fail(w, "NotAllowedError", "Storage access needs a secure page.");
    if (str_eq(page_origin(p), S("null")))
        return web_fail(w, "NotAllowedError", "The document has an opaque origin.");
    if (page_bare(p))
        return web_fail(w, "NotAllowedError", "The document is in a credentialless frame.");
    if (web_cookies_refused(p) && !page_ask_storage_access(p))
        return web_fail(w, "NotAllowedError", "Storage access was not granted.");
    return web_resolved(w->w, JS_UNDEFINED);
}
