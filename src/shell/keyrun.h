#ifndef SHELL_KEYRUN_H
#define SHELL_KEYRUN_H
#include "ctap.h"
#include "softkey.h"

typedef enum { RUN_WAITS, RUN_WORKS, RUN_TOUCH, RUN_PIN, RUN_PICK, RUN_DONE, RUN_FAILED } RunState;

#define RUN_ACCOUNTS 32

typedef struct RunView {
    RunState state;
    CtapEnd end;
    int left;
    bool wrong;
    const AuthnAccount* who;
    int n;
} RunView;

typedef struct KeyRun KeyRun;

KeyRun* keyrun_start(const AuthnAsk* a);
RunView keyrun_look(KeyRun* r);
void keyrun_pin(KeyRun* r, Str pin);
void keyrun_pick(KeyRun* r, int i);
void keyrun_take(KeyRun* r, AuthnAnswer* out);
void keyrun_stop(KeyRun* r);

#define SOFT_MAX 6
extern SoftKey* soft_plugged[SOFT_MAX];

extern const bool hid_can;
void hid_watch(const atomic_bool* stop, void (*found)(void* ud, CtapPort port), void* ud);
#endif
