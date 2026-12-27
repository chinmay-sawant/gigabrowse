#include "internal.h"

/**
 * Return what an ipc message needs to send the memory along; it stays the caller's.
 * @param s (const IpcShm*)
 * @return (IpcShared)
 */
IpcShared ipc_shm_share(const IpcShm* s) { return (IpcShared){.h = s->peer, .size = s->n}; }

/**
 * Copy a part out, once; false when it is not all inside.
 * @param s (const IpcShm*)
 * @param at (u64)
 * @param to (void*)
 * @param n (size_t)
 * @return (bool)
 */
bool ipc_shm_read(const IpcShm* s, u64 at, void* to, size_t n) {
    if (at > s->n || n > s->n - at)
        return false;
    memcpy(to, s->p + at, n);
    return true;
}

/**
 * Copy bytes in; false when they do not all fit.
 * @param s (const IpcShm*)
 * @param at (u64)
 * @param from (const void*)
 * @param n (size_t)
 * @return (bool)
 */
bool ipc_shm_write(const IpcShm* s, u64 at, const void* from, size_t n) {
    if (at > s->n || n > s->n - at)
        return false;
    memcpy(s->p + at, from, n);
    return true;
}
