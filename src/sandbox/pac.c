#include "internal.h"
#include "js.h"
#include "net.h"
#include "os.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum {
    TEXT_MOST   = 4096,
    LOOKS_MOST  = 60,
    RUN_MS      = 2000,
    PATIENCE_MS = 5000,
    TOTAL_MS    = 30000,
    HEAP_MOST   = 64 << 20,
    STACK_MOST  = 1 << 20
};

typedef struct PacBegin {
    Str script;
} PacBegin;

typedef struct PacAsk {
    Str url, host;
} PacAsk;

typedef struct PacLook {
    bool all;
    Str host;
} PacLook;

typedef struct PacText {
    bool ok;
    Str text;
} PacText;

enum { PAC_BEGIN, PAC_ASK, PAC_ADDRESSES, PAC_LOOK, PAC_SAID };

static const IpcMessage messages[] = {
    [PAC_BEGIN] = IPC_MESSAGE(PacBegin, IPC_BROKER, IPC_BLOB(PacBegin, script, NET_SCRIPT_MOST)),
    [PAC_ASK]   = IPC_MESSAGE(PacAsk, IPC_BROKER, IPC_STR(PacAsk, url, TEXT_MOST),
                              IPC_STR(PacAsk, host, TEXT_MOST)),
    [PAC_ADDRESSES] = IPC_MESSAGE(PacText, IPC_BROKER, IPC_NUM(PacText, ok, 1),
                                  IPC_STR(PacText, text, TEXT_MOST)),
    [PAC_LOOK] =
        IPC_MESSAGE(PacLook, IPC_CHILD, IPC_NUM(PacLook, all, 1), IPC_STR(PacLook, host, 255)),
    [PAC_SAID] =
        IPC_MESSAGE(PacText, IPC_CHILD, IPC_NUM(PacText, ok, 1), IPC_STR(PacText, text, TEXT_MOST)),
};
const IpcProtocol pac_protocol = {"proxy script", messages, ARRAY_LEN(messages)};

static struct {
    IpcChannel* c;
    f64 until;
    int looks;
    u32 serial;
} g_run;

/**
 * Return an argument as text.
 * @param c (JSCall*)
 * @param i (int)
 * @param a (Arena*)
 * @return (Str) p is NULL when a script made that fail
 */
static Str arg(JSCall* c, int i, Arena* a) { return js_to_str(c->cx, js_argn(c, i), a); }

/**
 * Ask the browser for the addresses of a name, in time that is not the script's.
 * @param host (Str) empty: this computer
 * @param all (bool)
 * @param a (Arena*)
 * @return (Str) empty: none
 */
static Str look(Str host, bool all, Arena* a) {
    IpcIncoming in;
    const f64 t = now_ms();
    if (host.n > 255 || !utf8_valid(host) || str_find_ch(host, 0) >= 0 ||
        ++g_run.looks > LOOKS_MOST)
        return S("");
    if (!ipc_send(g_run.c, PAC_LOOK, g_run.serial, &(PacLook){all, host}) ||
        ipc_recv(g_run.c, &in, -1) != IPC_GOT || in.id != PAC_ADDRESSES)
        exit(0);
    g_run.until += now_ms() - t;
    return arena_str(a, ((const PacText*)in.body)->text);
}

/**
 * Return the address that a host is, or has.
 * @param host (Str)
 * @param a (Arena*)
 * @return (Str) empty: none
 */
static Str address_of(Str host, Arena* a) {
    char z[64];
    OsAddr is;
    if (host.n && host.n < sizeof z) {
        snprintf(z, sizeof z, STR_FMT, STR_ARG(host));
        if (os_addr_parse(z, &is))
            return host;
    }
    return host.n ? look(host, false, a) : S("");
}

enum { DNS_RESOLVE, DNS_ALL, DNS_CAN, DNS_CAN_ALL, DNS_OWN, DNS_OWN_ALL };

/**
 * dnsResolve, isResolvable, myIpAddress, and the same with Ex at the end.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pac_dns(JSCall* c) {
    Arena a        = {0};
    const bool own = c->magic >= DNS_OWN,
               all = c->magic == DNS_ALL || c->magic == DNS_CAN_ALL || c->magic == DNS_OWN_ALL;
    const Str host = own ? S("") : arg(c, 0, &a);
    JSValue v      = JS_EXCEPTION;
    if (host.p) {
        const Str is =
            own || all ? own || host.n ? look(host, all, &a) : S("") : address_of(host, &a);
        if (c->magic == DNS_CAN || c->magic == DNS_CAN_ALL)
            v = is.n ? JS_TRUE : JS_FALSE;
        else if (is.n || all)
            v = js_string(c->cx, is);
        else
            v = own ? js_string(c->cx, S("127.0.0.1")) : JS_NULL;
    }
    arena_free(&a);
    return v;
}

/**
 * Read an address of version 4.
 * @param s (Str)
 * @param out (u32*) stays as it is when s is none
 * @return (bool)
 */
static bool read_v4(Str s, u32* out) {
    char z[64];
    OsAddr is;
    if (s.n >= sizeof z)
        return false;
    snprintf(z, sizeof z, STR_FMT, STR_ARG(s));
    const bool ok = os_addr_parse(z, &is) && !is.v6;
    if (ok)
        *out = load_be32(is.ip);
    return ok;
}

/**
 * Tell whether an address is in a network.
 * @param host (Str) an address
 * @param net (Str)
 * @param mask (Str) as "255.255.0.0"
 * @return (bool)
 */
static bool in_net(Str host, Str net, Str mask) {
    u32 a, b, bits;
    return read_v4(host, &a) && read_v4(net, &b) && read_v4(mask, &bits) && !((a ^ b) & bits);
}

enum { NAME_PLAIN, NAME_IN_DOMAIN, NAME_LOCAL, NAME_LEVELS, NAME_FITS, NAME_IN_NET, NAME_IN_RANGE };

/**
 * isPlainHostName, dnsDomainIs, localHostOrDomainIs, dnsDomainLevels, shExpMatch, isInNet and
 * isInNetEx.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pac_name(JSCall* c) {
    Arena a     = {0};
    Str s[3]    = {S(""), S(""), S("")};
    bool is     = false;
    f64 dots    = 0;
    const int n = c->magic == NAME_PLAIN || c->magic == NAME_LEVELS ? 1
                  : c->magic == NAME_IN_NET                         ? 3
                                                                    : 2;
    for (int i = 0; i < n; i++) {
        s[i] = arg(c, i, &a);
        if (!s[i].p) {
            arena_free(&a);
            return JS_EXCEPTION;
        }
    }
    for (size_t i = 0; i < s[0].n; i++)
        dots += s[0].p[i] == '.';
    switch (c->magic) {
    case NAME_PLAIN:
        is = !dots && str_find_ch(s[0], ':') < 0;
        break;
    case NAME_IN_DOMAIN:
        is = s[0].n >= s[1].n && str_ieq(str_sub(s[0], s[0].n - s[1].n, s[0].n), s[1]);
        break;
    case NAME_LOCAL:
        is = str_ieq(s[0], s[1]) || (!dots && s[1].n > s[0].n && s[1].p[s[0].n] == '.' &&
                                     str_ieq(str_sub(s[1], 0, s[0].n), s[0]));
        break;
    case NAME_FITS:
        is = str_fits(s[0], s[1], false);
        break;
    case NAME_IN_NET:
        is = in_net(address_of(s[0], &a), s[1], s[2]);
        break;
    case NAME_IN_RANGE:
        is = os_proxy_within(s[1], address_of(s[0], &a));
        break;
    }
    arena_free(&a);
    return c->magic == NAME_LEVELS ? js_number(dots) : is ? JS_TRUE : JS_FALSE;
}

/**
 * convert_addr: an address of version 4 as a number.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pac_convert(JSCall* c) {
    Arena a           = {0};
    u32 ip            = 0;
    const Str s       = arg(c, 0, &a);
    const bool failed = !s.p;
    if (!failed)
        read_v4(s, &ip);
    arena_free(&a);
    return failed ? JS_EXCEPTION : js_number(ip);
}

/**
 * alert, for which nobody is there.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pac_alert(JSCall* c) { return JS_UNDEFINED; }

enum { AT_YEAR, AT_MONTH, AT_DAY, AT_HOUR, AT_MINUTE, AT_SECOND, AT_WEEKDAY, AT__N };

/**
 * Find a name in a list of names with three letters each.
 * @param s (Str)
 * @param all (Str) in capitals
 * @return (int) or -1
 */
static int name_in(Str s, Str all) {
    for (size_t i = 0; s.n == 3 && i + 3 <= all.n; i += 3)
        if (str_ieq(s, str_sub(all, i, i + 3)))
            return (int)(i / 3);
    return -1;
}

/**
 * Read one argument of a range.
 * @param s (Str)
 * @param magic (int) AT_WEEKDAY, AT_DAY for dates, AT_HOUR for times
 * @param place (int) among the numbers of its end
 * @param value (int*)
 * @return (int) AT_, or -1 when it is none
 */
static int read_at(Str s, int magic, int place, int* value) {
    if (magic == AT_WEEKDAY) {
        *value = name_in(s, S("SUNMONTUEWEDTHUFRISAT"));
        return *value < 0 ? -1 : AT_WEEKDAY;
    }
    if (magic == AT_DAY && (*value = name_in(s, S("JANFEBMARAPRMAYJUNJULAUGSEPOCTNOVDEC"))) >= 0)
        return AT_MONTH;
    *value = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]) || i > 4)
            return -1;
        *value = *value * 10 + s.p[i] - '0';
    }
    if (!s.n)
        return -1;
    return magic == AT_HOUR ? AT_HOUR + place : *value > 31 ? AT_YEAR : AT_DAY;
}

/**
 * Compare the time now with an end of a range, by the parts that this has.
 * @param now (const int*) AT__N
 * @param end (const int*) the same, -1: not said
 * @return (int) below 0: now is before it
 */
static int against(const int* now, const int* end) {
    for (int i = 0; i < AT__N; i++)
        if (end[i] >= 0 && now[i] != end[i])
            return now[i] - end[i];
    return 0;
}

/**
 * weekdayRange, dateRange and timeRange, also over the end of the week, year or day.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pac_range(JSCall* c) {
    Arena a = {0};
    struct tm t;
    int n = MIN(c->argc, 7), end[2][AT__N], value = 0;
    Str s[7];
    for (int i = 0; i < n; i++)
        if (!(s[i] = arg(c, i, &a)).p) {
            arena_free(&a);
            return JS_EXCEPTION;
        }
    const time_t at = time(NULL);
    const bool gmt  = n && str_ieq(s[n - 1], S("GMT"));
    if (gmt)
        gmtime_r(&at, &t);
    else
        os_local_time(at, &t);
    n -= gmt;
    const int now[AT__N] = {t.tm_year + 1900, t.tm_mon, t.tm_mday, t.tm_hour,
                            t.tm_min,         t.tm_sec, t.tm_wday};
    const int half       = n > 1 && n % 2 == 0 ? n / 2 : n;
    bool ok              = n > 0 && half <= 3;
    memset(end, -1, sizeof end);
    for (int i = 0; ok && i < n; i++) {
        const int what = read_at(s[i], c->magic, i % half, &value);
        ok             = what >= 0;
        if (ok)
            end[i / half][what] = value;
    }
    arena_free(&a);
    if (n == half)
        memcpy(end[1], end[0], sizeof end[0]);
    const bool after = against(now, end[0]) >= 0, before = against(now, end[1]) <= 0;
    const bool turned = against(end[0], end[1]) > 0;
    return ok && (turned ? after || before : after && before) ? JS_TRUE : JS_FALSE;
}

/**
 * Tell the engine to stop a script that takes too long.
 * @param ud (void*)
 * @return (bool)
 */
static bool too_long(void* ud) { return now_ms() > g_run.until; }

/**
 * Make a realm with nothing but the language and what scripts expect.
 * @param rt (JSRuntime*)
 * @return (JSContext*)
 */
static JSContext* realm(JSRuntime* rt) {
    static const struct {
        const char* name;
        JSNative fn;
        int length, magic;
    } all[] = {{"isPlainHostName", pac_name, 1, NAME_PLAIN},
               {"dnsDomainIs", pac_name, 2, NAME_IN_DOMAIN},
               {"localHostOrDomainIs", pac_name, 2, NAME_LOCAL},
               {"dnsDomainLevels", pac_name, 1, NAME_LEVELS},
               {"shExpMatch", pac_name, 2, NAME_FITS},
               {"isInNet", pac_name, 3, NAME_IN_NET},
               {"isInNetEx", pac_name, 2, NAME_IN_RANGE},
               {"dnsResolve", pac_dns, 1, DNS_RESOLVE},
               {"dnsResolveEx", pac_dns, 1, DNS_ALL},
               {"isResolvable", pac_dns, 1, DNS_CAN},
               {"isResolvableEx", pac_dns, 1, DNS_CAN_ALL},
               {"myIpAddress", pac_dns, 0, DNS_OWN},
               {"myIpAddressEx", pac_dns, 0, DNS_OWN_ALL},
               {"convert_addr", pac_convert, 1, 0},
               {"alert", pac_alert, 1, 0},
               {"weekdayRange", pac_range, 1, AT_WEEKDAY},
               {"dateRange", pac_range, 1, AT_DAY},
               {"timeRange", pac_range, 1, AT_HOUR}};

    JSContext* cx = js_context_new(rt);
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        js_set(cx, js_global(cx), str_c(all[i].name),
               js_function(cx, str_c(all[i].name), all[i].fn, all[i].length, all[i].magic, NULL));
    return cx;
}

/**
 * Run a script for the first time.
 * @param cx (JSContext*)
 * @param script (Str) UTF-8, or else taken for Latin-1
 * @return (void)
 */
static void begin(JSContext* cx, Str script) {
    Buf b = {0};
    if (str_starts(script, S("\xEF\xBB\xBF")))
        script = str_sub(script, 3, script.n);
    if (!utf8_valid(script))
        latin1_to_utf8((const u8*)script.p, script.n, &b);
    g_run.until = now_ms() + RUN_MS;
    if (js_is_exception(
            js_eval(cx, b.n ? buf_str(&b) : script, S("proxy script"), 1, JS_EVAL_SCRIPT)))
        js_take_exception(cx);
    buf_free(&b);
}

/**
 * Ask a script about an address and send what it says, if that is a text or null.
 * @param cx (JSContext*)
 * @param q (const PacAsk*)
 * @return (void)
 */
static void answer(JSContext* cx, const PacAsk* q) {
    Arena a            = {0};
    PacText said       = {.text = S("")};
    const JSValue v2[] = {js_string(cx, q->url), js_string(cx, q->host)};
    g_run.until        = now_ms() + RUN_MS;
    g_run.looks        = 0;
    const JSValue fn   = js_get(cx, js_global(cx), S("FindProxyForURL"));
    const JSValue v    = js_is_exception(fn) ? fn : js_call(cx, fn, JS_UNDEFINED, 2, v2);
    if (js_is_exception(v))
        js_take_exception(cx);
    else if (js_is_null(v) || js_is_string(v)) {
        const Str text = js_is_null(v) ? S("") : js_to_str(cx, v, &a);
        said.ok   = text.p && text.n <= TEXT_MOST && utf8_valid(text) && str_find_ch(text, 0) < 0;
        said.text = said.ok ? text : S("");
    }
    ipc_send(g_run.c, PAC_SAID, g_run.serial, &said);
    arena_free(&a);
}

/**
 * Read the time zone while that can still be read.
 * @return (void)
 */
void pac_before(void) {
    struct tm t;
    os_local_time(time(NULL), &t);
    gmtime_r(&(time_t){0}, &t);
    os_cpus();
    JSRuntime* rt = js_runtime_new();
    JSContext* cx = js_context_new(rt);
    js_eval(cx, S("new Date(0).getHours() + new Date(0).toLocaleString()"), S("before"), 1,
            JS_EVAL_SCRIPT);
    js_context_free(cx);
    js_runtime_free(rt);
}

/**
 * Run a script for the browser until that is gone.
 * @param c (IpcChannel*)
 * @return (void)
 */
void pac_run(IpcChannel* c) {
    JSRuntime* rt = js_runtime_new();
    JSContext* cx = realm(rt);
    IpcIncoming in;
    g_run.c = c;
    js_set_memory_limit(rt, HEAP_MOST);
    js_set_stack_limit(rt, STACK_MOST);
    js_set_interrupt(rt, too_long, NULL);
    while (ipc_recv(c, &in, -1) == IPC_GOT) {
        if (in.id == PAC_BEGIN)
            begin(cx, ((const PacBegin*)in.body)->script);
        else if (in.id == PAC_ASK) {
            Arena a        = {0};
            const PacAsk q = {arena_str(&a, ((const PacAsk*)in.body)->url),
                              arena_str(&a, ((const PacAsk*)in.body)->host)};
            g_run.serial   = in.serial;
            answer(cx, &q);
            arena_free(&a);
        }
    }
    js_context_free(cx);
    js_runtime_free(rt);
}

/**
 * Start a child with a script.
 * @param script (Str)
 * @return (void*) SbProcess, or NULL
 */
static void* start(Str script) {
    SbProcess* p = script.n <= NET_SCRIPT_MOST ? sandbox_start_ready(SB_PAC) : NULL;
    if (!p)
        return NULL;
    ipc_set_protocol(sandbox_channel(p), &pac_protocol);
    ipc_send(sandbox_channel(p), PAC_BEGIN, 0, &(PacBegin){script});
    return p;
}

/**
 * Ask a child about an address, and answer what it asks meanwhile.
 * @param s (void*) SbProcess
 * @param url (Str)
 * @param host (Str)
 * @param look_up (void (*)(void* ud, Str host, bool all, Buf* out))
 * @param ud (void*)
 * @param out (Buf*)
 * @return (int) as NetScripts.ask
 */
static int ask(void* s, Str url, Str host, void (*look_up)(void* ud, Str host, bool all, Buf* out),
               void* ud, Buf* out) {
    static u32 serial;
    IpcChannel* c   = sandbox_channel(s);
    const f64 until = now_ms() + TOTAL_MS;
    IpcIncoming in;
    if (url.n > TEXT_MOST || host.n > TEXT_MOST)
        return 0;
    if (!ipc_send(c, PAC_ASK, ++serial, &(PacAsk){url, host}))
        return -1;
    for (int looks = 0; now_ms() < until && looks <= LOOKS_MOST; looks++) {
        if (ipc_recv(c, &in, PATIENCE_MS) != IPC_GOT || in.serial != serial)
            return -1;
        if (in.id == PAC_SAID) {
            const PacText* t = in.body;
            buf_puts(out, t->ok ? t->text : S(""));
            return t->ok;
        }
        const PacLook* q = in.body;
        Buf is           = {0};
        look_up(ud, q->host, q->all, &is);
        const bool sent = ipc_send(c, PAC_ADDRESSES, serial,
                                   &(PacText){is.n > 0, is.n <= TEXT_MOST ? buf_str(&is) : S("")});
        buf_free(&is);
        if (!sent)
            return -1;
    }
    return -1;
}

/**
 * End a child.
 * @param s (void*) SbProcess
 * @return (void)
 */
static void end(void* s) { sandbox_end(s); }

static const NetScripts how = {start, ask, end};

/**
 * Have scripts that name proxies run in children from now on.
 * @return (bool) false: there is no program for them
 */
bool pac_install(void) {
    const bool can = sandbox_can_start(SB_PAC);
    net_use_scripts(can ? &how : NULL);
    return can;
}

/**
 * Return what pac_install has others use, for tests.
 * @return (const NetScripts*)
 */
const NetScripts* pac_scripts(void) { return &how; }
