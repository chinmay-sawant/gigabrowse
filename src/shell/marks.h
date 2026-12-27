#ifndef SHELL_MARKS_H
#define SHELL_MARKS_H
#include "shell.h"

#define MARK_LEVELS 24

typedef VEC(Bookmark) MarkList;

/**
 * Tell whether a bookmark is a folder.
 * @param m (const Bookmark*)
 * @return (bool)
 */
static inline bool mark_is_folder(const Bookmark* m) { return !*m->url; }

int marks_end(const Profile* p, int i);
int marks_up(const Profile* p, int i);
int marks_top(const Profile* p, int n);
int marks_inside(const Profile* p, int i, int* folders);
void marks_repair(Profile* p);
int marks_folder_new(Profile* p, Str name, int at, int level);
bool marks_move(Profile* p, int i, int to, int level, int* now);
bool marks_put(Profile* p, int i, int folder, int* now);
bool marks_step(Profile* p, int i, int by, int* now);
bool marks_shift(Profile* p, int i, int by, int* now);
void marks_take(Profile* p, int i, MarkList* out);
void marks_restore(Profile* p, MarkList* l, int at);
void marks_free(MarkList* l);

typedef struct MarkDir {
    char* name;
    size_t up;
} MarkDir;

typedef struct MarkNew {
    const char *url, *title;
    size_t dir;
} MarkNew;

void marks_merge(Profile* p, const MarkDir* dirs, size_t ndirs, const MarkNew* add, size_t n);

void marks_html(const Profile* p, Buf* out);
void marks_save_as(Win* w);

typedef struct MarkMenu {
    VEC(MenuItem) items;
    VEC(u8) levels;
} MarkMenu;

void marks_menu(const Profile* p, int at, int end, MarkMenu* out);
void marks_menu_free(MarkMenu* m);
void marks_changed(void);

void marks_open(Win* w, int i, f32 x, f32 y, bool behind);
void marks_rest(Win* w);
void marks_context(Win* w, int i, f32 x, f32 y);
void marks_remove(Win* w, int i);
void marks_press(Win* w, int n, f32 x);
bool marks_drag(Win* w, f32 x);
bool marks_drop(Win* w);
void marks_gone(const Win* w);
void marks_paint_drop(Win* w, Canvas* c, const Theme* t);
#endif
