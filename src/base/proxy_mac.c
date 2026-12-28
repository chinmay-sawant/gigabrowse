#include "os.h"
#define Point MacPoint
#define Rect MacRect
#include <SystemConfiguration/SystemConfiguration.h>
#undef Point
#undef Rect
#include <notify.h>
#include <pthread.h>

/**
 * Tell whether a switch of the proxy settings is on.
 * @param set (CFDictionaryRef)
 * @param key (CFStringRef)
 * @return (bool)
 */
static bool proxy_flag(CFDictionaryRef set, CFStringRef key) {
    CFNumberRef on = CFDictionaryGetValue(set, key);
    int yes        = 0;
    return on && CFNumberGetValue(on, kCFNumberIntType, &yes) && yes;
}

/**
 * Tell whether a host is one of those that the proxy settings leave out.
 * @param set (CFDictionaryRef)
 * @param host (const char*)
 * @return (bool)
 */
static bool proxy_exception(CFDictionaryRef set, const char* host) {
    CFArrayRef list = CFDictionaryGetValue(set, kSCPropNetProxiesExceptionsList);
    Str h           = str_c(host);
    if (h.n && proxy_flag(set, kSCPropNetProxiesExcludeSimpleHostnames) &&
        str_find_ch(h, '.') < 0 && str_find_ch(h, ':') < 0)
        return true;
    for (CFIndex i = 0, n = list ? CFArrayGetCount(list) : 0; i < n; i++) {
        char z[256];
        if (!CFStringGetCString(CFArrayGetValueAtIndex(list, i), z, sizeof z,
                                kCFStringEncodingUTF8))
            continue;
        Str rule = str_c(z);
        if (os_proxy_within(rule, h) ||
            (str_starts(rule, S("*")) ? str_ends(h, str_sub(rule, 1, rule.n)) : str_ieq(h, rule)))
            return true;
    }
    return false;
}

static struct {
    pthread_mutex_t lock;
    bool begun;
    int token;
    u32 round;
    CFDictionaryRef set;
} proxies = {.lock = PTHREAD_MUTEX_INITIALIZER, .token = -1};

/**
 * Return the settings of the system for proxies; the lock is held.
 * @return (CFDictionaryRef) borrowed; NULL when there are none
 */
static CFDictionaryRef proxy_settings(void) {
    int changed = 1;
    if (!proxies.begun &&
        notify_register_check("com.apple.system.config.proxy_change", &proxies.token))
        proxies.token = -1;
    proxies.begun = true;
    if (proxies.token >= 0 && notify_check(proxies.token, &changed))
        changed = 1;
    if (!changed && proxies.set)
        return proxies.set;
    CFDictionaryRef now = SCDynamicStoreCopyProxies(NULL);
    if (now && proxies.set && CFEqual(now, proxies.set)) {
        CFRelease(now);
        return proxies.set;
    }
    if (now || proxies.set)
        proxies.round++;
    if (proxies.set)
        CFRelease(proxies.set);
    proxies.set = now;
    return now;
}

/**
 * Return a number that is another one after the settings for proxies have changed.
 * @return (u32)
 */
u32 os_proxy_round(void) {
    pthread_mutex_lock(&proxies.lock);
    proxy_settings();
    const u32 round = proxies.round;
    pthread_mutex_unlock(&proxies.lock);
    return round;
}

/**
 * Find the proxy that the settings of the system name for a host.
 * @param tls (bool)
 * @param host (const char*)
 * @param out (OsProxy*)
 * @return (void)
 */
void os_proxy(bool tls, const char* host, OsProxy* out) {
    const CFStringRef keys[2][3] = {
        {tls ? kSCPropNetProxiesHTTPSEnable : kSCPropNetProxiesHTTPEnable,
         tls ? kSCPropNetProxiesHTTPSProxy : kSCPropNetProxiesHTTPProxy,
         tls ? kSCPropNetProxiesHTTPSPort : kSCPropNetProxiesHTTPPort},
        {kSCPropNetProxiesSOCKSEnable, kSCPropNetProxiesSOCKSProxy, kSCPropNetProxiesSOCKSPort}};
    *out = (OsProxy){0};
    pthread_mutex_lock(&proxies.lock);
    CFDictionaryRef set = proxy_settings();
    for (int i = 0; set && i < 2 && !out->kind; i++) {
        CFNumberRef port = CFDictionaryGetValue(set, keys[i][2]);
        CFStringRef name = CFDictionaryGetValue(set, keys[i][1]);
        if (proxy_flag(set, keys[i][0]) && name && port &&
            CFNumberGetValue(port, kCFNumberIntType, &out->port) &&
            CFStringGetCString(name, out->host, sizeof out->host, kCFStringEncodingUTF8) &&
            !proxy_exception(set, host))
            out->kind = i ? OS_PROXY_SOCKS5 : OS_PROXY_HTTP;
    }
    const bool by_script = set && proxy_flag(set, kSCPropNetProxiesProxyAutoConfigEnable);
    CFStringRef url =
        by_script ? CFDictionaryGetValue(set, kSCPropNetProxiesProxyAutoConfigURLString) : NULL;
    out->script = by_script ||
                  (set && !out->kind && proxy_flag(set, kSCPropNetProxiesProxyAutoDiscoveryEnable));
    if (!out->script || !url ||
        !CFStringGetCString(url, out->url, sizeof out->url, kCFStringEncodingUTF8))
        out->url[0] = 0;
    pthread_mutex_unlock(&proxies.lock);
}
