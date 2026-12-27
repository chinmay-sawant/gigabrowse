#include "shell.h"

/**
 * Append the host of a site without a leading "www.".
 * @param out (Buf*)
 * @param url (Str)
 * @return (void)
 */
static void put_host(Buf* out, Str url) {
    Str h = url_host_of(url);
    buf_puts(out, str_starts(h, S("www.")) ? str_sub(h, 4, h.n) : h);
}

/**
 * Page host: ask whether an embedded site may recognise the user on the page; only for the tab in
 * front, so that no other one can hide what is asked.
 * @param ud (void*) Tab*
 * @param embedded (Str)
 * @param top (Str)
 * @return (bool)
 */
bool tab_ask_storage_access(void* ud, Str embedded, Str top) {
    Tab* t = ud;
    if (!t->win || t->muted_dialogs || win_tab(t->win) != t)
        return false;
    Buf head = {0}, text = {0};
    buf_puts(&head, tr_text(S("Let ")));
    put_host(&head, embedded);
    buf_puts(&head, tr_text(S(" use its cookies here?")));
    buf_putc(&head, 0);
    put_host(&text, embedded);
    buf_puts(&text,
             tr_text(S(" is part of this page. With its cookies it can keep you signed in, and it "
                       "learns that you visit ")));
    put_host(&text, top);
    buf_puts(&text, S("."));
    bool yes = plat_dialog(t->win, DIALOG_COOKIES, head.p, buf_str(&text), S(""), NULL, NULL);
    buf_free(&head);
    buf_free(&text);
    return yes;
}

/**
 * Tell whether other sites are kept apart on the site of a tab, as they are at first.
 * @param t (const Tab*)
 * @return (bool)
 */
bool follow_barred(const Tab* t) {
    Browser* b = tab_browser(t);
    Net* net   = b ? browser_net(b) : NULL;
    return !net || net_protection(net, tab_url(t));
}

/**
 * Keep other sites apart on the site of a tab, or no longer. Its browser keeps the choice, a
 * private one for as long as it runs; other sign-ins have their own.
 * @param t (const Tab*)
 * @param barred (bool)
 * @return (void)
 */
void follow_set_site(const Tab* t, bool barred) {
    Browser* b = tab_browser(t);
    Net* net   = b ? browser_net(b) : NULL;
    if (!net)
        return;
    net_set_protection(net, tab_url(t), barred);
    block_rules_changed();
}

/**
 * Tell the browsers of the App at work what the settings say about all sites.
 * @return (void)
 */
void follow_apply(void) {
    for (size_t i = 0; i <= app.jars.n; i++) {
        Browser* b = i ? app.jars.p[i - 1].b : app.b;
        if (b && browser_net(b))
            net_set_protection_all(browser_net(b), app.prof.set.no_follow);
    }
}
