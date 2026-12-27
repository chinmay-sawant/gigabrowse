#include "win32.h"
#include "drive.h"
#include "os.h"
#include "release.h"
#include <psapi.h>
#include <stdatomic.h>
#include <stdio.h>
#define WIDE_(s) L##s
#define WIDE(s) WIDE_(s)
#define NAME WIDE(APP_NAME)
#define PROG_ID NAME L".Web"
#define CLASS_KEY L"Software\\Classes\\" PROG_ID
#define CLIENT_KEY L"Software\\Clients\\StartMenuInternet\\" NAME
#define ABLE_KEY CLIENT_KEY L"\\Capabilities"

enum { IMAGES_MAX = 256 };

typedef struct CodeImage {
    uintptr_t from, to;
    char name[48];
} CodeImage;

ReleaseInfo release_info;
static CodeImage g_images[IMAGES_MAX];
static _Atomic int g_nimages;

/**
 * Fill in the version; no server is named.
 * @return (void)
 */
void release_load(void) {
    snprintf(release_info.version, sizeof release_info.version, "%s", APP_VERSION);
}

/**
 * Return the header of a program or library in memory.
 * @param base (uintptr_t)
 * @return (const IMAGE_NT_HEADERS64*)
 */
static const IMAGE_NT_HEADERS64* header_of(uintptr_t base) {
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    return (const IMAGE_NT_HEADERS64*)(base + (uintptr_t)dos->e_lfanew);
}

/**
 * Learn which libraries are in memory now. Of a path only the last part is kept: the rest can hold
 * the name of the user.
 * @return (void)
 */
void release_images(void) {
    HMODULE all[IMAGES_MAX];
    DWORD size = 0;
    int n      = 0;
    if (atomic_load(&g_nimages) || !EnumProcessModules(GetCurrentProcess(), all, sizeof all, &size))
        return;
    for (DWORD i = 0; i < MIN(size / sizeof *all, (DWORD)IMAGES_MAX); i++) {
        WCHAR path[MAX_PATH];
        CodeImage* g = &g_images[n];
        g->from      = (uintptr_t)all[i];
        g->to        = g->from + header_of(g->from)->OptionalHeader.SizeOfImage;
        snprintf(g->name, sizeof g->name, "app");
        if (all[i] != GetModuleHandleW(NULL)) {
            DWORD len          = GetModuleFileNameW(all[i], path, ARRAY_LEN(path));
            const WCHAR* slash = len ? wcsrchr(path, L'\\') : NULL;
            snprintf(g->name, sizeof g->name, "%ls", slash ? slash + 1 : L"library");
        }
        n++;
    }
    atomic_store(&g_nimages, n);
}

/**
 * Name the library that an address is in. Safe in a program that is about to end.
 * @param at (uintptr_t)
 * @param offset (u64*) from its beginning, which is the same in every run
 * @return (const char*) or NULL
 */
const char* release_image(uintptr_t at, u64* offset) {
    for (int i = 0, n = atomic_load(&g_nimages); i < n; i++)
        if (at >= g_images[i].from && at < g_images[i].to) {
            *offset = at - g_images[i].from;
            return g_images[i].name;
        }
    return NULL;
}

/**
 * Go from a function that has no entry in the tables of the system to its caller. Such a function
 * keeps nothing on the stack.
 * @param c (CONTEXT*)
 * @return (bool)
 */
static bool leave_leaf(CONTEXT* c) {
#ifdef __aarch64__
    bool moves = c->Pc != c->Lr;
    c->Pc      = c->Lr;
    return moves;
#else
    c->Rip = *(const DWORD64*)c->Rsp;
    c->Rsp += 8;
    return true;
#endif
}

/**
 * List where the thread that crashed was, innermost call first. It reads only the stack of the
 * thread, within its bounds.
 * @param context (void*) CONTEXT
 * @param out (uintptr_t*)
 * @param max (int)
 * @return (int)
 */
int release_frames(void* context, uintptr_t* out, int max) {
    CONTEXT c = *(const CONTEXT*)context;
    ULONG_PTR low, high;
    int n = 0;
    GetCurrentThreadStackLimits(&low, &high);
    while (n < max) {
#ifdef __aarch64__
        DWORD64 pc = c.Pc, sp = c.Sp;
#else
        DWORD64 pc = c.Rip, sp = c.Rsp;
#endif
        if ((!pc && n) || sp < low || sp + 16 > high)
            break;
        out[n++] = (uintptr_t)pc;
        DWORD64 base, frame;
        void* data;
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(pc, &base, NULL);
        if (f)
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, f, &c, &data, &frame, NULL);
        else if (!leave_leaf(&c))
            break;
    }
    return n;
}

/**
 * Know no function: names are in the file of symbols, not in the program.
 * @param offset (u64)
 * @return (const char*)
 */
const char* release_symbol(u64 offset) { return NULL; }

/**
 * Write what tells this build from others: its time and size, as servers of symbols use them.
 * @param out (char[33])
 * @return (void)
 */
void release_build(char out[33]) {
    const IMAGE_NT_HEADERS64* h = header_of((uintptr_t)GetModuleHandleW(NULL));
    snprintf(out, 33, "%08lx%lx", h->FileHeader.TimeDateStamp, h->OptionalHeader.SizeOfImage);
}

/**
 * Name the system and the kind of processor.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
void release_system(char* out, size_t cap) {
    Buf b = {0};
    os_describe(&b);
    snprintf(out, cap, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * Tell whether web addresses from other applications come here.
 * @return (int)
 */
int release_is_default(void) {
    WCHAR id[128];
    DWORD size = sizeof id;
    return !RegGetValueW(HKEY_CURRENT_USER,
                         L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\"
                         L"https\\UserChoice",
                         L"ProgId", RRF_RT_REG_SZ, NULL, id, &size) &&
           !wcscmp(id, PROG_ID);
}

/**
 * Write a text into the registry of the user.
 * @param key (const WCHAR*)
 * @param name (const WCHAR*) NULL for the value of the key itself
 * @param text (const WCHAR*)
 * @return (bool)
 */
static bool put(const WCHAR* key, const WCHAR* name, const WCHAR* text) {
    return !RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, text,
                            (DWORD)((wcslen(text) + 1) * sizeof *text));
}

/**
 * Tell Windows that this program is a browser, which puts it on the list to choose from.
 * @return (bool)
 */
static bool enlist(void) {
    static const WCHAR* const links[] = {L"http", L"https"};
    static const WCHAR* const files[] = {L".htm", L".html", L".xhtml", L".svg", L".pdf"};
    WCHAR path[1024], open[1100], icon[1100];
    DWORD n = GetModuleFileNameW(NULL, path, ARRAY_LEN(path));
    if (!n || n >= ARRAY_LEN(path))
        return false;
    swprintf(open, ARRAY_LEN(open), L"\"%ls\" -- \"%%1\"", path);
    swprintf(icon, ARRAY_LEN(icon), L"%ls,0", path);
    bool ok = put(CLASS_KEY, NULL, NAME L" Document") &&
              put(CLASS_KEY L"\\DefaultIcon", NULL, icon) &&
              put(CLASS_KEY L"\\shell\\open\\command", NULL, open) && put(CLIENT_KEY, NULL, NAME) &&
              put(CLIENT_KEY L"\\DefaultIcon", NULL, icon) &&
              put(ABLE_KEY, L"ApplicationName", NAME) && put(ABLE_KEY, L"ApplicationIcon", icon) &&
              put(ABLE_KEY, L"ApplicationDescription", L"A web browser") &&
              put(ABLE_KEY L"\\StartMenu", L"StartMenuInternet", NAME);
    swprintf(open, ARRAY_LEN(open), L"\"%ls\"", path);
    ok = ok && put(CLIENT_KEY L"\\shell\\open\\command", NULL, open);
    for (size_t i = 0; ok && i < ARRAY_LEN(links); i++)
        ok = put(ABLE_KEY L"\\URLAssociations", links[i], PROG_ID);
    for (size_t i = 0; ok && i < ARRAY_LEN(files); i++)
        ok = put(ABLE_KEY L"\\FileAssociations", files[i], PROG_ID);
    ok = ok && put(L"Software\\RegisteredApplications", NAME, ABLE_KEY);
    if (ok)
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return ok;
}

/**
 * Open the page of the system's settings where the user makes this the default browser: no program
 * may choose that for them.
 * @return (void)
 */
void release_make_default(void) {
    if (!drive_asks() && enlist())
        ShellExecuteW(NULL, L"open", L"ms-settings:defaultapps?registeredAppUser=" NAME, NULL, NULL,
                      SW_SHOWNORMAL);
}
