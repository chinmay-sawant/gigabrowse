#include "demux.h"

#define MAX_CH 8
#define PI 3.14159265358979323846

typedef struct Book {
    int dims, entries;
    i32 (*tree)[2];
    int nodes;
    f32* values;
} Book;

typedef struct Floor {
    int parts, mult, n;
    u8 class_of[32];

    struct {
        u8 dims, bits;
        i16 master, sub[8];
    } c[16];

    u16 x[65];
    u8 order[65], low[65], high[65];
} Floor;

typedef struct Residue {
    int type, classes, book;
    u32 begin, end, part;
    i16 books[64][8];
} Residue;

typedef struct Mapping {
    int submaps, steps;
    u8 mag[256], ang[256], mux[MAX_CH], floor[16], residue[16];
} Mapping;

typedef struct Mode {
    bool large;
    u8 mapping;
} Mode;

typedef struct Mdct {
    int n;
    f32 *cos, *sin, *window, *re, *im;
    f32 *wr, *wi;
    u16* flip;
} Mdct;

struct Vorbis {
    int channels, rate, nbooks, nfloors, nresidues, nmappings, nmodes;
    Book* books;
    Floor* floors;
    Residue* residues;
    Mapping* mappings;
    Mode modes[64];
    Mdct m[2];
    f32 *spec[MAX_CH], *out, *half[MAX_CH];
    int last, seen;
};

typedef struct Lsb {
    const u8* p;
    size_t n, at;
} Lsb;

/**
 * Read n bits, at most 32; zeros past the end.
 * @param b (Lsb*)
 * @param n (int)
 * @return (u32)
 */
static u32 get(Lsb* b, int n) {
    u32 v = 0;
    for (int i = 0; i < n; i++, b->at++)
        if (b->at / 8 < b->n)
            v |= (u32)(b->p[b->at / 8] >> (b->at % 8) & 1) << i;
    return v;
}

/**
 * Tell whether more was read than there is.
 * @param b (const Lsb*)
 * @return (bool)
 */
static bool over(const Lsb* b) { return b->at > b->n * 8; }

/**
 * Return how many bits a number has.
 * @param v (u32)
 * @return (int)
 */
static int ilog(u32 v) { return v ? 32 - __builtin_clz(v) : 0; }

/**
 * Give every entry its code word and hang it into the tree.
 * @param b (Book*)
 * @param len (const u8*) of the words, 0: unused
 * @return (bool)
 */
static bool build_tree(Book* b, const u8* len) {
    u32 next[33] = {0};
    int cap      = 64;
    b->tree      = xcalloc((size_t)cap, sizeof *b->tree);
    b->nodes     = 1;
    bool any     = false;
    for (int e = 0; e < b->entries; e++) {
        const int n = len[e];
        if (!n)
            continue;
        u32 word = 0;
        int d    = n;
        if (any) {
            while (d > 0 && !next[d])
                d--;
            if (!d)
                return false;
            word    = next[d];
            next[d] = 0;
        } else
            d = 0;
        any = true;
        for (int k = d + 1; k <= n; k++)
            next[k] = word | 1u << (32 - k);
        int at = 0;
        for (int k = 0; k < n; k++) {
            const int bit = word >> (31 - k) & 1;
            if (k == n - 1) {
                b->tree[at][bit] = -1 - e;
                break;
            }
            if (b->tree[at][bit] <= 0) {
                if (b->nodes == cap) {
                    b->tree = xreallocarray(b->tree, (size_t)cap * 2, sizeof *b->tree);
                    memset(b->tree + cap, 0, (size_t)cap * sizeof *b->tree);
                    cap *= 2;
                }
                b->tree[at][bit] = b->nodes++;
            }
            at = b->tree[at][bit];
        }
    }
    return true;
}

/**
 * Read an entry of a book; -1 past the end or for a word that is none.
 * @param b (Lsb*)
 * @param k (const Book*)
 * @return (int)
 */
static int entry(Lsb* b, const Book* k) {
    int at = 0;
    for (int i = 0; i < 32; i++) {
        const int v = k->tree[at][get(b, 1)];
        if (v <= 0)
            return v && !over(b) ? -1 - v : -1;
        at = v;
    }
    return -1;
}

/**
 * Read a number in the format of codebooks.
 * @param b (Lsb*)
 * @return (f32)
 */
static f32 packed(Lsb* b) {
    const u32 v = get(b, 32);
    const f64 m = v & 0x1FFFFF;
    return (f32)ldexp(v >> 31 ? -m : m, (int)(v >> 21 & 0x3FF) - 788);
}

/**
 * Read the vectors of a book.
 * @param b (Lsb*)
 * @param k (Book*)
 * @param type (int)
 * @return (bool)
 */
static bool read_values(Lsb* b, Book* k, int type) {
    const f32 min = packed(b), delta = packed(b);
    const int bits = (int)get(b, 4) + 1;
    const bool sum = get(b, 1);
    size_t n       = (size_t)k->entries * (size_t)k->dims;
    if (n > 1u << 22)
        return false;
    if (type == 1) {
        n = (size_t)floor(pow(k->entries, 1.0 / k->dims) + 1e-9);
        while (pow((f64)n + 1, k->dims) <= k->entries)
            n++;
    }
    if (!n || n * (size_t)bits > b->n * 8)
        return false;
    u32* raw = xcalloc(n, sizeof *raw);
    for (size_t i = 0; i < n; i++)
        raw[i] = get(b, bits);
    k->values = xcalloc((size_t)k->entries * (size_t)k->dims, sizeof(f32));
    for (int e = 0; e < k->entries; e++) {
        f32 last   = 0;
        size_t div = 1;
        for (int i = 0; i < k->dims; i++) {
            const size_t at =
                type == 1 ? (size_t)e / div % n : (size_t)e * (size_t)k->dims + (size_t)i;
            const f32 v                = (f32)raw[at] * delta + min + last;
            k->values[e * k->dims + i] = v;
            if (sum)
                last = v;
            div = MIN(div * n, (size_t)1 << 40);
        }
    }
    free(raw);
    return true;
}

/**
 * Read a codebook.
 * @param b (Lsb*)
 * @param k (Book*)
 * @return (bool)
 */
static bool read_book(Lsb* b, Book* k) {
    if (get(b, 24) != 0x564342)
        return false;
    k->dims    = (int)get(b, 16);
    k->entries = (int)get(b, 24);
    if (!k->entries || (!k->dims && k->entries) || (size_t)k->entries > b->n * 8)
        return false;
    u8* len = xcalloc((size_t)k->entries, 1);
    if (get(b, 1)) {
        int n = (int)get(b, 5) + 1;
        for (int e = 0; e < k->entries; n++) {
            const int many = (int)get(b, ilog((u32)(k->entries - e)));
            if (n > 32 || many > k->entries - e || over(b)) {
                free(len);
                return false;
            }
            memset(len + e, n, (size_t)many);
            e += many;
        }
    } else {
        const bool sparse = get(b, 1);
        for (int e = 0; e < k->entries; e++)
            if (!sparse || get(b, 1))
                len[e] = (u8)(get(b, 5) + 1);
    }
    const bool ok = build_tree(k, len);
    free(len);
    const int type = (int)get(b, 4);
    return ok && type <= 2 && (!type || read_values(b, k, type));
}

/**
 * Sort the points of a floor and find the neighbours of each among those before it.
 * @param f (Floor*)
 * @return (bool)
 */
static bool order_points(Floor* f) {
    for (int i = 0; i < f->n; i++) {
        int k = i;
        for (; k > 0 && f->x[f->order[k - 1]] > f->x[i]; k--)
            f->order[k] = f->order[k - 1];
        f->order[k] = (u8)i;
    }
    for (int i = 1; i < f->n; i++)
        if (f->x[f->order[i]] == f->x[f->order[i - 1]])
            return false;
    for (int i = 2; i < f->n; i++) {
        f->low[i]  = 0;
        f->high[i] = 1;
        for (int k = 0; k < i; k++) {
            if (f->x[k] < f->x[i] && f->x[k] > f->x[f->low[i]])
                f->low[i] = (u8)k;
            if (f->x[k] > f->x[i] && f->x[k] < f->x[f->high[i]])
                f->high[i] = (u8)k;
        }
    }
    return true;
}

/**
 * Read a floor.
 * @param b (Lsb*)
 * @param f (Floor*)
 * @param nbooks (int)
 * @return (bool)
 */
static bool read_floor(Lsb* b, Floor* f, int nbooks) {
    if (get(b, 16) != 1)
        return false;
    int classes = 0;
    f->parts    = (int)get(b, 5);
    for (int i = 0; i < f->parts; i++) {
        f->class_of[i] = (u8)get(b, 4);
        classes        = MAX(classes, f->class_of[i] + 1);
    }
    for (int i = 0; i < classes; i++) {
        f->c[i].dims   = (u8)(get(b, 3) + 1);
        f->c[i].bits   = (u8)get(b, 2);
        f->c[i].master = f->c[i].bits ? (i16)get(b, 8) : 0;
        if (f->c[i].master >= nbooks)
            return false;
        for (int k = 0; k < 1 << f->c[i].bits; k++) {
            f->c[i].sub[k] = (i16)((int)get(b, 8) - 1);
            if (f->c[i].sub[k] >= nbooks)
                return false;
        }
    }
    f->mult        = (int)get(b, 2) + 1;
    const int bits = (int)get(b, 4);
    f->x[0]        = 0;
    f->x[1]        = (u16)(1u << bits);
    f->n           = 2;
    for (int i = 0; i < f->parts; i++)
        for (int k = 0; k < f->c[f->class_of[i]].dims; k++) {
            if (f->n == 65)
                return false;
            f->x[f->n++] = (u16)get(b, bits);
        }
    return order_points(f) && !over(b);
}

/**
 * Read a residue.
 * @param b (Lsb*)
 * @param r (Residue*)
 * @param v (const Vorbis*)
 * @return (bool)
 */
static bool read_residue(Lsb* b, Residue* r, const Vorbis* v) {
    r->type    = (int)get(b, 16);
    r->begin   = get(b, 24);
    r->end     = get(b, 24);
    r->part    = get(b, 24) + 1;
    r->classes = (int)get(b, 6) + 1;
    r->book    = (int)get(b, 8);
    if (r->type > 2 || r->book >= v->nbooks || r->begin > r->end)
        return false;
    u8 cascade[64];
    for (int i = 0; i < r->classes; i++) {
        cascade[i] = (u8)get(b, 3);
        if (get(b, 1))
            cascade[i] |= (u8)(get(b, 5) << 3);
    }
    for (int i = 0; i < r->classes; i++)
        for (int k = 0; k < 8; k++) {
            r->books[i][k] = cascade[i] >> k & 1 ? (i16)get(b, 8) : -1;
            if (r->books[i][k] >= v->nbooks ||
                (r->books[i][k] >= 0 && !v->books[r->books[i][k]].values))
                return false;
        }
    return !over(b);
}

/**
 * Read a mapping.
 * @param b (Lsb*)
 * @param m (Mapping*)
 * @param v (const Vorbis*)
 * @return (bool)
 */
static bool read_mapping(Lsb* b, Mapping* m, const Vorbis* v) {
    if (get(b, 16))
        return false;
    m->submaps = get(b, 1) ? (int)get(b, 4) + 1 : 1;
    m->steps   = get(b, 1) ? (int)get(b, 8) + 1 : 0;
    for (int i = 0; i < m->steps; i++) {
        m->mag[i] = (u8)get(b, ilog((u32)v->channels - 1));
        m->ang[i] = (u8)get(b, ilog((u32)v->channels - 1));
        if (m->mag[i] == m->ang[i] || m->mag[i] >= v->channels || m->ang[i] >= v->channels)
            return false;
    }
    if (get(b, 2))
        return false;
    for (int i = 0; m->submaps > 1 && i < v->channels; i++) {
        m->mux[i] = (u8)get(b, 4);
        if (m->mux[i] >= m->submaps)
            return false;
    }
    for (int i = 0; i < m->submaps; i++) {
        get(b, 8);
        m->floor[i]   = (u8)get(b, 8);
        m->residue[i] = (u8)get(b, 8);
        if (m->floor[i] >= v->nfloors || m->residue[i] >= v->nresidues)
            return false;
    }
    return !over(b);
}

/**
 * Read the setup header behind its first seven bytes.
 * @param v (Vorbis*)
 * @param s (Str)
 * @return (bool)
 */
static bool read_setup(Vorbis* v, Str s) {
    Lsb b     = {(const u8*)s.p, s.n, 0};
    v->nbooks = (int)get(&b, 8) + 1;
    v->books  = xcalloc((size_t)v->nbooks, sizeof *v->books);
    for (int i = 0; i < v->nbooks; i++)
        if (!read_book(&b, &v->books[i]))
            return false;
    for (u32 n = get(&b, 6) + 1; n > 0; n--)
        if (get(&b, 16))
            return false;
    v->nfloors = (int)get(&b, 6) + 1;
    v->floors  = xcalloc((size_t)v->nfloors, sizeof *v->floors);
    for (int i = 0; i < v->nfloors; i++)
        if (!read_floor(&b, &v->floors[i], v->nbooks))
            return false;
    v->nresidues = (int)get(&b, 6) + 1;
    v->residues  = xcalloc((size_t)v->nresidues, sizeof *v->residues);
    for (int i = 0; i < v->nresidues; i++)
        if (!read_residue(&b, &v->residues[i], v))
            return false;
    v->nmappings = (int)get(&b, 6) + 1;
    v->mappings  = xcalloc((size_t)v->nmappings, sizeof *v->mappings);
    for (int i = 0; i < v->nmappings; i++)
        if (!read_mapping(&b, &v->mappings[i], v))
            return false;
    v->nmodes = (int)get(&b, 6) + 1;
    for (int i = 0; i < v->nmodes; i++) {
        v->modes[i].large = get(&b, 1);
        if (get(&b, 32))
            return false;
        v->modes[i].mapping = (u8)get(&b, 8);
        if (v->modes[i].mapping >= v->nmappings)
            return false;
    }
    return !over(&b);
}

/**
 * Set up the inverse transform for blocks of n samples.
 * @param m (Mdct*)
 * @param n (int) a power of two
 * @return (void)
 */
static void mdct_init(Mdct* m, int n) {
    const int q = n / 4;
    m->n        = n;
    m->cos      = xcalloc((size_t)q, sizeof(f32));
    m->sin      = xcalloc((size_t)q, sizeof(f32));
    m->re       = xcalloc((size_t)q, sizeof(f32));
    m->im       = xcalloc((size_t)q, sizeof(f32));
    m->wr       = xcalloc((size_t)q, sizeof(f32));
    m->wi       = xcalloc((size_t)q, sizeof(f32));
    m->flip     = xcalloc((size_t)q, sizeof(u16));
    m->window   = xcalloc((size_t)n / 2, sizeof(f32));
    for (int i = 0; i < q; i++) {
        m->cos[i]  = (f32)-cos(2 * PI * (i + .125) / n);
        m->sin[i]  = (f32)-sin(2 * PI * (i + .125) / n);
        m->wr[i]   = (f32)cos(2 * PI * i / q);
        m->wi[i]   = (f32)sin(2 * PI * i / q);
        m->flip[i] = (u16)(i ? m->flip[i >> 1] >> 1 | (i & 1 ? q >> 1 : 0) : 0);
    }
    for (int i = 0; i < n / 2; i++) {
        const f64 s  = sin((i + .5) / n * PI);
        m->window[i] = (f32)sin(PI / 2 * s * s);
    }
}

/**
 * Transform the q = n/4 complex numbers in m->re and m->im, which are in flipped order.
 * @param m (Mdct*)
 * @return (void)
 */
static void fourier(Mdct* m) {
    const int q = m->n / 4;
    f32 *re = m->re, *im = m->im;
    for (int len = 2; len <= q; len *= 2) {
        const int half = len / 2, step = q / len;
        for (int i = 0; i < q; i += len)
            for (int k = 0; k < half; k++) {
                const f32 wr = m->wr[k * step], wi = m->wi[k * step];
                const int a = i + k, b = a + half;
                const f32 x = re[b] * wr - im[b] * wi, y = re[b] * wi + im[b] * wr;
                re[b] = re[a] - x;
                im[b] = im[a] - y;
                re[a] += x;
                im[a] += y;
            }
    }
}

/**
 * Transform n/2 values of a spectrum into n samples.
 * @param m (Mdct*)
 * @param in (const f32*)
 * @param out (f32*)
 * @return (void)
 */
static void mdct_inverse(Mdct* m, const f32* in, f32* out) {
    const int n = m->n, h = n / 2, q = n / 4;
    for (int i = 0; i < q; i++) {
        const f32 a = in[h - 1 - 2 * i], b = in[2 * i];
        const int j = m->flip[i];
        m->re[j]    = a * m->cos[i] - b * m->sin[i];
        m->im[j]    = a * m->sin[i] + b * m->cos[i];
    }
    fourier(m);
    f32* mid = out + q;
    for (int i = 0; i < q; i++) {
        const f32 re = m->re[i], im = m->im[i], c = m->cos[i], s = m->sin[i];
        mid[2 * i]         = re * c - im * s;
        mid[h - 1 - 2 * i] = -im * c - re * s;
    }
    for (int i = 0; i < q; i++) {
        out[i]         = -out[h - 1 - i];
        out[n - 1 - i] = out[h + i];
    }
}

/**
 * Read the curve of a channel; false when the channel is silent.
 * @param b (Lsb*)
 * @param f (const Floor*)
 * @param v (const Vorbis*)
 * @param y (int*) 65 values
 * @return (bool)
 */
static bool read_curve(Lsb* b, const Floor* f, const Vorbis* v, int* y) {
    static const int ranges[] = {256, 128, 86, 64};
    if (!get(b, 1))
        return false;
    const int bits = ilog((u32)ranges[f->mult - 1] - 1);
    y[0]           = (int)get(b, bits);
    y[1]           = (int)get(b, bits);
    int at         = 2;
    for (int i = 0; i < f->parts; i++) {
        const int c = f->class_of[i], n = f->c[c].bits;
        int which = n ? entry(b, &v->books[f->c[c].master]) : 0;
        if (which < 0)
            return false;
        for (int k = 0; k < f->c[c].dims; k++) {
            const int book = f->c[c].sub[which & ((1 << n) - 1)];
            which >>= n;
            y[at] = book >= 0 ? entry(b, &v->books[book]) : 0;
            if (y[at++] < 0)
                return false;
        }
    }
    return true;
}

/**
 * Return the height of the line from (x0, y0) to (x1, y1) at x, as the format rounds it.
 * @param x0 (int)
 * @param y0 (int)
 * @param x1 (int)
 * @param y1 (int)
 * @param x (int)
 * @return (int)
 */
static int on_line(int x0, int y0, int x1, int y1, int x) {
    const int off = abs(y1 - y0) * (x - x0) / (x1 - x0);
    return y1 < y0 ? y0 - off : y0 + off;
}

/**
 * Turn the differences in y into heights, and tell which points count.
 * @param f (const Floor*)
 * @param y (int*)
 * @param used (bool*)
 * @return (void)
 */
static void unwrap(const Floor* f, int* y, bool* used) {
    static const int ranges[] = {256, 128, 86, 64};
    const int range           = ranges[f->mult - 1];
    used[0] = used[1] = true;
    for (int i = 2; i < f->n; i++) {
        const int l = f->low[i], h = f->high[i], v = y[i];
        const int guess = on_line(f->x[l], y[l], f->x[h], y[h], f->x[i]);
        const int above = range - guess, below = guess, room = 2 * MIN(above, below);
        used[i] = v != 0;
        if (!v) {
            y[i] = guess;
            continue;
        }
        used[l] = used[h] = true;
        if (v >= room)
            y[i] = above > below ? v - below + guess : guess - v + above - 1;
        else
            y[i] = v & 1 ? guess - (v + 1) / 2 : guess + v / 2;
        y[i] = CLAMP(y[i], 0, range - 1);
    }
}

/**
 * Multiply a spectrum by the curve of its channel.
 * @param f (const Floor*)
 * @param y (int*)
 * @param spec (f32*)
 * @param n (int) half a block
 * @return (void)
 */
static void apply_curve(const Floor* f, int* y, f32* spec, int n) {
    static f32 db[256];
    if (!db[255])
        for (int i = 0; i < 256; i++)
            db[i] = (f32)pow(10, (i - 255) * 0.546875 / 20);
    bool used[65];
    unwrap(f, y, used);
    int x0 = 0, y0 = y[0] * f->mult;
    for (int i = 1; i < f->n && x0 < n; i++) {
        const int p = f->order[i];
        if (!used[p])
            continue;
        const int x1 = f->x[p], y1 = y[p] * f->mult;
        for (int x = x0; x < MIN(x1, n); x++)
            spec[x] *= db[CLAMP(on_line(x0, y0, x1, y1, x), 0, 255)];
        x0 = x1;
        y0 = y1;
    }
    for (int x = x0; x < n; x++)
        spec[x] *= db[CLAMP(y0, 0, 255)];
}

/**
 * Read one partition of a residue.
 * @param b (Lsb*)
 * @param k (const Book*)
 * @param type (int)
 * @param out (f32* const*) channels
 * @param nch (int) more than one: interleaved over these, type 2
 * @param at (u32)
 * @param n (u32)
 * @return (bool)
 */
static bool read_part(Lsb* b, const Book* k, int type, f32* const* out, int nch, u32 at, u32 n) {
    const u32 steps = n / (u32)k->dims;
    if (type == 0) {
        for (u32 i = 0; i < steps; i++) {
            const int e = entry(b, k);
            if (e < 0)
                return false;
            for (int d = 0; d < k->dims; d++)
                out[0][at + i + (u32)d * steps] += k->values[e * k->dims + d];
        }
        return true;
    }
    for (u32 i = 0; i < n;) {
        const int e = entry(b, k);
        if (e < 0)
            return false;
        for (int d = 0; d < k->dims && i < n; d++, i++) {
            const u32 p = at + i;
            out[p % (u32)nch][p / (u32)nch] += k->values[e * k->dims + d];
        }
    }
    return true;
}

/**
 * Read the spectra of the channels of a submap.
 * @param v (const Vorbis*)
 * @param b (Lsb*)
 * @param r (const Residue*)
 * @param out (f32* const*)
 * @param skip (const bool*) channels without sound
 * @param nch (int)
 * @param size (u32) half a block
 * @return (void)
 */
static void read_spectra(const Vorbis* v, Lsb* b, const Residue* r, f32* const* out,
                         const bool* skip, int nch, u32 size) {
    const Book* cb = &v->books[r->book];
    bool all       = true;
    for (int i = 0; i < nch; i++)
        all &= skip[i];
    if (all)
        return;
    const int lanes = r->type == 2 ? 1 : nch;
    const u32 limit = r->type == 2 ? size * (u32)nch : size, end = MIN(r->end, limit),
              from = MIN(r->begin, limit), parts = (end - from) / r->part;
    u8* class = xcalloc((size_t)lanes * (parts + (u32)cb->dims + 1), 1);
    bool ok   = true;
    for (int pass = 0; pass < 8 && ok; pass++)
        for (u32 p = 0; p < parts && ok;) {
            for (int c = 0; !pass && c < lanes; c++) {
                if (r->type != 2 && skip[c])
                    continue;
                int e = entry(b, cb);
                if (e < 0) {
                    free(class);
                    return;
                }
                for (int i = cb->dims; i-- > 0; e /= r->classes)
                    class[(size_t)c * (parts + (u32)cb->dims) + p + (u32)i] = (u8)(e % r->classes);
            }
            for (int i = 0; i < cb->dims && p < parts && ok; i++, p++)
                for (int c = 0; c < lanes && ok; c++) {
                    if (r->type != 2 && skip[c])
                        continue;
                    const int book = r->books[class[(size_t)c * (parts + (u32)cb->dims) + p]][pass];
                    if (book >= 0)
                        ok = read_part(b, &v->books[book], r->type, out + c, r->type == 2 ? nch : 1,
                                       from + p * r->part, r->part);
                }
        }
    free(class);
}

/**
 * Undo the coupling of two channels.
 * @param mag (f32*)
 * @param ang (f32*)
 * @param n (int)
 * @return (void)
 */
static void uncouple(f32* mag, f32* ang, int n) {
    for (int i = 0; i < n; i++) {
        const f32 m = mag[i], a = ang[i];
        if (m > 0) {
            mag[i] = a > 0 ? m : m + a;
            ang[i] = a > 0 ? m - a : m;
        } else {
            mag[i] = a > 0 ? m : m - a;
            ang[i] = a > 0 ? m + a : m;
        }
    }
}

/**
 * Overlap a block with the one before and write the samples that are complete.
 * @param v (Vorbis*)
 * @param n (int) size of the block
 * @param out (f32*) interleaved
 * @return (int) frames
 */
static int overlap(Vorbis* v, int n, f32* out) {
    const int was = v->last, made = was ? was / 4 + n / 4 : 0, small = MIN(was, n);
    const f32* w = v->m[small == v->m[1].n && v->m[1].n != v->m[0].n ? 1 : 0].window;
    for (int c = 0; c < v->channels; c++) {
        f32* now = v->out;
        mdct_inverse(&v->m[n == v->m[0].n ? 0 : 1], v->spec[c], now);
        const int skip = was / 4 - small / 4, lead = n / 4 - small / 4;
        for (int i = 0; i < made; i++) {
            const int k = i - skip;
            f32 x;
            if (k < 0)
                x = v->half[c][i];
            else if (k >= small / 2)
                x = now[lead + k];
            else
                x = v->half[c][i] * w[small / 2 - 1 - k] + now[lead + k] * w[k];
            out[i * v->channels + c] = CLAMP(x, -1, 1);
        }
        memcpy(v->half[c], now + n / 2, (size_t)n / 2 * sizeof(f32));
    }
    v->last = n;
    return made;
}

/**
 * Read the start of a packet: which mode, and so how large its block is.
 * @param v (const Vorbis*)
 * @param b (Lsb*)
 * @return (int) the mode, -1 when it is no sound
 */
static int read_mode(const Vorbis* v, Lsb* b) {
    if (!b->n || get(b, 1))
        return -1;
    const int m = (int)get(b, ilog((u32)v->nmodes - 1));
    if (m >= v->nmodes)
        return -1;
    if (v->modes[m].large)
        get(b, 2);
    return m;
}

/**
 * Decode a packet.
 * @param v (Vorbis*)
 * @param packet (Str)
 * @param out (f32*) interleaved
 * @param cap (int) frames that fit
 * @return (int) frames, 0 for the first packet, -1 when it is damaged
 */
int vorbis_decode(Vorbis* v, Str packet, f32* out, int cap) {
    Lsb b          = {(const u8*)packet.p, packet.n, 0};
    const int mode = read_mode(v, &b);
    if (mode < 0)
        return -1;
    const Mapping* m = &v->mappings[v->modes[mode].mapping];
    const int n = v->m[v->modes[mode].large].n, h = n / 2;
    if (v->last / 4 + n / 4 > cap)
        return -1;
    int y[MAX_CH][65];
    bool silent[MAX_CH], skip[MAX_CH];
    for (int c = 0; c < v->channels; c++) {
        silent[c] = !read_curve(&b, &v->floors[m->floor[m->mux[c]]], v, y[c]);
        memset(v->spec[c], 0, (size_t)h * sizeof(f32));
    }
    memcpy(skip, silent, sizeof skip);
    for (int i = 0; i < m->steps; i++)
        if (!skip[m->mag[i]] || !skip[m->ang[i]])
            skip[m->mag[i]] = skip[m->ang[i]] = false;
    for (int i = 0; i < m->submaps; i++) {
        f32* part[MAX_CH];
        bool none[MAX_CH];
        int k = 0;
        for (int c = 0; c < v->channels; c++)
            if (m->mux[c] == i) {
                none[k]   = skip[c];
                part[k++] = v->spec[c];
            }
        if (k)
            read_spectra(v, &b, &v->residues[m->residue[i]], part, none, k, (u32)h);
    }
    for (int i = m->steps; i-- > 0;)
        uncouple(v->spec[m->mag[i]], v->spec[m->ang[i]], h);
    for (int c = 0; c < v->channels; c++) {
        if (silent[c])
            memset(v->spec[c], 0, (size_t)h * sizeof(f32));
        else
            apply_curve(&v->floors[m->floor[m->mux[c]]], y[c], v->spec[c], h);
    }
    return overlap(v, n, out);
}

/**
 * Return how many samples a packet gives after the one that this was asked about before.
 * @param v (Vorbis*)
 * @param packet (Str)
 * @return (int)
 */
int vorbis_samples(Vorbis* v, Str packet) {
    Lsb b          = {(const u8*)packet.p, packet.n, 0};
    const int mode = read_mode(v, &b);
    if (mode < 0)
        return 0;
    const int n = v->m[v->modes[mode].large].n, was = v->seen;
    v->seen = n;
    return was ? was / 4 + n / 4 : 0;
}

/**
 * Return the number of channels.
 * @param v (const Vorbis*)
 * @return (int)
 */
int vorbis_channels(const Vorbis* v) { return v->channels; }

/**
 * Free a decoder; NULL is allowed.
 * @param v (Vorbis*)
 * @return (void)
 */
void vorbis_free(Vorbis* v) {
    if (!v)
        return;
    for (int i = 0; i < v->nbooks && v->books; i++) {
        free(v->books[i].tree);
        free(v->books[i].values);
    }
    free(v->books);
    free(v->floors);
    free(v->residues);
    free(v->mappings);
    for (int i = 0; i < 2; i++) {
        Mdct* m = &v->m[i];
        free(m->cos);
        free(m->sin);
        free(m->re);
        free(m->im);
        free(m->wr);
        free(m->wi);
        free(m->flip);
        free(m->window);
    }
    for (int c = 0; c < MAX_CH; c++) {
        free(v->spec[c]);
        free(v->half[c]);
    }
    free(v->out);
    free(v);
}

/**
 * Split the setup into its three packets.
 * @param s (Str)
 * @param out (Str*) three
 * @return (bool)
 */
static bool split(Str s, Str* out) {
    if (s.n && s.p[0] == 2) {
        size_t n[2] = {0}, at = 1;
        for (int i = 0; i < 2; i++) {
            u8 c = 255;
            while (c == 255 && at < s.n)
                n[i] += c = (u8)s.p[at++];
        }
        out[0] = str_sub(s, at, at + n[0]);
        out[1] = str_sub(s, at + n[0], at + n[0] + n[1]);
        out[2] = str_sub(s, at + n[0] + n[1], s.n);
        return true;
    }
    for (int i = 0; i < 3; i++) {
        if (s.n < 4)
            return false;
        const size_t n = (size_t)be(s.p, 4);
        out[i]         = str_sub(s, 4, 4 + n);
        s              = str_sub(s, 4 + n, s.n);
    }
    return true;
}

/**
 * Make a decoder from the header packets; NULL when they are damaged.
 * @param setup (Str)
 * @return (Vorbis*)
 */
Vorbis* vorbis_new(Str setup) {
    Str p[3];
    if (!split(setup, p) || !str_starts(p[0], S("\1vorbis")) || p[0].n < 29 ||
        !str_starts(p[2], S("\5vorbis")))
        return NULL;
    const int ch = (u8)p[0].p[11], small = (u8)p[0].p[28] & 15, large = (u8)p[0].p[28] >> 4;
    if (ch < 1 || ch > MAX_CH || small < 6 || large > 13 || small > large)
        return NULL;
    Vorbis* v   = xcalloc(1, sizeof *v);
    v->channels = ch;
    v->rate     = (int)le(p[0].p + 12, 4);
    if (!read_setup(v, str_sub(p[2], 7, p[2].n))) {
        vorbis_free(v);
        return NULL;
    }
    mdct_init(&v->m[0], 1 << small);
    mdct_init(&v->m[1], 1 << large);
    for (int c = 0; c < ch; c++) {
        v->spec[c] = xcalloc((size_t)1 << large, sizeof(f32));
        v->half[c] = xcalloc((size_t)1 << large, sizeof(f32));
    }
    v->out = xcalloc((size_t)1 << large, sizeof(f32));
    return v;
}
