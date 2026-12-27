#include "internal.h"

/**
 * Tell whether a scheme is one of a list.
 * @param s (Str)
 * @param list (const char* const*)
 * @param n (size_t)
 * @return (bool)
 */
static bool one_of(Str s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (str_eq(s, str_c(list[i])))
            return true;
    return false;
}

/**
 * Tell whether a document may send the user to another program now: once for each thing the user
 * does in it.
 * @param from (Page*)
 * @param since (f64) when that began: the server of a sign-in can take its time
 * @return (bool)
 */
static bool may_leave_browser(Page* from, f64 since) {
    f64 at = page_last_activation(from);
    return at > 0 && since - at < 5000 && !sandboxed(from, SB_POPUPS) && !from->v->in_unload &&
           !page_hidden(from);
}

/**
 * Tell whether no page may lead to a scheme: these mount disks, open a terminal or the settings
 * of the system, or run what somebody else wrote.
 * @param s (Str)
 * @return (bool)
 */
static bool barred(Str s) {
    static const char* const list[] = {
        "afp",      "smb",       "cifs",        "nfs",          "vnc",      "disk",
        "disks",    "vbscript",  "applescript", "shell",        "help",     "res",
        "ssh",      "sftp",      "telnet",      "rlogin",       "tn3270",   "x-man-page",
        "ms-msdt",  "search-ms", "search",      "ms-officecmd", "terminal", "itms-services",
        "workflow", "shortcuts", "x-coredata",  "daap",         "ldap",     "ldaps"};
    return str_starts(s, S("x-apple")) || str_starts(s, S("x-help")) ||
           one_of(s, list, ARRAY_LEN(list));
}

/**
 * Give an address that this browser has no use for to the host, for another program.
 * @param p (Page*) that was to go there
 * @param from (Page*) whose script or markup asked, or NULL for the user
 * @param by (Str) address or origin that the user is told as the one who asked
 * @param url (Str) absolute
 * @param since (f64) when the navigation began that led there, 0: now
 * @return (Outside)
 */
Outside nav_outside(Page* p, Page* from, Str by, Str url, f64 since) {
    static const char* const ours[] = {"http",      "https", "about",      "data",
                                       "blob",      "file",  "javascript", "view-source",
                                       "ftp",       "ws",    "wss",        "chrome-extension",
                                       "filesystem"};
    PageHost* h                     = &root_of(p->away && from ? from : p)->h;
    if (from && from == p->b->leads)
        from = NULL;
    Url u = {0};
    if (!h->outside || !url_parse(url, NULL, &u))
        return OUT_NOT;
    Outside out = OUT_REFUSED;
    if (one_of(u.scheme, ours, ARRAY_LEN(ours)) || (!from && barred(u.scheme)))
        out = OUT_NOT;
    else if (!barred(u.scheme) && (!from || may_leave_browser(from, since ? since : now_ms()))) {
        out         = OUT_GIVEN;
        char* asker = str_dupz(by);
        page_consume_activation(from);
        h->outside(h->ud, str_n(asker, by.n), u.href);
        p->b->task_start = now_ms();
        free(asker);
    } else
        LOGW("engine", "not opened outside: " STR_FMT, STR_ARG(u.href));
    url_free(&u);
    return out;
}
