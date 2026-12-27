#include "release.h"

/**
 * Know of no other version.
 * @return (Stage)
 */
Stage stage_read(void) { return (Stage){0}; }

/**
 * Know of no other version.
 * @return (Stage)
 */
Stage stage_settle(void) { return (Stage){0}; }

/**
 * Refuse a new version.
 * @param package (Str)
 * @param n (const Notice*)
 * @param why (const char**)
 * @return (bool)
 */
bool stage_prepare(Str package, const Notice* n, const char** why) {
    *why = "This build cannot be replaced.";
    return false;
}

/**
 * Do nothing: no other version lies anywhere.
 * @return (void)
 */
void stage_drop(void) {}

/**
 * Go on with this version.
 * @param args (char* const*)
 * @param why (const char**)
 * @return (bool)
 */
bool stage_begin(char* const* args, const char** why) {
    *why = "This build cannot be replaced.";
    return false;
}

/**
 * Do nothing: no version is on trial.
 * @param args (char* const*)
 * @return (void)
 */
void stage_boot(char* const* args) {}

/**
 * Watch nothing.
 * @param path (const char*)
 * @param args (char* const*)
 * @param n (int)
 * @return (int) the exit code of a program that was asked for what it cannot do
 */
int stage_watch(const char* path, char* const* args, int n) { return 2; }
