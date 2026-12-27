#include "live.h"
#include "objc.h"
#include <dispatch/dispatch.h>
#include <dlfcn.h>

typedef void (^PathHandler)(void* path);

typedef struct NetworkCalls {
    void* (*create)(void);
    void (*handler)(void* monitor, PathHandler h);
    void (*queue)(void* monitor, dispatch_queue_t q);
    void (*start)(void* monitor);
    bool (*expensive)(void* path);
    bool (*constrained)(void* path);
} NetworkCalls;

static NetworkCalls calls;
static bool costly = true;

/**
 * Begin to watch the connection.
 * @return (bool) false when the system cannot tell
 */
static bool watch(void) {
    void* lib = dlopen("/System/Library/Frameworks/Network.framework/Network", RTLD_LAZY);
    if (!lib)
        return false;
    *(void**)&calls.create      = dlsym(lib, "nw_path_monitor_create");
    *(void**)&calls.handler     = dlsym(lib, "nw_path_monitor_set_update_handler");
    *(void**)&calls.queue       = dlsym(lib, "nw_path_monitor_set_queue");
    *(void**)&calls.start       = dlsym(lib, "nw_path_monitor_start");
    *(void**)&calls.expensive   = dlsym(lib, "nw_path_is_expensive");
    *(void**)&calls.constrained = dlsym(lib, "nw_path_is_constrained");
    void* m = calls.create && calls.handler && calls.queue && calls.start && calls.expensive &&
                      calls.constrained
                  ? calls.create()
                  : NULL;
    if (!m)
        return false;
    calls.queue(m, dispatch_get_main_queue());
    calls.handler(m, ^(void* path) {
      costly = calls.expensive(path) || calls.constrained(path);
      plat_wake();
    });
    calls.start(m);
    return true;
}

/**
 * Tell whether nothing is to be fetched now that the user is not waiting for.
 * @return (bool)
 */
bool plat_sparing(void) {
    static bool begun;
    if (!begun) {
        begun  = true;
        costly = watch();
    }
    return costly ||
           MSG(BOOL, MSG(id, CLS("NSProcessInfo"), "processInfo"), "isLowPowerModeEnabled");
}
