#ifndef SHELL_LIVE_H
#define SHELL_LIVE_H
#include "feed.h"
#include "foldtree.h"
#include "net.h"

#define LIVE_FOLDERS 50
#define LIVE_SHOWN 50
#define LIVE_GONE 200
#define LIVE_ITEMS 8

typedef enum { LIVE_HAND, LIVE_HOUR, LIVE_DAY, LIVE_EVERY__N } LiveEvery;

typedef enum { ENTRY_NONE, ENTRY_NEW, ENTRY_PLAIN, ENTRY_OPENED } EntryState;

typedef enum {
    LIVE_FINE,
    LIVE_NO_ANSWER,
    LIVE_REFUSED,
    LIVE_NO_FEED,
    LIVE_TOO_LARGE,
    LIVE_ENDED,
    LIVE_INSIDE,
    LIVE_LIMIT
} LiveTrouble;

typedef struct LiveItem {
    u64 key;
    char *url, *title;
    bool placed;
    bool gone;
} LiveItem;

typedef struct LiveFolder {
    int id;
    char* url;
    char* name;
    u8 every;
    int show;
    char *tag, *modified;
    f64 tagged;
    f64 asked, read, due, hold;
    int fails, status;
    u8 trouble;
    char* host;
    bool filled;
    bool wanted;
    bool fresh;
    bool quiet;
    bool moved;
    VEC(LiveItem) items;
} LiveFolder;

typedef struct LiveFetch {
    int id;
    NetRequest* req;
    Buf text;
    char *type, *url, *tag, *modified;
    int status;
    f64 wait;
    f64 began;
    bool cut, over, inside;
} LiveFetch;

typedef struct LiveStore {
    VEC(LiveFolder*) v;
    LiveFetch now;
    Feed found;
    char* found_on;
    f64 start;
    const Page* told;
    int go;
    bool changed;
    bool stale;
    bool (*sparing)(void);
} LiveStore;

void live_open(void);
void live_close(void);
void live_save(void);
void live_touch(void);
void live_forget(void);
LiveFolder* live_by_id(int id);
LiveFolder* live_by_url(Str url);
int live_join(int id);
LiveFolder* live_of(const Folder* f);
Folder* live_place(int id, Win** w);
LiveFolder* live_follow(Win* w, Str url, Str name);
void live_stop(LiveFolder* l);
void live_take(LiveFolder* l, const Feed* f);
void live_fill(LiveFolder* l);
EntryState live_state(const Tab* t);
bool live_unopened(const Tab* t);
void live_note(const Tab* t, SessTab* out);
bool live_back(Win* w, const ClosedTab* c, bool show);
int live_new_in(const Folder* f);
int live_opened_in(const Folder* f);
f64 live_pump(f64 now);
void live_ask(LiveFolder* l);
void live_cancel(void);
bool live_github(const LiveFolder* l);
void live_opened(Tab* t);
bool live_dismiss(Win* w, Tab* t);
int live_tab_items(const Tab* t, MenuItem* out);
bool live_tab_choice(Win* w, Tab* t, int r);
int live_folder_items(const Folder* f, MenuItem* out);
bool live_folder_choice(Win* w, Folder* f, int r);
void live_refresh(Win* w, LiveFolder* l);
bool live_can(const Tab* t, int cmd);
bool live_run(Win* w, int cmd);
void live_paint_mark(Canvas* c, const Theme* t, f32 x, f32 y);
void live_tab_label(const Tab* t, Buf* b);
const char* live_row_note(const Folder* f, char n[24]);
void live_folder_label(const Folder* f, Buf* b);
bool live_troubled(const LiveFolder* l);
const char* live_find(Str typed, Feed* out);
void live_find_on(const Document* d, Str url, Feed* out);
bool plat_sparing(void);
#endif
