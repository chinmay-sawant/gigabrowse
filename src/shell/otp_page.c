#include "otp.h"
#include "vault.h"
#include "window_priv.h"
#include <openssl/crypto.h>

/**
 * Read the picture code that is to be seen on a page.
 * @param t (Tab*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool read_page(Tab* t, Buf* out) {
    f32 vw, vh, dpr;
    page_viewport(t->page, &vw, &vh, &dpr);
    const f32 scale = page_zoom(t->page) * dpr;
    Surface* s      = surface_new((int)(vw * scale), (int)(vh * scale));
    if (!s)
        return false;
    PG(page_paint(t->page, s));
    const bool found = qr_find(s, out);
    OPENSSL_cleanse(s->px, (size_t)s->stride * (size_t)s->h * sizeof *s->px);
    surface_free(s);
    page_mark_dirty(t->page);
    return found;
}

/**
 * Let the user choose which account of a site the code is for; a single one needs no choice.
 * @param w (Win*)
 * @param url (const Url*)
 * @return (u64) 0: none
 */
static u64 choose(Win* w, const Url* url) {
    enum { MANY = 30 };

    MenuItem items[MANY];
    u64 ids[MANY];
    int n = 0;
    for (size_t i = 0; i < vault_count() && n < MANY; i++) {
        const Login* l = vault_at(i);
        Url at;
        if (!url_parse(str_c(l->origin), NULL, &at))
            continue;
        if (url_near(&at, url)) {
            ids[n]   = l->id;
            items[n] = (MenuItem){*l->user ? l->user : "No name", n + 1, false, false};
            n++;
        }
        url_free(&at);
    }
    if (!n)
        win_toast(w, "Save the password for this site first: the code is kept with it", 0);
    const Rect page = w->g.page;
    const int pick  = n > 1 ? plat_menu(w, page.x + page.w / 2 - 100, page.y + 60, items, n) : n;
    return pick ? ids[pick - 1] : 0;
}

/**
 * Ask whether to keep a code with an account, and do it.
 * @param w (Win*)
 * @param id (u64)
 * @param link (Str)
 * @return (void)
 */
static void keep(Win* w, u64 id, Str link) {
    const Login* l = vault_find(id);
    Buf msg = {0}, why = {0};
    if (!l)
        return;
    buf_puts(&msg, *l->user ? str_c(l->user) : tr_text(S("No name")));
    buf_puts(&msg, S(", "));
    vault_origin_shown(str_c(l->origin), &msg);
    buf_puts(&msg, S("\n\n"));
    buf_puts(&msg, tr_text(S(OTP_WARNING)));
    buf_puts(&why, tr_text(S("keep a one-time code for ")));
    vault_origin_shown(str_c(l->origin), &why);
    buf_putc(&why, 0);
    const char* head = l->code ? "Replace the one-time code of this account?"
                               : "Keep this one-time code with the password?";
    if (plat_dialog(w, 1, tr(head), buf_str(&msg), S(""), NULL, NULL) == 1 && !w->closing) {
        const bool open = vault_unlock(why.p), ok = open && vault_code(id, link);
        if (ok)
            pages_touch(LIB_PASSWORDS);
        if (!w->closing)
            win_toast(w,
                      ok     ? "One-time code kept. Click the field for it to fill it in"
                      : open ? "This could not be saved: the password store refused it"
                             : "The passwords stay locked",
                      0);
    }
    buf_free(&msg);
    buf_free(&why);
}

/**
 * Take the key for one-time codes from the picture code on the page in front.
 * @param w (Win*)
 * @return (void)
 */
void code_from_page(Win* w) {
    Tab* t = win_tab(w);
    Url url;
    Buf link = {0};
    if (!t || !t->page || app.in_page || !url_parse(str_c(t->url), NULL, &url))
        return;
    if (app.prof.incognito)
        win_toast(w, "Private windows do not save one-time codes", 0);
    else if (!read_page(t, &link))
        win_toast(w, "No picture code was found. Scroll until all of it is to be seen", 0);
    else if (!str_starts(buf_str(&link), S("otpauth://")) || !otp_known(buf_str(&link)))
        win_toast(w, "The picture code on this page is not one for one-time codes", 0);
    else {
        const u64 id = choose(w, &url);
        if (id && !w->closing)
            keep(w, id, buf_str(&link));
    }
    secret_free(&link);
    url_free(&url);
}
