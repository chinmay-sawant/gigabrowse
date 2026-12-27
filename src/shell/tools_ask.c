#include "dev.h"
#include "words.h"

/**
 * Tell the user why nothing in a page moves, and what helps.
 * @param t (Tab*)
 * @return (void)
 */
void dev_say_stopped(Tab* t) {
    Buf b = {0};
    buf_printf(&b, tr("This page waits for a developer tool. %s cuts the tool off"),
               command_keys(CMD_STOP));
    buf_putc(&b, 0);
    if (t->win)
        win_toast(t->win, b.p, 0);
    buf_free(&b);
}

/**
 * Tell the user that another program can look into pages now.
 * @return (void)
 */
void dev_say_connected(void) {
    if (app_home()->front)
        win_toast(app_home()->front, "A developer tool has connected to this browser", 0);
}

/**
 * Ask the user whether other programs may connect, or whether to stop that.
 * @param w (Win*)
 * @return (void)
 */
void dev_offer(Win* w) {
    Buf a = {0};
    if (dev_address(&a)) {
        if (plat_dialog(w, 1, "Stop letting other programs inspect pages?",
                        S("Programs that are connected now are cut off."), S(""), NULL, NULL)) {
            dev_serve_stop();
        }
    } else if (plat_dialog(
                   w, 1, "Let other programs inspect and control pages?",
                   S("Until you quit, a program on this computer that knows the address can read "
                     "and "
                     "change every page that is open, with your sign-ins, except in private "
                     "windows and locked spaces. The address is copied: give it to nothing but "
                     "the tool you want to use."),
                   S(""), NULL, NULL)) {
        if (dev_serve(0) && dev_address(&a)) {
            plat_clip_write(buf_str(&a));
            win_toast(w, "Address copied", 0);
        } else
            win_toast(w, "The port for developer tools could not be opened", 0);
    }
    buf_free(&a);
}
