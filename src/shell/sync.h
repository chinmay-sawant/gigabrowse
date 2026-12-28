#ifndef SHELL_SYNC_H
#define SHELL_SYNC_H
#include "shell.h"
#include "vault.h"

#define SYNC_VALUE_MAX (1u << 20)
#define SYNC_DEVICES 32

typedef struct SyncCount {
    u64 dev;
    u32 n;
} SyncCount;

typedef struct SyncRec {
    char* key;
    Buf val;
    f64 stamp;
    u64 by;
    bool dead;
    bool away;
    bool here;
    u8 ncounts;
    SyncCount counts[SYNC_DEVICES];
} SyncRec;

typedef struct SyncLog {
    Map ix;
    VEC(SyncRec*) recs;
    u64 me;
    bool changed;
    bool settling;
    bool waking;
} SyncLog;

SyncRec* sync_find(const SyncLog* l, const char* key);
SyncRec* sync_put(SyncLog* l, const char* key, Str val);
void sync_kill(SyncLog* l, SyncRec* r);
void sync_forget(SyncLog* l, size_t i);
void sync_write(const SyncLog* l, bool own, Buf* out);
bool sync_read(SyncLog* l, Str data, bool own);
void sync_free(SyncLog* l);
bool sync_waits(const SyncLog* l, char kind);
void sync_shown(SyncLog* l, char kind);
int sync_fields(const SyncRec* r, Buf* hold, Str* f, int max);
void sync_value(Buf* out, int n, const Str* f);
void sync_keeps_meet(SyncRec* win, const SyncRec* lose);
void sync_join_notes(Str a, Str b, Buf* out);

enum { SYNC_ROOT = 16, SYNC_KEY = 32, SYNC_SIG = 64, SYNC_NAME = 32 };

typedef struct SyncKeys {
    u8 root[SYNC_ROOT];
    u8 sign[SYNC_KEY];
    u8 agree[SYNC_KEY];
    u8 local[SYNC_KEY];
    u32 epoch;
} SyncKeys;

typedef struct SyncId {
    u8 sign[SYNC_KEY], agree[SYNC_KEY];
} SyncId;

typedef struct SyncFile {
    Buf plain;
    SyncId from;
    char part;
    f64 when;
    u64 count;
    Str name;
    Str body;
} SyncFile;

bool sync_keys_new(SyncKeys* k);
bool sync_id_of(const SyncKeys* k, SyncId* out);
u64 sync_id_short(const SyncId* id);
void sync_put_int(Buf* b, u64 v, int n);
u64 sync_int_at(const char* p, int n);
void sync_file_name(const SyncKeys* k, const SyncId* from, char part, char out[SYNC_NAME + 1]);
bool sync_file_seal(const SyncKeys* k, char part, u64 count, Str device, Str body, Buf* out);
bool sync_file_open(const SyncKeys* k, const char* name, Str data, SyncFile* out);
void sync_file_free(SyncFile* f);
bool sync_local(const SyncKeys* k, bool seal, const char* name, Str in, Buf* out);
void sync_letter_write(const u8 root[SYNC_ROOT], const SyncId* stay, size_t n, const SyncId* gone,
                       size_t ngone, Buf* out);

typedef enum { LETTER_BAD, LETTER_ROOT, LETTER_REMOVED, LETTER_UNKNOWN } SyncLetter;

SyncLetter sync_letter_read(const SyncKeys* k, Str body, u8 root[SYNC_ROOT]);
bool sync_letter_removes(Str body, const SyncId* id);

extern const char sync_words[];
void sync_words_of(const u8 root[SYNC_ROOT], Buf* out);
int sync_words_read(Str text, u8 root[SYNC_ROOT]);

#define QR_MOST 57

typedef struct QrCode {
    int n;
    u8 dark[QR_MOST][QR_MOST];
} QrCode;

bool qr_make(Str text, QrCode* out);
u8 qr_times(u8 a, u8 b);
unsigned qr_with_check(unsigned v, int n, unsigned poly);
bool qr_turns(int mask, int x, int y);

typedef struct SyncNode {
    u64 id;
    int up;
    bool folder;
    Str what;
    Str f[4];
    bool still;
} SyncNode;

typedef VEC(SyncNode) SyncNodes;

enum { NODE_FOLDER, NODE_UP, NODE_POS, NODE_WHAT, NODE_VAL, SYNC_NODE_FIELDS = NODE_VAL + 4 };

typedef struct SyncLeaf {
    SyncRec* rec;
    u64 id, up;
    f64 pos;
    int in;
    bool folder;
    Str what, f[4];
} SyncLeaf;

typedef struct SyncTree {
    VEC(SyncLeaf) all;
    Buf hold;
} SyncTree;

void sync_tree_note(SyncLog* l, char kind, SyncNodes* nodes);
void sync_tree_list(const SyncLog* l, char kind, SyncTree* out);
void sync_tree_free(SyncTree* t);
u64 sync_hash(Str a, Str b, u64 n);
void sync_node_key(char out[32], char kind, u64 id);

void sync_marks_note(SyncLog* l);
void sync_marks_show(SyncLog* l);
void sync_keeps_note(SyncLog* l);
void sync_keeps_show(SyncLog* l);
void sync_pins_note(SyncLog* l);
void sync_pins_show(SyncLog* l);
bool sync_pins_ready(void);
void sync_favs_note(SyncLog* l);
void sync_favs_show(SyncLog* l);
void sync_prefs_note(SyncLog* l);
void sync_prefs_show(SyncLog* l);
void sync_history_note(SyncLog* l);
void sync_history_show(SyncLog* l);
void sync_logins_note(SyncLog* l);
void sync_logins_show(SyncLog* l);

#define SYNC_PARTS "mhp"

typedef enum {
    SYNC_OFF,
    SYNC_FINE,
    SYNC_NO_FOLDER,
    SYNC_NO_WRITE,
    SYNC_NO_KEY,
    SYNC_REMOVED,
    SYNC_NEW_KEY
} SyncState;

typedef struct SyncDevice {
    SyncId id;
    char* name;
    f64 when;
    bool me;
    bool late;
} SyncDevice;

typedef struct SyncStatus {
    SyncState state;
    const char* folder;
    const char* name;
    bool busy, history, passwords;
    bool waits;
    f64 last;
    const SyncDevice* devices;
    size_t n;
} SyncStatus;

typedef enum { SYNC_JOINED, SYNC_BAD_FOLDER, SYNC_WRONG_WORDS, SYNC_NO_STORE } SyncAnswer;

bool sync_has_group(const char* folder);
SyncAnswer sync_begin(const char* folder, const u8* root);
void sync_end(void);
void sync_choose(char part, bool on);
void sync_rename(Str name);
bool sync_remove(u64 device);
void sync_now(void);
void sync_status(SyncStatus* out);
bool sync_words_now(Buf* out);
void sync_changed(void);
f64 sync_pump(f64 now);
void sync_flush(void);
void sync_close(void);
void sync_page_stale(void);
extern f64 sync_every_ms, sync_wait_ms, sync_history_ms;
#endif
