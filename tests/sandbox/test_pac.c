#include "liar.h"
#include "net.h"
#include "os.h"
#include "../test.h"
#include <signal.h>

static int looked;

/**
 * Answer a lookup: names below .in.example are inside, no others are known.
 * @param ud (void*)
 * @param host (Str)
 * @param all (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void look_up(void* ud, Str host, bool all, Buf* out) {
    looked++;
    if (!host.n)
        buf_puts(out, all ? S("10.1.2.3;fe80::1") : S("10.1.2.3"));
    else if (str_ends(host, S(".in.example")))
        buf_puts(out, all ? S("10.9.8.7;fd00::7") : S("10.9.8.7"));
}

/**
 * Ask a script about an address.
 * @param p (void*) child
 * @param out (Buf*) emptied first
 * @return (int)
 */
static int ask(void* p, Buf* out) {
    out->n = 0;
    return pac_scripts()->ask(p, S("https://www.in.example:8443/"), S("www.in.example"), look_up,
                              NULL, out);
}

/**
 * Check the value of an expression in a script.
 * @param code (const char*)
 * @param want (const char*) as text
 * @return (void)
 */
static void check_value(const char* code, const char* want) {
    Buf script = {0}, out = {0};
    buf_printf(&script, "function FindProxyForURL(url, host) { return String(%s) }", code);
    void* p = pac_scripts()->start(buf_str(&script));
    CHECK(p != NULL);
    const int r = p ? ask(p, &out) : -1;
    if (r != 1 || !str_eq(buf_str(&out), str_c(want)))
        printf("%s: %d " STR_FMT "\n", code, r, STR_ARG(buf_str(&out)));
    CHECK(r == 1 && str_eq(buf_str(&out), str_c(want)));
    if (p)
        pac_scripts()->end(p);
    buf_free(&script);
    buf_free(&out);
}

/**
 * Check the functions that scripts expect.
 * @return (void)
 */
static void test_functions(void) {
    static const char* const all[][2] = {
        {"[url, host]", "https://www.in.example:8443/,www.in.example"},
        {"[isPlainHostName('www'), isPlainHostName('www.a'), isPlainHostName('::1')]",
         "true,false,false"},
        {"[dnsDomainIs(host, '.in.example'), dnsDomainIs(host, '.out.example')]", "true,false"},
        {"[localHostOrDomainIs('www', host), localHostOrDomainIs(host, host), "
         "localHostOrDomainIs('home.in.example', host), localHostOrDomainIs('ww', host)]",
         "true,true,false,false"},
        {"[isResolvable(host), isResolvable('no.example'), isResolvableEx(host)]",
         "true,false,true"},
        {"[dnsResolve(host), dnsResolve('no.example'), dnsResolve('1.2.3.4')]",
         "10.9.8.7,,1.2.3.4"},
        {"[myIpAddress(), myIpAddressEx(), dnsResolveEx(host)]",
         "10.1.2.3,10.1.2.3;fe80::1,10.9.8.7;fd00::7"},
        {"[isInNet(host, '10.0.0.0', '255.0.0.0'), isInNet(host, '11.0.0.0', '255.0.0.0'), "
         "isInNet('1.2.3.4', '1.2.3.0', '255.255.255.0'), isInNet('no.example', '0.0.0.0', "
         "'0.0.0.0'), isInNetEx('fd00::1', 'fd00::/8')]",
         "true,false,true,false,true"},
        {"[dnsDomainLevels(host), convert_addr('1.2.3.4'), convert_addr('x')]", "2,16909060,0"},
        {"[shExpMatch(host, '*.in.*'), shExpMatch(host, 'www.??.example'), shExpMatch(host, 'in'), "
         "shExpMatch('a.b', 'a?b'), shExpMatch('aXb', 'a.b'), shExpMatch('', '*')]",
         "true,true,false,true,false,true"},
        {"[weekdayRange('SUN', 'SAT'), weekdayRange('MON', 'SUN'), weekdayRange('NEVER'), "
         "weekdayRange(['SUN','MON','TUE','WED','THU','FRI','SAT'][new Date().getUTCDay()], "
         "'GMT')]",
         "true,true,false,true"},
        {"[timeRange(0, 23), timeRange(0, 0, 0, 23, 59, 59), timeRange(new Date().getHours()), "
         "timeRange(25), timeRange()]",
         "true,true,true,false,false"},
        {"[dateRange(1, 31), dateRange('JAN', 'DEC'), dateRange(1999), dateRange(1999, 2999), "
         "dateRange(1, 'JAN', 1999, 31, 'DEC', 2999), dateRange(1, 'JAN', 1999, 1, 'FEB', 1999), "
         "dateRange(new Date().getDate())]",
         "true,true,false,true,true,false,true"},
        {"alert('nobody hears it')", "undefined"},
        {"new Date(2026, 0, 1).getFullYear()", "2026"}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        check_value(all[i][0], all[i][1]);
}

/**
 * Check that a script has the language and nothing of a page or a program.
 * @return (void)
 */
static void test_alone(void) {
    check_value(
        "['window', 'self', 'document', 'fetch', 'XMLHttpRequest', 'WebSocket', 'Worker', "
        "'navigator', 'location', 'localStorage', 'indexedDB', 'importScripts', 'require', "
        "'process', 'load', 'read', 'print', 'open', 'setTimeout', 'console', 'WebTransport',"
        " 'RTCPeerConnection'].filter(n => typeof globalThis[n] != 'undefined').length",
        "0");
    check_value("(() => { try { return typeof new WebAssembly.Module(new Uint8Array("
                "[0,97,115,109,1,0,0,0])) } catch (e) { return 'object' } })()",
                "object");
}

/**
 * Check what counts as an answer, and that a script that does not end or wants all memory is
 * stopped and leaves the browser unharmed.
 * @return (void)
 */
static void test_scripts(void) {
    static const struct {
        const char* script;
        int result;
        const char* says;
    } all[] = {
        {"function FindProxyForURL() { return 'PROXY a:1; DIRECT' }", 1, "PROXY a:1; DIRECT"},
        {"\xEF\xBB\xBFvar n = 0; FindProxyForURL = () => 'n' + ++n", 1, "n1"},
        {"// \xE9 is no UTF-8\nfunction FindProxyForURL() { return 'PROXY b:1' }", 1, "PROXY b:1"},
        {"function FindProxyForURL() { return null }", 1, ""},
        {"function FindProxyForURL() { }", 0, ""},
        {"function FindProxyForURL() { return 5 }", 0, ""},
        {"function FindProxyForURL() { return {toString() { return 'DIRECT' }} }", 0, ""},
        {"async function FindProxyForURL() { return 'DIRECT' }", 0, ""},
        {"function FindProxyForURL() { throw 1 }", 0, ""},
        {"function FindProxyForURL() { return 'x'.repeat(5000) }", 0, ""},
        {"function FindProxyForURL() { return 'DIRECT\\0' }", 0, ""},
        {"function FindProxyForURL() { return '\\uD800' }", 0, ""},
        {"function FindProxyForURL() { return FindProxyForURL() }", 0, ""},
        {"function FindProxyForURL() { return dnsResolve({toString() { throw 1 }}) }", 0, ""},
        {"Object.defineProperty(globalThis, 'FindProxyForURL', {get() { throw 1 }})", 0, ""},
        {"this is no script", 0, ""},
        {"", 0, ""},
        {"for (;;) ;", 0, ""},
        {"function FindProxyForURL() { for (;;) ; }", 0, ""},
        {"function FindProxyForURL() { for (;;) try { for (;;) ; } catch (e) { } finally { "
         "continue } }",
         0, ""},
        {"function FindProxyForURL() { return String(/(a+)+$/.test('a'.repeat(40) + 'b')) }", -2,
         ""},
        {"function FindProxyForURL() { for (;;) dnsResolve('x' + Math.random() + '.example') }", -2,
         ""},
        {"function FindProxyForURL() { const a = []; for (;;) a.push(new Array(1e5).fill(1)) }", -2,
         ""},
        {"function FindProxyForURL() { let s = 'x'; for (;;) s += s }", -2, ""},
        {"function FindProxyForURL() { const a = []; for (;;) a.push(new ArrayBuffer(1e8)) }", -2,
         ""}};

    Buf out = {0};
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        const f64 t   = now_ms();
        looked        = 0;
        void* p       = pac_scripts()->start(str_c(all[i].script));
        const int r   = p ? ask(p, &out) : -1;
        const bool ok = all[i].result == -2 ? r <= 0 || !str_starts(buf_str(&out), S("DIRECT"))
                                            : r == all[i].result;
        if (!ok || now_ms() - t > 9000 || !str_eq(buf_str(&out), str_c(all[i].says)))
            printf("%.60s: %d \"" STR_FMT "\", %.0f ms\n", all[i].script, r, STR_ARG(buf_str(&out)),
                   now_ms() - t);
        CHECK(ok && now_ms() - t < 9000 && looked <= 60);
        if (all[i].result >= 0)
            CHECK_STR(buf_str(&out), str_c(all[i].says));
        if (p)
            pac_scripts()->end(p);
    }
    buf_free(&out);
}

/**
 * Check that a script stays for the next question, also after one that took too long, and what
 * becomes of a child that has ended.
 * @return (void)
 */
static void test_again(void) {
    Buf out = {0};
    void* p = pac_scripts()->start(
        S("var n = 0; function FindProxyForURL() { if (++n == 2) for (;;) ; return 'n' + n }"));
    CHECK(p && ask(p, &out) == 1 && str_eq(buf_str(&out), S("n1")));
    CHECK(ask(p, &out) == 0);
    CHECK(ask(p, &out) == 1 && str_eq(buf_str(&out), S("n3")));
    kill((pid_t)sandbox_pid(p), SIGKILL);
    CHECK(ask(p, &out) == -1);
    pac_scripts()->end(p);
    buf_free(&out);
}

/**
 * Return a text for a child that lies.
 * @param name (const char*)
 * @return (Str)
 */
static Str words_of(const char* name) { return liar_rnd(2) ? S("DIRECT") : S("../x"); }

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const SbWork works[] = {
        {SB_PAC, &pac_protocol, is_liar(argv[0]) ? lying_child : pac_run, pac_before}};
    Buf out       = {0};
    liar_protocol = &pac_protocol;
    liar_text     = words_of;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    signal(SIGPIPE, SIG_IGN);
    CHECK(use_own_copy(argv[0]));
    CHECK(pac_install());
    test_functions();
    test_alone();
    test_scripts();
    test_again();
    CHECK(use_liars(argv[0]));
    for (int i = 0; i < 6; i++) {
        void* p = pac_scripts()->start(S("x"));
        CHECK(p != NULL);
        for (int k = 0; p && k < 20 && ask(p, &out) >= 0; k++)
            CHECK(out.n <= 4096 && utf8_valid(buf_str(&out)));
        if (p)
            pac_scripts()->end(p);
    }
    buf_free(&out);
    TEST_DONE();
}
