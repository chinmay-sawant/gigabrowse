#ifndef IDNA_DATA_H
#define IDNA_DATA_H
#include "base.h"

enum { IDNA_VALID, IDNA_MAPPED, IDNA_IGNORED, IDNA_DISALLOWED };

enum { BC_OTHER, BC_L, BC_R, BC_AL, BC_AN, BC_EN, BC_ES, BC_CS, BC_ET, BC_ON, BC_BN, BC_NSM };

enum { JT_NONE, JT_L, JT_R, JT_D, JT_T };

enum { IDNA_MARK = 1, IDNA_VIRAMA = 2 };

typedef struct IdnaProp {
    u8 status, bidi, joining, flags;
} IdnaProp;

typedef struct IdnaRun {
    u32 first;
    u16 count;
    u8 stride, len;
    i32 val;
} IdnaRun;

extern const IdnaProp idna_props[];
extern const size_t idna_stage1_n;
extern const u16 idna_stage1[];
extern const u8 idna_stage2[][128];
extern const size_t idna_runs_n;
extern const IdnaRun idna_runs[];
extern const u8 idna_pool[];

enum { PSL_RULE = 1, PSL_WILDCARD = 2, PSL_EXCEPTION = 4 };

typedef struct PslNode {
    u32 label : 23, len : 6, flags : 3;
    u16 child, nchild;
} PslNode;

extern const PslNode psl_nodes[];
extern const char psl_pool[];
#endif
