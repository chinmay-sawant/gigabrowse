#ifndef SHELL_SEEK_H
#define SHELL_SEEK_H
#include "match.h"

typedef enum {
    SEEK_CERTAIN,
    SEEK_NOW,
    SEEK_RECENT,
    SEEK_COMMANDS,
    SEEK_TABS,
    SEEK_PAGES,
    SEEK_KEEPS,
    SEEK_SETTINGS,
    SEEK_PLACES,
    SEEK_HINTS,
    SEEK_WEB,
    SEEK_RISKY,
    SEEK__N
} SeekGroup;

typedef enum {
    SEEK_COMMAND,
    SEEK_TAB,
    SEEK_PAGE,
    SEEK_SEARCH,
    SEEK_FILL,
    SEEK_SETTING,
    SEEK_VALUE,
    SEEK_SPACE,
    SEEK_FOLDER,
    SEEK_STEP,
    SEEK_ADDON,
    SEEK_ACT,
    SEEK_KEYS
} SeekKind;

enum { SEEK_PLAIN, SEEK_OFF, SEEK_ON, SEEK_CHOSEN };

typedef struct SeekRow {
    u8 group, kind, icon, state;
    bool risky;
    bool more;
    int id, value;
    f32 score;
    const char *title, *note, *url;
    const char* says;
    const char* head;
    int order;
} SeekRow;

typedef struct SeekList {
    VEC(SeekRow) rows;
} SeekList;

typedef struct Seek {
    Words words;
    Str all;
    Buf whole, joined;
    Buf a, b, c;
} Seek;

void seek_begin(Seek* q, Str typed);
void seek_end(Seek* q);

#define SEEK_BEST 130.f
#define SEEK_SURE 70.f
#define SEEK_FAIR 45.f
#define SEEK_GAP 20.f

f32 seek_fit(Seek* q, Str title, Str also);
f32 seek_page_fit(Seek* q, Str title, Str url);

SeekRow seek_copy(const SeekRow* r);
void seek_row_free(SeekRow* r);
void seek_add(SeekList* l, SeekRow r);
void seek_sort(SeekList* l, int most);
void seek_clear(SeekList* l);
void seek_free(SeekList* l);

typedef void (*SeekSource)(Seek* q, SeekList* out);
#define SEEK_GROUP_MAX 6
void seek_source(SeekSource find);
void seek_sources(Seek* q, SeekList* out);
#endif
