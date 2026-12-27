#include "openers.h"
#include "objc.h"
#include <stdio.h>
#include <string.h>

#define NSSTRING(s) MSG(id, CLS("NSString"), "stringWithUTF8String:", (const char*)(s))
#define NSURL_OF(s) MSG(id, CLS("NSURL"), "URLWithString:", NSSTRING(s))

/**
 * Take the name and the path of an application, unless it is this one or listed already.
 * @param app_url (id) NSURL
 * @param out (Opener*)
 * @param n (int) how many there are
 * @return (bool)
 */
static bool take(id app_url, Opener* out, int n) {
    const char* path = MSG(const char*, app_url, "fileSystemRepresentation");
    id files         = MSG(id, CLS("NSFileManager"), "defaultManager");
    id own           = MSG(id, MSG(id, CLS("NSBundle"), "mainBundle"), "bundlePath");
    const char* mine = own ? MSG(const char*, own, "UTF8String") : NULL;
    if (!path || (mine && !strcmp(path, mine)) || strlen(path) >= sizeof out->path)
        return false;
    id name       = MSG(id, files, "displayNameAtPath:", NSSTRING(path));
    const char* s = name ? MSG(const char*, name, "UTF8String") : NULL;
    if (!s || !strcmp(s, APP_NAME))
        return false;
    for (int i = 0; i < n; i++)
        if (!strcmp(out[i].name, s))
            return false;
    snprintf(out[n].name, sizeof out[n].name, "%s", s);
    snprintf(out[n].path, sizeof out[n].path, "%s", path);
    return true;
}

/**
 * Ask the system for the applications that open web addresses. It is asked about an address that
 * stands for all, not about the one in front.
 * @param out (Opener*)
 * @param max (int)
 * @return (int) how many there are
 */
int plat_openers(Opener* out, int max) {
    void* pool = objc_autoreleasePoolPush();
    id space   = MSG(id, CLS("NSWorkspace"), "sharedWorkspace");
    id all = MSG(id, space, "URLsForApplicationsToOpenURL:", NSURL_OF("https://www.example.com/"));
    const unsigned long count = all ? MSG(unsigned long, all, "count") : 0;
    int n                     = 0;
    for (unsigned long i = 0; i < count && n < max; i++)
        n += take(MSG(id, all, "objectAtIndex:", i), out, n);
    objc_autoreleasePoolPop(pool);
    return n;
}

/**
 * Open an address in another application.
 * @param with (const Opener*)
 * @param url (const char*)
 * @return (void)
 */
void plat_open_in(const Opener* with, const char* url) {
    if (drive_asks()) {
        printf("outside: %s in %s\n", url, with->name);
        return;
    }
    void* pool = objc_autoreleasePoolPush();
    id to      = NSURL_OF(url);
    id by      = MSG(id, CLS("NSURL"), "fileURLWithPath:", NSSTRING(with->path));
    id how     = MSG(id, CLS("NSWorkspaceOpenConfiguration"), "configuration");
    if (to && by)
        MSG(void, MSG(id, CLS("NSWorkspace"), "sharedWorkspace"),
            "openURLs:withApplicationAtURL:configuration:completionHandler:",
            MSG(id, CLS("NSArray"), "arrayWithObject:", to), by, how, (id)NULL);
    objc_autoreleasePoolPop(pool);
}
