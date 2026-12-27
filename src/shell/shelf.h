#ifndef SHELL_SHELF_H
#define SHELL_SHELF_H
#include "shell.h"

#define DAY_MS 864e5
#define HOUR_MS 36e5
#define OFF_DISK ((size_t)-1)

struct ClosedFolder {
    Session s;
    int up;
    size_t row;
};

enum { ARCHIVE_NEVER, ARCHIVE_30, ARCHIVE_90, ARCHIVE_YEAR, ARCHIVE_ALWAYS };

#define TIDY__N 4

const ClosedList* archive_all(void);
void closed_push(ClosedTab c);
bool archive_shows(const ClosedTab* c);
Str closed_title(const ClosedTab* c);
f32 closed_score(ClosedTab* c, Words* w);
size_t closed_tabs(const ClosedTab* c);
void remember_closed(const Tab* t);
void remember_closed_at(const Tab* t, int at);
void remember_record(SessTab* x);
int archive_index(int id);
typedef bool ArchivePick(ClosedTab* c, void* ud);
size_t archive_forget(ArchivePick* pick, void* ud, ClosedList* out);
size_t archive_forget_time(f64 from, f64 to, ClosedList* out);
void archive_unforget(ClosedList* l);
void archive_copy(const ClosedTab* c, ClosedTab* out);
void archive_changed(void);
void archive_touch(void);
void archive_lock_changed(void);
void archive_drop_list(ClosedList* l);
void archive_clear(void);
void archive_kept_changed(void);
void archive_expire(void);
void archive_sites(Map* sites);
void archive_space_gone(int i, int to);
int archive_split(int id, int part);
Tab* closed_back(Win* w, ClosedTab* c, bool show, bool asleep);
bool archive_back(Win* w, int id, int part, bool show, bool asleep);
Folder* folder_at(const Win* w, int space, const char* path);
char* folder_lines(const Folder* f);
void shelf_free(void);

enum { TASK_BACK, TASK_BACKUP, TASK_NEVER };

void shelf_begin(void);
f64 shelf_run(f64 now);
void shelf_look(void);
void shelf_ask(ShelfTask t);
f64 day_end(f64 now, int days);
bool until_parse(Str s, f64 now, f64* till);
void until_words(f64 till, f64 now, Buf* out);
#define UNTIL_MARK 24
const char* until_mark(f64 till, f64 now, char out[UNTIL_MARK]);
f32 until_paint(Canvas* c, Rect r, f64 till, Color ink);
void until_say(f64 till, Buf* b);
void tab_keep(Win* w, Tab* t, f64 till);
void folder_keep(Win* w, Folder* f, f64 till);
void until_menu(Win* w, HitId h, f32 x, f32 y);
bool until_can(const Win* w, int cmd);
bool until_run(Win* w, int cmd);

#define BACKUP_EVERY (6 * HOUR_MS)
#define BACKUP_MOST 16

typedef struct Backup {
    f64 when;
    VEC(Space) spaces;
    Session s;
} Backup;

typedef VEC(f64) BackupTimes;

typedef struct BackupPart {
    int win, space, folder, tab;
} BackupPart;

void backup_start(void);
void backup_flush(void);
void backup_offer(Str session, f64 every);
void backup_thin(f64 wall);
void backup_times(BackupTimes* out);
bool backup_read(f64 when, Backup* out);
void backup_free(Backup* b);
int backup_restore(Win* w, Backup* b, BackupPart part);
void backup_delete(f64 when);
bool backup_text(f64 when, Buf* out);
void backup_put(f64 when, Str text);
void backup_seal(void);
void backup_erase(void);
void backup_write(const Backup* b);
int backup_folder(const SessWin* w, int i);
bool backup_hides(const Backup* b, int space);
bool backup_locked(const Backup* b);

typedef struct Traces {
    f64 from, to;
    const HistList* pages;
    Words* words;
} Traces;

size_t traces_forget(const Traces* t, bool more, size_t* copies);
void traces_restore(void);
void traces_drop(void);
#endif
