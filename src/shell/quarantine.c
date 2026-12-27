#include "net.h"
#include "os.h"
#include "shell.h"

/**
 * Append the address of a file without what may be a secret: the name and password of a user, the
 * query and the fragment. Nothing for an address that is not of the web.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void quarantine_address(Str url, Buf* out) {
    Url u;
    if (!url_parse(url, NULL, &u))
        return;
    if (str_eq(u.scheme, S("http")) || str_eq(u.scheme, S("https"))) {
        url_set(&u, URL_USERNAME, S(""));
        url_set(&u, URL_PASSWORD, S(""));
        url_set(&u, URL_SEARCH, S(""));
        url_set(&u, URL_HASH, S(""));
        buf_puts(out, u.href);
    }
    url_free(&u);
}

/**
 * Note on a whole file where it came from. Not for private windows: the note would outlive them,
 * and macOS keeps a list of its own of these.
 * @param path (const char*)
 * @param url (Str)
 * @return (void)
 */
void quarantine_source(const char* path, Str url) {
    Buf from = {0}, origin = {0};
    Url u;
    if (app.prof.incognito)
        return;
    quarantine_address(url, &from);
    if (!from.n || !url_parse(buf_str(&from), NULL, &u)) {
        buf_free(&from);
        return;
    }
    url_origin(&u, &origin);
    url_free(&u);
    plat_quarantine(path, buf_str(&origin));
    os_came_from(path, buf_str(&from));
    buf_free(&from);
    buf_free(&origin);
}
