#ifndef SHELL_LINUX_WIRE_H
#define SHELL_LINUX_WIRE_H
#include "base.h"

typedef struct WireMsg {
    u32 object, op;
    const u8 *at, *end;
} WireMsg;

bool wire_open(void);
void wire_close(void);
int wire_fd(void);
bool wire_read(void);
bool wire_flush(void);
bool wire_next(WireMsg* m);

u32 wire_make(int kind, void* on);
int wire_kind(u32 object);
void* wire_on(u32 object);
void wire_adopt(u32 object, int kind);
void wire_forget(u32 object);
void wire_deleted(u32 object);

void wire_send(u32 object, int op, const char* form, ...);

u32 wire_u(WireMsg* m);
i32 wire_i(WireMsg* m);
f32 wire_f(WireMsg* m);
Str wire_s(WireMsg* m);
Str wire_array(WireMsg* m);
int wire_take_fd(void);
#endif
