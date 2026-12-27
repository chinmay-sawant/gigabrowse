#include "css_int.h"
#include <math.h>
#include <stdio.h>

static const struct {
    const char* name;
    u32 rgb;
} named[] = {
    {"aliceblue", 0xF0F8FF},
    {"antiquewhite", 0xFAEBD7},
    {"aqua", 0x00FFFF},
    {"aquamarine", 0x7FFFD4},
    {"azure", 0xF0FFFF},
    {"beige", 0xF5F5DC},
    {"bisque", 0xFFE4C4},
    {"black", 0x000000},
    {"blanchedalmond", 0xFFEBCD},
    {"blue", 0x0000FF},
    {"blueviolet", 0x8A2BE2},
    {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887},
    {"cadetblue", 0x5F9EA0},
    {"chartreuse", 0x7FFF00},
    {"chocolate", 0xD2691E},
    {"coral", 0xFF7F50},
    {"cornflowerblue", 0x6495ED},
    {"cornsilk", 0xFFF8DC},
    {"crimson", 0xDC143C},
    {"cyan", 0x00FFFF},
    {"darkblue", 0x00008B},
    {"darkcyan", 0x008B8B},
    {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9},
    {"darkgreen", 0x006400},
    {"darkgrey", 0xA9A9A9},
    {"darkkhaki", 0xBDB76B},
    {"darkmagenta", 0x8B008B},
    {"darkolivegreen", 0x556B2F},
    {"darkorange", 0xFF8C00},
    {"darkorchid", 0x9932CC},
    {"darkred", 0x8B0000},
    {"darksalmon", 0xE9967A},
    {"darkseagreen", 0x8FBC8F},
    {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F},
    {"darkslategrey", 0x2F4F4F},
    {"darkturquoise", 0x00CED1},
    {"darkviolet", 0x9400D3},
    {"deeppink", 0xFF1493},
    {"deepskyblue", 0x00BFFF},
    {"dimgray", 0x696969},
    {"dimgrey", 0x696969},
    {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222},
    {"floralwhite", 0xFFFAF0},
    {"forestgreen", 0x228B22},
    {"fuchsia", 0xFF00FF},
    {"gainsboro", 0xDCDCDC},
    {"ghostwhite", 0xF8F8FF},
    {"gold", 0xFFD700},
    {"goldenrod", 0xDAA520},
    {"gray", 0x808080},
    {"green", 0x008000},
    {"greenyellow", 0xADFF2F},
    {"grey", 0x808080},
    {"honeydew", 0xF0FFF0},
    {"hotpink", 0xFF69B4},
    {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082},
    {"ivory", 0xFFFFF0},
    {"khaki", 0xF0E68C},
    {"lavender", 0xE6E6FA},
    {"lavenderblush", 0xFFF0F5},
    {"lawngreen", 0x7CFC00},
    {"lemonchiffon", 0xFFFACD},
    {"lightblue", 0xADD8E6},
    {"lightcoral", 0xF08080},
    {"lightcyan", 0xE0FFFF},
    {"lightgoldenrodyellow", 0xFAFAD2},
    {"lightgray", 0xD3D3D3},
    {"lightgreen", 0x90EE90},
    {"lightgrey", 0xD3D3D3},
    {"lightpink", 0xFFB6C1},
    {"lightsalmon", 0xFFA07A},
    {"lightseagreen", 0x20B2AA},
    {"lightskyblue", 0x87CEFA},
    {"lightslategray", 0x778899},
    {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xB0C4DE},
    {"lightyellow", 0xFFFFE0},
    {"lime", 0x00FF00},
    {"limegreen", 0x32CD32},
    {"linen", 0xFAF0E6},
    {"magenta", 0xFF00FF},
    {"maroon", 0x800000},
    {"mediumaquamarine", 0x66CDAA},
    {"mediumblue", 0x0000CD},
    {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB},
    {"mediumseagreen", 0x3CB371},
    {"mediumslateblue", 0x7B68EE},
    {"mediumspringgreen", 0x00FA9A},
    {"mediumturquoise", 0x48D1CC},
    {"mediumvioletred", 0xC71585},
    {"midnightblue", 0x191970},
    {"mintcream", 0xF5FFFA},
    {"mistyrose", 0xFFE4E1},
    {"moccasin", 0xFFE4B5},
    {"navajowhite", 0xFFDEAD},
    {"navy", 0x000080},
    {"oldlace", 0xFDF5E6},
    {"olive", 0x808000},
    {"olivedrab", 0x6B8E23},
    {"orange", 0xFFA500},
    {"orangered", 0xFF4500},
    {"orchid", 0xDA70D6},
    {"palegoldenrod", 0xEEE8AA},
    {"palegreen", 0x98FB98},
    {"paleturquoise", 0xAFEEEE},
    {"palevioletred", 0xDB7093},
    {"papayawhip", 0xFFEFD5},
    {"peachpuff", 0xFFDAB9},
    {"peru", 0xCD853F},
    {"pink", 0xFFC0CB},
    {"plum", 0xDDA0DD},
    {"powderblue", 0xB0E0E6},
    {"purple", 0x800080},
    {"rebeccapurple", 0x663399},
    {"red", 0xFF0000},
    {"rosybrown", 0xBC8F8F},
    {"royalblue", 0x4169E1},
    {"saddlebrown", 0x8B4513},
    {"salmon", 0xFA8072},
    {"sandybrown", 0xF4A460},
    {"seagreen", 0x2E8B57},
    {"seashell", 0xFFF5EE},
    {"sienna", 0xA0522D},
    {"silver", 0xC0C0C0},
    {"skyblue", 0x87CEEB},
    {"slateblue", 0x6A5ACD},
    {"slategray", 0x708090},
    {"slategrey", 0x708090},
    {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F},
    {"steelblue", 0x4682B4},
    {"tan", 0xD2B48C},
    {"teal", 0x008080},
    {"thistle", 0xD8BFD8},
    {"tomato", 0xFF6347},
    {"turquoise", 0x40E0D0},
    {"violet", 0xEE82EE},
    {"wheat", 0xF5DEB3},
    {"white", 0xFFFFFF},
    {"whitesmoke", 0xF5F5F5},
    {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
};

static const struct {
    u16 kw;
    u32 light, dark;
} sys[] = {
    {KW_canvas, 0xFFFFFFFF, 0x121212FF},
    {KW_canvastext, 0x000000FF, 0xFFFFFFFF},
    {KW_linktext, 0x0000EEFF, 0x9E9EFFFF},
    {KW_visitedtext, 0x551A8BFF, 0xD0ADF0FF},
    {KW_activetext, 0xFF0000FF, 0xFF9E9EFF},
    {KW_buttonface, 0xEFEFEFFF, 0x6B6B6BFF},
    {KW_buttontext, 0x000000FF, 0xFFFFFFFF},
    {KW_buttonborder, 0x000000FF, 0xFFFFFFFF},
    {KW_field, 0xFFFFFFFF, 0x3B3B3BFF},
    {KW_fieldtext, 0x000000FF, 0xFFFFFFFF},
    {KW_highlight, 0xB5D5FFFF, 0x3F638BFF},
    {KW_highlighttext, 0x000000FF, 0xFFFFFFFF},
    {KW_selecteditem, 0x0067DAFF, 0x0067DAFF},
    {KW_selecteditemtext, 0xFFFFFFFF, 0xFFFFFFFF},
    {KW_mark, 0xFFFF00FF, 0xFFFF00FF},
    {KW_marktext, 0x000000FF, 0x000000FF},
    {KW_graytext, 0x808080FF, 0x808080FF},
    {KW_accentcolor, 0x0075FFFF, 0x99C8FFFF},
    {KW_accentcolortext, 0xFFFFFFFF, 0x000000FF},
    {KW_activeborder, 0x000000FF, 0xFFFFFFFF},
    {KW_activecaption, 0xFFFFFFFF, 0x121212FF},
    {KW_appworkspace, 0xFFFFFFFF, 0x121212FF},
    {KW_background, 0xFFFFFFFF, 0x121212FF},
    {KW_buttonhighlight, 0xEFEFEFFF, 0x6B6B6BFF},
    {KW_buttonshadow, 0xEFEFEFFF, 0x6B6B6BFF},
    {KW_captiontext, 0x000000FF, 0xFFFFFFFF},
    {KW_inactiveborder, 0x000000FF, 0xFFFFFFFF},
    {KW_inactivecaption, 0xFFFFFFFF, 0x121212FF},
    {KW_inactivecaptiontext, 0x808080FF, 0x808080FF},
    {KW_infobackground, 0xFFFFFFFF, 0x121212FF},
    {KW_infotext, 0x000000FF, 0xFFFFFFFF},
    {KW_menu, 0xFFFFFFFF, 0x121212FF},
    {KW_menutext, 0x000000FF, 0xFFFFFFFF},
    {KW_scrollbar, 0xFFFFFFFF, 0x121212FF},
    {KW_threeddarkshadow, 0x000000FF, 0xFFFFFFFF},
    {KW_threedface, 0xEFEFEFFF, 0x6B6B6BFF},
    {KW_threedhighlight, 0x000000FF, 0xFFFFFFFF},
    {KW_threedlightshadow, 0x000000FF, 0xFFFFFFFF},
    {KW_threedshadow, 0x000000FF, 0xFFFFFFFF},
    {KW_window, 0xFFFFFFFF, 0x121212FF},
    {KW_windowframe, 0x000000FF, 0xFFFFFFFF},
    {KW_windowtext, 0x000000FF, 0xFFFFFFFF},
    {KW__webkit_link, 0x0000EEFF, 0x9E9EFFFF},
    {KW__webkit_activelink, 0xFF0000FF, 0xFF9E9EFF},
    {KW__webkit_focus_ring_color, 0x005FCCFF, 0x99C8FFFF},
    {KW__internal_field_border, 0x767676FF, 0x858585FF},
};

/**
 * Make a legacy sRGB colour from 0xRRGGBBAA.
 * @param v (u32)
 * @return (ColorAbs)
 */
static ColorAbs hexa(u32 v) {
    return (ColorAbs){.space = CS_SRGB_LEGACY,
                      .c     = {(v >> 24) / 255.0, (v >> 16 & 255) / 255.0, (v >> 8 & 255) / 255.0},
                      .a     = (v & 255) / 255.0};
}

/**
 * Look up a named colour, ignoring case; `*rgb` is 0xRRGGBB. False when unknown.
 * @param s (Str)
 * @param rgb (u32*)
 * @return (bool)
 */
static bool named_find(Str s, u32* rgb) {
    int lo = 0, hi = (int)ARRAY_LEN(named) - 1;
    char t[24];
    if (s.n >= sizeof t)
        return false;
    for (size_t i = 0; i < s.n; i++)
        t[i] = (char)ch_lower((u8)s.p[i]);
    t[s.n] = 0;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(t, named[m].name);
        if (!c) {
            *rgb = named[m].rgb;
            return true;
        }
        if (c < 0)
            hi = m - 1;
        else
            lo = m + 1;
    }
    return false;
}

/**
 * Return the i-th named colour in alphabetical order; a NULL string past the end.
 * @param i (int)
 * @return (Str)
 */
Str color_name_at(int i) {
    return i < (int)ARRAY_LEN(named) ? str_c(named[i].name) : (Str){NULL, 0};
}

typedef f64 M3[9];

/**
 * Multiply a colour by a row-major 3x3 matrix in place.
 * @param m (const M3)
 * @param v (f64[3])
 * @return (void)
 */
static void mul(const M3 m, f64 v[3]) {
    f64 a = v[0], b = v[1], c = v[2];
    for (int i = 0; i < 3; i++)
        v[i] = m[i * 3] * a + m[i * 3 + 1] * b + m[i * 3 + 2] * c;
}

static const M3 srgb2xyz  = {506752. / 1228815, 87881. / 245763,  12673. / 70218,
                             87098. / 409605,   175762. / 245763, 12673. / 175545,
                             7918. / 409605,    87881. / 737289,  1001167. / 1053270};
static const M3 xyz2srgb  = {12831. / 3959,     -329. / 214,       -1974. / 3959,
                             -851781. / 878810, 1648619. / 878810, 36519. / 878810,
                             705. / 12673,      -2585. / 12673,    705. / 667};
static const M3 p32xyz    = {608311. / 1250200,
                             189793. / 714400,
                             198249. / 1000160,
                             35783. / 156275,
                             247089. / 357200,
                             198249. / 2500400,
                             0,
                             32229. / 714400,
                             5220557. / 5000800};
static const M3 xyz2p3    = {446124. / 178915, -333277. / 357830, -72051. / 178915,
                             -14852. / 17905,  63121. / 35810,    423. / 17905,
                             11844. / 330415,  -50337. / 660830,  316169. / 330415};
static const M3 a982xyz   = {573536. / 994567,  263643. / 1420810,  187206. / 994567,
                             591459. / 1989134, 6239551. / 9945670, 374412. / 4972835,
                             53769. / 1989134,  351524. / 4972835,  4929758. / 4972835};
static const M3 xyz2a98   = {1829569. / 896150, -506331. / 896150,  -308931. / 896150,
                             -851781. / 878810, 1648619. / 878810,  36519. / 878810,
                             16779. / 1248040,  -147721. / 1248040, 1266979. / 1248040};
static const M3 r20202xyz = {63426534. / 99577255,
                             20160776. / 139408157,
                             47086771. / 278816314,
                             26158966. / 99577255,
                             472592308. / 697040785,
                             8267143. / 139408157,
                             0,
                             19567812. / 697040785,
                             295819943. / 278816314};
static const M3 xyz2r2020 = {30757411. / 17917100,  -6372589. / 17917100, -4539589. / 17917100,
                             -19765991. / 29648200, 47925759. / 29648200, 467509. / 29648200,
                             792561. / 44930125,    -1921689. / 44930125, 42328811. / 44930125};
static const M3 pro2xyz50 = {0.79776664490064230,
                             0.13518129740053308,
                             0.03134773412839220,
                             0.28807482881940130,
                             0.71183523424187300,
                             0.00008993693872564,
                             0,
                             0,
                             0.82510460251046020};
static const M3 xyz502pro = {1.34578688164715830,
                             -0.25557208737979464,
                             -0.05110186497554526,
                             -0.54463070512490190,
                             1.50824774284514680,
                             0.02052744743642139,
                             0,
                             0,
                             1.21196754563894520};
static const M3 d65to50   = {1.0479297925449969,    0.022946870601609652, -0.05019226628920524,
                             0.02962780877005599,   0.9904344267538799,   -0.017073799063418826,
                             -0.009243040646204504, 0.015055191490298152, 0.7518742814281371};
static const M3 d50to65   = {0.955473421488075,    -0.02309845494876471,  0.06325924320057072,
                             -0.0283697093338637,  1.0099953980813041,    0.021041441191917323,
                             0.012314014864481998, -0.020507649298898964, 1.330365926242124};
static const M3 xyz2lms   = {0.8190224379967030, 0.3619062600528904, -0.1288737815209879,
                             0.0329836539323885, 0.9292868615863434, 0.0361446663506424,
                             0.0481771893596242, 0.2642395317527308, 0.6335478284694309};
static const M3 lms2xyz   = {1.2268798758459243,  -0.5578149944602171, 0.2813910456659647,
                             -0.0405757452148008, 1.1122868032803170,  -0.0717110580655164,
                             -0.0763729366746601, -0.4214933324022432, 1.5869240198367816};
static const M3 lms2ok    = {0.2104542683093140, 0.7936177747023054,  -0.0040720430116193,
                             1.9779985324311684, -2.4285922420485799, 0.4505937096174110,
                             0.0259040424655478, 0.7827717124575296,  -0.8086757549230774};
static const M3 ok2lms    = {1, 0.3963377773761749,  0.2158037573099136,
                             1, -0.1055613458156586, -0.0638541728258133,
                             1, -0.0894841775298119, -1.2914855480194092};
static const f64 D50[3]   = {0.3457 / 0.3585, 1, (1 - 0.3457 - 0.3585) / 0.3585};

/**
 * Convert an sRGB channel to linear light; negative values mirror the curve.
 * @param v (f64)
 * @return (f64)
 */
static f64 srgb_lin(f64 v) {
    f64 a = fabs(v);
    return a <= 0.04045 ? v / 12.92 : copysign(pow((a + 0.055) / 1.055, 2.4), v);
}

/**
 * Encode a linear channel with the sRGB transfer function; negative values mirror it.
 * @param v (f64)
 * @return (f64)
 */
static f64 srgb_gam(f64 v) {
    f64 a = fabs(v);
    return a > 0.0031308 ? copysign(1.055 * pow(a, 1 / 2.4) - 0.055, v) : 12.92 * v;
}

/**
 * Raise the magnitude to a power, keeping the sign.
 * @param v (f64)
 * @param e (f64)
 * @return (f64)
 */
static f64 pow_s(f64 v, f64 e) { return copysign(pow(fabs(v), e), v); }

/**
 * Convert a ProPhoto RGB channel to linear light.
 * @param v (f64)
 * @return (f64)
 */
static f64 pro_lin(f64 v) { return fabs(v) <= 16.0 / 512 ? v / 16 : pow_s(v, 1.8); }

/**
 * Encode a linear channel with the ProPhoto RGB transfer function.
 * @param v (f64)
 * @return (f64)
 */
static f64 pro_gam(f64 v) { return fabs(v) >= 1.0 / 512 ? pow_s(v, 1 / 1.8) : 16 * v; }

/**
 * Convert a Rec. 2020 channel to linear light with the display gamma of 2.4.
 * @param v (f64)
 * @return (f64)
 */
static f64 r2_lin(f64 v) { return pow_s(v, 2.4); }

/**
 * Encode a linear channel as Rec. 2020 with the display gamma of 2.4.
 * @param v (f64)
 * @return (f64)
 */
static f64 r2_gam(f64 v) { return pow_s(v, 1 / 2.4); }

#define EACH(e)                                                                                    \
    for (int i = 0; i < 3; i++)                                                                    \
    v[i] = (e)

/**
 * Convert hue in degrees, saturation and lightness in percent to sRGB in place.
 * @param v (f64[3])
 * @return (void)
 */
static void hsl2rgb(f64 v[3]) {
    f64 h = fmod(v[0], 360), s = v[1] / 100, l = v[2] / 100, r[3];
    if (h < 0)
        h += 360;
    static const f64 o[3] = {0, 8, 4};
    for (int i = 0; i < 3; i++) {
        f64 k = fmod(o[i] + h / 30, 12), a = s * MIN(l, 1 - l);
        r[i] = l - a * MAX(-1, MIN(MIN(k - 3, 9 - k), 1));
    }
    memcpy(v, r, sizeof r);
}

/**
 * Convert hue in degrees, whiteness and blackness in percent to sRGB in place.
 * @param v (f64[3])
 * @return (void)
 */
static void hwb2rgb(f64 v[3]) {
    f64 w = v[1] / 100, k = v[2] / 100;
    if (w + k >= 1) {
        v[0] = v[1] = v[2] = w / (w + k);
        return;
    }
    f64 t[3] = {v[0], 100, 50};
    hsl2rgb(t);
    EACH(t[i] * (1 - w - k) + w);
}

/**
 * Return the HSL hue of an sRGB colour in degrees; 0 for greys.
 * @param v (const f64[3])
 * @return (f64)
 */
static f64 rgb_hue(const f64 v[3]) {
    f64 r = v[0], g = v[1], b = v[2], mx = MAX(MAX(r, g), b), d = mx - MIN(MIN(r, g), b);
    if (!(d > 1e-10))
        return 0;
    return 60 * (mx == r   ? (g - b) / d + (g < b ? 6 : 0)
                 : mx == g ? (b - r) / d + 2
                           : (r - g) / d + 4);
}

/**
 * Convert sRGB to HSL in place; colours out of gamut never give a negative saturation.
 * @param v (f64[3])
 * @return (void)
 */
static void rgb2hsl(f64 v[3]) {
    f64 mx = MAX(MAX(v[0], v[1]), v[2]), mn = MIN(MIN(v[0], v[1]), v[2]), h = rgb_hue(v), s = 0,
        l = (mn + mx) / 2;
    if (mx - mn > 1e-10)
        s = fabs(l) < 1e-12 || fabs(l - 1) < 1e-12 ? 0 : (mx - l) / MIN(l, 1 - l);
    if (s < 0) {
        h += 180;
        s = -s;
    }
    v[0] = h >= 360 ? h - 360 : h;
    v[1] = s * 100;
    v[2] = l * 100;
}

/**
 * Convert sRGB to HWB in place.
 * @param v (f64[3])
 * @return (void)
 */
static void rgb2hwb(f64 v[3]) {
    f64 w = MIN(MIN(v[0], v[1]), v[2]), k = 1 - MAX(MAX(v[0], v[1]), v[2]);
    v[0] = rgb_hue(v);
    v[1] = w * 100;
    v[2] = k * 100;
}

/**
 * Convert Lab-like rectangular channels to lightness, chroma and hue in place.
 * @param v (f64[3])
 * @return (void)
 */
static void polar(f64 v[3]) {
    f64 c = hypot(v[1], v[2]), h = atan2(v[2], v[1]) * 180 / M_PI;
    v[1] = c;
    v[2] = h < 0 ? h + 360 : h;
}

/**
 * Convert lightness, chroma and hue to Lab-like rectangular channels in place.
 * @param v (f64[3])
 * @return (void)
 */
static void rect(f64 v[3]) {
    f64 c = v[1], h = v[2] * M_PI / 180;
    v[1] = c * cos(h);
    v[2] = c * sin(h);
}

/**
 * Convert channels from a colour space to XYZ D65 in place (css-color-4 sample code).
 * @param sp (u8)
 * @param v (f64[3])
 * @return (void)
 */
static void to_xyz(u8 sp, f64 v[3]) {
    switch (sp) {
    case CS_HSL:
        hsl2rgb(v);
        goto srgb;
    case CS_HWB:
        hwb2rgb(v);
        goto srgb;
    case CS_SRGB_LEGACY:
    case CS_SRGB:
    srgb:
        EACH(srgb_lin(v[i]));
        mul(srgb2xyz, v);
        break;
    case CS_SRGB_LINEAR:
        mul(srgb2xyz, v);
        break;
    case CS_P3:
        EACH(srgb_lin(v[i]));
        mul(p32xyz, v);
        break;
    case CS_P3_LINEAR:
        mul(p32xyz, v);
        break;
    case CS_A98:
        EACH(pow_s(v[i], 563 / 256.0));
        mul(a982xyz, v);
        break;
    case CS_PROPHOTO:
        EACH(pro_lin(v[i]));
        mul(pro2xyz50, v);
        mul(d50to65, v);
        break;
    case CS_REC2020:
        EACH(r2_lin(v[i]));
        mul(r20202xyz, v);
        break;
    case CS_XYZ_D50:
        mul(d50to65, v);
        break;
    case CS_LCH:
        rect(v);
        __attribute__((fallthrough));
    case CS_LAB: {
        f64 fy = (v[0] + 16) / 116, fx = v[1] / 500 + fy, fz = fy - v[2] / 200, e = 216. / 24389,
            k = 24389. / 27;
        f64 x = pow(fx, 3) > e ? pow(fx, 3) : (116 * fx - 16) / k,
            y = v[0] > k * e ? pow(fy, 3) : v[0] / k,
            z = pow(fz, 3) > e ? pow(fz, 3) : (116 * fz - 16) / k;
        v[0]  = x * D50[0];
        v[1]  = y;
        v[2]  = z * D50[2];
        mul(d50to65, v);
        break;
    }
    case CS_OKLCH:
        rect(v);
        __attribute__((fallthrough));
    case CS_OKLAB:
        mul(ok2lms, v);
        EACH(v[i] * v[i] * v[i]);
        mul(lms2xyz, v);
        break;
    default:
        break;
    }
}

/**
 * Convert channels from XYZ D65 to a colour space in place (css-color-4 sample code).
 * @param sp (u8)
 * @param v (f64[3])
 * @return (void)
 */
static void from_xyz(u8 sp, f64 v[3]) {
    switch (sp) {
    case CS_HSL:
    case CS_HWB:
    case CS_SRGB_LEGACY:
    case CS_SRGB:
        mul(xyz2srgb, v);
        EACH(srgb_gam(v[i]));
        if (sp == CS_HSL)
            rgb2hsl(v);
        else if (sp == CS_HWB)
            rgb2hwb(v);
        break;
    case CS_SRGB_LINEAR:
        mul(xyz2srgb, v);
        break;
    case CS_P3:
        mul(xyz2p3, v);
        EACH(srgb_gam(v[i]));
        break;
    case CS_P3_LINEAR:
        mul(xyz2p3, v);
        break;
    case CS_A98:
        mul(xyz2a98, v);
        EACH(pow_s(v[i], 256 / 563.0));
        break;
    case CS_PROPHOTO:
        mul(d65to50, v);
        mul(xyz502pro, v);
        EACH(pro_gam(v[i]));
        break;
    case CS_REC2020:
        mul(xyz2r2020, v);
        EACH(r2_gam(v[i]));
        break;
    case CS_XYZ_D50:
        mul(d65to50, v);
        break;
    case CS_LAB:
    case CS_LCH: {
        mul(d65to50, v);
        f64 f[3], e = 216. / 24389, k = 24389. / 27;
        for (int i = 0; i < 3; i++) {
            f64 t = v[i] / D50[i];
            f[i]  = t > e ? cbrt(t) : (k * t + 16) / 116;
        }
        v[0] = 116 * f[1] - 16;
        v[1] = 500 * (f[0] - f[1]);
        v[2] = 200 * (f[1] - f[2]);
        if (sp == CS_LCH)
            polar(v);
        break;
    }
    case CS_OKLAB:
    case CS_OKLCH:
        mul(xyz2lms, v);
        EACH(cbrt(v[i]));
        mul(lms2ok, v);
        if (sp == CS_OKLCH)
            polar(v);
        break;
    default:
        break;
    }
}

/**
 * Return the index of a space's hue channel, or -1 for rectangular spaces.
 * @param sp (u8)
 * @return (int)
 */
static int hue_index(u8 sp) {
    return sp == CS_HSL || sp == CS_HWB ? 0 : sp == CS_LCH || sp == CS_OKLCH ? 2 : -1;
}

/**
 * Analogous channels, for carrying `none` across a conversion: R G B / L / chroma or saturation /
 * hue / a / b
 * @param sp (u8)
 * @param i (int)
 * @return (int)
 */
static int analog(u8 sp, int i) {
    switch (sp) {
    case CS_HSL:
        return i == 0 ? 6 : i == 1 ? 5 : 4;
    case CS_HWB:
        return i == 0 ? 6 : 10 + i;
    case CS_LAB:
    case CS_OKLAB:
        return i == 0 ? 4 : 6 + i;
    case CS_LCH:
    case CS_OKLCH:
        return i == 0 ? 4 : i == 1 ? 5 : 6;
    case CS_XYZ_D50:
    case CS_XYZ_D65:
        return 1 + i;
    default:
        return 1 + i;
    }
}

/**
 * Return the `none` bits of the channels that together express chroma; 0 when a space has none.
 * @param sp (u8)
 * @return (u8)
 */
static u8 chroma_pair(u8 sp) {
    return sp == CS_HSL                                                       ? 3
           : sp == CS_LAB || sp == CS_LCH || sp == CS_OKLAB || sp == CS_OKLCH ? 6
                                                                              : 0;
}

/**
 * No meaningful hue.
 * @param sp (u8)
 * @param v (const f64[3])
 * @return (bool)
 */
static bool achromatic(u8 sp, const f64 v[3]) {
    switch (sp) {
    case CS_HSL:
        return v[1] <= 0.001 + 1e-9;
    case CS_HWB:
        return v[1] + v[2] >= 99.999 - 1e-9;
    case CS_LCH:
        return v[1] <= 0.0015 + 1e-9;
    case CS_OKLCH:
        return v[1] <= 4e-6 + 1e-11;
    default:
        return false;
    }
}

/**
 * Convert a colour to a space, carrying missing channels over as css-color-4 says.
 * @param c (ColorAbs)
 * @param sp (u8)
 * @return (ColorAbs)
 */
ColorAbs color_convert(ColorAbs c, u8 sp) {
    if (c.space == sp)
        return c;
    ColorAbs r = {.space = sp, .a = c.a, .none = c.none & 8};
    for (int i = 0; i < 3; i++)
        r.c[i] = c.none & 1 << i ? 0 : c.c[i];
    bool gray = achromatic(c.space, r.c);
    if (gray) {
        if (c.space == CS_HWB)
            r.c[1] = r.c[1] / (r.c[1] + r.c[2]) * 100, r.c[2] = 100 - r.c[1];
        else
            r.c[1] = 0;
    }
    bool a_rgb = c.space == CS_SRGB_LEGACY || c.space == CS_SRGB || c.space == CS_HSL ||
                 c.space == CS_HWB,
         b_rgb = sp == CS_SRGB_LEGACY || sp == CS_SRGB || sp == CS_HSL || sp == CS_HWB;
    if (a_rgb && b_rgb) {
        if (c.space == CS_HSL)
            hsl2rgb(r.c);
        else if (c.space == CS_HWB)
            hwb2rgb(r.c);
        if (sp == CS_HSL)
            rgb2hsl(r.c);
        else if (sp == CS_HWB)
            rgb2hwb(r.c);
    } else if (c.space == CS_LAB && sp == CS_LCH)
        polar(r.c);
    else if (c.space == CS_LCH && sp == CS_LAB)
        rect(r.c);
    else if (c.space == CS_OKLAB && sp == CS_OKLCH)
        polar(r.c);
    else if (c.space == CS_OKLCH && sp == CS_OKLAB)
        rect(r.c);
    else {
        to_xyz(c.space, r.c);
        from_xyz(sp, r.c);
    }
    for (int i = 0; i < 3; i++)
        if (c.none & 1 << i)
            for (int j = 0; j < 3; j++)
                if (analog(sp, j) == analog(c.space, i))
                    r.none |= (u8)(1 << j);

    u8 from = chroma_pair(c.space), to = chroma_pair(sp);
    if (from && to && (c.none & from) == from)
        r.none |= to;
    bool polar_lc = c.space == CS_HSL
                        ? (c.none & 6) == 6
                        : (c.space == CS_LCH || c.space == CS_OKLCH) && (c.none & 3) == 3;
    if ((sp == CS_HWB && polar_lc) || (c.space == CS_HWB && sp == CS_HSL && (c.none & 6) == 6))
        r.none |= 6;
    if (c.space == CS_HWB && (sp == CS_LCH || sp == CS_OKLCH) && (c.none & 6) == 6)
        r.none |= 3;
    if ((c.none & 7) == 7)
        r.none |= 7;
    if (gray || achromatic(sp, r.c)) {
        int h = hue_index(sp);
        if (h >= 0) {
            r.none |= (u8)(1 << h);
            if (sp != CS_HWB)
                r.c[1] = 0;
        }
    }
    for (int j = 0; j < 3; j++)
        if (r.none & 1 << j)
            r.c[j] = 0;
    return r;
}

/**
 * A Color no longer knows what it was written as: what 8 bits cannot hold came from one of the
 * newer functions.
 * @param c (Color)
 * @return (ColorAbs)
 */
ColorAbs color_from_srgb(Color c) {
    ColorAbs r = {.space = CS_SRGB_LEGACY, .c = {c.r, c.g, c.b}, .a = c.a};
    for (int i = 0; i < 3; i++)
        if (!(r.c[i] >= 0 && r.c[i] <= 1) || fabs(r.c[i] * 255 - round(r.c[i] * 255)) > 1e-3)
            r.space = CS_SRGB;
    return r;
}

/**
 * Convert to sRGB floats for painting; only legacy colours are clamped and rounded to 8 bits.
 * @param c (ColorAbs)
 * @return (Color)
 */
Color color_to_srgb(ColorAbs c) {
    bool legacy = c.space <= CS_HWB;
    ColorAbs r  = color_convert(c, CS_SRGB);
    f64 a       = c.none & 8 ? 0 : c.a;
    for (int i = 0; i < 3; i++) {
        if (r.none & 1 << i)
            r.c[i] = 0;
        if (!isfinite(r.c[i]))
            r.c[i] = r.c[i] > 0 ? 1 : 0;
        if (legacy)
            r.c[i] = CLAMP(floor(r.c[i] * 255 + 0.5 + 1e-5), 0, 255) / 255;
        else if (fabs(r.c[i] - round(r.c[i])) < 1e-6)
            r.c[i] = round(r.c[i]);
    }
    return (Color){(f32)r.c[0], (f32)r.c[1], (f32)r.c[2], (f32)CLAMP(a, 0, 1)};
}

enum { HUE_SHORTER, HUE_LONGER, HUE_INCREASING, HUE_DECREASING };

/**
 * Interpolate premultiplied from `a` to `b` at `t` in space `sp`, the hue by HUE_*.
 * @param a (ColorAbs)
 * @param b (ColorAbs)
 * @param t (f64)
 * @param sp (u8)
 * @param hue (u8)
 * @return (ColorAbs)
 */
ColorAbs color_mix(ColorAbs a, ColorAbs b, f64 t, u8 sp, u8 hue) {
    a          = color_convert(a, sp);
    b          = color_convert(b, sp);
    ColorAbs r = {.space = sp};
    for (int i = 0; i < 3; i++) {
        bool na = a.none & 1 << i, nb = b.none & 1 << i;
        if (na && nb)
            r.none |= (u8)(1 << i);
        if (na)
            a.c[i] = nb ? 0 : b.c[i];
        else if (nb)
            b.c[i] = a.c[i];
    }
    if (a.none & b.none & 8)
        r.none |= 8;
    if (a.none & 8)
        a.a = b.none & 8 ? 0 : b.a;
    else if (b.none & 8)
        b.a = a.a;
    int h = hue_index(sp);
    if (h >= 0) {
        f64 x = fmod(a.c[h], 360), y = fmod(b.c[h], 360);
        if (x < 0)
            x += 360;
        if (y < 0)
            y += 360;
        f64 d = y - x;
        if (hue == HUE_SHORTER) {
            if (d > 180)
                x += 360;
            else if (d < -180)
                y += 360;
        } else if (hue == HUE_LONGER) {
            if (d > 0 && d < 180)
                x += 360;
            else if (d > -180 && d <= 0)
                y += 360;
        } else if (hue == HUE_INCREASING) {
            if (y < x)
                y += 360;
        } else if (x < y)
            x += 360;
        a.c[h] = x;
        b.c[h] = y;
    }
    r.a          = a.a * (1 - t) + b.a * t;
    bool noalpha = r.none & 8;
    for (int i = 0; i < 3; i++) {
        if (i == h || noalpha) {
            r.c[i] = a.c[i] * (1 - t) + b.c[i] * t;
            if (i == h) {
                r.c[i] = fmod(r.c[i], 360);
                if (r.c[i] < 0)
                    r.c[i] += 360;
            }
        } else
            r.c[i] = r.a == 0 ? 0 : (a.c[i] * a.a * (1 - t) + b.c[i] * b.a * t) / r.a;
        if (r.none & 1 << i)
            r.c[i] = 0;
    }
    return r;
}

static const struct {
    u16 kw;
    u8 space;
} spaces[] = {{KW_srgb, CS_SRGB},       {KW_srgb_linear, CS_SRGB_LINEAR},
              {KW_display_p3, CS_P3},   {KW_display_p3_linear, CS_P3_LINEAR},
              {KW_a98_rgb, CS_A98},     {KW_prophoto_rgb, CS_PROPHOTO},
              {KW_rec2020, CS_REC2020}, {KW_xyz, CS_XYZ_D65},
              {KW_xyz_d50, CS_XYZ_D50}, {KW_xyz_d65, CS_XYZ_D65},
              {KW_lab, CS_LAB},         {KW_oklab, CS_OKLAB},
              {KW_lch, CS_LCH},         {KW_oklch, CS_OKLCH},
              {KW_hsl, CS_HSL},         {KW_hwb, CS_HWB}};

enum { N_PREDEFINED = 10 };

/**
 * Return the keyword or function name of a colour space.
 * @param sp (u8)
 * @return (u16)
 */
static u16 space_kw(u8 sp) {
    if (sp == CS_XYZ_D65)
        return KW_xyz_d65;
    for (size_t i = 0; i < ARRAY_LEN(spaces); i++)
        if (spaces[i].space == sp)
            return spaces[i].kw;
    return KW_srgb;
}

/**
 * Parse a colour space and optional hue method after `in`; false when invalid.
 * @param p (PS*)
 * @param sp (u8*)
 * @param hue (u8*)
 * @return (bool)
 */
bool color_interp_space(PS* p, u8* sp, u8* hue) {
    const Tok* t = ps_peek(p);
    *hue         = HUE_SHORTER;
    if (!t || t->type != TK_IDENT)
        return false;
    size_t i = 0;
    while (i < ARRAY_LEN(spaces) && spaces[i].kw != t->kw)
        i++;
    if (i == ARRAY_LEN(spaces))
        return false;
    *sp = spaces[i].space;
    p->i++;
    t = ps_peek(p);
    if (hue_index(*sp) < 0 || !t || t->type != TK_IDENT || p->i + 1 >= p->n ||
        p->t[p->i + 1].kw != KW_hue)
        return true;
    if (t->kw == KW_shorter)
        *hue = HUE_SHORTER;
    else if (t->kw == KW_longer)
        *hue = HUE_LONGER;
    else if (t->kw == KW_increasing)
        *hue = HUE_INCREASING;
    else if (t->kw == KW_decreasing)
        *hue = HUE_DECREASING;
    else
        return false;
    p->i += 2;
    return true;
}

/**
 * Converts a parsed channel to the space's own scale. i == 3 is alpha.
 * @param sp (u8)
 * @param i (int)
 * @param cat (u8)
 * @param v (f64)
 * @param legacy_syntax (bool)
 * @param clamp (bool)
 * @return (f64)
 */
static f64 chan_scale(u8 sp, int i, u8 cat, f64 v, bool legacy_syntax, bool clamp) {
    f64 pct = cat == CAT_PCT ? v / 100 : NAN;
    if (isnan(v))
        v = 0, pct = cat == CAT_PCT ? 0 : NAN;
    bool isp = cat == CAT_PCT;
    if (i == 3) {
        v = isp ? pct : v;
        return CLAMP(v, 0, 1);
    }
    if (i == hue_index(sp)) {
        if (isinf(v))
            v = 0;
        v = fmod(v, 360);
        return v < 0 ? v + 360 : v;
    }
    switch (sp) {
    case CS_SRGB_LEGACY:
        v = isp ? pct : v / 255;
        return clamp ? CLAMP(v, 0, 1) : v;
    case CS_HSL:
        v = i == 1 ? MAX(v, 0) : v;
        return legacy_syntax ? CLAMP(v, 0, 100) : v;
    case CS_HWB:
        return clamp ? MAX(v, 0) : v;
    case CS_LAB:
    case CS_LCH:
        if (i == 0)
            return CLAMP(v, 0, 100);
        v = isp ? pct * (sp == CS_LAB ? 125 : 150) : v;
        return sp == CS_LCH ? MAX(v, 0) : v;
    case CS_OKLAB:
    case CS_OKLCH:
        if (i == 0) {
            v = isp ? pct : v;
            return CLAMP(v, 0, 1);
        }
        v = isp ? pct * 0.4 : v;
        return sp == CS_OKLCH ? MAX(v, 0) : v;
    default:
        return isp ? pct : v;
    }
}

/**
 * Evaluate a colour's channel expressions; false when a unit cannot be resolved yet.
 * @param c (const ColorVal*)
 * @param env (const CalcEnv*)
 * @param out (ColorAbs*)
 * @return (bool)
 */
static bool eval_channels(const ColorVal* c, const CalcEnv* env, ColorAbs* out) {
    *out       = (ColorAbs){.space = c->space, .a = 1};
    CalcEnv e2 = env ? *env : (CalcEnv){0};
    e2.raw_pct = true;
    env        = &e2;
    for (int i = 0; i < 4; i++) {
        if (i == 3 && !c->has_alpha)
            break;
        if (!c->e[i]) {
            out->none |= (u8)(1 << i);
            if (i == 3)
                out->a = 0;
            continue;
        }
        f64 v;
        if (!calc_eval(c->e[i], env, &v))
            return false;
        v = chan_scale(c->space, i, c->ecat[i], v, c->legacy, c->kind != CK_RELATIVE);
        if (i < 3)
            out->c[i] = v;
        else
            out->a = v;
    }
    return true;
}

/**
 * Return the four keywords that name a space's channels in relative colours.
 * @param sp (u8)
 * @return (const u16*)
 */
static const u16* channel_names(u8 sp) {
    static const u16 rgb[] = {KW_r, KW_g, KW_b, KW_alpha}, hsl[] = {KW_h, KW_s, KW_l, KW_alpha},
                     hwb[] = {KW_h, KW_w, KW_b, KW_alpha}, lab[] = {KW_l, KW_a, KW_b, KW_alpha},
                     lch[] = {KW_l, KW_c, KW_h, KW_alpha}, xyz[] = {KW_x, KW_y, KW_z, KW_alpha};
    switch (sp) {
    case CS_HSL:
        return hsl;
    case CS_HWB:
        return hwb;
    case CS_LAB:
    case CS_OKLAB:
        return lab;
    case CS_LCH:
    case CS_OKLCH:
        return lch;
    case CS_XYZ_D50:
    case CS_XYZ_D65:
        return xyz;
    default:
        return rgb;
    }
}

/**
 * Wrap a colour in a value allocated in the parser's arena.
 * @param p (PS*)
 * @param c (ColorVal*)
 * @return (const Val*)
 */
static const Val* wrap(PS* p, ColorVal* c) {
    Val* v = arena_new(p->a, Val);
    v->t   = VT_COLOR;
    v->col = c;
    return v;
}

/**
 * Report whether a token is the given delimiter; NULL is not.
 * @param t (const Tok*)
 * @param c (char)
 * @return (bool)
 */
static bool is_delim(const Tok* t, char c) { return t && t->type == TK_DELIM && t->s.p[0] == c; }

/**
 * Parse the channels and alpha to the end of `q`; commas make the colour a legacy one.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @param may_legacy (bool)
 * @return (bool)
 */
static bool parse_channels(PS* q, ColorVal* c, bool may_legacy) {
    const u16* names = channel_names(c->space);
    bool rel         = c->kind == CK_RELATIVE;
    int hue          = hue_index(c->space);
    bool commas      = false;
    for (int i = 0; i < 4; i++) {
        const Tok* t = ps_peek(q);
        if (i == 3) {
            if (!t)
                break;
            if (commas ? t->type != TK_COMMA : !is_delim(t, '/'))
                return false;
            q->i++;
            t            = ps_peek(q);
            c->has_alpha = true;
        } else if (i && t && t->type == TK_COMMA) {
            if (!may_legacy || rel || (i == 2 && !commas))
                return false;
            commas = true;
            q->i++;
            t = ps_peek(q);
        } else if (i == 2 && commas)
            return false;
        if (!t)
            return false;
        if (t->type == TK_IDENT && t->kw == KW_none) {
            if (commas)
                return false;
            q->i++;
            c->e[i] = NULL;
            continue;
        }
        Cat cat;
        if (t->type == TK_FUNC)
            c->math |= (u8)(1 << i);
        c->e[i] = parse_calc_channels(q, names, rel ? 4 : 0, i == hue, &cat);
        if (!c->e[i] || (i == hue && cat == CAT_PCT) || (i < 3 && i != hue && cat == CAT_ANGLE))
            return false;
        c->ecat[i] = cat;
    }
    if (q->i != q->n)
        return false;
    c->legacy = commas;
    if (commas) {
        for (int i = 0; i < 3; i++)
            if (!c->e[i])
                return false;
        if (c->space == CS_HSL && (c->ecat[1] != CAT_PCT || c->ecat[2] != CAT_PCT))
            return false;
        if (c->space == CS_SRGB_LEGACY && (c->ecat[0] != c->ecat[1] || c->ecat[1] != c->ecat[2]))
            return false;
    }
    return true;
}

/**
 * Parse a percentage from 0 to 100; a math function goes to `*math`, to be evaluated later.
 * @param p (PS*)
 * @param v (f64*)
 * @param math (const CalcNode**)
 * @return (bool)
 */
static bool parse_pct(PS* p, f64* v, const CalcNode** math) {
    const Tok* t = ps_peek(p);
    if (!t)
        return false;
    if (t->type == TK_PCT) {
        if (t->num < 0 || t->num > 100)
            return false;
        *v = t->num;
        p->i++;
        return true;
    }
    const Val* c;
    if (t->type == TK_FUNC && calc_is_math_fn(t->kw) && parse_math(p, CAT_PCT, false, CR_ANY, &c)) {
        *math = calc_simplify(c->calc, NULL, p->a);
        *v    = 0;
        return true;
    }
    return false;
}

/**
 * Allocate an absolute colour value.
 * @param p (PS*)
 * @param a (ColorAbs)
 * @return (ColorVal*)
 */
static ColorVal* new_abs(PS* p, ColorAbs a) {
    ColorVal* c = arena_new(p->a, ColorVal);
    c->kind     = CK_ABS;
    c->space    = a.space;
    c->abs      = a;
    return c;
}

/**
 * Report whether a keyword is a <blend-mode>.
 * @param kw (u16)
 * @return (bool)
 */
static bool is_blend(u16 kw) {
    static const u16 m[] = {KW_normal,     KW_multiply,   KW_screen,      KW_overlay,
                            KW_darken,     KW_lighten,    KW_color_dodge, KW_color_burn,
                            KW_hard_light, KW_soft_light, KW_difference,  KW_exclusion,
                            KW_hue,        KW_saturation, KW_color,       KW_luminosity};
    for (size_t i = 0; i < ARRAY_LEN(m); i++)
        if (m[i] == kw)
            return true;
    return false;
}

/**
 * Read the digits of a hash colour, or of one without `#` in quirks mode; 0 when it cannot be one.
 * @param t (const Tok*)
 * @param h (char[8])
 * @return (size_t)
 */
static size_t hex_digits(const Tok* t, char h[8]) {
    if (t->type == TK_HASH || t->type == TK_IDENT) {
        if (t->s.n > 8 || (t->type == TK_IDENT && t->s.n != 3 && t->s.n != 6))
            return 0;
        memcpy(h, t->s.p, t->s.n);
        return t->s.n;
    }
    if (!(t->flags & TF_INT) || t->num < 0 || t->num > 999999)
        return 0;
    char tmp[32];
    int k = snprintf(tmp, sizeof tmp, "%d%.*s", (int)t->num, (int)MIN(t->s.n, 8),
                     t->type == TK_DIM ? t->s.p : "");
    if (k > 6)
        return 0;
    if (t->type == TK_DIM && k == 3) {
        memcpy(h, tmp, 3);
        return 3;
    }
    memset(h, '0', 6);
    memcpy(h + 6 - k, tmp, (size_t)k);
    return 6;
}

/**
 * Parse a hexadecimal colour of 3, 4, 6 or 8 digits; false, consuming nothing, when it is not one.
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
static bool parse_hex(PS* p, const Val** out) {
    char h[8];
    size_t n = hex_digits(ps_peek(p), h);
    if (n != 3 && n != 4 && n != 6 && n != 8)
        return false;
    u32 v = 0;
    for (size_t i = 0; i < n; i++) {
        int d = ch_hex((u8)h[i]);
        if (d < 0)
            return false;
        v = v << 4 | (u32)d;
        if (n <= 4)
            v = v << 4 | (u32)d;
    }
    if (n == 3 || n == 6)
        v = v << 8 | 255;
    p->i++;
    *out = wrap(p, new_abs(p, hexa(v)));
    return true;
}

/**
 * Parse a named colour, transparent, currentcolor or a system colour; false when it is none.
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
static bool parse_named(PS* p, const Val** out) {
    const Tok* t = ps_peek(p);
    u32 rgb;
    ColorVal* c;
    if (named_find(t->s, &rgb)) {
        c        = new_abs(p, hexa(rgb << 8 | 255));
        c->kw    = t->kw;
        c->named = true;
    } else if (t->kw == KW_transparent) {
        c        = new_abs(p, hexa(0));
        c->kw    = t->kw;
        c->named = true;
    } else if (t->kw == KW_currentcolor) {
        c       = arena_new(p->a, ColorVal);
        c->kind = CK_CURRENT;
    } else {
        if (!t->kw)
            return false;
        size_t i = 0;
        while (i < ARRAY_LEN(sys) && sys[i].kw != t->kw)
            i++;
        if (i == ARRAY_LEN(sys))
            return false;
        c       = arena_new(p->a, ColorVal);
        c->kind = CK_SYSTEM;
        c->kw   = t->kw;
    }
    p->i++;
    *out = wrap(p, c);
    return true;
}

/**
 * Consume a comma; false when another token or none comes next.
 * @param q (PS*)
 * @return (bool)
 */
static bool take_comma(PS* q) {
    const Tok* t = ps_peek(q);
    if (!t || t->type != TK_COMMA)
        return false;
    q->i++;
    return true;
}

/**
 * Report whether the next token is an identifier with this keyword.
 * @param q (PS*)
 * @param kw (u16)
 * @return (bool)
 */
static bool at_ident(PS* q, u16 kw) {
    const Tok* t = ps_peek(q);
    return t && t->type == TK_IDENT && t->kw == kw;
}

/**
 * Parse the two colours of light-dark(); false when they are invalid.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @return (bool)
 */
static bool parse_light_dark(PS* q, ColorVal* c) {
    const Val *a, *b;
    if (!parse_color(q, &a) || !take_comma(q) || !parse_color(q, &b))
        return false;
    c->kind = CK_LIGHT_DARK;
    c->a    = a->col;
    c->b    = b->col;
    return true;
}

/**
 * Parse the arguments of color-mix(): an optional colour space, then colours with percentages.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @return (bool)
 */
static bool parse_color_mix(PS* q, ColorVal* c) {
    c->kind  = CK_MIX;
    c->space = CS_OKLAB;
    if (ps_peek(q) && ps_peek(q)->kw == KW_in) {
        q->i++;
        if (!color_interp_space(q, &c->space, &c->hue) || !take_comma(q))
            return false;
    }
    int n = 1;
    for (int i = q->i; i < q->n; i++) {
        if (q->t[i].type == TK_COMMA)
            n++;
        else if (q->t[i].type == TK_FUNC)
            i = (int)MIN(q->t[i].match, (u32)q->n);
    }
    const ColorVal** m  = arena_array(q->a, const ColorVal*, n);
    const CalcNode** mc = arena_array(q->a, const CalcNode*, n);
    f64* w              = arena_array(q->a, f64, n);
    for (int k = 0; k < n; k++) {
        f64 pc = 0;
        const Val* v;
        if (k && !take_comma(q))
            return false;
        mc[k]    = NULL;
        bool has = parse_pct(q, &pc, &mc[k]);
        if (!parse_color(q, &v))
            return false;
        if (!has)
            has = parse_pct(q, &pc, &mc[k]);
        m[k] = v->col;
        w[k] = has ? pc : -1;
    }
    if (n == 2) {
        c->ca     = mc[0];
        c->cb     = mc[1];
        c->a      = m[0];
        c->b      = m[1];
        c->has_pa = w[0] >= 0;
        c->has_pb = w[1] >= 0;
        c->pa     = MAX(w[0], 0);
        c->pb     = MAX(w[1], 0);
    } else {
        c->mix  = m;
        c->mixp = w;
        c->mixc = mc;
        c->nmix = n;
    }
    return true;
}

/**
 * Parse the arguments of color-layers(): an optional blend mode, then up to 32 colours.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @return (bool)
 */
static bool parse_color_layers(PS* q, ColorVal* c) {
    const Tok* b = ps_peek(q);
    c->kind      = CK_LAYERS;
    if (b && b->type == TK_IDENT && q->i + 1 < q->n && q->t[q->i + 1].type == TK_COMMA &&
        is_blend(b->kw)) {
        c->blend = b->kw == KW_normal ? 0 : b->kw;
        q->i += 2;
    }
    const Val* v[32];
    int n = 0;
    do {
        if (n == 32 || !parse_color(q, &v[n]))
            return false;
        n++;
    } while (take_comma(q));
    c->mix = arena_array(q->a, const ColorVal*, n);
    for (int i = 0; i < n; i++)
        c->mix[i] = v[i]->col;
    c->nmix = n;
    return true;
}

/**
 * Parse the arguments of alpha(): a colour after `from`, a slash and the new alpha.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @return (bool)
 */
static bool parse_alpha_fn(PS* q, ColorVal* c) {
    static const u16 only[] = {KW_alpha};
    const Val* a;
    Cat cat;
    if (!at_ident(q, KW_from))
        return false;
    q->i++;
    if (!parse_color(q, &a) || !is_delim(ps_peek(q), '/'))
        return false;
    q->i++;
    c->kind      = CK_ALPHA;
    c->a         = a->col;
    c->has_alpha = true;
    if (at_ident(q, KW_none)) {
        q->i++;
        return true;
    }
    if (!ps_peek(q) || !(c->e[3] = parse_calc_channels(q, only, 1, false, &cat)))
        return false;
    c->ecat[3] = cat;
    return true;
}

/**
 * Return the colour space of a colour function, or -1; color() names its own, so it gets 0.
 * @param fn (u16)
 * @return (int)
 */
static int function_space(u16 fn) {
    switch (fn) {
    case KW_rgb:
    case KW_rgba:
        return CS_SRGB_LEGACY;
    case KW_hsl:
    case KW_hsla:
        return CS_HSL;
    case KW_hwb:
        return CS_HWB;
    case KW_lab:
        return CS_LAB;
    case KW_lch:
        return CS_LCH;
    case KW_oklab:
        return CS_OKLAB;
    case KW_oklch:
        return CS_OKLCH;
    case KW_color:
        return 0;
    default:
        return -1;
    }
}

/**
 * Parse the arguments of a function that gives channels, such as rgb(), or a relative colour.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @param fn (u16)
 * @return (bool)
 */
static bool parse_channel_fn(PS* q, ColorVal* c, u16 fn) {
    int sp = function_space(fn);
    if (sp < 0)
        return false;
    c->space = (u8)sp;
    c->kind  = CK_EXPR;
    if (at_ident(q, KW_from)) {
        const Val* o;
        q->i++;
        if (!parse_color(q, &o))
            return false;
        c->kind = CK_RELATIVE;
        c->a    = o->col;
    }
    if (fn == KW_color) {
        const Tok* s = ps_peek(q);
        size_t i     = 0;
        while (s && i < N_PREDEFINED && spaces[i].kw != s->kw)
            i++;
        if (!s || s->type != TK_IDENT || i == N_PREDEFINED)
            return false;
        c->space = spaces[i].space;
        q->i++;
    }
    c->kw = fn;
    if (!parse_channels(q, c, fn == KW_rgb || fn == KW_rgba || fn == KW_hsl || fn == KW_hsla))
        return false;
    if (c->kind == CK_EXPR && eval_channels(c, NULL, &c->abs))
        c->kind = CK_ABS;
    return true;
}

/**
 * Parse the arguments of any colour function into `c`; false when they are invalid.
 * @param q (PS*)
 * @param c (ColorVal*)
 * @param fn (u16)
 * @return (bool)
 */
static bool parse_color_fn(PS* q, ColorVal* c, u16 fn) {
    const Val* a;
    switch (fn) {
    case KW_light_dark:
        return parse_light_dark(q, c);
    case KW_color_mix:
        return parse_color_mix(q, c);
    case KW_color_layers:
        return parse_color_layers(q, c);
    case KW_contrast_color:
        if (!parse_color(q, &a))
            return false;
        c->kind = CK_CONTRAST;
        c->a    = a->col;
        return true;
    case KW_alpha:
        return parse_alpha_fn(q, c);
    default:
        return parse_channel_fn(q, c, fn);
    }
}

/**
 * Parse a <color> at p into `*out`; false when there is none.
 * @param p (PS*)
 * @param out (const Val**)
 * @return (bool)
 */
bool parse_color(PS* p, const Val** out) {
    const Tok* t = ps_peek(p);
    if (!t)
        return false;
    bool hex =
        t->type == TK_HASH || ((p->flags & PF_QUIRK_COLOR) &&
                               (t->type == TK_NUM || t->type == TK_DIM || t->type == TK_IDENT));
    if (hex && parse_hex(p, out))
        return true;
    if (t->type == TK_IDENT)
        return parse_named(p, out);
    if (t->type != TK_FUNC || p->depth > 24)
        return false;
    ColorVal* c = arena_new(p->a, ColorVal);
    int save    = p->i;
    PS q        = ps_enter(p);
    if (!parse_color_fn(&q, c, t->kw) || q.i != q.n) {
        p->i = save;
        return false;
    }
    *out = wrap(p, c);
    return true;
}

typedef struct RelEnv {
    const ColorAbs* o;
    u8 space;
    const CalcEnv* outer;
} RelEnv;

/**
 * Resolve a channel keyword to the origin colour's value; the CalcEnv.channel of RelEnv.
 * @param ud (void*)
 * @param kw (u16)
 * @param v (f64*)
 * @return (bool)
 */
static bool rel_channel(void* ud, u16 kw, f64* v) {
    const RelEnv* r = ud;
    const u16* n    = channel_names(r->space);
    for (int i = 0; i < 4; i++)
        if (n[i] == kw) {
            *v = r->o->none & 1 << i ? 0 : i == 3 ? r->o->a : r->o->c[i];
            if (r->space == CS_SRGB_LEGACY && i < 3)
                *v *= 255;
            return true;
        }
    return false;
}

/**
 * Resolve a unit in the environment around a relative colour; the CalcEnv.unit of RelEnv.
 * @param ud (void*)
 * @param u (u8)
 * @param px (f64*)
 * @return (bool)
 */
static bool rel_unit(void* ud, u8 u, f64* px) {
    const RelEnv* r = ud;
    return r->outer && r->outer->unit && r->outer->unit(r->outer->ud, u, px);
}

/**
 * Return a mix percentage, evaluating a math function and clamping it to 0..100.
 * @param n (const CalcNode*)
 * @param v (f64)
 * @param env (const CalcEnv*)
 * @return (f64)
 */
static f64 mix_pct(const CalcNode* n, f64 v, const CalcEnv* env) {
    if (!n)
        return v;
    CalcEnv e = env ? *env : (CalcEnv){0};
    e.raw_pct = true;
    return calc_eval(n, &e, &v) && !isnan(v) ? CLAMP(v, 0, 100) : 0;
}

/**
 * The percentages of a mix with those left out filled in, unnormalized. Returns their sum.
 * @param c (const ColorVal*)
 * @param w (f64*)
 * @param env (const CalcEnv*)
 * @return (f64)
 */
static f64 mix_weights(const ColorVal* c, f64* w, const CalcEnv* env) {
    f64 sum  = 0;
    int open = 0;
    for (int i = 0; i < c->nmix; i++) {
        w[i] = mix_pct(c->mixc[i], c->mixp[i], env);
        if (w[i] < 0)
            open++;
        else
            sum += w[i];
    }
    f64 each = open ? MAX(100 - sum, 0) / open : 0;
    for (int i = 0; i < c->nmix; i++)
        if (w[i] < 0) {
            w[i] = each;
            sum += each;
        }
    return sum;
}

/**
 * Return the relative luminance of a colour, from 0 to 1.
 * @param c (ColorAbs)
 * @return (f64)
 */
static f64 luminance(ColorAbs c) {
    c = color_convert(c, CS_XYZ_D65);
    return CLAMP(c.c[1], 0, 1);
}

/**
 * Mix any number of colours by their weights, pair by pair (css-color-5 color-mix()).
 * @param c (const ColorVal*)
 * @param cx (const ColorCtx*)
 * @return (ColorAbs)
 */
static ColorAbs mix_many(const ColorVal* c, const ColorCtx* cx) {
    f64 *w = xmalloc(sizeof *w * (size_t)c->nmix), sum = mix_weights(c, w, cx->env), acc = w[0];
    ColorAbs r = color_convert(color_resolve(c->mix[0], cx), c->space);
    for (int i = 1; i < c->nmix; i++) {
        acc += w[i];
        r = color_mix(r, color_resolve(c->mix[i], cx), acc > 0 ? w[i] / acc : 0.5, c->space,
                      c->hue);
    }
    if (sum < 100)
        r.a *= sum / 100;
    free(w);
    return r;
}

/**
 * Results in the legacy RGB spaces read as sRGB, unless that would lose what is missing.
 * @param r (ColorAbs)
 * @return (ColorAbs)
 */
static ColorAbs settle(ColorAbs r) {
    return r.space > CS_HWB || (r.space != CS_SRGB_LEGACY && r.none) ? r
                                                                     : color_convert(r, CS_SRGB);
}

/**
 * Return Lum() of the non-separable blend modes (compositing-1).
 * @param c (const f64[3])
 * @return (f64)
 */
static f64 lum3(const f64 c[3]) { return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }

/**
 * Return Sat() of the non-separable blend modes (compositing-1).
 * @param c (const f64[3])
 * @return (f64)
 */
static f64 sat3(const f64 c[3]) { return MAX(MAX(c[0], c[1]), c[2]) - MIN(MIN(c[0], c[1]), c[2]); }

/**
 * Give a colour the luminosity `l` and clip it into gamut: SetLum() of compositing-1.
 * @param c (f64[3])
 * @param l (f64)
 * @return (void)
 */
static void set_lum(f64 c[3], f64 l) {
    f64 d = l - lum3(c);
    for (int i = 0; i < 3; i++)
        c[i] += d;
    f64 lo = MIN(MIN(c[0], c[1]), c[2]), hi = MAX(MAX(c[0], c[1]), c[2]);
    if (lo < 0)
        for (int i = 0; i < 3; i++)
            c[i] = l + (c[i] - l) * l / (l - lo);
    if (hi > 1)
        for (int i = 0; i < 3; i++)
            c[i] = l + (c[i] - l) * (1 - l) / (hi - l);
}

/**
 * Stretch the channels to saturation `s`; a grey becomes black: SetSat() of compositing-1.
 * @param c (f64[3])
 * @param s (f64)
 * @return (void)
 */
static void set_sat(f64 c[3], f64 s) {
    f64 lo = MIN(MIN(c[0], c[1]), c[2]), d = sat3(c);
    for (int i = 0; i < 3; i++)
        c[i] = d > 0 ? (c[i] - lo) * s / d : 0;
}

/**
 * Blend one channel of source `s` over backdrop `b` by a separable mode; default: normal.
 * @param m (u16)
 * @param b (f64)
 * @param s (f64)
 * @return (f64)
 */
static f64 blend1(u16 m, f64 b, f64 s) {
    switch (m) {
    case KW_multiply:
        return b * s;
    case KW_screen:
        return b + s - b * s;
    case KW_overlay:
        return blend1(KW_hard_light, s, b);
    case KW_darken:
        return MIN(b, s);
    case KW_lighten:
        return MAX(b, s);
    case KW_color_dodge:
        return b <= 0 ? 0 : s >= 1 ? 1 : MIN(1, b / (1 - s));
    case KW_color_burn:
        return b >= 1 ? 1 : s <= 0 ? 0 : 1 - MIN(1, (1 - b) / s);
    case KW_hard_light:
        return s <= 0.5 ? b * 2 * s : b + (2 * s - 1) - b * (2 * s - 1);
    case KW_soft_light:
        return s <= 0.5
                   ? b - (1 - 2 * s) * b * (1 - b)
                   : b + (2 * s - 1) * ((b <= 0.25 ? ((16 * b - 12) * b + 4) * b : sqrt(b)) - b);
    case KW_difference:
        return fabs(b - s);
    case KW_exclusion:
        return b + s - 2 * b * s;
    default:
        return s;
    }
}

/**
 * color-layers(): the first colour is on top.
 * @param c (const ColorVal*)
 * @param cx (const ColorCtx*)
 * @return (ColorAbs)
 */
static ColorAbs layers(const ColorVal* c, const ColorCtx* cx) {
    ColorAbs b = {.space = CS_SRGB};
    for (int k = c->nmix - 1; k >= 0; k--) {
        ColorAbs s = color_convert(color_resolve(c->mix[k], cx), CS_SRGB);
        f64 x[3];
        for (int i = 0; i < 3; i++) {
            if (s.none & 1 << i)
                s.c[i] = 0;
            x[i] = s.c[i];
        }
        if (s.none & 8)
            s.a = 0;
        switch (c->blend) {
        case KW_hue:
            set_sat(x, sat3(b.c));
            set_lum(x, lum3(b.c));
            break;
        case KW_saturation:
            memcpy(x, b.c, sizeof x);
            set_sat(x, sat3(s.c));
            set_lum(x, lum3(b.c));
            break;
        case KW_color:
            set_lum(x, lum3(b.c));
            break;
        case KW_luminosity:
            memcpy(x, b.c, sizeof x);
            set_lum(x, lum3(s.c));
            break;
        default:
            for (int i = 0; i < 3; i++)
                x[i] = blend1(c->blend, b.c[i], s.c[i]);
        }
        f64 a = s.a + b.a * (1 - s.a);
        for (int i = 0; i < 3; i++)
            b.c[i] = a > 0
                         ? (s.a * ((1 - b.a) * s.c[i] + b.a * x[i]) + (1 - s.a) * b.a * b.c[i]) / a
                         : 0;
        b.a = a;
    }
    return b;
}

/**
 * Resolve currentcolor, system, mixed and relative colours to an absolute one.
 * @param c (const ColorVal*)
 * @param cx (const ColorCtx*)
 * @return (ColorAbs)
 */
ColorAbs color_resolve(const ColorVal* c, const ColorCtx* cx) {
    switch (c->kind) {
    case CK_CONTRAST: {
        f64 y = luminance(color_resolve(c->a, cx));
        return hexa(1.05 / (y + 0.05) >= (y + 0.05) / 0.05 ? 0xFFFFFFFF : 0x000000FF);
    }
    case CK_ALPHA: {
        ColorAbs o = color_resolve(c->a, cx);
        if (o.space <= CS_HWB)
            o = color_convert(o, CS_SRGB);
        if (!c->has_alpha)
            return o;
        RelEnv re   = {&o, CS_SRGB, cx->env};
        CalcEnv env = {.ud = &re, .unit = rel_unit, .channel = rel_channel, .raw_pct = true};
        f64 v       = 0;
        bool none   = !c->e[3] || (c->e[3]->op == CO_CHANNEL && o.none & 8);
        if (!none && !calc_eval(c->e[3], &env, &v))
            return hexa(0);
        o.none = (u8)((o.none & 7) | (none ? 8 : 0));
        o.a    = none ? 0 : chan_scale(CS_SRGB, 3, c->ecat[3], v, false, true);
        return o;
    }
    case CK_LAYERS:
        return layers(c, cx);
    case CK_ABS:
        return c->abs;
    case CK_CURRENT:
        return cx->current;
    case CK_SYSTEM:
        for (size_t i = 0; i < ARRAY_LEN(sys); i++)
            if (sys[i].kw == c->kw)
                return hexa(cx->dark ? sys[i].dark : sys[i].light);
        return hexa(255);
    case CK_LIGHT_DARK:
        return color_resolve(cx->dark ? c->b : c->a, cx);
    case CK_MIX: {
        f64 a = mix_pct(c->ca, c->pa, cx->env), b = mix_pct(c->cb, c->pb, cx->env), mult = 1;
        if (c->nmix)
            return settle(mix_many(c, cx));
        if (!c->has_pa && !c->has_pb)
            a = b = 50;
        else if (!c->has_pa)
            a = 100 - b;
        else if (!c->has_pb)
            b = 100 - a;
        if (a + b < 100)
            mult = (a + b) / 100;
        ColorAbs r = color_mix(color_resolve(c->a, cx), color_resolve(c->b, cx),
                               a + b > 0 ? b / (a + b) : 0.5, c->space, c->hue);
        r.a *= mult;
        return settle(r);
    }
    case CK_EXPR: {
        ColorAbs r;
        if (eval_channels(c, cx->env, &r))
            return r;
        return hexa(0);
    }
    case CK_RELATIVE: {
        ColorAbs o  = color_convert(color_resolve(c->a, cx), c->space), r;
        RelEnv re   = {&o, c->space, cx->env};
        CalcEnv env = {.ud = &re, .unit = rel_unit, .channel = rel_channel};
        if (!eval_channels(c, &env, &r))
            return hexa(0);
        if (!c->has_alpha) {
            r.a = o.a;
            r.none |= o.none & 8;
        }
        const u16* n = channel_names(c->space);
        for (int i = 0; i < 4; i++)
            if (c->e[i] && c->e[i]->op == CO_CHANNEL)
                for (int j = 0; j < 4; j++)
                    if (n[j] == c->e[i]->kw && (o.none & 1 << j))
                        r.none |= (u8)(1 << i);
        return settle(r);
    }
    default:
        return hexa(255);
    }
}

/**
 * Append an alpha value; legacy ones get the fewest decimals that keep the 8-bit value.
 * @param b (Buf*)
 * @param a (f64)
 * @param legacy (bool)
 * @return (void)
 */
static void put_alpha(Buf* b, f64 a, bool legacy) {
    if (legacy) {
        f64 a8 = floor(a * 255 + 0.5), two = floor(a8 / 255 * 100 + 0.5) / 100;
        if (floor(two * 255 + 0.5) == a8 && fabs(two - a) < 0.0051)
            a = two;
        else
            a = floor(a * 1000 + 0.5) / 1000;
    }
    css_put_num(b, a);
}

/**
 * Append channel `i` (3: alpha) as a number, `none`, or a calc() when it is not finite.
 * @param b (Buf*)
 * @param c (const ColorAbs*)
 * @param i (int)
 * @return (void)
 */
static void put_chan(Buf* b, const ColorAbs* c, int i) {
    if (c->none & 1 << i)
        buf_puts(b, S("none"));
    else if (i < 3 && !isfinite(c->c[i])) {
        buf_puts(b, S("calc("));
        css_put_num(b, c->c[i]);
        buf_putc(b, ')');
    } else
        css_put_num(b, i == 3 ? c->a : c->c[i]);
}

/**
 * Append an absolute colour as CSSOM serializes it: rgb() for legacy ones, else color().
 * @param b (Buf*)
 * @param c (ColorAbs)
 * @return (void)
 */
void color_put_abs(Buf* b, ColorAbs c) {
    if (c.none && (c.space == CS_HSL || c.space == CS_HWB)) {
        buf_puts(b, c.space == CS_HSL ? S("hsl(") : S("hwb("));
        for (int i = 0; i < 3; i++) {
            if (i)
                buf_putc(b, ' ');
            put_chan(b, &c, i);
            if (i && !(c.none & 1 << i))
                buf_putc(b, '%');
        }
        if (c.a != 1 || c.none & 8) {
            buf_puts(b, S(" / "));
            put_chan(b, &c, 3);
        }
        buf_putc(b, ')');
        return;
    }
    if (c.none && c.space == CS_SRGB_LEGACY)
        c.space = CS_SRGB;
    if (c.space <= CS_HWB) {
        c = color_convert(c, CS_SRGB_LEGACY);
        int v[3];
        for (int i = 0; i < 3; i++)
            v[i] = (int)CLAMP(floor((c.none & 1 << i ? 0 : c.c[i]) * 255 + 0.5 + 1e-5), 0, 255);
        f64 a = c.none & 8 ? 0 : c.a;
        buf_printf(b, a >= 1 ? "rgb(%d, %d, %d" : "rgba(%d, %d, %d", v[0], v[1], v[2]);
        if (a < 1) {
            buf_puts(b, S(", "));
            put_alpha(b, a, true);
        }
        buf_putc(b, ')');
        return;
    }
    bool fn = c.space <= CS_OKLCH;
    if (fn) {
        buf_puts(b, kw_str(space_kw(c.space)));
        buf_putc(b, '(');
    } else {
        buf_puts(b, S("color("));
        buf_puts(b, kw_str(space_kw(c.space)));
        buf_putc(b, ' ');
    }
    for (int i = 0; i < 3; i++) {
        if (i)
            buf_putc(b, ' ');
        put_chan(b, &c, i);
    }
    if (c.a != 1 || c.none & 8) {
        buf_puts(b, S(" / "));
        put_chan(b, &c, 3);
    }
    buf_putc(b, ')');
}

/**
 * Append a space and a mix percentage, as math when it was written so.
 * @param b (Buf*)
 * @param n (const CalcNode*)
 * @param v (f64)
 * @return (void)
 */
static void put_mix_pct(Buf* b, const CalcNode* n, f64 v) {
    buf_putc(b, ' ');
    if (n)
        calc_put(b, n, false);
    else {
        css_put_num(b, v);
        buf_putc(b, '%');
    }
}

/**
 * Append an absolute colour; channels given by math functions in the modern spaces keep them.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_absolute(Buf* b, const ColorVal* c) {
    if (!c->math || c->space <= CS_HWB) {
        color_put_abs(b, c->abs);
        return;
    }
    bool fn = c->space <= CS_OKLCH;
    buf_puts(b, fn ? kw_str(space_kw(c->space)) : S("color"));
    buf_putc(b, '(');
    if (!fn) {
        buf_puts(b, kw_str(space_kw(c->space)));
        buf_putc(b, ' ');
    }
    for (int i = 0; i < 3; i++) {
        if (i)
            buf_putc(b, ' ');
        if (c->math & 1 << i)
            calc_put(b, c->e[i], false);
        else
            put_chan(b, &c->abs, i);
    }
    if (c->math & 8) {
        buf_puts(b, S(" / "));
        calc_put(b, c->e[3], false);
    } else if (c->abs.a != 1 || c->abs.none & 8) {
        buf_puts(b, S(" / "));
        put_chan(b, &c->abs, 3);
    }
    buf_putc(b, ')');
}

/**
 * Append color-layers() with its blend mode and colours.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_layers(Buf* b, const ColorVal* c) {
    buf_puts(b, S("color-layers("));
    if (c->blend) {
        buf_puts(b, kw_str(c->blend));
        buf_puts(b, S(", "));
    }
    for (int i = 0; i < c->nmix; i++) {
        if (i)
            buf_puts(b, S(", "));
        color_put(b, c->mix[i]);
    }
    buf_putc(b, ')');
}

/**
 * Append the items of a color-mix() of other than two colours; equal shares are left out.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_mix_items(Buf* b, const ColorVal* c) {
    f64 *w = xmalloc(sizeof *w * (size_t)c->nmix), sum = mix_weights(c, w, NULL);
    bool even = sum > 100 - 1e-9, math = false;
    for (int i = 1; i < c->nmix; i++)
        even &= fabs(w[i] - w[0]) < 1e-9;
    for (int i = 0; i < c->nmix; i++)
        math |= c->mixc[i] != NULL;
    for (int i = 0; i < c->nmix; i++) {
        if (i)
            buf_puts(b, S(", "));
        color_put(b, c->mix[i]);
        if (math ? c->mixp[i] >= 0 : !even)
            put_mix_pct(b, c->mixc[i], w[i]);
    }
    free(w);
}

/**
 * Append the two colours of a color-mix(), leaving out shares of one half.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_mix_pair(Buf* b, const ColorVal* c) {
    f64 pa = c->has_pa ? c->pa : c->has_pb ? 100 - c->pb : 50, pb = c->has_pb ? c->pb : 100 - pa;
    bool math = c->ca || c->cb, half = !math && pa == pb && pa + pb >= 100;
    color_put(b, c->a);
    if (math ? c->has_pa : !half)
        put_mix_pct(b, c->ca, pa);
    buf_puts(b, S(", "));
    color_put(b, c->b);
    if (math ? c->has_pb : !half)
        put_mix_pct(b, c->cb, pb);
}

/**
 * Append color-mix(); Oklab, the default space, is not named.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_mix(Buf* b, const ColorVal* c) {
    static const u16 hues[] = {0, KW_longer, KW_increasing, KW_decreasing};
    buf_puts(b, S("color-mix("));
    if (c->space != CS_OKLAB) {
        buf_puts(b, S("in "));
        buf_puts(b, kw_str(space_kw(c->space)));
        if (c->hue) {
            buf_putc(b, ' ');
            buf_puts(b, kw_str(hues[c->hue]));
            buf_puts(b, S(" hue"));
        }
        buf_puts(b, S(", "));
    }
    if (c->nmix)
        put_mix_items(b, c);
    else
        put_mix_pair(b, c);
    buf_putc(b, ')');
}

/**
 * Append a colour function whose channels are not all known, or a relative colour.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
static void put_channel_fn(Buf* b, const ColorVal* c) {
    buf_puts(b, kw_str(c->kw == KW_rgba ? KW_rgb : c->kw == KW_hsla ? KW_hsl : c->kw));
    buf_putc(b, '(');
    if (c->kind == CK_RELATIVE) {
        buf_puts(b, S("from "));
        color_put(b, c->a);
        buf_putc(b, ' ');
    }
    if (c->kw == KW_color) {
        buf_puts(b, kw_str(space_kw(c->space)));
        buf_putc(b, ' ');
    }
    for (int i = 0; i < (c->has_alpha ? 4 : 3); i++) {
        if (i)
            buf_puts(b, i == 3 ? S(" / ") : S(" "));
        const CalcNode* e = c->e[i];
        if (!e)
            buf_puts(b, S("none"));
        else if (e->op == CO_CHANNEL && !(c->math & 1 << i))
            buf_puts(b, kw_str(e->kw));
        else if (c->math & 1 << i)
            calc_put(b, e, false);
        else if (c->kind == CK_EXPR && e->op == CO_LEAF) {
            f64 v = 0;
            calc_eval(e, &(CalcEnv){.raw_pct = true}, &v);
            v = chan_scale(c->space, i, c->ecat[i], v, c->legacy, true);
            css_put_num(b, c->space == CS_SRGB_LEGACY && i < 3 ? v * 255 : v);
        } else
            calc_put(b, e, true);
    }
    buf_putc(b, ')');
}

/**
 * Append the serialization of a specified colour.
 * @param b (Buf*)
 * @param c (const ColorVal*)
 * @return (void)
 */
void color_put(Buf* b, const ColorVal* c) {
    switch (c->kind) {
    case CK_ABS:
        if (c->named)
            buf_puts(b, kw_str(c->kw));
        else
            put_absolute(b, c);
        return;
    case CK_LAYERS:
        put_layers(b, c);
        return;
    case CK_CURRENT:
        buf_puts(b, S("currentcolor"));
        return;
    case CK_SYSTEM:
        buf_puts(b, kw_str(c->kw));
        return;
    case CK_CONTRAST:
        buf_puts(b, S("contrast-color("));
        color_put(b, c->a);
        buf_putc(b, ')');
        return;
    case CK_ALPHA:
        buf_puts(b, S("alpha(from "));
        color_put(b, c->a);
        if (c->has_alpha) {
            buf_puts(b, S(" / "));
            if (!c->e[3])
                buf_puts(b, S("none"));
            else if (c->e[3]->op == CO_CHANNEL)
                buf_puts(b, S("alpha"));
            else
                calc_put(b, c->e[3], true);
        }
        buf_putc(b, ')');
        return;
    case CK_LIGHT_DARK:
        buf_puts(b, S("light-dark("));
        color_put(b, c->a);
        buf_puts(b, S(", "));
        color_put(b, c->b);
        buf_putc(b, ')');
        return;
    case CK_MIX:
        put_mix(b, c);
        return;
    default:
        put_channel_fn(b, c);
    }
}

/**
 * Report whether two colours have the same specified value.
 * @param a (const ColorVal*)
 * @param b (const ColorVal*)
 * @return (bool)
 */
bool color_eq(const ColorVal* a, const ColorVal* b) {
    if (a == b)
        return true;
    if (a->kind != b->kind)
        return false;
    if (a->kind == CK_ABS)
        return a->kw == b->kw && !memcmp(&a->abs, &b->abs, sizeof a->abs);
    Buf x = {0}, y = {0};
    color_put(&x, a);
    color_put(&y, b);
    bool r = str_eq(buf_str(&x), buf_str(&y));
    buf_free(&x);
    buf_free(&y);
    return r;
}

/**
 * Append a used colour: rgb() when it is in gamut, else color(srgb ...).
 * @param c (Color)
 * @param out (Buf*)
 * @return (void)
 */
void css_serialize_color(Color c, Buf* out) {
    bool in  = true;
    f32 v[3] = {c.r, c.g, c.b};
    for (int i = 0; i < 3; i++)
        in &= v[i] >= -0.0005f && v[i] <= 1.0005f;
    ColorAbs a = color_from_srgb(c);
    if (!in)
        a.space = CS_SRGB;
    color_put_abs(out, a);
}

/**
 * Parse any CSS colour outside a style sheet; false when invalid. `current`: currentcolor.
 * @param s (Str)
 * @param current (Color)
 * @param out (Color*)
 * @return (bool)
 */
bool css_parse_color(Str s, Color current, Color* out) {
    return css_parse_color_text(s, current, out, NULL);
}

/**
 * Parse a colour like css_parse_color() and append its serialization when `text` is not NULL.
 * @param s (Str)
 * @param current (Color)
 * @param out (Color*)
 * @param text (Buf*)
 * @return (bool)
 */
bool css_parse_color_text(Str s, Color current, Color* out, Buf* text) {
    css_init();
    Arena a = {0};
    Toks t  = {0};
    toks_collect(s, &a, false, &t);
    for (size_t i = 0; i < t.n; i++)
        if (t.p[i].type == TK_IDENT || t.p[i].type == TK_FUNC)
            t.p[i].kw = kw_id(t.p[i].s);
    PS p = {.t = t.p, .n = (int)t.n, .a = &a, .src = s.p, .flags = PF_NO_TREE};
    const Val* v;
    bool ok = parse_color(&p, &v) && p.i == p.n;
    if (ok) {
        ColorCtx cx  = {.current = color_from_srgb(current)};
        ColorAbs abs = color_resolve(v->col, &cx);
        *out         = color_to_srgb(abs);
        if (text)
            color_put_abs(text, abs);
    }
    vec_free(&t);
    arena_free(&a);
    return ok;
}

/**
 * Append the value of a colour input for `s`: #rrggbb, or color() with alpha or Display P3.
 * @param s (Str)
 * @param alpha (bool)
 * @param p3 (bool)
 * @param out (Buf*)
 * @return (void)
 */
void css_control_color(Str s, bool alpha, bool p3, Buf* out) {
    css_init();
    Arena a      = {0};
    Toks t       = {0};
    ColorAbs abs = {.space = CS_SRGB, .a = 1};
    toks_collect(s, &a, false, &t);
    for (size_t i = 0; i < t.n; i++)
        if (t.p[i].type == TK_IDENT || t.p[i].type == TK_FUNC)
            t.p[i].kw = kw_id(t.p[i].s);
    PS p = {.t = t.p, .n = (int)t.n, .a = &a, .src = s.p};
    const Val* v;
    if (t.n && parse_color(&p, &v) && p.i == p.n)
        abs = color_resolve(v->col, &(ColorCtx){.current = {.space = CS_SRGB, .a = 1}});
    for (int i = 0; i < 4; i++)
        if (abs.none & 1 << i) {
            if (i < 3)
                abs.c[i] = 0;
            else
                abs.a = 0;
        }
    abs.none = 0;
    if (!alpha)
        abs.a = 1;
    abs      = color_convert(abs, p3 ? CS_P3 : CS_SRGB);
    abs.none = 0;
    if (!p3)
        for (int i = 0; i < 3; i++)
            abs.c[i] = round(CLAMP(abs.c[i], 0, 1) * 255) / 255;
    if (p3 || alpha)
        color_put_abs(out, abs);
    else
        buf_printf(out, "#%02x%02x%02x", (int)lround(abs.c[0] * 255), (int)lround(abs.c[1] * 255),
                   (int)lround(abs.c[2] * 255));
    vec_free(&t);
    arena_free(&a);
}

/**
 * HTML "rules for parsing a legacy colour value"
 * @param s (Str)
 * @param out (Color*)
 * @return (bool)
 */
bool css_parse_legacy_color(Str s, Color* out) {
    s = str_trim(s);
    if (!s.n || str_ieq(s, S("transparent")))
        return false;
    u32 rgb;
    if (!named_find(s, &rgb)) {
        if (s.n == 4 && s.p[0] == '#' && ch_hex(s.p[1]) >= 0 && ch_hex(s.p[2]) >= 0 &&
            ch_hex(s.p[3]) >= 0)
            rgb = (u32)(ch_hex(s.p[1]) * 17) << 16 | (u32)(ch_hex(s.p[2]) * 17) << 8 |
                  (u32)(ch_hex(s.p[3]) * 17);
        else {
            char d[131];
            size_t n      = 0;
            const char *p = s.p, *e = s.p + s.n;
            if (*p == '#')
                p++;
            size_t start = 0;
            while (p < e && n < 128 - (start ? 1u : 0u)) {
                u32 c     = utf8_next(&p, e);
                int units = c > 0xFFFF ? 2 : 1;
                while (units-- && n < 128)
                    d[n++] = c < 128 && ch_hex((int)c) >= 0 ? (char)c : '0';
            }
            while (!n || n % 3)
                d[n++] = '0';
            size_t len = n / 3, off = 0;
            if (len > 8) {
                off = len - 8;
                len = 8;
            }
            while (len > 2 && d[off] == '0' && d[n / 3 + off] == '0' &&
                   d[2 * (n / 3) + off] == '0') {
                off++;
                len--;
            }
            if (len > 2)
                len = 2;
            rgb = 0;
            for (size_t k = 0; k < 3; k++) {
                u32 v = 0;
                for (size_t i = 0; i < len; i++)
                    v = v * 16 + (u32)ch_hex(d[k * (n / 3) + off + i]);
                rgb = rgb << 8 | v;
            }
        }
    }
    *out = color_to_srgb(hexa(rgb << 8 | 255));
    return true;
}
