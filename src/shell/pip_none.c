#include "shell.h"

/**
 * Do nothing: there is no such window.
 * @param r (Rect)
 * @param at_place (bool)
 * @return (void)
 */
void plat_pip_open(Rect r, bool at_place) {}

/**
 * Do nothing.
 * @param ratio (f32)
 * @return (void)
 */
void plat_pip_shape(f32 ratio) {}

/**
 * Do nothing.
 * @param f (const struct MediaFrame*)
 * @return (void)
 */
void plat_pip_frame(const struct MediaFrame* f) {}

/**
 * Do nothing.
 * @return (void)
 */
void plat_pip_dirty(void) {}

/**
 * Do nothing.
 * @return (void)
 */
void plat_pip_close(void) {}
