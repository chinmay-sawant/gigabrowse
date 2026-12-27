#include "shell.h"

/**
 * Ask whether an address may be opened in another program.
 * @param t (Tab*)
 * @param by (Str) address or origin of what asks, "" for the user himself
 * @param program (Str)
 * @param url (Str)
 * @return (bool)
 */
static bool may_open(Tab* t, Str by, Str program, Str url) {
    Buf head = {0}, text = {0};
    Str host  = url_host_of(by);
    bool mute = false;
    buf_printf(&head, tr("Open this link in " STR_FMT "?"), STR_ARG(program));
    buf_putc(&head, 0);
    if (by.n) {
        buf_puts(&text, host.n ? host : tr_text(S("Something in this page")));
        buf_puts(&text, tr_text(S(" wants to open ")));
    }
    buf_puts(&text, str_sub(url, 0, 200));
    if (url.n > 200)
        buf_puts(&text, S("\xE2\x80\xA6"));
    bool yes = plat_dialog(t->win, DIALOG_OUTSIDE, head.p, buf_str(&text), S(""), NULL,
                           t->ndialogs++ ? &mute : NULL) == 1;
    if (mute)
        t->muted_dialogs = true;
    buf_free(&head);
    buf_free(&text);
    return yes;
}

/**
 * Page host: open an address in the program that it is for.
 * @param ud (void*)
 * @param by (Str) address or origin of what asks, "" for the user himself
 * @param url (Str)
 * @return (void)
 */
void h_outside(void* ud, Str by, Str url) {
    Tab* t = ud;
    Win* w = t->win;
    if (!w || w->closing || win_tab(w) != t || tab_shut(t) || t->muted_dialogs)
        return;
    Buf program = {0};
    char* to    = str_dupz(url);
    if (!plat_program_for(to, &program)) {
        ptrdiff_t colon = str_find_ch(url, ':');
        Buf say         = {0};
        buf_printf(&say, tr("No program on this device opens " STR_FMT " links"),
                   STR_ARG(str_sub(url, 0, (size_t)MIN(MAX(colon, 0), 30))));
        buf_putc(&say, 0);
        win_toast(w, say.p, 0);
        buf_free(&say);
    } else if (str_starts(url, S("mailto:")) || may_open(t, by, buf_str(&program), url))
        plat_open_url(to);
    buf_free(&program);
    free(to);
}
