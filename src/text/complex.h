#ifndef TEXT_COMPLEX_H
#define TEXT_COMPLEX_H
#include "internal.h"

enum {
    FM_GLOBAL     = 1,
    FM_ISOL       = 2,
    FM_FINA       = 4,
    FM_MEDI       = 8,
    FM_INIT       = 16,
    FM_RPHF       = 32,
    FM_PREF       = 64,
    FM_BLWF       = 128,
    FM_ABVF       = 256,
    FM_HALF       = 512,
    FM_PSTF       = 1024,
    FM_VATU       = 2048,
    FM_INIT_INDIC = 4096
};

typedef struct IndicPlan {
    u32 script;
    bool old_spec;
    const OtLookups* gsub;
    u32 have;
} IndicPlan;

enum { NORM_SPLIT = 1, NORM_ARABIC = 2, NORM_HEBREW = 4 };

void text_normalize(GBuf* b, int flags);
bool font_draws_decomposed(Font* f, u32 cp);
void arabic_join(GBuf* b);
void thai_preprocess(GBuf* b);
void indic_setup(GBuf* b, const IndicPlan* p);
void indic_final(GBuf* b, const IndicPlan* p);
void use_preprocess(GBuf* b);
void use_setup(GBuf* b, const IndicPlan* p);
void use_reorder(GBuf* b, const IndicPlan* p);
#endif
