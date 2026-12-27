#include "win32.h"

typedef struct Drop {
    IDropTarget as;
    ULONG refs;
    PWin* p;
    VEC(Str) paths;
    char* text;
} Drop;

/**
 * Free what is kept of the drag.
 * @param d (Drop*)
 * @return (void)
 */
static void forget(Drop* d) {
    for (size_t i = 0; i < d->paths.n; i++)
        free((char*)d->paths.p[i].p);
    d->paths.n = 0;
    free(d->text);
    d->text = NULL;
}

/**
 * IUnknown: answer for the interfaces it has.
 * @param t (IDropTarget*)
 * @param id (REFIID)
 * @param out (void**)
 * @return (HRESULT)
 */
static HRESULT drop_query(IDropTarget* t, REFIID id, void** out) {
    bool ok = IsEqualIID(id, &IID_IUnknown) || IsEqualIID(id, &IID_IDropTarget);
    *out    = ok ? t : NULL;
    if (ok)
        IDropTarget_AddRef(t);
    return ok ? S_OK : E_NOINTERFACE;
}

/**
 * IUnknown: count one more user.
 * @param t (IDropTarget*)
 * @return (ULONG)
 */
static ULONG drop_add(IDropTarget* t) { return ++((Drop*)t)->refs; }

/**
 * IUnknown: count one user less, and free it after the last.
 * @param t (IDropTarget*)
 * @return (ULONG)
 */
static ULONG drop_release(IDropTarget* t) {
    Drop* d = (Drop*)t;
    if (--d->refs)
        return d->refs;
    forget(d);
    vec_free(&d->paths);
    free(d);
    return 0;
}

/**
 * Get the data of a drag in one format.
 * @param from (IDataObject*)
 * @param format (UINT)
 * @param m (STGMEDIUM*) to be released
 * @return (bool)
 */
static bool data_in(IDataObject* from, UINT format, STGMEDIUM* m) {
    FORMATETC f = {(CLIPFORMAT)format, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return SUCCEEDED(IDataObject_GetData(from, &f, m));
}

/**
 * Read the names of the files that are dragged.
 * @param d (Drop*)
 * @param from (IDataObject*)
 * @return (void)
 */
static void read_files(Drop* d, IDataObject* from) {
    STGMEDIUM m;
    if (!data_in(from, CF_HDROP, &m))
        return;
    HDROP files = m.hGlobal;
    UINT n      = MIN(DragQueryFileW(files, 0xFFFFFFFF, NULL, 0), 1000);
    for (UINT i = 0; i < n; i++) {
        UINT len = DragQueryFileW(files, i, NULL, 0);
        WCHAR* s = xcalloc(len + 1, sizeof *s);
        Buf b    = {0};
        DragQueryFileW(files, i, s, len + 1);
        w32_utf8(s, (int)len, &b);
        for (size_t k = 0; k < b.n; k++)
            if (b.p[k] == '\\')
                b.p[k] = '/';
        if (b.n)
            vec_push(&d->paths, str_n(str_dupz(buf_str(&b)), b.n));
        buf_free(&b);
        free(s);
    }
    ReleaseStgMedium(&m);
}

/**
 * Read the address or the text that is dragged.
 * @param d (Drop*)
 * @param from (IDataObject*)
 * @return (void)
 */
static void read_text(Drop* d, IDataObject* from) {
    STGMEDIUM m;
    if (!data_in(from, RegisterClipboardFormatW(L"UniformResourceLocatorW"), &m) &&
        !data_in(from, CF_UNICODETEXT, &m))
        return;
    const WCHAR* s = GlobalLock(m.hGlobal);
    if (s) {
        Buf b    = {0};
        size_t n = MIN(GlobalSize(m.hGlobal) / sizeof *s, 8192);
        w32_utf8(s, (int)wcsnlen(s, n), &b);
        d->text = str_dupz(str_cut(buf_str(&b), 8192));
        buf_free(&b);
        GlobalUnlock(m.hGlobal);
    }
    ReleaseStgMedium(&m);
}

/**
 * Ask the window whether what is dragged may drop at a place.
 * @param d (Drop*)
 * @param at (POINTL) on the screen
 * @param effect (DWORD*) what the source allows; what would happen
 * @return (void)
 */
static void over(Drop* d, POINTL at, DWORD* effect) {
    POINT pt = {at.x, at.y};
    bool ok  = false;
    KEEP_APP;
    if (d->p && !app.in_page) {
        app_enter(d->p->w->owner);
        f32 k = d->p->w->dpr;
        ScreenToClient(d->p->hwnd, &pt);
        ok = win_drag_over(d->p->w, (f32)pt.x / k, (f32)pt.y / k, d->paths.p, (int)d->paths.n,
                           str_c(d->text ? d->text : ""), false);
    }
    *effect = ok ? *effect & DROPEFFECT_COPY ? DROPEFFECT_COPY : *effect & DROPEFFECT_LINK
                 : DROPEFFECT_NONE;
    plat_wake();
    w32_round();
}

/**
 * IDropTarget: a drag has entered the window.
 * @param t (IDropTarget*)
 * @param from (IDataObject*)
 * @param keys (DWORD)
 * @param at (POINTL)
 * @param effect (DWORD*)
 * @return (HRESULT)
 */
static HRESULT drop_enter(IDropTarget* t, IDataObject* from, DWORD keys, POINTL at, DWORD* effect) {
    Drop* d = (Drop*)t;
    forget(d);
    read_files(d, from);
    if (!d->paths.n)
        read_text(d, from);
    over(d, at, effect);
    return S_OK;
}

/**
 * IDropTarget: the drag has moved.
 * @param t (IDropTarget*)
 * @param keys (DWORD)
 * @param at (POINTL)
 * @param effect (DWORD*)
 * @return (HRESULT)
 */
static HRESULT drop_over(IDropTarget* t, DWORD keys, POINTL at, DWORD* effect) {
    over((Drop*)t, at, effect);
    return S_OK;
}

/**
 * IDropTarget: the drag has left the window.
 * @param t (IDropTarget*)
 * @return (HRESULT)
 */
static HRESULT drop_leave(IDropTarget* t) {
    Drop* d = (Drop*)t;
    KEEP_APP;
    if (d->p) {
        app_enter(d->p->w->owner);
        win_drag_over(d->p->w, 0, 0, NULL, 0, S(""), true);
    }
    forget(d);
    plat_wake();
    return S_OK;
}

/**
 * IDropTarget: drop what is dragged.
 * @param t (IDropTarget*)
 * @param from (IDataObject*)
 * @param keys (DWORD)
 * @param at (POINTL)
 * @param effect (DWORD*)
 * @return (HRESULT)
 */
static HRESULT drop_do(IDropTarget* t, IDataObject* from, DWORD keys, POINTL at, DWORD* effect) {
    Drop* d = (Drop*)t;
    over(d, at, effect);
    KEEP_APP;
    if (*effect != DROPEFFECT_NONE && d->p) {
        app_enter(d->p->w->owner);
        POINT pt = {at.x, at.y};
        f32 k    = d->p->w->dpr;
        ScreenToClient(d->p->hwnd, &pt);
        SetForegroundWindow(d->p->hwnd);
        win_drop(d->p->w, (f32)pt.x / k, (f32)pt.y / k, d->paths.p, (int)d->paths.n,
                 str_c(d->text ? d->text : ""));
    }
    forget(d);
    plat_wake();
    return S_OK;
}

/**
 * Let things be dropped on a window.
 * @param p (PWin*)
 * @return (void)
 */
void w32_drop_on(PWin* p) {
    static IDropTargetVtbl calls = {drop_query, drop_add,   drop_release, drop_enter,
                                    drop_over,  drop_leave, drop_do};
    Drop* d                      = xcalloc(1, sizeof *d);
    d->as.lpVtbl                 = &calls;
    d->refs                      = 1;
    d->p                         = p;
    p->drop                      = &d->as;
    RegisterDragDrop(p->hwnd, p->drop);
}

/**
 * Take no drops any more: the window closes.
 * @param p (PWin*)
 * @return (void)
 */
void w32_drop_off(PWin* p) {
    if (!p->drop)
        return;
    ((Drop*)p->drop)->p = NULL;
    RevokeDragDrop(p->hwnd);
    IDropTarget_Release(p->drop);
    p->drop = NULL;
}
