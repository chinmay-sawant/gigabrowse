#ifndef SHELL_KEEP_UI_H
#define SHELL_KEEP_UI_H
#include "keep_far.h"
#include "keep_copy.h"
#include "seek.h"
#include "kit.h"
#include "window_priv.h"

typedef enum {
    KC_CARD,
    KC_CLOSE,
    KC_NOTE,
    KC_PLACE,
    KC_COPY,
    KC_REMOVE,
    KC_DONE,
    KC__N
} KeptControl;

typedef struct KeptCard {
    int tab;
    char* url;
    bool fresh;
    bool told;
    int high;
    TextField note;
    f64 until;
    f64 since;
    Rect r[KC__N];
} KeptCard;

void keep_toggle(Win* w, Tab* t);
void keep_highlight(Win* w, Tab* t);
bool keep_can(const Tab* t);
void keep_copy_now(Tab* t, Str url);
bool keep_copying(Str url);
void keep_watch(Tab* t);
void keep_told(void* ud, HostTopic what, Str bytes, Buf* out);
int keep_of_site(Str url);
f64 keep_pump(f64 now);
extern f64 keep_settle_ms;
void keep_ends(void);
int kept_find(Str url);
Keep* keep_of(const Tab* t, Str url);
void keeps_offer(Win* w, Str typed);
void keeps_seek(Seek* q, SeekList* out);
void keep_show_copy(Win* w, Str url);
void keep_copy_url(const Keep* x, Buf* out);
void kept_offer(Element* into, Str url);
void keep_marks_again(Str url);

void kept_open(Win* w, const Tab* t, Str url, int high, bool fresh);
void kept_close(Win* w);
void kept_focus(Win* w);
bool kept_on(const Win* w);
void kept_layout(Win* w, Geom* g);
Rect kept_rect(const Win* w, int item);
HitId kept_hit(const Win* w, f32 x, f32 y);
void kept_paint(Win* w, Canvas* c, const Theme* t, f64 now);
void kept_press(Win* w, int item, f32 x, int clicks, bool shift);
void kept_name(Win* w, int item, Buf* out);
const char* kept_role(int item);
TextField* kept_field(Win* w);
Rect kept_field_box(const Win* w);
bool kept_command(Win* w, Str cmd);
f64 kept_tick(Win* w, f64 now);
#endif
