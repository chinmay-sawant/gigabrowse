#include "power.h"
#include "pages_priv.h"
#include "spaces.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define LOOK_MS 60e3

enum { LOW_PERCENT = 20 };

static struct {
    Power now;
    bool begun, told, saving, pretends;
    f64 next;
} g_power;

/**
 * Tell whether energy is to be saved.
 * @param p (const Power*)
 * @param setting (int) Settings.save_energy
 * @return (bool)
 */
bool power_saves(const Power* p, int setting) {
    if (p->low_power)
        return true;
    if (!p->battery || !p->drains)
        return false;
    return setting == SAVE_ON_BATTERY || (setting == SAVE_BELOW_20 && p->percent < LOW_PERCENT);
}

/**
 * Tell whether energy is saved now.
 * @return (bool)
 */
bool power_saving(void) {
    if (!g_power.begun)
        power_look();
    return g_power.saving;
}

/**
 * Look at the power and the setting again, and have all windows follow.
 * @return (void)
 */
void power_look(void) {
    const bool was = g_power.saving;
    if (!g_power.pretends)
        g_power.told = plat_power(&g_power.now, !g_power.begun) || g_power.told;
    g_power.begun  = true;
    g_power.saving = power_saves(&g_power.now, app_home()->prof.set.save_energy);
    if (was == g_power.saving)
        return;
    EACH_APP(a) {
        jars_comfort(a);
        a->sleep_due = 0;
    }
    plat_wake();
}

/**
 * Take something else for what the system says, in a test.
 * @param p (const Power*)
 * @return (void)
 */
void power_pretend(const Power* p) {
    g_power.pretends = g_power.told = true;
    g_power.now                     = *p;
    power_look();
}

/**
 * Look from time to time where the system does not tell of changes.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 power_pump(f64 now) {
    if (g_power.begun && g_power.told)
        return INFINITY;
    if (now >= g_power.next) {
        power_look();
        g_power.next = now + LOOK_MS;
    }
    return g_power.told || !g_power.now.battery ? INFINITY : g_power.next;
}

/**
 * Append the choice of when to save energy, on a computer with a battery.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void power_setting(Profile* p, Doc* o) {
    static const char* const when[] = {"In Low Power Mode", "When the Battery Is Low",
                                       "On Battery"};
    const bool saving               = power_saving();
    if (!g_power.now.battery)
        return;
    Element* s = setting(o, "Save energy");
    for (int i = 0; i < (int)ARRAY_LEN(when); i++)
        choice(s, "energy", i, p->set.save_energy == i, when[i]);
    say(el_first_child(s->n.parent), T_span, "sub",
        saving ? S("Now on: unused tabs sleep after 10 minutes, unless they never sleep, and pages "
                   "move less often.")
               : S("Unused tabs then sleep after 10 minutes, unless they never sleep, and pages "
                   "move less often. Low means below 20 percent."));
}

/**
 * Take over what the user chose.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void power_action(Profile* p, const Query* q) {
    const Str v = query_get(q, "energy");
    if (!v.n)
        return;
    p->set.save_energy               = (u8)CLAMP(atoi(v.p), SAVE_LOW_POWER, SAVE_ON_BATTERY);
    app_home()->prof.set.save_energy = p->set.save_energy;
    power_look();
}
