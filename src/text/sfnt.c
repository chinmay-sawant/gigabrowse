#include "internal.h"
#include "os.h"
#include "unicode.h"
#include <math.h>

static _Thread_local Map g_files;
const FontSource* text_source;

/**
 * Get the files of fonts from somewhere else.
 * @param s (const FontSource*)
 * @return (void)
 */
void text_set_source(const FontSource* s) { text_source = s; }

/**
 * Map a file for reading; NULL when it cannot be a font.
 * @param path (const char*)
 * @param n (size_t*)
 * @return (const void*)
 */
static const void* map_file(const char* path, size_t* n) {
    OsStat st;
    const void* p = NULL;
    const int fd  = os_open(path, OS_READ);
    if (fd < 0)
        return NULL;
    if (os_stat_fd(fd, &st) && st.file && st.size >= 12 && st.size < UINT32_MAX)
        p = os_map(fd, (size_t)st.size);
    os_close(fd);
    *n = p ? (size_t)st.size : 0;
    return p;
}

/**
 * Map a font file, shared per path and thread; returns a new reference or NULL.
 * @param path (const char*)
 * @return (FontData*)
 */
FontData* fdata_from_file(const char* path) {
    FontData* d = map_get(&g_files, str_c(path));
    if (d) {
        d->refs++;
        return d;
    }
    size_t n      = 0;
    const void* p = text_source ? text_source->file(text_source->ud, path, &n) : map_file(path, &n);
    if (!p || n < 12)
        return NULL;
    d = xcalloc(1, sizeof *d);

    *d = (FontData){.refs = 2, .p = p, .n = n, .mapped = true};
    map_set(&g_files, str_c(path), d);
    return d;
}

/**
 * Wrap malloc'd bytes, which it then owns, with one reference.
 * @param malloced (u8*)
 * @param n (size_t)
 * @return (FontData*)
 */
FontData* fdata_new(u8* malloced, size_t n) {
    FontData* d = xcalloc(1, sizeof *d);
    *d          = (FontData){.refs = 1, .p = malloced, .n = n};
    return d;
}

/**
 * Release a reference; the last one unmaps or frees the bytes. NULL is allowed.
 * @param d (FontData*)
 * @return (void)
 */
void fdata_unref(FontData* d) {
    if (!d || --d->refs > 0)
        return;
    if (d->mapped)
        os_unmap(d->p, d->n);
    else
        free((void*)d->p);
    free(d);
}

/**
 * Return the preference of a cmap subtable, higher is better, 0 for unusable ones.
 * @param plat (u16)
 * @param enc (u16)
 * @param fmt (int)
 * @return (int)
 */
static int cmap_rank(u16 plat, u16 enc, int fmt) {
    if (fmt == 14 || fmt == 8 || fmt > 14)
        return 0;
    if (plat == 3 && enc == 10)
        return 10;
    if (plat == 0 && (enc == 4 || enc == 6))
        return 9;
    if (plat == 3 && enc == 1)
        return 8;
    if (plat == 0 && enc != 5)
        return 7;
    if (plat == 3 && enc == 0)
        return 6;
    if (plat == 1 && enc == 0)
        return 5;
    return 0;
}

/**
 * Select the best cmap subtable and the variation sequence subtable.
 * @param f (Font*)
 * @return (void)
 */
static void cmap_init(Font* f) {
    int n = t16(f->cmap, 2), best = 0;
    for (int i = 0; i < n; i++) {
        u16 plat = t16(f->cmap, 4 + 8 * (u64)i), enc = t16(f->cmap, 6 + 8 * (u64)i);
        Tab t = tsub(f->cmap, t32(f->cmap, 8 + 8 * (u64)i));
        if (t.n < 6)
            continue;
        int fmt = t16(t, 0);
        if (plat == 0 && enc == 5 && fmt == 14) {
            f->cm_uvs = t;
            continue;
        }
        int r = cmap_rank(plat, enc, fmt);
        if (r > best) {
            best  = r;
            f->cm = t, f->cm_fmt = fmt;
            f->cm_symbol = plat == 3 && enc == 0;
            f->cm_mac    = plat == 1;
        }
    }
}

/**
 * Look up cp in a format 4 subtable; 0 when absent.
 * @param t (Tab)
 * @param cp (u32)
 * @return (u32)
 */
static u32 cmap4(Tab t, u32 cp) {
    if (cp > 0xFFFF)
        return 0;
    u32 segx2 = t16(t, 6) & ~1u, lo = 0, hi = segx2 / 2;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (t16(t, 14 + 2 * (u64)mid) < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo >= segx2 / 2)
        return 0;
    u64 start = 16 + (u64)segx2 + 2 * lo;
    u32 s     = t16(t, start);
    if (cp < s)
        return 0;
    u16 delta = t16(t, start + segx2), ro = t16(t, start + 2 * (u64)segx2);
    if (ro == 0 || ro == 0xFFFF)
        return (cp + delta) & 0xFFFF;
    u16 g = t16(t, start + 2 * (u64)segx2 + ro + 2 * (u64)(cp - s));
    return g ? (g + delta) & 0xFFFF : 0;
}

/**
 * Look up cp in a format 12 subtable, or 13 with many set; 0 when absent.
 * @param t (Tab)
 * @param cp (u32)
 * @param many (bool)
 * @return (u32)
 */
static u32 cmap12(Tab t, u32 cp, bool many) {
    u32 lo = 0, hi = MIN(t32(t, 12), (t.n > 16 ? t.n - 16 : 0) / 12);
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        u64 o   = 16 + 12 * (u64)mid;
        if (cp < t32(t, o))
            hi = mid;
        else if (cp > t32(t, o + 4))
            lo = mid + 1;
        else
            return t32(t, o + 8) + (many ? 0 : cp - t32(t, o));
    }
    return 0;
}

/**
 * Look up a one or two byte code in a format 2 subtable; 0 when absent.
 * @param t (Tab)
 * @param cp (u32)
 * @return (u32)
 */
static u32 cmap2(Tab t, u32 cp) {
    if (cp > 0xFFFF)
        return 0;
    u32 hi = cp >> 8, lo = cp & 0xFF, key = t16(t, 6 + 2 * (u64)hi) / 8;
    if (cp < 256) {
        if (t16(t, 6 + 2 * (u64)lo) != 0)
            return 0;
        key = 0;
    } else if (key == 0)
        return 0;
    u64 sh    = 518 + 8 * (u64)key;
    u32 first = t16(t, sh), count = t16(t, sh + 2);
    if (lo < first || lo >= first + count)
        return 0;
    u16 g = t16(t, sh + 6 + t16(t, sh + 6) + 2 * (u64)(lo - first));
    return g ? (g + t16(t, sh + 4)) & 0xFFFF : 0;
}

static const u16 mac_roman[128] = {
    0xC4,   0xC5,   0xC7,   0xC9,   0xD1,   0xD6,  0xDC,   0xE1,   0xE0,   0xE2,   0xE4,   0xE3,
    0xE5,   0xE7,   0xE9,   0xE8,   0xEA,   0xEB,  0xED,   0xEC,   0xEE,   0xEF,   0xF1,   0xF3,
    0xF2,   0xF4,   0xF6,   0xF5,   0xFA,   0xF9,  0xFB,   0xFC,   0x2020, 0xB0,   0xA2,   0xA3,
    0xA7,   0x2022, 0xB6,   0xDF,   0xAE,   0xA9,  0x2122, 0xB4,   0xA8,   0x2260, 0xC6,   0xD8,
    0x221E, 0xB1,   0x2264, 0x2265, 0xA5,   0xB5,  0x2202, 0x2211, 0x220F, 0x3C0,  0x222B, 0xAA,
    0xBA,   0x3A9,  0xE6,   0xF8,   0xBF,   0xA1,  0xAC,   0x221A, 0x192,  0x2248, 0x2206, 0xAB,
    0xBB,   0x2026, 0xA0,   0xC0,   0xC3,   0xD5,  0x152,  0x153,  0x2013, 0x2014, 0x201C, 0x201D,
    0x2018, 0x2019, 0xF7,   0x25CA, 0xFF,   0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7,   0x201A, 0x201E, 0x2030, 0xC2,  0xCA,   0xC1,   0xCB,   0xC8,   0xCD,   0xCE,
    0xCF,   0xCC,   0xD3,   0xD4,   0xF8FF, 0xD2,  0xDA,   0xDB,   0xD9,   0x131,  0x2C6,  0x2DC,
    0xAF,   0x2D8,  0x2D9,  0x2DA,  0xB8,   0x2DD, 0x2DB,  0x2C7};

/**
 * Look up cp in the selected cmap subtable, uncached; the result may be out of range.
 * @param f (Font*)
 * @param cp (u32)
 * @return (u32)
 */
static u32 cmap_raw(Font* f, u32 cp) {
    Tab t = f->cm;
    if (f->cm_mac && cp >= 0x80) {
        u32 c = 0;
        for (u32 i = 0; i < 128 && !c; i++)
            if (mac_roman[i] == cp)
                c = i + 0x80;
        if (!c)
            return 0;
        cp = c;
    }
    switch (f->cm_fmt) {
    case 0:
        return cp < 256 ? t8(t, 6 + cp) : 0;
    case 2:
        return cmap2(t, cp);
    case 4:
        return cmap4(t, cp);
    case 6: {
        u32 first = t16(t, 6);
        return cp >= first && cp - first < t16(t, 8) ? t16(t, 10 + 2 * (u64)(cp - first)) : 0;
    }
    case 10: {
        u32 first = t32(t, 12);
        return cp >= first && cp - first < t32(t, 16) ? t16(t, 20 + 2 * (u64)(cp - first)) : 0;
    }
    case 12:
        return cmap12(t, cp, false);
    case 13:
        return cmap12(t, cp, true);
    }
    return 0;
}

/**
 * Return the glyph for cp, cached; 0 when the font has none.
 * @param f (Font*)
 * @param cp (u32)
 * @return (u32)
 */
u32 font_glyph(Font* f, u32 cp) {
    u32 slot = (cp ^ cp >> 9) & (ARRAY_LEN(f->cache_cp) - 1);
    if (LIKELY(f->cache_cp[slot] == cp + 1))
        return f->cache_gid[slot];
    u32 g = cmap_raw(f, cp);
    if (!g && f->cm_symbol && cp <= 0xFF)
        g = cmap_raw(f, 0xF000 + cp);
    if (g >= (u32)f->nglyphs)
        g = 0;
    f->cache_cp[slot] = cp + 1, f->cache_gid[slot] = g;
    return g;
}

/**
 * Return the glyph for cp with variation selector vs; 0 when the font has none.
 * @param f (Font*)
 * @param cp (u32)
 * @param vs (u32)
 * @return (u32)
 */
u32 font_glyph_vs(Font* f, u32 cp, u32 vs) {
    Tab t  = f->cm_uvs;
    u32 lo = 0, hi = MIN(t32(t, 6), t.n / 11);
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        u64 o   = 10 + 11 * (u64)mid;
        u32 v   = t24(t, o);
        if (vs < v) {
            hi = mid;
            continue;
        }
        if (vs > v) {
            lo = mid + 1;
            continue;
        }
        u32 defo = t32(t, o + 3), nono = t32(t, o + 7);
        if (nono) {
            Tab m = tsub(t, nono);
            u32 a = 0, b = MIN(t32(m, 0), m.n / 5);
            while (a < b) {
                u32 c = (a + b) / 2, u = t24(m, 4 + 5 * (u64)c);
                if (cp < u)
                    b = c;
                else if (cp > u)
                    a = c + 1;
                else {
                    u32 g = t16(m, 7 + 5 * (u64)c);
                    return g < (u32)f->nglyphs ? g : 0;
                }
            }
        }
        if (defo) {
            Tab d = tsub(t, defo);
            u32 a = 0, b = MIN(t32(d, 0), d.n / 4);
            while (a < b) {
                u32 c = (a + b) / 2, u = t24(d, 4 + 4 * (u64)c);
                if (cp < u)
                    b = c;
                else if (cp > u + t8(d, 7 + 4 * (u64)c))
                    a = c + 1;
                else
                    return font_glyph(f, cp);
            }
        }
        return 0;
    }
    return 0;
}

/**
 * Append a name record as UTF-8; false for an encoding that is not supported.
 * @param t (Tab)
 * @param rec (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool name_decode(Tab t, u32 rec, Buf* out) {
    u16 plat = t16(t, rec), enc = t16(t, rec + 2), len = t16(t, rec + 8);
    Tab s = tcut(t, (u64)t16(t, 4) + t16(t, rec + 10), len);
    if (!s.n)
        return false;
    if (plat == 0 || plat == 3) {
        u16* u   = xmalloc(s.n + 2);
        size_t k = 0;
        for (u32 i = 0; i + 1 < s.n; i += 2)
            u[k++] = t16(s, i);
        utf16_to_utf8(u, k, out);
        free(u);
        return true;
    }
    if (plat == 1 && enc == 0) {
        for (u32 i = 0; i < s.n; i++)
            buf_put_cp(out, s.p[i] < 0x80 ? s.p[i] : mac_roman[s.p[i] - 0x80]);
        return true;
    }
    return false;
}

/**
 * Append the best name with this id, preferring US English; false when there is none.
 * @param f (Font*)
 * @param id (int)
 * @param out (Buf*)
 * @return (bool)
 */
bool font_name(Font* f, int id, Buf* out) {
    int n = t16(f->name, 2), best = -1, rank = 0;
    for (int i = 0; i < n; i++) {
        u32 r = 6 + 12 * (u32)i;
        if (t16(f->name, r + 6) != id)
            continue;
        u16 plat = t16(f->name, r), enc = t16(f->name, r + 2), lang = t16(f->name, r + 4);
        int k = plat == 3 && lang == 0x409           ? 5
                : plat == 1 && enc == 0 && lang == 0 ? 4
                : plat == 0                          ? 3
                : plat == 3                          ? (lang & 0xFF) == 9 ? 3 : 2
                                                     : 0;
        if (k > rank)
            rank = k, best = (int)r;
    }
    return best >= 0 && name_decode(f->name, (u32)best, out);
}

/**
 * Call cb for every family, full and PostScript name (ids 1, 4, 6, 16).
 * @param f (Font*)
 * @param cb (void (*)(void*, int, Str))
 * @param ctx (void*)
 * @return (void)
 */
void font_each_name(Font* f, void (*cb)(void*, int, Str), void* ctx) {
    int n = t16(f->name, 2);
    for (int i = 0; i < n; i++) {
        u32 r  = 6 + 12 * (u32)i;
        int id = t16(f->name, r + 6);
        if (id != 1 && id != 4 && id != 6 && id != 16)
            continue;
        Buf b = {0};
        if (name_decode(f->name, r, &b) && b.n && b.n < 256)
            cb(ctx, id, buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Return the number of faces in a font file or collection; 0 when it is neither.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (int)
 */
int sfnt_num_faces(const u8* p, size_t n) {
    Tab t   = {p, (u32)MIN(n, UINT32_MAX)};
    u32 sig = t32(t, 0);
    if (sig == TAG('t', 't', 'c', 'f'))
        return (int)MIN(t32(t, 8), 1024);
    return sig == 0x00010000 || sig == TAG('O', 'T', 'T', 'O') || sig == TAG('t', 'r', 'u', 'e')
               ? 1
               : 0;
}

static void font_destroy(Font* f);

/**
 * Return a new font id; never 0 before it wraps around. Safe across threads.
 * @return (u32)
 */
u32 font_next_uid(void) {
    static _Atomic u32 n;
    return ++n;
}

/**
 * Find the tables in the directory at base; the first of a kind counts.
 * @param f (Font*)
 * @param t (Tab)
 * @param base (u64)
 * @return (void)
 */
static void find_tables(Font* f, Tab t, u64 base) {
    struct {
        u32 tag;
        Tab* t;
    } want[] = {
        {TAG('h', 'e', 'a', 'd'), &f->head}, {TAG('h', 'h', 'e', 'a'), &f->hhea},
        {TAG('h', 'm', 't', 'x'), &f->hmtx}, {TAG('m', 'a', 'x', 'p'), &f->maxp},
        {TAG('c', 'm', 'a', 'p'), &f->cmap}, {TAG('n', 'a', 'm', 'e'), &f->name},
        {TAG('O', 'S', '/', '2'), &f->os2},  {TAG('B', 'A', 'S', 'E'), &f->base_t},
        {TAG('p', 'o', 's', 't'), &f->post}, {TAG('g', 'l', 'y', 'f'), &f->glyf},
        {TAG('l', 'o', 'c', 'a'), &f->loca}, {TAG('C', 'F', 'F', ' '), &f->cff},
        {TAG('C', 'F', 'F', '2'), &f->cff2}, {TAG('G', 'S', 'U', 'B'), &f->gsub},
        {TAG('G', 'P', 'O', 'S'), &f->gpos}, {TAG('G', 'D', 'E', 'F'), &f->gdef},
        {TAG('k', 'e', 'r', 'n'), &f->kern}, {TAG('m', 'o', 'r', 'x'), &f->morx},
        {TAG('k', 'e', 'r', 'x'), &f->kerx}, {TAG('a', 'n', 'k', 'r'), &f->ankr},
        {TAG('t', 'r', 'a', 'k'), &f->trak}, {TAG('f', 'v', 'a', 'r'), &f->fvar},
        {TAG('a', 'v', 'a', 'r'), &f->avar}, {TAG('g', 'v', 'a', 'r'), &f->gvar},
        {TAG('H', 'V', 'A', 'R'), &f->hvar}, {TAG('M', 'V', 'A', 'R'), &f->mvar},
        {TAG('C', 'O', 'L', 'R'), &f->colr}, {TAG('C', 'P', 'A', 'L'), &f->cpal},
        {TAG('s', 'b', 'i', 'x'), &f->sbix}, {TAG('C', 'B', 'L', 'C'), &f->cblc},
        {TAG('C', 'B', 'D', 'T'), &f->cbdt}, {TAG('v', 'h', 'e', 'a'), &f->vhea},
        {TAG('v', 'm', 't', 'x'), &f->vmtx}, {TAG('V', 'O', 'R', 'G'), &f->vorg},
        {TAG('h', 'v', 'g', 'l'), &f->hvgl}, {TAG('h', 'v', 'p', 'm'), &f->hvpm},
        {TAG('f', 'e', 'a', 't'), &f->feat},
    };

    int nt = t16(t, base + 4);
    for (int i = 0; i < nt; i++) {
        u64 r   = base + 12 + 16 * (u64)i;
        u32 tag = t32(t, r), off = t32(t, r + 8), len = t32(t, r + 12);
        if (off >= t.n)
            continue;
        if (tag == TAG('S', 'T', 'A', 'T'))
            f->has_stat = true;
        for (size_t k = 0; k < ARRAY_LEN(want); k++)
            if (want[k].tag == tag && !want[k].t->n)
                *want[k].t = (Tab){t.p + off, MIN(len, t.n - off)};
    }
}

/**
 * Read the family name, weight and slant, and note families that need special care.
 * @param f (Font*)
 * @return (void)
 */
static void read_style(Font* f) {
    Buf b = {0};
    if (!font_name(f, 16, &b) || !b.n) {
        b.n = 0;
        font_name(f, 1, &b);
    }
    f->family = str_dupz(buf_str(&b));
    buf_free(&b);
    u16 mac = t16(f->head, 44), sel = t16(f->os2, 62);
    f->weight = f->os2.n >= 64 ? t16(f->os2, 4) : 0;
    if (f->weight > 0 && f->weight < 10)
        f->weight *= 100;
    if (f->weight < 1 || f->weight > 1000)
        f->weight = mac & 1 ? 700 : 400;
    f->italic      = f->os2.n >= 64 ? (sel & 1) || (sel & 0x200) : (mac & 2) != 0;
    Str fam        = str_c(f->family);
    f->emoji_scale = f->sbix.n && str_eq(fam, S("Apple Color Emoji"));
    f->legacy_line =
        str_ieq(fam, S("Times")) || str_ieq(fam, S("Helvetica")) || str_ieq(fam, S("Courier"));
}

/**
 * Open a face of an sfnt; returns a new reference or NULL when it is unusable.
 * @param d (FontData*)
 * @param index (int)
 * @return (Font*)
 */
Font* font_open(FontData* d, int index) {
    if (d->n >= UINT32_MAX || index < 0)
        return NULL;
    Tab t = {d->p, (u32)d->n};
    if (index >= sfnt_num_faces(d->p, d->n))
        return NULL;
    u64 base = 0;
    if (t32(t, 0) == TAG('t', 't', 'c', 'f')) {
        base    = t32(t, 12 + 4 * (u64)index);
        u32 sig = t32(t, base);
        if (sig != 0x00010000 && sig != TAG('O', 'T', 'T', 'O') && sig != TAG('t', 'r', 'u', 'e'))
            return NULL;
    }
    Font* f = xcalloc(1, sizeof *f);
    f->refs = 1;
    f->uid  = font_next_uid();
    f->data = d;
    d->refs++;
    f->opsz = -1;

    find_tables(f, t, base);
    f->upem    = t16(f->head, 18);
    f->nglyphs = t16(f->maxp, 4);
    f->nhm     = t16(f->hhea, 34);
    f->nvm     = t16(f->vhea, 34);
    f->loca32  = t16(f->head, 50) != 0;
    bool outlines =
        (f->glyf.p && f->loca.n) || f->cff.n || f->cff2.n || f->sbix.n || f->cbdt.n || f->hvgl.n;
    if (f->loca.n)
        outlines = true;
    if (f->head.n < 54 || f->upem < 16 || f->upem > 16384 || !f->nglyphs || !f->cmap.n ||
        f->hhea.n < 36 || !f->hmtx.n || !outlines) {
        font_destroy(f);
        return NULL;
    }
    f->nhm = MIN(f->nhm, (int)(f->hmtx.n / 4));
    f->nvm = MIN(f->nvm, (int)(f->vmtx.n / 4));
    cmap_init(f);
    var_init_axes(f);
    read_style(f);
    return f;
}

/**
 * Open a face of a downloaded sfnt or WOFF file, which is copied; NULL when unusable.
 * @param data (Str)
 * @param index (int)
 * @return (Font*)
 */
Font* font_load(Str data, int index) {
    if (data.n < 12 || data.n >= UINT32_MAX)
        return NULL;
    u8* p;
    size_t n;
    if (!memcmp(data.p, "wOFF", 4) || !memcmp(data.p, "wOF2", 4)) {
        if (!(p = woff_decode(data, &n)))
            return NULL;
    } else {
        p = xmalloc(n = data.n);
        memcpy(p, data.p, n);
    }
    FontData* d = fdata_new(p, n);
    Font* f     = font_open(d, index);
    fdata_unref(d);
    if (f)
        f->morx = f->kerx = f->ankr = f->trak = f->feat = (Tab){0}, f->legacy_line = false;
    return f;
}

/**
 * Make a font of n glyphs that are drawn by a callback; drop is called when the font goes.
 * @param n (int)
 * @param outline (bool (*)(void* ud, u32 gid, Path* out))
 * @param drop (void (*)(void* ud))
 * @param ud (void*)
 * @return (Font*)
 */
Font* font_custom(int n, bool (*outline)(void* ud, u32 gid, Path* out), void (*drop)(void* ud),
                  void* ud) {
    Font* f      = xcalloc(1, sizeof *f);
    f->refs      = 1;
    f->uid       = font_next_uid();
    f->data      = fdata_new(xcalloc(1, 1), 1);
    f->opsz      = -1;
    f->upem      = 1000;
    f->nglyphs   = n;
    f->draw      = outline;
    f->draw_drop = drop;
    f->draw_ud   = ud;
    return f;
}

/**
 * Free a font with its caches and drop it from the instances of its base.
 * @param f (Font*)
 * @return (void)
 */
static void font_destroy(Font* f) {
    if (f->base) {
        for (size_t i = 0; i < f->base->instances.n; i++)
            if (f->base->instances.p[i] == f) {
                vec_remove(&f->base->instances, i);
                break;
            }
        font_unref(f->base);
    }
    font_free_shaping(f);
    cff_free(f);
    vs_free(&f->hvar_vs);
    vs_free(&f->mvar_vs);
    vs_free(&f->gdef_vs);
    for (size_t i = 0; i < f->bitmaps.n; i++)
        if (f->bitmaps.p[i].s)
            surface_free(f->bitmaps.p[i].s);
    vec_free(&f->bitmaps);
    vec_free(&f->instances);
    free(f->adv);
    free(f->vadv);
    free(f->axes);
    free(f->coords);
    free(f->family);
    if (f->draw_drop)
        f->draw_drop(f->draw_ud);
    fdata_unref(f->data);
    free(f);
}

/**
 * Take a reference; NULL is allowed.
 * @param f (Font*)
 * @return (void)
 */
void font_ref(Font* f) {
    if (f)
        f->refs++;
}

/**
 * Release a reference; the last one frees the font. NULL is allowed.
 * @param f (Font*)
 * @return (void)
 */
void font_unref(Font* f) {
    if (!f || --f->refs > 0)
        return;
    gfx_drop_font(f);
    font_destroy(f);
}

/**
 * Return the horizontal advance of a glyph in font units, variations applied, cached.
 * @param f (Font*)
 * @param gid (u32)
 * @return (f32)
 */
f32 font_adv_units(Font* f, u32 gid) {
    if (gid >= (u32)f->nglyphs)
        return 0;
    if (!f->adv) {
        f->adv = xreallocarray(NULL, (size_t)f->nglyphs, sizeof(f32));
        for (int i = 0; i < f->nglyphs; i++)
            f->adv[i] = NAN;
    }
    if (LIKELY(!isnan(f->adv[gid])))
        return f->adv[gid];
    f32 a = f->nhm ? t16(f->hmtx, 4 * (u64)MIN(gid, (u32)f->nhm - 1)) : 0;
    if (f->coords) {
        bool ok = false;
        f32 d   = var_hadvance(f, gid, &ok), pa;
        if (ok)
            a += d;
        else if (f->gvar.n && glyf_phantom_adv(f, gid, &pa))
            a = pa;
        a = MAX(a, 0);
    }
    return f->adv[gid] = a;
}

/**
 * Return the vertical advance of a glyph in font units; the em without vmtx.
 * @param f (Font*)
 * @param gid (u32)
 * @return (f32)
 */
f32 font_vadv_units(Font* f, u32 gid) {
    if (gid >= (u32)f->nglyphs || !f->nvm)
        return f->upem;
    return t16(f->vmtx, 4 * (u64)MIN(gid, (u32)f->nvm - 1));
}

/**
 * Return the horizontal advance of a glyph in px at a font size.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @return (f32)
 */
f32 font_advance(Font* f, u32 gid, f32 size) {
    f32 a = font_adv_units(f, gid) * font_draw_size(f, size) / f->upem;
    return f->emoji_scale ? roundf(a) : a;
}

/**
 * Return the vertical advance of a glyph in px at a font size.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @return (f32)
 */
f32 font_vert_advance(Font* f, u32 gid, f32 size) {
    return font_vadv_units(f, gid) * size / f->upem;
}

/**
 * Get ascent, descent (positive) and line gap in em, from hhea or OS/2.
 * @param f (Font*)
 * @param asc (f32*)
 * @param desc (f32*)
 * @param gap (f32*)
 * @return (void)
 */
void font_metrics_raw(Font* f, f32* asc, f32* desc, f32* gap) {
    f32 u = f->upem, a = ti16(f->hhea, 4), d = -ti16(f->hhea, 6), g = ti16(f->hhea, 8);
    if (f->has_stat && f->os2.n >= 78 && t16(f->os2, 62) & 0x80)
        a = ti16(f->os2, 68), d = -ti16(f->os2, 70), g = ti16(f->os2, 72);
    else if (a == 0 && d == 0 && f->os2.n >= 78) {
        a = ti16(f->os2, 68), d = -ti16(f->os2, 70), g = ti16(f->os2, 72);
        if (a == 0 && d == 0)
            a = t16(f->os2, 74), d = t16(f->os2, 76), g = 0;
    }
    if (f->coords && f->mvar.n) {
        a += var_metric(f, TAG('h', 'a', 's', 'c'));
        d -= var_metric(f, TAG('h', 'd', 's', 'c'));
        g += var_metric(f, TAG('h', 'l', 'g', 'p'));
    }
    *asc = roundf(a / u * 65536) / 65536, *desc = roundf(fabsf(d) / u * 65536) / 65536,
    *gap = roundf(g / u * 65536) / 65536;
}

/**
 * Apple Color Emoji is drawn larger than asked at text sizes: 1.25x up to 16px, easing back to 1x
 * at 24px.
 * @param f (Font*)
 * @param size (f32)
 * @return (f32)
 */
f32 font_draw_size(Font* f, f32 size) {
    if (!f->emoji_scale || size >= 24)
        return size;
    return size <= 16 ? size * 1.25f : 12 + size / 2;
}

/**
 * The horizontal axis of BASE, of the first script (DFLT sorts first).
 * @param f (Font*)
 * @return (void)
 */
static void read_base(Font* f) {
    static const u32 want[] = {TAG('h', 'a', 'n', 'g'), TAG('m', 'a', 't', 'h'),
                               TAG('i', 'd', 'e', 'o'), TAG('i', 'd', 't', 'p'),
                               TAG('i', 'c', 'f', 'b'), TAG('i', 'c', 'f', 't'),
                               TAG('r', 'o', 'm', 'n')};
    const Tab t             = f->base_t;
    for (size_t i = 0; i < ARRAY_LEN(f->baselines); i++)
        f->baselines[i] = NAN;
    const u32 axis = t.n >= 8 ? t16(t, 4) : 0;
    if (!axis || !t16(t, axis) || !t16(t, axis + 2))
        return;
    const u32 tags = axis + t16(t, axis), list = axis + t16(t, axis + 2);
    if (!t16(t, list))
        return;
    const u32 script = list + t16(t, list + 6), values = script + t16(t, script);
    if (values == script)
        return;
    const u32 n = MIN(t16(t, tags), t16(t, values + 2));
    for (u32 i = 0; i < n; i++) {
        const u32 off = t16(t, values + 4 + 2 * i), tag = t32(t, tags + 2 + 4 * i);
        for (size_t k = 0; off && k < ARRAY_LEN(want); k++)
            if (tag == want[k])
                f->baselines[k] = ti16(t, values + off + 2) / f->upem;
    }
}

/**
 * Heights of flat and round letters, measured: OS/2 values are absent or wrong in too many fonts.
 * @param f (Font*)
 * @return (void)
 */
static void measure_heights(Font* f) {
    f32 u = f->upem, h = 0;
    Rect r, o;
    u32 x = font_glyph(f, 'x'), H = font_glyph(f, 'H'), O = font_glyph(f, 'O');
    bool v2 = f->os2.n >= 90 && t16(f->os2, 0) >= 2;
    if (x && font_extents(f, x, &r))
        f->x_top = -r.y;
    else
        f->x_top = v2 && ti16(f->os2, 86) > 0
                       ? (ti16(f->os2, 86) + var_metric(f, TAG('x', 'h', 'g', 't'))) / u
                       : 0;
    if (v2 && ti16(f->os2, 88) > 0)
        h = (ti16(f->os2, 88) + var_metric(f, TAG('c', 'p', 'h', 't'))) / u;
    else if (H && O && font_extents(f, H, &r) && font_extents(f, O, &o))
        h = -(r.y + o.y) / 2;
    f->cap_top = h;
    read_base(f);
    f->measured = true;
}

/**
 * Return the baselines in px above the alphabetic one, estimated where BASE has none.
 * @param f (Font*)
 * @param size (f32)
 * @return (FontBaselines)
 */
FontBaselines font_baselines(Font* f, f32 size) {
    const FontMetrics m = font_metrics(f, size);
    const f32 *t = f->baselines, em = ((m.ascent + m.descent) - size) / 2;
    FontBaselines b = {.alphabetic = isnan(t[6]) ? 0 : t[6] * size,
                       .hanging    = isnan(t[0]) ? m.ascent * 0.8f : t[0] * size,
                       .math       = isnan(t[1]) ? m.ascent * 0.5f : t[1] * size};
    b.ideo_under    = isnan(t[2]) ? em - m.descent : t[2] * size;
    b.ideo_over     = isnan(t[3]) ? isnan(t[2]) ? m.ascent - em : b.ideo_under + size : t[3] * size;
    b.face_under    = isnan(t[4]) ? b.ideo_under : t[4] * size;
    b.face_over     = isnan(t[5]) ? b.ideo_over : t[5] * size;
    b.central       = (b.ideo_under + b.ideo_over) / 2;
    return b;
}

/**
 * Get the outline bounds of a glyph in em, y down; false when it has no outline.
 * @param f (Font*)
 * @param gid (u32)
 * @param r (Rect*)
 * @return (bool)
 */
bool font_glyph_box(Font* f, u32 gid, Rect* r) { return font_extents(f, gid, r); }

/**
 * Return the metrics in px at a font size, estimated where the font has none.
 * @param f (Font*)
 * @param size (f32)
 * @return (FontMetrics)
 */
FontMetrics font_metrics(Font* f, f32 size) {
    FontMetrics m = {0};
    f32 a, d, g, u = f->upem;
    f32 css = size;
    size    = font_draw_size(f, size);
    font_metrics_raw(f, &a, &d, &g);
    m.ascent = roundf(a * size), m.descent = roundf(d * size);
    if (f->legacy_line)
        m.ascent += floorf((m.ascent + m.descent) * 0.15f + 0.5f);
    if (f->adjusted) {
        const FontAdjust* o = &f->adjust;
        m.ascent            = isnan(o->ascent) ? m.ascent : roundf(o->ascent * o->size * size);
        m.descent           = isnan(o->descent) ? m.descent : roundf(o->descent * o->size * size);
        g                   = isnan(o->line_gap) ? g : o->line_gap * o->size;
    }
    if (g == 0 && !strcmp(f->family, "Symbol"))
        g = 0.2f;
    m.line_gap = MAX(roundf(g * size), 0);
    if (!f->measured)
        measure_heights(f);
    f32 xh       = f->x_top > 0     ? f->x_top
                   : f->cap_top > 0 ? floorf(f->cap_top * u * 2 / 3 + 0.01f) / u
                                    : floorf(a * u * 2 / 3 + 0.01f) / u;
    f32 cap      = f->cap_top > 0 ? f->cap_top
                   : f->x_top > 0 ? f->x_top * 4 / 3
                                  : floorf(a * u * 8 / 9 + 0.01f) / u;
    m.x_height   = xh * css;
    m.cap_height = cap * css;
    f32 up = ti16(f->post, 8), ut = ti16(f->post, 10), sp = 0, st = 0;
    if (f->os2.n >= 30)
        st = ti16(f->os2, 26), sp = ti16(f->os2, 28);
    if (f->coords && f->mvar.n) {
        up += var_metric(f, TAG('u', 'n', 'd', 'o')), ut += var_metric(f, TAG('u', 'n', 'd', 's'));
        sp += var_metric(f, TAG('s', 't', 'r', 'o')), st += var_metric(f, TAG('s', 't', 'r', 's'));
    }
    if (ut <= 0)
        ut = u * 0.05f;
    if (up == 0)
        up = -u * 0.1f;
    if (st <= 0)
        st = ut;
    m.underline_pos = -up / u * size, m.underline_thick = ut / u * size;
    m.strike_thick = st / u * size;
    m.strike_pos   = sp > 0 ? sp / u * size : m.x_height * 0.5f + m.strike_thick * 0.5f;
    u32 z = font_glyph(f, '0'), w = font_glyph(f, 0x6C34);
    m.zero_width = z ? font_adv_units(f, z) * size / u : size * 0.5f;
    m.ideo_width = w ? font_adv_units(f, w) * css / u : css;
    if (f->emoji_scale)
        m.zero_width = roundf(m.zero_width);
    return m;
}

/**
 * Get the outline bounds of a glyph in em, y down; false when it has no outline.
 * @param f (Font*)
 * @param gid (u32)
 * @param r (Rect*)
 * @return (bool)
 */
bool font_extents(Font* f, u32 gid, Rect* r) {
    Path p  = {0};
    bool ok = font_outline(f, gid, &p) && p.pts.n;
    if (ok)
        *r = path_bounds(&p);
    path_free(&p);
    return ok;
}

/**
 * Append an empty box as wide as the missing glyph, in em units.
 * @param f (Font*)
 * @param out (Path*)
 * @return (void)
 */
static void missing_box(Font* f, Path* out) {
    const f32 adv = font_adv_units(f, 0) / f->upem, line = 0.04f;
    f32 l = adv * 0.1f, r = adv * 0.9f, t = -0.65f, b = 0;
    if (r - l < 3 * line)
        return;
    path_move(out, l, b), path_line(out, l, t), path_line(out, r, t), path_line(out, r, b);
    path_close(out);
    l += line, t += line, r -= line, b -= line;
    path_move(out, l, b), path_line(out, r, b), path_line(out, r, t), path_line(out, l, t);
    path_close(out);
}

/**
 * Append the outline of a glyph in em units, y down; false when there is none.
 * @param f (Font*)
 * @param gid (u32)
 * @param out (Path*)
 * @return (bool)
 */
bool font_outline(Font* f, u32 gid, Path* out) {
    if (gid >= (u32)f->nglyphs)
        return false;
    if (f->draw)
        return f->draw(f->draw_ud, gid, out);
    const size_t was = out->pts.n;
    const bool ok    = f->cff.n || f->cff2.n ? cff_outline(f, gid, out)
                       : f->hvgl.n           ? hvgl_outline(f, gid, out)
                                             : glyf_outline(f, gid, out);
    if (gid || out->pts.n > was || !f->data->mapped)
        return ok;
    missing_box(f, out);
    return true;
}

/**
 * Return the primary family name, owned by the font.
 * @param f (Font*)
 * @return (Str)
 */
Str font_family(Font* f) { return str_c(f->family); }

/**
 * Return the CSS weight, 1 to 1000.
 * @param f (Font*)
 * @return (int)
 */
int font_weight(Font* f) { return f->weight; }

/**
 * Tell whether the face is italic or oblique.
 * @param f (Font*)
 * @return (bool)
 */
bool font_italic(Font* f) { return f->italic; }

/**
 * Tell whether the font has colour bitmaps or colour layers.
 * @param f (Font*)
 * @return (bool)
 */
bool font_has_color(Font* f) { return f->sbix.n || f->cbdt.n || (f->colr.n && f->cpal.n); }

/**
 * Return the width class as a CSS percentage, 100 when unknown.
 * @param f (Font*)
 * @return (f32)
 */
f32 font_stretch(Font* f) {
    static const f32 pct[10] = {100, 50, 62.5f, 75, 87.5f, 100, 112.5f, 125, 150, 200};
    u16 w                    = f->os2.n >= 8 ? t16(f->os2, 6) : 5;
    return pct[w < 10 ? w : 5];
}
