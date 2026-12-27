#ifndef WPTRUN_DRIVER_H
#define WPTRUN_DRIVER_H
#include "aria.h"
#include "js.h"
#include "wptrun_input.h"

typedef enum CommandKind {
    CMD_CLICK,
    CMD_KEYS,
    CMD_FILES,
    CMD_CLEAR_COOKIES,
    CMD_COOKIES,
    CMD_NAMED_COOKIE,
    CMD_RESIZE,
    CMD_ACTIONS
} CommandKind;

struct Command {
    CommandKind kind;
    Page* tab;
    JSContext* cx;
    JSValue* promise;
    char* text;
    f64 x, y;
    JSValue *sources, *context;
    i64 tick, ticks, source;
    f64 pause, resume_at;
    bool started, paused;
};

typedef bool (*PageTest)(Page* p, const void* what);

/**
 * Return the first page of a frame tree that passes the test, NULL if none does.
 * @param p (Page*)
 * @param test (PageTest)
 * @param what (const void*)
 * @param depth (int)
 * @return (Page*)
 */
static Page* find_in_tree(Page* p, PageTest test, const void* what, int depth) {
    if (test(p, what))
        return p;
    Page* found = NULL;
    for (int i = 0; !found && depth < 20 && i < page_nframes(p); i++)
        found = find_in_tree(page_frame(p, i), test, what, depth + 1);
    return found;
}

/**
 * Return the first page of all open tabs that passes the test, NULL if none does.
 * @param test (PageTest)
 * @param what (const void*)
 * @return (Page*)
 */
static Page* find_page(PageTest test, const void* what) {
    Page* found = NULL;
    for (size_t i = 0; !found && i < ch.tabs.n; i++)
        if (!ch.tabs.p[i]->closing)
            found = find_in_tree(ch.tabs.p[i]->p, test, what, 0);
    return found;
}

/**
 * PageTest: the page's realm is the JSContext `what`.
 * @param p (Page*)
 * @param what (const void*)
 * @return (bool)
 */
static bool has_realm(Page* p, const void* what) {
    Web* w = page_web(p);
    return w && web_context(w) == what;
}

/**
 * PageTest: the page's window is the JSValue at `what`.
 * @param p (Page*)
 * @param what (const void*)
 * @return (bool)
 */
static bool has_window(Page* p, const void* what) {
    Web* w = page_web(p);
    return w && js_strict_equals(js_global(web_context(w)), *(const JSValue*)what);
}

/**
 * Return the page that shows an element, by its ownerDocument.defaultView. NULL when there is none
 * or a getter threw, with an exception pending.
 * @param cx (JSContext*)
 * @param el (JSValue)
 * @return (Page*)
 */
static Page* page_of_element(JSContext* cx, JSValue el) {
    JSValue doc = js_get(cx, el, S("ownerDocument"));
    JSValue win = js_is_exception(doc) ? doc : js_get(cx, doc, S("defaultView"));
    if (js_is_exception(win))
        return NULL;
    Page* p = find_page(has_window, &win);
    if (!p)
        js_throw_error(cx, JS_ERROR, "wptrun: the element is not in a page");
    return p;
}

/**
 * Call a method without arguments.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue call_method(JSContext* cx, JSValue obj, Str name) {
    JSValue fn = js_get(cx, obj, name);
    return js_is_exception(fn) ? fn : js_call(cx, fn, obj, 0, NULL);
}

/**
 * Read a property as a number. false: an exception is pending.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param name (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool get_number(JSContext* cx, JSValue obj, Str name, f64* out) {
    JSValue v = js_get(cx, obj, name);
    return !js_is_exception(v) && js_to_number(cx, v, out);
}

/**
 * Read a computed length such as padding-left; what does not start with a number counts as 0.
 * @param cx (JSContext*)
 * @param style (JSValue)
 * @param name (Str)
 * @return (f64)
 */
static f64 style_px(JSContext* cx, JSValue style, Str name) {
    Arena a   = {0};
    JSValue v = js_get(cx, style, name);
    Str s     = js_is_exception(v) ? S("") : js_to_str(cx, v, &a);
    f64 px    = s.n ? strtod(arena_str(&a, s).p, NULL) : 0;
    arena_free(&a);
    return isfinite(px) ? px : 0;
}

/**
 * Add the position of a frame's viewport inside its parent's. false: an exception is pending in cx.
 * @param cx (JSContext*)
 * @param frame (Page*)
 * @param x (f64*)
 * @param y (f64*)
 * @return (bool)
 */
static bool add_frame_offset(JSContext* cx, Page* frame, f64* x, f64* y) {
    Page* parent = page_parent(frame);
    if (!page_same_origin(parent, frame)) {
        js_throw_error(cx, JS_ERROR, "wptrun: input in a cross-origin frame is not supported");
        return false;
    }
    Web* w       = page_web(parent);
    JSContext* c = web_context(w);
    JSValue el   = web_wrap_node(w, &page_frame_element(frame)->n);
    JSValue rect = call_method(cx, el, S("getBoundingClientRect"));
    JSValue get  = js_get(cx, js_global(c), S("getComputedStyle"));
    f64 left, top, border_x, border_y;
    if (js_is_exception(rect) || js_is_exception(get) || !get_number(cx, rect, S("left"), &left) ||
        !get_number(cx, rect, S("top"), &top) || !get_number(cx, el, S("clientLeft"), &border_x) ||
        !get_number(cx, el, S("clientTop"), &border_y))
        return false;
    JSValue style = js_call(cx, get, js_global(c), 1, &el);
    if (js_is_exception(style))
        return false;
    *x += left + border_x + style_px(cx, style, S("paddingLeft"));
    *y += top + border_y + style_px(cx, style, S("paddingTop"));
    return true;
}

/**
 * Compute where the viewport of p starts in that of its tab. false: an exception is pending in cx.
 * @param cx (JSContext*)
 * @param p (Page*)
 * @param x (f64*)
 * @param y (f64*)
 * @return (bool)
 */
static bool viewport_offset(JSContext* cx, Page* p, f64* x, f64* y) {
    *x = *y = 0;
    for (; page_parent(p); p = page_parent(p))
        if (!add_frame_offset(cx, p, x, y))
            return false;
    return true;
}

/**
 * Compute WebDriver's in-view center point of an element, relative to its tab's viewport. false: an
 * exception is pending in cx.
 * @param cx (JSContext*)
 * @param el (JSValue)
 * @param x (f64*)
 * @param y (f64*)
 * @return (bool)
 */
static bool in_view_center(JSContext* cx, JSValue el, f64* x, f64* y) {
    Page* p = page_of_element(cx, el);
    if (!p || !viewport_offset(cx, p, x, y))
        return false;
    JSValue rects = call_method(cx, el, S("getClientRects"));
    JSValue rect  = js_is_exception(rects) ? rects : js_get_index(cx, rects, 0);
    if (js_is_undefined(rect))
        rect = call_method(cx, el, S("getBoundingClientRect"));
    f64 left, top, right, bottom, width, height;
    JSValue win = js_global(web_context(page_web(p)));
    if (js_is_exception(rect) || !get_number(cx, rect, S("left"), &left) ||
        !get_number(cx, rect, S("top"), &top) || !get_number(cx, rect, S("right"), &right) ||
        !get_number(cx, rect, S("bottom"), &bottom) ||
        !get_number(cx, win, S("innerWidth"), &width) ||
        !get_number(cx, win, S("innerHeight"), &height))
        return false;
    *x += floor((MAX(0, left) + MIN(width, right)) / 2);
    *y += floor((MAX(0, top) + MIN(height, bottom)) / 2);
    return true;
}

/**
 * Queue a command for the calling realm. *promise gets the promise to return to script.
 * @param cx (JSContext*)
 * @param kind (CommandKind)
 * @param tab (Page*)
 * @param promise (JSValue*)
 * @return (Command*)
 */
static Command* command_new(JSContext* cx, CommandKind kind, Page* tab, JSValue* promise) {
    Command* cmd = xcalloc(1, sizeof *cmd);
    *promise     = js_promise_new(cx);
    cmd->kind    = kind;
    cmd->tab     = tab;
    cmd->cx      = cx;
    cmd->promise = js_root(js_runtime(cx), *promise);
    vec_push(&ch.commands, cmd);
    return cmd;
}

/**
 * Free a command and what it holds; its promise stays as it is.
 * @param cmd (Command*)
 * @return (void)
 */
static void command_free(Command* cmd) {
    JSRuntime* rt = browser_runtime(ch.b);
    js_unroot(rt, cmd->promise);
    if (cmd->sources)
        js_unroot(rt, cmd->sources);
    if (cmd->context)
        js_unroot(rt, cmd->context);
    free(cmd->text);
    free(cmd);
}

/**
 * Drop all commands, before their pages go.
 * @return (void)
 */
static void commands_clear(void) {
    while (ch.commands.n)
        command_free(vec_pop(&ch.commands));
}

/**
 * Return a promise that is rejected with the pending exception.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue rejected(JSContext* cx) {
    JSValue err = js_take_exception(cx), promise = js_promise_new(cx);
    js_reject(cx, promise, err);
    return promise;
}

/**
 * Make the array of {name, value} objects that get_all_cookies answers with, from "a=1; b=2".
 * @param cx (JSContext*)
 * @param cookies (Str)
 * @return (JSValue)
 */
static JSValue cookie_list(JSContext* cx, Str cookies) {
    JSValue list = js_array(cx, NULL, 0);
    while (cookies.n) {
        ptrdiff_t end = str_find(cookies, S("; "));
        Str one       = str_sub(cookies, 0, end < 0 ? cookies.n : (size_t)end);
        cookies       = end < 0 ? S("") : str_sub(cookies, (size_t)end + 2, cookies.n);
        ptrdiff_t eq  = str_find_ch(one, '=');
        JSValue o     = js_object(cx);
        js_set(cx, o, S("name"), js_string(cx, str_sub(one, 0, (size_t)MAX(eq, 0))));
        js_set(cx, o, S("value"), js_string(cx, str_sub(one, (size_t)(eq + 1), one.n)));
        js_array_push(cx, list, o);
    }
    return list;
}

/**
 * Return the first cookie object of a name; throws when there is none.
 * @param cx (JSContext*)
 * @param list (JSValue)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue cookie_named(JSContext* cx, JSValue list, Str name) {
    i64 n = js_length(cx, list);
    for (u32 i = 0; i < n; i++) {
        JSValue cookie = js_get_index(cx, list, i);
        if (str_eq(js_str_atomic(cx, js_get(cx, cookie, S("name"))), name))
            return cookie;
    }
    return js_throw_error(cx, JS_ERROR, "no such cookie");
}

/**
 * Do one pointerMove or scroll action. false: an exception is pending in cx.
 * @param cx (JSContext*)
 * @param cmd (const Command*)
 * @param action (JSValue)
 * @param scroll (bool)
 * @return (bool)
 */
static bool act_move(JSContext* cx, const Command* cmd, JSValue action, bool scroll) {
    f64 x, y, dx = 0, dy = 0, left = 0, top = 0;
    JSValue origin = js_get(cx, action, S("origin"));
    if (js_is_exception(origin) || !get_number(cx, action, S("x"), &x) ||
        !get_number(cx, action, S("y"), &y))
        return false;
    if (js_is_string(origin) && str_eq(js_str_atomic(cx, origin), S("pointer"))) {
        mouse_to(ch.x + (f32)x, ch.y + (f32)y);
        return true;
    }
    Page* p = find_page(has_window, cmd->context);
    if (js_is_object(origin) ? !in_view_center(cx, origin, &left, &top)
                             : p && !viewport_offset(cx, p, &left, &top))
        return false;
    if (scroll &&
        (!get_number(cx, action, S("deltaX"), &dx) || !get_number(cx, action, S("deltaY"), &dy)))
        return false;
    mouse_to((f32)(left + x), (f32)(top + y));
    if (scroll) {
        MouseInfo m = mouse(0);
        m.wheel_x   = (f32)dx;
        m.wheel_y   = (f32)dy;
        page_wheel(ch.input, &m);
    }
    return true;
}

/**
 * Do one action of a sequence. false: an exception is pending in cx.
 * @param cx (JSContext*)
 * @param cmd (const Command*)
 * @param action (JSValue)
 * @return (bool)
 */
static bool act(JSContext* cx, const Command* cmd, JSValue action) {
    Arena a      = {0};
    bool ok      = true;
    JSValue kind = js_get(cx, action, S("type"));
    Str type     = js_is_exception(kind) ? (Str){0} : js_to_str(cx, kind, &a);
    if (!type.p)
        ok = false;
    else if (str_eq(type, S("pointerMove")) || str_eq(type, S("scroll")))
        ok = act_move(cx, cmd, action, str_eq(type, S("scroll")));
    else if (str_eq(type, S("pointerDown")) || str_eq(type, S("pointerUp"))) {
        JSValue button = js_get(cx, action, S("button"));
        i32 number     = 0;
        ok = !js_is_exception(button) && (js_is_nullish(button) || js_to_i32(cx, button, &number));
        if (ok)
            mouse_button(number, str_eq(type, S("pointerDown")));
    } else if (str_eq(type, S("keyDown")) || str_eq(type, S("keyUp"))) {
        JSValue value = js_get(cx, action, S("value"));
        Str key       = js_is_exception(value) ? (Str){0} : js_to_str(cx, value, &a);
        const char* p = key.p;
        ok            = p != NULL;
        if (key.n)
            key_press(utf8_next(&p, key.p + key.n), str_eq(type, S("keyDown")));
    }
    arena_free(&a);
    return ok;
}

/**
 * Do the next action of a sequence, or start the pause at the end of a tick. true: the sequence is
 * over, or an exception is pending in cx.
 * @param cx (JSContext*)
 * @param cmd (Command*)
 * @return (bool)
 */
static bool actions_step(JSContext* cx, Command* cmd) {
    if (cmd->paused) {
        cmd->paused = false;
        return false;
    }
    i64 nsources = js_length(cx, *cmd->sources);
    for (; cmd->tick < cmd->ticks; cmd->tick++, cmd->source = 0) {
        while (cmd->source < nsources) {
            JSValue source  = js_get_index(cx, *cmd->sources, (u32)cmd->source++);
            JSValue actions = js_is_exception(source) ? source : js_get(cx, source, S("actions"));
            if (js_is_exception(actions))
                return true;
            JSValue action = js_get_index(cx, actions, (u32)cmd->tick);
            if (js_is_exception(action))
                return true;
            if (!js_is_object(action))
                continue;
            JSValue length = js_get(cx, action, S("duration"));
            if (js_is_number(length))
                cmd->pause = MAX(cmd->pause, js_as_number(length));
            return !act(cx, cmd, action);
        }
        if (cmd->pause > 0) {
            cmd->resume_at = now_ms() + cmd->pause;
            cmd->pause     = 0;
            cmd->paused    = true;
            cmd->source    = 0;
            cmd->tick++;
            return false;
        }
    }
    return true;
}

/**
 * Do a command, or the next step of one. true: it is finished, with *result, or JS_EXCEPTION and an
 * exception pending in cx.
 * @param cx (JSContext*)
 * @param cmd (Command*)
 * @param result (JSValue*)
 * @return (bool)
 */
static bool command_step(JSContext* cx, Command* cmd, JSValue* result) {
    Net* net = browser_net(ch.b);
    switch (cmd->kind) {
    case CMD_CLICK:
        mouse_to((f32)cmd->x, (f32)cmd->y);
        ch.down_t = 0;
        mouse_button(0, true);
        mouse_button(0, false);
        break;
    case CMD_KEYS:
        type_keys(str_c(cmd->text));
        break;
    case CMD_FILES:
        if (!choose_files(str_c(cmd->text)))
            *result = js_throw_error(cx, JS_ERROR, "the file input cannot be focused");
        break;
    case CMD_CLEAR_COOKIES:
        net_clear_data(net, true, false);
        break;
    case CMD_COOKIES:
    case CMD_NAMED_COOKIE: {
        Buf cookies = {0};
        if (page_url(ch.input))
            cookies_get(net, page_url(ch.input), true, &cookies);
        *result = cookie_list(cx, buf_str(&cookies));
        buf_free(&cookies);
        if (cmd->kind == CMD_NAMED_COOKIE)
            *result = cookie_named(cx, *result, str_c(cmd->text));
        break;
    }
    case CMD_RESIZE:
        page_resize(ch.input, CLAMP((int)cmd->x, 1, 4000), CLAMP((int)cmd->y, 1, 4000), 1);
        break;
    case CMD_ACTIONS:
        if (!cmd->started)
            ch.down_t = 0;
        cmd->started = true;
        if (!actions_step(cx, cmd))
            return false;
        if (js_has_exception(cx))
            *result = JS_EXCEPTION;
        break;
    }
    return true;
}

/**
 * Run a step of the command ud (page_call callback), which then settles its promise or queues up
 * again.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*)
 * @return (void)
 */
static void command_run(Page* p, JSContext* cx, void* ud) {
    Command* cmd   = ud;
    JSValue result = JS_UNDEFINED;
    ch.input       = cmd->tab;
    if (!command_step(cx, cmd, &result)) {
        vec_push(&ch.commands, cmd);
        return;
    }
    if (js_is_exception(result))
        js_reject(cx, *cmd->promise, js_take_exception(cx));
    else
        js_resolve(cx, *cmd->promise, result);
    command_free(cmd);
}

/**
 * Take up the first command that is due. A job whose tab or realm is gone ends unanswered. false:
 * none was due.
 * @return (bool)
 */
static bool commands_run(void) {
    f64 now = now_ms();
    for (size_t i = 0; i < ch.commands.n; i++) {
        Command* cmd = ch.commands.p[i];
        if (cmd->resume_at > now)
            continue;
        vec_remove(&ch.commands, i);
        Page* asker = tab_live(cmd->tab) ? find_page(has_realm, cmd->cx) : NULL;
        if (!asker || !page_call(asker, command_run, cmd))
            command_free(cmd);
        return true;
    }
    return false;
}

/**
 * Return when the next command is due, INFINITY without commands.
 * @return (f64)
 */
static f64 commands_wake(void) {
    f64 wake = INFINITY;
    for (size_t i = 0; i < ch.commands.n; i++)
        wake = MIN(wake, ch.commands.p[i]->resume_at);
    return wake;
}

/**
 * Return the page a test_driver function was called from; throws when that is gone.
 * @param cx (JSContext*)
 * @return (Page*)
 */
static Page* calling_page(JSContext* cx) {
    Page* p = find_page(has_realm, cx);
    if (!p)
        js_throw_error(cx, JS_ERROR, "wptrun: the calling page is gone");
    return p;
}

/**
 * Implement test_driver_internal.click(element, {x, y}): coordinates in the element's viewport. An
 * element of another tab gets the click in that tab.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_click(JSCall* c) {
    f64 left, top, x, y;
    JSValue at = js_argn(c, 1), promise;
    Page* p    = page_of_element(c->cx, js_argn(c, 0));
    if (!p || !viewport_offset(c->cx, p, &left, &top) || !get_number(c->cx, at, S("x"), &x) ||
        !get_number(c->cx, at, S("y"), &y))
        return rejected(c->cx);
    Command* cmd = command_new(c->cx, CMD_CLICK, page_top(p), &promise);
    cmd->x       = left + x;
    cmd->y       = top + y;
    return promise;
}

/**
 * Focus the element that is to get keys. *is_file: it is a file input. false: an exception is
 * pending, for instance because it cannot have the focus.
 * @param cx (JSContext*)
 * @param el (JSValue)
 * @param is_file (bool*)
 * @return (bool)
 */
static bool focus_for_keys(JSContext* cx, JSValue el, bool* is_file) {
    Node* node = web_unwrap_node(el);
    if (!node || node->type != NODE_ELEMENT) {
        js_throw_error(cx, JS_TYPE_ERROR, "wptrun: send_keys needs an element");
        return false;
    }
    JSValue root = call_method(cx, el, S("getRootNode"));
    JSValue now  = js_is_exception(root) ? root : js_get(cx, root, S("activeElement"));
    if (js_is_exception(now))
        return false;
    if (!js_strict_equals(now, el) && js_is_exception(call_method(cx, el, S("focus"))))
        return false;
    *is_file = control_type((Element*)node) == CTL_FILE;
    if (*is_file)
        return true;
    now              = js_get(cx, root, S("activeElement"));
    JSValue doc      = js_get(cx, el, S("ownerDocument"));
    JSValue in_doc   = js_is_exception(doc) ? doc : js_get(cx, doc, S("activeElement"));
    const Node* down = js_is_exception(in_doc) ? NULL : web_unwrap_node(in_doc);
    while (down && down != node)
        down = down->parent;
    if (down || js_strict_equals(now, el))
        return true;
    if (!js_has_exception(cx))
        js_throw_error(cx, JS_ERROR, "element not interactable");
    return false;
}

/**
 * Implement test_driver_internal.send_keys(element, keys): for a file input, keys are paths, one
 * per line.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_send_keys(JSCall* c) {
    JSValue promise;
    bool is_file = false;
    Arena a      = {0};
    Page* p      = calling_page(c->cx);
    Str keys     = p && focus_for_keys(c->cx, js_argn(c, 0), &is_file)
                       ? js_to_str(c->cx, js_argn(c, 1), &a)
                       : (Str){0};
    if (keys.p)
        command_new(c->cx, is_file ? CMD_FILES : CMD_KEYS, page_top(p), &promise)->text =
            str_dupz(keys);
    else
        promise = rejected(c->cx);
    arena_free(&a);
    return promise;
}

/**
 * Implement delete_all_cookies, get_all_cookies and get_named_cookie(name): magic is the
 * CommandKind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_cookies(JSCall* c) {
    JSValue promise;
    Arena a  = {0};
    Page* p  = calling_page(c->cx);
    Str name = p ? js_to_str(c->cx, js_argn(c, 0), &a) : (Str){0};
    if (name.p)
        command_new(c->cx, (CommandKind)c->magic, page_top(p), &promise)->text = str_dupz(name);
    else
        promise = rejected(c->cx);
    arena_free(&a);
    return promise;
}

/**
 * Implement test_driver_internal.set_window_rect({width, height}): the position is ignored.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_set_window_rect(JSCall* c) {
    JSValue rect = js_argn(c, 0), promise;
    f64 width, height;
    Page* p = calling_page(c->cx);
    if (!p || !get_number(c->cx, rect, S("width"), &width) ||
        !get_number(c->cx, rect, S("height"), &height))
        return rejected(c->cx);
    if (!(width > 0 && height > 0))
        return js_promise_resolve(c->cx, JS_UNDEFINED);
    Command* cmd = command_new(c->cx, CMD_RESIZE, page_top(p), &promise);
    cmd->x       = width;
    cmd->y       = height;
    return promise;
}

/**
 * Implement test_driver_internal.set_permission({descriptor: {name}, state}).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_set_permission(JSCall* c) {
    static const char* const names[PERM__N] = {[PERM_LOCATION]   = "geolocation",
                                               [PERM_NOTIFY]     = "notifications",
                                               [PERM_CAMERA]     = "camera",
                                               [PERM_MICROPHONE] = "microphone",
                                               [PERM_CLIPBOARD]  = "clipboard-read",
                                               [PERM_STORAGE]    = "persistent-storage",
                                               [PERM_SCREEN]     = "display-capture"};
    JSContext* cx                           = c->cx;
    Arena a                                 = {0};
    JSValue what                            = js_get(cx, js_argn(c, 0), S("descriptor"));
    bool known                              = false;
    Str name = js_is_object(what) ? js_to_str(cx, js_get(cx, what, S("name")), &a) : (Str){0};
    Str to   = js_to_str(cx, js_get(cx, js_argn(c, 0), S("state")), &a);
    for (int i = 0; name.p && to.p && i < PERM__N; i++) {
        if (!names[i] || !str_eq(name, str_c(names[i])))
            continue;
        known                  = true;
        ch.permission[i].set   = true;
        ch.permission[i].state = str_eq(to, S("granted"))  ? PERM_ALLOW
                                 : str_eq(to, S("denied")) ? PERM_BLOCK
                                                           : PERM_ASK;
    }
    arena_free(&a);
    if (!known && !js_has_exception(cx))
        js_throw_error(cx, JS_ERROR, "wptrun: this permission is not supported");
    return known ? js_promise_resolve(cx, JS_UNDEFINED) : rejected(cx);
}

/**
 * Refuse pointer sources that are no mouse, and collect the others in ud (js_iterate callback).
 * @param cx (JSContext*)
 * @param source (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool check_source(JSContext* cx, JSValue source, void* ud) {
    Arena a     = {0};
    JSValue par = js_get(cx, source, S("parameters"));
    JSValue kind =
        js_is_exception(par) || js_is_nullish(par) ? par : js_get(cx, par, S("pointerType"));
    Str type = js_is_exception(kind) || js_is_nullish(kind) ? S("mouse") : js_to_str(cx, kind, &a);
    if (type.p && !str_eq(type, S("mouse")))
        js_throw_error(cx, JS_ERROR, "wptrun: pointerType " STR_FMT " is not supported",
                       STR_ARG(type));
    arena_free(&a);
    return !js_has_exception(cx) && js_array_push(cx, *(JSValue*)ud, source);
}

/**
 * Implement test_driver_internal.action_sequence(sources, context): context is the window that
 * viewport coordinates are relative to, by default the calling one.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_action_sequence(JSCall* c) {
    JSContext* cx   = c->cx;
    JSValue context = js_argn(c, 1), sources = js_array(cx, NULL, 0), promise;
    Page* p = calling_page(cx);
    if (!p || !js_iterate(cx, js_argn(c, 0), check_source, &sources))
        return rejected(cx);
    i64 ticks = 0;
    for (u32 i = 0; i < js_length(cx, sources); i++) {
        i64 n = js_length(cx, js_get(cx, js_get_index(cx, sources, i), S("actions")));
        if (n < 0)
            return rejected(cx);
        ticks = MAX(ticks, n);
    }
    Command* cmd = command_new(cx, CMD_ACTIONS, page_top(p), &promise);
    cmd->ticks   = ticks;
    cmd->sources = js_root(js_runtime(cx), sources);
    cmd->context = js_root(js_runtime(cx), js_is_nullish(context) ? js_global(cx) : context);
    return promise;
}

/**
 * Implement test_driver_internal.set_test_context(): every page answers for itself, so there is
 * nothing to note.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_set_test_context(JSCall* c) { return JS_UNDEFINED; }

/**
 * Implement get_computed_role(element) and get_computed_label(element): magic is 1 for the label.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_computed(JSCall* c) {
    Page* p    = page_of_element(c->cx, js_argn(c, 0));
    Node* node = p ? web_unwrap_node(js_argn(c, 0)) : NULL;
    if (!is_el(node))
        return rejected(c->cx);
    page_update_rendering(p);
    Buf b = {0};
    if (c->magic)
        aria_name(as_el(node), &b);
    else if (node->in_document)
        buf_puts(&b, str_c(aria_role_name(aria_role(as_el(node)))));
    JSValue text = js_string(c->cx, buf_str(&b));
    buf_free(&b);
    return js_promise_resolve(c->cx, text);
}

/**
 * Put the native functions into test_driver_internal (page_call callback).
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*)
 * @return (void)
 */
static void install_driver(Page* p, JSContext* cx, void* ud) {
    static const JSPropDef functions[] = {
        JS_IDL_METHOD("set_test_context", driver_set_test_context, 1, 0),
        JS_IDL_METHOD("click", driver_click, 2, 0),
        JS_IDL_METHOD("send_keys", driver_send_keys, 2, 0),
        JS_IDL_METHOD("delete_all_cookies", driver_cookies, 0, CMD_CLEAR_COOKIES),
        JS_IDL_METHOD("get_all_cookies", driver_cookies, 0, CMD_COOKIES),
        JS_IDL_METHOD("get_named_cookie", driver_cookies, 1, CMD_NAMED_COOKIE),
        JS_IDL_METHOD("set_permission", driver_set_permission, 1, 0),
        JS_IDL_METHOD("set_window_rect", driver_set_window_rect, 1, 0),
        JS_IDL_METHOD("action_sequence", driver_action_sequence, 2, 0),
        JS_IDL_METHOD("get_computed_role", driver_computed, 1, 0),
        JS_IDL_METHOD("get_computed_label", driver_computed, 1, 1),
        JS_IDL_METHOD("add_virtual_authenticator", driver_key_new, 1, 0),
        JS_IDL_METHOD("remove_virtual_authenticator", driver_key_gone, 1, 0),
        JS_IDL_METHOD("set_user_verified", driver_key_verified, 2, 0),
        JS_IDL_METHOD("add_credential", driver_credential_new, 2, 0),
        JS_IDL_METHOD("get_credentials", driver_credentials, 1, 0),
        JS_IDL_METHOD("remove_credential", driver_credential_gone, 2, 0),
        JS_IDL_METHOD("remove_all_credentials", driver_credential_gone, 1, 1),
    };

    JSValue internal = js_get(cx, js_global(cx), S("test_driver_internal"));
    if (!js_is_object(internal))
        return;
    js_set(cx, internal, S("in_automation"), JS_TRUE);
    js_define_props(cx, internal, functions, ARRAY_LEN(functions));
}

/**
 * Append a property as text; undefined and null give nothing. false: an exception is pending.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param obj (JSValue)
 * @param name (Str)
 * @return (bool)
 */
static bool put_property(JSContext* cx, Buf* b, JSValue obj, Str name) {
    Arena a   = {0};
    JSValue v = js_get(cx, obj, name);
    bool ok   = !js_is_exception(v);
    if (ok && !js_is_nullish(v)) {
        Str s = js_to_str(cx, v, &a);
        ok    = s.p != NULL;
        buf_puts(b, s);
    }
    arena_free(&a);
    return ok;
}

/**
 * Implement the completion callback of testharness.js, (tests, harness_status): send the results to
 * the parent as 'R' records. Fields end with 0x1f, tests start with 0x1e.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue report_results(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue tests = js_argn(c, 0), status = js_argn(c, 1);
    if (ch.done || !has_realm(ch.main, cx))
        return JS_UNDEFINED;
    Buf b   = {0};
    i64 n   = js_length(cx, tests);
    bool ok = n >= 0 && put_property(cx, &b, status, S("status"));
    buf_putc(&b, 0x1f);
    ok = ok && put_property(cx, &b, status, S("message"));
    for (u32 i = 0; ok && i < n; i++) {
        JSValue test = js_get_index(cx, tests, i);
        buf_putc(&b, 0x1e);
        ok = !js_is_exception(test) && put_property(cx, &b, test, S("status"));
        buf_putc(&b, 0x1f);
        ok = ok && put_property(cx, &b, test, S("name"));
        buf_putc(&b, 0x1f);
        ok = ok && put_property(cx, &b, test, S("message"));
        if (b.n > 65536) {
            out_rec('R', b.p, b.n);
            b.n = 0;
        }
    }
    if (ok) {
        out_rec('R', b.p, b.n);
        ch.done = true;
    }
    buf_free(&b);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Tell testharness.js (page_call callback) to be silent and to leave the time limit to the runner,
 * and in the page under test register for the results.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*)
 * @return (void)
 */
static void install_reporter(Page* p, JSContext* cx, void* ud) {
    JSValue win = js_global(cx), options = js_object(cx);
    JSValue setup = js_get(cx, win, S("setup"));
    js_set(cx, options, S("output"), JS_FALSE);
    js_set(cx, options, S("explicit_timeout"), JS_TRUE);
    if (js_is_exception(setup) || js_is_exception(js_call(cx, setup, win, 1, &options)) ||
        p != ch.main)
        return;
    JSValue report = js_function(cx, S("report_results"), report_results, 2, 0, NULL);
    JSValue add    = js_get(cx, win, S("add_completion_callback"));
    JSValue limit  = js_get(cx, win, S("timeout"));
    if (js_is_exception(add) || js_is_exception(limit) ||
        js_is_exception(js_call(cx, add, win, 1, &report)))
        return;
    if (ch.harness_timeout)
        js_unroot(js_runtime(cx), ch.harness_timeout);
    ch.harness_timeout = js_root(js_runtime(cx), limit);
    ch.harness_realm   = cx;
    ch.harness         = true;
}

/**
 * Call the timeout() of testharness.js (page_call callback), which reports what it has.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*)
 * @return (void)
 */
static void call_timeout(Page* p, JSContext* cx, void* ud) {
    js_call(cx, *ch.harness_timeout, js_global(cx), 0, NULL);
}

/**
 * Tell testharness.js that the time is up. false: the page under test has no harness to tell.
 * @return (bool)
 */
static bool harness_time_out(void) {
    return ch.harness_timeout && has_realm(ch.main, ch.harness_realm) &&
           page_call(ch.main, call_timeout, NULL);
}

/**
 * PageHost.script_ran: install what belongs to a hook file of testharness.
 * @param ud (void*)
 * @param p (Page*)
 * @param url (Str)
 * @return (void)
 */
static void on_script_ran(void* ud, Page* p, Str url) {
    if (str_ends(url, S("/resources/testharnessreport.js")))
        page_call(p, install_reporter, NULL);
    else if (str_ends(url, S("/resources/testdriver-vendor.js")))
        page_call(p, install_driver, NULL);
}
#endif
