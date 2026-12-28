#include "internal.h"
#include "net.h"
#include <pthread.h>
#include <stdatomic.h>

static pthread_t g_starter;
static u64 g_settings;
static atomic_bool g_early;

/**
 * Thread that starts a process.
 * @param arg (void*)
 * @return (void*) SbProcess, or NULL
 */
static void* starter(void* arg) { return sandbox_start(SB_NETWORK, S("")); }

/**
 * Thread that brings the process that was already started; the other way to have an early one.
 * @param arg (void*) SbProcess*
 * @return (void*) it
 */
static void* bringer(void* arg) { return arg; }

/**
 * Return a process that is on its way, unless it would look names up as they no longer are.
 * @return (void*) SbProcess, or NULL
 */
static void* start(void) {
    void* p = NULL;
    if (atomic_exchange(&g_early, false))
        pthread_join(g_starter, &p);
    if (p && sb_sys_settings() != g_settings) {
        sandbox_end(p);
        p = NULL;
    }
    return p ? p : starter(NULL);
}

/**
 * Look whether it has entered its sandbox.
 * @param p (void*)
 * @return (int) 1: yes; 0: not yet; -1: it will not
 */
static int ready(void* p) {
    if (sandbox_ready(p, 0))
        return 1;
    return sandbox_ended(p) || *ipc_why(sandbox_channel(p)) || sandbox_layers(p) ? -1 : 0;
}

/**
 * Return the channel to a process.
 * @param p (void*)
 * @return (IpcChannel*)
 */
static IpcChannel* channel(void* p) { return sandbox_channel(p); }

/**
 * Return the number of a process.
 * @param p (void*)
 * @return (i64)
 */
static i64 number(void* p) { return sandbox_pid(p); }

/**
 * End a process.
 * @param p (void*)
 * @return (void)
 */
static void end(void* p) { sandbox_end(p); }

/**
 * Have each Net that is made from now on keep its connections in a process of its own.
 * @return (bool) false: there is no program for it, or nothing that would confine it
 */
bool network_install(void) {
    static NetProcess how = {.start    = start,
                             .ready    = ready,
                             .channel  = channel,
                             .number   = number,
                             .end      = end,
                             .settings = sb_sys_settings};
    if (!sandbox_can_start(SB_NETWORK))
        return false;
    if (!atomic_load(&g_early)) {
        g_settings       = sb_sys_settings();
        SbProcess* first = sb_sys_may_fail ? sandbox_start_ready(SB_NETWORK) : NULL;
        if (sb_sys_may_fail && !first)
            return false;
        if (!pthread_create(&g_starter, NULL, first ? bringer : starter, first))
            atomic_store(&g_early, true);
        else
            sandbox_end(first);
    }
    how.finds_less = sb_sys_finds_less;
    net_use_process(&how);
    return true;
}

/**
 * Leave the connections of each new Net in this process.
 * @return (void)
 */
void network_uninstall(void) {
    net_use_process(NULL);
    if (atomic_load(&g_early))
        sandbox_end(start());
}
