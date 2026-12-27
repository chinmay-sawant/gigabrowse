#ifndef VP8_TABLES_H
#define VP8_TABLES_H
#include "base.h"
extern const u8 vp8_kf_bmode_prob[10 * 10 * 9];
extern const u8 vp8_coeff_update_prob[4 * 8 * 3 * 11], vp8_coeff_default_prob[4 * 8 * 3 * 11];
extern const u16 vp8_dc_q[128], vp8_ac_q[128];
#endif
