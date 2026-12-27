#include "release.h"

/**
 * Return the folder of the usual profile, which never had another name here.
 * @return (char*) for the caller to free
 */
char* profile_find_dir(void) { return profile_default_dir(); }
