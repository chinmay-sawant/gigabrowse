#ifndef UNICODE_H
#define UNICODE_H
#include "base.h"
bool uc_id_start(u32 cp);
bool uc_id_continue(u32 cp);
bool uc_white_space(u32 cp);
bool uc_is_emoji_presentation(u32 cp);
bool uc_is_combining(u32 cp);
u32 uc_simple_fold(u32 cp);
u32 uc_simple_upper(u32 cp);
u32 uc_simple_lower(u32 cp);
u32 uc_mirror(u32 cp);

typedef enum { UC_UPPER, UC_LOWER, UC_TITLE } UcCase;

u16* uc_convert_case(const u16* p, size_t n, UcCase mode, Str lang, size_t* out_n);

typedef enum { UC_NFC, UC_NFD, UC_NFKC, UC_NFKD } UcNorm;

u16* uc_normalize(const u16* p, size_t n, UcNorm form, size_t* out_n);
const u32* uc_property_ranges(Str expr, size_t* npairs);

typedef struct UcStrings {
    const u32* ranges;
    size_t npairs;
    const u32* words;
    size_t nwords;
} UcStrings;

bool uc_property_strings(Str name, UcStrings* out);
size_t uc_next_grapheme(Str s, size_t from);
size_t uc_prev_grapheme(Str s, size_t from);
size_t uc_next_word(Str s, size_t from);

typedef enum { UC_BREAK_NO, UC_BREAK_ALLOWED, UC_BREAK_MANDATORY } UcBreak;

void uc_line_breaks(Str s, u8* out);

enum { UC_LB_LOOSE_KANA = 1, UC_LB_BREAK_ALL = 2, UC_LB_KEEP_ALL = 4, UC_LB_WEB = 8 };

void uc_line_breaks_css(Str s, int flags, u8* out);

typedef struct UcHyphens UcHyphens;
const UcHyphens* uc_hyphens(Str tag);
void uc_hyphenate(const UcHyphens* h, Str word, int before, int after, u8* at);
int uc_bidi_levels(Str s, int base, u8* levels);
u32 uc_script(u32 cp);
int uc_east_asian_wide(u32 cp);
int uc_combining_class(u32 cp);
int uc_joining_type(u32 cp);
bool uc_default_ignorable(u32 cp);
u32 uc_compose(u32 a, u32 b);
int uc_decompose(u32 cp, u32 out[4]);
#endif
