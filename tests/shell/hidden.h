/**
 * Start AppKit without showing windows; app_init() must have run.
 * @return (bool)
 */
static bool hid_start(void) {
    show_windows = false;
    static void* pool;
    pool = objc_autoreleasePoolPush();
    plat_start();
    UNUSED(pool);
    MSG(BOOL, ns_app, "setActivationPolicy:", 2L);
    launched = true;
    read_accent();
    return true;
}

/**
 * Say that the loop is over; app_free() comes next and closes the windows.
 * @return (void)
 */
static inline void hid_stop(void) { running = false; }

/**
 * Run the main run loop for ms milliseconds.
 * @param ms (f64)
 * @return (void)
 */
static void hid_run(f64 ms) {
    f64 end = now_ms() + ms;
    while (now_ms() < end)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .01, false);
}

/**
 * Make the event of a key that goes down in a window.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @param mods (unsigned long)
 * @return (id) an NSEvent
 */
static id hid_key_event(Win* w, int vk, const char* chars, unsigned long mods) {
    PWin* p = w->plat;
    return ((id (*)(id, SEL, unsigned long, CGPoint, unsigned long, f64, long, id, id, id, BOOL,
                    unsigned short))objc_msgSend)(
        CLS("NSEvent"),
        sel_registerName("keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:"
                         "characters:charactersIgnoringModifiers:isARepeat:keyCode:"),
        10UL, CGPointZero, mods, now_ms() / 1000, MSG(long, p->window, "windowNumber"), NULL,
        ns(chars), ns(chars), NO, (unsigned short)vk);
}

/**
 * Send a key to the window, as a menu shortcut first when as_equiv is set.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @param mods (unsigned long)
 * @param as_equiv (bool)
 * @return (void)
 */
static void hid_key(Win* w, int vk, const char* chars, unsigned long mods, bool as_equiv) {
    PWin* p = w->plat;
    id e    = hid_key_event(w, vk, chars, mods);
    if (as_equiv && (MSG(BOOL, p->view, "performKeyEquivalent:", e) ||
                     MSG(BOOL, MSG(id, ns_app, "mainMenu"), "performKeyEquivalent:", e)))
        return;
    MSG(void, p->view, "keyDown:", e);
}

/**
 * Send a mouse event of an NSEventType at a point in the window.
 * @param w (Win*)
 * @param type (unsigned long)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @return (void)
 */
static void hid_mouse(Win* w, unsigned long type, f32 x, f32 y, int clicks) {
    PWin* p = w->plat;
    id e    = ((id (*)(id, SEL, unsigned long, CGPoint, unsigned long, f64, long, id, long, long,
                    float))objc_msgSend)(
        CLS("NSEvent"),
        sel_registerName("mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:"
                               "eventNumber:clickCount:pressure:"),
        type, CGPointMake(x, w->h - y), 0UL, now_ms() / 1000, MSG(long, p->window, "windowNumber"),
        NULL, 0L, (long)clicks, 1.f);
    MSG(void, p->view,
        type == 1   ? "mouseDown:"
        : type == 2 ? "mouseUp:"
        : type == 3 ? "rightMouseDown:"
                    : "mouseMoved:",
        e);
}

/**
 * Set marked text and then insert text, as an input method does; both may be NULL.
 * @param w (Win*)
 * @param marked (const char*)
 * @param commit (const char*)
 * @return (void)
 */
static void hid_ime(Win* w, const char* marked, const char* commit) {
    PWin* p       = w->plat;
    NSRange_ none = {NOT_FOUND, 0};
    if (marked)
        MSG(void, p->view, "setMarkedText:selectedRange:replacementRange:", ns(marked),
            ((NSRange_){utf8_to_utf16_len(str_c(marked)), 0}), none);
    if (commit)
        MSG(void, p->view, "insertText:replacementRange:", ns(commit), none);
}

/**
 * Tell whether the view has marked text.
 * @param w (Win*)
 * @return (bool)
 */
static bool hid_has_marked(Win* w) {
    PWin* p = w->plat;
    return MSG(BOOL, p->view, "hasMarkedText");
}

/**
 * Tell whether the view takes part in text input.
 * @param w (Win*)
 * @return (bool)
 */
static bool hid_conforms(Win* w) {
    PWin* p = w->plat;
    return MSG(id, p->view, "inputContext") != NULL &&
           MSG(BOOL, p->view, "conformsToProtocol:", objc_getProtocol("NSTextInputClient"));
}

/**
 * Set the window frame's size.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void hid_resize(Win* w, f32 x, f32 y) {
    PWin* p  = w->plat;
    CGRect r = MSG_RECT(p->window, "frame");
    r.size   = CGSizeMake(x, y);
    MSG(void, p->window, "setFrame:display:", r, (BOOL)NO);
}

/**
 * The surface a layer shows right now. Copies; NULL when hidden.
 * @param w (Win*)
 * @param l (int)
 * @return (Surface*)
 */
static Surface* hid_layer(Win* w, int l) {
    PWin* p     = w->plat;
    LayerBuf* b = &p->buf[l];
    if (!b->w || !b->surf[b->cur] || MSG(id, p->face[l], "contents") != b->surf[b->cur])
        return NULL;
    Surface* s = surface_new(b->w, b->h);
    id io      = b->surf[b->cur];
    MSG(int, io, "lockWithOptions:seed:", 1U, (unsigned*)NULL);
    const char* src = MSG(void*, io, "baseAddress");
    long row        = MSG(long, io, "bytesPerRow");
    for (int y = 0; s && y < b->h; y++)
        memcpy(s->px + y * s->stride, src + y * row, (size_t)b->w * 4);
    MSG(int, io, "unlockWithOptions:seed:", 1U, (unsigned*)NULL);
    return s;
}

/**
 * Which of our views a click in the tab strip reaches, and where the close button ended up (its
 * centre, y down).
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool hid_strip_hit(Win* w, f32 x, f32 y) {
    PWin* p  = w->plat;
    id frame = MSG(id, p->view, "superview");
    return MSG(id, frame, "hitTest:", CGPointMake(x, w->h - y)) == p->view;
}

/**
 * Return the middle of a window button, counted from the close button.
 * @param w (Win*)
 * @param i (int)
 * @return (Point)
 */
static Point hid_light(Win* w, int i) {
    PWin* p  = w->plat;
    id b     = MSG(id, p->window, "standardWindowButton:", (long)i);
    CGRect r = MSG_RECT(b, "convertRect:toView:", MSG_RECT(b, "bounds"), (id)NULL);
    return (Point){(f32)(r.origin.x + r.size.width / 2),
                   (f32)(w->h - r.origin.y - r.size.height / 2)};
}
