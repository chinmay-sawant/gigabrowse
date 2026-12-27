#include "native.h"

const NativeFolders native_folders = {NULL, {NULL}};

/**
 * Trust no file.
 * @param path (const char*)
 * @param program (bool)
 * @param real (Buf*)
 * @return (bool)
 */
bool native_sound(const char* path, bool program, Buf* real) {
    UNUSED(path);
    UNUSED(program);
    UNUSED(real);
    return false;
}

/**
 * Start nothing.
 * @param program (const char*)
 * @param arg (const char*)
 * @param wake (void (*)(void))
 * @return (NativeRun*)
 */
NativeRun* native_start(const char* program, const char* arg, void (*wake)(void)) {
    UNUSED(program);
    UNUSED(arg);
    UNUSED(wake);
    return NULL;
}

/**
 * Say nothing.
 * @param r (NativeRun*)
 * @param json (Str)
 * @return (bool)
 */
bool native_say(NativeRun* r, Str json) {
    UNUSED(r);
    UNUSED(json);
    return false;
}

/**
 * Hear nothing.
 * @param r (NativeRun*)
 * @param json (Buf*)
 * @return (bool)
 */
bool native_hear(NativeRun* r, Buf* json) {
    UNUSED(r);
    UNUSED(json);
    return false;
}

/**
 * Have nothing that goes on.
 * @param r (NativeRun*)
 * @param why (const char**)
 * @return (bool)
 */
bool native_over(NativeRun* r, const char** why) {
    UNUSED(r);
    *why = NULL;
    return true;
}

/**
 * Stop nothing.
 * @param r (NativeRun*)
 * @return (void)
 */
void native_stop(NativeRun* r) { UNUSED(r); }

/**
 * End nothing.
 * @return (void)
 */
void native_quit(void) {}
