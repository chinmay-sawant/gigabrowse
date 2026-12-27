#ifndef IPC_INTERNAL_H
#define IPC_INTERNAL_H
#include "ipc.h"

typedef enum SysIo { SYS_DONE, SYS_WOULD_WAIT, SYS_CLOSED } SysIo;

IpcHandle ipc_message_handle(const IpcMessage* m, const void* body);

IpcHandle ipc_sys_open(IpcHandle h);
void ipc_sys_shut(IpcHandle h);
SysIo ipc_sys_write(IpcHandle h, const void* p, size_t* n, IpcHandle pass);
SysIo ipc_sys_read(IpcHandle h, void* p, size_t* n, IpcHandle* handles, int* nhandles);
bool ipc_sys_wait(IpcHandle h, bool or_write, int timeout_ms);
void ipc_sys_close(IpcHandle h);
bool ipc_sys_keeps(IpcHandle h);
bool ipc_sys_give(IpcHandle h, IpcHandle process, IpcHandle* copy, u64* name);
#endif
