#include "vault.h"
#include "window_priv.h"

/**
 * Let the user choose one of the accounts of a site; a single one needs no choice.
 * @param w (Win*)
 * @param origin (Str)
 * @return (u64) 0: none
 */
static u64 choose(Win* w, Str origin) {
    enum { MANY = 30 };

    const Login* l[MANY];
    MenuItem items[MANY];
    u64 ids[MANY];
    const int n = (int)MIN(vault_serving(origin, l, MANY), (size_t)MANY);
    for (int i = 0; i < n; i++) {
        ids[i]   = l[i]->id;
        items[i] = (MenuItem){*l[i]->user ? l[i]->user : "No name", i + 1, false, false};
    }
    const Rect page = w->g.page;
    const int pick  = n > 1 ? plat_menu(w, page.x + page.w / 2 - 100, page.y + 60, items, n) : n;
    return pick ? ids[pick - 1] : 0;
}

/**
 * Answer with a saved account, once the user has proven that it is theirs.
 * @param w (Win*)
 * @param origin (Str)
 * @param out (Buf*) gets the name, a line feed and the password
 * @return (bool)
 */
bool login_saved(Win* w, Str origin, Buf* out) {
    LoginSecret s;
    Buf why      = {0};
    const u64 id = choose(w, origin);
    if (!id || w->closing)
        return false;
    buf_puts(&why, tr_text(S("fill the password for ")));
    vault_origin_shown(origin, &why);
    buf_putc(&why, 0);
    const bool open = vault_unlock(why.p);
    buf_free(&why);
    const Login* l = open ? vault_find(id) : NULL;
    if (!l || !vault_secret(id, &s))
        return false;
    buf_reserve(out, strlen(l->user) + s.pass.n + 2);
    buf_printf(out, "%s\n", l->user);
    buf_puts(out, s.pass);
    login_secret_free(&s);
    if (!app.prof.incognito)
        vault_used(id);
    return true;
}

/**
 * Ask for the name and the password that a page wants, or take them from those that are saved.
 * @param w (Win*)
 * @param heading (const char*)
 * @param msg (Str)
 * @param url (Str) of the page
 * @param out (Buf*) gets the name, a line feed and the password
 * @return (int) 0: the user does not want to
 */
int login_dialog(Win* w, const char* heading, Str msg, Str url, Buf* out) {
    Url u;
    Buf origin = {0};
    int answer = DIALOG_OTHER;
    if (url_parse(url, NULL, &u)) {
        url_origin(&u, &origin);
        url_free(&u);
    }
    while (answer == DIALOG_OTHER && !w->closing) {
        const bool some = vault_serving(buf_str(&origin), NULL, 0) > 0;
        answer = plat_dialog(w, 4, heading, msg, some ? S("Use Saved Password") : S(""), out, NULL);
        if (answer == DIALOG_OTHER && login_saved(w, buf_str(&origin), out))
            answer = 1;
    }
    buf_free(&origin);
    return w->closing ? 0 : answer;
}
