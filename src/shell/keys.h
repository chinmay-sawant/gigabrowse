#ifndef SHELL_KEYS_H
#define SHELL_KEYS_H
#include "base.h"

enum { KEY_CTRL = 1, KEY_SHIFT = 2, KEY_ALT = 4, KEY_META = 8 };

enum {
    KEY_BACK          = 8,
    KEY_TAB           = 9,
    KEY_RETURN        = 13,
    KEY_ESC           = 27,
    KEY_SPACE         = 32,
    KEY_UP            = 0xF700,
    KEY_DOWN          = 0xF701,
    KEY_LEFT          = 0xF702,
    KEY_RIGHT         = 0xF703,
    KEY_F1            = 0xF704,
    KEY_F20           = KEY_F1 + 19,
    KEY_DELETE        = 0xF728,
    KEY_HOME          = 0xF729,
    KEY_END           = 0xF72B,
    KEY_PAGE_UP       = 0xF72C,
    KEY_PAGE_DOWN     = 0xF72D,
    KEY_FUNCTION_LAST = 0xF8FF
};

typedef struct KeyCombo {
    u32 key;
    u8 mods;
} KeyCombo;

typedef struct KeyPress {
    u8 mods;
    u32 plain;
    u32 shifted;
    u32 place;
} KeyPress;

typedef struct KeyChoice {
    int cmd;
    KeyCombo k;
} KeyChoice;

typedef enum { KEYS_OWN, KEYS_SIDEBAR, KEYS__N } KeySet;

typedef struct CommandRow {
    int cmd;
    const char *title, *keys;
} CommandRow;

const CommandRow* command_row(int i);

typedef struct KeyRow {
    int cmd;
    const char* group;
    char id[56], title[72];
    KeyCombo k[2];
    char keys[28];
    bool own;
} KeyRow;

void combo_glyphs(KeyCombo k, Buf* out);
void combo_text(KeyCombo k, Buf* out);
void combo_spell(KeyCombo k, Buf* out);
bool combo_parse(Str s, KeyCombo* out);
bool combo_fits(KeyCombo k);
KeyCombo combo_of(const KeyPress* p);

const KeyRow* keys_list(int* n);
const KeyRow* keys_row(int cmd);
const char* keys_title(const KeyRow* r);
int keys_command(const KeyPress* p);
int keys_owner(KeyCombo k);
bool keys_repeat(int cmd);
bool keys_reserved(int cmd);
const char* keys_fixed(KeyCombo k);
const char* keys_wanted(KeyCombo k);

void keys_choose(int cmd, KeyCombo k);
void keys_reset(int cmd);
void keys_reset_all(void);
void keys_use(KeySet set);
void keys_undo(void);

struct Win;

typedef enum { HEARD_FINE, HEARD_DOUBTS, HEARD_NOT, HEARD_NONE, HEARD_STOP } KeyVerdict;

KeyVerdict keys_judge(int cmd, const KeyPress* p, KeyCombo* k, Buf* why);
void keys_give(int cmd, KeyCombo k, Buf* news);
void keys_said(int cmd, bool again, Buf* out);
bool keys_listening(struct Win* w);
bool keys_hear(const KeyPress* p);

struct Settings;
void keys_load(struct Settings* s, Str id, Str combo);
void keys_save(const struct Settings* s, void (*line)(void* ud, Str id, Str combo), void* ud);
void keys_forget(void);
#endif
