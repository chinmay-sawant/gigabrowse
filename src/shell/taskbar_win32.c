#include "win32.h"
#include "drive.h"
#include "os.h"
#include <initguid.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <stdio.h>
#define SHOWN_MS 250

static ITaskbarList3* bar;
static UINT ready;

/**
 * Append an entry to the menu: this program with an option.
 * @param to (IObjectCollection*)
 * @param title (const WCHAR*)
 * @param option (const WCHAR*)
 * @return (void)
 */
static void add_task(IObjectCollection* to, const WCHAR* title, const WCHAR* option) {
    WCHAR path[1024];
    IShellLinkW* link     = NULL;
    IPropertyStore* store = NULL;
    DWORD n               = GetModuleFileNameW(NULL, path, ARRAY_LEN(path));
    if (!n || n >= ARRAY_LEN(path) ||
        FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW,
                                (void**)&link)))
        return;
    IShellLinkW_SetPath(link, path);
    IShellLinkW_SetArguments(link, option);
    IShellLinkW_SetIconLocation(link, path, 0);
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPropertyStore, (void**)&store))) {
        PROPVARIANT v = {.vt = VT_LPWSTR, .pwszVal = (WCHAR*)title};
        IPropertyStore_SetValue(store, &PKEY_Title, &v);
        IPropertyStore_Commit(store);
        IPropertyStore_Release(store);
        IObjectCollection_AddObject(to, (IUnknown*)link);
    }
    IShellLinkW_Release(link);
}

/**
 * Give the button its menu. It names no site: what was visited is no business of the taskbar.
 * @return (void)
 */
static void make_menu(void) {
    ICustomDestinationList* list = NULL;
    IObjectCollection* tasks     = NULL;
    IObjectArray *gone = NULL, *all = NULL;
    UINT room;
    if (FAILED(CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC_SERVER,
                                &IID_ICustomDestinationList, (void**)&list)))
        return;
    if (SUCCEEDED(
            ICustomDestinationList_BeginList(list, &room, &IID_IObjectArray, (void**)&gone))) {
        if (SUCCEEDED(CoCreateInstance(&CLSID_EnumerableObjectCollection, NULL,
                                       CLSCTX_INPROC_SERVER, &IID_IObjectCollection,
                                       (void**)&tasks))) {
            add_task(tasks, L"New Window", L"--new-window");
            add_task(tasks, L"New Private Window", L"--private");
            if (SUCCEEDED(
                    IObjectCollection_QueryInterface(tasks, &IID_IObjectArray, (void**)&all))) {
                ICustomDestinationList_AddUserTasks(list, all);
                IObjectArray_Release(all);
            }
            IObjectCollection_Release(tasks);
        }
        ICustomDestinationList_CommitList(list);
        if (gone)
            IObjectArray_Release(gone);
    }
    ICustomDestinationList_Release(list);
}

/**
 * Meet the taskbar. Only the browser with the usual profile has the menu, since what the menu
 * starts has that profile.
 * @return (void)
 */
void w32_taskbar_begin(void) {
    char* usual = profile_default_dir();
    if (!drive_file && usual && app.prof.dir && !strcmp(usual, app.prof.dir))
        make_menu();
    free(usual);
    ready = RegisterWindowMessageW(L"TaskbarButtonCreated");
}

/**
 * Take the message that a window has its button, also when the taskbar was started anew.
 * @param msg (UINT)
 * @return (bool) whether it was that one
 */
bool w32_taskbar_message(UINT msg) {
    if (!ready || msg != ready)
        return false;
    if (!bar &&
        SUCCEEDED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_ITaskbarList3, (void**)&bar)) &&
        FAILED(ITaskbarList3_HrInit(bar))) {
        ITaskbarList3_Release(bar);
        bar = NULL;
    }
    return true;
}

/**
 * Show on the buttons of all windows how far the downloads are.
 * @return (void)
 */
void w32_taskbar_round(void) {
    static f64 due;
    static int shown;
    f64 now = now_ms();
    if (!bar || now < due)
        return;
    due     = now + SHOWN_MS;
    i64 got = 0, total = 0;
    bool any = false, known = true;
    EACH_APP(a) {
        for (size_t i = 0; i < a->prof.dls.n; i++) {
            const Download* d = a->prof.dls.p[i];
            if (d->state != DL_ACTIVE)
                continue;
            any = true;
            known &= d->total > 0;
            got += d->got;
            total += d->total;
        }
    }
    int now_at = !any ? 0 : !known || total <= 0 ? -1 : (int)CLAMP(got * 1000 / total, 1, 1000);
    if (now_at == shown)
        return;
    shown = now_at;
    EACH_APP(a) {
        for (size_t i = 0; i < a->wins.n; i++) {
            const PWin* p = a->wins.p[i]->plat;
            if (!p)
                continue;
            ITaskbarList3_SetProgressState(bar, p->hwnd,
                                           !shown      ? TBPF_NOPROGRESS
                                           : shown < 0 ? TBPF_INDETERMINATE
                                                       : TBPF_NORMAL);
            if (shown > 0)
                ITaskbarList3_SetProgressValue(bar, p->hwnd, (ULONGLONG)shown, 1000);
        }
    }
}

/**
 * Leave the taskbar.
 * @return (void)
 */
void w32_taskbar_end(void) {
    if (bar)
        ITaskbarList3_Release(bar);
    bar = NULL;
}
