#ifndef ENCODING_INT_H
#define ENCODING_INT_H
#include "base.h"

typedef enum {
    ENC_UTF8,
    ENC_SINGLE,
    ENC_GBK,
    ENC_GB18030,
    ENC_BIG5,
    ENC_EUC_JP,
    ENC_ISO_2022_JP,
    ENC_SHIFT_JIS,
    ENC_EUC_KR,
    ENC_REPLACEMENT,
    ENC_UTF16BE,
    ENC_UTF16LE,
    ENC_USER_DEFINED
} EncKind;

typedef struct EncInfo {
    const char* name;
    EncKind kind;
    int single;
} EncInfo;

typedef struct EncLabel {
    const char* label;
    int info;
} EncLabel;

enum {
    GB18030_N   = 23940,
    JIS0208_N   = 11280,
    JIS0212_N   = 8836,
    EUC_KR_N    = 23940,
    BIG5_N      = 19782,
    GB_RANGES_N = 207
};

extern const EncInfo enc_infos[];
extern const int enc_info_count;
extern const EncLabel enc_labels[];
extern const int enc_label_count;
extern const u16 enc_single_byte[][128];
extern const u16 enc_gb18030[GB18030_N], enc_jis0208[JIS0208_N], enc_jis0212[JIS0212_N],
    enc_euc_kr[EUC_KR_N], enc_big5[BIG5_N];
extern const u32 enc_big5_plane2[];
extern const u16 enc_katakana[63];
extern const u32 enc_gb_ranges[GB_RANGES_N][2];
const EncInfo* enc_info_for_label(Str label);
#endif
