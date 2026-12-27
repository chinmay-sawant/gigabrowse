#ifndef SHELL_FOLDTREE_H
#define SHELL_FOLDTREE_H
#include "shell.h"

typedef struct Row {
    Folder* f;
    Tab* t;
} Row;

typedef VEC(Row) Rows;

/**
 * Return the folder that a row is in, or NULL.
 * @param r (Row)
 * @return (Folder*)
 */
static inline Folder* row_up(Row r) { return r.t || !r.f ? r.f : r.f->up; }

/**
 * Return the space whose folders show, which is none while a lock covers it.
 * @param w (const Win*)
 * @return (int)
 */
static inline int folders_space(const Win* w) { return w->cover ? -2 : w->space; }

/**
 * Return how many folders are around what is in a folder.
 * @param f (const Folder*) NULL for the top
 * @return (int)
 */
static inline int level_in(const Folder* f) { return f ? f->level + 1 : 0; }

bool is_pin(const Tab* t, int space);
void rows_list(Win* w, int space, Rows* out);
void rows_apply(Win* w, int space, const Rows* rows);
size_t rows_find(const Rows* rows, const Folder* f, const Tab* t);
size_t rows_end(const Rows* rows, size_t i);
void rows_move(Rows* rows, size_t from, size_t to, Folder* in);
bool folder_within(const Folder* f, const Folder* in);
bool folder_hidden(const Folder* f);
Folder* folder_outside(Folder* f);
int folder_height(const Rows* rows, size_t i);
int folder_index(const Win* w, const Folder* f);
Str folder_fit_name(Str s);
int folder_new_id(void);
Folder* folder_add(Win* w, Str name, Folder* up, int space, int at, bool shut);
void folder_free(Win* w, Folder* f);
void folder_path(const Folder* f, Buf* out);
void folder_records(const Win* w, const Folder* only, SessWin* out);
void folder_go(Win* w, Folder* f);
void folder_rebuild(Win* w, const SessWin* from, Folder* up, int space, Tab* const* made);
#endif
