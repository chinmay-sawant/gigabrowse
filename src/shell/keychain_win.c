#include "vault.h"
#include "os.h"
#include "win32.h"
#include <asyncinfo.h>
#include <dpapi.h>
#include <stdio.h>
#include <wincred.h>
#include <windows.security.credentials.ui.h>
#include <wtsapi32.h>

#define FILE_NAME "Passwords"

typedef __x_ABI_CWindows_CSecurity_CCredentials_CUI_CIUserConsentVerifierStatics Hello;
typedef __FIAsyncOperation_1_UserConsentVerifierAvailability HelloState;

typedef struct HelloWindow {
    const struct HelloWindowVtbl {
        HRESULT(WINAPI* QueryInterface)(struct HelloWindow*, REFIID, void**);
        ULONG(WINAPI* AddRef)(struct HelloWindow*);
        ULONG(WINAPI* Release)(struct HelloWindow*);
        void* inspectable[3];
        HRESULT(WINAPI* Ask)(struct HelloWindow*, HWND, HSTRING, REFIID, void**);
    }* v;
} HelloWindow;

static const GUID iid_hello        = {0xaf4f3f91,
                                      0x564c,
                                      0x4ddc,
                                      {0xb8, 0xb5, 0x97, 0x34, 0x47, 0x62, 0x7c, 0x65}},
                  iid_hello_window = {0x39e050c3,
                                      0x4e74,
                                      0x441a,
                                      {0x8d, 0xc0, 0xb8, 0x11, 0x04, 0xdf, 0x94, 0x9c}},
                  iid_hello_answer = {0xfd596ffd,
                                      0x2318,
                                      0x558f,
                                      {0x9d, 0xbe, 0xd2, 0x1d, 0xf4, 0x37, 0x64, 0xa5}},
                  iid_async_info   = {
                      0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

SecretStandIn secret_stand_in = {.owner = true};
static bool live;
static char* other;
static void (*on_lock)(void);

/**
 * Have secrets go to the files of the user from now on. Only for real runs of the browser.
 * @return (void)
 */
void secrets_go_live(void) { live = true; }

/**
 * Tell whether secrets are those of the user, not a script's.
 * @return (bool)
 */
bool secrets_live(void) { return live; }

/**
 * Tell whether secret_owner proves that the owner is there.
 * @return (bool)
 */
bool secret_proves(void) { return true; }

/**
 * Append the path of the file of a secret.
 * @param name (const char*) the folder of the profile
 * @param out (Buf*) NUL-terminated
 * @return (void)
 */
static void file_of(const char* name, Buf* out) {
    static const char* const files[SECRET__N] = {FILE_NAME, "Cards", "Passkeys", "Sync Key",
                                                 "Lock Key"};
    if (other)
        buf_printf(out, "%s.%s", other, name);
    else {
        const char* dir;
        const SecretKind kind = secret_kind(name, &dir);
        buf_printf(out, "%s/%s", dir, files[kind]);
    }
    buf_putc(out, 0);
}

/**
 * Read a secret.
 * @param name (const char*)
 * @param out (Buf*) empty; free it with secret_free
 * @return (SecretState)
 */
SecretState secret_read(const char* name, Buf* out) {
    if (!live && !other) {
        if (secret_stand_in.state != SECRET_OK)
            return secret_stand_in.state;
        buf_puts(out, buf_str(secret_stand_for(name)));
        return out->n ? SECRET_OK : SECRET_NONE;
    }
    Buf path = {0}, file = {0};
    file_of(name, &path);
    SecretState s = file_read(path.p, &file) ? SECRET_OK
                    : os_exists(path.p)      ? SECRET_FAILED
                                             : SECRET_NONE;
    if (s == SECRET_OK) {
        DATA_BLOB in = {(DWORD)file.n, (BYTE*)file.p}, plain = {0};
        if (CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
            buf_reserve(out, plain.cbData + 1);
            buf_put(out, plain.pbData, plain.cbData);
            SecureZeroMemory(plain.pbData, plain.cbData);
            LocalFree(plain.pbData);
        } else {
            LOGE("passwords", "Windows does not decrypt them: error %lu", GetLastError());
            s = SECRET_FAILED;
        }
    }
    buf_free(&file);
    buf_free(&path);
    return s;
}

/**
 * Store a secret in the place of the one that is there. The file changes at one stroke.
 * @param name (const char*)
 * @param data (Str)
 * @return (SecretState)
 */
SecretState secret_write(const char* name, Str data) {
    if (!live && !other) {
        if (secret_stand_in.state == SECRET_OK) {
            secret_free(secret_stand_for(name));
            buf_puts(secret_stand_for(name), data);
        }
        return secret_stand_in.state;
    }
    Buf path     = {0};
    DATA_BLOB in = {(DWORD)data.n, (BYTE*)data.p}, sealed = {0};
    file_of(name, &path);
    const bool ok =
        CryptProtectData(&in, L"" APP_NAME, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &sealed) &&
        file_replace(path.p, str_n((char*)sealed.pbData, sealed.cbData), true);
    if (!ok)
        LOGE("passwords", "they were not written: error %lu", GetLastError());
    LocalFree(sealed.pbData);
    buf_free(&path);
    return ok ? SECRET_OK : SECRET_FAILED;
}

/**
 * Use files of a test instead of the profile's.
 * @param path (const char*) what their names begin with
 * @param password (const char*) not used: the account of the user is the key here
 * @return (bool)
 */
bool secret_store_file(const char* path, const char* password) {
    free(other);
    other = str_dupz(str_c(path));
    return true;
}

static DWORD copied;

/**
 * Mark what was just put on the clipboard: Windows does not keep it in the history or send it to
 * other devices, and programs that watch the clipboard are to leave it out.
 * @return (void)
 */
void w32_clip_secret(void) {
    static const WCHAR* const marks[] = {L"ExcludeClipboardContentFromMonitorProcessing",
                                         L"CanIncludeInClipboardHistory",
                                         L"CanUploadToCloudClipboard"};
    for (size_t i = 0; i < ARRAY_LEN(marks); i++) {
        HGLOBAL no = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
        if (no && !SetClipboardData(RegisterClipboardFormatW(marks[i]), no))
            GlobalFree(no);
    }
}

/**
 * Take a copied secret off the clipboard, unless something else was copied since.
 * @return (void)
 */
void secret_uncopy(void) {
    secret_free(&secret_stand_in.clip);
    if (copied && GetClipboardSequenceNumber() == copied && OpenClipboard(NULL)) {
        EmptyClipboard();
        CloseClipboard();
    }
    copied = 0;
}

/**
 * TIMERPROC: the time of a copied secret is over.
 * @param h (HWND)
 * @param msg (UINT)
 * @param id (UINT_PTR)
 * @param at (DWORD)
 * @return (void)
 */
static void CALLBACK copy_over(HWND h, UINT msg, UINT_PTR id, DWORD at) {
    KillTimer(NULL, id);
    secret_uncopy();
}

/**
 * Put a secret on the clipboard for a while.
 * @param s (Str)
 * @return (bool) false when another program has the clipboard
 */
bool secret_copy(Str s) {
    static UINT_PTR timer;
    if (!live) {
        secret_free(&secret_stand_in.clip);
        buf_puts(&secret_stand_in.clip, s);
        return true;
    }
    const size_t n = (utf8_to_utf16_len(s) + 1) * sizeof(WCHAR);
    HGLOBAL h      = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, n);
    WCHAR* to      = h ? GlobalLock(h) : NULL;
    if (!to)
        return false;
    utf8_to_utf16(s, to);
    GlobalUnlock(h);
    HWND us = GetActiveWindow();
    if (!OpenClipboard(us) && !(os_sleep(20), OpenClipboard(us))) {
        GlobalFree(h);
        return false;
    }
    EmptyClipboard();
    const bool ok = SetClipboardData(CF_UNICODETEXT, h) != NULL;
    if (ok)
        w32_clip_secret();
    else
        GlobalFree(h);
    CloseClipboard();
    copied = ok ? GetClipboardSequenceNumber() : 0;
    timer  = SetTimer(NULL, timer, SECRET_COPY_S * 1000, copy_over);
    return ok;
}

/**
 * Wait for Windows Hello. Our windows show what they have to and hear nothing: they are disabled.
 * @param op (IUnknown*) the operation
 * @return (bool) false when it failed or was cancelled
 */
static bool await(IUnknown* op) {
    IAsyncInfo* info = NULL;
    AsyncStatus is   = Started;
    if (FAILED(IUnknown_QueryInterface(op, &iid_async_info, (void**)&info)))
        return false;
    while (SUCCEEDED(info->lpVtbl->get_Status(info, &is)) && is == Started) {
        MSG m;
        MsgWaitForMultipleObjectsEx(0, NULL, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                info->lpVtbl->Cancel(info);
                PostQuitMessage((int)m.wParam);
                is = Canceled;
                break;
            }
            DispatchMessageW(&m);
        }
        if (is != Started)
            break;
    }
    info->lpVtbl->Release(info);
    return is == Completed;
}

/**
 * Wait for an operation and read its number.
 * @param op (IUnknown*) released; may be NULL
 * @param other_way (int)
 * @return (int) other_way when it failed
 */
static int answer_of(IUnknown* op, int other_way) {
    HelloState* as = (HelloState*)op;

    enum __x_ABI_CWindows_CSecurity_CCredentials_CUI_CUserConsentVerifierAvailability v = 0;

    if (!op)
        return other_way;
    const bool ok = await(op) && SUCCEEDED(as->lpVtbl->GetResults(as, &v));
    as->lpVtbl->Release(as);
    return ok ? (int)v : other_way;
}

/**
 * Return the part of Windows Hello that asks who sits here. It is in combase.dll and beyond, where
 * nothing is started unless a password is to be shown.
 * @return (Hello*) or NULL
 */
static Hello* hello_find(void) {
    static const WCHAR name[] = L"Windows.Security.Credentials.UI.UserConsentVerifier";
    typedef HRESULT(WINAPI * Reference)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
    typedef HRESULT(WINAPI * Factory)(HSTRING, REFIID, void**);
    HMODULE m = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC a = m ? GetProcAddress(m, "WindowsCreateStringReference") : NULL;
    FARPROC b = m ? GetProcAddress(m, "RoGetActivationFactory") : NULL;
    Reference refer;
    Factory find;
    HSTRING_HEADER head;
    HSTRING s;
    Hello* got = NULL;
    memcpy(&refer, &a, sizeof a);
    memcpy(&find, &b, sizeof b);
    if (!refer || !find || FAILED(refer(name, ARRAY_LEN(name) - 1, &head, &s)) ||
        FAILED(find(s, &iid_hello, (void**)&got)))
        return NULL;
    return got;
}

/**
 * Ask by Windows Hello, for a face, a finger or a PIN.
 * @param us (HWND) or NULL
 * @param why (const WCHAR*)
 * @return (int) 1: it is the owner, 0: no, -1: it cannot be asked
 */
static int ask_hello(HWND us, const WCHAR* why) {
    typedef HRESULT(WINAPI * Make)(PCWSTR, UINT32, HSTRING*);
    typedef HRESULT(WINAPI * Drop)(HSTRING);

    enum { ANSWER_VERIFIED, ANSWER_NO_DEVICE, ANSWER_NOT_SET_UP, ANSWER_POLICY, ANSWER_BUSY };

    HelloWindow* h = NULL;
    IUnknown* op   = NULL;
    HSTRING text   = NULL;
    Hello* hello   = us ? hello_find() : NULL;
    if (!hello)
        return -1;
    hello->lpVtbl->CheckAvailabilityAsync(hello, (HelloState**)&op);
    const int can = answer_of(op, UserConsentVerifierAvailability_DeviceNotPresent);
    if (can == UserConsentVerifierAvailability_Available)
        hello->lpVtbl->QueryInterface(hello, &iid_hello_window, (void**)&h);
    hello->lpVtbl->Release(hello);
    if (!h)
        return -1;
    HMODULE m = GetModuleHandleW(L"combase.dll");
    FARPROC a = GetProcAddress(m, "WindowsCreateString"),
            b = GetProcAddress(m, "WindowsDeleteString");
    Make make;
    Drop drop;
    memcpy(&make, &a, sizeof a);
    memcpy(&drop, &b, sizeof b);
    op = NULL;
    if (make && drop && SUCCEEDED(make(why, (UINT32)wcslen(why), &text))) {
        h->v->Ask(h, us, text, &iid_hello_answer, (void**)&op);
        drop(text);
    }
    h->v->Release(h);
    if (!op)
        return -1;
    const int r = answer_of(op, ANSWER_BUSY);
    return r == ANSWER_VERIFIED ? 1 : r <= ANSWER_POLICY ? -1 : 0;
}

/**
 * Read which user a token is of.
 * @param token (HANDLE)
 * @param out (BYTE*) begins with a TOKEN_USER
 * @param cap (DWORD)
 * @return (PSID) in out, or NULL
 */
static PSID sid_of(HANDLE token, BYTE* out, DWORD cap) {
    return GetTokenInformation(token, TokenUser, out, cap, &cap) ? ((TOKEN_USER*)out)->User.Sid
                                                                 : NULL;
}

/**
 * Tell whether an account is that of the user who runs this program.
 * @param who (PSID) may be NULL
 * @return (bool)
 */
static bool is_ours(PSID who) {
    _Alignas(TOKEN_USER) BYTE b[256];
    HANDLE ours = NULL;
    if (!who || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &ours))
        return false;
    PSID us = sid_of(ours, b, sizeof b);
    CloseHandle(ours);
    return us && EqualSid(who, us);
}

/**
 * Have Windows check a name and a password, and that they are of the user who runs this program.
 * It lets nobody in with an empty password, but says so only when that is the right one.
 * @param user (WCHAR*) with the domain before it or behind it; changed
 * @param pass (const WCHAR*)
 * @return (bool)
 */
static bool is_user(WCHAR* user, const WCHAR* pass) {
    _Alignas(TOKEN_USER) BYTE a[256];
    HANDLE theirs = NULL;
    WCHAR *slash = wcschr(user, L'\\'), *domain = NULL, *name = user, place[256];
    if (slash) {
        *slash = 0;
        domain = user;
        name   = slash + 1;
    }
    if (LogonUserW(name, domain, pass, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &theirs)) {
        const bool ok = is_ours(sid_of(theirs, a, sizeof a));
        CloseHandle(theirs);
        return ok;
    }
    if (*pass || GetLastError() != ERROR_ACCOUNT_RESTRICTION)
        return false;
    if (slash)
        *slash = L'\\';
    DWORD n = sizeof a, np = ARRAY_LEN(place);
    SID_NAME_USE use;
    return LookupAccountNameW(NULL, user, a, &n, place, &np, &use) && is_ours(a);
}

/**
 * Ask for the password of the account, up to three times.
 * @param us (HWND) or NULL
 * @param why (const WCHAR*)
 * @return (bool)
 */
static bool ask_password(HWND us, const WCHAR* why) {
    CREDUI_INFOW info = {.cbSize         = sizeof info,
                         .hwndParent     = us,
                         .pszMessageText = why,
                         .pszCaptionText = L"" APP_NAME};

    enum { UNPACK_PROTECTED = 1 };

    DWORD wrong = 0;
    for (int tries = 0; tries < 3; tries++) {
        ULONG package = 0, n = 0;
        void* packed = NULL;
        WCHAR user[CREDUI_MAX_USERNAME_LENGTH + 1], pass[CREDUI_MAX_PASSWORD_LENGTH + 1];
        DWORD nu = ARRAY_LEN(user), np = ARRAY_LEN(pass);
        if (CredUIPromptForWindowsCredentialsW(&info, wrong, &package, NULL, 0, &packed, &n, NULL,
                                               CREDUIWIN_ENUMERATE_CURRENT_USER) ||
            !packed)
            return false;
        const bool ok = CredUnPackAuthenticationBufferW(UNPACK_PROTECTED, packed, n, user, &nu,
                                                        NULL, NULL, pass, &np) &&
                        is_user(user, pass);
        SecureZeroMemory(pass, sizeof pass);
        SecureZeroMemory(packed, n);
        CoTaskMemFree(packed);
        if (ok)
            return true;
        wrong = ERROR_LOGON_FAILURE;
    }
    return false;
}

/**
 * Have Windows ask for a face, a finger, the PIN or the password, and wait. Pages stand still
 * meanwhile.
 * @param why (const char*) goes on after "Browser is trying to"
 * @return (bool) false also where nothing can be asked for
 */
bool secret_owner(const char* why) {
    if (!live) {
        secret_stand_in.asked++;
        snprintf(secret_stand_in.why, sizeof secret_stand_in.why, "%s", why);
        return secret_stand_in.owner;
    }
    Buf b = {0};
    buf_printf(&b, APP_NAME " is trying to %s.", why);
    WCHAR* text = xcalloc(utf8_to_utf16_len(buf_str(&b)) + 1, sizeof *text);
    text[utf8_to_utf16(buf_str(&b), text)] = 0;
    HWND us                                = GetActiveWindow();
    KEEP_APP;
    app.in_page++;
    if (us)
        EnableWindow(us, FALSE);
    int r = ask_hello(us, text);
    if (us)
        EnableWindow(us, TRUE);
    if (r < 0)
        r = ask_password(us, text);
    app_enter(kept_app);
    app.in_page--;
    if (us)
        SetForegroundWindow(us);
    free(text);
    buf_free(&b);
    plat_wake();
    return r > 0;
}

/**
 * Window procedure of the window that hears of the session.
 * @param h (HWND)
 * @param msg (UINT)
 * @param wp (WPARAM)
 * @param lp (LPARAM)
 * @return (LRESULT)
 */
static LRESULT CALLBACK on_session(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_WTSSESSION_CHANGE && wp == WTS_SESSION_LOCK && on_lock)
        on_lock();
    return DefWindowProcW(h, msg, wp, lp);
}

/**
 * Have a function called whenever the user locks the screen.
 * @param locked (void (*)(void))
 * @return (void)
 */
void secret_watch_lock(void (*locked)(void)) {
    const WNDCLASSEXW c = {.cbSize        = sizeof c,
                           .lpfnWndProc   = on_session,
                           .hInstance     = GetModuleHandleW(NULL),
                           .lpszClassName = L"GigaBrowseLock"};
    if (!live || on_lock)
        return;
    on_lock = locked;
    RegisterClassExW(&c);
    HWND h = CreateWindowExW(0, c.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                             c.hInstance, NULL);
    if (!h || !WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION))
        LOGE("passwords", "Windows does not tell when the screen is locked: error %lu",
             GetLastError());
}
