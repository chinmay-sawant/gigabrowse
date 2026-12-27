#include "../test.h"

/**
 * Do nothing: the loop draws.
 * @param p (PWin*)
 * @return (void)
 */
static void render(PWin* p) {}

/**
 * Say that windows can open; app_init() must have run.
 * @return (bool)
 */
static bool hid_start(void) {
    running = true;
    return true;
}

/**
 * Close all windows; app_free() comes next.
 * @return (void)
 */
static void hid_stop(void) {
    for (size_t i = 0; i < app.wins.n; i++)
        drop(app.wins.p[i]);
    running = false;
}

/**
 * Run the main loop for ms milliseconds.
 * @param ms (f64)
 * @return (void)
 */
static void hid_run(f64 ms) {
    f64 end = now_ms() + ms;
    while (now_ms() < end) {
        plat_wake();
        round_once();
        os_sleep(1);
    }
}

/**
 * Send a key to the window.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @param mods (unsigned long) none are known here
 * @param as_equiv (bool)
 * @return (void)
 */
static void hid_key(Win* w, int vk, const char* chars, unsigned long mods, bool as_equiv) {
    CHECK(!mods && !as_equiv);
    drv_key(w, vk, chars, (Mods){0}, false);
    hid_run(1);
}
