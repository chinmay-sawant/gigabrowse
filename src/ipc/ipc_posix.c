#if !defined(_WIN32)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "internal.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef MSG_CMSG_CLOEXEC
#define MSG_CMSG_CLOEXEC 0
#endif

enum { SOCKET_BUFFER = 256 << 10, HANDLE_ROOM = 16 };

/**
 * Move a descriptor out of the places of stdin, stdout and stderr, which are free when a program
 * was started without them: what anybody prints would go into the channel.
 * @param fd (int)
 * @return (int)
 */
static int above_standard(int fd) {
    if (fd < 0 || fd > STDERR_FILENO)
        return fd;
    const int moved = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    close(fd);
    return moved;
}

/**
 * Make two connected sockets that neither survive an exec nor raise SIGPIPE.
 * @param out (IpcHandle[2])
 * @return (bool)
 */
bool ipc_pair(IpcHandle out[2]) {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds))
        return false;
    fds[0] = above_standard(fds[0]);
    fds[1] = above_standard(fds[1]);
    if (fds[0] < 0 || fds[1] < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    for (int i = 0; i < 2; i++) {
        const int size = SOCKET_BUFFER;
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        fcntl(fds[i], F_SETFL, O_NONBLOCK);
        setsockopt(fds[i], SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
        setsockopt(fds[i], SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
#ifdef SO_NOSIGPIPE
        const int on = 1;
        setsockopt(fds[i], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        out[i] = fds[i];
    }
    return true;
}

/**
 * A socket needs nothing around it.
 * @param h (IpcHandle)
 * @return (IpcHandle)
 */
IpcHandle ipc_sys_open(IpcHandle h) { return h; }

/**
 * Close one end.
 * @param h (IpcHandle)
 * @return (void)
 */
void ipc_sys_shut(IpcHandle h) { close((int)h); }

/**
 * Tell a full or empty socket from a dead one after a call has failed.
 * @return (SysIo)
 */
static SysIo after_failure(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ? SYS_WOULD_WAIT
                                                                       : SYS_CLOSED;
}

/**
 * Write what fits, with a descriptor beside the first byte.
 * @param h (IpcHandle)
 * @param p (const void*)
 * @param n (size_t*)
 * @param pass (IpcHandle)
 * @return (SysIo)
 */
SysIo ipc_sys_write(IpcHandle h, const void* p, size_t* n, IpcHandle pass) {
    _Alignas(struct cmsghdr) char room[CMSG_SPACE(sizeof(int))] = {0};
    struct iovec part   = {.iov_base = (void*)p, .iov_len = *n};
    struct msghdr m     = {.msg_iov = &part, .msg_iovlen = 1};
    const int passed_fd = (int)pass;
    if (pass != IPC_NO_HANDLE) {
        m.msg_control         = room;
        m.msg_controllen      = sizeof room;
        struct cmsghdr* extra = CMSG_FIRSTHDR(&m);
        extra->cmsg_level     = SOL_SOCKET;
        extra->cmsg_type      = SCM_RIGHTS;
        extra->cmsg_len       = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(extra), &passed_fd, sizeof passed_fd);
    }
    ssize_t went;
    do
        went = sendmsg((int)h, &m, MSG_DONTWAIT | MSG_NOSIGNAL);
    while (went < 0 && errno == EINTR);
    *n = went > 0 ? (size_t)went : 0;
    return went < 0 ? after_failure() : SYS_DONE;
}

/**
 * Collect the descriptors of a received message, closing those beyond the limit.
 * @param m (struct msghdr*)
 * @param handles (IpcHandle*)
 * @param count (int*)
 * @return (void)
 */
static void collect(struct msghdr* m, IpcHandle* handles, int* count) {
    for (struct cmsghdr* extra = CMSG_FIRSTHDR(m); extra; extra = CMSG_NXTHDR(m, extra)) {
        if (extra->cmsg_level != SOL_SOCKET || extra->cmsg_type != SCM_RIGHTS)
            continue;
        const size_t bytes = extra->cmsg_len - CMSG_LEN(0);
        for (size_t at = 0; at + sizeof(int) <= bytes; at += sizeof(int)) {
            int fd;
            memcpy(&fd, CMSG_DATA(extra) + at, sizeof fd);
            if (*count < IPC_HANDLES_MAX)
                handles[*count] = fd;
            else
                close(fd);
            ++*count;
        }
    }
}

/**
 * Read what is there, up to *n bytes, and the descriptors beside it.
 * @param h (IpcHandle)
 * @param p (void*)
 * @param n (size_t*)
 * @param handles (IpcHandle*)
 * @param nhandles (int*)
 * @return (SysIo)
 */
SysIo ipc_sys_read(IpcHandle h, void* p, size_t* n, IpcHandle* handles, int* nhandles) {
    _Alignas(struct cmsghdr) char room[CMSG_SPACE(sizeof(int) * HANDLE_ROOM)];
    struct iovec part = {.iov_base = p, .iov_len = *n};
    struct msghdr m   = {
          .msg_iov = &part, .msg_iovlen = 1, .msg_control = room, .msg_controllen = sizeof room};
    ssize_t got;
    do
        got = recvmsg((int)h, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    while (got < 0 && errno == EINTR);
    if (got < 0)
        return after_failure();
    collect(&m, handles, nhandles);
    *n = (size_t)got;
    return got ? SYS_DONE : SYS_CLOSED;
}

/**
 * Wait for the socket; true when there is something to do.
 * @param h (IpcHandle)
 * @param or_write (bool)
 * @param timeout_ms (int)
 * @return (bool)
 */
bool ipc_sys_wait(IpcHandle h, bool or_write, int timeout_ms) {
    struct pollfd p = {.fd = (int)h, .events = (short)(POLLIN | (or_write ? POLLOUT : 0))};
    return poll(&p, 1, timeout_ms) > 0;
}

/**
 * Close a descriptor.
 * @param h (IpcHandle)
 * @return (void)
 */
void ipc_sys_close(IpcHandle h) { close((int)h); }

/**
 * Copy a descriptor, so that the owner may close its own while the copy is still queued.
 * @param h (IpcHandle)
 * @param process (IpcHandle)
 * @param copy (IpcHandle*)
 * @param name (u64*)
 * @return (bool)
 */
bool ipc_sys_give(IpcHandle h, IpcHandle process, IpcHandle* copy, u64* name) {
    *copy = fcntl((int)h, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    return *copy >= 0;
}

/**
 * Tell whether a copy has to stay open until the other side has its own. macOS now and then takes
 * a local socket for garbage that is only on its way through another one, and shuts it down.
 * @param h (IpcHandle)
 * @return (bool)
 */
bool ipc_sys_keeps(IpcHandle h) {
#if defined(__APPLE__)
    struct stat st;
    return !fstat((int)h, &st) && S_ISSOCK(st.st_mode);
#else
    UNUSED(h);
    return false;
#endif
}

#if defined(__linux__)
/**
 * Make memory of a fixed size with one descriptor for the other process.
 * @param n (size_t)
 * @param peer_writes (bool)
 * @param own (int*)
 * @return (int)
 */
static int new_memory(size_t n, bool peer_writes, int* own) {
    const int fd =
        above_standard((int)syscall(SYS_memfd_create, "shared", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (fd < 0 || ftruncate(fd, (off_t)n) ||
        fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | (peer_writes ? F_SEAL_SEAL : 0))) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    *own = fd;
    return fd;
}

/**
 * Take the right to write away from everybody who has not mapped the memory yet.
 * @param fd (int)
 * @return (bool)
 */
static bool finish_read_only(int fd) {
    return !fcntl(fd, F_ADD_SEALS, F_SEAL_FUTURE_WRITE | F_SEAL_SEAL);
}
#else
/**
 * Make memory of a fixed size with one descriptor for the other process. The size of this kind can
 * be set only once.
 * @param n (size_t)
 * @param peer_writes (bool)
 * @param own (int*)
 * @return (int)
 */
static int new_memory(size_t n, bool peer_writes, int* own) {
    static atomic_uint counter;
    char name[32];
    snprintf(name, sizeof name, "/cb.%x.%x", (unsigned)getpid(), atomic_fetch_add(&counter, 1));
    *own = above_standard(shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600));
    if (*own < 0)
        return -1;
    const int peer = ftruncate(*own, (off_t)n)
                         ? -1
                         : above_standard(shm_open(name, peer_writes ? O_RDWR : O_RDONLY, 0600));
    shm_unlink(name);
    if (peer < 0)
        close(*own);
    else
        fcntl(peer, F_SETFD, FD_CLOEXEC);
    return peer;
}

/**
 * Nothing is left to do here: the descriptor was opened for reading only.
 * @param fd (int)
 * @return (bool)
 */
static bool finish_read_only(int fd) { return true; }
#endif

/**
 * Make zeroed memory that one other process can map.
 * @param s (IpcShm*)
 * @param n (size_t)
 * @param peer_writes (bool)
 * @return (bool)
 */
bool ipc_shm_new(IpcShm* s, size_t n, bool peer_writes) {
    int own        = -1;
    const int peer = n ? new_memory(n, peer_writes, &own) : -1;
    if (peer < 0)
        return false;
    void* p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, own, 0);
    if (own != peer)
        close(own);
    if (p == MAP_FAILED || (!peer_writes && !finish_read_only(peer))) {
        close(peer);
        return false;
    }
    *s = (IpcShm){.p = p, .n = n, .peer = peer};
    return true;
}

/**
 * Map a file for reading, with a descriptor for the other process that can do no more.
 * @param s (IpcShm*)
 * @param path (const char*)
 * @return (bool)
 */
bool ipc_shm_file(IpcShm* s, const char* path) {
    struct stat st;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    void* p      = MAP_FAILED;
    if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0)
        p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    *s = (IpcShm){.p = p, .n = (size_t)st.st_size, .peer = fd};
    return true;
}

/**
 * Map memory that came with a message. Only the broker makes any, so its word for the size is good.
 * @param s (IpcShm*)
 * @param from (const IpcShared*)
 * @param write (bool)
 * @return (bool)
 */
bool ipc_shm_open(IpcShm* s, const IpcShared* from, bool write) {
    if (from->h == IPC_NO_HANDLE)
        return false;
    void* p =
        mmap(NULL, from->size, PROT_READ | (write ? PROT_WRITE : 0), MAP_SHARED, (int)from->h, 0);
    if (p == MAP_FAILED)
        return false;
    *s = (IpcShm){.p = p, .n = from->size, .peer = IPC_NO_HANDLE};
    return true;
}

/**
 * Unmap the memory; it goes once the other process lets go of it too.
 * @param s (IpcShm*)
 * @return (void)
 */
void ipc_shm_free(IpcShm* s) {
    if (s->p)
        munmap(s->p, s->n);
    if (s->p && s->peer != IPC_NO_HANDLE)
        close((int)s->peer);
    *s = (IpcShm){.peer = IPC_NO_HANDLE};
}
#endif
