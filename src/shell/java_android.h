#ifndef SHELL_JAVA_ANDROID_H
#define SHELL_JAVA_ANDROID_H
#include "base.h"
#include "os.h"
#include <android/input.h>
#include <android/native_activity.h>

typedef enum {
    SOFT_TEXT,
    SOFT_LINES,
    SOFT_ADDRESS,
    SOFT_EMAIL,
    SOFT_PHONE,
    SOFT_NUMBER,
    SOFT_PASSWORD
} SoftKind;

typedef void SoftSink(const u16* text, size_t n, int from, int to, int round);

void java_start(ANativeActivity* a, SoftSink* typed);
void java_end(const ANativeActivity* a);
void java_serve(void);
void java_key_text(const AInputEvent* e, u32* types, u32* plain);
int java_screen(ANativeActivity* a, bool* dark);
bool java_intent(ANativeActivity* a, Buf* out);

bool java_near(OsNear* out);

bool java_clip_read(Buf* out);
void java_clip_write(Str s, bool secret);
void java_share(Str url, Str title);
void java_view(const char* url);
void java_downloads(void);
bool java_viewer(const char* url, Buf* name);
void java_keyboard(bool on, SoftKind kind, int round);
void java_full_screen(bool on);
void java_bars(bool dark);
bool java_seal(bool open, Str in, Buf* out);
void java_secret(bool on);
void java_to_back(void);
void java_finish(void);
#endif
