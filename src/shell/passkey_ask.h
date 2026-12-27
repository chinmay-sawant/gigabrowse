#ifndef SHELL_PASSKEY_ASK_H
#define SHELL_PASSKEY_ASK_H
#include "keyrun.h"
#include "passkeys.h"

typedef enum { PK_OFF, PK_MAKE, PK_PICK, PK_KEY, PK_PIN, PK_WHO, PK_MAKER, PK_SAY } PasskeyStep;

#define PASSKEY_ROWS 5

typedef enum {
    PKC_NONE,
    PKC_ROW,
    PKC_PIN = PKC_ROW + PASSKEY_ROWS,
    PKC_KEY,
    PKC_CANCEL,
    PKC_DO,
    PKC__N
} PasskeyControl;

typedef struct PasskeyRow {
    Str id, name;
} PasskeyRow;

typedef struct PasskeyAsk {
    AuthnAsk ask;
    u8 step;
    VEC(PasskeyRow) rows;
    Arena mem;
    int at, first;
    int kbd;
    KeyRun* run;
    RunState state;
    CtapEnd end;
    int left;
    bool wrong;
    Buf pin;
    AuthnAnswer got;
    const char* say;
    AuthnResult then;
    const char* note;
    f64 due;
    bool busy;
    char no[LOGIN_ORIGIN];
    int said;
    VEC(u32) replaced;
    bool took;
    f64 since;
    Rect box, item[PKC__N];
} PasskeyAsk;

bool passkey_asked(void* ud, AuthnAsk* a);
void passkey_called_off(void* ud, u32 token);
void passkey_told(void* ud, const AuthnSignal* s);

f64 passkey_pump(f64 now);
void passkey_drop(Tab* t);
PasskeyAsk* passkey_shown(const Win* w);
void passkey_press(Win* w, int control);
bool passkey_key(Win* w, const KeyInfo* k, bool down, bool* done);
bool passkey_type(Win* w, Str text);
bool passkey_edit(Win* w, Str cmd);
bool passkey_waits(const Tab* t, Str origin);
size_t passkey_offers(const Tab* t, const Passkey** out, size_t max);
void passkey_use(Win* w, Str id);
extern bool passkey_no_haste;

int passkey_main(const PasskeyAsk* p);
void passkey_title(const PasskeyAsk* p, Buf* out);
void passkey_text(const PasskeyAsk* p, Buf* out);
bool passkey_text_bad(const PasskeyAsk* p);
void passkey_layout(Win* w);
Rect passkey_drawn(const Win* w);
Rect passkey_rect(const Win* w, int control);
HitId passkey_hit(const Win* w, f32 x, f32 y);
void passkey_name(const Win* w, int control, Buf* out);
void passkey_paint(Win* w, Canvas* c, const Theme* t);
#endif
