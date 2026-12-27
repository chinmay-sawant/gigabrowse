#include "dragout_mac.h"
#include "kit.h"
#include "window_priv.h"
#include <stdio.h>

#define ITEMS_MAX 500

enum { OP_COPY = 1, OP_LINK = 2, OP_MOVE = 16 };

static Win* lender;

/**
 * Return an autoreleased NSString; an empty one for bytes that are not UTF-8.
 * @param s (Str)
 * @return (id)
 */
static id string(Str s) {
    CFStringRef r = CFStringCreateWithBytes(NULL, (const UInt8*)(s.p ? s.p : ""), (CFIndex)s.n,
                                            kCFStringEncodingUTF8, false);
    return r ? MSG(id, (id)r, "autorelease") : MSG(id, CLS("NSString"), "string");
}

/**
 * Append an item to an array.
 * @param to (id) NSMutableArray
 * @param text (Str)
 * @param name (const char*) NULL when the text is no address
 * @return (void)
 */
static void put_item(id to, Str text, const char* name) {
    id it = NEW("NSPasteboardItem");
    if (name) {
        MSG(BOOL, it, "setString:forType:", string(text), string(S("public.url")));
        MSG(BOOL, it, "setString:forType:", string(str_c(name)), string(S("public.url-name")));
    }
    MSG(BOOL, it, "setString:forType:", string(text), string(S("public.utf8-plain-text")));
    MSG(void, to, "addObject:", it);
    MSG(void, it, "release");
}

/**
 * Make what is dragged: an item for each address, or one text when there are many. A single tab
 * that was not chosen, or an empty one, is something that only our own windows take: anywhere else
 * it gets a window of its own, as it always did, and leaves no file on the desktop.
 * @param v (const Tabs*)
 * @param chosen (bool) other programs get the addresses
 * @return (id) NSArray
 */
id dragout_items(const Tabs* v, bool chosen) {
    id out  = MSG(id, CLS("NSMutableArray"), "array");
    Buf all = {0};
    for (size_t i = 0; chosen && i < v->v.n; i++) {
        Buf one      = {0};
        const Tab* t = v->v.p[i];
        pick_addresses(&(Tabs){{&v->v.p[i], 1, 1}}, false, &one);
        if (one.n && v->v.n <= ITEMS_MAX)
            put_item(out, buf_str(&one), *t->title ? t->title : t->url);
        else if (one.n)
            buf_printf(&all, "%s" STR_FMT, all.n ? "\n" : "", STR_ARG(buf_str(&one)));
        buf_free(&one);
    }
    if (all.n)
        put_item(out, buf_str(&all), NULL);
    if (!MSG(unsigned long, out, "count")) {
        id it = NEW("NSPasteboardItem");
        MSG(BOOL, it, "setString:forType:", string(S("tab")), string(S(DRAGOUT_TYPE)));
        MSG(void, out, "addObject:", it);
        MSG(void, it, "release");
    }
    buf_free(&all);
    return out;
}

/**
 * Draw what is under the pointer on the way: the title of the tab, or how many there are.
 * @param w (Win*)
 * @param v (const Tabs*)
 * @param size (CGSize*)
 * @return (id) an NSImage, or NULL
 */
static id card(Win* w, const Tabs* v, CGSize* size) {
    char many[40];
    const Tab* t = v->v.p[0];
    snprintf(many, sizeof many, trn(v->v.n, "%zu tab", "%zu tabs"), v->v.n);
    Str s        = str_c(v->v.n > 1 ? many : *t->title ? t->title : t->url);
    TextStyle st = {13, 500, false};
    f32 pw = MIN(240, ceilf(ui_text_w(s, st)) + 36), ph = 40;
    Surface* out = surface_new((int)(pw * 2), (int)(ph * 2));
    if (!out)
        return NULL;
    Theme th  = chrome_theme(w);
    Canvas* c = canvas_new(out);
    Rect r    = {6, 4, pw - 12, ph - 12};
    canvas_set_transform(c, (Mat){2, 0, 0, 2, 0, 0});
    ui_shadow(c, r, 8, 1, 3, th.shadow);
    ui_rrect(c, r, 8, th.card);
    ui_border(c, r, 8, .5f, th.card_edge);
    ui_text(c, (Rect){r.x + 12, r.y, r.w - 24, r.h}, s, st, th.text, TX_FADE);
    canvas_free(c);
    *size  = CGSizeMake(pw, ph);
    id img = surface_image(out, pw, ph);
    surface_free(out);
    return img;
}

/**
 * Let AppKit go on with a drag that has left the window.
 * @param w (Win*)
 * @param view (id)
 * @param event (id) the movement
 * @param x (f32) of the pointer in the window
 * @param y (f32)
 * @return (bool) false when it is not to
 */
bool dragout_start(Win* w, id view, id event, f32 x, f32 y) {
    Tabs v = {0};
    if (dragout_lender() || !dragout_tabs(w, x, y, &v)) {
        vec_free(&v.v);
        return false;
    }
    id items = dragout_items(&v, w->pick.held), drags = MSG(id, CLS("NSMutableArray"), "array");
    unsigned long n = MSG(unsigned long, items, "count");
    CGSize size     = {0, 0};
    id img          = card(w, &v, &size);
    CGRect at       = CGRectMake(x - 14, w->h - y - size.height / 2, size.width, size.height);
    for (unsigned long i = 0; i < n; i++) {
        id d = MSG(id, MSG(id, CLS("NSDraggingItem"), "alloc"),
                   "initWithPasteboardWriter:", MSG(id, items, "objectAtIndex:", i));
        MSG(void, d, "setDraggingFrame:contents:", at, i ? (id)NULL : img);
        MSG(void, drags, "addObject:", d);
        MSG(void, d, "release");
    }
    vec_free(&v.v);
    id session = MSG(id, view, "beginDraggingSessionWithItems:event:source:", drags, event, view);
    if (!session)
        return false;
    MSG(void, session, "setAnimatesToStartingPositionsOnCancelOrFail:", (BOOL)NO);
    lender = w;
    return true;
}

/**
 * Return the window whose tabs are on their way, if it is still open and they are.
 * @return (Win*) or NULL
 */
Win* dragout_lender(void) {
    EACH_APP(a) {
        for (size_t i = 0; lender && i < a->wins.n; i++)
            if (a->wins.p[i] == lender && lender->drag.on)
                return lender;
    }
    return NULL;
}

/**
 * Follow tabs of ours over one of our windows. Private ones stay in private windows.
 * @param to (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (unsigned long) what may become of them there
 */
unsigned long dragout_over(Win* to, f32 x, f32 y) {
    const Win* from = dragout_lender();
    if (!from || from->owner != to->owner || (to->quick && to != from))
        return 0;
    if (from == to)
        win_mouse_move(to, x, y, (Mods){0}, 0, 0);
    return OP_MOVE;
}

/**
 * Take tabs of ours that are let go of over one of our windows.
 * @param to (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false when they cannot be there
 */
bool dragout_land(Win* to, f32 x, f32 y) {
    Win* from = dragout_lender();
    if (!dragout_over(to, x, y))
        return false;
    if (from == to)
        win_mouse_up(from, x, y, 0, 1, (Mods){0}, 0, 0);
    else
        dragout_to(from, to);
    plat_wake();
    return true;
}

/**
 * NSDraggingSource: tell what may become of tabs that leave the window.
 * @param self (id)
 * @param c (SEL)
 * @param session (id)
 * @param context (long) 0 over other programs
 * @return (unsigned long)
 */
static unsigned long mask(id self, SEL c, id session, long context) {
    return context ? OP_MOVE : OP_COPY | OP_LINK;
}

/**
 * NSDraggingSource: the drag has ended. Where nothing took the tabs they get a window of their own,
 * unless it was Escape that ended it.
 * @param self (id)
 * @param c (SEL)
 * @param session (id)
 * @param at (CGPoint) on the screen
 * @param op (unsigned long) what the receiver has done
 * @return (void)
 */
static void ended(id self, SEL c, id session, CGPoint at, unsigned long op) {
    Win* w    = dragout_lender();
    lender    = NULL;
    id window = MSG(id, self, "window");
    if (!w || !window)
        return;
    app_enter(w->owner);
    bool held = MSG(unsigned long, CLS("NSEvent"), "pressedMouseButtons") & 1;
    CGRect f  = MSG_RECT(window, "frame");
    if (op || held)
        win_drag_cancel(w);
    else
        win_mouse_up(w, (f32)(at.x - f.origin.x), (f32)(f.origin.y + w->h - at.y), 0, 1, (Mods){0},
                     0, 0);
    plat_wake();
}

/**
 * Add the methods to the view of a window that make it the source of a drag.
 * @param view (Class) not registered yet
 * @return (void)
 */
void dragout_methods(Class view) {
    class_addMethod(view,
                    sel_registerName("draggingSession:sourceOperationMaskForDraggingContext:"),
                    (IMP)mask, "Q@:@q");
    class_addMethod(view, sel_registerName("draggingSession:endedAtPoint:operation:"), (IMP)ended,
                    "v@:@{CGPoint=dd}Q");
}
