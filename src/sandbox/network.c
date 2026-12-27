#include "internal.h"
#include "net.h"
#include <pthread.h>
#include <stdatomic.h>

static pthread_t g_starter;
static atomic_bool g_early;

/**
 * Thread that starts a process. It has no directory.
 * @param arg (void*)
 * @return (void*) SbProcess, or NULL
 */
static void* starter(void* arg) { return sandbox_start(SB_NETWORK, S("")); }

/**
 * Return a process that is on its way.
 * @return (void*) SbProcess, or NULL
 */
static void* start(void) {
    void* p = NULL;
    if (atomic_exchange(&g_early, false))
        pthread_join(g_starter, &p);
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
 * @return (bool) false: there is no program for it
 */
bool network_install(void) {
    static const NetProcess how = {start, ready, channel, number, end};
    if (!sandbox_can_start(SB_NETWORK))
        return false;
    net_use_process(&how);
    if (!atomic_load(&g_early) && !pthread_create(&g_starter, NULL, starter, NULL))
        atomic_store(&g_early, true);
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
