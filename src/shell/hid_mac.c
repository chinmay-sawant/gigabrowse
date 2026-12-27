#include "keyrun.h"
#include <IOKit/hid/IOHIDManager.h>

#define FIDO_PAGE 0xF1D0
#define FIDO_USAGE 1
#define LOOK_S .2

const bool hid_can = true;

typedef struct HidKey {
    IOHIDDeviceRef device;
    bool open, gone;
    u8 report[HID_REPORT];
    Buf queue;
} HidKey;

/**
 * IOHIDReportCallback: keep a report.
 * @param ud (void*)
 * @param result (IOReturn)
 * @param from (void*)
 * @param type (IOHIDReportType)
 * @param id (uint32_t)
 * @param report (uint8_t*)
 * @param n (CFIndex)
 * @return (void)
 */
static void on_report(void* ud, IOReturn result, void* from, IOHIDReportType type, uint32_t id,
                      uint8_t* report, CFIndex n) {
    HidKey* k          = ud;
    u8 all[HID_REPORT] = {0};
    if (n <= 0 || k->queue.n > HID_REPORT * 256)
        return;
    memcpy(all, report, MIN((size_t)n, sizeof all));
    buf_put(&k->queue, all, sizeof all);
}

/**
 * IOHIDCallback: the key was pulled out.
 * @param ud (void*)
 * @param result (IOReturn)
 * @param from (void*)
 * @return (void)
 */
static void on_removed(void* ud, IOReturn result, void* from) { ((HidKey*)ud)->gone = true; }

/**
 * Open a key on the thread that is going to talk to it.
 * @param k (HidKey*)
 * @return (bool)
 */
static bool ready(HidKey* k) {
    if (k->open || k->gone)
        return !k->gone;
    if (IOHIDDeviceOpen(k->device, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
        k->gone = true;
        return false;
    }
    k->open = true;
    IOHIDDeviceRegisterInputReportCallback(k->device, k->report, sizeof k->report, on_report, k);
    IOHIDDeviceRegisterRemovalCallback(k->device, on_removed, k);
    IOHIDDeviceScheduleWithRunLoop(k->device, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    return true;
}

/**
 * CtapPort.send.
 * @param ud (void*)
 * @param report (const u8[HID_REPORT])
 * @return (bool)
 */
static bool hid_send(void* ud, const u8 report[HID_REPORT]) {
    HidKey* k = ud;
    return ready(k) && IOHIDDeviceSetReport(k->device, kIOHIDReportTypeOutput, 0, report,
                                            HID_REPORT) == kIOReturnSuccess;
}

/**
 * CtapPort.recv.
 * @param ud (void*)
 * @param report (u8[HID_REPORT])
 * @param ms (int)
 * @return (int)
 */
static int hid_recv(void* ud, u8 report[HID_REPORT], int ms) {
    HidKey* k = ud;
    if (!ready(k))
        return -1;
    if (!k->queue.n)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, ms / 1000., true);
    if (!k->queue.n)
        return k->gone ? -1 : 0;
    memcpy(report, k->queue.p, HID_REPORT);
    memmove(k->queue.p, k->queue.p + HID_REPORT, k->queue.n -= HID_REPORT);
    return 1;
}

/**
 * CtapPort.close.
 * @param ud (void*)
 * @return (void)
 */
static void hid_close(void* ud) {
    HidKey* k = ud;
    if (k->open) {
        IOHIDDeviceRegisterInputReportCallback(k->device, k->report, sizeof k->report, NULL, NULL);
        IOHIDDeviceUnscheduleFromRunLoop(k->device, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
        IOHIDDeviceClose(k->device, kIOHIDOptionsTypeNone);
    }
    CFRelease(k->device);
    buf_free(&k->queue);
    free(k);
}

typedef struct Finder {
    void (*found)(void* ud, CtapPort port);
    void* ud;
} Finder;

/**
 * IOHIDDeviceCallback: there is a key.
 * @param ud (void*)
 * @param result (IOReturn)
 * @param from (void*)
 * @param device (IOHIDDeviceRef) of the manager; the thread gets one of its own
 * @return (void)
 */
static void on_found(void* ud, IOReturn result, void* from, IOHIDDeviceRef device) {
    const Finder* f    = ud;
    IOHIDDeviceRef own = IOHIDDeviceCreate(NULL, IOHIDDeviceGetService(device));
    if (!own)
        return;
    HidKey* k = xcalloc(1, sizeof *k);
    k->device = own;
    f->found(f->ud, (CtapPort){k, hid_send, hid_recv, hid_close});
}

/**
 * Tell of every key that is there or comes.
 * @param stop (const atomic_bool*)
 * @param found (void (*)(void* ud, CtapPort port))
 * @param ud (void*)
 * @return (void)
 */
void hid_watch(const atomic_bool* stop, void (*found)(void* ud, CtapPort port), void* ud) {
    const int page = FIDO_PAGE, usage = FIDO_USAGE;
    Finder f             = {found, ud};
    IOHIDManagerRef all  = IOHIDManagerCreate(NULL, kIOHIDOptionsTypeNone);
    CFNumberRef a        = CFNumberCreate(NULL, kCFNumberIntType, &page),
                b        = CFNumberCreate(NULL, kCFNumberIntType, &usage);
    const void* names[]  = {CFSTR(kIOHIDDeviceUsagePageKey), CFSTR(kIOHIDDeviceUsageKey)};
    const void* values[] = {a, b};
    CFDictionaryRef want = CFDictionaryCreate(
        NULL, names, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    IOHIDManagerSetDeviceMatching(all, want);
    IOHIDManagerRegisterDeviceMatchingCallback(all, on_found, &f);
    IOHIDManagerScheduleWithRunLoop(all, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    while (!atomic_load(stop))
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, LOOK_S, false);
    IOHIDManagerUnscheduleFromRunLoop(all, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    CFRelease(want);
    CFRelease(a);
    CFRelease(b);
    CFRelease(all);
}
