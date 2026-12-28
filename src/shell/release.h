#ifndef SHELL_RELEASE_H
#define SHELL_RELEASE_H
#include "package.h"
#include "shell.h"

typedef struct ReleaseInfo {
    char bundle[1024];
    char version[32];
    char update_url[400], crash_url[400];
    char lists_url[400];
    u8 key[32];
    bool has_key;
} ReleaseInfo;

extern ReleaseInfo release_info;

enum { CODE_IMAGES_MAX = 1500 };

typedef struct CodeImage {
    uintptr_t from, to;
    char name[48];
} CodeImage;

extern CodeImage release_code[CODE_IMAGES_MAX];
extern _Atomic int release_ncode;

void release_load(void);
bool release_good(const char* path, const char* version);
bool release_swap(const char* a, const char* b);
int release_spawn(const char* program, char* const* argv);
int release_frames(void* context, uintptr_t* out, int max);
const char* release_image(uintptr_t at, u64* offset);
void release_images(void);
const char* release_symbol(u64 offset);
void release_build(char out[33]);
void release_system(char* out, size_t cap);
int release_is_default(void);
void release_make_default(void);

typedef struct Stage {
    enum { STAGE_NONE, STAGE_READY, STAGE_TRIAL, STAGE_FAILED } phase;

    char version[32];
    int starts;
    char by[32];
} Stage;

Stage stage_read(void);
bool stage_prepare(Str package, const Notice* n, const char** why);
void stage_drop(void);
Stage stage_settle(void);
bool stage_begin(char* const* args, const char** why);
void stage_boot(char* const* args);
int stage_watch(const char* path, char* const* args, int n);

typedef enum {
    UPDATE_IDLE,
    UPDATE_ASKING,
    UPDATE_LOADING,
    UPDATE_PREPARING,
    UPDATE_READY,
    UPDATE_CURRENT,
    UPDATE_FAILED
} UpdateState;

typedef enum { UPDATES_UNASKED, UPDATES_DAILY, UPDATES_BY_HAND } UpdatePref;

bool update_possible(void);
UpdateState update_state(const char** note);
void update_check(void);
void update_open(void);
f64 update_pump(f64 now);
void update_close(void);
bool update_ready(void);
void update_restart(void);
void update_restart_at(const char* bundle);
void update_hand_over(void);
void update_args(const char* profile);

typedef enum { PLACE_FINE, PLACE_DOWNLOADS, PLACE_IMAGE } InstallPlace;

InstallPlace install_place(const char* bundle, const char* home);
bool install_copy(const char* bundle, const char* const* folders, char to[1200], const char** why);
f64 install_pump(f64 now);
bool install_start(const char* bundle, const char* from, char* const* args);
extern const char* install_from;

extern bool release_restoring;

typedef struct CrashReport {
    char name[40];
    bool sent;
} CrashReport;

typedef VEC(CrashReport) CrashReports;

void crash_begin(const char* dir);
void crash_tabs_are_back(void);
f64 crash_pump(f64 now);
void crash_end(void);
bool crash_careful(void);
void crash_forgive(void);
void crash_list(CrashReports* out);
bool crash_read(const char* name, Buf* out);
void crash_drop(const char* name);
void crash_send(const char* name);
const char* crash_note(void);

bool folder_adopt(const char* from, const char* to);
char* profile_find_dir(void);

typedef struct Credit {
    const char *what, *use, *whose, *url;
    const char* licence;
} Credit;

typedef struct CreditText {
    const char *name, *text;
} CreditText;

extern const Credit credits[];
extern const int ncredits;
extern const CreditText credit_texts[];
extern const int ncredit_texts;
#endif
