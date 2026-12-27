#ifndef ENGINE_PICKER_H
#define ENGINE_PICKER_H
#include "input.h"

#define PICK_PAD 12.f
#define PICK_CELL_W 36.f
#define PICK_CELL_H 32.f
#define PICK_HEAD 34.f
#define PICK_WEEK 22.f
#define PICK_COL_W 52.f
#define PICK_ROW 30.f
#define PICK_FOOT 38.f
#define PICK_GAP 14.f
#define PICK_SQUARE_H 150.f
#define PICK_COLOR_W 252.f
#define PICK_SWATCH 22.f
#define PICK_SWATCHES 27

typedef enum { VIEW_DAYS, VIEW_MONTHS, VIEW_YEARS } PickView;

typedef enum {
    PART_GRID,
    PART_HOUR,
    PART_MINUTE,
    PART_SECOND,
    PART_HALF,
    PART_SQUARE,
    PART_HUE,
    PART_SWATCHES
} PickPart;

typedef enum {
    HIT_NONE,
    HIT_PREV,
    HIT_NEXT,
    HIT_TITLE,
    HIT_CELL,
    HIT_ITEM,
    HIT_NOW,
    HIT_CLEAR,
    HIT_SQUARE,
    HIT_HUE,
    HIT_SWATCH
} HitWhat;

typedef struct PickHit {
    u8 what, part;
    i64 v;
} PickHit;

typedef struct PickItem {
    int v;
    bool ok;
} PickItem;

typedef enum { PICK_NOTHING, PICK_DRAW, PICK_LIVE, PICK_DONE, PICK_SHUT, PICK_LEAVE } PickResult;

struct Picker {
    ControlType type;
    CalendarWords words;
    const char *today, *now, *clear;
    bool dark, optional;
    bool has_lo, has_hi, wraps;
    f64 lo, hi, step, base;
    bool has_value, moved;
    f64 value;
    i64 day, today_day;
    int clock, clock_now;
    int y, m;
    PickView view;
    PickPart part;
    f32 scroll[3];
    f32 hue, sat, val;
    char hex[8];
    int nhex, nswatch, swatch;
    Color swatches[PICK_SWATCHES];
    PickHit hot, held;
    Buf out;
};

Str picker_locale(void);
bool pick_has_grid(const Picker* k);
bool pick_has_clock(const Picker* k);
bool pick_ok(const Picker* k, PickView view, i64 cell);
int pick_items(const Picker* k, PickPart part, PickItem out[60]);
int pick_item_now(const Picker* k, PickPart part);
int pick_first(const Picker* k);
i64 pick_cell(const Picker* k, int i);
int pick_ncells(const Picker* k);
Rect pick_cell_place(const Picker* k, int i);
Rect pick_grid(const Picker* k);
Rect pick_column(const Picker* k, PickPart part);
Rect pick_place(const Picker* k, HitWhat what);
bool pick_chosen(const Picker* k, i64 cell);
i64 pick_cursor(const Picker* k);
bool pick_has_part(const Picker* k, PickPart part);
void pick_now(i64* day, int* clock);
void color_open(Picker* k, Element* e);
Color color_now(const Picker* k);
PickResult color_mouse(Picker* k, f32 x, f32 y, int phase);
PickResult color_command(Picker* k, Str cmd);
PickResult color_type(Picker* k, Str text);
Rect color_place(const Picker* k, HitWhat what, int i);
f32 color_height(const Picker* k);
void color_say(const Picker* k, Buf* out);
Color color_of_hsv(f32 h, f32 s, f32 v);
#endif
