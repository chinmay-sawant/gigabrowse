#include "openers.h"

/**
 * Find no application.
 * @param out (Opener*)
 * @param max (int)
 * @return (int) 0
 */
int plat_openers(Opener* out, int max) { return 0; }

/**
 * Do nothing: none was found.
 * @param with (const Opener*)
 * @param url (const char*)
 * @return (void)
 */
void plat_open_in(const Opener* with, const char* url) {}
