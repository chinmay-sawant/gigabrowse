#include "linux_app.h"
#include "os.h"
#include <stdatomic.h>
#include <stdio.h>

static _Atomic f64 ends_at;

/**
 * End a run that has not ended by itself.
 * @param arg (void*)
 * @return (void*)
 */
static void* watchdog(void* arg) {
    for (f64 left; (left = atomic_load(&ends_at) - now_ms()) > 0;)
        os_sleep(left);
    fprintf(stderr, "browser: the script took too long\n");
    _Exit(124);
}

/**
 * Call step every 4 ms; the process ends itself after some time.
 * @param step (void (*)(void))
 * @param seconds (int)
 * @return (void)
 */
void drv_start(void (*step)(void), int seconds) {
    drv_limit(seconds);
    app_script(step);
    os_thread(watchdog, NULL, 0);
}

/**
 * Have the process end after some time.
 * @param seconds (int)
 * @return (void)
 */
void drv_limit(int seconds) { atomic_store(&ends_at, now_ms() + 1000. * seconds); }

/**
 * Stop calling step, or go on with it.
 * @param rest (bool)
 * @return (void)
 */
void drv_rest(bool rest) {
    app_rest(rest);
    if (!rest && app_home()->b)
        net_nudge(browser_net(app_home()->b));
}

/**
 * Queue a mouse event.
 * @param w (Win*)
 * @param type (DrvMouse)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @param m (Mods)
 * @return (void)
 */
void drv_mouse(Win* w, DrvMouse type, f32 x, f32 y, int clicks, Mods m) {
    InEvent e = {.kind   = IN_SCRIPT,
                 .win    = drv_window_id(w),
                 .code   = (int)type,
                 .clicks = clicks,
                 .x      = x,
                 .y      = y,
                 .m      = m,
                 .script = true};
    in_push(e);
}

/**
 * Queue a key press and release, or the change of a modifier key. Scripts are written for Command:
 * here Control is meant, and Control with Alt for Control-Command.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @param m (Mods)
 * @param changed (bool)
 * @return (void)
 */
void drv_key(Win* w, int vk, const char* chars, Mods m, bool changed) {
    if (m.meta) {
        m.alt |= m.ctrl;
        m.ctrl = true;
        m.meta = false;
    }
    InEvent e = {.kind   = IN_KEY,
                 .win    = drv_window_id(w),
                 .code   = vk,
                 .m      = m,
                 .down   = !changed || m.ctrl,
                 .script = true,
                 .text   = str_dupz(str_c(chars))};
    snprintf(e.plain, sizeof e.plain, "%s", chars);
    in_push(e);
}

/**
 * Queue a command.
 * @param cmd (int)
 * @return (void)
 */
void drv_command(int cmd) { in_push((InEvent){.kind = IN_COMMAND, .code = cmd}); }

/**
 * Change the size of a window.
 * @param w (Win*)
 * @param width (f32)
 * @param height (f32)
 * @return (void)
 */
void drv_resize(Win* w, f32 width, f32 height) {
    in_push((InEvent){.kind   = IN_SIZE,
                      .win    = drv_window_id(w),
                      .x      = MAX(width, 420),
                      .y      = MAX(height, 240),
                      .dx     = w->dpr,
                      .script = true});
}

/**
 * Write a picture of the window, with the menu or dialog that is open.
 * @param w (Win*)
 * @param what (const char*)
 * @param file (const char*)
 * @return (void)
 */
void drv_shot(Win* w, const char* what, const char* file) { drive_compose(w, file); }

/**
 * Tell whether events have not arrived yet; pictures are done when drv_shot returns.
 * @return (bool)
 */
bool drv_busy(void) { return in_waiting(); }

/**
 * Tell that frames come by themselves, from the loop.
 * @return (bool)
 */
bool drv_unseen(void) { return false; }

/**
 * Press a button of the open dialog, or list them when text is empty, or fill its field.
 * @param w (Win*)
 * @param what (const char*) button or field
 * @param text (const char*)
 * @return (void)
 */
void drv_dialog(Win* w, const char* what, const char* text) {
    if (!ask_script_button(what, text))
        printf("%s: no dialog\n", what);
}

/**
 * Choose an item of the open menu, or list its items; it is closed then.
 * @param title (const char*) NULL to list them
 * @return (void)
 */
void drv_menu(const char* title) {
    if (!ask_script_menu(title))
        printf("%s: no menu\n", title ? "pick" : "unmenu");
}

/**
 * Say that there is no menu bar: the main menu is a button of the window.
 * @param w (Win*)
 * @param item (const char*)
 * @return (void)
 */
void drv_menubar(Win* w, const char* item) { printf("menubar: none on this system\n"); }

/**
 * Print what assistive technology would see, or act as it does.
 * @param w (Win*)
 * @param what (const char*) ax, axpress or axdo
 * @param arg (const char*)
 * @return (void)
 */
void drv_ax(Win* w, const char* what, const char* arg) { drive_ax(w, what, arg); }

/**
 * Bring the front window before those of other programs, where the desktop allows it.
 * @return (void)
 */
void drv_activate(void) {
    Win* w = app.wins.n ? app_front() : NULL;
    if (w)
        plat_window_raise(w);
}

/**
 * Return the number of a window, counted from 1.
 * @param w (Win*)
 * @return (long)
 */
long drv_window_id(Win* w) {
    PWin* p = w->plat;
    return p ? p->id : 0;
}
