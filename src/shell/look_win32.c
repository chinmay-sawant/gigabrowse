#include "win32.h"
#include <uxtheme.h>

static int chosen = THEME_AUTO;

/**
 * Read a number from the registry of the user.
 * @param key (const WCHAR*)
 * @param name (const WCHAR*)
 * @param other (DWORD) when there is none
 * @return (DWORD)
 */
static DWORD setting(const WCHAR* key, const WCHAR* name, DWORD other) {
    DWORD v = 0, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, NULL, &v, &n) ? other : v;
}

/**
 * Tell whether programs are to be dark.
 * @return (bool)
 */
static bool system_dark(void) {
    return !setting(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    L"AppsUseLightTheme", 1);
}

/**
 * Have the menus of the system follow our colors. Windows has no documented way; these two
 * functions have been at the same place since version 1903, and Explorer uses them.
 * @return (void)
 */
static void color_menus(void) {
    typedef int(WINAPI * SetMode)(int);
    typedef void(WINAPI * Flush)(void);

    enum { SET_MODE = 135, FLUSH = 136, ALLOW_DARK = 1, FORCE_DARK, FORCE_LIGHT };

    OSVERSIONINFOW v = {.dwOSVersionInfoSize = sizeof v};
    typedef LONG(WINAPI * Version)(OSVERSIONINFOW*);
    FARPROC f = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    Version version;
    memcpy(&version, &f, sizeof f);
    HMODULE m = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!version || version(&v) || v.dwBuildNumber < 18362 || !m)
        return;
    FARPROC a = GetProcAddress(m, MAKEINTRESOURCEA(SET_MODE)),
            b = GetProcAddress(m, MAKEINTRESOURCEA(FLUSH));
    SetMode set;
    Flush flush;
    memcpy(&set, &a, sizeof a);
    memcpy(&flush, &b, sizeof b);
    if (set && flush) {
        set(app.dark ? FORCE_DARK : FORCE_LIGHT);
        flush();
    }
}

/**
 * Make the frame of a window light or dark, as what is in it.
 * @param h (HWND)
 * @return (void)
 */
void w32_look_window(HWND h) {
    BOOL dark = app.dark;
    if (FAILED(DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark)))
        DwmSetWindowAttribute(h, 19, &dark, sizeof dark);
}

/**
 * Have a control be dark when we are.
 * @param h (HWND)
 * @return (bool) whether we are
 */
bool w32_dark_controls(HWND h) {
    SetWindowTheme(h, app.dark ? L"DarkMode_Explorer" : NULL, NULL);
    return app.dark;
}

/**
 * Have the App at work follow the settings of the system.
 * @return (void)
 */
static void follow(void) {
    BOOL moves = TRUE, reader = FALSE;
    HIGHCONTRASTW hc = {.cbSize = sizeof hc};
    DWORD accent     = setting(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFD77800);
    app.accent       = (Color){(f32)(accent & 255) / 255, (f32)(accent >> 8 & 255) / 255,
                               (f32)(accent >> 16 & 255) / 255, 1};
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &moves, 0);
    SystemParametersInfoW(SPI_GETSCREENREADER, 0, &reader, 0);
    app.reduce_motion = !moves;
    app.voiceover     = reader;
    app.more_contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) &&
                        hc.dwFlags & HCF_HIGHCONTRASTON;
    app.all_keys = true;
    bool dark    = chosen == THEME_AUTO ? system_dark() : chosen == THEME_DARK;
    if (dark != app.dark)
        app_set_dark(dark);
    for (size_t i = 0; i < app.wins.n; i++) {
        PWin* p = app.wins.p[i]->plat;
        if (p)
            w32_look_window(p->hwnd);
        win_dirty(app.wins.p[i], DIRTY_UI);
    }
}

/**
 * Read the settings of the system and follow them.
 * @return (void)
 */
void w32_look(void) {
    KEEP_APP;
    EACH_APP(a) {
        app_enter(a);
        follow();
    }
    app_enter(app_home());
    color_menus();
}

/**
 * Apply a THEME_ preference to the application.
 * @param pref (int)
 * @return (void)
 */
void plat_apply_theme(int pref) {
    chosen = pref;
    if (w32_running)
        w32_look();
    else if (pref != THEME_AUTO)
        app_set_dark(pref == THEME_DARK);
}
