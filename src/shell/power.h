#ifndef POWER_H
#define POWER_H
#include "base.h"

typedef struct Power {
    bool battery;
    bool drains;
    bool low_power;
    int percent;
} Power;

enum { SAVE_LOW_POWER, SAVE_BELOW_20, SAVE_ON_BATTERY };

bool power_saves(const Power* p, int setting);
bool power_saving(void);
void power_look(void);
f64 power_pump(f64 now);
void power_pretend(const Power* p);

bool plat_power(Power* out, bool news);
#endif
