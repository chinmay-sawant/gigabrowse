#include "links.h"
#include "objc.h"
#include "cocoa.h"

#define BROWSING "NSUserActivityTypeBrowsingWeb"

const bool plat_hands_off = true;

static bool g_wanted;
static id g_page;

/**
 * Let pages be handed to other devices from now on.
 * @return (void)
 */
void plat_handoff_init(void) { g_wanted = true; }

/**
 * Let other devices go on with a page.
 * @param url (const char*) NULL: with none
 * @return (void)
 */
void plat_handoff(const char* url) {
    if (g_page) {
        MSG(void, g_page, "invalidate");
        MSG(void, g_page, "release");
        g_page = NULL;
    }
    id where = url ? MSG(id, CLS("NSURL"),
                         "URLWithString:", MSG(id, CLS("NSString"), "stringWithUTF8String:", url))
                   : NULL;
    if (!where || !g_wanted)
        return;
    g_page =
        MSG(id, MSG(id, CLS("NSUserActivity"), "alloc"),
            "initWithActivityType:", MSG(id, CLS("NSString"), "stringWithUTF8String:", BROWSING));
    MSG(void, g_page, "setWebpageURL:", where);
    MSG(void, g_page, "setEligibleForSearch:", (BOOL)NO);
    MSG(void, g_page, "setEligibleForPublicIndexing:", (BOOL)NO);
    MSG(void, g_page, "becomeCurrent");
}

BOOL handoff_arrived(id self, SEL c, id app_, id activity, id restore);

/**
 * NSApplicationDelegate: open the page that another device hands over, as a link from outside.
 * @param self (id)
 * @param c (SEL)
 * @param app_ (id)
 * @param activity (id)
 * @param restore (id) not called: there are no objects of ours to restore
 * @return (BOOL)
 */
BOOL handoff_arrived(id self, SEL c, id app_, id activity, id restore) {
    UNUSED(self);
    UNUSED(c);
    UNUSED(app_);
    UNUSED(restore);
    id kind = MSG(id, activity, "activityType"), url = MSG(id, activity, "webpageURL");
    if (!kind || !url || strcmp(MSG(const char*, kind, "UTF8String"), BROWSING))
        return NO;
    const Str s = str_c(MSG(const char*, MSG(id, url, "absoluteString"), "UTF8String"));
    if (!str_starts(s, S("http")))
        return NO;
    link_arrived(s, S(""));
    return YES;
}
