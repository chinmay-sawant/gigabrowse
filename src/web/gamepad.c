#include "forms.h"
#include "fetch.h"

#define LOOK_MS 8
#define PAD_NAME "Xbox 360 Controller (STANDARD GAMEPAD Vendor: 045e Product: 028e)"

typedef struct Pad {
    WebObj o;
    PadState s;
    JSValue axes, buttons;
    f64 stamp;
    int index;
    bool connected;
} Pad;

typedef struct PadButton {
    WebObj o;
    f64 value;
    bool pressed;
} PadButton;

/**
 * Mark the arrays of a Gamepad.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void pad_trace(JSTracer* t, void* p) {
    js_trace(t, ((Pad*)p)->axes);
    js_trace(t, ((Pad*)p)->buttons);
}

WEB_CLASS(Gamepad, .trace = pad_trace);
WEB_CLASS(GamepadButton, .trace = NULL);
WEB_EXPOSE(GamepadEvent)

/**
 * Return the pad at an index as script has it, or NULL.
 * @param w (Web*)
 * @param i (u32)
 * @return (Pad*)
 */
static Pad* pad_at(Web* w, u32 i) {
    return w->pads ? web_unwrap(js_get_index(w->cx, w->pads, i), WI_Gamepad) : NULL;
}

/**
 * Give a Gamepad what the controller says, with new arrays where something is different.
 * @param w (Web*)
 * @param p (Pad*)
 * @param s (const PadState*)
 * @return (void)
 */
static void update(Web* w, Pad* p, const PadState* s) {
    const bool first = !p->axes;
    if (first || memcmp(p->s.axis, s->axis, sizeof s->axis)) {
        JSValue v[PAD_AXES];
        for (int i = 0; i < PAD_AXES; i++)
            v[i] = js_number((f64)CLAMP(s->axis[i], -1, 1));
        p->axes  = web_frozen(w, js_array(w->cx, v, PAD_AXES));
        p->stamp = now_ms();
    }
    if (first || p->s.pressed != s->pressed || memcmp(p->s.button, s->button, sizeof s->button)) {
        JSValue list = js_array(w->cx, NULL, 0);
        for (int i = 0; i < PAD_BUTTONS; i++) {
            PadButton* b = web_obj_new(w, WI_GamepadButton, sizeof *b);
            b->value     = (f64)CLAMP(s->button[i], 0, 1);
            b->pressed   = s->pressed >> i & 1;
            js_array_push(w->cx, list, b->o.self);
        }
        p->buttons = web_frozen(w, list);
        p->stamp   = now_ms();
    }
    p->s = *s;
}

/**
 * Fire gamepadconnected or gamepaddisconnected at the window.
 * @param w (Web*)
 * @param p (Pad*)
 * @param type (Str)
 * @return (void)
 */
static void tell(Web* w, Pad* p, Str type) {
    WebEvent* e = web_event_new(w, WI_GamepadEvent, type, (EventInit){0});
    web_event_set(e, "gamepad", p->o.self);
    web_dispatch(w, web_window(w), e);
}

/**
 * Task: tell that the pad of data has come, or gone.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void tell_task(Web* w, JSValue data, void* ud) {
    UNUSED(ud);
    Pad* p = OP(data);
    tell(w, p, p->connected ? S("gamepadconnected") : S("gamepaddisconnected"));
}

/**
 * Look at the controllers: new ones once a button is down, changes, and those that are gone.
 * @param w (Web*)
 * @return (bool) there are some
 */
static bool look(Web* w) {
    PadState now[PADS];
    const u32 there = w->page && !w->dead ? page_pads(w->page, now) : 0;
    bool pressed    = w->pads != 0;
    for (int i = 0; i < PADS; i++)
        pressed |= there >> i & 1 && now[i].pressed;
    if (!pressed)
        return there != 0;
    if (!w->pads) {
        JSValue none[PADS] = {JS_NULL, JS_NULL, JS_NULL, JS_NULL};
        w->pads            = js_array(w->cx, none, PADS);
    }
    for (int i = 0; i < PADS; i++) {
        Pad* p          = pad_at(w, (u32)i);
        const bool here = there >> i & 1;
        if (!here || (!p && !now[i].pressed)) {
            if (p && !page_pads_away(w->page)) {
                p->connected = false;
                js_set_index(w->cx, w->pads, (u32)i, JS_NULL);
                web_post_task(w, tell_task, p->o.self, NULL, 0);
            }
            continue;
        }
        if (p) {
            update(w, p, &now[i]);
            continue;
        }
        p            = web_obj_new(w, WI_Gamepad, sizeof *p);
        p->index     = i;
        p->connected = true;
        js_set_index(w->cx, w->pads, (u32)i, p->o.self);
        update(w, p, &now[i]);
        web_post_task(w, tell_task, p->o.self, NULL, 0);
    }
    return there != 0;
}

/**
 * Task: look again and again while there are controllers.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void look_task(Web* w, JSValue data, void* ud) {
    UNUSED(ud);
    if (look(w))
        web_post_task(w, look_task, data, NULL, LOOK_MS);
    else
        w->pads_looking = false;
}

/**
 * Something has changed about the controllers, or the page has the keyboard again.
 * @param w (Web*)
 * @return (void)
 */
void web_pads_look(Web* w) {
    if (!w->pads_wanted || w->pads_looking || w->dead)
        return;
    w->pads_looking = true;
    web_post_task(w, look_task, JS_UNDEFINED, NULL, 0);
}

/**
 * The page waits for controllers from now on.
 * @param w (Web*)
 * @return (void)
 */
void web_pads_heard(Web* w) {
    if (!w->page || !page_feature(w->page, S("gamepad")))
        return;
    w->pads_wanted = true;
    web_pads_look(w);
}

WEB_OP(Navigator, getGamepads) {
    Web* me = w->w;
    if (me->page && !page_feature(me->page, S("gamepad")))
        return web_fail(w, "SecurityError",
                        "Access to the feature \"gamepad\" is disallowed by permissions policy.");
    web_pads_heard(me);
    look(me);
    JSValue list = js_array(w->cx, NULL, 0);
    for (u32 i = 0; i < PADS; i++)
        js_array_push(w->cx, list, me->pads ? js_get_index(w->cx, me->pads, i) : JS_NULL);
    return list;
}

#define PAD ((Pad*)w->self)

WEB_GET(Gamepad, id) { return web_str(w->w, S(PAD_NAME)); }

WEB_GET(Gamepad, index) { return js_int(PAD->index); }

WEB_GET(Gamepad, connected) { return js_bool(PAD->connected); }

WEB_GET(Gamepad, timestamp) {
    return js_number(MAX(floor((PAD->stamp - web_time_origin(PAD->o.w)) * 10) / 10, 0));
}

WEB_GET(Gamepad, mapping) { return web_str(w->w, S("standard")); }

WEB_GET(Gamepad, axes) { return PAD->axes; }

WEB_GET(Gamepad, buttons) { return PAD->buttons; }

WEB_GET(GamepadButton, pressed) { return js_bool(((PadButton*)w->self)->pressed); }

WEB_GET(GamepadButton, touched) {
    const PadButton* b = w->self;
    return js_bool(b->pressed || b->value > 0);
}

WEB_GET(GamepadButton, value) { return js_number(((PadButton*)w->self)->value); }
