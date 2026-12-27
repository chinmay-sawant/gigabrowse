#ifndef BUILTIN_INTL_UCA_H
#define BUILTIN_INTL_UCA_H
#include "base.h"

typedef struct UcaContraction {
    u32 cp[3];
    u32 ce;
} UcaContraction;

typedef struct UcaMapping {
    u32 cp[4];
    u32 ce;
    u8 n;
} UcaMapping;

enum { UCA_BACKWARDS = 1, UCA_UPPER_FIRST = 2, UCA_SHIFTED = 4 };

typedef struct UcaTailoring {
    const char *locale, *type;
    u32 first, n;
    int han, flags;
    u8 order[12];
} UcaTailoring;

extern const u32 uca_ce[];
extern const u16 uca_page[];
extern const int uca_npages;
extern const u32 uca_block[][128];
extern const UcaContraction uca_contractions[];
extern const int uca_ncontractions;
extern const u32 uca_variable_top, uca_letters;
extern const u16 uca_scripts[][2];
extern const u64 uca_tailored_ce[];
extern const UcaMapping uca_mappings[];
extern const UcaTailoring uca_tailorings[];
extern const int uca_ntailorings;
extern const u16 uca_han[][0x6c00];
#endif
