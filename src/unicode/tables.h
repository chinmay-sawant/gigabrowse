#ifndef UNICODE_TABLES_H
#define UNICODE_TABLES_H
#include "base.h"

typedef struct UcChar {
    u16 flags;
    u8 gcb, wb, lb, bidi, gc, jt;
} UcChar;

typedef struct UcCaseRec {
    i32 upper, lower, title, fold;
    u8 special;
} UcCaseRec;

typedef struct UcSeq {
    u16 off, len;
} UcSeq;

typedef struct UcSpecialCase {
    UcSeq upper, title, lower;
} UcSpecialCase;

typedef struct UcNormRec {
    u16 canon, compat;
    u8 ccc, ncanon, ncompat, not_nfc;
} UcNormRec;

typedef struct UcTriple {
    u32 a, b, c;
} UcTriple;

typedef struct UcPropName {
    char name[40];
    u32 off, npairs;
} UcPropName;

typedef struct UcStringProp {
    char name[40];
    u32 nsingles, words, nwords;
} UcStringProp;

#include "tables_enum.h"
extern const u16 uc_special_units[], uc_decomp_units[];
extern const UcSpecialCase uc_special_case[];
extern const u32 uc_script_tags[], uc_range_pool[], uc_string_words[], uc_string_singles[];

#define UC_MAX 0x10FFFFu

/**
 * Return the properties of a code point; values beyond U+10FFFF count as the last one.
 * @param c (u32)
 * @return (const UcChar*)
 */
static inline const UcChar* uc_char(u32 c) {
    return &uc_char_rec[uc_char_get(c > UC_MAX ? UC_MAX : c)];
}

/**
 * Return the normalization data of a code point; values beyond U+10FFFF as the last one.
 * @param c (u32)
 * @return (const UcNormRec*)
 */
static inline const UcNormRec* uc_norm(u32 c) {
    return &uc_norm_rec[uc_norm_get(c > UC_MAX ? UC_MAX : c)];
}
#endif
