#include "shell.h"

const bool plat_hands_off = false;

/**
 * Let other devices go on with a page.
 * @param url (const char*) NULL: with none
 * @return (void)
 */
void plat_handoff(const char* url) { UNUSED(url); }
