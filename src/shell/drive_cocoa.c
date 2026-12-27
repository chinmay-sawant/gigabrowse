#include "drive.h"
#include "cocoa.h"
#include "objc.h"
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
static pid_t child;
static void (*run_step)(void);
static CFRunLoopTimerRef step_timer;
static int undelivered;

/**
 * Return the shared NSApplication.
 * @return (id)
 */
static id app_obj(void) { return MSG(id, CLS("NSApplication"), "sharedApplication"); }

/**
 * Return an autoreleased NSString for a C string.
 * @param z (const char*)
 * @return (id)
 */
static id nsz(const char* z) { return MSG(id, CLS("NSString"), "stringWithUTF8String:", z); }

/**
 * Return the NSWindow of the front window, or NULL.
 * @return (id)
 */
static id drv_window(void) {
    Win* w = app_front();
    return w ? plat_native(w) : NULL;
}

/**
 * Tell whether the window cannot be captured: asleep, locked or covered; asked twice a second.
 * @return (bool)
 */
bool drv_unseen(void) {
    static f64 at_ms;
    static bool off;
    f64 now = now_ms();
    if (at_ms && now - at_ms < 500)
        return off;
    CFDictionaryRef d = CGSessionCopyCurrentDictionary();
    CFTypeRef v       = d ? CFDictionaryGetValue(d, CFSTR("CGSSessionScreenIsLocked")) : NULL;
    off               = CGDisplayIsAsleep(CGMainDisplayID()) || !d ||
          (v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v));
    at_ms  = now;
    id win = drv_window();
    if (win && !(MSG(unsigned long, win, "occlusionState") & 2))
        off = true;
    if (d)
        CFRelease(d);
    return off;
}

/**
 * Return the modifier flags of NSEvent.
 * @param m (Mods)
 * @return (unsigned long)
 */
static unsigned long flags_of(Mods m) {
    return (m.meta ? 1UL << 20 : 0) | (m.shift ? 1UL << 17 : 0) | (m.alt ? 1UL << 19 : 0) |
           (m.ctrl ? 1UL << 18 : 0);
}

/**
 * Offer a key press with Command or Control to a window and then to the menus.
 * Menus tell Shift from no Shift only in an event that is made as the keyboard makes it.
 * @param win (id)
 * @param e (id)
 * @return (bool) true when one of them took it
 */
static bool send_shortcut(id win, id e) {
    unsigned long held = MSG(unsigned long, e, "modifierFlags");
    if (MSG(unsigned long, e, "type") != 10 || !(held & (1UL << 20 | 1UL << 18)))
        return false;
    if (MSG(BOOL, win, "performKeyEquivalent:", e))
        return true;
    CGEventRef k = CGEventCreateKeyboardEvent(NULL, MSG(unsigned short, e, "keyCode"), true);
    if (!k)
        return false;
    CGEventSetFlags(k, held);
    id menu = MSG(id, app_obj(), "mainMenu");
    BOOL took =
        MSG(BOOL, menu, "performKeyEquivalent:", MSG(id, CLS("NSEvent"), "eventWithCGEvent:", k));
    CFRelease(k);
    return took;
}

/**
 * Timer callback: hand an event to its window.
 * @param t (CFRunLoopTimerRef)
 * @param e (void*)
 * @return (void)
 */
static void send_fire(CFRunLoopTimerRef t, void* e) {
    static const char* const mouse_names[] = {"",
                                              "mouseDown:",
                                              "mouseUp:",
                                              "rightMouseDown:",
                                              "rightMouseUp:",
                                              "mouseMoved:",
                                              "mouseDragged:"};
    id win                                 = MSG(id, (id)e, "window");
    undelivered--;
    unsigned long type = MSG(unsigned long, (id)e, "type");
    if (win && type < ARRAY_LEN(mouse_names) && !MSG(BOOL, win, "isVisible"))
        ((void (*)(id, SEL, id))objc_msgSend)(MSG(id, win, "contentView"),
                                              sel_registerName(mouse_names[type]), (id)e);
    else if (win && !send_shortcut(win, (id)e))
        MSG(void, win, "sendEvent:", (id)e);
    plat_wake();
}

/**
 * Send an event to our window from a timer of its own, in order, past AppKit's queue.
 * @param e (id)
 * @return (void)
 */
static void send_direct(id e) {
    static f64 last;
    f64 t                    = MAX(CFAbsoluteTimeGetCurrent(), last + 0.001);
    last                     = t;
    CFRunLoopTimerContext cx = {.info = e, .retain = CFRetain, .release = CFRelease};
    CFRunLoopTimerRef r      = CFRunLoopTimerCreate(NULL, t, 0, 0, 0, send_fire, &cx);
    CFRunLoopAddTimer(CFRunLoopGetMain(), r, kCFRunLoopCommonModes);
    CFRelease(r);
    undelivered++;
}

/**
 * Queue a mouse event of an NSEventType at window point x, y.
 * @param w (Win*)
 * @param kind (DrvMouse)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @param m (Mods)
 * @return (void)
 */
void drv_mouse(Win* w, DrvMouse kind, f32 x, f32 y, int clicks, Mods m) {
    unsigned long type = kind;
    id win             = plat_native(w);
    if (!win)
        return;
    typedef id (*F)(id, SEL, unsigned long, CGPoint, unsigned long, f64, long, id, long, long, f32);
    f64 t = MSG(f64, MSG(id, CLS("NSProcessInfo"), "processInfo"), "systemUptime");
    id e  = ((F)objc_msgSend)(
        CLS("NSEvent"),
        sel_registerName("mouseEventWithType:location:modifierFlags:timestamp:"
                           "windowNumber:context:eventNumber:clickCount:pressure:"),
        type, CGPointMake(x, w->h - y), flags_of(m), t, MSG(long, win, "windowNumber"), NULL, 0,
        clicks, type == 1 || type == 3 ? 1.f : 0.f);
    if (e && drv_unseen())
        send_direct(e);
    else if (e)
        MSG(void, app_obj(), "postEvent:atStart:", e, (BOOL)NO);
}

/**
 * Queue the events of a key from one NSEventType to another, with NSEvent modifier flags m.
 * @param w (Win*)
 * @param first (unsigned long) 10 for a press, 12 for a change of the modifier keys
 * @param last (unsigned long)
 * @param vk (int)
 * @param chars (const char*)
 * @param m (unsigned long)
 * @return (void)
 */
static void key_events(Win* w, unsigned long first, unsigned long last, int vk, const char* chars,
                       unsigned long m) {
    id win = plat_native(w);
    if (!win)
        return;
    typedef id (*F)(id, SEL, unsigned long, CGPoint, unsigned long, f64, long, id, id, id, BOOL,
                    unsigned short);
    f64 t = MSG(f64, MSG(id, CLS("NSProcessInfo"), "processInfo"), "systemUptime");
    for (unsigned long type = first; type <= last; type++) {
        id e = ((F)objc_msgSend)(
            CLS("NSEvent"),
            sel_registerName("keyEventWithType:location:modifierFlags:timestamp:windowNumber:"
                             "context:characters:charactersIgnoringModifiers:isARepeat:keyCode:"),
            type, CGPointZero, m, t, MSG(long, win, "windowNumber"), NULL, nsz(chars), nsz(chars),
            NO, (unsigned short)vk);
        if (e && (m & 1UL << 20 || !MSG(BOOL, app_obj(), "isActive")))
            send_direct(e);
        else if (e)
            MSG(void, app_obj(), "postEvent:atStart:", e, (BOOL)NO);
    }
}

/**
 * Queue a key press and release for a virtual key, or the change of a modifier key.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @param m (Mods)
 * @param changed (bool)
 * @return (void)
 */
void drv_key(Win* w, int vk, const char* chars, Mods m, bool changed) {
    key_events(w, changed ? 12 : 10, changed ? 12 : 11, vk, chars, flags_of(m));
}

/**
 * Timer callback: run a window command.
 * @param t (CFRunLoopTimerRef)
 * @param cmd (void*)
 * @return (void)
 */
static void later_fire(CFRunLoopTimerRef t, void* cmd) {
    app_enter(app_ahead());
    undelivered--;
    win_command(app_front(), (int)(intptr_t)cmd);
    plat_wake();
}

/**
 * Run a window command from a timer of its own, so that a modal loop cannot stop the script.
 * @param cmd (int)
 * @return (void)
 */
void drv_command(int cmd) {
    CFRunLoopTimerContext cx = {.info = (void*)(intptr_t)cmd};
    CFRunLoopTimerRef t =
        CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(), 0, 0, 0, later_fire, &cx);
    CFRunLoopAddTimer(CFRunLoopGetMain(), t, kCFRunLoopCommonModes);
    CFRelease(t);
    undelivered++;
}

/**
 * Start screencapture for a window number, writing to file; drv_busy() waits for the child.
 * @param number (long)
 * @param file (const char*)
 * @return (void)
 */
static void capture(long number, const char* file) {
    if (number <= 0) {
        printf("shot: no window\n");
        return;
    }
    char l[40];
    snprintf(l, sizeof l, "-l%ld", number);
    char* av[] = {"screencapture", "-x", "-o", l, (char*)file, NULL};
    if (posix_spawn(&child, "/usr/sbin/screencapture", NULL, NULL, av, environ) != 0) {
        child = 0;
        printf("shot: could not run screencapture\n");
    }
}

/**
 * Write a PNG of an AppKit view as it draws itself.
 * @param view (id)
 * @param file (const char*)
 * @return (void)
 */
static void view_shot(id view, const char* file) {
    CGRect r = MSG_RECT(view, "bounds");
    id rep   = MSG(id, view, "bitmapImageRepForCachingDisplayInRect:", r);
    if (!rep)
        return;
    MSG(void, view, "cacheDisplayInRect:toBitmapImageRep:", r, rep);
    id d = MSG(id, rep, "representationUsingType:properties:", 4UL,
               MSG(id, CLS("NSDictionary"), "dictionary"));
    if (d)
        MSG(BOOL, d, "writeToFile:atomically:", nsz(file), (BOOL)YES);
}

/**
 * Return the window number of our own open menu, or 0.
 * @return (long)
 */
static long popup_window(void) {
    CFArrayRef a = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    long found   = 0;
    for (CFIndex i = 0; a && i < CFArrayGetCount(a) && !found; i++) {
        CFDictionaryRef d = CFArrayGetValueAtIndex(a, i);
        long pid = 0, layer = 0, num = 0;
        CFNumberRef v;
        if ((v = CFDictionaryGetValue(d, kCGWindowOwnerPID)))
            CFNumberGetValue(v, kCFNumberLongType, &pid);
        if ((v = CFDictionaryGetValue(d, kCGWindowLayer)))
            CFNumberGetValue(v, kCFNumberLongType, &layer);
        if ((v = CFDictionaryGetValue(d, kCGWindowNumber)))
            CFNumberGetValue(v, kCFNumberLongType, &num);
        if (pid == getpid() && layer >= 100)
            found = num;
    }
    if (a)
        CFRelease(a);
    return found;
}

/**
 * Collect up to 16 visible buttons below a view, and its editable text field.
 * @param view (id)
 * @param out (id*)
 * @param n (int*)
 * @param field (id*)
 * @return (void)
 */
static void buttons_of(id view, id* out, int* n, id* field) {
    if (MSG(BOOL, view, "isHidden"))
        return;
    if (MSG(BOOL, view, "isKindOfClass:", CLS("NSButton")) && *n < 16)
        out[(*n)++] = view;
    else if (MSG(BOOL, view, "isKindOfClass:", CLS("NSTextField")) && MSG(BOOL, view, "isEditable"))
        *field = view;
    id s = MSG(id, view, "subviews");
    for (unsigned long i = 0, k = MSG(unsigned long, s, "count"); i < k; i++)
        buttons_of(MSG(id, s, "objectAtIndex:", i), out, n, field);
}

/**
 * Return the sheet attached to a window, else the modal window, or NULL.
 * @param w (Win*)
 * @return (id)
 */
static id sheet_of(Win* w) {
    id win = w ? plat_native(w) : NULL, s = win ? MSG(id, win, "attachedSheet") : NULL;
    return s ? s : MSG(id, app_obj(), "modalWindow");
}

/**
 * Print an accessibility element and those below it.
 * @param e (id)
 * @param depth (int)
 * @return (void)
 */
static void ax_dump(id e, int depth) {
    if (!e || depth > 40)
        return;
    id role = MSG(id, e, "accessibilityRole"), label = MSG(id, e, "accessibilityLabel"),
       value      = MSG(id, e, "accessibilityValue");
    const char* v = value ? MSG(const char*, MSG(id, value, "description"), "UTF8String") : "";
    CGRect r      = MSG_RECT(e, "accessibilityFrame");
    printf("ax %*s%s \"%s\" value=\"%.60s\" %.0fx%.0f%s%s\n", depth * 2, "",
           role ? MSG(const char*, role, "UTF8String") : "?",
           label ? MSG(const char*, label, "UTF8String") : "", v, r.size.width, r.size.height,
           MSG(BOOL, e, "isAccessibilityFocused") ? " focused" : "",
           MSG(BOOL, e, "isAccessibilitySelected") ? " selected" : "");
    id acts = MSG(id, e, "accessibilityCustomActions");
    for (unsigned long i = 0, n = acts ? MSG(unsigned long, acts, "count") : 0; i < n; i++)
        printf("ax %*s- %s\n", depth * 2, "",
               MSG(const char*, MSG(id, MSG(id, acts, "objectAtIndex:", i), "name"), "UTF8String"));
    id k = MSG(id, e, "accessibilityChildren");
    for (unsigned long i = 0, n = k ? MIN(MSG(unsigned long, k, "count"), 400UL) : 0; i < n; i++)
        ax_dump(MSG(id, k, "objectAtIndex:", i), depth + 1);
}

/**
 * Write a picture of the window, its menu or its sheet.
 * @param w (Win*)
 * @param what (const char*)
 * @param file (const char*)
 * @return (void)
 */
void drv_shot(Win* w, const char* what, const char* file) {
    if (!strcmp(what, "shotmenu")) {
        capture(popup_window(), file);
        return;
    }
    if (!strcmp(what, "shot")) {
        if (drv_unseen())
            drive_compose(w, file);
        else
            capture(drv_window_id(w), file);
        return;
    }
    id sheet = sheet_of(w);
    if (sheet && drv_unseen())
        view_shot(MSG(id, MSG(id, sheet, "contentView"), "superview"), file);
    else
        capture(sheet ? MSG(long, sheet, "windowNumber") : 0, file);
}

/**
 * Tell whether screencapture is still at work, or events have not arrived yet.
 * @return (bool)
 */
bool drv_busy(void) {
    int st;
    if (undelivered > 0 || !child)
        return undelivered > 0;
    if (waitpid(child, &st, WNOHANG) == 0)
        return true;
    if (st)
        printf("shot: screencapture failed\n");
    child = 0;
    return false;
}

/**
 * Press the button of a dialog with a title, or list the titles when title is empty.
 * @param buttons (id*)
 * @param n (int)
 * @param title (const char*)
 * @return (void)
 */
static void press_button(id* buttons, int n, const char* title) {
    for (int i = 0; i < n; i++) {
        const char* t = MSG(const char*, MSG(id, buttons[i], "title"), "UTF8String");
        if (!*title)
            printf("  button %s\n", t);
        else if (!strcmp(t, title)) {
            MSG(void, buttons[i], "performClick:", (id)NULL);
            return;
        }
    }
}

/**
 * Press a button of the open dialog or fill its field.
 * A file panel is drawn by another process, so it can only be cancelled.
 * @param w (Win*)
 * @param what (const char*) button or field
 * @param text (const char*)
 * @return (void)
 */
void drv_dialog(Win* w, const char* what, const char* text) {
    id sheet = sheet_of(w), buttons[16], field = NULL;
    int n = 0;
    if (!sheet) {
        printf("%s: no dialog\n", what);
        return;
    }
    if (MSG(BOOL, sheet, "isKindOfClass:", CLS("NSSavePanel"))) {
        printf("%s: file panel\n", what);
        MSG(void, sheet, "cancel:", (id)NULL);
        return;
    }
    buttons_of(MSG(id, sheet, "contentView"), buttons, &n, &field);
    if (!strcmp(what, "button"))
        press_button(buttons, n, text);
    else if (field)
        MSG(void, field, "setStringValue:", nsz(text));
    else
        printf("field: none\n");
}

/**
 * Choose an item of the open menu or list its items, then close it.
 * @param title (const char*) NULL to list them
 * @return (void)
 */
void drv_menu(const char* title) {
    id menu = plat_menu_now();
    if (!menu) {
        printf("%s: no menu\n", title ? "pick" : "unmenu");
        return;
    }
    for (long i = 0, k = MSG(long, menu, "numberOfItems"); i < k; i++) {
        id item       = MSG(id, menu, "itemAtIndex:", i);
        const char* t = MSG(const char*, MSG(id, item, "title"), "UTF8String");
        if (!title)
            printf("  item %s%s\n", *t ? t : "--", MSG(BOOL, item, "isEnabled") ? "" : " (off)");
        else if (!strcmp(t, title))
            MSG(void, menu, "performActionForItemAtIndex:", i);
    }
    MSG(void, menu, "cancelTracking");
}

/**
 * Press an item of the menu bar. A hidden run presses only our own commands and those for text: the
 * others hide other apps, show windows, or belong to the system.
 * @param w (Win*) the front window, or NULL
 * @param menu (id)
 * @param i (long)
 * @return (void)
 */
static void press_item(Win* w, id menu, long i) {
    static const char* const quiet[] = {
        "cbCommand:",        "undo:",     "redo:", "cut:", "copy:", "paste:",
        "pasteAsPlainText:", "selectAll:"};
    id item    = MSG(id, menu, "itemAtIndex:", i);
    SEL action = MSG(SEL, item, "action");
    bool may   = !drive_asks();
    for (size_t k = 0; k < ARRAY_LEN(quiet); k++)
        may |= action == sel_registerName(quiet[k]);

    bool ours = w && drive_asks() && !MSG(id, item, "target");
    if (!action || (!ours && !MSG(BOOL, item, "isEnabled")))
        printf("menubar: off\n");
    else if (!may)
        printf("menubar: not in a hidden run\n");
    else if (MSG(id, item, "target"))
        MSG(void, menu, "performActionForItemAtIndex:", i);
    else if (w) {
        if (!MSG(BOOL, MSG(id, (id)plat_native(w), "firstResponder"), "tryToPerform:with:", action,
                 item))
            printf("menubar: off\n");
    }
}

/**
 * List the menu bar as it would open now, or press an item of it.
 * @param w (Win*) the front window, or NULL
 * @param item (const char*) MENU/TITLE; empty to list all
 * @return (void)
 */
void drv_menubar(Win* w, const char* item) {
    id bar = MSG(id, app_obj(), "mainMenu");
    for (long m = 0, k = MSG(long, bar, "numberOfItems"); m < k; m++) {
        id menu          = MSG(id, MSG(id, bar, "itemAtIndex:", m), "submenu");
        const char* name = MSG(const char*, MSG(id, menu, "title"), "UTF8String");
        size_t n         = strlen(name);
        if (*item && (strncmp(item, name, n) || item[n] != '/'))
            continue;
        id filler = MSG(id, menu, "delegate");
        if (filler)
            MSG(void, filler, "menuNeedsUpdate:", menu);
        MSG(void, menu, "update");
        for (long i = 0; i < MSG(long, menu, "numberOfItems"); i++) {
            id entry      = MSG(id, menu, "itemAtIndex:", i);
            const char* t = MSG(const char*, MSG(id, entry, "title"), "UTF8String");
            if (*item && !strcmp(t, item + n + 1)) {
                press_item(w, menu, i);
                return;
            }
            if (!*item && *t && !MSG(BOOL, entry, "isHidden"))
                printf("  item %s/%s%s%s\n", name, t, MSG(BOOL, entry, "isEnabled") ? "" : " (off)",
                       MSG(long, entry, "state") ? " (on)" : "");
        }
    }
    if (*item)
        printf("menubar: no %s\n", item);
}

/**
 * Find the first element below another that has a label.
 * @param e (id)
 * @param label (const char*)
 * @return (id) or NULL
 */
static id find_label(id e, const char* label) {
    id kids = MSG(id, e, "accessibilityChildren");
    for (unsigned long i = 0, n = kids ? MSG(unsigned long, kids, "count") : 0; i < n; i++) {
        id k          = MSG(id, kids, "objectAtIndex:", i);
        id l          = MSG(id, k, "accessibilityLabel");
        const char* z = l ? MSG(const char*, l, "UTF8String") : "";
        id below      = strcmp(z, label) ? find_label(k, label) : k;
        if (below)
            return below;
    }
    return NULL;
}

/**
 * Return the element that stands for the page.
 * @param w (Win*)
 * @return (id) or NULL
 */
static id web_area(Win* w) {
    id kids = MSG(id, MSG(id, plat_native(w), "contentView"), "accessibilityChildren");
    return kids ? MSG(id, kids, "lastObject") : NULL;
}

/**
 * Press the element of the page with an accessibility label, as VoiceOver does.
 * @param w (Win*)
 * @param label (const char*)
 * @return (void)
 */
static void press_label(Win* w, const char* label) {
    id e = find_label(web_area(w), label);
    if (e)
        MSG(BOOL, e, "accessibilityPerformPress");
    else
        printf("axpress: no %s\n", label);
}

/**
 * Ask an element a question that has a parameter, by the name it has for VoiceOver.
 * @param e (id)
 * @param name (const char*)
 * @param of (id)
 * @return (id) or NULL
 */
static id ask_ax(id e, const char* name, id of) {
    return MSG(id, e, "accessibilityAttributeValue:forParameter:", nsz(name), of);
}

/**
 * Print the text of the page in the steps that VoiceOver takes: "axtext Word".
 * @param area (id)
 * @param unit (const char*) empty for characters, or Word, Line or Paragraph
 * @param back (bool) from the end to the start
 * @return (void)
 */
static void walk_text(id area, const char* unit, bool back) {
    char q[80];
    snprintf(q, sizeof q, "AX%s%s%sTextMarkerForTextMarker", back ? "Previous" : "Next", unit,
             !*unit ? ""
             : back ? "Start"
                    : "End");
    id at =
        MSG(id, area,
            "accessibilityAttributeValue:", nsz(back ? "AXEndTextMarker" : "AXStartTextMarker"));
    printf("axtext:");
    for (int i = 0; at && i < 400; i++) {
        id next  = ask_ax(area, q, at);
        id both  = next ? MSG(id, MSG(id, CLS("NSArray"), "arrayWithObject:", at),
                              "arrayByAddingObject:", next)
                        : NULL;
        id range = both ? ask_ax(area, "AXTextMarkerRangeForUnorderedTextMarkers", both) : NULL;
        id text  = range ? ask_ax(area, "AXStringForTextMarkerRange", range) : NULL;
        if (!text || !MSG(unsigned long, text, "length"))
            break;
        const char* z = MSG(const char*, text, "UTF8String");
        printf("%s", i ? "|" : " ");
        for (; *z; z++)
            putchar(*z == '\n' ? '/' : *z);
        at = next;
    }
    printf("\n");
}

/**
 * Print what the rotor of VoiceOver finds: "axrotor Heading".
 * @param area (id)
 * @param kind (const char*)
 * @return (void)
 */
static void rotor(id area, const char* kind) {
    char key[80];
    snprintf(key, sizeof key, "AX%sSearchKey", kind);
    id q = MSG(id, CLS("NSMutableDictionary"), "dictionary");
    MSG(void, q, "setObject:forKey:", nsz(key), nsz("AXSearchKey"));
    MSG(void, q, "setObject:forKey:", nsz("AXDirectionNext"), nsz("AXDirection"));
    id found = ask_ax(area, "AXUIElementsForSearchPredicate", q);
    printf("axrotor %s:", kind);
    for (unsigned long i = 0, n = found ? MSG(unsigned long, found, "count") : 0; i < n; i++) {
        id e = MSG(id, found, "objectAtIndex:", i), l = MSG(id, e, "accessibilityLabel"),
           d = MSG(id, e, "accessibilityRoleDescription");
        printf("%s %s, %s", i ? " |" : "", l ? MSG(const char*, l, "UTF8String") : "",
               d ? MSG(const char*, d, "UTF8String") : "?");
    }
    printf("\n");
}

/**
 * Print an attribute of an element of the page: "axask AXExpanded Menu"; "-" is the page itself.
 * @param area (id)
 * @param arg (const char*)
 * @return (void)
 */
static void ask_label(id area, const char* arg) {
    char name[80] = "", label[200] = "";
    sscanf(arg, "%79s %199[^\n]", name, label);
    id e = strcmp(label, "-") ? find_label(area, label) : area;
    id v = e ? MSG(id, e, "accessibilityAttributeValue:", nsz(name)) : NULL;
    printf("axask %s: %s\n", name,
           !e  ? "no such element"
           : v ? MSG(const char*, MSG(id, v, "description"), "UTF8String")
               : "nothing");
}

/**
 * Do something to an element as assistive technology does; the argument is the name of a method,
 * or "focus", and a label.
 * @param w (Win*)
 * @param arg (const char*)
 * @return (void)
 */
static void act_label(Win* w, const char* arg) {
    char sel[60] = "", label[200] = "";
    sscanf(arg, "%59s %199[^\n]", sel, label);
    id e = find_label(MSG(id, plat_native(w), "contentView"), label);
    if (!e)
        printf("axdo: no %s\n", label);
    else if (!strcmp(sel, "focus"))
        MSG(void, e, "setAccessibilityFocused:", (BOOL)YES);
    else
        printf("axdo: %d\n",
               MSG(BOOL, e, "respondsToSelector:", sel_registerName(sel)) && MSG(BOOL, e, sel));
}

/**
 * Print what assistive technology sees, or act as it does.
 * @param w (Win*)
 * @param what (const char*) ax, axpress, axdo, axtext, axback, axrotor or axask
 * @param arg (const char*)
 * @return (void)
 */
void drv_ax(Win* w, const char* what, const char* arg) {
    if (!strcmp(what, "axpress"))
        press_label(w, arg);
    else if (!strcmp(what, "axdo"))
        act_label(w, arg);
    else if (!strcmp(what, "axtext"))
        walk_text(web_area(w), arg, false);
    else if (!strcmp(what, "axback"))
        walk_text(web_area(w), arg, true);
    else if (!strcmp(what, "axrotor"))
        rotor(web_area(w), arg);
    else if (!strcmp(what, "axask"))
        ask_label(web_area(w), arg);
    else
        ax_dump(plat_native(w) ? MSG(id, plat_native(w), "contentView") : NULL, 0);
}

/**
 * Change the size of a window, whose upper left corner stays.
 * @param w (Win*)
 * @param width (f32)
 * @param height (f32)
 * @return (void)
 */
void drv_resize(Win* w, f32 width, f32 height) {
    id win     = plat_native(w);
    CGRect r   = MSG_RECT(win, "frame");
    f64 top    = r.origin.y + r.size.height;
    r.size     = CGSizeMake(width, height);
    r.origin.y = top - r.size.height;
    MSG(void, win, "setFrame:display:", r, (BOOL)YES);
}

/**
 * Bring the application to the front.
 * @return (void)
 */
void drv_activate(void) { MSG(void, app_obj(), "activateIgnoringOtherApps:", (BOOL)YES); }

/**
 * Return the number of a window in the window server.
 * @param w (Win*)
 * @return (long)
 */
long drv_window_id(Win* w) { return MSG(long, plat_native(w), "windowNumber"); }

/**
 * Timer callback: go on with the script.
 * @param t (CFRunLoopTimerRef)
 * @param ud (void*)
 * @return (void)
 */
static void step_fire(CFRunLoopTimerRef t, void* ud) { run_step(); }

/**
 * Call step every 4 ms; the process is killed after some time.
 * @param step (void (*)(void))
 * @param seconds (int)
 * @return (void)
 */
void drv_start(void (*step)(void), int seconds) {
    run_step = step;
    drv_limit(seconds);
    step_timer =
        CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + .05, .004, 0, 0, step_fire, NULL);
    CFRunLoopAddTimer(CFRunLoopGetMain(), step_timer, kCFRunLoopCommonModes);
}

/**
 * Have the process killed after some time.
 * @param seconds (int)
 * @return (void)
 */
void drv_limit(int seconds) { alarm((unsigned)seconds); }

/**
 * Stop calling step, or go on with it.
 * @param rest (bool)
 * @return (void)
 */
void drv_rest(bool rest) {
    CFRunLoopTimerSetNextFireDate(step_timer, CFAbsoluteTimeGetCurrent() + (rest ? 1e9 : 0));
    CFRunLoopWakeUp(CFRunLoopGetMain());
}
