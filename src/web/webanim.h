#ifndef WEB_WEBANIM_H
#define WEB_WEBANIM_H
#include "cssom.h"

typedef struct Effect {
    WebObj o;
    StyleAnim* a;
    JSValue target, anim;
    Str pseudo;
    int pseudo_id;
} Effect;

typedef struct Anim {
    WebTarget t;
    StyleAnim* a;
    JSValue effect, timeline;
    JSValue ready, finished;
    bool ready_open, finished_open;
    Str id;
    bool persisted, told;
} Anim;

Effect* effect_new(Web* w, StyleAnim* a);
Effect* effect_from_args(WCall* w, Element* target, JSValue keyframes, const WVal* options,
                         bool ctor);
StyleEngine* anim_engine(Web* w);
void anim_flush(Anim* a);
JSValue anim_changed(Anim* a);
JSValue anim_time_js(Web* w, const AnimInfo* i, f64 s);
JSValue anim_start_js(Web* w, const AnimInfo* i, f64 origin);
bool anim_seconds(const WVal* v, f64* out);
bool anim_time_of(WCall* w, const AnimInfo* i, const WVal* v, f64* out);
bool anim_start_of(WCall* w, const AnimInfo* i, const WVal* v, f64* out);
bool scroll_timeline_time(JSValue v, JSValue* out);
void anim_bind_timeline(Anim* a);
bool anim_styled_timeline(Anim* a, JSValue* out);
bool anim_range_of(WCall* w, StyleAnim* a, bool end, const WVal* v);
void anim_effect_changed(Effect* e);

/**
 * Convert seconds to milliseconds without the rounding noise of the factor.
 * @param s (f64)
 * @return (f64)
 */
static inline f64 anim_ms(f64 s) {
    f64 r = s * 1000, k = round(r);
    return fabs(r - k) < 1e-9 * MAX(1, fabs(r)) ? k : r;
}
#endif
