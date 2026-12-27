#include "drive.h"
#include "keydown.h"
#include "os.h"
#include "win32.h"
#include <stdatomic.h>
#include <stdio.h>

typedef enum { EV_MOUSE, EV_KEY, EV_MODIFIER, EV_COMMAND } EventKind;

typedef struct Event {
    EventKind kind;
    Win* w;
    int code, clicks;
    f32 x, y;
    Mods m;
    char text[16];
} Event;

struct W32Script w32_script;
static VEC(Event) events;
static _Atomic f64 ends_at;
static f64 step_at;
static HWND dialog;
static HMENU menu;
static int picked;

/**
 * Remember the menu that is open.
 * @param m (HMENU) NULL when it is closed
 * @return (int) what a script has picked in it
 */
int w32_script_menu(HMENU m) {
    int r  = m ? 0 : picked;
    menu   = m;
    picked = 0;
    return r;
}

/**
 * Remember the dialog that is open.
 * @param h (HWND) NULL when it is closed
 * @return (void)
 */
void w32_script_dialog(HWND h) { dialog = h; }

/**
 * Tell whether a window is still open.
 * @param w (const Win*)
 * @return (bool)
 */
static bool alive(const Win* w) {
    EACH_APP(a) {
        for (size_t i = 0; i < a->wins.n; i++)
            if (a->wins.p[i] == w)
                return w->plat != NULL;
    }
    return false;
}

/**
 * Return the virtual key of Windows for a key of ours, and its scan code for a message.
 * @param vk (int)
 * @param lp (LPARAM*)
 * @return (WPARAM)
 */
static WPARAM native_key(int vk, LPARAM* lp) {
    for (UINT scan = 1; scan < 0x80; scan++)
        for (UINT far_key = 0; far_key < 2; far_key++)
            if (keys_from_scan((int)scan, far_key) == vk) {
                *lp = 1 | (LPARAM)(scan << 16 | far_key << 24);
                return MapVirtualKeyW(scan | (far_key ? 0xE000 : 0), MAPVK_VSC_TO_VK_EX);
            }
    *lp = 1;
    return 0;
}

/**
 * Send a mouse event to its window.
 * @param e (const Event*)
 * @return (void)
 */
static void send_mouse(const Event* e) {
    static const UINT messages[] = {
        [DRV_DOWN] = WM_LBUTTONDOWN,   [DRV_UP] = WM_LBUTTONUP,   [DRV_RIGHT_DOWN] = WM_RBUTTONDOWN,
        [DRV_RIGHT_UP] = WM_RBUTTONUP, [DRV_MOVE] = WM_MOUSEMOVE, [DRV_DRAG] = WM_MOUSEMOVE};
    PWin* p    = e->w->plat;
    p->click.n = e->clicks;
    SendMessageW(p->hwnd, messages[e->code], 0,
                 MAKELPARAM((int)(e->x * e->w->dpr), (int)(e->y * e->w->dpr)));
}

/**
 * Do what one event of the script asks for.
 * @param e (const Event*)
 * @return (void)
 */
static void handle(const Event* e) {
    if (e->kind == EV_COMMAND) {
        app_enter(app_ahead());
        win_command(app.wins.n ? app_front() : NULL, e->code);
        return;
    }
    if (!alive(e->w))
        return;
    LPARAM lp;
    HWND h          = ((PWin*)e->w->plat)->hwnd;
    w32_script.now  = true;
    w32_script.m    = e->m;
    w32_script.text = e->text;
    if (e->kind == EV_MOUSE)
        send_mouse(e);
    else {
        WPARAM key = native_key(e->code, &lp);
        bool alt   = e->m.alt && !e->m.ctrl;
        if (e->kind == EV_KEY || e->m.ctrl)
            SendMessageW(h, alt ? WM_SYSKEYDOWN : WM_KEYDOWN, key, lp);
        if (alive(e->w) && (e->kind == EV_KEY || !e->m.ctrl))
            SendMessageW(h, alt ? WM_SYSKEYUP : WM_KEYUP, key, lp | (LPARAM)0xC0000000);
    }
    w32_script.now = false;
}

/**
 * Take the next step of the script and handle its next event, in the loops of the system too.
 * @return (void)
 */
void w32_script_run(void) {
    static bool stepping;
    if (w32_script.step && !w32_script.resting && !stepping && now_ms() >= step_at) {
        stepping = true;
        step_at  = now_ms() + 4;
        w32_script.step();
        stepping = false;
    }
    if (!events.n || w32_script.now)
        return;
    Event e = events.p[0];
    memmove(events.p, events.p + 1, --events.n * sizeof e);
    handle(&e);
    plat_wake();
}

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
    w32_script.step = step;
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
    w32_script.resting = rest;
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
    vec_push(&events, (Event){EV_MOUSE, w, (int)type, clicks, x, y, m, ""});
}

/**
 * Queue a key press and release, or the change of a modifier key. Scripts are written for Command,
 * which is Control here, and Control with Alt for Control-Command.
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
    Event e = {changed ? EV_MODIFIER : EV_KEY, w, vk, 0, 0, 0, m, ""};
    snprintf(e.text, sizeof e.text, "%s", chars);
    vec_push(&events, e);
}

/**
 * Queue a command.
 * @param cmd (int)
 * @return (void)
 */
void drv_command(int cmd) { vec_push(&events, (Event){.kind = EV_COMMAND, .code = cmd}); }

/**
 * Give the inside of a window a size.
 * @param w (Win*)
 * @param width (f32)
 * @param height (f32)
 * @return (void)
 */
void drv_resize(Win* w, f32 width, f32 height) {
    PWin* p = w->plat;
    RECT out, in;
    GetWindowRect(p->hwnd, &out);
    GetClientRect(p->hwnd, &in);
    SetWindowPos(p->hwnd, NULL, 0, 0, (int)(width * w->dpr) + (out.right - out.left) - in.right,
                 (int)(height * w->dpr) + (out.bottom - out.top) - in.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/**
 * Write what the screen shows where a window is, with menus and dialogs over it.
 * @param p (PWin*)
 * @param file (const char*)
 * @return (void)
 */
static void screen_shot(PWin* p, const char* file) {
    Surface* s = surface_new(p->view.w, p->view.h);
    POINT at   = {0, 0};
    Buf png    = {0};
    HDC from = GetDC(NULL), to = CreateCompatibleDC(from);
    HBITMAP bmp     = CreateCompatibleBitmap(from, p->view.w, p->view.h);
    BITMAPINFO info = {.bmiHeader = {.biSize     = sizeof info.bmiHeader,
                                     .biWidth    = p->view.w,
                                     .biHeight   = -p->view.h,
                                     .biPlanes   = 1,
                                     .biBitCount = 32}};
    ClientToScreen(p->hwnd, &at);
    HGDIOBJ old = SelectObject(to, bmp);
    BitBlt(to, 0, 0, p->view.w, p->view.h, from, at.x, at.y, SRCCOPY);
    SelectObject(to, old);
    if (s && s->stride == s->w && GetDIBits(to, bmp, 0, (UINT)s->h, s->px, &info, DIB_RGB_COLORS)) {
        for (int i = 0; i < s->w * s->h; i++)
            s->px[i] |= 0xFF000000;
        if (png_encode(s, &png))
            file_write(file, buf_str(&png));
    }
    DeleteObject(bmp);
    DeleteDC(to);
    ReleaseDC(NULL, from);
    buf_free(&png);
    if (s)
        surface_free(s);
}

/**
 * Write a picture: of the window as the screen has it, or as we have drawn it if it is hidden.
 * @param w (Win*)
 * @param what (const char*)
 * @param file (const char*)
 * @return (void)
 */
void drv_shot(Win* w, const char* what, const char* file) {
    PWin* p = w->plat;
    if (IsWindowVisible(p->hwnd))
        screen_shot(p, file);
    else
        drive_compose(w, file);
}

/**
 * Tell whether events have not arrived yet; pictures are done when drv_shot returns.
 * @return (bool)
 */
bool drv_busy(void) { return events.n > 0; }

/**
 * Tell that frames come by themselves.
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
    bool fill   = !strcmp(what, "field");
    WCHAR* want = w32_wide(str_c(text));
    if (!dialog)
        printf("%s: no dialog\n", what);
    for (HWND c = dialog ? GetWindow(dialog, GW_CHILD) : NULL; c; c = GetWindow(c, GW_HWNDNEXT)) {
        WCHAR cls[32], label[200];
        GetClassNameW(c, cls, ARRAY_LEN(cls));
        GetWindowTextW(c, label, ARRAY_LEN(label));
        if (fill && !_wcsicmp(cls, L"Edit") && !(GetWindowLongW(c, GWL_STYLE) & ES_READONLY))
            SetWindowTextW(c, want);
        if (fill || _wcsicmp(cls, L"Button"))
            continue;
        if (!*text) {
            Buf b = {0};
            w32_utf8(label, -1, &b);
            printf("  button " STR_FMT "\n", STR_ARG(buf_str(&b)));
            buf_free(&b);
        } else if (!wcscmp(label, want)) {
            PostMessageW(c, BM_CLICK, 0, 0);
            break;
        }
    }
    free(want);
}

/**
 * Choose an item of the open menu, or list its items; it is closed then.
 * @param title (const char*) NULL to list them
 * @return (void)
 */
void drv_menu(const char* title) {
    if (!menu) {
        printf("%s: no menu\n", title ? "pick" : "unmenu");
        return;
    }
    for (int i = 0; i < GetMenuItemCount(menu); i++) {
        WCHAR label[200];
        Buf b    = {0};
        UINT how = GetMenuState(menu, (UINT)i, MF_BYPOSITION);
        int n    = GetMenuStringW(menu, (UINT)i, label, ARRAY_LEN(label), MF_BYPOSITION);
        w32_utf8(label, n, &b);
        Str t         = buf_str(&b);
        ptrdiff_t tab = str_find(t, S("\t"));
        if (!title)
            printf("  item " STR_FMT "%s\n", STR_ARG(n ? t : S("--")),
                   n && !(how & MF_GRAYED) ? "" : " (off)");
        else if (n && !(how & MF_GRAYED) &&
                 str_eq(tab < 0 ? t : str_sub(t, 0, (size_t)tab), str_c(title)))
            picked = (int)GetMenuItemID(menu, i);
        buf_free(&b);
    }
    EndMenu();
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
 * Bring the window in front to the front of all programs.
 * @return (void)
 */
void drv_activate(void) {
    PWin* p = w32_front();
    if (p)
        SetForegroundWindow(p->hwnd);
}

/**
 * Return the handle of a window as a number.
 * @param w (Win*)
 * @return (long)
 */
long drv_window_id(Win* w) {
    PWin* p = w->plat;
    return p ? (long)(intptr_t)p->hwnd : 0;
}
