#ifndef SHELL_NATIVE_H
#define SHELL_NATIVE_H
#include "base.h"

enum {
    NATIVE_IN      = 1 << 20,
    NATIVE_OUT     = 16 << 20,
    NATIVE_FILE    = 64 << 10,
    NATIVE_NAME    = 128,
    NATIVE_WAITING = 256
};

typedef struct NativeApp {
    char *name, *about;
    char* program;
} NativeApp;

typedef enum { NATIVE_FOUND, NATIVE_MISSING, NATIVE_BARRED, NATIVE_UNSOUND } NativeFind;

extern bool native_everywhere;

bool native_name_ok(Str name);
NativeFind native_read(Str json, Str name, Str id, NativeApp* out);
NativeFind native_find(Str name, Str id, NativeApp* out);
void native_app_free(NativeApp* a);

typedef enum { FRAME_MORE, FRAME_WHOLE, FRAME_WRONG } NativeFrame;

NativeFrame native_frame(Str in, Str* json, size_t* used);
void native_put(Buf* out, Str json);

typedef struct NativeFolders {
    const char* own;
    const char* system[4];
} NativeFolders;

extern const NativeFolders native_folders;

bool native_sound(const char* path, bool program, Buf* real);

typedef struct NativeRun NativeRun;

NativeRun* native_start(const char* program, const char* arg, void (*wake)(void));
bool native_say(NativeRun* r, Str json);
bool native_hear(NativeRun* r, Buf* json);
bool native_over(NativeRun* r, const char** why);
void native_stop(NativeRun* r);
void native_quit(void);
#endif
