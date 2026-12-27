#ifndef SHELL_PALETTE_H
#define SHELL_PALETTE_H
#include "shell.h"
#include "seek.h"

typedef enum {
    STEP_MOVE,
    STEP_OPEN,
    STEP_THEME,
    STEP_ZOOM,
    STEP_CLEAR,
    STEP_SPACE,
    STEP_COPY,
    STEP_SETTINGS,
    STEP_VALUES,
    STEP_ACTIONS,
    STEP_KEYS
} PaletteStep;

typedef struct PaletteWay {
    int step;
    SeekRow on;
    char* label;
    char* typed;
    int sel;
} PaletteWay;

typedef struct Palette {
    SeekList list;
    VEC(PaletteWay) way;
    int sel;
    bool moved;
    f32 scroll;
    KeyCombo heard;
    char* why;
    bool chosen, password;
} Palette;

/**
 * Tell whether the field over the page is that of Command-K.
 * @param w (const Win*)
 * @return (bool)
 */
static inline bool palette_on(const Win* w) { return w->bar == BAR_COMMANDS && w->palette; }

void palette_open(Win* w, Str typed);
void palette_drop(Win* w);
bool palette_command(Win* w, int cmd);
void palette_edited(Win* w);
void palette_go_in(Win* w, int step, int row);
bool palette_go_back(Win* w);
void palette_fill(Win* w);
bool palette_edit(Win* w, Str cmd);
bool palette_key(Win* w, const KeyInfo* k);
u8 command_state(int cmd, bool checked);
void palette_run(Win* w, int row, bool aside);

bool palette_listens(const Win* w);
bool palette_hear(Win* w, const KeyPress* p);
void palette_listen(Win* w, int row);
void keys_actions(int cmd, Seek* q, SeekList* l);
void keys_fill(Win* w, SeekList* l);
bool keys_run(Win* w, const SeekRow* r);

void steps_find(Win* w, Seek* q, SeekList* l);
const char* step_id(int step);
void step_enter(int step);
void step_fill(Win* w, const PaletteWay* way, Str typed, Seek* q, SeekList* l);
bool step_run(Win* w, const SeekRow* r, const SeekRow* on);

void settings_find(Seek* q, bool all, SeekList* l);
void settings_values(int i, Seek* q, SeekList* l);
const char* setting_id(int i, char* out);
int setting_other(int i);
void setting_set(int i, int v);

void palette_layout(Win* w, Geom* g);
Rect palette_rect(const Win* w, int row);
int palette_hit(const Win* w, f32 y);
void palette_paint(Win* w, Canvas* c, const Theme* t, f64 now);
void palette_reveal(Win* w);
void palette_wheel(Win* w, f32 dy);
void palette_name(Win* w, int row, Buf* b);

typedef struct CommandLook {
    int cmd;
    u8 icon;
    char how;
    const char* also;
} CommandLook;

const CommandLook* command_look(int cmd);

void used_note(Str typed, const char* id);
f32 used_boost(Str typed, const char* id);
const char* used_recent(int i);
bool used_hint(const char* id);
void used_clear(void);
#endif
