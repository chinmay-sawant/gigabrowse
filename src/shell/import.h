#ifndef SHELL_IMPORT_H
#define SHELL_IMPORT_H
#include "marks.h"

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

typedef struct Json {
    u8 type;
    Str key;
    Str text;
    Str raw;
    f64 number;
    struct Json* child;
    struct Json* next;
} Json;

const Json* json_parse(Arena* a, Str text);
const Json* json_parse_most(Arena* a, Str text, int values);
const Json* json_get(const Json* o, const char* key);
Str json_text(const Json* o, const char* key);
bool json_true(const Json* o, const char* key);
f64 json_num(const Json* o, const char* key, f64 other);
void json_quote(Buf* out, Str s);

typedef struct Sql Sql;

typedef struct SqlValue {
    i64 i;
    f64 r;
    Str s;
} SqlValue;

#define SQL_COLUMNS 16

typedef void SqlRow(void* ud, const SqlValue* v);

Sql* sql_open(Str db, Str wal);
bool sql_scan(Sql* s, const char* table, const char* const* columns, int n, SqlRow* row, void* ud);
void sql_close(Sql* s);

typedef struct ImportFolder {
    char* name;
    int space;
    size_t up;
    size_t at;
} ImportFolder;

typedef struct ImportItem {
    char *url, *title;
    int space;
    size_t folder;
    bool fav;
} ImportItem;

#define IMPORT_PAGES 20000

typedef struct Import {
    VEC(ImportItem) marks, tabs;
    VEC(MarkDir) dirs;
    size_t dir;
    VEC(Space) spaces;
    VEC(ImportFolder) folders;
    VEC(HistEnt) hist;
    size_t other;
    size_t unpinned;
    bool older;
} Import;

bool import_chromium_marks(Import* im, Str json);
bool import_chromium_history(Import* im, Str db, Str wal);
bool import_arc_sidebar(Import* im, Str json);
bool import_safari_marks(Import* im, Str plist);
bool import_safari_history(Import* im, Str db, Str wal);
bool import_gecko(Import* im, Str db, Str wal, bool history);
bool import_html(Import* im, Str html);
void import_sort_history(Import* im);
void import_free(Import* im);

typedef struct ImportFiles {
    bool denied, damaged;
    Buf dir;
} ImportFiles;

typedef VEC(char*) ImportNames;

void import_files_begin(ImportFiles* f);
void import_files_end(ImportFiles* f);
bool import_load(ImportFiles* f, const char* dir, const char* name, u64 max, Str* out);
void import_unload(Str s);
char* import_join(const char* dir, const char* name);
char* import_dir(int i);
bool import_list(ImportFiles* f, const char* dir, ImportNames* out);

typedef enum { FROM_CHROMIUM, FROM_ARC, FROM_SAFARI, FROM_GECKO } SourceKind;

SourceKind import_kind(int i);

typedef enum { IMPORT_DONE, IMPORT_NOTHING, IMPORT_DENIED, IMPORT_CANCELED } ImportState;

typedef struct ImportCount {
    size_t added, known;
} ImportCount;

typedef struct ImportReport {
    u8 state;
    const char* from;
    bool damaged;
    bool older;
    ImportCount marks, pages, spaces, tabs, favs;
    size_t other;
    size_t unpinned;
    size_t no_room;
} ImportReport;

const char* import_source(int i);
bool import_installed(int i);
bool import_has_spaces(int i);
ImportReport import_run(Profile* p, int source, bool history);
ImportReport import_file(Profile* p, Str path);
ImportReport import_choose(Profile* p);
#endif
