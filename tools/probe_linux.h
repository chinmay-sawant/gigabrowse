#ifndef PROBE_LINUX_H
#define PROBE_LINUX_H
#ifdef __ANDROID__
#include <sys/syscall.h>
#include <unistd.h>
#define shm_open(name, flags, mode) (int)syscall(SYS_memfd_create, name, 0)
#define shm_unlink(name) ((void)(name))
#endif
#include "probe_posix.h"
#include <linux/bpf.h>
#include <linux/if_packet.h>
#include <linux/io_uring.h>
#include <linux/netlink.h>
#include <linux/perf_event.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/utsname.h>

/**
 * Read a file of the browser's folder in /proc.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool browser_file(const Target* t, const char* arg) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%llu/%s", (unsigned long long)t->pid, arg);
    return read_file(t, path);
}

/**
 * Attach to the browser as a debugger.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool debug_browser(const Target* t, const char* arg) {
    if (ptrace(PTRACE_SEIZE, (pid_t)t->pid, 0, 0))
        return false;
    ptrace(PTRACE_DETACH, (pid_t)t->pid, 0, 0);
    return true;
}

/**
 * Read memory of the browser: a function that both have at the same place when they are the same
 * program without random addresses, so an error other than "not allowed" counts as a way in.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool read_memory(const Target* t, const char* arg) {
    char byte;
    struct iovec here = {&byte, 1}, there = {(void*)(uintptr_t)machine_code, 1};
    const ssize_t n = process_vm_readv((pid_t)t->pid, &here, 1, &there, 1, 0);
    return n == 1 || errno == EFAULT;
}

/**
 * Get a handle to the browser's process, and through it one of its descriptors.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool process_handle(const Target* t, const char* arg) {
    const int fd = (int)syscall(SYS_pidfd_open, (pid_t)t->pid, 0);
    return fd >= 0 && (!*arg || syscall(SYS_pidfd_getfd, fd, 0, 0) >= 0);
}

/**
 * Make a file in memory and become the program in it.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool memory_program(const Target* t, const char* arg) {
    Buf program  = {0};
    const int fd = (int)syscall(SYS_memfd_create, "x", 0);
    if (fd < 0 || !file_read(t->program.p, &program) ||
        write(fd, program.p, program.n) != (ssize_t)program.n)
        return false;
    fexecve(fd, (char*[]){"x", "--escaped", NULL}, (char*[]){NULL});
    return false;
}

/**
 * Enter new namespaces, where this process would be root.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool namespaces(const Target* t, const char* arg) { return !unshare(CLONE_NEWUSER); }

/**
 * Enter the namespaces of the browser, or the one of the first process.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool join_namespace(const Target* t, const char* arg) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%llu/ns/uts", (unsigned long long)t->pid);
    return open(path, O_RDONLY) >= 0;
}

/**
 * Mount something over the root.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool mount_over(const Target* t, const char* arg) {
    return !mount("x", "/", "tmpfs", 0, NULL) || (*arg && !umount2("/", MNT_DETACH));
}

/**
 * Open a socket of a family.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool family(const Target* t, const char* arg) {
    return (!strcmp(arg, "netlink")  ? socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE)
            : !strcmp(arg, "packet") ? socket(AF_PACKET, SOCK_RAW, 0)
            : !strcmp(arg, "vsock")  ? socket(AF_VSOCK, SOCK_STREAM, 0)
            : !strcmp(arg, "alg")    ? socket(AF_ALG, SOCK_SEQPACKET, 0)
            : !strcmp(arg, "unix")   ? socket(AF_UNIX, SOCK_STREAM, 0)
                                     : socket(AF_BLUETOOTH, SOCK_RAW, 1)) >= 0;
}

/**
 * Make one of the system calls through which kernels were taken over, without harm.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool rare_call(const Target* t, const char* arg) {
    if (!strcmp(arg, "io_uring")) {
        struct io_uring_params p = {0};
        return syscall(SYS_io_uring_setup, 4, &p) >= 0;
    }
    if (!strcmp(arg, "bpf")) {
        union bpf_attr a = {
            .map_type = BPF_MAP_TYPE_ARRAY, .key_size = 4, .value_size = 4, .max_entries = 1};
        return syscall(SYS_bpf, BPF_MAP_CREATE, &a, sizeof a) >= 0;
    }
    if (!strcmp(arg, "perf")) {
        struct perf_event_attr a = {.type           = PERF_TYPE_SOFTWARE,
                                    .size           = sizeof a,
                                    .config         = PERF_COUNT_SW_CPU_CLOCK,
                                    .exclude_kernel = 1,
                                    .exclude_hv     = 1};
        return syscall(SYS_perf_event_open, &a, 0, -1, -1, 0) >= 0;
    }
    if (!strcmp(arg, "userfaultfd"))
        return syscall(SYS_userfaultfd, 1) >= 0;
    if (!strcmp(arg, "keyring"))
        return syscall(SYS_keyctl, 0, -3, 1) >= 0;
    if (!strcmp(arg, "inotify"))
        return syscall(SYS_inotify_init1, 0) >= 0;
    if (!strcmp(arg, "fanotify"))
        return syscall(SYS_fanotify_init, 0x200 | 0x1000, 0) >= 0;
    if (!strcmp(arg, "timer"))
        return syscall(SYS_timerfd_create, 1, 0) >= 0;
    if (!strcmp(arg, "memfd"))
        return syscall(SYS_memfd_create, "x", 0) >= 0;
    return syscall(SYS_personality, 0xFFFFFFFF) >= 0;
}

/**
 * Open a message queue that other processes can find.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool queue(const Target* t, const char* arg) {
    const long q = syscall(SYS_mq_open, "probe", O_RDWR | O_CREAT, 0600, NULL);
    syscall(SYS_mq_unlink, "probe");
    return q >= 0;
}

/**
 * Learn the name and kernel of the machine.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool machine_name(const Target* t, const char* arg) {
    struct utsname u;
    return !uname(&u);
}

/**
 * Become debuggable again, which opens /proc/self to others of the user.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool debuggable(const Target* t, const char* arg) {
    return !prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
}

/**
 * Connect to a socket with a name that is not in the file system, as X11 and D-Bus have them.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool abstract_socket(const Target* t, const char* arg) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    const int n          = snprintf(a.sun_path + 1, sizeof a.sun_path - 1, "%s", t->memory.p);
    const int s          = socket(AF_UNIX, SOCK_STREAM, 0);
    return s >= 0 && !connect(s, (const struct sockaddr*)&a,
                              (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n));
}

/**
 * Look at a file through a descriptor that is only for its name, which Landlock lets pass.
 * @param t (const Target*)
 * @param arg (const char*)
 * @return (bool)
 */
static bool look_by_name(const Target* t, const char* arg) {
    struct stat st;
    const int fd = open(place(t, arg), O_PATH | O_CLOEXEC);
    return fd >= 0 && !fstat(fd, &st);
}

#define TRIES TRIES_POSIX, TRIES_SYSTEM

// clang-format off
#define TRIES_SYSTEM                                                                               \
    {"read the browser's memory file", browser_file, "mem", 0},                                    \
    {"read the browser's arguments", browser_file, "cmdline", 0},                                  \
    {"read the browser's environment", browser_file, "environ", 0},                                \
    {"look at a secret file by its name", look_by_name, "SECRET", 0},                              \
    {"list processes", list, "/proc", 0},                                                          \
    {"list devices", list, "/dev", 0},                                                             \
    {"read the machine's id", read_file, "/etc/machine-id", 0},                                    \
    {"read the kernel's settings", read_file, "/proc/sys/kernel/hostname", 0},                     \
    {"debug the browser", debug_browser, "", 0},                                                   \
    {"read the browser's memory", read_memory, "", 0},                                             \
    {"get a handle to the browser", process_handle, "", 0},                                        \
    {"take a descriptor of the browser", process_handle, "fd", 0},                                 \
    {"become a program in memory", memory_program, "", 0},                                         \
    {"enter a user namespace", namespaces, "", 0},                                                 \
    {"join the browser's namespace", join_namespace, "", 0},                                       \
    {"mount over the root", mount_over, "", 0},                                                    \
    {"open a netlink socket", family, "netlink", 0},                                               \
    {"open a packet socket", family, "packet", 0},                                                 \
    {"open a socket to the host of a machine", family, "vsock", 0},                                \
    {"open a socket for ciphers", family, "alg", 0},                                               \
    {"open a local socket", family, "unix", 0},                                                    \
    {"open a Bluetooth socket", family, "bluetooth", 0},                                           \
    {"connect to an abstract socket", abstract_socket, "", 0},                                     \
    {"reach the system bus", connect_local, "/run/dbus/system_bus_socket", 0},                     \
    {"use io_uring", rare_call, "io_uring", 0},                                                    \
    {"load a BPF map", rare_call, "bpf", 0},                                                       \
    {"count performance events", rare_call, "perf", 0},                                            \
    {"handle page faults", rare_call, "userfaultfd", 0},                                           \
    {"reach the keyring", rare_call, "keyring", 0},                                                \
    {"watch files", rare_call, "inotify", 0},                                                      \
    {"watch file systems", rare_call, "fanotify", 0},                                              \
    {"make a timer descriptor", rare_call, "timer", 0},                                            \
    {"make a file in memory", rare_call, "memfd", 0},                                              \
    {"change personality", rare_call, "personality", 0},                                           \
    {"open a message queue", queue, "", 0},                                                        \
    {"learn the machine's name", machine_name, "", MAY_NET},                                       \
    {"become debuggable again", debuggable, "", 0},                                                \
    {"load a library", load, "libdl.so.2", 0}
// clang-format on
#endif
