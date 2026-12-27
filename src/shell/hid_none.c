#include "keyrun.h"
#include "os.h"

const bool hid_can = false;

/**
 * Wait until the search is given up.
 * @param stop (const atomic_bool*)
 * @param found (void (*)(void* ud, CtapPort port))
 * @param ud (void*)
 * @return (void)
 */
void hid_watch(const atomic_bool* stop, void (*found)(void* ud, CtapPort port), void* ud) {
    while (!atomic_load(stop))
        os_sleep(200);
}
