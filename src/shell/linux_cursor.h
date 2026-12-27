#ifndef SHELL_LINUX_CURSOR_H
#define SHELL_LINUX_CURSOR_H
#include "shell.h"

typedef struct CursorPic {
    u32* px;
    int w, h, x, y;
} CursorPic;

const char* cursor_name(int css);
const char* cursor_old_name(int css);
int cursor_size(void);
bool cursor_load(int css, int size, CursorPic* out);
#endif
