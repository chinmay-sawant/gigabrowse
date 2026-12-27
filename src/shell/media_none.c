#include "media.h"
#include "shell.h"

/**
 * Leave the playback without means, and say so.
 * @return (void)
 */
void plat_media_init(void) { media_absent = true; }
