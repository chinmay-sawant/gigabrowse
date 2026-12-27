#include "../../net/proxy_server.h"
#undef CHECK
#include "kit.h"

/**
 * Return the port of the proxy, which is started when it is asked for first.
 * @return (int)
 */
int proxy_port(void) {
    if (!g_proxy.s.port)
        proxy_start();
    return g_proxy.s.port;
}

/**
 * Have the proxy work, or not.
 * @param how (ProxyWay)
 * @return (void)
 */
void proxy_does(ProxyWay how) {
    static const ProxyMode modes[] = {PROXY_WORKS, PROXY_SILENT, PROXY_ASKS};
    atomic_store(&g_proxy.mode, modes[how]);
}

/**
 * Return how many connections the proxy has made to servers.
 * @return (int)
 */
int proxy_made(void) { return atomic_load(&g_proxy.out); }

/**
 * Return the server that the proxy was asked for last.
 * @return (const char*)
 */
const char* proxy_asked_for(void) { return text(STR_FMT, STR_ARG(proxy_last())); }
