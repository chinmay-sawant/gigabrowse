#ifndef SHELL_SYNC_JOB_H
#define SHELL_SYNC_JOB_H
#include "net.h"
#include "sync.h"
#include <stdatomic.h>

typedef struct SyncSeen {
    f64 mtime;
    u64 size, id;
    u32 round;
    bool opens, later;
    char part;
    SyncId from;
} SyncSeen;

typedef struct SyncOut {
    char part;
    u64 count;
    Buf body;
    bool done;
} SyncOut;

typedef struct SyncJob {
    SyncKeys keys;
    char *folder, *device;
    char want[4], later[4];
    VEC(SyncOut) out;
    VEC(char*) away;
    _Atomic(Net*) net;
    VEC(SyncFile) in;
    bool there, cannot;
    atomic_bool ready;
    Map seen;
    u32 round;
} SyncJob;

void* sync_work(void* job);
void sync_unsee(SyncJob* j);
void sync_job_clear(SyncJob* j);
#endif
