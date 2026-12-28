#ifndef SHELL_DRIVE_H
#define SHELL_DRIVE_H
#include "shell.h"

typedef enum { DRV_DOWN = 1, DRV_UP, DRV_RIGHT_DOWN, DRV_RIGHT_UP, DRV_MOVE, DRV_DRAG } DrvMouse;

void drv_start(void (*step)(void), int seconds);
void drv_limit(int seconds);
void drv_rest(bool rest);
void drv_mouse(Win* w, DrvMouse type, f32 x, f32 y, int clicks, Mods m);
void drv_key(Win* w, int vk, const char* chars, Mods m, bool changed);
void drv_command(int cmd);
void drv_resize(Win* w, f32 width, f32 height);
void drv_shot(Win* w, const char* what, const char* file);
bool drv_busy(void);
bool drv_unseen(void);
void drv_dialog(Win* w, const char* what, const char* text);
void drv_menu(const char* title);
void drv_menubar(Win* w, const char* item);
void drv_ax(Win* w, const char* what, const char* arg);
void drv_activate(void);
long drv_window_id(Win* w);

void strip_begin(Win* w, const char* arg);
void strip_step(Win* w);
void drive_end_after(int seconds);
void drive_compose(Win* w, const char* file);
void drive_ax(Win* w, const char* what, const char* arg);
#endif
