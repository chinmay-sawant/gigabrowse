#include "keyrun.h"
#include "os.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

enum { FIDO_PAGE = 0xF1D0, FIDO_USAGE = 1, LOOK_MS = 200, DESCRIPTOR_MAX = 4096 };

static const char* hid_devices = "/dev";
static const char* hid_facts   = "/sys/class/hidraw";

const bool hid_can = true;

typedef struct Seen {
    int number;
    ino_t file;
    bool here;
} Seen;

/**
 * Tell whether the first collection of a report descriptor is that of a security key.
 * @param d (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool is_key(const u8* d, size_t n) {
    enum { LONG_ITEM = 0xFE, USAGE_PAGE = 0x04, USAGE = 0x08, COLLECTION = 0xA0, KIND = 0xFC };

    u32 page = 0, usage = 0;
    for (size_t i = 0; i < n;) {
        const int size = (d[i] & 3) == 3 ? 4 : d[i] & 3;
        const int kind = d[i] & KIND;
        u32 value      = 0;
        if (d[i] == LONG_ITEM || i + 1 + (size_t)size > n)
            return false;
        for (int k = 0; k < size; k++)
            value |= (u32)d[i + 1 + (size_t)k] << 8 * k;
        if (kind == USAGE_PAGE)
            page = value;
        else if (kind == USAGE)
            usage = size == 4 ? value : page << 16 | value;
        else if (kind == COLLECTION)
            return usage == ((u32)FIDO_PAGE << 16 | FIDO_USAGE);
        i += 1 + (size_t)size;
    }
    return false;
}

/**
 * CtapPort.send.
 * @param ud (void*) its descriptor
 * @param report (const u8[HID_REPORT])
 * @return (bool)
 */
static bool hid_send(void* ud, const u8 report[HID_REPORT]) {
    u8 all[HID_REPORT + 1] = {0};
    memcpy(all + 1, report, HID_REPORT);
    return write(*(int*)ud, all, sizeof all) == (ssize_t)sizeof all;
}

/**
 * CtapPort.recv.
 * @param ud (void*)
 * @param report (u8[HID_REPORT])
 * @param ms (int)
 * @return (int)
 */
static int hid_recv(void* ud, u8 report[HID_REPORT], int ms) {
    struct pollfd p = {*(int*)ud, POLLIN, 0};
    const int ready = poll(&p, 1, ms);
    if (ready <= 0)
        return ready == 0 || errno == EINTR ? 0 : -1;
    memset(report, 0, HID_REPORT);
    const ssize_t n = read(p.fd, report, HID_REPORT);
    return n > 0 ? 1 : n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
}

/**
 * CtapPort.close.
 * @param ud (void*)
 * @return (void)
 */
static void hid_close(void* ud) {
    close(*(int*)ud);
    free(ud);
}

/**
 * Look at one device: open it if it is a security key.
 * @param number (int)
 * @param port (CtapPort*)
 * @return (bool) false: it is one, and cannot be opened yet: the right to do so comes a little
 * later
 */
static bool look_at(int number, CtapPort* port) {
    char path[200];
    u8 d[DESCRIPTOR_MAX];
    snprintf(path, sizeof path, "%s/hidraw%d/device/report_descriptor", hid_facts, number);
    const int facts = open(path, O_RDONLY | O_CLOEXEC);
    const ssize_t n = facts < 0 ? -1 : read(facts, d, sizeof d);
    if (facts >= 0)
        close(facts);
    if (n <= 0 || !is_key(d, (size_t)n))
        return n > 0;
    snprintf(path, sizeof path, "%s/hidraw%d", hid_devices, number);
    const int fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0)
        return false;
    int* own = xmalloc(sizeof *own);
    *own     = fd;
    *port    = (CtapPort){own, hid_send, hid_recv, hid_close};
    return true;
}

/**
 * Tell of every key that is there or comes.
 * @param stop (const atomic_bool*)
 * @param found (void (*)(void* ud, CtapPort port))
 * @param ud (void*)
 * @return (void)
 */
void hid_watch(const atomic_bool* stop, void (*found)(void* ud, CtapPort port), void* ud) {
    VEC(Seen) seen = {0};
    while (!atomic_load(stop)) {
        for (size_t i = 0; i < seen.n; i++)
            seen.p[i].here = false;
        OsDir* d = os_dir_open(hid_devices);
        for (const char* name; (name = os_dir_next(d));) {
            char path[200];
            struct stat st;
            Seen one = {.here = true};
            int end  = 0;
            if (sscanf(name, "hidraw%5d%n", &one.number, &end) != 1 || name[end])
                continue;
            snprintf(path, sizeof path, "%s/hidraw%d", hid_devices, one.number);
            if (stat(path, &st))
                continue;
            one.file   = st.st_ino;
            bool known = false;
            for (size_t i = 0; i < seen.n; i++)
                if (seen.p[i].number == one.number && seen.p[i].file == one.file)
                    known = seen.p[i].here = true;
            CtapPort port = {0};
            if (known || !look_at(one.number, &port))
                continue;
            vec_push(&seen, one);
            if (port.ud)
                found(ud, port);
        }
        os_dir_close(d);
        for (size_t i = seen.n; i-- > 0;)
            if (!seen.p[i].here)
                vec_remove(&seen, i);
        os_sleep(LOOK_MS);
    }
    vec_free(&seen);
}
