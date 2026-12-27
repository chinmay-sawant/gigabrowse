#if defined(_WIN32)
#include "internal.h"
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>

enum { PIPE_BYTES = 256 << 10, BLOCK = 64 << 10 };

typedef struct Pipe {
    HANDLE h;
    OVERLAPPED in, out;
    bool waiting, writing;
    char block[BLOCK];
} Pipe;

/**
 * Make the two ends of a pipe under a name nobody can guess, which is gone at once.
 * @param out (IpcHandle[2])
 * @return (bool)
 */
bool ipc_pair(IpcHandle out[2]) {
    u64 name[2];
    char path[80];
    SECURITY_ATTRIBUTES inherited = {.nLength = sizeof inherited, .bInheritHandle = TRUE};
    if (BCryptGenRandom(NULL, (PUCHAR)name, sizeof name, BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return false;
    snprintf(path, sizeof path, "\\\\.\\pipe\\cb.%016llx%016llx", (unsigned long long)name[0],
             (unsigned long long)name[1]);
    const HANDLE broker = CreateNamedPipeA(
        path, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, PIPE_BYTES,
        PIPE_BYTES, 0, NULL);
    if (broker == INVALID_HANDLE_VALUE)
        return false;
    const HANDLE child =
        CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, &inherited, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);
    if (child == INVALID_HANDLE_VALUE) {
        CloseHandle(broker);
        return false;
    }
    out[0] = (IpcHandle)broker;
    out[1] = (IpcHandle)child;
    return true;
}

/**
 * Prepare one end for reading and writing without waiting.
 * @param h (IpcHandle)
 * @return (IpcHandle)
 */
IpcHandle ipc_sys_open(IpcHandle h) {
    Pipe* p       = xcalloc(1, sizeof *p);
    p->h          = (HANDLE)h;
    p->in.hEvent  = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->out.hEvent = CreateEventW(NULL, TRUE, TRUE, NULL);
    return (IpcHandle)p;
}

/**
 * Close one end, waiting until Windows no longer uses our memory for it.
 * @param h (IpcHandle)
 * @return (void)
 */
void ipc_sys_shut(IpcHandle h) {
    Pipe* p = (Pipe*)h;
    DWORD n;
    CancelIoEx(p->h, NULL);
    if (p->waiting)
        GetOverlappedResult(p->h, &p->in, &n, TRUE);
    if (p->writing)
        GetOverlappedResult(p->h, &p->out, &n, TRUE);
    CloseHandle(p->h);
    CloseHandle(p->in.hEvent);
    CloseHandle(p->out.hEvent);
    free(p);
}

/**
 * Tell whether the last write is over; *io says how it went.
 * @param p (Pipe*)
 * @param io (SysIo*)
 * @return (bool)
 */
static bool written(Pipe* p, SysIo* io) {
    DWORD n;
    *io = SYS_DONE;
    if (!p->writing)
        return true;
    if (GetOverlappedResult(p->h, &p->out, &n, FALSE)) {
        p->writing = false;
        return true;
    }
    if (GetLastError() == ERROR_IO_INCOMPLETE)
        *io = SYS_WOULD_WAIT;
    else {
        p->writing = false;
        *io        = SYS_CLOSED;
    }
    return false;
}

/**
 * Take a copy of a block and have it written. Handles never travel this way.
 * @param h (IpcHandle)
 * @param bytes (const void*)
 * @param n (size_t*)
 * @param pass (IpcHandle)
 * @return (SysIo)
 */
SysIo ipc_sys_write(IpcHandle h, const void* bytes, size_t* n, IpcHandle pass) {
    Pipe* p        = (Pipe*)h;
    const DWORD go = (DWORD)MIN(*n, (size_t)BLOCK);
    SysIo io;
    *n = 0;
    if (!written(p, &io))
        return io;
    memcpy(p->block, bytes, go);
    ResetEvent(p->out.hEvent);
    if (!WriteFile(p->h, p->block, go, NULL, &p->out) && GetLastError() != ERROR_IO_PENDING)
        return SYS_CLOSED;
    p->writing = true;
    *n         = go;
    return SYS_DONE;
}

/**
 * Read what is there, up to *n bytes.
 * @param h (IpcHandle)
 * @param to (void*)
 * @param n (size_t*)
 * @param handles (IpcHandle*)
 * @param nhandles (int*)
 * @return (SysIo)
 */
SysIo ipc_sys_read(IpcHandle h, void* to, size_t* n, IpcHandle* handles, int* nhandles) {
    Pipe* p         = (Pipe*)h;
    const DWORD cap = (DWORD)MIN(*n, (size_t)PIPE_BYTES);
    DWORD there = 0, got = 0;
    OVERLAPPED once = {0};
    *n              = 0;
    if (!PeekNamedPipe(p->h, NULL, 0, NULL, &there, NULL))
        return SYS_CLOSED;
    if (!there)
        return SYS_WOULD_WAIT;
    once.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    const bool started =
        ReadFile(p->h, to, MIN(there, cap), NULL, &once) || GetLastError() == ERROR_IO_PENDING;
    const bool ok = started && GetOverlappedResult(p->h, &once, &got, TRUE);
    CloseHandle(once.hEvent);
    *n = got;
    return ok && got ? SYS_DONE : SYS_CLOSED;
}

/**
 * Wait until bytes arrive, the last write is over if asked for, or the other end is gone.
 * @param h (IpcHandle)
 * @param or_write (bool)
 * @param timeout_ms (int)
 * @return (bool)
 */
bool ipc_sys_wait(IpcHandle h, bool or_write, int timeout_ms) {
    static char nowhere;
    Pipe* p = (Pipe*)h;
    DWORD n;
    if (p->waiting && GetOverlappedResult(p->h, &p->in, &n, FALSE))
        p->waiting = false;
    else if (p->waiting && GetLastError() != ERROR_IO_INCOMPLETE)
        return true;
    if (PeekNamedPipe(p->h, NULL, 0, NULL, &n, NULL) ? n > 0 : true)
        return true;
    if (!p->waiting) {
        ResetEvent(p->in.hEvent);
        p->waiting = true;
        if (!ReadFile(p->h, &nowhere, 0, NULL, &p->in) && GetLastError() != ERROR_IO_PENDING) {
            p->waiting = false;
            return true;
        }
    }
    const HANDLE events[] = {p->in.hEvent, p->out.hEvent};
    return WaitForMultipleObjects(or_write ? 2 : 1, events, FALSE,
                                  timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms) != WAIT_TIMEOUT;
}

/**
 * Close a handle.
 * @param h (IpcHandle)
 * @return (void)
 */
void ipc_sys_close(IpcHandle h) { CloseHandle((HANDLE)h); }

/**
 * No copy has to stay here: the other process has its own as soon as it is made.
 * @param h (IpcHandle)
 * @return (bool)
 */
bool ipc_sys_keeps(IpcHandle h) {
    UNUSED(h);
    return false;
}

/**
 * Copy a handle into the other process; only the number it has there is sent.
 * @param h (IpcHandle)
 * @param process (IpcHandle)
 * @param copy (IpcHandle*)
 * @param name (u64*)
 * @return (bool)
 */
bool ipc_sys_give(IpcHandle h, IpcHandle process, IpcHandle* copy, u64* name) {
    HANDLE theirs = NULL;
    *copy         = IPC_NO_HANDLE;
    if (!DuplicateHandle(GetCurrentProcess(), (HANDLE)h, (HANDLE)process, &theirs, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
        return false;
    *name = (u64)(uintptr_t)theirs;
    return true;
}

/**
 * Make zeroed memory that one other process can map.
 * @param s (IpcShm*)
 * @param n (size_t)
 * @param peer_writes (bool)
 * @return (bool)
 */
bool ipc_shm_new(IpcShm* s, size_t n, bool peer_writes) {
    ACL nobody;
    SECURITY_DESCRIPTOR d;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .lpSecurityDescriptor = &d};
    HANDLE peer            = NULL;
    if (!n || !InitializeAcl(&nobody, sizeof nobody, ACL_REVISION) ||
        !InitializeSecurityDescriptor(&d, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&d, TRUE, &nobody, FALSE))
        return false;
    const HANDLE own = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE,
                                          (DWORD)((u64)n >> 32), (DWORD)n, NULL);
    if (!own)
        return false;
    void* p = MapViewOfFile(own, FILE_MAP_WRITE, 0, 0, n);
    if (!p ||
        !DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &peer,
                         peer_writes ? FILE_MAP_READ | FILE_MAP_WRITE : FILE_MAP_READ, FALSE, 0)) {
        if (p)
            UnmapViewOfFile(p);
        CloseHandle(own);
        return false;
    }
    CloseHandle(own);
    *s = (IpcShm){.p = p, .n = n, .peer = (IpcHandle)peer};
    return true;
}

/**
 * Map a file for reading, with a handle for the other process that can do no more.
 * @param s (IpcShm*)
 * @param path (const char*)
 * @return (bool)
 */
bool ipc_shm_file(IpcShm* s, const char* path) {
    LARGE_INTEGER size = {0};
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    HANDLE m = GetFileSizeEx(f, &size) && size.QuadPart > 0
                   ? CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL)
                   : NULL;
    CloseHandle(f);
    void* p = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!p) {
        if (m)
            CloseHandle(m);
        return false;
    }
    *s = (IpcShm){.p = p, .n = (size_t)size.QuadPart, .peer = (IpcHandle)m};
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
        MapViewOfFile((HANDLE)from->h, write ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, from->size);
    if (!p)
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
        UnmapViewOfFile(s->p);
    if (s->p && s->peer != IPC_NO_HANDLE)
        CloseHandle((HANDLE)s->peer);
    *s = (IpcShm){.peer = IPC_NO_HANDLE};
}
#endif
