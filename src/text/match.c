#include "internal.h"
#include "os.h"
#include "unicode.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>

#define FEAT(s) TAG((s)[0], (s)[1], (s)[2], (s)[3])

#define COVER_PAGES 0x400

typedef struct Face {
    char *path, *full, *ps;
    int index, weight, style;
    f32 stretch;
    int wmin, wmax;
    f32 smin, smax;
    u64 pages[COVER_PAGES / 64];
    Font* font;
    bool failed;
} Face;

typedef struct Family {
    VEC(int) faces;
    Str name;
} Family;

static _Thread_local VEC(Face) g_faces;
static _Thread_local Map g_families, g_byname;
static _Thread_local bool g_indexed;
#define INDEX_MAGIC "cbrowser-fonts 8"

/**
 * Copy s to buf in ASCII lowercase, cut to cap bytes.
 * @param s (Str)
 * @param buf (char*)
 * @param cap (size_t)
 * @return (Str)
 */
static Str lower_tmp(Str s, char* buf, size_t cap) {
    size_t n = MIN(s.n, cap);
    for (size_t i = 0; i < n; i++)
        buf[i] = (char)ch_lower(s.p[i]);
    return str_n(buf, n);
}

/**
 * Add a face to the family of that name, matched without case.
 * @param name (Str)
 * @param face (int)
 * @return (void)
 */
static void add_family(Str name, int face) {
    char tmp[256];
    Str k     = lower_tmp(name, tmp, sizeof tmp);
    Family* f = map_get(&g_families, k);
    if (!f) {
        f       = xcalloc(1, sizeof *f);
        f->name = str_c(str_dupz(name));
        map_set(&g_families, k, f);
    }
    if (!f->faces.n || vec_last(&f->faces) != face)
        vec_push(&f->faces, face);
}

/**
 * Register a face under its full or PostScript name; the first face with a name wins.
 * @param name (Str)
 * @param face (int)
 * @return (void)
 */
static void add_byname(Str name, int face) {
    char tmp[256];
    Str k = lower_tmp(name, tmp, sizeof tmp);
    if (k.n && !map_has(&g_byname, k))
        map_set(&g_byname, k, (void*)(uintptr_t)(face + 1));
}

/**
 * Set the coverage bits of the 256-code-point pages that lo..hi touches.
 * @param pages (u64*)
 * @param lo (u32)
 * @param hi (u32)
 * @return (void)
 */
static void mark_pages(u64* pages, u32 lo, u32 hi) {
    for (u32 p = lo >> 8; p <= hi >> 8 && p < COVER_PAGES; p++)
        pages[p / 64] |= 1ull << (p % 64);
}

/**
 * Mark the pages that a font's cmap covers; may mark too many.
 * @param f (const Font*)
 * @param pages (u64*)
 * @return (void)
 */
static void cmap_pages(const Font* f, u64* pages) {
    Tab t = f->cm;
    if (f->cm_fmt == 4) {
        u32 n = t16(t, 6) / 2;
        for (u32 i = 0; i < n; i++) {
            u32 e = t16(t, 14 + 2 * (u64)i), s = t16(t, 16 + 2 * (u64)n + 2 * (u64)i);
            if (s <= e && s != 0xFFFF)
                mark_pages(pages, s, e);
        }
    } else if (f->cm_fmt == 12 || f->cm_fmt == 13) {
        u32 n = MIN(t32(t, 12), t.n / 12);
        for (u32 i = 0; i < n; i++) {
            u32 s = t32(t, 16 + 12 * (u64)i), e = t32(t, 20 + 12 * (u64)i);
            if (s <= e && s < 0x110000)
                mark_pages(pages, s, MIN(e, 0x10FFFF));
        }
    } else
        mark_pages(pages, 0, 0xFFFF);
}

typedef struct NameCtx {
    Buf fams;
    VEC(u32) seen;
} NameCtx;

/**
 * Collect the distinct family names (ids 1 and 16) of a face; callback of font_each_name.
 * @param ctx (void*)
 * @param id (int)
 * @param s (Str)
 * @return (void)
 */
static void on_name(void* ctx, int id, Str s) {
    NameCtx* c = ctx;
    if (id != 1 && id != 16)
        return;
    u32 h = (u32)str_hash(s);
    for (size_t i = 0; i < c->seen.n; i++)
        if (c->seen.p[i] == h)
            return;
    vec_push(&c->seen, h);
    if (c->fams.n)
        buf_putc(&c->fams, '\x1f');
    for (size_t i = 0; i < s.n; i++)
        buf_putc(&c->fams, (u8)s.p[i] < 0x20 ? ' ' : s.p[i]);
}

/**
 * One line per face: path, index, weight, stretch, style, ranges, coverage, families, full name,
 * PostScript name.
 * @param path (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void index_file(const char* path, Buf* out) {
    FontData* d = fdata_from_file(path);
    if (!d)
        return;
    int n = sfnt_num_faces(d->p, d->n);
    for (int i = 0; i < n && i < 64; i++) {
        Font* f = font_open(d, i);
        if (!f)
            continue;
        NameCtx c = {0};

        Buf fam = {0}, full = {0}, ps = {0};
        font_name(f, 16, &fam);
        on_name(&c, 16, buf_str(&fam));
        font_each_name(f, on_name, &c);
        font_name(f, 4, &full);
        font_name(f, 6, &ps);
        int wmin = f->weight, wmax = f->weight, style = f->italic ? 1 : 0;
        f32 smin = font_stretch(f), smax = smin, st = smin;
        for (int k = 0; k < f->naxes; k++) {
            const Axis* a = &f->axes[k];
            if (a->tag == FEAT("wght") && a->max >= 50)
                wmin = (int)a->min, wmax = (int)a->max;
            else if (a->tag == FEAT("wdth") && a->max >= 25)
                smin = a->min, smax = a->max;
        }
        u64 pages[COVER_PAGES / 64] = {0};
        cmap_pages(f, pages);
        buf_printf(out, "%s\t%d\t%d\t%g\t%d\t%d\t%d\t%g\t%g\t", path, i, f->weight, (f64)st, style,
                   wmin, wmax, (f64)smin, (f64)smax);
        for (size_t k = 0; k < ARRAY_LEN(pages); k++)
            buf_printf(out, "%llx,", (unsigned long long)pages[k]);
        buf_putc(out, '\t');
        buf_puts(out, buf_str(&c.fams));
        buf_putc(out, '\t');
        for (size_t k = 0; k < full.n; k++)
            buf_putc(out, (u8)full.p[k] < 0x20 ? ' ' : full.p[k]);
        buf_putc(out, '\t');
        for (size_t k = 0; k < ps.n; k++)
            buf_putc(out, (u8)ps.p[k] < 0x20 ? ' ' : ps.p[k]);
        buf_putc(out, '\n');
        buf_free(&fam), buf_free(&full), buf_free(&ps), buf_free(&c.fams);
        vec_free(&c.seen);
        font_unref(f);
    }
    fdata_unref(d);
}

/**
 * Cut the text up to the next sep, or all of it, off the front of *line.
 * @param line (Str*)
 * @param sep (char)
 * @return (Str)
 */
static Str next_field(Str* line, char sep) {
    ptrdiff_t i = str_find_ch(*line, sep);
    Str f       = i < 0 ? *line : str_n(line->p, (size_t)i);
    *line       = i < 0 ? str_n(line->p + line->n, 0) : str_sub(*line, (size_t)i + 1, line->n);
    return f;
}

/**
 * Cut the next field off *line and parse it as a number.
 * @param line (Str*)
 * @param sep (char)
 * @return (f64)
 */
static f64 num_field(Str* line, char sep) {
    char b[64];
    Str f    = next_field(line, sep);
    size_t n = MIN(f.n, sizeof b - 1);
    memcpy(b, f.p, n);
    b[n] = 0;
    return strtod(b, NULL);
}

/**
 * Fill the font tables from the text of an index, skipping its header line.
 * @param s (Str)
 * @return (void)
 */
static void index_parse(Str s) {
    next_field(&s, '\n');
    while (s.n) {
        Str l = next_field(&s, '\n');
        if (!l.n)
            continue;
        Face f  = {.path = str_dupz(next_field(&l, '\t'))};
        f.index = (int)num_field(&l, '\t'), f.weight = (int)num_field(&l, '\t'),
        f.stretch = (f32)num_field(&l, '\t'), f.style = (int)num_field(&l, '\t');
        f.wmin = (int)num_field(&l, '\t'), f.wmax = (int)num_field(&l, '\t'),
        f.smin = (f32)num_field(&l, '\t'), f.smax = (f32)num_field(&l, '\t');
        Str pages = next_field(&l, '\t'), fams = next_field(&l, '\t');
        for (size_t k = 0; k < ARRAY_LEN(f.pages); k++) {
            Str h = next_field(&pages, ',');
            for (size_t i = 0; i < h.n; i++)
                f.pages[k] = f.pages[k] << 4 | (u64)MAX(ch_hex(h.p[i]), 0);
        }
        f.full = str_dupz(next_field(&l, '\t')), f.ps = str_dupz(next_field(&l, '\t'));
        int at = (int)g_faces.n;
        vec_push(&g_faces, f);
        while (fams.n)
            add_family(next_field(&fams, '\x1f'), at);
        add_byname(str_c(f.ps), at);
        add_byname(str_c(f.full), at);
    }
}

/**
 * Compare two C strings for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_path(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

typedef VEC(char*) Paths;

/**
 * Append the font files in a directory, sorted, and mix their state into the hash h. The hash is
 * kept in a file, so it cannot use str_hash, which is seeded per process.
 * @param dir (const char*)
 * @param files (Paths*)
 * @param h (u64)
 * @param depth (int) of the directory below the one that was asked for
 * @return (u64)
 */
static u64 list_fonts(const char* dir, Paths* files, u64 h, int depth) {
    OsDir* d = os_dir_open(dir);
    if (!d)
        return h;
    size_t first = files->n;
    for (const char* name; (name = os_dir_next(d));) {
        Str n = str_c(name);
        char p[2048];
        OsStat st;
        if (n.p[0] == '.')
            continue;
        snprintf(p, sizeof p, "%s/%s", dir, name);
        if (os_fonts.deep && depth < 6 && os_stat(p, &st) && st.dir) {
            h = list_fonts(p, files, h, depth + 1);
            continue;
        }
        if (n.n < 5)
            continue;
        Str ext = str_sub(n, n.n - 4, n.n);
        if (!str_ieq(ext, S(".ttf")) && !str_ieq(ext, S(".ttc")) && !str_ieq(ext, S(".otf")) &&
            !str_ieq(ext, S(".otc")))
            continue;
        if (str_starts(n, S("LastResort")))
            continue;
        vec_push(files, str_dupz(str_c(p)));
    }
    os_dir_close(d);
    if (files->n > first)
        qsort(files->p + first, files->n - first, sizeof(char*), cmp_path);
    for (size_t k = first; k < files->n; k++) {
        OsStat st;
        if (!os_stat(files->p[k], &st))
            continue;
        for (const char* c = files->p[k]; *c; c++)
            h = (h ^ (u8)*c) * 1099511628211ull;
        h = (h ^ st.size) * 1099511628211ull;
        h = (h ^ (u64)(st.mtime / 1000)) * 1099511628211ull;
    }
    return h;
}

static Buf g_index_text;

/**
 * Read the index of the installed fonts from the cache file, or scan them and write it.
 * @return (void)
 */
static void read_index(void) {
    Paths files = {0};
    u64 h       = 1469598103934665603ull;
    for (int i = 0; os_font_dir(i); i++)
        h = list_fonts(os_font_dir(i), &files, h, 0);
    const char* cache = os_folder(OS_CACHE);
    char head[64], file[1100];
    snprintf(head, sizeof head, INDEX_MAGIC " %016llx\n", (unsigned long long)h);
    snprintf(file, sizeof file, "%s/fonts.idx", cache);
    Buf* b = &g_index_text;
    if (!file_read(file, b) || !str_starts(buf_str(b), str_c(head))) {
        b->n = 0;
        buf_puts(b, str_c(head));
        for (size_t k = 0; k < files.n; k++)
            index_file(files.p[k], b);
        if (os_make_dirs(cache))
            file_replace(file, buf_str(b), false);
    }
    for (size_t k = 0; k < files.n; k++)
        free(files.p[k]);
    vec_free(&files);
}

/**
 * Find the installed fonts, once for all threads; the others wait for the first.
 * @return (void)
 */
void text_find_fonts(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, read_index);
}

/**
 * Append the list of installed fonts, as it is kept on disk.
 * @param out (Buf*)
 * @return (void)
 */
void text_index(Buf* out) {
    text_find_fonts();
    buf_puts(out, buf_str(&g_index_text));
}

/**
 * Learn what fonts are installed; once per thread.
 * @return (void)
 */
static void index_build(void) {
    if (g_indexed)
        return;
    g_indexed = true;
    Buf b     = {0};
    if (text_source)
        text_source->index(text_source->ud, &b);
    else
        text_index(&b);
    index_parse(buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether a file belongs to an installed font.
 * @param path (Str)
 * @return (bool)
 */
bool text_installed(Str path) {
    index_build();
    for (size_t i = 0; i < g_faces.n; i++)
        if (str_eq(str_c(g_faces.p[i].path), path))
            return true;
    return false;
}

/**
 * Return the font of a face, loaded on first use, or NULL; owned by the face.
 * @param f (Face*)
 * @return (Font*)
 */
static Font* face_font(Face* f) {
    if (!f->font && !f->failed) {
        FontData* d = fdata_from_file(f->path);
        f->font     = d ? font_open(d, f->index) : NULL;
        fdata_unref(d);
        f->failed = !f->font;
    }
    return f->font;
}

/**
 * Tell whether a face has a glyph for cp; loads it only when its pages allow that.
 * @param f (Face*)
 * @param cp (u32)
 * @return (bool)
 */
static bool face_covers(Face* f, u32 cp) {
    if (cp >> 8 < COVER_PAGES && !(f->pages[cp >> 14] >> (cp >> 8 & 63) & 1))
        return false;
    return face_font(f) && font_glyph(f->font, cp);
}

typedef struct Want {
    int weight, style;
    f32 stretch;
} Want;

/**
 * Return the CSS matching distance of a face from w; smaller is better.
 * @param w (const Want*)
 * @param wmin (int)
 * @param wmax (int)
 * @param smin (f32)
 * @param smax (f32)
 * @param style (int)
 * @return (f64)
 */
static f64 match_cost(const Want* w, int wmin, int wmax, f32 smin, f32 smax, int style) {
    f64 s = 0, t, g = 0;
    if (w->stretch < smin)
        s = (w->stretch <= 100 ? 1000 : 0) + (f64)(smin - w->stretch);
    else if (w->stretch > smax)
        s = (w->stretch <= 100 ? 0 : 1000) + (f64)(w->stretch - smax);
    if (style == w->style)
        t = 0;
    else if (w->style == 0)
        t = style == 2 ? 1 : 2;
    else
        t = style == 0 ? 2 : 1;
    int d = w->weight;
    if (d < wmin || d > wmax) {
        bool above = wmin > d;
        int dist   = above ? wmin - d : d - wmax;
        if (d >= 400 && d <= 500)
            g = above && wmin <= 500 ? dist : above ? 2000 + dist : 1000 + dist;
        else if (d < 400)
            g = above ? 1000 + dist : dist;
        else
            g = above ? dist : 1000 + dist;
    }
    return s * 1e8 + t * 1e6 + g;
}

/**
 * Return how many coverage pages a face has.
 * @param f (const Face*)
 * @return (int)
 */
static int page_count(const Face* f) {
    int n = 0;
    for (size_t i = 0; i < ARRAY_LEN(f->pages); i++)
        n += __builtin_popcountll(f->pages[i]);
    return n;
}

/**
 * Return the best face of a family that covers cp (any for 0), or NULL.
 * @param fam (const Family*)
 * @param w (const Want*)
 * @param cp (u32)
 * @return (Face*)
 */
static Face* family_match(const Family* fam, const Want* w, u32 cp) {
    Face* best = NULL;
    f64 bc     = 0;
    for (size_t i = 0; i < fam->faces.n; i++) {
        Face* f = &g_faces.p[fam->faces.p[i]];
        if (cp && !face_covers(f, cp))
            continue;
        f64 c = match_cost(w, f->wmin, f->wmax, f->smin, f->smax, f->style);
        if (!best || c < bc || (c == bc && page_count(f) > page_count(best)))
            best = f, bc = c;
    }
    return best;
}

/**
 * Find an installed family by name without case, or NULL.
 * @param name (Str)
 * @return (Family*)
 */
static Family* family_find(Str name) {
    index_build();
    char tmp[256];
    return map_get(&g_families, lower_tmp(name, tmp, sizeof tmp));
}

/**
 * Find the first installed family of the names, separated by "|", in a table of the system.
 * @param names (const char*) may be NULL
 * @return (Family*)
 */
static Family* family_first(const char* names) {
    Family* fam = NULL;
    for (Str s = str_c(names ? names : ""); s.n && !fam;)
        fam = family_find(next_field(&s, '|'));
    return fam;
}

typedef struct WebFace {
    u32 id;
    Atom family;
    int wmin, wmax;
    f32 smin, smax;
    int style;
    u32* ranges;
    int nranges;
    Font* font;
    bool dead;
    FontAdjust adjust;
} WebFace;

struct FontStack {
    FontSet* fs;
    u64 hash;
    Atom* families;
    int nfamilies;
    f32 size;
    int weight;
    f32 stretch;
    int style;
    Atom lang;
    FontVariation* vars;
    int nvars;
    bool plain_size;
    u8 no_synthesis, adjust_by;
    f32 adjust;
    VEC(StackEnt) ents;
    int nauthor;
    int primary;
    i16 ascii[128];

    struct {
        u32 cp;
        i32 ent;
    } memo[256];

    WordCache* words;
    bool serif, retired;
};

struct FontSet {
    VEC(WebFace) faces;
    u32 next_id, generation;
    FontStack** slots;
    size_t cap, n;
    VEC(FontStack*) retired;
};

static _Thread_local FontSet g_nofaces = {.next_id = 1, .generation = 1};

/**
 * Create an empty font set; free it with fontset_free.
 * @return (FontSet*)
 */
FontSet* fontset_new(void) {
    FontSet* fs = xcalloc(1, sizeof *fs);
    fs->next_id = fs->generation = 1;
    return fs;
}

/**
 * Free a cascade with its fonts and word cache.
 * @param st (FontStack*)
 * @return (void)
 */
static void stack_free(FontStack* st) {
    wordcache_free(st->words);
    for (size_t i = 0; i < st->ents.n; i++)
        font_unref(st->ents.p[i].font);
    vec_free(&st->ents);
    free(st->families);
    free(st->vars);
    free(st);
}

/**
 * Free a font set with its faces and all cascades made from it; NULL is allowed.
 * @param fs (FontSet*)
 * @return (void)
 */
void fontset_free(FontSet* fs) {
    if (!fs)
        return;
    for (size_t i = 0; i < fs->cap; i++)
        if (fs->slots[i])
            stack_free(fs->slots[i]);
    for (size_t i = 0; i < fs->retired.n; i++)
        stack_free(fs->retired.p[i]);
    for (size_t i = 0; i < fs->faces.n; i++) {
        free(fs->faces.p[i].ranges);
        font_unref(fs->faces.p[i].font);
    }
    free(fs->slots);
    vec_free(&fs->retired);
    vec_free(&fs->faces);
    free(fs);
}

/**
 * Return the lowercase atom of a family name.
 * @param s (Str)
 * @return (Atom)
 */
static Atom family_atom(Str s) { return atom_lower(s); }

/**
 * A face changed: cascades naming its family are rebuilt on next use; others stay valid.
 * @param fs (FontSet*)
 * @param family (Atom)
 * @return (void)
 */
static void fontset_touch(FontSet* fs, Atom family) {
    fs->generation++;
    FontStack** old = fs->slots;
    size_t oc       = fs->cap;
    fs->slots       = oc ? xcalloc(oc, sizeof *old) : NULL;
    fs->n           = 0;
    for (size_t i = 0; i < oc; i++) {
        FontStack* st = old[i];
        if (!st)
            continue;
        bool hit = false;
        for (int k = 0; k < st->nfamilies && !hit; k++)
            hit = st->families[k] == family;
        if (hit) {
            wordcache_free(st->words);
            st->words   = NULL;
            st->retired = true;
            vec_push(&fs->retired, st);
            continue;
        }
        size_t j = st->hash & (oc - 1);
        while (fs->slots[j])
            j = (j + 1) & (oc - 1);
        fs->slots[j] = st;
        fs->n++;
    }
    free(old);
}

/**
 * Add a web font face, font NULL while it loads; ranges are copied. Returns its id.
 * @param fs (FontSet*)
 * @param family (Str)
 * @param wmin (int)
 * @param wmax (int)
 * @param smin (f32)
 * @param smax (f32)
 * @param style (int)
 * @param ranges (const u32*)
 * @param nranges (int)
 * @param font (Font*)
 * @return (u32)
 */
u32 fontset_add(FontSet* fs, Str family, int wmin, int wmax, f32 smin, f32 smax, int style,
                const u32* ranges, int nranges, Font* font) {
    WebFace f = {.id      = fs->next_id++,
                 .family  = family_atom(family),
                 .wmin    = MIN(wmin, wmax),
                 .wmax    = MAX(wmin, wmax),
                 .smin    = MIN(smin, smax),
                 .smax    = MAX(smin, smax),
                 .style   = style,
                 .nranges = MAX(nranges, 0),
                 .font    = font,
                 .adjust  = {1, NAN, NAN, NAN}};
    if (nranges > 0) {
        f.ranges = xreallocarray(NULL, (size_t)nranges, 2 * sizeof(u32));
        memcpy(f.ranges, ranges, (size_t)nranges * 2 * sizeof(u32));
    }
    font_ref(font);
    vec_push(&fs->faces, f);
    fontset_touch(fs, f.family);
    return f.id;
}

/**
 * Find a live face by its id, or NULL.
 * @param fs (FontSet*)
 * @param id (u32)
 * @return (WebFace*)
 */
static WebFace* web_face(FontSet* fs, u32 id) {
    for (size_t i = 0; i < fs->faces.n; i++)
        if (fs->faces.p[i].id == id && !fs->faces.p[i].dead)
            return &fs->faces.p[i];
    return NULL;
}

/**
 * Set the loaded font of a face, taking its own reference; no-op for an unknown id.
 * @param fs (FontSet*)
 * @param id (u32)
 * @param font (Font*)
 * @return (void)
 */
void fontset_set_font(FontSet* fs, u32 id, Font* font) {
    WebFace* f = web_face(fs, id);
    if (!f || f->font == font)
        return;
    font_ref(font);
    font_unref(f->font);
    f->font = font;
    fontset_touch(fs, f->family);
}

/**
 * Set size-adjust and the metric overrides of a face; no-op for an unknown id.
 * @param fs (FontSet*)
 * @param id (u32)
 * @param a (FontAdjust)
 * @return (void)
 */
void fontset_set_adjust(FontSet* fs, u32 id, FontAdjust a) {
    WebFace* f = web_face(fs, id);
    if (!f || !memcmp(&f->adjust, &a, sizeof a))
        return;
    f->adjust = a;
    fontset_touch(fs, f->family);
}

/**
 * Remove a face; cascades that are still in use stay valid.
 * @param fs (FontSet*)
 * @param id (u32)
 * @return (void)
 */
void fontset_remove(FontSet* fs, u32 id) {
    WebFace* f = web_face(fs, id);
    if (!f)
        return;
    f->dead = true;
    font_unref(f->font);
    f->font = NULL;
    fontset_touch(fs, f->family);
}

/**
 * Return a number that grows with every change of the faces; 0 for NULL.
 * @param fs (const FontSet*)
 * @return (u32)
 */
u32 fontset_generation(const FontSet* fs) { return fs ? fs->generation : 0; }

/**
 * Tell whether cp is in one of n ranges; true for n = 0.
 * @param r (const u32*)
 * @param n (int)
 * @param cp (u32)
 * @return (bool)
 */
static bool in_ranges(const u32* r, int n, u32 cp) {
    if (!n)
        return true;
    for (int i = 0; i < n; i++)
        if (cp >= r[2 * i] && cp <= r[2 * i + 1])
            return true;
    return false;
}

/**
 * The instance of f for this cascade: weight, width, slant and optical size axes, then explicit
 * variations.
 * @param st (const FontStack*)
 * @param f (Font*)
 * @param wmin (int)
 * @param wmax (int)
 * @param smin (f32)
 * @param smax (f32)
 * @return (Font*)
 */
static Font* stack_instance(const FontStack* st, Font* f, int wmin, int wmax, f32 smin, f32 smax) {
    if (!f->naxes) {
        font_ref(f);
        return f;
    }
    u32 tags[MAX_AXES + 8];
    f32 vals[MAX_AXES + 8];
    int n          = 0;
    const Axis* gx = NULL;
    for (int i = 0; i < f->naxes; i++)
        if (f->axes[i].tag == FEAT("wght") && f->axes[i].max < 50)
            gx = &f->axes[i];
    if (gx) {
        int w     = st->weight;
        f32 bold  = gx->def + (gx->max - gx->def) * 0.43f;
        tags[n]   = FEAT("wght"),
        vals[n++] = w < 400    ? gx->def - (gx->def - gx->min) * (f32)MIN(400 - w, 100) / 100
                    : w <= 700 ? gx->def + (bold - gx->def) * (f32)(w - 400) / 300
                               : bold + (gx->max - bold) * (f32)MIN(w - 700, 200) / 200;
    } else {
        tags[n] = FEAT("wght"), vals[n++] = (f32)CLAMP(st->weight, wmin, wmax);
        tags[n] = FEAT("wdth"), vals[n++] = CLAMP(st->stretch, smin, smax);
    }
    if (!st->plain_size)
        tags[n] = FEAT("opsz"), vals[n++] = st->size;
    if (st->style == 1)
        tags[n] = FEAT("ital"), vals[n++] = 1;
    if (st->style) {
        for (int i = 0; i < f->naxes; i++)
            if (f->axes[i].tag == FEAT("slnt"))
                tags[n] = FEAT("slnt"), vals[n++] = MAX(f->axes[i].min, -14);
    }
    for (int i = 0; i < st->nvars && n < (int)ARRAY_LEN(tags); i++)
        tags[n] = FEAT(st->vars[i].tag), vals[n++] = st->vars[i].value;
    return font_instance(f, tags, vals, n);
}

/**
 * Tell whether a font has a variation axis.
 * @param f (const Font*)
 * @param tag (u32)
 * @return (bool)
 */
static bool has_axis(const Font* f, u32 tag) {
    for (int i = 0; i < f->naxes; i++)
        if (f->axes[i].tag == tag)
            return true;
    return false;
}

/**
 * Return the synthetic bold widening for a font size, in em.
 * @param size (f32)
 * @return (f32)
 */
static f32 bold_width(f32 size) {
    f32 t = CLAMP((size - 9) / 27, 0, 1);
    return MAX(1 / 24.f + t * (1 / 32.f - 1 / 24.f) - 0.36f / MAX(size, 1), 0.012f);
}

/**
 * Tell whether a font counts its weight axis from 1.0, as GX fonts do.
 * @param f (const Font*)
 * @return (bool)
 */
static bool gx_weight(const Font* f) {
    for (int i = 0; i < f->naxes; i++)
        if (f->axes[i].tag == FEAT("wght"))
            return f->axes[i].max < 50;
    return false;
}

/**
 * Return what font-size-adjust goes by, in em; 0 when the font does not say.
 * @param f (Font*)
 * @param by (u8) FONT_BY_*
 * @return (f32)
 */
static f32 measure_of(Font* f, u8 by) {
    const FontMetrics m = font_metrics(f, 1);
    const f32 r         = by == FONT_BY_EX    ? m.x_height
                          : by == FONT_BY_CAP ? m.cap_height
                          : by == FONT_BY_CH  ? m.zero_width
                                              : m.ideo_width;
    return MAX(r, 0);
}

/**
 * Give a face its size-adjust and metric overrides, and the size that font-size-adjust asks for.
 * @param st (const FontStack*)
 * @param f (Font*) its reference is taken over
 * @param a (FontAdjust)
 * @return (Font*)
 */
static Font* sized(const FontStack* st, Font* f, FontAdjust a) {
    Font* g = font_adjusted(f, a);
    if (st->adjust_by) {
        const f32 now = measure_of(g, st->adjust_by);
        if (now > 0) {
            a.size *= st->adjust / now;
            font_unref(g);
            g = font_adjusted(f, a);
        }
    }
    font_unref(f);
    return g;
}

/**
 * Make a cascade entry, with synthetic bold and slant where the face lacks them.
 * @param st (const FontStack*)
 * @param f (Font*)
 * @param wmin (int)
 * @param wmax (int)
 * @param smin (f32)
 * @param smax (f32)
 * @param style (int)
 * @param a (FontAdjust)
 * @return (StackEnt)
 */
static StackEnt make_ent(const FontStack* st, Font* f, int wmin, int wmax, f32 smin, f32 smax,
                         int style, FontAdjust a) {
    StackEnt e = {.font = sized(st, stack_instance(st, f, wmin, wmax, smin, smax), a)};
    if (!(st->no_synthesis & 1) && st->weight >= 600 && wmax < 600 && f->weight < 600 &&
        !font_has_color(f) && !gx_weight(f))
        e.synth_bold = bold_width(st->size);
    if (!(st->no_synthesis & 2) && st->style && !style && !has_axis(f, FEAT("slnt")) &&
        !has_axis(f, FEAT("ital")) && !font_has_color(f))
        e.synth_skew = 0.25f;
    return e;
}

/**
 * Add an installed face to a cascade unless it is there; return its index or -1.
 * @param st (FontStack*)
 * @param f (Face*)
 * @return (int)
 */
static int add_system_face(FontStack* st, Face* f) {
    Font* font = f ? face_font(f) : NULL;
    if (!font)
        return -1;
    StackEnt e = make_ent(st, font, f->wmin, f->wmax, f->smin, f->smax, f->style,
                          (FontAdjust){1, NAN, NAN, NAN});
    for (size_t i = 0; i < st->ents.n; i++)
        if (st->ents.p[i].font == e.font && !st->ents.p[i].face_id) {
            font_unref(e.font);
            return (int)i;
        }
    if (st->ents.n >= INT16_MAX - 1) {
        font_unref(e.font);
        return -1;
    }
    vec_push(&st->ents, e);
    return (int)st->ents.n - 1;
}

/**
 * Return the descriptors that a cascade matches faces with.
 * @param st (const FontStack*)
 * @return (Want)
 */
static Want want_of(const FontStack* st) { return (Want){st->weight, st->style, st->stretch}; }

/**
 * Add the best face of an installed family; return its index or -1.
 * @param st (FontStack*)
 * @param name (const char*) or several, see family_first
 * @return (int)
 */
static int add_family_name(FontStack* st, const char* name) {
    Family* fam = family_first(name);
    Want w      = want_of(st);
    return fam ? add_system_face(st, family_match(fam, &w, 0)) : -1;
}

enum { L_NONE, L_JA, L_HANS, L_HANT, L_KO, L_HI };

/**
 * Return the L_* group of a language that has its own generic families.
 * @param lang (Atom)
 * @return (int)
 */
static int lang_group(Atom lang) {
    Str l = lang ? atom_str(lang) : str_n("", 0);
    if (l.n < 2 || (l.n > 2 && l.p[2] != '-' && l.p[2] != '_'))
        return L_NONE;
    Str p = str_sub(l, 0, 2);
    if (str_ieq(p, S("ja")))
        return L_JA;
    if (str_ieq(p, S("ko")))
        return L_KO;
    if (str_ieq(p, S("hi")) || str_ieq(p, S("mr")) || str_ieq(p, S("ne")))
        return L_HI;
    if (!str_ieq(p, S("zh")))
        return L_NONE;
    for (size_t i = 2; i < l.n; i++) {
        Str r = str_sub(l, i + 1, l.n);
        if (str_ieq(str_sub(r, 0, 4), S("hant")))
            return L_HANT;
        if (str_ieq(str_sub(r, 0, 4), S("hans")))
            return L_HANS;
        if (str_ieq(str_sub(r, 0, 2), S("tw")) || str_ieq(str_sub(r, 0, 2), S("hk")) ||
            str_ieq(str_sub(r, 0, 2), S("mo")))
            return L_HANT;
    }
    return L_HANS;
}

/**
 * Return the installed family that stands for a CSS generic, or NULL for other names.
 * @param n (Str)
 * @param lang (int)
 * @return (const char*)
 */
static const char* generic_family(Str n, int lang) {
    for (const OsGenericFont* g = os_fonts.generics; g->name; g++)
        if (str_ieq(n, str_c(g->name)))
            return g->family[lang] ? g->family[lang] : g->family[0];
    return NULL;
}

/**
 * Tell whether a font is a serif one, by its name or its OS/2 class.
 * @param f (const Font*)
 * @return (bool)
 */
static bool is_serif_font(const Font* f) {
    static const char* const names[] = {"Times",
                                        "Times New Roman",
                                        "Georgia",
                                        "Palatino",
                                        "Baskerville",
                                        "Didot",
                                        "Hoefler Text",
                                        "Cochin",
                                        "Charter",
                                        "Songti SC",
                                        "Songti TC",
                                        "Hiragino Mincho ProN",
                                        "AppleMyungjo",
                                        "STIX Two Text",
                                        "STIX Two Math",
                                        "American Typewriter",
                                        "Liberation Serif",
                                        "Noto Serif",
                                        "DejaVu Serif",
                                        "Rockwell",
                                        "Big Caslon",
                                        "Bodoni 72",
                                        "Iowan Old Style",
                                        "Apple Chancery"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (!strcmp(f->family, names[i]))
            return true;
    int cls = t8(f->os2, 30);
    return f->os2.n >= 32 && ((cls >= 1 && cls <= 5) || cls == 7);
}

/**
 * Return the face to use for one that was asked for by its full or PostScript name: another one of
 * its family where bold or italic is wanted, and it is not.
 * @param at (size_t): its index
 * @param w (const Want*)
 * @return (Face*)
 */
static Face* named_face(size_t at, const Want* w) {
    Face* f = &g_faces.p[at];
    if ((w->weight < 600 || f->wmax >= 600) && (!w->style || f->style))
        return f;
    const Family* own = NULL;
    for (size_t k = 0; k < g_families.cap; k++) {
        const Family* fam = g_families.ents[k].used ? g_families.ents[k].val : NULL;
        for (size_t i = 0; fam && i < fam->faces.n; i++)
            if (fam->faces.p[i] == (int)at && (!own || fam->faces.n > own->faces.n))
                own = fam;
    }
    return own ? family_match(own, w, 0) : f;
}

/**
 * Add the entries of one font-family item: web faces, generic or installed font.
 * @param st (FontStack*)
 * @param family (Atom)
 * @param lang (int)
 * @return (void)
 */
static void stack_add_family(FontStack* st, Atom family, int lang) {
    Want w            = want_of(st);
    f64 best          = 0;
    const WebFace* bf = NULL;
    for (size_t i = 0; i < st->fs->faces.n; i++) {
        const WebFace* f = &st->fs->faces.p[i];
        if (f->dead || f->family != family)
            continue;
        f64 c = match_cost(&w, f->wmin, f->wmax, f->smin, f->smax, f->style);
        if (!bf || c <= best)
            bf = f, best = c;
    }
    if (bf) {
        WebFace want = *bf;
        for (size_t i = st->fs->faces.n; i-- > 0;) {
            const WebFace* f = &st->fs->faces.p[i];
            if (f->dead || f->family != family || f->wmin != want.wmin || f->wmax != want.wmax ||
                f->smin != want.smin || f->smax != want.smax || f->style != want.style)
                continue;
            StackEnt e = {0};
            if (f->font)
                e = make_ent(st, f->font, f->wmin, f->wmax, f->smin, f->smax, f->style, f->adjust);
            e.face_id = f->id, e.ranges = f->ranges, e.nranges = f->nranges;
            vec_push(&st->ents, e);
        }
        return;
    }
    Str name      = atom_str(family);
    const char* g = generic_family(name, lang);
    if (g) {
        if (add_family_name(st, g) < 0 && lang != L_NONE)
            add_family_name(st, generic_family(name, L_NONE));
        return;
    }
    if (name.n && name.p[0] == '.')
        return;
    Family* fam = family_find(name);
    if (fam) {
        add_system_face(st, family_match(fam, &w, 0));
        return;
    }
    char tmp[256];
    size_t at = (size_t)(uintptr_t)map_get(&g_byname, lower_tmp(name, tmp, sizeof tmp));
    if (at)
        add_system_face(st, named_face(at - 1, &w));
}

/**
 * Return a new reference to the installed font with this full or PostScript name, or NULL.
 * @param name (Str)
 * @return (Font*)
 */
Font* font_local(Str name) {
    index_build();
    char tmp[256];
    size_t at = (size_t)(uintptr_t)map_get(&g_byname, lower_tmp(name, tmp, sizeof tmp));
    if (!at || name.n == 0 || name.p[0] == '.')
        return NULL;
    Font* f = face_font(&g_faces.p[at - 1]);
    font_ref(f);
    return f;
}

/**
 * Hash a font description for the cascade table.
 * @param d (const FontDesc*)
 * @return (u64)
 */
static u64 desc_hash(const FontDesc* d) {
    u64 h = 1469598103934665603ull;
#define MIX(v) (h = (h ^ (u64)(v)) * 1099511628211ull, h ^= h >> 29)
    u32 a, b;
    memcpy(&a, &d->size, 4), memcpy(&b, &d->stretch, 4);
    MIX(a);
    MIX(b);
    MIX((u32)d->weight);
    MIX((u32)d->style);
    MIX(d->lang);
    MIX(d->plain_size);
    if (d->no_synthesis || d->adjust_by) {
        memcpy(&a, &d->adjust, 4);
        MIX(d->no_synthesis | d->adjust_by << 8);
        MIX(a);
    }
    for (int i = 0; i < d->nfamilies; i++)
        MIX(d->families[i]);
    for (int i = 0; i < d->nvars; i++) {
        memcpy(&a, &d->vars[i].value, 4);
        MIX(FEAT(d->vars[i].tag));
        MIX(a);
    }
#undef MIX
    return h;
}

/**
 * Return the lowercase atom of a family name, memoized.
 * @param a (Atom)
 * @return (Atom)
 */
static Atom lower_atom(Atom a) {
    static _Thread_local struct {
        Atom in, out;
    } memo[256];

    u32 i = a & 255;
    if (memo[i].in != a)
        memo[i].out = a ? family_atom(atom_str(a)) : 0, memo[i].in = a;
    return memo[i].out;
}

/**
 * Tell whether a stack was made for this description, whose hash is h.
 * @param s (const FontStack*)
 * @param d (const FontDesc*)
 * @param h (u64)
 * @return (bool)
 */
static bool same_desc(const FontStack* s, const FontDesc* d, u64 h) {
    if (s->hash != h || s->nfamilies != d->nfamilies || s->nvars != d->nvars ||
        s->size != d->size || s->weight != d->weight || s->stretch != d->stretch ||
        s->style != d->style || s->lang != d->lang || s->plain_size != d->plain_size ||
        s->no_synthesis != d->no_synthesis || s->adjust_by != d->adjust_by ||
        s->adjust != d->adjust)
        return false;
    bool same = !d->nvars || !memcmp(s->vars, d->vars, sizeof(FontVariation) * (size_t)d->nvars);
    for (int k = 0; k < d->nfamilies && same; k++)
        same = s->families[k] == lower_atom(d->families[k]);
    return same;
}

/**
 * Set the primary font, the first with a space, and end the list with a standard font.
 * @param st (FontStack*)
 * @return (void)
 */
static void choose_primary(FontStack* st) {
    st->primary = -1;
    for (int k = 0; k < st->nauthor && st->primary < 0; k++) {
        const StackEnt* e = &st->ents.p[k];
        if (e->font && in_ranges(e->ranges, e->nranges, ' '))
            st->primary = k;
    }
    if (st->primary < 0) {
        for (size_t k = 0; k < ARRAY_LEN(os_fonts.standard) && st->primary < 0; k++)
            if (os_fonts.standard[k])
                st->primary = add_family_name(st, os_fonts.standard[k]);
        for (size_t k = 0; k < g_faces.n && st->primary < 0; k++)
            st->primary = add_system_face(st, &g_faces.p[k]);
        if (st->primary < 0)
            panic("text: no usable font is installed");
        st->nauthor = MAX(st->nauthor, st->primary + 1);
    } else {
        int k       = add_family_name(st, os_fonts.standard[0]);
        st->nauthor = MAX(st->nauthor, k + 1);
    }
}

/**
 * Double the hash table of stacks.
 * @param fs (FontSet*)
 * @return (void)
 */
static void grow_slots(FontSet* fs) {
    FontStack** old = fs->slots;
    size_t oc       = fs->cap;
    fs->cap *= 2;
    fs->slots = xcalloc(fs->cap, sizeof *fs->slots);
    for (size_t k = 0; k < oc; k++)
        if (old[k]) {
            size_t j = old[k]->hash & (fs->cap - 1);
            while (fs->slots[j])
                j = (j + 1) & (fs->cap - 1);
            fs->slots[j] = old[k];
        }
    free(old);
}

/**
 * Return the cascade for a description, owned by fs; NULL uses a set without web fonts.
 * @param fs (FontSet*)
 * @param d0 (const FontDesc*)
 * @return (FontStack*)
 */
FontStack* fontstack_get(FontSet* fs, const FontDesc* d0) {
    if (!fs)
        fs = &g_nofaces;
    FontDesc d = *d0;
    if (!(d.size >= 0) || !isfinite(d.size))
        d.size = 0;
    d.size   = MIN(d.size, 10000);
    d.weight = CLAMP(d.weight ? d.weight : 400, 1, 1000);
    if (!(d.stretch > 0))
        d.stretch = 100;
    if (d.adjust_by && d.adjust < 0) {
        const u8 by = d.adjust_by;
        d.adjust_by = 0;
        d.adjust    = measure_of(fontstack_primary(fontstack_get(fs, &d)), by);
        d.adjust_by = d.adjust > 0 ? by : 0;
    }
    u64 h = desc_hash(&d);
    if (!fs->cap)
        fs->cap = 64, fs->slots = xcalloc(64, sizeof *fs->slots);
    size_t i = h & (fs->cap - 1);
    for (FontStack* s; (s = fs->slots[i]); i = (i + 1) & (fs->cap - 1))
        if (same_desc(s, &d, h))
            return s;
    index_build();
    FontStack* st = xcalloc(1, sizeof *st);
    st->fs = fs, st->hash = h;
    st->size = d.size, st->weight = d.weight, st->stretch = d.stretch, st->style = d.style,
    st->lang       = d.lang;
    st->plain_size = d.plain_size;
    st->nfamilies = d.nfamilies, st->nvars = d.nvars;
    st->no_synthesis = d.no_synthesis, st->adjust_by = d.adjust_by, st->adjust = d.adjust;
    st->families = xcalloc((size_t)d.nfamilies + 1, sizeof(Atom));
    for (int k = 0; k < d.nfamilies; k++)
        st->families[k] = lower_atom(d.families[k]);
    if (d.nvars) {
        st->vars = xmalloc(sizeof(FontVariation) * (size_t)d.nvars);
        memcpy(st->vars, d.vars, sizeof(FontVariation) * (size_t)d.nvars);
    }
    int lang = lang_group(d.lang);
    for (int k = 0; k < d.nfamilies; k++)
        stack_add_family(st, st->families[k], lang);
    st->nauthor = (int)st->ents.n;
    choose_primary(st);
    st->serif = is_serif_font(st->ents.p[st->primary].font);
    if (fs->n * 2 >= fs->cap)
        grow_slots(fs);
    i = h & (fs->cap - 1);
    while (fs->slots[i])
        i = (i + 1) & (fs->cap - 1);
    fs->slots[i] = st;
    fs->n++;
    return st;
}

/**
 * Return the first available font of a cascade, borrowed; never NULL.
 * @param st (FontStack*)
 * @return (Font*)
 */
Font* fontstack_primary(FontStack* st) { return st->ents.p[st->primary].font; }

/**
 * Return the font size in px, limited to 0..10000.
 * @param st (const FontStack*)
 * @return (f32)
 */
f32 fontstack_size(const FontStack* st) { return st->size; }

/**
 * Return entry i of a cascade; valid until the next entry is added.
 * @param st (const FontStack*)
 * @param i (int)
 * @return (const StackEnt*)
 */
const StackEnt* stack_ent(const FontStack* st, int i) { return &st->ents.p[i]; }

/**
 * Return the slot of the word cache of a cascade.
 * @param st (FontStack*)
 * @return (WordCache**)
 */
WordCache** stack_words(FontStack* st) { return &st->words; }

#define T4(s) (u32)((s)[0] << 24 | (s)[1] << 16 | (s)[2] << 8 | (s)[3])

/**
 * Add the best face of an installed family that covers cp; return its index or -1.
 * @param st (FontStack*)
 * @param name (const char*) or several, or NULL
 * @param cp (u32)
 * @return (int)
 */
static int try_family(FontStack* st, const char* name, u32 cp) {
    Family* fam = family_first(name);
    Want w      = want_of(st);
    if (fam && w.weight >= 400 && !strcmp(name, "Hiragino Sans"))
        w.weight = w.weight < 600 ? 300 : 600;
    Face* f = fam ? family_match(fam, &w, cp) : NULL;
    return f ? add_system_face(st, f) : -1;
}

/**
 * Try the fonts with symbols, in the order of preference; -1 when none has cp.
 * @param st (FontStack*)
 * @param cp (u32)
 * @return (int)
 */
static int symbol_fallback(FontStack* st, u32 cp) {
    int e;
    bool math   = cp >= 0x2200 && cp < 0x2300,
         number = (cp >= 0x2150 && cp < 0x2190) || (cp >= 0x2460 && cp < 0x2500);
    if (cp >= 0x2700 && cp < 0x27C0 && (e = try_family(st, os_fonts.dingbats, cp)) >= 0)
        return e;
    if (number && (e = try_family(st, os_fonts.numbers[st->serif ? 0 : 1], cp)) >= 0)
        return e;
    for (size_t i = 0; i < ARRAY_LEN(os_fonts.symbols_sans); i++) {
        const char* n = st->serif ? os_fonts.symbols_serif[i] : os_fonts.symbols_sans[i];
        if (n && !*n)
            n = math ? os_fonts.math : NULL;
        if (n && (e = try_family(st, n, cp)) >= 0)
            return e;
    }
    return -1;
}

/**
 * Take any installed font with cp, regular public ones first, colour fonts last; else -1.
 * @param st (FontStack*)
 * @param cp (u32)
 * @return (int)
 */
static int any_fallback(FontStack* st, u32 cp) {
    Want w     = want_of(st);
    Face* best = NULL;
    f64 bc     = 0;
    for (size_t i = 0; i < g_faces.n; i++) {
        Face* f = &g_faces.p[i];
        if (cp >> 8 < COVER_PAGES && !(f->pages[cp >> 14] >> (cp >> 8 & 63) & 1))
            continue;
        f64 c = match_cost(&w, f->wmin, f->wmax, f->smin, f->smax, f->style);
        if (f->ps[0] == '.')
            c += 1e13;
        if (best && c >= bc)
            continue;
        if (!face_covers(f, cp))
            continue;
        if (font_has_color(f->font))
            c += 1e14;
        if (!best || c < bc)
            best = f, bc = c;
    }
    return best ? add_system_face(st, best) : -1;
}

/**
 * Add the installed font to use for cp when the cascade lacks it; its index or -1.
 * @param st (FontStack*)
 * @param cp (u32)
 * @return (int)
 */
static int system_fallback(FontStack* st, u32 cp) {
    int e, lang = lang_group(st->lang);
    bool wide = uc_east_asian_wide(cp) || (cp >= 0x2E80 && cp < 0xA000) ||
                (cp >= 0x3000 && cp < 0x3100) || (cp >= 0xFF00 && cp < 0xFFF0);
    if (os_fonts.cjk[lang] &&
        (wide || ((lang == L_JA || lang == L_KO) && cp >= 0x2000 && cp < 0x2E80)) &&
        (e = try_family(st, os_fonts.cjk[lang], cp)) >= 0)
        return e;
    u32 sc = uc_script(cp);
    if (wide && (sc == T4("Zyyy") || sc == T4("Zinh")))
        sc = T4("Hani");
    if (cp >= 0xFF00 && cp < 0xFF61)
        sc = T4("Hani");
    if (cp >= 0x2800 && cp < 0x2900)
        sc = T4("Brai");
    for (const OsScriptFont* f = os_fonts.scripts; *f->script; f++) {
        if (T4(f->script) != sc)
            continue;
        const char* const* l = st->serif ? f->serif : f->sans;
        for (int k = 0; k < 3; k++)
            if (l[k] && (e = try_family(st, l[k], cp)) >= 0)
                return e;
    }
    if ((e = symbol_fallback(st, cp)) >= 0)
        return e;
    return any_fallback(st, cp);
}

/**
 * Tell whether an entry can draw a whole grapheme cluster.
 * @param e (const StackEnt*)
 * @param cps (const u32*)
 * @param n (int)
 * @return (bool)
 */
static bool ent_ok(const StackEnt* e, const u32* cps, int n) {
    if (!e->font || !in_ranges(e->ranges, e->nranges, cps[0]) || !font_covers(e->font, cps[0]))
        return false;
    for (int i = 1; i < n; i++)
        if (!cp_ignorable(cps[i]) && !font_glyph(e->font, cps[i])) {
            u16 u[4] = {(u16)cps[0], (u16)cps[i]}, *o;
            size_t k;
            if (cps[0] > 0xFFFF || cps[i] > 0xFFFF)
                return false;
            o       = uc_normalize(u, 2, UC_NFC, &k);
            bool ok = k == 1 && font_glyph(e->font, o[0]);
            free(o);
            if (!ok)
                return false;
        }
    return true;
}

/**
 * Return the entry with a colour glyph for cp, adding the emoji font if needed, or -1.
 * @param st (FontStack*)
 * @param cp (u32)
 * @return (int)
 */
static int emoji_ent(FontStack* st, u32 cp) {
    for (int i = 0; i < st->nauthor; i++) {
        const StackEnt* e = &st->ents.p[i];
        if (e->font && font_has_color(e->font) && in_ranges(e->ranges, e->nranges, cp) &&
            font_glyph(e->font, cp))
            return i;
    }
    return try_family(st, os_fonts.emoji, cp);
}

/**
 * Return the entry of a font with the whole cluster when base lacks a mark; -1 for none.
 * @param st (FontStack*)
 * @param base (Font*)
 * @param cps (const u32*)
 * @param n (int)
 * @return (int)
 */
static int whole_cluster_font(FontStack* st, Font* base, const u32* cps, int n) {
    for (int k = 1; k < n; k++) {
        if (cp_ignorable(cps[k]) || font_glyph(base, cps[k]))
            continue;
        int f = system_fallback(st, cps[k]);
        if (f >= 0 && ent_ok(&st->ents.p[f], cps, n))
            return f;
        break;
    }
    return -1;
}

/**
 * Tell whether a cluster asks for a colour glyph; *text: it asks for a plain one instead.
 * @param cps (const u32*)
 * @param n (int)
 * @param text (bool*)
 * @return (bool)
 */
static bool wants_emoji(const u32* cps, int n, bool* text) {
    bool emoji = uc_is_emoji_presentation(cps[0]);
    *text      = false;
    for (int i = 1; i < n; i++) {
        if (cps[i] == 0xFE0F || (cps[i] >= 0x1F3FB && cps[i] <= 0x1F3FF))
            emoji = true;
        else if (cps[i] == 0xFE0E)
            emoji = false, *text = true;
        else if (cps[i] == 0x20E3 && !*text && i >= 2)
            emoji = true;
    }
    return emoji;
}

/**
 * Choose the entry for a grapheme cluster, uncached.
 * @param st (FontStack*)
 * @param cps (const u32*)
 * @param n (int)
 * @return (int)
 */
static int find_slow(FontStack* st, const u32* cps, int n) {
    u32 cp = cps[0];
    int e;
    bool text, emoji = wants_emoji(cps, n, &text);
    if (emoji && (e = emoji_ent(st, cp)) >= 0)
        return e;
    for (int i = 0; i < st->nauthor; i++) {
        const StackEnt* q = &st->ents.p[i];
        if (text && q->font && font_has_color(q->font))
            continue;
        if (ent_ok(q, cps, n))
            return i;
    }
    if (n > 1) {
        for (size_t i = (size_t)st->nauthor; i < st->ents.n; i++)
            if (ent_ok(&st->ents.p[i], cps, n))
                return (int)i;
        for (int i = 0; i < st->nauthor; i++)
            if (ent_ok(&st->ents.p[i], cps, 1)) {
                int f = whole_cluster_font(st, st->ents.p[i].font, cps, n);
                return f >= 0 ? f : i;
            }
    }
    if (cp_ignorable(cp) || cp < 0x20 || (cp >= 0xE000 && cp < 0xF900) || (cp & 0xFFFE) == 0xFFFE)
        return st->primary;
    e = system_fallback(st, cp);
    return e >= 0 ? e : st->primary;
}

/**
 * Return the entry for a grapheme cluster; single characters are cached.
 * @param st (FontStack*)
 * @param cps (const u32*)
 * @param n (int)
 * @return (int)
 */
int stack_find(FontStack* st, const u32* cps, int n) {
    u32 cp = cps[0];
    if (n == 1) {
        if (cp < 128) {
            if (LIKELY(st->ascii[cp]))
                return st->ascii[cp] - 1;
            int e         = cp < 0x20 ? st->primary : find_slow(st, cps, 1);
            st->ascii[cp] = (i16)(e + 1);
            return e;
        }
        u32 s = (cp ^ cp >> 8) & 255;
        if (st->memo[s].cp == cp)
            return st->memo[s].ent;
        int e          = find_slow(st, cps, 1);
        st->memo[s].cp = cp, st->memo[s].ent = e;
        return e;
    }
    return find_slow(st, cps, n);
}

/**
 * Return the font used for cp, followed by next when that is a variation selector.
 * @param st (FontStack*)
 * @param cp (u32)
 * @param next (u32)
 * @return (Font*)
 */
Font* fontstack_for_cp(FontStack* st, u32 cp, u32 next) {
    u32 c[2] = {cp, next};
    bool vs  = (next >= 0xFE00 && next <= 0xFE0F) || (next >= 0xE0100 && next <= 0xE01EF);
    return st->ents.p[stack_find(st, c, vs ? 2 : 1)].font;
}

/**
 * Tell whether cp waits for a face that is not loaded; sets *id to that face.
 * @param fs (FontSet*)
 * @param d (const FontDesc*)
 * @param cp (u32)
 * @param id (u32*)
 * @return (bool)
 */
bool fontset_needs(FontSet* fs, const FontDesc* d, u32 cp, u32* id) {
    FontStack* st = fontstack_get(fs, d);
    for (int i = 0; i < st->nauthor; i++) {
        const StackEnt* e = &st->ents.p[i];
        if (!in_ranges(e->ranges, e->nranges, cp))
            continue;
        if (e->font) {
            if (font_covers(e->font, cp))
                return false;
            continue;
        }
        if (id)
            *id = e->face_id;
        return true;
    }
    return false;
}

/**
 * List up to cap entries whose ranges include cp, by face id, 0 for installed fonts.
 * @param fs (FontSet*)
 * @param d (const FontDesc*)
 * @param cp (u32)
 * @param ids (u32*)
 * @param cap (int)
 * @return (int)
 */
int fontset_match(FontSet* fs, const FontDesc* d, u32 cp, u32* ids, int cap) {
    FontStack* st = fontstack_get(fs, d);
    int n         = 0;
    for (int i = 0; i < st->nauthor && n < cap; i++)
        if (in_ranges(st->ents.p[i].ranges, st->ents.p[i].nranges, cp))
            ids[n++] = st->ents.p[i].face_id;
    return n;
}

/**
 * Register the glyph outlines, layers and bitmaps with gfx; later calls do nothing.
 * @return (void)
 */
void text_init(void) {
    static bool done;
    if (done)
        return;
    done                         = true;
    static const GlyphSource src = {
        .outline = font_outline, .color_layers = font_color_layers, .bitmap = font_bitmap};
    gfx_set_glyph_source(&src);
}
