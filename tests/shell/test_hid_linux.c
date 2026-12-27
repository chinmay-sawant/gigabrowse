#include "../../src/shell/hid_linux.c"
#include "../scratch.h"
#include "../test.h"
#include <termios.h>

static const u8 key_facts[] = {0x06, 0xD0, 0xF1, 0x09, 0x01, 0xA1, 0x01, 0x09, 0x20, 0x15, 0x00,
                               0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x40, 0x81, 0x02, 0xC0};
static const u8 keyboard[]  = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x75, 0x01, 0x95, 0x08, 0xC0};

static ScratchPath dir;
static atomic_bool stop;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CtapPort got[4];
static int count;

/**
 * Take a key that was found.
 * @param ud (void*)
 * @param port (CtapPort)
 * @return (void)
 */
static void taken(void* ud, CtapPort port) {
    UNUSED(ud);
    pthread_mutex_lock(&lock);
    if (count < 4)
        got[count++] = port;
    pthread_mutex_unlock(&lock);
}

/**
 * Thread: look for keys.
 * @param ud (void*)
 * @return (void*)
 */
static void* looks(void* ud) {
    hid_watch(&stop, taken, ud);
    return NULL;
}

/**
 * Wait until so many keys were found, or a while when there are more than that already.
 * @param n (int)
 * @return (bool)
 */
static bool found_all(int n) {
    int now = -1;
    for (const f64 end = now_ms() + 10000; now != n && now_ms() < end; os_sleep(20)) {
        pthread_mutex_lock(&lock);
        now = count;
        pthread_mutex_unlock(&lock);
    }
    return now == n;
}

/**
 * Plug a device in.
 * @param number (int)
 * @param facts (Str) its report descriptor
 * @param device (bool) false: only what /sys says, as when its file is not there yet
 * @return (int) our end of it
 */
static int plug(int number, Str facts, bool device) {
    char path[800];
    snprintf(path, sizeof path, "%s/sys/hidraw%d/device", dir, number);
    CHECK(os_make_dirs(path));
    snprintf(path, sizeof path, "%s/sys/hidraw%d/device/report_descriptor", dir, number);
    CHECK(file_write(path, facts));
    snprintf(path, sizeof path, "%s/dev/hidraw%d", dir, number);
    const int end = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    struct termios raw;
    CHECK(end >= 0 && !grantpt(end) && !unlockpt(end) && !tcgetattr(end, &raw));
    cfmakeraw(&raw);
    CHECK(!tcsetattr(end, TCSANOW, &raw));
    CHECK(!symlink(device ? ptsname(end) : "/nonexistent", path));
    return end;
}

/**
 * Tell which descriptors are those of keys, damaged ones among them.
 * @return (void)
 */
static void test_facts(void) {
    CHECK(is_key(key_facts, sizeof key_facts) && !is_key(keyboard, sizeof keyboard));
    CHECK(!is_key(key_facts, 0));
    for (size_t n = 0; n < 6; n++)
        CHECK(!is_key(key_facts, n));
    static const u8 wide[]  = {0x0B, 0x01, 0x00, 0xD0, 0xF1, 0xA1, 0x01},
                    odd[]   = {0xFE, 0xFF, 0x00, 0x06, 0xD0, 0xF1, 0x09, 0x01, 0xA1, 0x01},
                    other[] = {0x06, 0xD0, 0xF1, 0x09, 0x02, 0xA1, 0x01};
    CHECK(is_key(wide, sizeof wide) && !is_key(odd, sizeof odd) && !is_key(other, sizeof other));
    u32 seed = 7;
    for (int i = 0; i < 200000; i++) {
        u8* d          = xmalloc(24);
        const size_t n = (size_t)i % 24;
        for (size_t k = 0; k < n; k++)
            d[k] = (u8)((seed = seed * 1103515245 + 12345) >> 16);
        is_key(d, n);
        free(d);
    }
}

/**
 * Talk to a key both ways, pull it out, and plug one in with the same number.
 * @return (void)
 */
static void test_keys(void) {
    pthread_t id;
    const int board = plug(0, str_n((const char*)keyboard, sizeof keyboard), true),
              key   = plug(1, str_n((const char*)key_facts, sizeof key_facts), true);
    CHECK(!pthread_create(&id, NULL, looks, NULL) && found_all(1));
    CtapPort p = got[0];
    u8 out[HID_REPORT], in[HID_REPORT + 1] = {9};
    for (int i = 0; i < HID_REPORT; i++)
        out[i] = (u8)(i * 7);
    CHECK(p.recv(p.ud, in, 20) == 0);
    CHECK(p.send(p.ud, out) && read(key, in, sizeof in) == (ssize_t)sizeof in);
    CHECK(in[0] == 0 && !memcmp(in + 1, out, sizeof out));
    CHECK(write(key, out, sizeof out) == (ssize_t)sizeof out);
    CHECK(p.recv(p.ud, in, 5000) == 1 && !memcmp(in, out, sizeof out));
    char path[800];
    snprintf(path, sizeof path, "%s/dev/hidraw1", dir);
    os_sleep(3 * LOOK_MS);
    CHECK(count == 1);
    CHECK(!unlink(path) && !close(key));
    CHECK(p.recv(p.ud, in, 5000) == -1);
    p.close(p.ud);
    os_sleep(3 * LOOK_MS);
    const int next = plug(1, str_n((const char*)key_facts, sizeof key_facts), true);
    CHECK(found_all(2));
    const int late = plug(2, str_n((const char*)key_facts, sizeof key_facts), false);
    os_sleep(3 * LOOK_MS);
    snprintf(path, sizeof path, "%s/dev/hidraw2", dir);
    CHECK(count == 2 && !unlink(path) && !symlink(ptsname(late), path) && found_all(3));
    atomic_store(&stop, true);
    pthread_join(id, NULL);
    for (int i = 1; i < count; i++)
        got[i].close(got[i].ud);
    close(board);
    close(next);
    close(late);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    char devices[700], facts[700];
    if (!scratch_new(dir, "hid"))
        return 1;
    snprintf(devices, sizeof devices, "%s/dev", dir);
    snprintf(facts, sizeof facts, "%s/sys", dir);
    CHECK(os_make_dirs(devices) && os_make_dirs(facts));
    hid_devices = devices;
    hid_facts   = facts;
    test_facts();
    test_keys();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
