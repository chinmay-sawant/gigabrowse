#ifndef WEBAX_H
#define WEBAX_H
#include "aria.h"

typedef enum {
    WAX_NONE,
    WAX_TEXT,
    WAX_HEADING,
    WAX_LINK,
    WAX_IMAGE,
    WAX_BUTTON,
    WAX_CHECK,
    WAX_RADIO,
    WAX_POPUP,
    WAX_SLIDER,
    WAX_FIELD,
    WAX_AREA,
    WAX_GROUP,
    WAX_METER,
    WAX_LINE
} WebAxRole;

enum {
    WAS_EXPANDED  = 1 << 0,
    WAS_COLLAPSED = 1 << 1,
    WAS_MENU      = 1 << 2,
    WAS_REQUIRED  = 1 << 3,
    WAS_INVALID   = 1 << 4,
    WAS_READONLY  = 1 << 5,
    WAS_VISITED   = 1 << 6,
    WAS_BUSY      = 1 << 7,
    WAS_MODAL     = 1 << 8,
    WAS_ATOMIC    = 1 << 9,
    WAS_SELECTED  = 1 << 10,
    WAS_MIXED     = 1 << 11,
    WAS_POLITE    = 1 << 12,
    WAS_ASSERTIVE = 1 << 13,
    WAS_VERTICAL  = 1 << 14,
    WAS_SECRET    = 1 << 15,
    WAS_TOGGLE    = 1 << 16,
    WAS_SWITCH    = 1 << 17,
    WAS_FOCUSABLE = 1 << 18,
    WAS_MANY      = 1 << 19,
    WAS_NAMED     = 1 << 20,
    WAS_KEPT      = 1 << 21
};

typedef struct WebAxItem {
    u8 role, level;
    bool on, disabled, focused;
    const char *label, *value;
    Rect r;
    const Node* node;
    u8 aria;
    int up, end;
    u32 is;
    const char *help, *error, *hint, *url, *lang, *says;
    const char *keys, *current;
    int row, col, rows, cols;
    int pos, count;
    i8 sort;
    f32 min, max, now;
    u32 at, n;
    u32 frame;
} WebAxItem;

typedef struct WebAxRun {
    u32 at, n, off;
    const Text* text;
} WebAxRun;

typedef struct WebAx {
    WebAxItem* p;
    size_t n, cap;
    VEC(u16) text;
    VEC(WebAxRun) runs;
    Arena strings;
    u64 stamp;
    bool full;
    bool far;
} WebAx;

typedef struct WebAxWatch {
    u64 stamp;
    const Node *focus, *active, *anchor, *caret;
    u32 anchor_off, caret_off;
    u64 field, range;
    bool types, edits, incomplete;
} WebAxWatch;

typedef enum { WEBAX_GONE, WEBAX_DONE, WEBAX_CLICK } WebAxPress;

void webax_collect(Page* p, WebAx* out);
void webax_watch(Page* p, WebAxWatch* out, bool now);
Element* webax_reveal(Page* p, const Node* node);
WebAxPress webax_press(Page* p, const Node* node, bool focus_only, f32* x, f32* y);

typedef struct WebAxAim {
    f32 x, y;
    bool seen, reach;
    bool file;
} WebAxAim;

typedef enum { WEBAX_USE_CLICK, WEBAX_USE_TYPE, WEBAX_USE_CHOOSE, WEBAX_USES } WebAxUse;

bool webax_aim(Page* p, const Node* node, WebAxAim* out);
bool webax_use(Page* p, const Node* node, WebAxUse what, Str text, bool enter,
               bool (*go_on)(void* ud), void* ud);
void webax_free(WebAx* l);
u64 webax_stamp(Page* p);
u64 webax_mixed(u64 mix, Str v);
Rect webax_rect(Win* w, const WebAxItem* it);
Element* webax_find(Page* p, const Node* node);
Element* webax_active(Page* p);
bool webax_editable(const Element* e);
Page* webax_page_of(Page* p, const Document* d);

const char* webax_role(const WebAxItem* it);
const char* webax_subrole(const WebAxItem* it);
const char* webax_says(const WebAxItem* it);
bool webax_has_value(const WebAxItem* it);
bool webax_has_state(const WebAxItem* it);
bool webax_can_focus(const WebAxItem* it);
bool webax_match(const WebAx* l, int i, Str key, int from);
int webax_search(const WebAx* l, int from, bool forward, const Str* keys, int nkeys, Str text,
                 int within);

typedef enum { WEBAX_CHAR, WEBAX_WORD, WEBAX_LINE, WEBAX_SENTENCE, WEBAX_PARAGRAPH } WebAxUnit;

u32 webax_step(const WebAx* l, Page* p, u32 at, WebAxUnit unit, bool forward);
void webax_around(const WebAx* l, Page* p, u32 at, WebAxUnit unit, u32* from, u32* to);
void webax_string(const WebAx* l, u32 from, u32 to, Buf* out);
int webax_item_at(const WebAx* l, u32 at);
void webax_frame_offset(Page* f, const Page* top, f32* dx, f32* dy);
Rect webax_bounds(const WebAx* l, Page* p, u32 from, u32 to);
bool webax_point(const WebAx* l, u32 at, bool end, DomPoint* out);
bool webax_offset(const WebAx* l, DomPoint at, u32* out);
bool webax_offset_at(const WebAx* l, Page* p, f32 x, f32 y, u32* out);
bool webax_selection(const WebAx* l, Page* p, u32* from, u32* to);
bool webax_select(const WebAx* l, Page* p, u32 from, u32 to);

Element* webax_field(const WebAx* l, int i);
bool webax_field_range(const WebAx* l, Page* p, int i, u32* from, u32* to);
bool webax_field_select(const WebAx* l, Page* p, int i, u32 from, u32 to);
Rect webax_field_rect(const WebAx* l, Page* p, int i, u32 from, u32 to);
int webax_field_line(const WebAx* l, Page* p, int i, u32 at);
bool webax_field_line_range(const WebAx* l, Page* p, int i, int line, u32* from, u32* to);

typedef struct WebAxLive WebAxLive;
WebAxLive* webax_live_new(void);
void webax_live_free(WebAxLive* v);
bool webax_live_news(WebAxLive* v, const WebAx* l, const Document* doc, Buf* out);
#endif
