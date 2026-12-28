#include "win32.h"

#define PIP_CLASS L"GigaBrowsePip"
#define EDGE 16.0
#define SNAP 90.0
#define TOOL_TIMER 1

static struct {
    HWND hwnd;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old_bitmap;
    void* bits;
    int bw, bh;
    int fade_ticks;
    POINT grab;
    bool dragging, moved, was_drag;
    f32 ratio;
} win;

/**
 * Return the scale of a screen: device pixels per logical point, over 96.
 * @param hwnd (HWND) may be NULL for the primary screen
 * @return (f32)
 */
static f32 scale_of(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : GetDpiForSystem();
    if (!dpi)
        dpi = GetDpiForSystem();
    return dpi ? (f32)dpi / 96.0f : 1.0f;
}

/**
 * Return the non-client border width and height of the small window in device pixels.
 * @param hwnd (HWND) may be NULL for the primary screen
 * @param dw (int*)
 * @param dh (int*)
 * @return (void)
 */
static void frame_pad(HWND hwnd, int* dw, int* dh) {
    const f32 k = scale_of(hwnd);
    RECT pad    = {0, 0, 0, 0};
    AdjustWindowRectExForDpi(&pad, WS_POPUP | WS_THICKFRAME, FALSE,
                             WS_EX_TOPMOST | WS_EX_TOOLWINDOW, (UINT)(k * 96));
    *dw = pad.right - pad.left;
    *dh = pad.bottom - pad.top;
}

/**
 * Keep the fade timer running for a few seconds after pointer activity so controls can fade out.
 * @return (void)
 */
static void wake_fade(void) {
    if (!win.hwnd)
        return;
    if (!win.fade_ticks)
        SetTimer(win.hwnd, TOOL_TIMER, 250, NULL);
    win.fade_ticks = 16;
}

/**
 * Return the work area of the screen a window is on, in device pixels.
 * @param hwnd (HWND) may be NULL for the primary screen
 * @return (RECT)
 */
static RECT work_of(HWND hwnd) {
    RECT work = {0};
    if (!hwnd) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        return work;
    }
    MONITORINFO mi = {.cbSize = sizeof mi};
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO*)&mi))
        return mi.rcWork;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    return work;
}

/**
 * Return the size of the small window for a picture, so that all of it is on the screen.
 * @param hwnd (HWND) may be NULL for the primary screen
 * @param w (f32) wanted, in logical points
 * @param ratio (f32) width by height
 * @return (Rect) in logical points
 */
static Rect fitted(HWND hwnd, f32 w, f32 ratio) {
    const RECT all = work_of(hwnd);
    const f32 k    = scale_of(hwnd);
    return pip_fit(
        w, ratio,
        (Rect){0, 0, (all.right - all.left) / k - 2 * EDGE, (all.bottom - all.top) / k - 2 * EDGE});
}

/**
 * Tell the shared code where the window is.
 * @return (void)
 */
static void placed(void) {
    if (!win.hwnd)
        return;
    RECT c;
    POINT at = {0, 0};
    if (!GetClientRect(win.hwnd, &c) || !ClientToScreen(win.hwnd, &at))
        return;
    const f32 k = scale_of(win.hwnd);
    pip_placed((Rect){at.x / k, at.y / k, (f32)c.right / k, (f32)c.bottom / k});
}

/**
 * Bring the window into the corner that it was dropped near, and in any case onto the screen.
 * @return (void)
 */
static void snap(void) {
    if (!win.hwnd)
        return;
    const RECT all = work_of(win.hwnd);
    const f32 k    = scale_of(win.hwnd);
    RECT c, frame;
    POINT at = {0, 0};
    if (!GetClientRect(win.hwnd, &c) || !ClientToScreen(win.hwnd, &at) ||
        !GetWindowRect(win.hwnd, &frame))
        return;
    f32 x = (f32)at.x / k, y = (f32)at.y / k;
    const f32 w = (f32)c.right / k, h = (f32)c.bottom / k;
    const f32 left = (f32)all.left / k + EDGE, low = (f32)all.top / k + EDGE,
              right = (f32)all.right / k - w - EDGE, high = (f32)all.bottom / k - h - EDGE;
    const bool nx = fabs(x - left) < SNAP || fabs(x - right) < SNAP;
    const bool ny = fabs(y - low) < SNAP || fabs(y - high) < SNAP;
    if (nx && ny) {
        x = fabs(x - left) < fabs(x - right) ? left : right;
        y = fabs(y - low) < fabs(y - high) ? low : high;
    }
    x            = CLAMP(x, left - EDGE, right + EDGE);
    y            = CLAMP(y, low - EDGE, high + EDGE);
    const int dx = (int)(x * k) - at.x, dy = (int)(y * k) - at.y;
    if (dx || dy)
        SetWindowPos(win.hwnd, NULL, frame.left + dx, frame.top + dy, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/**
 * Free the picture of the small window in memory.
 * @return (void)
 */
static void bits_free(void) {
    if (win.dc && win.old_bitmap)
        SelectObject(win.dc, win.old_bitmap);
    if (win.dc)
        DeleteDC(win.dc);
    if (win.bitmap)
        DeleteObject(win.bitmap);
    win.dc         = NULL;
    win.bitmap     = NULL;
    win.old_bitmap = NULL;
    win.bits       = NULL;
    win.bw = win.bh = 0;
}

/**
 * Make the picture of the small window anew in another size.
 * @param w (int) device pixels
 * @param h (int) device pixels
 * @return (void)
 */
static void bits_size(int w, int h) {
    bits_free();
    if (w < 1 || h < 1)
        return;
    BITMAPINFO info = {.bmiHeader = {.biSize        = sizeof info.bmiHeader,
                                     .biWidth       = w,
                                     .biHeight      = -h,
                                     .biPlanes      = 1,
                                     .biBitCount    = 32,
                                     .biCompression = BI_RGB}};
    win.dc = CreateCompatibleDC(NULL);
    win.bitmap =
        win.dc ? CreateDIBSection(win.dc, &info, DIB_RGB_COLORS, &win.bits, NULL, 0) : NULL;
    if (!win.dc || !win.bitmap || !win.bits) {
        bits_free();
        return;
    }
    win.old_bitmap = SelectObject(win.dc, win.bitmap);
    win.bw         = w;
    win.bh         = h;
}

/**
 * Paint the video and what lies over it into a part of the window.
 * @param dc (HDC)
 * @param part (const RECT*)
 * @return (void)
 */
static void paint_into(HDC dc, const RECT* part) {
    if (!win.hwnd)
        return;
    RECT c;
    if (!GetClientRect(win.hwnd, &c) || c.right < 1 || c.bottom < 1)
        return;
    if (win.bw != c.right || win.bh != c.bottom)
        bits_size(c.right, c.bottom);
    if (!win.bits)
        return;
    Surface s = {.px = win.bits, .w = win.bw, .h = win.bh, .stride = win.bw};
    if (!pip_picture(&s, scale_of(win.hwnd)))
        PatBlt(win.dc, 0, 0, win.bw, win.bh, BLACKNESS);
    BitBlt(dc, part->left, part->top, part->right - part->left, part->bottom - part->top, win.dc,
           part->left, part->top, SRCCOPY);
}

/**
 * Take what the pointer does on the small window.
 * @param hwnd (HWND)
 * @param msg (UINT)
 * @param wp (WPARAM)
 * @param lp (LPARAM)
 * @return (bool) false: not a mouse message
 */
static bool mouse_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track = {.cbSize = sizeof track, .dwFlags = TME_LEAVE, .hwndTrack = hwnd};
        TrackMouseEvent(&track);
        const f32 k = scale_of(hwnd);
        const f32 x = (f32)GET_X_LPARAM(lp) / k, y = (f32)GET_Y_LPARAM(lp) / k;
        if (win.dragging && (wp & MK_LBUTTON)) {
            POINT at;
            RECT frame;
            if (GetCursorPos(&at) && GetWindowRect(hwnd, &frame)) {
                const int nx = at.x - win.grab.x, ny = at.y - win.grab.y;
                if (nx != frame.left || ny != frame.top) {
                    win.moved = true;
                    SetWindowPos(hwnd, NULL, nx, ny, 0, 0,
                                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
        } else if (wp & MK_LBUTTON)
            pip_mouse(PIP_DRAG, x, y);
        else
            pip_mouse(PIP_MOVE, x, y);
        return true;
    }
    case WM_MOUSELEAVE:
        pip_mouse(PIP_LEAVE, 0, 0);
        return true;
    case WM_LBUTTONDOWN: {
        SetCapture(hwnd);
        const f32 k = scale_of(hwnd);
        RECT frame;
        POINT cur;
        if (GetWindowRect(hwnd, &frame) && GetCursorPos(&cur))
            win.grab = (POINT){cur.x - frame.left, cur.y - frame.top};
        win.moved    = false;
        win.dragging = !pip_mouse(PIP_DOWN, (f32)GET_X_LPARAM(lp) / k, (f32)GET_Y_LPARAM(lp) / k);
        win.was_drag = win.dragging;
        return true;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd)
            ReleaseCapture();
        const f32 k = scale_of(hwnd);
        if (win.dragging && win.moved)
            snap();
        win.dragging = false;
        pip_mouse(PIP_UP, (f32)GET_X_LPARAM(lp) / k, (f32)GET_Y_LPARAM(lp) / k);
        return true;
    }
    case WM_LBUTTONDBLCLK:
        if (win.was_drag) {
            win.was_drag = false;
            pip_press(PIP_BACK);
        }
        return true;
    default:
        return false;
    }
}

/**
 * Keep the client area in the picture's proportions while the user resizes the small window.
 * @param hwnd (HWND)
 * @param wp (WPARAM) WMSZ_* edge
 * @param r (RECT*) outer window rect to adjust
 * @return (void)
 */
static void keep_aspect(HWND hwnd, WPARAM wp, RECT* r) {
    if (!(win.ratio > .05f && win.ratio < 20))
        return;
    int dw = 0, dh = 0;
    frame_pad(hwnd, &dw, &dh);
    const int cw = MAX((r->right - r->left) - dw, 1);
    const int ch = MAX((r->bottom - r->top) - dh, 1);
    if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) {
        const int nw = MAX((int)(ch * win.ratio), 1) + dw;
        if (wp == WMSZ_TOP)
            r->left = r->right - nw;
        else
            r->right = r->left + nw;
    } else {
        const int nh = MAX((int)(cw / win.ratio), 1) + dh;
        if (wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT)
            r->top = r->bottom - nh;
        else
            r->bottom = r->top + nh;
    }
}

/**
 * Handle the messages of the small window.
 * @param hwnd (HWND)
 * @param msg (UINT)
 * @param wp (WPARAM)
 * @param lp (LPARAM)
 * @return (LRESULT)
 */
static LRESULT CALLBACK on_pip(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint_into(dc, &ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
    case WM_MOVE:
        placed();
        return 0;
    case WM_DPICHANGED: {
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        placed();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const f32 k = scale_of(hwnd);
        int dw = 0, dh = 0;
        frame_pad(hwnd, &dw, &dh);
        MINMAXINFO* info     = (MINMAXINFO*)lp;
        info->ptMinTrackSize = (POINT){(LONG)(180 * k) + dw,
                                       (LONG)(180 / MAX(win.ratio, .05f) * k) + dh};
        return 0;
    }
    case WM_SIZING:
        keep_aspect(hwnd, wp, (RECT*)lp);
        return TRUE;
    case WM_CAPTURECHANGED:
        if ((HWND)lp != hwnd && win.dragging) {
            win.dragging = false;
            win.moved    = false;
            pip_mouse(PIP_UP, 0, 0);
        }
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        mouse_message(hwnd, msg, wp, lp);
        return 0;
    case WM_TIMER:
        InvalidateRect(hwnd, NULL, FALSE);
        if (win.fade_ticks > 0 && !--win.fade_ticks)
            KillTimer(hwnd, TOOL_TIMER);
        return 0;
    case WM_CLOSE:
        pip_press(PIP_CLOSE);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TOOL_TIMER);
        win.fade_ticks = 0;
        win.hwnd       = NULL;
        bits_free();
        win.dragging = win.moved = win.was_drag = false;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/**
 * Open the small window; it is not shown when a script drives the browser out of sight.
 * @param r (Rect) its size, and its place on the screen if at_place
 * @param at_place (bool)
 * @return (void)
 */
void plat_pip_open(Rect r, bool at_place) {
    if (win.hwnd)
        return;
    static bool registered;
    if (!registered) {
        HINSTANCE us    = GetModuleHandleW(NULL);
        WNDCLASSEXW cls = {.cbSize        = sizeof cls,
                           .style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS,
                           .lpfnWndProc   = on_pip,
                           .hInstance     = us,
                           .hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
                           .hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH),
                           .lpszClassName = PIP_CLASS};
        registered      = RegisterClassExW(&cls) != 0;
        if (!registered)
            return;
    }
    PWin* front    = w32_front();
    HWND on        = front ? front->hwnd : NULL;
    const f32 k    = scale_of(on);
    const Rect fit = fitted(on, r.w, r.w / MAX(r.h, 1));
    win.ratio      = fit.w / MAX(fit.h, 1);
    RECT want      = {0, 0, (LONG)(fit.w * k), (LONG)(fit.h * k)};
    AdjustWindowRectExForDpi(&want, WS_POPUP | WS_THICKFRAME, FALSE,
                             WS_EX_TOPMOST | WS_EX_TOOLWINDOW, (UINT)(k * 96));
    const RECT all = work_of(on);
    const int edge = (int)(EDGE * k);
    const int x =
        at_place ? (int)(r.x * k) + want.left : all.right - (int)(fit.w * k) - edge + want.left;
    const int y = at_place ? (int)(r.y * k) + want.top : all.top + edge + want.top;
    win.hwnd    = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, PIP_CLASS, L"",
                                  WS_POPUP | WS_THICKFRAME, x, y, want.right - want.left,
                                  want.bottom - want.top, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!win.hwnd)
        return;
    wake_fade();
    if (!drive_asks())
        ShowWindow(win.hwnd, SW_SHOWNOACTIVATE);
    placed();
}

/**
 * Give the window the proportions of the picture, which it keeps when it is resized.
 * @param ratio (f32) width by height
 * @return (void)
 */
void plat_pip_shape(f32 ratio) {
    if (!win.hwnd || !(ratio > .05f && ratio < 20))
        return;
    win.ratio = ratio;
    RECT c, frame;
    if (!GetClientRect(win.hwnd, &c) || !GetWindowRect(win.hwnd, &frame))
        return;
    const f32 k     = scale_of(win.hwnd);
    const Rect size = fitted(win.hwnd, (f32)c.right / k, ratio);
    const int dw = (frame.right - frame.left) - c.right, dh = (frame.bottom - frame.top) - c.bottom;
    SetWindowPos(win.hwnd, NULL, 0, 0, (int)(size.w * k) + dw, (int)(size.h * k) + dh,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    snap();
}

/**
 * Show a picture. The shared code keeps the frame and paints it over the buttons.
 * @param f (const struct MediaFrame*) stays alive until the next one is shown
 * @return (void)
 */
void plat_pip_frame(const struct MediaFrame* f) {
    (void)f;
    if (win.hwnd)
        InvalidateRect(win.hwnd, NULL, FALSE);
}

/**
 * What lies over the picture has changed.
 * @return (void)
 */
void plat_pip_dirty(void) {
    if (!win.hwnd)
        return;
    wake_fade();
    InvalidateRect(win.hwnd, NULL, FALSE);
}

/**
 * Close the small window.
 * @return (void)
 */
void plat_pip_close(void) {
    if (!win.hwnd)
        return;
    DestroyWindow(win.hwnd);
}
