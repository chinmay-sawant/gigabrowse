#include "genlib.h"

enum { QM_ALL = 3344, QM_LEVELS = 15, QM_KEPT = 1536 };

typedef struct Cdf {
    const char* name;
    int count, len;
} Cdf;

#define MV_CDFS                                                                                    \
    {"Default_Mv_Joint_Cdf", 1, 5}, {"Default_Mv_Class_Cdf", 2, 12},                               \
        {"Default_Mv_Class0_Fr_Cdf", 4, 5}, {"Default_Mv_Fr_Cdf", 2, 5},                           \
        {"Default_Mv_Class0_Hp_Cdf", 1, 3}, {"Default_Mv_Class0_Hp_Cdf", 1, 3},                    \
        {"Default_Mv_Hp_Cdf", 1, 3}, {"Default_Mv_Hp_Cdf", 1, 3}, {"Default_Mv_Sign_Cdf", 1, 3},   \
        {"Default_Mv_Sign_Cdf", 1, 3}, {"Default_Mv_Bit_Cdf", 10, 3},                              \
        {"Default_Mv_Bit_Cdf", 10, 3}, {"Default_Mv_Class0_Bit_Cdf", 1, 3},                        \
        {"Default_Mv_Class0_Bit_Cdf", 1, 3}

static const Cdf cdfs[] = {
    {"Default_Intra_Frame_Y_Mode_Cdf", 25, 14},
    {"Default_Y_Mode_Cdf", 4, 14},
    {"Default_Uv_Mode_Cfl_Not_Allowed_Cdf", 13, 14},
    {"Default_Uv_Mode_Cfl_Allowed_Cdf", 13, 15},
    {"Default_Angle_Delta_Cdf", 8, 8},
    {"Default_Intrabc_Cdf", 1, 3},
    {"Default_Partition_W8_Cdf", 4, 5},
    {"Default_Partition_W16_Cdf", 4, 11},
    {"Default_Partition_W32_Cdf", 4, 11},
    {"Default_Partition_W64_Cdf", 4, 11},
    {"Default_Partition_W128_Cdf", 4, 9},
    {"Default_Tx_8x8_Cdf", 3, 3},
    {"Default_Tx_16x16_Cdf", 3, 4},
    {"Default_Tx_32x32_Cdf", 3, 4},
    {"Default_Tx_64x64_Cdf", 3, 4},
    {"Default_Txfm_Split_Cdf", 21, 3},
    {"Default_Filter_Intra_Mode_Cdf", 1, 6},
    {"Default_Filter_Intra_Cdf", 22, 3},
    {"Default_Segment_Id_Cdf", 3, 9},
    {"Default_Segment_Id_Predicted_Cdf", 3, 3},
    {"Default_New_Mv_Cdf", 6, 3},
    {"Default_Zero_Mv_Cdf", 2, 3},
    {"Default_Ref_Mv_Cdf", 6, 3},
    {"Default_Drl_Mode_Cdf", 3, 3},
    {"Default_Is_Inter_Cdf", 4, 3},
    {"Default_Comp_Mode_Cdf", 5, 3},
    {"Default_Skip_Mode_Cdf", 3, 3},
    {"Default_Skip_Cdf", 3, 3},
    {"Default_Comp_Ref_Cdf", 9, 3},
    {"Default_Comp_Bwd_Ref_Cdf", 6, 3},
    {"Default_Single_Ref_Cdf", 18, 3},
    {"Default_Compound_Mode_Cdf", 8, 9},
    {"Default_Interp_Filter_Cdf", 16, 4},
    {"Default_Motion_Mode_Cdf", 22, 4},
    MV_CDFS,
    MV_CDFS,
    {"Default_Palette_Y_Size_Cdf", 7, 8},
    {"Default_Palette_Uv_Size_Cdf", 7, 8},
    {"Default_Palette_Size_2_Y_Color_Cdf", 5, 3},
    {"Default_Palette_Size_3_Y_Color_Cdf", 5, 4},
    {"Default_Palette_Size_4_Y_Color_Cdf", 5, 5},
    {"Default_Palette_Size_5_Y_Color_Cdf", 5, 6},
    {"Default_Palette_Size_6_Y_Color_Cdf", 5, 7},
    {"Default_Palette_Size_7_Y_Color_Cdf", 5, 8},
    {"Default_Palette_Size_8_Y_Color_Cdf", 5, 9},
    {"Default_Palette_Size_2_Uv_Color_Cdf", 5, 3},
    {"Default_Palette_Size_3_Uv_Color_Cdf", 5, 4},
    {"Default_Palette_Size_4_Uv_Color_Cdf", 5, 5},
    {"Default_Palette_Size_5_Uv_Color_Cdf", 5, 6},
    {"Default_Palette_Size_6_Uv_Color_Cdf", 5, 7},
    {"Default_Palette_Size_7_Uv_Color_Cdf", 5, 8},
    {"Default_Palette_Size_8_Uv_Color_Cdf", 5, 9},
    {"Default_Palette_Y_Mode_Cdf", 21, 3},
    {"Default_Palette_Uv_Mode_Cdf", 2, 3},
    {"Default_Delta_Q_Cdf", 1, 5},
    {"Default_Delta_Lf_Cdf", 1, 5},
    {"Default_Delta_Lf_Cdf", 1, 5},
    {"Default_Delta_Lf_Cdf", 1, 5},
    {"Default_Delta_Lf_Cdf", 1, 5},
    {"Default_Delta_Lf_Cdf", 1, 5},
    {"Default_Intra_Tx_Type_Set1_Cdf", 26, 8},
    {"Default_Intra_Tx_Type_Set2_Cdf", 39, 6},
    {"Default_Inter_Tx_Type_Set1_Cdf", 2, 17},
    {"Default_Inter_Tx_Type_Set2_Cdf", 1, 13},
    {"Default_Inter_Tx_Type_Set3_Cdf", 4, 3},
    {"Default_Compound_Idx_Cdf", 6, 3},
    {"Default_Comp_Group_Idx_Cdf", 6, 3},
    {"Default_Compound_Type_Cdf", 22, 3},
    {"Default_Inter_Intra_Cdf", 3, 3},
    {"Default_Inter_Intra_Mode_Cdf", 3, 5},
    {"Default_Wedge_Index_Cdf", 22, 17},
    {"Default_Wedge_Inter_Intra_Cdf", 22, 3},
    {"Default_Use_Obmc_Cdf", 22, 3},
    {"Default_Comp_Ref_Type_Cdf", 5, 3},
    {"Default_Uni_Comp_Ref_Cdf", 9, 3},
    {"Default_Cfl_Sign_Cdf", 1, 9},
    {"Default_Cfl_Alpha_Cdf", 6, 17},
    {"Default_Use_Wiener_Cdf", 1, 3},
    {"Default_Use_Sgrproj_Cdf", 1, 3},
    {"Default_Restoration_Type_Cdf", 1, 4},
};

static const Cdf coef_cdfs[] = {
    {"Default_Txb_Skip_Cdf", 65, 3},       {"Default_Eob_Pt_16_Cdf", 4, 6},
    {"Default_Eob_Pt_32_Cdf", 4, 7},       {"Default_Eob_Pt_64_Cdf", 4, 8},
    {"Default_Eob_Pt_128_Cdf", 4, 9},      {"Default_Eob_Pt_256_Cdf", 4, 10},
    {"Default_Eob_Pt_512_Cdf", 2, 11},     {"Default_Eob_Pt_1024_Cdf", 2, 12},
    {"Default_Eob_Extra_Cdf", 90, 3},      {"Default_Dc_Sign_Cdf", 6, 3},
    {"Default_Coeff_Base_Eob_Cdf", 40, 4}, {"Default_Coeff_Base_Cdf", 420, 5},
    {"Default_Coeff_Br_Cdf", 210, 5},
};

static Str process, tables;
static Buf out;

/**
 * Find a table and return its numbers, of which there have to be count.
 * @param text (Str)
 * @param name (const char*)
 * @param count (int)
 * @return (i64*)
 */
static i64* numbers(Str text, const char* name, int count) {
    Buf body     = {0};
    ptrdiff_t at = -1;

    for (size_t from = 0; at < 0; from++) {
        const ptrdiff_t i = gen_find_from(text, str_c(name), from);
        if (i < 0)
            panic("no table %s", name);
        from              = (size_t)i;
        const Str rest    = str_sub(text, from + strlen(name), text.n);
        const ptrdiff_t e = str_find_ch(rest, '=');
        const Str dims    = str_trim(str_sub(rest, 0, e < 0 ? 0 : (size_t)e));
        if (dims.n && dims.p[0] == '[' && str_find_ch(dims, '\n') < 0 && dims.p[dims.n - 1] == ']')
            at = i + (ptrdiff_t)strlen(name) + e;
    }
    Str t      = gen_after(text, "{", (size_t)at);
    size_t end = 0;
    for (int depth = 1; depth; end++)
        depth += t.p[end] == '{' ? 1 : t.p[end] == '}' ? -1 : 0;
    t.n = end;
    for (ptrdiff_t i; (i = str_find(t, S("/*"))) >= 0;) {
        buf_puts(&body, str_sub(t, 0, (size_t)i));
        t = gen_after(t, "*/", (size_t)i + 2);
    }
    for (size_t i = 0; i < t.n; i++)
        if (!(t.p[i] == ' ' && i && t.p[i - 1] == '-'))
            buf_putc(&body, t.p[i]);
    i64* v  = xcalloc((size_t)count + 1, sizeof *v);
    int n   = 0;
    Split s = gen_split(buf_str(&body));
    for (Str item; n <= count && gen_next(&s, ',', &item);) {
        i64 factor[2] = {0, 1};
        if (gen_find_ints(item, true, 2, factor))
            v[n++] = factor[0] * factor[1];
    }
    if (n != count)
        panic("%s: %d numbers, expected %d", name, n, count);
    return v;
}

/**
 * Write a table as it stands in the specification.
 * @param text (Str)
 * @param name (const char*)
 * @param as (const char*) type, name and dimension in C
 * @param count (int)
 * @return (void)
 */
static void table(Str text, const char* name, const char* as, int count) {
    const i64* v = numbers(text, name, count);
    buf_printf(&out, "const %s = {\n", as);
    gen_put_ints(&out, v, count, 24, true);
    buf_puts(&out, S("};\n"));
}

/**
 * Write one set of the distributions of a list, as 32768 minus the value, counters 0.
 * @param list (const Cdf*)
 * @param n (size_t)
 * @param set (int)
 * @param sets (int) in each table
 * @return (void)
 */
static void put_cdfs(const Cdf* list, size_t n, int set, int sets) {
    for (size_t i = 0; i < n; i++) {
        const int size = list[i].count * list[i].len;
        i64* v         = numbers(tables, list[i].name, size * sets) + (size_t)(set * size);
        for (int k = 0; k < size; k++)
            if ((k + 1) % list[i].len)
                v[k] = 32768 - v[k];
            else if (v[k] || v[k - 1])
                panic("%s: not of arrays of %d", list[i].name, list[i].len);
        gen_put_ints(&out, v, size, 24, true);
    }
}

/**
 * Write how long the arrays of a list are.
 * @param list (const Cdf*)
 * @param n (size_t)
 * @return (void)
 */
static void put_runs(const Cdf* list, size_t n) {
    for (size_t i = 0; i < n; i++)
        buf_printf(&out, "{%d, %d},%s", list[i].count, list[i].len, (i + 1) % 8 ? " " : "\n");
}

/**
 * Write the quantizer matrices of 32x32 and 32x16; check that all others follow from them.
 * @return (void)
 */
static void put_matrices(void) {
    static const int sizes[][3] = {{4, 4, 0},     {8, 8, 16},    {16, 16, 80},  {4, 8, 1360},
                                   {8, 4, 1392},  {8, 16, 1424}, {16, 8, 1552}, {16, 32, 1680},
                                   {4, 16, 2704}, {16, 4, 2768}, {8, 32, 2832}, {32, 8, 3088}};
    const i64* v                = numbers(tables, "Quantizer_Matrix", QM_LEVELS * 2 * QM_ALL);
    buf_puts(&out, S("const u8 av1_qm[15 * 2 * 1536] = {\n"));
    for (int set = 0; set < QM_LEVELS * 2; set++) {
        const i64 *all = v + (ptrdiff_t)set * QM_ALL, *square = all + 336, *wide = all + 2192;
        for (size_t s = 0; s < ARRAY_LEN(sizes); s++) {
            const int w = sizes[s][0], h = sizes[s][1], l = MAX(w, h), k = MIN(w, h);
            const int rl = 32 / l, rk = (w == h ? 32 : 16) / k;
            for (int i = 0; i < w * h; i++) {
                const int x = i % w, y = i / w, a = w < h ? y : x, b = w < h ? x : y;
                const int at = (rk * b + (rk + 1) / 2 - 1) * 32 + rl * a + (rl + 1) / 2 - 1;
                if (all[sizes[s][2] + i] != (w == h ? square : wide)[at])
                    panic("quantizer matrix %d of %dx%d does not follow", set, w, h);
            }
        }
        gen_put_ints(&out, square, 1024, 32, true);
        gen_put_ints(&out, wide, 512, 32, true);
    }
    buf_puts(&out, S("};\n"));
}

/**
 * Generate src/image/av1_tables.c.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const int scans[][2] = {{4, 4},  {4, 8},   {8, 4},   {8, 8},   {8, 16},
                                   {16, 8}, {16, 16}, {16, 32}, {32, 16}, {32, 32},
                                   {4, 16}, {16, 4},  {8, 32},  {32, 8}};
    if (argc != 4) {
        fprintf(stderr, "usage: gen_av1_tables 08.decoding.process.md 10.additional.tables.md "
                        "OUT.c\n");
        return 2;
    }
    process = gen_read(argv[1]);
    tables  = gen_read(argv[2]);
    buf_puts(&out, S("/* Generated by tools/gen_av1_tables.c from the AV1 specification. Do not "
                     "edit. Tables of several dimensions are flat. */\n#include \"av1.h\"\n"
                     "const u16 av1_cdf_init[] = {\n"));
    put_cdfs(cdfs, ARRAY_LEN(cdfs), 0, 1);
    buf_puts(&out, S("};\nconst u16 av1_coef_cdf_init[] = {\n"));
    for (int set = 0; set < 4; set++)
        put_cdfs(coef_cdfs, ARRAY_LEN(coef_cdfs), set, 4);
    buf_puts(&out, S("};\n/* How many arrays of which length follow each other in Av1Cdfs. */\n"
                     "const u16 av1_cdf_runs[][2] = {\n"));
    put_runs(cdfs, ARRAY_LEN(cdfs));
    put_runs(coef_cdfs, ARRAY_LEN(coef_cdfs));
    buf_puts(&out, S("{0, 0}};\n"));
    for (size_t i = 0; i < ARRAY_LEN(scans); i++) {
        char name[40], as[60];
        const int w = scans[i][0], h = scans[i][1];
        snprintf(name, sizeof name, "Default_Scan_%dx%d", w, h);
        snprintf(as, sizeof as, "u16 av1_scan_%dx%d[%d]", w, h, w * h);
        table(tables, name, as, w * h);
    }
    table(tables, "Gaussian_Sequence", "i16 av1_gauss[2048]", 2048);
    table(tables, "Dr_Intra_Derivative", "u16 av1_dr[90]", 90);
    table(tables, "Intra_Filter_Taps", "i8 av1_intra_taps[5 * 8 * 7]", 280);
    table(process, "Dc_Qlookup", "u16 av1_dc_q[3 * 256]", 768);
    table(process, "Ac_Qlookup", "u16 av1_ac_q[3 * 256]", 768);
    table(process, "Subpel_Filters", "i16 av1_subpel[6 * 16 * 8]", 768);
    table(process, "Warped_Filters", "i8 av1_warp_taps[193 * 8]", 1544);
    table(process, "Upscale_Filter", "i16 av1_upscale[64 * 8]", 512);
    table(process, "Div_Lut", "u16 av1_div_lut[257]", 257);
    table(process, "Ii_Weights_1d", "u8 av1_ii_weights[128]", 128);
    put_matrices();
    gen_write(argv[3], buf_str(&out));
    return 0;
}
