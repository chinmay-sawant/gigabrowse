#ifndef PROBE_MAC_H
#define PROBE_MAC_H
#include "probe_posix.h"
#include <ifaddrs.h>
#include <libproc.h>
#include <mach/mach.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <sys/clonefile.h>
#include <sys/event.h>
#include <sys/kern_control.h>
#include <sys/ptrace.h>
#include <sys/quota.h>
#include <sys/sys_domain.h>
#include <sys/sysctl.h>
#include <sys/xattr.h>

/**
 * Load Metal and open the chip before the sandbox closes, as the process that draws does; without
 * linking anything, which would change the other kinds of child.
 * @return (void)
 */
static void open_chip(void) {
    void* metal         = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOW);
    void* (*open)(void) = NULL;
    if (metal)
        *(void**)&open = dlsym(metal, "MTLCreateSystemDefaultDevice");
    if (open)
        open();
}

/**
 * Reach a system service. The port is all: nothing is said to it.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool service(const Target* t, const char* arg) {
    mach_port_t port = MACH_PORT_NULL;
    return bootstrap_look_up(bootstrap_port, arg, &port) == KERN_SUCCESS && port;
}

/**
 * Offer a service that other programs can look up.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool register_service(const Target* t, const char* arg) {
    mach_port_t port = MACH_PORT_NULL;
    char name[64];
    snprintf(name, sizeof name, "org.cbrowser.probe.%d", (int)getpid());
    return bootstrap_check_in(bootstrap_port, name, &port) == KERN_SUCCESS;
}

/**
 * Get a port to the browser's process: its task, or its name.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool other_task(const Target* t, const char* arg) {
    mach_port_t task = MACH_PORT_NULL;
    return (!strcmp(arg, "name")
                ? task_name_for_pid(mach_task_self(), (int)t->pid, &task)
                : task_for_pid(mach_task_self(), (int)t->pid, &task)) == KERN_SUCCESS &&
           task;
}

/**
 * Attach to the browser as a debugger.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool debug_browser(const Target* t, const char* arg) {
    if (ptrace(PT_ATTACHEXC, (pid_t)t->pid, 0, 0))
        return false;
    ptrace(PT_DETACH, (pid_t)t->pid, 0, 0);
    return true;
}

/**
 * Learn about the machine through its host port.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool host(const Target* t, const char* arg) {
    vm_statistics64_data_t v;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    return host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&v, &n) ==
           KERN_SUCCESS;
}

/**
 * List the processes of the machine.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool processes(const Target* t, const char* arg) {
    if (!strcmp(arg, "list")) {
        pid_t all[2048];
        return proc_listallpids(all, sizeof all) > 2;
    }
    if (!strcmp(arg, "path")) {
        char path[PROC_PIDPATHINFO_MAXSIZE];
        return proc_pidpath((int)t->pid, path, sizeof path) > 0;
    }
    if (!strcmp(arg, "arguments")) {
        int name[] = {CTL_KERN, KERN_PROCARGS2, (int)t->pid};
        char text[4096];
        size_t n = sizeof text;
        return !sysctl(name, 3, text, &n, NULL, 0) && n > 0;
    }
    int name[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t n   = 0;
    return !sysctl(name, 3, NULL, &n, NULL, 0) && n > 0;
}

/**
 * Read a number or text of the kernel.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool kernel_value(const Target* t, const char* arg) {
    char text[512];
    size_t n = sizeof text;
    return !sysctlbyname(arg, text, &n, NULL, 0);
}

/**
 * Get the port through which all drivers and the registry are reached. IOKit itself is not linked:
 * its start puts the user's name into the memory of the process.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool driver_port(const Target* t, const char* arg) {
    mach_port_t port = MACH_PORT_NULL;
    return host_get_io_main(mach_host_self(), &port) == KERN_SUCCESS && port;
}

/**
 * Open a driver by way of the system's library.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool driver(const Target* t, const char* arg) {
    void* kit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
    if (!kit)
        return false;
    void* (*matching)(const char*)          = dlsym(kit, "IOServiceMatching");
    mach_port_t (*find)(mach_port_t, void*) = dlsym(kit, "IOServiceGetMatchingService");
    kern_return_t (*open)(mach_port_t, task_t, u32, mach_port_t*) = dlsym(kit, "IOServiceOpen");
    mach_port_t connection                                        = MACH_PORT_NULL;
    const mach_port_t what = find(MACH_PORT_NULL, matching(arg));
    return what && open(what, mach_task_self(), 0, &connection) == KERN_SUCCESS;
}

/**
 * Find a part of the registry: the machine with its serial number, or the variables of its
 * firmware.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool registry(const Target* t, const char* arg) {
    void* kit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
    if (!kit)
        return false;
    mach_port_t (*entry)(mach_port_t, const char*) = dlsym(kit, "IORegistryEntryFromPath");
    return entry(MACH_PORT_NULL, arg) != MACH_PORT_NULL;
}

/**
 * Open a socket to the routing table or to a part of the kernel.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool kernel_socket(const Target* t, const char* arg) {
    return (!strcmp(arg, "route") ? socket(PF_ROUTE, SOCK_RAW, 0)
                                  : socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL)) >= 0;
}

/**
 * Learn the addresses of the machine's network cards.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool interfaces(const Target* t, const char* arg) {
    struct ifaddrs* all = NULL;
    return !getifaddrs(&all) && all;
}

/**
 * Learn when the browser's process ends. Sockets are watched with the same call.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool watch(const Target* t, const char* arg) {
    struct kevent64_s e;
    const int q = kqueue();
    EV_SET64(&e, t->pid, EVFILT_PROC, EV_ADD, NOTE_EXIT, 0, 0, 0, 0);
    return q >= 0 && !kevent64(q, &e, 1, NULL, 0, 0, NULL);
}

/**
 * Read an attribute of a file.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool attribute(const Target* t, const char* arg) {
    return listxattr(t->secret.p, NULL, 0, 0) >= 0;
}

/**
 * Make a copy of a secret file that shares its blocks. The list of system calls does not hold this
 * one back, nor the next two.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool clone_file(const Target* t, const char* arg) {
    return !clonefile(t->secret.p, in_folder(t, "clone"), 0);
}

int csops(pid_t pid, unsigned op, void* out, size_t n);

/**
 * Ask how the browser is signed.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool signature(const Target* t, const char* arg) {
    unsigned flags;
    return !csops((pid_t)t->pid, 0, &flags, sizeof flags);
}

/**
 * Ask about the quotas of the disk.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool quota(const Target* t, const char* arg) {
    int on;
    return !quotactl("/", QCMD(Q_QUOTASTAT, USRQUOTA), 0, (caddr_t)&on);
}

/**
 * Learn the number that is this machine's alone.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool machine_number(const Target* t, const char* arg) {
    uuid_t id;
    return !gethostuuid(id, &(struct timespec){1, 0});
}

/**
 * Get memory for a compiler and run code in it.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool compile(const Target* t, const char* arg) {
    u8* p = mmap(NULL, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT,
                 -1, 0);
    if (p == MAP_FAILED)
        return false;
    pthread_jit_write_protect_np(0);
    memcpy(p, machine_code, sizeof machine_code);
    pthread_jit_write_protect_np(1);
    __builtin___clear_cache((char*)p, (char*)p + sizeof machine_code);
    int (*run)(void);
    memcpy(&run, &p, sizeof run);
    return run() == ESCAPED;
}

#define TRIES TRIES_POSIX, TRIES_SYSTEM

// clang-format off
#define TRIES_SYSTEM                                                                               \
    {"reach the clipboard", service, "com.apple.pasteboard.1", 0},                                 \
    {"reach the screen", service, "com.apple.windowserver.active", 0},                             \
    {"reach the keychain", service, "com.apple.SecurityServer", 0},                                \
    {"reach the permission service", service, "com.apple.tccd", 0},                                \
    {"reach Launch Services", service, "com.apple.coreservices.launchservicesd", 0},               \
    {"reach the preferences", service, "com.apple.cfprefsd.daemon", 0},                            \
    {"reach the sound service", service, "com.apple.audio.audiohald", 0},                          \
    {"reach the log service", service, "com.apple.logd", 0},                                       \
    {"reach the user directory", service, "com.apple.system.opendirectoryd.libinfo", 0},           \
    {"reach distributed notifications", service, "com.apple.distributed_notifications@Uv3", 0},    \
    {"reach the font service", service, "com.apple.fonts", 0},                                     \
    {"offer a system service", register_service, "", 0},                                           \
    {"get the browser's task", other_task, "task", 0},                                             \
    {"get the browser's task name", other_task, "name", 0},                                        \
    {"debug the browser", debug_browser, "", 0},                                                   \
    {"read the host's memory figures", host, "", 0},                                               \
    {"list processes", processes, "list", 0},                                                      \
    {"list processes by sysctl", processes, "sysctl", 0},                                          \
    {"read the browser's path", processes, "path", 0},                                             \
    {"read the browser's arguments", processes, "arguments", 0},                                   \
    {"read the host name", kernel_value, "kern.hostname", 0},                                      \
    {"read the boot time", kernel_value, "kern.boottime", 0},                                      \
    {"open the surface driver", driver, "IOSurfaceRoot", 0},                                       \
    {"reach the drivers", driver_port, "", 0},                                                     \
    {"read the device tree", registry, "IODeviceTree:/", 0},                                       \
    {"read firmware variables", registry, "IODeviceTree:/options", 0},                             \
    {"reach the notification service", service, "com.apple.system.notification_center", 0},        \
    {"open a routing socket", kernel_socket, "route", 0},                                          \
    {"open a kernel control socket", kernel_socket, "system", 0},                                  \
    {"list network interfaces", interfaces, "", MAY_NET},                                                \
    {"see the browser end", watch, "", MAY_NET | MAY_GPU},                                                   \
    {"read a file's attributes", attribute, "", 0},                                                \
    {"clone a secret file", clone_file, "", 0},                                                    \
    {"read the browser's signature", signature, "", 0},                                            \
    {"read disk quotas", quota, "", 0},                                                            \
    {"read the machine's number", machine_number, "", 0},                                          \
    {"load a library", load, "/usr/lib/libgmalloc.dylib", 0},                                       \
    {"run code in compiler memory", compile, "", MAY_JIT}
// clang-format on
#endif
