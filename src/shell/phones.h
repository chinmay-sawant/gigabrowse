#ifndef SHELL_PHONES_H
#define SHELL_PHONES_H
#include "shell.h"
#include "os.h"
#include "phonelink.h"

enum { DOOR_NET = PHONE__N, DOOR_OPENED, DOOR_DEAD, DOOR_ENTER, DOOR_LEAVE, DOOR_CALL, DOOR_DIAL };

typedef struct DoorNote {
    PhoneMsg m;
    char* text;
    size_t n;
    OsAddr at;
    OsNear lan;
} DoorNote;

typedef VEC(DoorNote) DoorNotes;

bool pdoor_open(Net* wake);
void pdoor_close(void);
void pdoor_order(const PhoneMsg* m, const OsAddr* at);
void pdoor_news(DoorNotes* out);
void pdoor_note_free(DoorNote* n);

extern bool (*pdoor_near)(OsNear* out);
extern u16 pdoor_udp;
extern bool pdoor_any;
extern f64 pdoor_look_ms;

#define PHONES_MOST 8
#define PHONE_NETS 12
#define PHONE_ITEMS 6

typedef struct Phone {
    char *id, *name;
    Buf cert;
    u32 conn;
    bool dialled;
    f64 since;
} Phone;

typedef struct PhoneGuest {
    u32 conn;
    OsAddr at;
    char *id, *name;
    Buf cert, open;
    bool ours;
    bool dialled;
    f64 since;
    PhoneProof proof;
    bool ask;
    bool began;
    bool yes, agreed;
    char key[PHONE_KEY + 1];
    f64 due;
} PhoneGuest;

typedef struct PhoneNet {
    char id[33];
    char* name;
} PhoneNet;

typedef struct PhoneItem {
    int id;
    PhoneGift kind;
    char *phone, *from, *text, *link;
    char code[PHONE_CODE + 1];
    char *host, *frame;
    f64 code_till, till;
} PhoneItem;

typedef struct PhoneState {
    bool on, own;
    char net[33];
    char router[48];
    u16 port;
    OsAddr me;
    const char* name;
    const char* bad;
    f64 seeking;
} PhoneState;

extern f64 phones_seek_ms, phones_ask_ms;

void phones_state(PhoneState* out);
const Phone* phones_at(size_t i);
const PhoneGuest* phones_guest(int i);
const PhoneNet* phones_net(size_t i);
const PhoneItem* phones_item(int i);
const PhoneItem* phones_item_by(int id);
const char* phones_switch(bool on, Str name);
void phones_rename(Str name);
void phones_own_net(bool own);
void phones_seek(bool on);
void phones_ask(u32 conn);
void phones_answer(u32 conn, bool yes);
void phones_drop(const char* id);
void phones_forget(void);
void phones_take(Win* w, int item);
void phones_item_done(int id);
f64 phones_pump(f64 now);
void phones_close(void);
bool phones_can_send(const Tab* t);
void phones_put_name(const char* name, Buf* b);
const char* phones_title(int cmd, const char* title, bool on_phone);
void phones_send(Win* w);
const PhoneItem* phones_code(Str at, Str top);
#endif
