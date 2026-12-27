#include "inspect.h"
#include "words.h"
#include <stdlib.h>

typedef enum { G_NETWORK, G_PROCESSOR, G_COLORS, G_MOTION, G_CONTRAST, G_MEDIUM, G__N } Group;

typedef struct Choice {
    u8 group, value;
    const char* name;
} Choice;

static const char* const groups[G__N] = {"Network", "Processor", "Colors",
                                         "Motion",  "Contrast",  "Medium"};

static const Choice choices[] = {{G_NETWORK, 0, "As it is"},
                                 {G_NETWORK, 1, "Fast 4G"},
                                 {G_NETWORK, 2, "Slow 4G"},
                                 {G_NETWORK, 3, "3G"},
                                 {G_NETWORK, 4, "Offline"},
                                 {G_PROCESSOR, 0, "As it is"},
                                 {G_PROCESSOR, 1, "4 times slower"},
                                 {G_PROCESSOR, 2, "6 times slower"},
                                 {G_COLORS, 0, "As it is"},
                                 {G_COLORS, 1, "Light"},
                                 {G_COLORS, 2, "Dark"},
                                 {G_MOTION, 0, "As it is"},
                                 {G_MOTION, 1, "Less of it"},
                                 {G_CONTRAST, 0, "As it is"},
                                 {G_CONTRAST, 1, "More of it"},
                                 {G_MEDIUM, 0, "Screen"},
                                 {G_MEDIUM, 1, "Paper"}};

static const struct {
    int delay, down, up;
} lines[] = {
    {0, -1, -1}, {165, 1012500, 168750}, {562, 180000, 84375}, {2000, 50000, 50000}, {0, 0, 0}};

typedef struct Chosen {
    int device;
    bool turned, touch;
    u8 of[G__N];
} Chosen;

typedef enum { D_DEVICE = 1000, D_TURN = 1, D_TOUCH, D_RESET, D_CHOICE = 2000 } DeviceLine;

/**
 * Return what is chosen.
 * @param v (const Inspect*)
 * @return (Chosen*)
 */
static Chosen* chosen(const Inspect* v) {
    Inspect* own = (Inspect*)v;
    if (!own->own[INSPECT_DEVICE])
        own->own[INSPECT_DEVICE] = xcalloc(1, sizeof(Chosen));
    return own->own[INSPECT_DEVICE];
}

/**
 * Have the page be as large as the chosen device.
 * @param v (Inspect*)
 * @return (void)
 */
static void apply_size(Inspect* v) {
    const Chosen* c    = chosen(v);
    const DevDevice* d = &dev_devices[c->device];
    if (d->w)
        inspect_ask(v, "Emulation.setDeviceMetricsOverride",
                    "{'width':%d,'height':%d,'deviceScaleFactor':%f,'mobile':%b,'fit':true}",
                    c->turned ? d->h : d->w, c->turned ? d->w : d->h, (f64)d->dpr, d->phone);
    else
        inspect_ask(v, "Emulation.clearDeviceMetricsOverride", "{}");
    inspect_ask(v, "Emulation.setUserAgentOverride", "{'userAgent':%z,'platform':%z}",
                d->phone ? dev_phone_agent : "", d->phone ? dev_phone_platform : "");
    inspect_ask(v, "Emulation.setTouchEmulationEnabled", "{'enabled':%b}", c->touch);
}

/**
 * Have the page hear of what is chosen besides the size.
 * @param v (Inspect*)
 * @param g (int) Group that has changed
 * @return (void)
 */
static void apply_choice(Inspect* v, int g) {
    static const char* const colors[] = {"", "light", "dark"};
    static const int rates[]          = {1, 4, 6};
    const Chosen* c                   = chosen(v);
    const u8 line                     = c->of[G_NETWORK];
    if (g == G_NETWORK)
        inspect_ask(v, "Network.emulateNetworkConditions",
                    "{'offline':%b,'latency':%d,'downloadThroughput':%d,'uploadThroughput':%d}",
                    line == 4, lines[line].delay, lines[line].down, lines[line].up);
    else if (g == G_PROCESSOR)
        inspect_ask(v, "Emulation.setCPUThrottlingRate", "{'rate':%d}", rates[c->of[G_PROCESSOR]]);
    else
        inspect_ask(v, "Emulation.setEmulatedMedia",
                    "{'media':%z,'features':[{'name':'prefers-color-scheme','value':%z},"
                    "{'name':'prefers-reduced-motion','value':%z},{'name':'prefers-contrast',"
                    "'value':%z}]}",
                    c->of[G_MEDIUM] ? "print" : "", colors[c->of[G_COLORS]],
                    c->of[G_MOTION] ? "reduce" : "", c->of[G_CONTRAST] ? "more" : "");
}

/**
 * InspectPanel.tools.
 * @param v (const Inspect*)
 * @param out (ITool*)
 * @return (int)
 */
static int tools(const Inspect* v, ITool* out) {
    const Chosen* c = chosen(v);
    out[0]          = (ITool){"Turn", "Turn the device on its side", D_TURN, c->turned, true};
    out[1]          = (ITool){"Touch", "A click is a touch", D_TOUCH, c->touch, true};
    out[2]          = (ITool){"Reset", "Show the page as it is", D_RESET, false, false};
    return 3;
}

/**
 * InspectPanel.act.
 * @param w (Win*)
 * @param v (Inspect*)
 * @param id (int)
 * @return (void)
 */
static void act(Win* w, Inspect* v, int id) {
    Chosen* c = chosen(v);
    if (id == D_RESET) {
        const Chosen was = *c;
        *c               = (Chosen){0};
        for (int g = 0; g < G__N; g++)
            if (was.of[g])
                apply_choice(v, g);
    } else if (id == D_TURN)
        c->turned = !c->turned;
    else
        c->touch = !c->touch;
    apply_size(v);
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
}

/**
 * InspectPanel.rows: devices at the left, all else at the right.
 * @param v (Inspect*)
 * @return (void)
 */
static void rows(Inspect* v) {
    const Chosen* c = chosen(v);
    for (int i = 0; dev_devices[i].name; i++) {
        const DevDevice* d = &dev_devices[i];
        IRow* r            = irow_note(&v->left, d->name, i == c->device ? INK_NAME : INK_TEXT);
        r->kind            = IR_OWN;
        r->id              = D_DEVICE + i;
        if (i == c->device && !v->side)
            v->left.sel = i;
        if (d->w)
            r->end = arena_printf(&v->rows, "%d \xC3\x97 %d  @%g", c->turned ? d->h : d->w,
                                  c->turned ? d->w : d->h, (f64)d->dpr);
    }
    for (int i = 0; i < (int)ARRAY_LEN(choices); i++) {
        if (!i || choices[i].group != choices[i - 1].group)
            irow_text(irow_add(&v->right, IR_HEAD, NULL, 0), str_c(groups[choices[i].group]),
                      INK_TEXT);
        IRow* r  = irow_note(&v->right, choices[i].name, INK_TEXT);
        r->kind  = IR_OWN;
        r->id    = D_CHOICE + i;
        r->boxed = true;
        r->box   = c->of[choices[i].group] == choices[i].value;
    }
}

/**
 * InspectPanel.row.
 * @param w (Win*)
 * @param v (Inspect*)
 * @param r (IRow)
 * @param on (IPart)
 * @param clicks (int)
 * @return (void)
 */
static void row(Win* w, Inspect* v, IRow r, IPart on, int clicks) {
    UNUSED(on);
    UNUSED(clicks);
    Chosen* c = chosen(v);
    v->stale  = true;
    if (r.id >= D_CHOICE) {
        const Choice* x = &choices[r.id - D_CHOICE];
        c->of[x->group] = x->value;
        apply_choice(v, x->group);
        return;
    }
    c->device = r.id - D_DEVICE;
    c->touch  = dev_devices[c->device].phone;
    apply_size(v);
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
}

/**
 * InspectPanel.end.
 * @param v (Inspect*)
 * @return (void)
 */
static void end(Inspect* v) {
    free(v->own[INSPECT_DEVICE]);
    v->own[INSPECT_DEVICE] = NULL;
}

const InspectPanel inspect_device = {
    .name = "Device", .tools = tools, .act = act, .rows = rows, .row = row, .end = end};
