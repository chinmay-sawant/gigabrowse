#include "net.h"
#include "shell.h"

/**
 * PageHost.discreet: the setting that blocks trackers counts, and its exceptions for sites. Files
 * and empty windows are of no site.
 * @param ud (void*) not used
 * @param url (Str)
 * @return (bool)
 */
bool address_discreet(void* ud, Str url) {
    (void)ud;
    return url_host_of(url).n ? block_on(url) : app.prof.set.block;
}

/**
 * Append an address without what follows people about; text that is no web address stays as it is.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void address_tidy(Str url, Buf* out) {
    Url u;
    bool changed = false;
    if (app.prof.set.block && url_parse(url, NULL, &u)) {
        changed = url_unwrap(&u);
        changed |= block_on(u.href) && url_strip(&u);
        if (changed)
            buf_puts(out, u.href);
        url_free(&u);
    }
    if (!changed)
        buf_puts(out, url);
}

/**
 * Append an address without its tracking parts, also where the settings let sites keep them.
 * @param url (Str)
 * @param out (Buf*)
 * @return (bool) false when there were none and it is as it was
 */
bool address_strip(Str url, Buf* out) {
    Url u;
    bool changed = false;
    if (url_parse(url, NULL, &u)) {
        changed = url_unwrap(&u);
        changed |= url_strip(&u);
        if (changed)
            buf_puts(out, u.href);
        url_free(&u);
    }
    if (!changed)
        buf_puts(out, url);
    return changed;
}

/**
 * Append an address as the target of a Markdown link, without what would end it early.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void address_markdown(Str url, Buf* out) {
    for (size_t i = 0; i < url.n; i++)
        if ((u8)url.p[i] <= ' ' || strchr("()<>\"\\|`", url.p[i]))
            buf_printf(out, "%%%02X", (u8)url.p[i]);
        else
            buf_putc(out, url.p[i]);
}

/**
 * Put an address on the clipboard, without what follows people about.
 * @param url (Str)
 * @return (void)
 */
void address_copy(Str url) {
    Buf b = {0};
    address_tidy(url, &b);
    plat_clip_write(buf_str(&b));
    buf_free(&b);
}
