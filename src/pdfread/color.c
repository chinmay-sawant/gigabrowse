#include "internal.h"

static const u32 cmyk_grid[81] = {
    0xFFFFFF, 0x8A8B8A, 0x1A1919, 0xFFF799, 0x8A8755, 0x14170A, 0xFFF101, 0x888318, 0x141300,
    0xE893B5, 0x815267, 0x17080E, 0xEB8F73, 0x805041, 0x110600, 0xEB8B2D, 0x7F4D1B, 0x110300,
    0xD8127E, 0x780245, 0x1C0000, 0xD91F53, 0x740E2C, 0x180000, 0xD8232A, 0x741719, 0x190000,
    0x71C8E6, 0x3F7183, 0x050E14, 0x7CC192, 0x436E54, 0x000E06, 0x84BF41, 0x456B27, 0x000C00,
    0x7F78AB, 0x4A4562, 0x090211, 0x857871, 0x4A4541, 0x020000, 0x85753A, 0x484321, 0x040200,
    0x812C7C, 0x420D3F, 0x17000C, 0x812D54, 0x421429, 0x130002, 0x803032, 0x401516, 0x130000,
    0x00A3DA, 0x005E7C, 0x000712, 0x009E8E, 0x005B51, 0x000A03, 0x009949, 0x005B2E, 0x000B00,
    0x0067A5, 0x00375B, 0x000213, 0x00656F, 0x00363B, 0x000506, 0x006441, 0x013622, 0x000600,
    0x292D78, 0x0D103C, 0x0A0011, 0x303053, 0x0F0E23, 0x010009, 0x2D3030, 0x111011, 0x000000};

/**
 * Turn four inks, 0 to 1, into a colour.
 * @param c (f32)
 * @param m (f32)
 * @param y (f32)
 * @param k (f32)
 * @return (Color)
 */
Color cmyk_color(f32 c, f32 m, f32 y, f32 k) {
    f32 v[4] = {c, m, y, k}, part[4];
    int lo[4];
    for (int i = 0; i < 4; i++) {
        f32 at  = CLAMP(v[i], 0, 1) * 2;
        lo[i]   = at >= 1 ? 1 : 0;
        part[i] = at - (f32)lo[i];
    }
    static const int step[4] = {27, 9, 3, 1};
    f32 o[3]                 = {0, 0, 0};
    int base                 = lo[0] * 27 + lo[1] * 9 + lo[2] * 3 + lo[3];
    for (int corner = 0; corner < 16; corner++) {
        f32 w  = 1;
        int at = base;
        for (int i = 0; i < 4; i++) {
            bool up = corner >> i & 1;
            w *= up ? part[i] : 1 - part[i];
            at += up ? step[i] : 0;
        }
        if (w <= 0)
            continue;
        o[0] += w * (f32)(cmyk_grid[at] >> 16);
        o[1] += w * (f32)(cmyk_grid[at] >> 8 & 255);
        o[2] += w * (f32)(cmyk_grid[at] & 255);
    }
    return (Color){o[0] / 255, o[1] / 255, o[2] / 255, 1};
}

/**
 * Make the device space of 1, 3 or 4 components.
 * @param n (int)
 * @return (ColorSpace*)
 */
ColorSpace* cs_device(int n) {
    ColorSpace* cs = xcalloc(1, sizeof *cs);
    cs->n          = n == 4 || n == 3 ? n : 1;
    cs->kind       = n == 4 ? CS_CMYK : n == 3 ? CS_RGB : CS_GRAY;
    return cs;
}

static ColorSpace* cs_at(PdfFile* d, Obj o, Obj resources, int depth);

/**
 * Read the table of an indexed space.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param resources (Obj)
 * @param depth (int)
 * @return (ColorSpace*)
 */
static ColorSpace* read_indexed(PdfFile* d, Obj o, Obj resources, int depth) {
    ColorSpace* cs = xcalloc(1, sizeof *cs);
    cs->kind       = CS_INDEXED;
    cs->n          = 1;
    cs->base       = cs_at(d, pdf_at(d, o, 1), resources, depth + 1);
    cs->hival      = CLAMP(obj_int(pdf_at(d, o, 2), 0), 0, 255);
    if (cs->base->kind == CS_INDEXED || cs->base->kind == CS_PATTERN) {
        cs_free(cs->base);
        cs->base = cs_device(3);
    }
    size_t want = (size_t)(cs->hival + 1) * (size_t)cs->base->n;
    cs->table   = xcalloc(want, 1);
    Obj t       = pdf_at(d, o, 3);
    Buf b       = {0};
    if (t.kind == PO_STREAM)
        pdf_decode(d, t, &b);
    else
        buf_puts(&b, obj_str(t));
    if (b.n)
        memcpy(cs->table, b.p, MIN(b.n, want));
    buf_free(&b);
    return cs;
}

/**
 * Read a Separation or DeviceN space.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param resources (Obj)
 * @param depth (int)
 * @return (ColorSpace*)
 */
static ColorSpace* read_tint(PdfFile* d, Obj o, Obj resources, int depth) {
    ColorSpace* cs = xcalloc(1, sizeof *cs);
    Obj names      = pdf_at(d, o, 1);
    cs->kind       = CS_TINT;
    cs->n          = names.kind == PO_ARRAY ? (int)CLAMP(names.n, 1u, (u32)MAX_COMPONENTS) : 1;
    cs->none       = obj_is(names, "None");
    cs->base       = cs_at(d, pdf_at(d, o, 2), resources, depth + 1);
    cs->tint       = function_new(d, pdf_at(d, o, 3));
    return cs;
}

/**
 * Read a CalGray or CalRGB space, of n components.
 * @param d (PdfFile*)
 * @param dict (Obj)
 * @param n (int)
 * @return (ColorSpace*)
 */
static ColorSpace* read_calibrated(PdfFile* d, Obj dict, int n) {
    static const f32 white[3] = {0.9505f, 1, 1.089f}, one[3] = {1, 1, 1},
                     unit[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    ColorSpace* cs           = cs_device(n);
    cs->kind                 = CS_CAL;
    memcpy(cs->white, white, sizeof white);
    memcpy(cs->gamma, one, sizeof one);
    memcpy(cs->matrix, unit, sizeof unit);
    pdf_numbers(d, pdf_get(d, dict, "WhitePoint"), cs->white, 3);
    if (n == 3) {
        pdf_numbers(d, pdf_get(d, dict, "Gamma"), cs->gamma, 3);
        pdf_numbers(d, pdf_get(d, dict, "Matrix"), cs->matrix, 9);
    } else
        cs->gamma[0] = (f32)obj_num(pdf_get(d, dict, "Gamma"), 1);
    for (int i = 0; i < 3; i++)
        if (!(cs->white[i] > 0))
            cs->white[i] = white[i];
    return cs;
}

/**
 * Read a space given as an array.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param resources (Obj)
 * @param depth (int)
 * @return (ColorSpace*)
 */
static ColorSpace* read_array(PdfFile* d, Obj o, Obj resources, int depth) {
    Obj name = pdf_at(d, o, 0), dict = pdf_at(d, o, 1);
    if (obj_is(name, "ICCBased")) {
        int n = obj_int(pdf_get(d, dict, "N"), 0);
        if (n == 1 || n == 3 || n == 4)
            return cs_device(n);
        return cs_at(d, pdf_get(d, dict, "Alternate"), resources, depth + 1);
    }
    if (obj_is(name, "CalRGB") || obj_is(name, "CalGray"))
        return read_calibrated(d, dict, obj_is(name, "CalRGB") ? 3 : 1);
    if (obj_is(name, "Lab")) {
        ColorSpace* cs = cs_device(3);
        cs->kind       = CS_LAB;
        cs->white[0]   = 0.9505f;
        cs->white[1]   = 1;
        cs->white[2]   = 1.089f;
        cs->range[0] = cs->range[2] = -100;
        cs->range[1] = cs->range[3] = 100;
        pdf_numbers(d, pdf_get(d, dict, "WhitePoint"), cs->white, 3);
        pdf_numbers(d, pdf_get(d, dict, "Range"), cs->range, 4);
        return cs;
    }
    if (obj_is(name, "Indexed") || obj_is(name, "I"))
        return read_indexed(d, o, resources, depth);
    if (obj_is(name, "Separation") || obj_is(name, "DeviceN"))
        return read_tint(d, o, resources, depth);
    if (obj_is(name, "Pattern")) {
        ColorSpace* cs = xcalloc(1, sizeof *cs);
        cs->kind       = CS_PATTERN;
        cs->base       = o.n > 1 ? cs_at(d, dict, resources, depth + 1) : NULL;
        cs->n          = cs->base ? cs->base->n : 0;
        return cs;
    }
    return cs_at(d, name, resources, depth + 1);
}

/**
 * Read a colour space at a depth of nesting; what is unknown becomes gray.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param resources (Obj)
 * @param depth (int)
 * @return (ColorSpace*)
 */
static ColorSpace* cs_at(PdfFile* d, Obj o, Obj resources, int depth) {
    o = pdf_resolve(d, o);
    if (depth > 8)
        return cs_device(1);
    if (o.kind == PO_ARRAY)
        return read_array(d, o, resources, depth);
    if (o.kind != PO_NAME)
        return cs_device(1);
    if (obj_is(o, "DeviceRGB") || obj_is(o, "RGB") || obj_is(o, "CalRGB"))
        return cs_device(3);
    if (obj_is(o, "DeviceCMYK") || obj_is(o, "CMYK"))
        return cs_device(4);
    if (obj_is(o, "DeviceGray") || obj_is(o, "G") || obj_is(o, "CalGray"))
        return cs_device(1);
    if (obj_is(o, "Pattern")) {
        ColorSpace* cs = xcalloc(1, sizeof *cs);
        cs->kind       = CS_PATTERN;
        return cs;
    }
    char z[256];
    snprintf(z, sizeof z, STR_FMT, STR_ARG(str_sub(obj_str(o), 0, 200)));
    Obj named = pdf_get(d, pdf_get(d, resources, "ColorSpace"), z);
    return named.kind == PO_NULL ? cs_device(1) : cs_at(d, named, resources, depth + 1);
}

/**
 * Read a colour space, by its name in the resources or as an object; never NULL.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param resources (Obj)
 * @return (ColorSpace*)
 */
ColorSpace* cs_new(PdfFile* d, Obj o, Obj resources) { return cs_at(d, o, resources, 0); }

/**
 * Free a colour space; NULL is allowed.
 * @param cs (ColorSpace*)
 * @return (void)
 */
void cs_free(ColorSpace* cs) {
    if (!cs)
        return;
    cs_free(cs->base);
    function_free(cs->tint);
    free(cs->table);
    free(cs);
}

/**
 * Store the colour that a space starts with.
 * @param cs (const ColorSpace*)
 * @param c (f32*)
 * @return (void)
 */
void cs_initial(const ColorSpace* cs, f32* c) {
    for (int i = 0; i < MAX_COMPONENTS; i++)
        c[i] = cs->kind == CS_TINT ? 1 : 0;
    if (cs->kind == CS_CMYK)
        c[3] = 1;
}

/**
 * Encode a linear component for sRGB.
 * @param v (f32)
 * @return (f32)
 */
static f32 gamma_encode(f32 v) {
    v = CLAMP(v, 0, 1);
    return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f;
}

/**
 * Undo the cube root of CIELAB.
 * @param t (f32)
 * @return (f32)
 */
static f32 lab_cube(f32 t) { return t >= 6 / 29.f ? t * t * t : 108 / 841.f * (t - 4 / 29.f); }

/**
 * Turn CIE XYZ, relative to the white of sRGB, into sRGB.
 * @param x (f32)
 * @param y (f32)
 * @param z (f32)
 * @return (Color)
 */
static Color xyz_color(f32 x, f32 y, f32 z) {
    return (Color){gamma_encode(3.2406f * x - 1.5372f * y - 0.4986f * z),
                   gamma_encode(-0.9689f * x + 1.8758f * y + 0.0415f * z),
                   gamma_encode(0.0557f * x - 0.204f * y + 1.057f * z), 1};
}

/**
 * Turn the components of a CalGray or CalRGB space into sRGB.
 * @param cs (const ColorSpace*)
 * @param c (const f32*)
 * @return (Color)
 */
static Color calibrated_color(const ColorSpace* cs, const f32* c) {
    f32 v[3];
    for (int i = 0; i < cs->n; i++)
        v[i] = powf(CLAMP(c[i], 0, 1), cs->gamma[i]);
    if (cs->n == 1) {
        f32 g = gamma_encode(v[0]);
        return (Color){g, g, g, 1};
    }
    const f32* m = cs->matrix;
    f32 xyz[3];
    for (int i = 0; i < 3; i++)
        xyz[i] = (v[0] * m[i] + v[1] * m[3 + i] + v[2] * m[6 + i]) / cs->white[i];
    return xyz_color(xyz[0] * 0.9505f, xyz[1], xyz[2] * 1.089f);
}

/**
 * Turn CIELAB into sRGB, the white of the space becoming that of the screen.
 * @param cs (const ColorSpace*)
 * @param c (const f32*)
 * @return (Color)
 */
static Color lab_color(const ColorSpace* cs, const f32* c) {
    f32 a = CLAMP(c[1], cs->range[0], cs->range[1]), b = CLAMP(c[2], cs->range[2], cs->range[3]),
        l = (CLAMP(c[0], 0, 100) + 16) / 116;
    f32 x = 0.9505f * lab_cube(l + a / 500), y = lab_cube(l), z = 1.089f * lab_cube(l - b / 200);
    return xyz_color(x, y, z);
}

/**
 * Turn the components of a colour into sRGB.
 * @param cs (const ColorSpace*)
 * @param c (const f32*)
 * @return (Color)
 */
Color cs_color(const ColorSpace* cs, const f32* c) {
    f32 t[MAX_COMPONENTS];
    switch (cs->kind) {
    case CS_GRAY:
        t[0] = CLAMP(c[0], 0, 1);
        return (Color){t[0], t[0], t[0], 1};
    case CS_RGB:
        return (Color){CLAMP(c[0], 0, 1), CLAMP(c[1], 0, 1), CLAMP(c[2], 0, 1), 1};
    case CS_CMYK:
        return cmyk_color(c[0], c[1], c[2], c[3]);
    case CS_LAB:
        return lab_color(cs, c);
    case CS_INDEXED: {
        int i = place_at(c[0], cs->hival), n = cs->base->n;
        f32 r[2 * MAX_COMPONENTS];
        cs_decode_default(cs->base, 8, r);
        for (int k = 0; k < n; k++)
            t[k] = r[2 * k] + (f32)cs->table[i * n + k] / 255 * (r[2 * k + 1] - r[2 * k]);
        return cs_color(cs->base, t);
    }
    case CS_TINT:
        if (!cs->tint) {
            t[0] = 1 - CLAMP(c[0], 0, 1);
            return (Color){t[0], t[0], t[0], 1};
        }
        function_eval(cs->tint, c, cs->n, t, MAX(cs->base->n, 1));
        return cs_color(cs->base, t);
    case CS_CAL:
        return calibrated_color(cs, c);
    case CS_PATTERN:
        break;
    }
    return (Color){0, 0, 0, 1};
}

/**
 * Store the lowest and highest value of each component of pictures in this space.
 * @param cs (const ColorSpace*)
 * @param bits (int)
 * @param r (f32*)
 * @return (void)
 */
void cs_decode_default(const ColorSpace* cs, int bits, f32* r) {
    for (int i = 0; i < cs->n; i++) {
        r[2 * i]     = 0;
        r[2 * i + 1] = cs->kind == CS_INDEXED ? (f32)((1 << MIN(bits, 16)) - 1) : 1;
    }
    if (cs->kind == CS_LAB) {
        r[1] = 100;
        memcpy(r + 2, cs->range, sizeof cs->range);
    }
}
