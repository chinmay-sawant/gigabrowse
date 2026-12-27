#ifndef IPC_H
#define IPC_H
#include "base.h"

typedef intptr_t IpcHandle;
#define IPC_NO_HANDLE ((IpcHandle) - 1)

typedef enum IpcType { IPC_BOOL, IPC_U32, IPC_U64, IPC_TEXT, IPC_BYTES, IPC_SHARED } IpcType;

typedef struct IpcShared {
    IpcHandle h;
    u64 size;
} IpcShared;

typedef struct IpcField {
    const char* name;
    u16 at;
    u8 type;
    u64 max;
} IpcField;

typedef enum IpcSide { IPC_BROKER = 1, IPC_CHILD = 2 } IpcSide;

typedef struct IpcMessage {
    const char* name;
    u8 from;
    u16 size, nfields;
    const IpcField* fields;
} IpcMessage;

#define IPC_NUM(T, m, most)                                                                        \
    {#m, offsetof(T, m), _Generic(((T*)0)->m, bool: IPC_BOOL, u32: IPC_U32, u64: IPC_U64), most}
#define IPC_STR(T, m, most) {#m, offsetof(T, m), IPC_TEXT, most}
#define IPC_BLOB(T, m, most) {#m, offsetof(T, m), IPC_BYTES, most}
#define IPC_MEMORY(T, m, most) {#m, offsetof(T, m), IPC_SHARED, most}
#define IPC_MESSAGE(T, sender, ...)                                                                \
    {                                                                                              \
        .name = #T, .from = sender, .size = sizeof(T),                                             \
        .nfields = sizeof((const IpcField[]){__VA_ARGS__}) / sizeof(IpcField),                     \
        .fields  = (const IpcField[]) {                                                            \
            __VA_ARGS__                                                                           \
        }                                                                                          \
    }

enum {
    IPC_BODY_MAX    = 256,
    IPC_HANDLES_MAX = 16,
    IPC_FRAME_MAX   = 1 << 20,
    IPC_QUEUE_MAX   = 8 << 20,
    IPC_RATE        = 20000,
    IPC_BURST       = 40000
};

typedef struct IpcProtocol {
    const char* name;
    const IpcMessage* messages;
    u32 nmessages;
} IpcProtocol;

void ipc_encode(const IpcMessage* m, const void* body, Buf* out);
bool ipc_decode(const IpcMessage* m, Str frame, IpcHandle handle, void* body);

typedef struct IpcChannel IpcChannel;

typedef struct IpcIncoming {
    u32 id, serial;
    const IpcMessage* type;
    const void* body;
} IpcIncoming;

typedef enum IpcResult { IPC_GOT, IPC_NOTHING, IPC_CLOSED, IPC_BROKEN } IpcResult;

bool ipc_pair(IpcHandle out[2]);
IpcChannel* ipc_open(IpcHandle h, IpcSide side, const IpcProtocol* proto);
void ipc_free(IpcChannel* c);
void ipc_set_protocol(IpcChannel* c, const IpcProtocol* proto);
void ipc_set_peer(IpcChannel* c, IpcHandle process);
bool ipc_send(IpcChannel* c, u32 id, u32 serial, const void* body);
bool ipc_flush(IpcChannel* c, int timeout_ms);
IpcResult ipc_recv(IpcChannel* c, IpcIncoming* in, int timeout_ms);
IpcResult ipc_await(IpcChannel* c, u32 id, IpcIncoming* in, int timeout_ms);
IpcIncoming* ipc_keep(const IpcIncoming* in);
IpcHandle ipc_claim(IpcChannel* c);
IpcHandle ipc_waits(const IpcChannel* c);
size_t ipc_unsent(const IpcChannel* c);
bool ipc_holds(const IpcChannel* c);
const char* ipc_why(const IpcChannel* c);

typedef struct IpcShm {
    u8* p;
    size_t n;
    IpcHandle peer;
} IpcShm;

bool ipc_shm_new(IpcShm* s, size_t n, bool peer_writes);
bool ipc_shm_file(IpcShm* s, const char* path);
IpcShared ipc_shm_share(const IpcShm* s);
bool ipc_shm_open(IpcShm* s, const IpcShared* from, bool write);
bool ipc_shm_read(const IpcShm* s, u64 at, void* to, size_t n);
bool ipc_shm_write(const IpcShm* s, u64 at, const void* from, size_t n);
void ipc_shm_free(IpcShm* s);
#endif
