#include "win32.h"
#include "drive.h"
#include "links.h"
#include "os.h"
#include "release.h"
#include <stdio.h>

enum { HOT_KEY = 1 };

/**
 * Return the virtual key of a key by its name.
 * @param k (const QuickKey*)
 * @return (UINT) 0 when the keyboard has no such key
 */
static UINT key_of(const QuickKey* k) {
    int f = 0;
    if (!strcmp(k->name, "space"))
        return VK_SPACE;
    if (k->name[1] && sscanf(k->name, "f%d", &f) == 1)
        return f >= 1 && f <= 24 ? (UINT)(VK_F1 + f - 1) : 0;
    SHORT code = VkKeyScanW((WCHAR)k->name[0]);
    return code == -1 ? 0 : (UINT)(code & 0xFF);
}

/**
 * Take a key from the system for the quick window, in place of the one before.
 * @param k (const QuickKey*) NULL for none
 * @return (bool) false when it is used for something else, or not on this keyboard
 */
bool plat_quick_key(const QuickKey* k) {
    HWND to = w32_owner();
    if (!to || drive_file)
        return true;
    UnregisterHotKey(to, HOT_KEY);
    if (!k)
        return true;
    UINT key  = key_of(k);
    UINT held = MOD_NOREPEAT | (k->ctrl ? MOD_CONTROL : 0) | (k->alt ? MOD_ALT : 0) |
                (k->shift ? MOD_SHIFT : 0) | (k->cmd ? MOD_WIN : 0);
    return key && RegisterHotKey(to, HOT_KEY, held, key);
}

/**
 * Listen for the key that the user has chosen.
 * @return (void)
 */
void w32_quick_begin(void) {
    QuickKey k;
    if (*app.prof.set.quick_key && !quick_key_read(str_c(app.prof.set.quick_key), &k))
        plat_quick_key(&k);
}

/**
 * Tell whether Windows has a use of its own for a combination.
 * @param k (KeyCombo)
 * @return (bool)
 */
bool plat_keys_taken(KeyCombo k) {
    static const KeyCombo always[] = {
        {KEY_TAB, KEY_ALT},    {KEY_TAB, KEY_ALT | KEY_SHIFT},  {KEY_ESC, KEY_ALT},
        {KEY_ESC, KEY_CTRL},   {KEY_ESC, KEY_CTRL | KEY_SHIFT}, {KEY_SPACE, KEY_ALT},
        {KEY_F1 + 3, KEY_ALT}, {KEY_DELETE, KEY_CTRL | KEY_ALT}};
    for (size_t i = 0; i < ARRAY_LEN(always); i++)
        if (always[i].key == k.key && always[i].mods == k.mods)
            return true;
    return k.mods & KEY_META;
}

/**
 * Do nothing: menus are made when they open, with the shortcuts of then.
 * @return (void)
 */
void plat_keys_changed(void) {}

/**
 * There is no menu bar to make again.
 * @return (void)
 */
void plat_language_changed(void) {}

typedef struct Listing {
    void (*each)(void* ud, Str id, Str name);
    void* ud;
    DWORD seen[128];
    size_t n;
} Listing;

/**
 * Pass on the program of a window that is on the taskbar, once for each process.
 * @param h (HWND)
 * @param lp (LPARAM) Listing*
 * @return (BOOL) TRUE to go on
 */
static BOOL CALLBACK list_window(HWND h, LPARAM lp) {
    Listing* l = (Listing*)lp;
    WCHAR path[1024];
    DWORD pid = 0, n = ARRAY_LEN(path);
    GetWindowThreadProcessId(h, &pid);
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || !GetWindowTextLengthW(h) ||
        pid == GetCurrentProcessId())
        return TRUE;
    for (size_t i = 0; i < l->n; i++)
        if (l->seen[i] == pid)
            return TRUE;
    HANDLE of = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (of && QueryFullProcessImageNameW(of, 0, path, &n)) {
        Buf file           = {0};
        const WCHAR* slash = wcsrchr(path, L'\\');
        w32_utf8(slash ? slash + 1 : path, -1, &file);
        Str id   = buf_str(&file);
        bool exe = id.n > 4 && str_ieq(str_sub(id, id.n - 4, id.n), S(".exe"));
        l->each(l->ud, id, str_sub(id, 0, id.n - (exe ? 4 : 0)));
        buf_free(&file);
        l->seen[l->n++] = pid;
    }
    if (of)
        CloseHandle(of);
    return l->n < ARRAY_LEN(l->seen);
}

/**
 * List the programs with windows that run now, but for this one.
 * @param each (void (*)(void* ud, Str id, Str name)) gets the name of the file and that without
 * .exe
 * @param ud (void*)
 * @return (void)
 */
void plat_programs(void (*each)(void* ud, Str id, Str name), void* ud) {
    if (w32_running && !drive_file)
        EnumWindows(list_window, (LPARAM) & (Listing){.each = each, .ud = ud});
}

/**
 * Tell whether links open in this browser by the settings of the system.
 * @return (int)
 */
int plat_default_browser(void) { return release_is_default(); }

/**
 * Open the settings of the system where the user makes this the default browser.
 * @return (void)
 */
void plat_default_browser_ask(void) { release_make_default(); }
