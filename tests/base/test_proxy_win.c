#include "os.h"
#include "../test.h"
#include <windows.h>
#include <winhttp.h>
#include <stdatomic.h>

typedef enum { NONE, SCRIPT, FAILS, SILENT } Net;

static atomic_int g_net, g_searches;
static atomic_bool g_auto;
static _Atomic(const wchar_t*) g_proxy;

/**
 * Give our settings in the place of the function of the system.
 * @param c (WINHTTP_CURRENT_USER_IE_PROXY_CONFIG*)
 * @return (BOOL)
 */
static BOOL WINAPI our_settings(WINHTTP_CURRENT_USER_IE_PROXY_CONFIG* c) {
    const wchar_t* proxy = atomic_load(&g_proxy);
    *c = (WINHTTP_CURRENT_USER_IE_PROXY_CONFIG){.fAutoDetect = atomic_load(&g_auto)};
    if (proxy) {
        c->lpszProxy = GlobalAlloc(GMEM_FIXED, (wcslen(proxy) + 1) * sizeof *proxy);
        wcscpy(c->lpszProxy, proxy);
    }
    return TRUE;
}

/**
 * Search the network, in the same way.
 * @param flags (DWORD)
 * @param url (LPWSTR*)
 * @return (BOOL)
 */
static BOOL WINAPI our_search(DWORD flags, LPWSTR* url) {
    static const wchar_t at[] = L"http://wpad.example/wpad.dat";
    atomic_fetch_add(&g_searches, 1);
    while (atomic_load(&g_net) == SILENT)
        Sleep(20);
    if (atomic_load(&g_net) == SCRIPT) {
        *url = GlobalAlloc(GMEM_FIXED, sizeof at);
        memcpy(*url, at, sizeof at);
        return TRUE;
    }
    SetLastError(atomic_load(&g_net) == NONE ? ERROR_WINHTTP_AUTODETECTION_FAILED
                                             : ERROR_WINHTTP_INTERNAL_ERROR);
    return FALSE;
}

BOOL(WINAPI* __imp_WinHttpGetIEProxyConfigForCurrentUser)(WINHTTP_CURRENT_USER_IE_PROXY_CONFIG*) =
    our_settings;
BOOL(WINAPI* __imp_WinHttpDetectAutoProxyConfigUrl)(DWORD, LPWSTR*) = our_search;

/**
 * Ask until there is an answer.
 * @param took (f64*) or NULL
 * @return (OsProxy)
 */
static OsProxy wait_for(f64* took) {
    const f64 t = now_ms();
    OsProxy p;
    for (os_proxy(true, "a.example", &p); p.pending && now_ms() - t < 20000;
         os_proxy(true, "a.example", &p)) {
        CHECK(p.script);
        Sleep(10);
    }
    CHECK(!p.pending);
    if (took)
        *took = now_ms() - t;
    return p;
}

/**
 * Check a network that names a script: its address is told.
 * @return (void)
 */
static void test_named(void) {
    atomic_store(&g_auto, true);
    atomic_store(&g_net, SCRIPT);
    const OsProxy p = wait_for(NULL);
    CHECK(p.script && !p.kind && !strcmp(p.url, "http://wpad.example/wpad.dat"));
}

/**
 * Run all tests.
 * @param argc (int) 2: only what needs a program that knows nothing yet
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    OsProxy p;
    if (argc == 2) {
        test_named();
        TEST_DONE();
    }
    const char* again[] = {argv[0], "named", NULL};
    OsChild c;
    int code = -1;
    CHECK(os_spawn(again, false, &c) && os_child_done(&c, 30000, &code) && code == 0);
    f64 took;
    os_proxy(true, "a.example", &p);
    CHECK(!p.kind && !p.script && atomic_load(&g_searches) == 0);
    atomic_store(&g_auto, true);
    atomic_store(&g_net, SILENT);
    CHECK(wait_for(&took).script && took > 9000 && took < 12000);
    const u32 round = os_proxy_round();
    atomic_store(&g_net, FAILS);
    for (const f64 end = now_ms() + 5000; os_proxy_round() == round && now_ms() < end;)
        Sleep(20);
    CHECK(os_proxy_round() != round && wait_for(NULL).script);
    atomic_store(&g_net, NONE);
    for (const f64 end = now_ms() + 10000; wait_for(NULL).script && now_ms() < end;)
        Sleep(50);
    p = wait_for(NULL);
    CHECK(!p.kind && !p.script);
    const int searches = atomic_load(&g_searches);
    for (int i = 0; i < 100; i++)
        wait_for(NULL);
    CHECK(atomic_load(&g_searches) == searches);
    atomic_store(&g_proxy, L"http=a.example:81;https=b.example:82");
    p = wait_for(NULL);
    CHECK(p.kind == OS_PROXY_HTTP && p.port == 82 && !strcmp(p.host, "b.example"));
    atomic_store(&g_proxy, L"b.example:99999");
    CHECK(wait_for(NULL).script);
    TEST_DONE();
}
