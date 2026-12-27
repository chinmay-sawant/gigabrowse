#include "internal.h"
#include "unicode.h"

/**
 * Mix a value into a hash.
 * @param h (u64)
 * @param v (u64)
 * @return (u64)
 */
static u64 mix(u64 h, u64 v) { return (h ^ v) * 0x9E3779B97F4A7C15ull ^ (h >> 29); }

/**
 * Return the bits of a float as an integer.
 * @param v (f32)
 * @return (u64)
 */
static u64 f32_bits(f32 v) {
    u32 u;
    memcpy(&u, &v, 4);
    return u;
}

/**
 * Return the fonts and rounded metrics of a style, cached for the lifetime of the layout.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @return (const FontInfo*)
 */
const FontInfo* ly_font(Layout* L, const ComputedStyle* cs) {
    u64 h = mix(f32_bits(cs->font_size), (u64)cs->font_weight << 8 | cs->font_style);
    h     = mix(h, f32_bits(cs->font_stretch) << 32 | cs->lang);
    for (int i = 0; i < cs->nfamilies; i++)
        h = mix(h, cs->families[i]);
    for (int i = 0; i < cs->nfont_vars; i++) {
        u32 t;
        memcpy(&t, cs->font_vars[i].tag, 4);
        h = mix(h, (u64)t << 32 | f32_bits(cs->font_vars[i].value));
    }
    FontDesc d;
    font_desc_of(cs, &d);
    if (d.no_synthesis || d.adjust_by || d.plain_size)
        h = mix(h, (u64)f32_bits(d.adjust) << 32 | (u64)d.plain_size << 16 |
                       (u64)d.no_synthesis << 8 | d.adjust_by);
    h |= 1;
    struct FontEnt **at = &L->fonts[h >> 40 & (ARRAY_LEN(L->fonts) - 1)], *e = *at;
    for (; e; e = e->next)
        if (e->key == h)
            return &e->fi;
    FontStack* st = fontstack_get(L->fs, &d);
    f32 size      = cs->font_size;
    FontMetrics m = font_metrics(fontstack_primary(st), size);

    f32 a = roundf(m.ascent), de = roundf(m.descent);
    e       = arena_new(&L->font_mem, struct FontEnt);
    e->key  = h;
    e->next = *at;
    *at     = e;
    L->nfonts++;
    e->fi = (FontInfo){.st   = st,
                       .asc  = a,
                       .desc = de,
                       .line = a + de + roundf(m.line_gap),
                       .xh   = m.x_height > 0 ? m.x_height : size / 2,
                       .size = size,
                       .zero = m.zero_width > 0 ? m.zero_width : size / 2};
    return &e->fi;
}

/**
 * Return the used line-height of a style in px.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @return (f32)
 */
f32 ly_line_height(Layout* L, const ComputedStyle* cs) {
    return cs->line_height_normal ? ly_font(L, cs)->line : cs->line_height;
}

/**
 * Describe the emphasis mark of a style: glyph, font, side and height; false when none.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param o (EmphasisMark*)
 * @return (bool)
 */
bool layout_emphasis(Layout* L, const ComputedStyle* cs, EmphasisMark* o) {
    static const struct {
        Str name;
        u32 filled, open;
    } marks[] = {{S("double-circle"), 0x25C9, 0x25CE},
                 {S("circle"), 0x25CF, 0x25CB},
                 {S("triangle"), 0x25B2, 0x25B3},
                 {S("sesame"), 0xFE45, 0xFE46},
                 {S("dot"), 0x2022, 0x25E6}};

    const Str e = style_text(cs, PROP_text_emphasis_style);
    if (!e.n || str_eq(e, S("none")))
        return false;
    const bool open = str_find(e, S("open")) >= 0;
    u32 cp          = cs->writing_mode ? open ? 0xFE46 : 0xFE45 : open ? 0x25CB : 0x25CF;
    if (e.p[0] == '"' || e.p[0] == '\'') {
        const char* q = e.p + 1;
        cp            = e.n > 2 ? utf8_next(&q, e.p + e.n) : 0;
    } else
        for (size_t i = 0; i < ARRAY_LEN(marks); i++)
            if (str_find(e, marks[i].name) >= 0) {
                cp = open ? marks[i].open : marks[i].filled;
                break;
            }
    if (!cp)
        return false;
    const Str pos = style_text(cs, PROP_text_emphasis_position), lang = atom_str(cs->lang);
    const bool chinese =
        lang.n >= 2 && str_ieq(str_sub(lang, 0, 2), S("zh")) && (lang.n == 2 || lang.p[2] == '-');
    FontDesc d;
    font_desc_of(cs, &d);
    d.size             = cs->font_size / 2;
    FontStack* st      = fontstack_get(L->fs, &d);
    *o                 = (EmphasisMark){.cp = cp, .f = fontstack_for_cp(st, cp, 0), .size = d.size};
    const bool under   = str_find(pos, S("under")) >= 0;
    o->under           = cs->writing_mode ? str_find(pos, S("left")) >= 0
                                          : under || (chinese && str_find(pos, S("over")) < 0);
    o->gid             = font_glyph(o->f, cp);
    const bool central = cs->writing_mode && !text_sideways(cs);
    f32 mid            = 0;
    for (int i = 0; i < 2; i++) {
        const FontMetrics m = font_metrics(i ? o->f : fontstack_primary(st), d.size);
        const f32 gap = roundf(m.line_gap), a = roundf(m.ascent), de = roundf(m.descent);
        if (!i && central)
            mid = (a - de) / 2;
        const f32 up = (central ? (a + de) / 2 + mid : a) + floorf(gap / 2);
        o->asc       = MAX(o->asc, up);
        o->desc      = MAX(o->desc, a + de + gap - up);
    }
    return true;
}

/**
 * Fill the shaping options that a style asks for.
 * @param cs (const ComputedStyle*)
 * @param rtl (bool)
 * @param o (ShapeOpts*)
 * @return (void)
 */
void ly_shape_opts(const ComputedStyle* cs, bool rtl, ShapeOpts* o) {
    *o = (ShapeOpts){.rtl            = rtl,
                     .letter_spacing = cs->letter_spacing,
                     .word_spacing   = cs->word_spacing,
                     .features       = cs->font_features,
                     .nfeatures      = cs->nfont_features,
                     .no_kerning     = cs->font_kerning == 2,
                     .lang           = cs->lang};
    if (cs->writing_mode && str_ieq(style_text(cs, PROP_text_orientation), S("upright")))
        o->no_kerning = o->no_ligatures = true;
}

/**
 * Enter merged style i in the hash index.
 * @param L (Layout*)
 * @param i (size_t)
 * @return (void)
 */
static void link_merged(Layout* L, size_t i) {
    Merged* m = &L->merged.p[i];
    u32* at   = ly_chain(&L->merged_at, m->cs, m->block, m->line);
    m->next   = *at;
    *at       = (u32)i + 1;
}

/**
 * Text in the first line inherits from the pseudo-element instead of the block. What a nested
 * element took from the block is replaced.
 * ::first-letter uses the same trick to inherit from the inline box the letter is in.
 * @param L (Layout*)
 * @param cs (ComputedStyle*)
 * @param block (ComputedStyle*)
 * @param line (ComputedStyle*)
 * @return (ComputedStyle*)
 */
ComputedStyle* ly_merge_style(Layout* L, ComputedStyle* cs, ComputedStyle* block,
                              ComputedStyle* line) {
    if (L->lent) {
        cs    = cs == L->lent ? L->lender : cs;
        block = block == L->lent ? L->lender : block;
    }
    if (L->merged.n)
        for (u32 i = *ly_chain(&L->merged_at, cs, block, line); i; i = L->merged.p[i - 1].next) {
            const Merged* m = &L->merged.p[i - 1];
            if (m->cs == cs && m->block == block && m->line == line)
                return m->out;
        }
    ComputedStyle* o = xmalloc(sizeof *o);
    *o               = *cs;
    o->refs          = 1u << 30;
#define TAKE(f)                                                                                    \
    do {                                                                                           \
        if (!memcmp(&cs->f, &block->f, sizeof cs->f))                                              \
            o->f = line->f;                                                                        \
    } while (0)
    TAKE(color);
    TAKE(font_weight);
    TAKE(font_stretch);
    TAKE(font_style);
    TAKE(font_synthesis);
    TAKE(font_kerning);
    TAKE(font_variant_caps);
    TAKE(letter_spacing);
    TAKE(word_spacing);
    TAKE(text_transform);
    TAKE(lang);
#undef TAKE
    if (cs->families == block->families ||
        (cs->nfamilies == block->nfamilies &&
         !memcmp(cs->families, block->families, sizeof(Atom) * (size_t)cs->nfamilies))) {
        o->families  = line->families;
        o->nfamilies = line->nfamilies;
    }
    if (cs->nfont_features == block->nfont_features) {
        o->font_features  = line->font_features;
        o->nfont_features = line->nfont_features;
    }
    if (cs->ntext_shadow == block->ntext_shadow) {
        o->text_shadow  = line->text_shadow;
        o->ntext_shadow = line->ntext_shadow;
    }
    if (cs->font_size == block->font_size)
        o->font_size = line->font_size;
    if (cs->line_height_normal == block->line_height_normal &&
        cs->line_height_num == block->line_height_num) {
        o->line_height_normal = line->line_height_normal;
        o->line_height_num    = line->line_height_num;
        o->line_height =
            line->line_height_num >= 0 ? line->line_height_num * o->font_size : line->line_height;
    } else if (cs->line_height_num >= 0)
        o->line_height = cs->line_height_num * o->font_size;
    if (cs == block) {
        o->bg_color = line->bg_color;
        o->bg       = line->bg;
        o->nbg      = line->nbg;
    }
    if (cs == block) {
        o->deco_line |= line->deco_line;
        if (line->deco_line) {
            o->deco_style = line->deco_style;
            o->deco_color = line->deco_color;
        }
    }
    style_ref(cs);
    style_ref(block);
    style_ref(line);
    vec_push(&L->merged, (Merged){cs, block, line, o, 0});
    if (ly_chains_grow(&L->merged_at, L->merged.n))
        for (size_t i = 0; i < L->merged.n; i++)
            link_merged(L, i);
    else
        link_merged(L, L->merged.n - 1);
    return o;
}

/**
 * Return the style of the root inline box on the first line of b; owned by the layout.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (ComputedStyle*)
 */
ComputedStyle* ly_first_line_style(Layout* L, LBox* b) {
    return ly_merge_style(L, b->b.cs, b->b.cs, b->first_line);
}

typedef struct Src {
    Str s;
    const u32* map;
} Src;

/**
 * Map a character to its fullwidth form, or return it unchanged.
 * @param c (u32)
 * @return (u32)
 */
static u32 full_width(u32 c) {
    static const u16 kana[63] = {
        0x3002, 0x300C, 0x300D, 0x3001, 0x30FB, 0x30F2, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9,
        0x30E3, 0x30E5, 0x30E7, 0x30C3, 0x30FC, 0x30A2, 0x30A4, 0x30A6, 0x30A8, 0x30AA, 0x30AB,
        0x30AD, 0x30AF, 0x30B1, 0x30B3, 0x30B5, 0x30B7, 0x30B9, 0x30BB, 0x30BD, 0x30BF, 0x30C1,
        0x30C4, 0x30C6, 0x30C8, 0x30CA, 0x30CB, 0x30CC, 0x30CD, 0x30CE, 0x30CF, 0x30D2, 0x30D5,
        0x30D8, 0x30DB, 0x30DE, 0x30DF, 0x30E0, 0x30E1, 0x30E2, 0x30E4, 0x30E6, 0x30E8, 0x30E9,
        0x30EA, 0x30EB, 0x30EC, 0x30ED, 0x30EF, 0x30F3, 0x309B, 0x309C};
    static const u16 more[][2] = {
        {0xA2, 0xFFE0},   {0xA3, 0xFFE1},   {0xA5, 0xFFE5},   {0xA6, 0xFFE4},   {0xAC, 0xFFE2},
        {0xAF, 0xFFE3},   {0x20A9, 0xFFE6}, {0x2985, 0xFF5F}, {0x2986, 0xFF60}, {0xFFA0, 0x3164},
        {0xFFE8, 0x2502}, {0xFFE9, 0x2190}, {0xFFEA, 0x2191}, {0xFFEB, 0x2192}, {0xFFEC, 0x2193},
        {0xFFED, 0x25A0}, {0xFFEE, 0x25CB}};
    if (c < 0x7F)
        return c == ' ' ? 0x3000 : c > 0x20 ? c + 0xFEE0 : c;
    if (c >= 0xFF61 && c <= 0xFF9F)
        return kana[c - 0xFF61];
    if (c >= 0xFFA1 && c <= 0xFFBE)
        return c - 0xFFA1 + 0x3131;
    if (c >= 0xFFC2 && c <= 0xFFDC) {
        u32 k = c - 0xFFC2;
        return k % 8 > 5 ? c : 0x314F + k / 8 * 6 + k % 8;
    }
    for (size_t i = 0; i < ARRAY_LEN(more); i++)
        if (more[i][0] == c)
            return more[i][1];
    return c;
}

/**
 * Map a small kana to the full-size one, or return it unchanged.
 * @param c (u32)
 * @return (u32)
 */
static u32 full_kana(u32 c) {
    static const u16 small[] = {0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083,
                                0x3085, 0x3087, 0x308E, 0x30A1, 0x30A3, 0x30A5, 0x30A7,
                                0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE};
    for (size_t i = 0; i < ARRAY_LEN(small); i++)
        if (small[i] == c)
            return c + 1;
    return c == 0x3095   ? 0x304B
           : c == 0x3096 ? 0x3051
           : c == 0x30F5 ? 0x30AB
           : c == 0x30F6 ? 0x30B1
                         : c;
}

typedef struct Mapped {
    Buf b;
    VEC(u32) map;
} Mapped;

/**
 * Append UTF-16 text as UTF-8, all of it coming from the source offset at.
 * @param m (Mapped*)
 * @param p (const u16*)
 * @param n (size_t)
 * @param at (u32)
 * @return (void)
 */
static void put16(Mapped* m, const u16* p, size_t n, u32 at) {
    size_t before = m->b.n;
    utf16_to_utf8(p, n, &m->b);
    for (size_t i = before; i < m->b.n; i++)
        vec_push(&m->map, at);
}

/**
 * Apply text-transform; in_word: s continues a word. The result may live in L->tmp.
 * @param L (Layout*)
 * @param s (Str)
 * @param cs (const ComputedStyle*)
 * @param in_word (bool)
 * @return (Src)
 */
static Src transform(Layout* L, Str s, const ComputedStyle* cs, bool in_word) {
    u8 t = cs->text_transform;
    if (!t || !s.n)
        return (Src){s, NULL};
    bool ascii = true;
    for (size_t i = 0; i < s.n && ascii; i++)
        ascii = !((u8)s.p[i] & 0x80);
    Str lang     = atom_str(cs->lang);
    bool special = lang.n >= 2 && (str_starts(lang, S("tr")) || str_starts(lang, S("az")) ||
                                   str_starts(lang, S("lt")) || str_starts(lang, S("nl")));
    u8 cas       = t & 3;
    if (ascii && !special && !(t & 12) && cas != 3) {
        char* o = arena_alloc(&L->tmp, s.n);
        for (size_t i = 0; i < s.n; i++)
            o[i] = (char)(cas == 1 ? (s.p[i] >= 'a' && s.p[i] <= 'z' ? s.p[i] - 32 : s.p[i])
                                   : ch_lower((u8)s.p[i]));
        return (Src){{o, s.n}, NULL};
    }
    Mapped m = {0};
    size_t n = utf8_to_utf16_len(s), pre = in_word ? 1 : 0, on = 0;
    u16 *u = xreallocarray(NULL, n + 1, 2), *o = NULL;
    u[0] = 'x';
    utf8_to_utf16(s, u + pre);
    if (cas)
        o = uc_convert_case(u, n + pre,
                            cas == 1   ? UC_UPPER
                            : cas == 2 ? UC_LOWER
                                       : UC_TITLE,
                            lang, &on);
    const char *p = s.p, *end = s.p + s.n;
    if (!cas || on == n + pre) {
        const u16* q = o ? o + pre : u + pre;
        while (p < end) {
            u32 at = (u32)(p - s.p), c = utf8_next(&p, end);
            size_t k = c >= 0x10000 ? 2 : 1;
            put16(&m, q, k, at);
            q += k;
        }
    } else
        while (p < end) {
            size_t at = (size_t)(p - s.p), nx = uc_next_grapheme(s, at), k;
            Str g = str_sub(s, at, nx);
            u16 in[2 + 64], *r = NULL;
            size_t un = utf8_to_utf16_len(g);
            bool mid  = cas == 3 && (at || in_word) && !(at && ch_ws((u8)s.p[at - 1]));
            if (un <= 64) {
                in[0] = 'x';
                utf8_to_utf16(g, in + (mid ? 1 : 0));
                r = uc_convert_case(in, un + (mid ? 1 : 0),
                                    cas == 1   ? UC_UPPER
                                    : cas == 2 ? UC_LOWER
                                               : UC_TITLE,
                                    lang, &k);
                put16(&m, r + (mid ? 1 : 0), k - (mid ? 1 : 0), (u32)at);
            } else
                for (size_t i = 0; i < g.n; i++) {
                    buf_putc(&m.b, g.p[i]);
                    vec_push(&m.map, (u32)(at + i));
                }
            free(r);
            p = s.p + nx;
        }
    free(o);
    free(u);
    if (t & 12) {
        Mapped w      = {0};
        const char *q = m.b.p, *e = m.b.p + m.b.n;
        while (q < e) {
            u32 at = m.map.p[q - m.b.p], c = utf8_next(&q, e);
            if (t & 4 && !ch_ws((int)c))
                c = full_width(c);
            if (t & 8)
                c = full_kana(c);
            size_t before = w.b.n;
            buf_put_cp(&w.b, c);
            for (size_t i = before; i < w.b.n; i++)
                vec_push(&w.map, at);
        }
        buf_free(&m.b);
        vec_free(&m.map);
        m = w;
    }
    Src r   = {arena_str(&L->tmp, buf_str(&m.b)), NULL};
    u32* mp = arena_array(&L->tmp, u32, r.s.n + 1);
    if (r.s.n)
        memcpy(mp, m.map.p, r.s.n * sizeof *mp);
    r.map = mp;
    buf_free(&m.b);
    vec_free(&m.map);
    return r;
}

/**
 * Return a text of its own as text-transform shows it; it may live in L->tmp.
 * @param L (Layout*)
 * @param s (Str)
 * @param cs (const ComputedStyle*)
 * @return (Str)
 */
Str ly_cased(Layout* L, Str s, const ComputedStyle* cs) { return transform(L, s, cs, false).s; }

typedef struct Collect {
    Layout* L;
    LBox* b;
    bool first;
    Buf text;
    VEC(u32) map;
    VEC(Item) items;
    Buf open;
    bool eat;
    bool bidi, in_word, has_floats;
    int nblocks;
    LBox* lca;
} Collect;

/**
 * Append text to the paragraph, all of it coming from the source offset at.
 * @param c (Collect*)
 * @param s (Str)
 * @param at (u32)
 * @return (void)
 */
static void put(Collect* c, Str s, u32 at) {
    buf_puts(&c->text, s);
    vec_reserve(&c->map, c->map.n + s.n);
    for (size_t i = 0; i < s.n; i++)
        c->map.p[c->map.n++] = at;
}

/**
 * Append a piece of the text of a box as it is.
 * @param c (Collect*)
 * @param s (const Src*) all of that text
 * @param from (size_t)
 * @param to (size_t)
 * @param base (u32) source offset of the text, unless s has a map
 * @return (void)
 */
static void put_piece(Collect* c, const Src* s, size_t from, size_t to, u32 base) {
    const size_t n = to - from;
    buf_puts(&c->text, str_sub(s->s, from, to));
    vec_reserve(&c->map, c->map.n + n);
    u32* m = c->map.p + c->map.n;
    for (size_t i = 0; i < n; i++)
        m[i] = base + (s->map ? s->map[from + i] : (u32)(from + i));
    c->map.n += n;
}

/**
 * Find the end of the words that start at i. With white space collapsing, single spaces between
 * them stay as they are. *last: where the last of the words begins.
 * @param s (Str)
 * @param i (size_t)
 * @param collapses (bool)
 * @param last (size_t*)
 * @return (size_t)
 */
static size_t words_end(Str s, size_t i, bool collapses, size_t* last) {
    for (*last = i;;) {
        i++;
        while (i < s.n && !ch_ws((u8)s.p[i]))
            i++;
        if (!collapses || i + 1 >= s.n || s.p[i] != ' ' || ch_ws((u8)s.p[i + 1]))
            return i;
        *last = ++i;
    }
}

/**
 * Return the style of content for the lines being collected, ::first-line merged in.
 * @param c (Collect*)
 * @param cs (ComputedStyle*)
 * @return (ComputedStyle*)
 */
static ComputedStyle* style_for(Collect* c, ComputedStyle* cs) {
    return c->first && c->b->first_line ? ly_merge_style(c->L, cs, c->b->b.cs, c->b->first_line)
                                        : cs;
}

/**
 * Append an empty item at the end of the text; the pointer is valid until the next one.
 * @param c (Collect*)
 * @param t (ItemType)
 * @param b (LBox*)
 * @param cs (ComputedStyle*)
 * @return (Item*)
 */
static Item* item(Collect* c, ItemType t, LBox* b, ComputedStyle* cs) {
    vec_push(&c->items, (Item){.type  = (u8)t,
                               .box   = b,
                               .cs    = cs,
                               .start = (u32)c->text.n,
                               .end   = (u32)c->text.n,
                               .wrap  = ly_wraps(cs)});
    Item* it = &vec_last(&c->items);
    if (t != IT_OPEN && t != IT_CLOSE && t != IT_FLOAT && t != IT_OOF && t != IT_RUBY) {
        it->lca = c->lca ? c->lca : c->b;
        c->lca  = ly_parent(b);
    }
    return it;
}

/**
 * Append a forced line break, after which the open bidi embeddings start again.
 * @param c (Collect*)
 * @param b (LBox*)
 * @param cs (ComputedStyle*)
 * @param at (u32)
 * @return (void)
 */
static void forced_break(Collect* c, LBox* b, ComputedStyle* cs, u32 at) {
    item(c, IT_BR, b, cs);
    put(c, S("\n"), at);
    put(c, buf_str(&c->open), at);
    vec_last(&c->items).end = (u32)c->text.n;
    c->eat                  = true;
    c->in_word              = false;
}

/**
 * Tell whether a character is East Asian wide but no Hangul.
 * @param cp (u32)
 * @return (bool)
 */
static bool wide_no_hangul(u32 cp) {
    return (uc_east_asian_wide(cp) || (cp >= 0xFF61 && cp <= 0xFF9F)) &&
           !(cp >= 0x1100 && cp <= 0x11FF) && !(cp >= 0xAC00 && cp <= 0xD7FF) &&
           !(cp >= 0x3130 && cp <= 0x318F);
}

/**
 * css-text "segment break transformation": a line feed between two wide characters, or next to a
 * zero width space, vanishes.
 * @param c (const Collect*)
 * @param s (Str)
 * @param next (size_t)
 * @return (bool)
 */
static bool drop_break(const Collect* c, Str s, size_t next) {
    static const char zw[] = "\xE2\x80\x8B";
    Str before             = buf_str(&c->text);
    if (str_ends(before, S("\xE2\x80\x8B")) || str_starts(str_sub(s, next, s.n), str_c(zw)))
        return true;
    if (next >= s.n || !((u8)s.p[next] & 0x80) || !before.n || !((u8)before.p[before.n - 1] & 0x80))
        return false;
    size_t a = before.n - 1;
    while (a && ((u8)before.p[a] & 0xC0) == 0x80)
        a--;
    const char *p = before.p + a, *q = s.p + next;
    return wide_no_hangul(utf8_next(&p, before.p + before.n)) &&
           wide_no_hangul(utf8_next(&q, s.p + s.n));
}

/**
 * Append the text from start to here as an item like proto; nothing when it is empty.
 * @param c (Collect*)
 * @param proto (Item)
 * @param start (size_t)
 * @return (void)
 */
static void end_text(Collect* c, Item proto, size_t start) {
    if (c->text.n == start)
        return;
    proto.start = (u32)start;
    proto.end   = (u32)c->text.n;
    proto.lca   = c->lca ? c->lca : c->b;
    c->lca      = ly_parent(proto.box);
    vec_push(&c->items, proto);
}

/**
 * A collapsible space vanished behind another one, but a line may still break there.
 * @param c (Collect*)
 * @return (void)
 */
static void soft_break(Collect* c) {
    for (size_t i = c->items.n; i-- > 0;) {
        Item* it = &c->items.p[i];
        if (it->type == IT_TEXT)
            it->soft = true;
        if (it->type != IT_OPEN && it->type != IT_CLOSE && it->type != IT_FLOAT &&
            it->type != IT_OOF && it->type != IT_RUBY)
            return;
    }
}

/**
 * Append a text box with white space collapsed and text-transform applied.
 * @param c (Collect*)
 * @param t (LBox*)
 * @return (void)
 */
static void add_text(Collect* c, LBox* t) {
    ComputedStyle* cs = style_for(c, t->b.cs);
    Node* n           = t->b.node;
    Str s             = t->gen ? t->gen_text : is_text(n) ? buf_str(&as_text(n)->data) : (Str){0};
    u32 base          = 0;
    if (!t->gen && (t->src_a || t->src_b)) {
        base = (u32)MIN((size_t)t->src_a, s.n);
        s    = str_sub(s, base, t->src_b ? t->src_b : s.n);
    }
    Src src = transform(c->L, s, cs, c->in_word);
    if (c->first && src.s.n != s.n && c->b->first_line)
        src = (Src){s, NULL};
    s = src.s;
#define AT(i) (base + (src.map ? src.map[i] : (u32)(i)))
    u8 ws        = t->force_pre ? WS_PRE : cs->white_space;
    bool keep_sp = ws == WS_PRE || ws == WS_PRE_WRAP || ws == WS_BREAK_SPACES,
         keep_nl = keep_sp || ws == WS_PRE_LINE;
    Item proto   = {.type = IT_TEXT,
                    .box  = t,
                    .cs   = cs,
                    .wrap = (ws != WS_PRE || t->b.pseudo == PSEUDO_MARKER + 1) && ly_wraps(cs)};
    size_t box0 = c->text.n, start = box0;
    for (size_t i = 0; i < s.n;) {
        u8 ch = (u8)s.p[i];
        if (ch == '\r' && keep_nl) {
            i++;
            continue;
        }
        if (ch == '\n' && keep_nl) {
            if (ws == WS_PRE_LINE)
                while (c->text.n > start && c->text.p[c->text.n - 1] == ' ') {
                    c->text.n--;
                    c->map.n--;
                }
            end_text(c, proto, start);
            forced_break(c, t, cs, AT(i));
            vec_last(&c->items).wrap = proto.wrap;
            start                    = c->text.n;
            i++;
            continue;
        }
        if (ch == '\t' && keep_sp) {
            end_text(c, proto, start);
            Item* it = item(c, IT_TAB, t, cs);
            it->wrap = proto.wrap;
            put(c, S("\t"), AT(i));
            vec_last(&c->items).end = (u32)c->text.n;
            start                   = c->text.n;
            c->eat = c->in_word = false;
            i++;
            continue;
        }
        if (ch_ws(ch) && !keep_sp) {
            size_t j = i;
            bool nl  = false;
            while (j < s.n && ch_ws((u8)s.p[j])) {
                if (keep_nl && (s.p[j] == '\n'))
                    break;
                nl |= s.p[j] == '\n';
                j++;
            }
            if (!c->eat && !(nl && drop_break(c, s, j)) &&
                !(keep_nl && j < s.n && s.p[j] == '\n')) {
                put(c, S(" "), AT(i));
                c->eat = true;
            } else if (c->eat && proto.wrap && c->text.n == start)
                soft_break(c);
            c->in_word = false;
            i          = j;
            continue;
        }
        size_t last   = i;
        const bool sp = ch == ' ';
        size_t j      = sp ? i + 1 : words_end(s, i, !keep_sp, &last);
        if (sp || last != i)
            c->in_word = false;
        for (size_t k = last; k < j && !c->in_word; k++)
            c->in_word = ch_alpha((u8)s.p[k]) || ch_digit((u8)s.p[k]) || (u8)s.p[k] >= 0x80;
        put_piece(c, &src, i, j, base);
        c->eat = false;
        i      = j;
    }
#undef AT
    end_text(c, proto, start);

    if (!c->first) {
        t->b.text = (Str){(const char*)(uintptr_t)box0, c->text.n - box0};
        ly_box_news(c->L, t);
    }
}

static const char* const bidi_open[6][2] = {
    {"", ""},
    {"\xE2\x80\xAA", "\xE2\x80\xAB"},
    {"\xE2\x81\xA6", "\xE2\x81\xA7"},
    {"\xE2\x80\xAD", "\xE2\x80\xAE"},
    {"\xE2\x81\xA6\xE2\x80\xAD", "\xE2\x81\xA7\xE2\x80\xAE"},
    {"\xE2\x81\xA8", "\xE2\x81\xA8"}};
static const char* const bidi_close[6] = {
    "", "\xE2\x80\xAC", "\xE2\x81\xA9", "\xE2\x80\xAC", "\xE2\x80\xAC\xE2\x81\xA9", "\xE2\x81\xA9"};

/**
 * Return the ruby box around an annotation within the same lines, or NULL.
 * @param c (const LBox*)
 * @param rt (const LBox*)
 * @return (LBox*)
 */
static LBox* ruby_of(const LBox* c, const LBox* rt) {
    LBox* p = ly_parent(rt);
    while (p != c && p->b.cs->display != DISP_RUBY && p->b.kind == BOX_INLINE)
        p = ly_parent(p);
    return p != c && p->b.cs->display == DISP_RUBY ? p : NULL;
}

/**
 * Return the first item of the base that the annotation at item i belongs to.
 * @param items (const Item*)
 * @param i (int)
 * @return (int)
 */
int ly_ruby_base(const Item* items, int i) {
    const LBox* r = ly_parent(items[i].box);
    while (r->b.cs->display != DISP_RUBY)
        r = ly_parent(r);
    int k = i;
    while (
        k > 0 && !(items[k - 1].type == IT_OPEN && items[k - 1].box == r) &&
        !(items[k - 1].type == IT_RUBY && ly_parent(items[k - 1].box) == ly_parent(items[i].box)))
        k--;
    return k;
}

/**
 * Remove a collapsible space at the end of a ruby base.
 * @param c (Collect*)
 * @return (void)
 */
static void drop_last_space(Collect* c) {
    const size_t n = c->text.n;
    size_t i       = c->items.n;
    if (!n || c->text.p[n - 1] != ' ')
        return;
    while (i && (c->items.p[i - 1].type == IT_CLOSE || c->items.p[i - 1].type == IT_OPEN) &&
           c->items.p[i - 1].start == n && c->items.p[i - 1].end == n)
        i--;
    if (!i)
        return;
    Item* t = &c->items.p[i - 1];
    if (t->type != IT_TEXT || t->end != n || t->cs->white_space == WS_PRE ||
        t->cs->white_space == WS_PRE_WRAP || t->cs->white_space == WS_BREAK_SPACES ||
        t->box->force_pre)
        return;
    t->end--;
    if (!c->first)
        t->box->b.text.n--;
    for (; i < c->items.n; i++)
        c->items.p[i].start = c->items.p[i].end = (u32)n - 1;
    c->text.n--;
    c->map.n--;
}

enum { MAX_WHOLE_BASE = 60 };

/**
 * Append items for all children of p, inline boxes opened and closed around theirs.
 * @param c (Collect*)
 * @param p (LBox*)
 * @return (void)
 */
static void collect(Collect* c, LBox* p) {
    EACH_CHILD (b, p) {
        ComputedStyle* cs = b->b.cs;
        if (b->b.oof) {
            item(c, IT_OOF, b, cs);
            continue;
        }
        if (b->b.is_float) {
            item(c, IT_FLOAT, b, cs);
            c->has_floats = true;
            continue;
        }
        if (b->b.kind == BOX_MARKER && p == c->b && p->outside_marker)
            continue;
        switch (b->b.kind) {
        case BOX_TEXT:
            add_text(c, b);
            continue;
        case BOX_BR:
            forced_break(c, b, style_for(c, cs), 0);
            continue;
        case BOX_INLINE: {
            u8 ub = MIN(cs->unicode_bidi, 5), rtl = cs->direction == 1;
            item(c, IT_OPEN, b, style_for(c, cs));
            size_t o        = c->open.n;
            const bool ruby = cs->display == DISP_RUBY;
            if (ruby)
                c->eat = true;
            if (ub) {
                if (rtl || ub == 3 || ub == 4)
                    c->bidi = true;
                put(c, str_c(bidi_open[ub][rtl]), 0);
                buf_puts(&c->open, str_c(bidi_open[ub][rtl]));
                vec_last(&c->items).end = (u32)c->text.n;
            }
            if (el_is(b->b.node, T_wbr) && !b->b.pseudo) {
                item(c, IT_WBR, b, cs);
                c->lca = p;
                put(c, S("\xE2\x80\x8B"), 0);
                vec_last(&c->items).end = (u32)c->text.n;
            }
            collect(c, b);
            c->open.n = o;
            if (ruby)
                c->eat = false;
            item(c, IT_CLOSE, b, style_for(c, cs));
            if (ub) {
                put(c, str_c(bidi_close[ub]), 0);
                vec_last(&c->items).end = (u32)c->text.n;
            }
            if (c->lca == b)
                c->lca = p;
            continue;
        }
        default:
            if (b->is_block_level) {
                item(c, IT_BLOCK, b, cs);
                put(c, S("\n"), 0);
                put(c, buf_str(&c->open), 0);
                vec_last(&c->items).end = (u32)c->text.n;
                c->nblocks++;
                c->eat = true;
            } else if (cs->display == DISP_RUBY_TEXT && ruby_of(c->b, b)) {
                drop_last_space(c);
                item(c, IT_RUBY, b, cs);
                c->eat = true;
            } else {
                item(c, IT_ATOMIC, b, cs);
                put(c, S("\xEF\xBF\xBC"), 0);
                vec_last(&c->items).end = (u32)c->text.n;
                c->eat                  = false;
            }
            c->in_word = false;
        }
    }
}

/**
 * Tell whether text may hold right-to-left characters or controls; false is certain.
 * @param s (Str)
 * @return (bool)
 */
bool ly_has_rtl(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c < 0xD6)
            continue;
        u8 d = i + 1 < s.n ? (u8)s.p[i + 1] : 0, e = i + 2 < s.n ? (u8)s.p[i + 2] : 0;
        if (c < 0xE0 || (c == 0xE0 && d < 0xA4) || (c == 0xEF && d >= 0xAC && d < 0xBC) ||
            (c == 0xF0 && (d == 0x90 || d == 0x9E)))
            return true;
        if (c == 0xE2 &&
            ((d == 0x80 && (e == 0x8F || e == 0xAB || e == 0xAE)) || (d == 0x81 && e == 0xA7)))
            return true;
    }
    return false;
}

/**
 * Return the UC_LB_* flags for line-break and word-break.
 * @param cs (const ComputedStyle*)
 * @return (int)
 */
static int break_flags(const ComputedStyle* cs) {
    return (cs->line_break != 3 ? UC_LB_LOOSE_KANA : 0) |
           (cs->word_break == 1 ? UC_LB_BREAK_ALL : 0) |
           (cs->word_break == 2 ? UC_LB_KEEP_ALL : 0) |
           (!cs->line_break && cs->word_break != 1 ? UC_LB_WEB : 0);
}

/**
 * css-text 5.1: lines may break beside atomic inlines whatever the neighbour is, unless it is made
 * to glue (NBSP is not, here).
 * @param cp (u32)
 * @return (bool)
 */
static bool glues(u32 cp) {
    return cp == 0x2060 || cp == 0xFEFF || cp == 0x200D || cp == 0x202F || cp == 0x2007 ||
           cp == 0x2011 || cp == 0x034F || (cp >= 0x035C && cp <= 0x0362) || cp == 0x0F08 ||
           cp == 0x0F0C || cp == 0x0F12;
}

/**
 * Return the character that ends before byte i, 0 at the start.
 * @param s (Str)
 * @param i (size_t)
 * @return (u32)
 */
static u32 cp_before(Str s, size_t i) {
    if (!i)
        return 0;
    size_t a = i - 1;
    while (a && ((u8)s.p[a] & 0xC0) == 0x80)
        a--;
    const char* p = s.p + a;
    return utf8_next(&p, s.p + i);
}

/**
 * Set the break opportunity before every byte, by the style of the item it is in.
 * @param c (Collect*)
 * @param brk (u8*)
 * @return (void)
 */
static void find_breaks(Collect* c, u8* brk) {
    Str s    = buf_str(&c->text);
    int base = break_flags(c->b->b.cs), have = base;
    u8* alt = NULL;
    uc_line_breaks_css(s, base, brk);
    for (size_t i = 0; i < c->items.n; i++) {
        const Item* it = &c->items.p[i];
        if (it->type == IT_ATOMIC) {
            const char* p = s.p + it->end;
            if (it->start && brk[it->start] == UC_BREAK_NO && !glues(cp_before(s, it->start)))
                brk[it->start] = UC_BREAK_ALLOWED;
            if (it->end < s.n && brk[it->end] == UC_BREAK_NO && !glues(utf8_next(&p, s.p + s.n)))
                brk[it->end] = UC_BREAK_ALLOWED;
        }
        if (it->type == IT_RUBY) {
            const u32 a = c->items.p[ly_ruby_base(c->items.p, (int)i)].start;
            if (it->start - a <= MAX_WHOLE_BASE)
                for (u32 k = a + 1; k < it->start; k++)
                    brk[k] = UC_BREAK_NO;
            continue;
        }
        const ComputedStyle* cs = it->cs;
        if (it->type == IT_TAB && it->wrap && cs->white_space == WS_BREAK_SPACES && it->end < s.n)
            brk[it->end] = UC_BREAK_ALLOWED;
        if (it->type != IT_TEXT || !it->wrap)
            continue;
        int f = break_flags(cs);
        if (f != base) {
            if (!alt)
                alt = arena_alloc(&c->L->tmp, s.n + 1);
            if (have != f)
                uc_line_breaks_css(s, have = f, alt);
            memcpy(brk + it->start + 1, alt + it->start + 1, it->end - it->start - 1);
        }
        if (cs->line_break == 4)
            for (size_t k = uc_next_grapheme(s, it->start); k < it->end; k = uc_next_grapheme(s, k))
                if (brk[k] == UC_BREAK_NO)
                    brk[k] = UC_BREAK_ALLOWED;
        if (cs->white_space == WS_BREAK_SPACES)
            for (u32 k = it->start + 1; k <= it->end && k < s.n; k++)
                if (s.p[k - 1] == ' ' || (k >= it->start + 3 &&
                                          ly_space_utf8((u32)(u8)s.p[k - 3] << 16 |
                                                        (u32)(u8)s.p[k - 2] << 8 | (u8)s.p[k - 1])))
                    brk[k] = UC_BREAK_ALLOWED;
        ly_hyphenate(s, it->start, it->end, cs, brk);
    }
}

/**
 * Reserve n bytes, aligned to 16, in a block being measured; returns their offset.
 * @param off (size_t*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t blob_size(size_t* off, size_t n) {
    size_t at = (*off + 15) & ~(size_t)15;
    *off      = at + n;
    return at;
}

/**
 * Kerning does not stop at a tag: text that only differs in, say, colour is shaped in one go and
 * then cut at the tags.
 * @param L (Layout*)
 * @param a (const ComputedStyle*)
 * @param b (const ComputedStyle*)
 * @return (bool)
 */
static bool joins(Layout* L, const ComputedStyle* a, const ComputedStyle* b) {
    if (a == b)
        return true;
    ShapeOpts x, y;
    ly_shape_opts(a, false, &x);
    ly_shape_opts(b, false, &y);
    return ly_font(L, a)->st == ly_font(L, b)->st && x.letter_spacing == y.letter_spacing &&
           x.word_spacing == y.word_spacing && x.no_kerning == y.no_kerning &&
           x.no_ligatures == y.no_ligatures && x.lang == y.lang && x.nfeatures == y.nfeatures &&
           (!x.nfeatures ||
            !memcmp(x.features, y.features, (size_t)x.nfeatures * sizeof *x.features));
}

/**
 * Shape item i with the text items it joins, then cut the runs; false leaves it unshaped.
 * @param L (Layout*)
 * @param items (Item*)
 * @param n (size_t)
 * @param i (size_t)
 * @param s (Str)
 * @return (bool)
 */
static bool shape_joined(Layout* L, Item* items, size_t n, size_t i, Str s) {
    Item* it    = &items[i];
    size_t last = i, parts = 1;
    const bool rtl = it->level & 1;
    for (size_t j = i + 1; j < n && parts < 32; j++) {
        const Item* q = &items[j];
        if (q->type == IT_OPEN || q->type == IT_CLOSE) {
            if (!ly_ifc_empty(&(Ifc){.items = items}, (int)j, (int)j + 1) ||
                q->cs->vertical_align != VA_BASELINE)
                break;
            continue;
        }
        if (q->type != IT_TEXT || q->start != items[last].end || q->level != it->level ||
            !joins(L, it->cs, q->cs))
            break;
        last = j;
        parts++;
    }
    if (parts == 1)
        return false;
    ShapeOpts o;
    ly_shape_opts(it->cs, rtl, &o);
    int nr, r = 0, g = 0;
    ShapedRun *all = text_shape(ly_font(L, it->cs)->st, str_sub(s, it->start, items[last].end), &o,
                                &L->tmp, &nr),
              *out = arena_array(&L->tmp, ShapedRun, (size_t)nr + parts);
    for (size_t q = i; q <= last; q++) {
        Item* t = &items[rtl ? last - (q - i) : q];
        if (t->type != IT_TEXT)
            continue;
        const u32 a = t->start - it->start, b = t->end - it->start;
        u32 low  = UINT32_MAX;
        t->runs  = out;
        t->nruns = 0;
        while (r < nr) {
            const ShapedRun* w = &all[r];
            const int from     = g;
            f32 width          = 0;
            for (; g < w->n && w->g[g].cluster >= a && w->g[g].cluster < b; g++) {
                low = MIN(low, w->g[g].cluster);
                w->g[g].cluster -= a;
                width += w->g[g].adv;
            }
            if (g > from) {
                *out       = *w;
                out->g     = w->g + from;
                out->n     = g - from;
                out->start = MAX(w->start, a) - a;
                out->end   = MIN(w->end, b) - a;
                out->width = width;
                out++;
                t->nruns++;
            }
            if (g < w->n)
                break;
            r++;
            g = 0;
        }

        if (low != a)
            goto apart;
    }
    if (r == nr)
        return true;
apart:
    for (size_t j = i; j <= last; j++)
        if (items[j].type == IT_TEXT) {
            items[j].runs  = NULL;
            items[j].nruns = 0;
        }
    return false;
}

/**
 * Tell whether all vertical text of a style lies on its side.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool text_sideways(const ComputedStyle* cs) {
    return cs->writing_mode > 2 || str_ieq(style_text(cs, PROP_text_orientation), S("sideways"));
}

/**
 * Tell whether a character stands upright in vertical text; brackets and dashes turn (uax50).
 * @param cs (const ComputedStyle*)
 * @param c (u32)
 * @return (bool)
 */
bool text_stands(const ComputedStyle* cs, u32 c) {
    if (cs->writing_mode > 2)
        return false;
    const Str o = style_text(cs, PROP_text_orientation);
    if (o.n && !str_ieq(o, S("mixed")))
        return str_ieq(o, S("upright"));
    if ((c >= 0x3008 && c <= 0x3011) || (c >= 0x3014 && c <= 0x301F) || c == 0x3030 ||
        c == 0x30FC || c == 0xFF08 || c == 0xFF09 || c == 0xFF0D || (c >= 0xFF1A && c <= 0xFF1E) ||
        (c >= 0xFF3B && c <= 0xFF3F) || c >= 0x3FFFE)
        return false;
    return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2E80 && c <= 0xA4CF) ||
           (c >= 0xA960 && c <= 0xA97F) || (c >= 0xAC00 && c <= 0xD7FF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE10 && c <= 0xFE1F) ||
           (c >= 0xFF01 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) ||
           (c >= 0x1F000 && c <= 0x1FAFF) || c >= 0x20000;
}

/**
 * What stands up moves the line on by its vertical advance.
 * @param cs (const ComputedStyle*)
 * @param runs (ShapedRun*)
 * @param n (int)
 * @param s (Str)
 * @return (void)
 */
void ly_stand_up(const ComputedStyle* cs, ShapedRun* runs, int n, Str s) {
    for (int k = 0; k < n; k++)
        for (int i = 0; i < runs[k].n; i++) {
            ShapedRun* r   = &runs[k];
            ShapedGlyph* g = &r->g[i];
            const char* p  = s.p + g->cluster;
            if (g->adv > 0 && text_stands(cs, utf8_next(&p, s.p + s.n))) {
                const f32 more =
                    font_vert_advance(r->font, g->gid, r->size) + cs->letter_spacing - g->adv;
                g->adv += more;
                r->width += more;
            }
        }
}

enum { PU_OTHER, PU_OPEN, PU_CLOSE, PU_MIDDLE, PU_NARROW_OPEN, PU_NARROW_CLOSE };

/**
 * Tell whether font-feature-settings set punctuation widths, so that trimming must not.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool has_spacing_features(const ComputedStyle* cs) {
    static const char* const names[] = {"halt", "vhal", "palt", "vpal",
                                        "chws", "vchw", "hwid", "pwid"};
    for (int i = 0; i < cs->nfont_features; i++)
        for (size_t k = 0; k < ARRAY_LEN(names); k++)
            if (cs->font_features[i].value && !memcmp(cs->font_features[i].tag, names[k], 4))
                return true;
    return false;
}

/**
 * Tell whether the font of a run has features for trimmed punctuation.
 * @param r (const ShapedRun*)
 * @return (bool)
 */
static bool spacing_font(const ShapedRun* r) {
    return font_has_feature(r->font, "halt") || font_has_feature(r->font, "chws");
}

/**
 * Classify a character for text-spacing-trim as PU_*, by where its glyph has ink.
 * @param r (const ShapedRun*)
 * @param g (const ShapedGlyph*)
 * @param c (u32)
 * @param spacing (f32)
 * @return (int)
 */
static int punct_kind(const ShapedRun* r, const ShapedGlyph* g, u32 c, f32 spacing) {
    if (c < 0x80)
        return c == '(' || c == '[' || c == '{'   ? PU_NARROW_OPEN
               : c == ')' || c == ']' || c == '}' ? PU_NARROW_CLOSE
                                                  : PU_OTHER;
    int k     = PU_OTHER;
    bool look = false;
    switch (c) {
    case 0x2018:
    case 0x201C:
        k = PU_OPEN;
        break;
    case 0x2019:
    case 0x201D:
        k = PU_CLOSE;
        break;
    case 0x3000:
    case 0x30FB:
        k = PU_MIDDLE;
        break;
    case 0x3001:
    case 0x3002:
    case 0xFF0C:
    case 0xFF0E:
    case 0xFF1A:
    case 0xFF1B:
        k    = PU_CLOSE;
        look = true;
        break;
    case 0x3008:
    case 0x300A:
    case 0x300C:
    case 0x300E:
    case 0x3010:
    case 0x3014:
    case 0x3016:
    case 0x3018:
    case 0x301A:
    case 0x301D:
    case 0xFF08:
    case 0xFF3B:
    case 0xFF5B:
    case 0xFF5F:
        k = PU_OPEN;
        break;
    case 0x3009:
    case 0x300B:
    case 0x300D:
    case 0x300F:
    case 0x3011:
    case 0x3015:
    case 0x3017:
    case 0x3019:
    case 0x301B:
    case 0x301E:
    case 0x301F:
    case 0xFF09:
    case 0xFF3D:
    case 0xFF5D:
    case 0xFF60:
        k = PU_CLOSE;
        break;
    default:
        return PU_OTHER;
    }
    if (fabsf(g->adv - spacing - r->size) > 0.01f * r->size)
        return k == PU_OPEN ? PU_NARROW_OPEN : k == PU_CLOSE && !look ? PU_NARROW_CLOSE : PU_OTHER;
    Rect ink;
    if (look && (!font_glyph_box(r->font, g->gid, &ink) || ink.x + ink.w > 0.5f))
        return PU_MIDDLE;
    return k;
}

/**
 * Tell whether text may hold punctuation that can be trimmed; false is certain.
 * @param s (Str)
 * @return (bool)
 */
static bool may_have_punctuation(Str s) {
    return memchr(s.p, 0xE3, s.n) || memchr(s.p, 0xEF, s.n) || memchr(s.p, 0xE2, s.n);
}

typedef struct Trimmer {
    Layout* L;
    Str s;
    u8* edge;
    int before;
    ShapedGlyph* bg;
    ShapedRun* br;
    u32 bat;
} Trimmer;

typedef struct TrimRule {
    bool none, all, both;
    u8 at_start;
} TrimRule;

/**
 * Read text-spacing-trim; none is set too when font features already space the punctuation.
 * @param cs (const ComputedStyle*)
 * @return (TrimRule)
 */
static TrimRule trim_rule(const ComputedStyle* cs) {
    const Str v    = style_text(cs, PROP_text_spacing_trim);
    const bool all = str_eq(v, S("trim-all")), both = all || str_eq(v, S("trim-both"));
    return (TrimRule){.none     = str_eq(v, S("space-all")) || has_spacing_features(cs),
                      .all      = all,
                      .both     = both,
                      .at_start = both || str_eq(v, S("trim-start")) ? EDGE_CUT_START
                                  : str_eq(v, S("space-first"))      ? EDGE_CUT_WRAPPED
                                                                     : 0};
}

/**
 * Tell whether a character is a fullwidth comma, full stop, colon or semicolon.
 * @param c (u32)
 * @return (bool)
 */
static bool is_fullwidth_stop(u32 c) {
    return c == 0x3001 || c == 0x3002 || c == 0xFF0C || c == 0xFF0E || c == 0xFF1A || c == 0xFF1B;
}

/**
 * Trim a fullwidth punctuation mark after the character before it, and note what line ends need.
 * @param T (Trimmer*)
 * @param r (ShapedRun*)
 * @param g (ShapedGlyph*)
 * @param at (u32)
 * @param c (u32)
 * @param kind (int)
 * @param rule (const TrimRule*)
 * @return (void)
 */
static void trim_mark(Trimmer* T, ShapedRun* r, ShapedGlyph* g, u32 at, u32 c, int kind,
                      const TrimRule* rule) {
    const f32 half = r->size / 2;
    const int was  = T->before;
    bool cut       = kind == PU_OPEN &&
               (was == PU_OPEN || was == PU_CLOSE || was == PU_MIDDLE || was == PU_NARROW_OPEN);
    if (!T->edge) {
        T->edge = arena_alloc(&T->L->tmp, T->s.n + 1);
        memset(T->edge, 0, T->s.n + 1);
    }
    if (rule->all)
        cut = c != 0x3000;
    if (cut) {
        g->adv -= half;
        r->width -= half;
        g->dx -= kind == PU_OPEN ? half : kind == PU_MIDDLE ? half / 2 : 0;
    }
    if (kind == PU_OPEN) {
        if (!cut)
            T->edge[at] = rule->at_start;
        else if (!rule->at_start)
            T->edge[at] = EDGE_GROW_START;
        else
            T->edge[at] =
                rule->at_start == EDGE_CUT_WRAPPED ? EDGE_GROW_START | EDGE_CUT_WRAPPED : 0;
    } else if (kind == PU_CLOSE && !cut) {
        T->edge[at] = is_fullwidth_stop(c) ? 0 : rule->both ? EDGE_CUT_END : EDGE_MAY_CUT_END;
        T->bg       = g;
        T->br       = r;
        T->bat      = at;
    }
}

/**
 * Trim the punctuation in one text item.
 * @param T (Trimmer*)
 * @param it (const Item*)
 * @return (void)
 */
static void trim_item(Trimmer* T, const Item* it) {
    const TrimRule rule = trim_rule(it->cs);
    for (int k = 0; k < it->nruns; k++) {
        ShapedRun* r    = &it->runs[k];
        const bool able = !rule.none && spacing_font(r);
        for (int q = 0; q < r->n; q++) {
            ShapedGlyph* g = &r->g[q];
            const u32 at   = it->start + g->cluster;
            const char* p  = T->s.p + at;
            const u32 c    = utf8_next(&p, T->s.p + T->s.n);
            const int kind = c < 0x80 || (c >= 0x2018 && c <= 0x201D) ||
                                     (c >= 0x3000 && c <= 0x30FB) || c >= 0xFF08
                                 ? punct_kind(r, g, c, it->cs->letter_spacing)
                                 : PU_OTHER;
            if (T->bg && T->before == PU_CLOSE &&
                (kind == PU_CLOSE || kind == PU_MIDDLE || kind == PU_NARROW_CLOSE)) {
                T->bg->adv -= T->br->size / 2;
                T->br->width -= T->br->size / 2;
                T->edge[T->bat] = 0;
            }
            T->bg = NULL;
            if (able && kind >= PU_OPEN && kind <= PU_MIDDLE)
                trim_mark(T, r, g, at, c, kind, &rule);
            T->before = kind;
        }
    }
}

/**
 * Trim the blank half of fullwidth punctuation next to other punctuation; returns what the ends of
 * lines need to know, in the scratch arena, or NULL.
 * @param L (Layout*)
 * @param items (const Item*)
 * @param n (size_t)
 * @param s (Str)
 * @return (u8*)
 */
static u8* trim_punctuation(Layout* L, const Item* items, size_t n, Str s) {
    if (!s.n || !may_have_punctuation(s))
        return NULL;
    Trimmer T = {.L = L, .s = s, .before = PU_OTHER};
    for (size_t i = 0; i < n; i++) {
        const Item* it = &items[i];
        if (it->type == IT_OPEN || it->type == IT_CLOSE || it->type == IT_FLOAT ||
            it->type == IT_OOF)
            continue;
        if (it->type == IT_TEXT && !(it->level & 1))
            trim_item(&T, it);
        else
            T.before = PU_OTHER;
    }
    return T.edge;
}

/**
 * Give the items their bidi levels, cut where the level changes; returns the paragraph's level.
 * @param c (Collect*)
 * @param s (Str)
 * @return (int)
 */
static int split_levels(Collect* c, Str s) {
    const bool plain = c->b->b.cs->unicode_bidi == 5;
    int base         = c->b->b.cs->direction == 1;
    u8* levels       = arena_alloc(&c->L->tmp, s.n + 1);
    u32 para         = 0;
    VEC(Item) items  = {0};
    if (!plain)
        uc_bidi_levels(s, base, levels);
    for (size_t i = 0; i < c->items.n; i++) {
        Item it = c->items.p[i];
        if (plain && (!i || (it.start >= para && it.start < s.n))) {
            size_t e = i;
            while (e < c->items.n && c->items.p[e].type != IT_BR && c->items.p[e].type != IT_BLOCK)
                e++;
            para = e < c->items.n ? MAX(c->items.p[e].start + 1, it.start) : (u32)s.n;
            base = uc_bidi_levels(str_sub(s, it.start, para), -1, levels + it.start);
        }
        it.para       = (u8)base;
        it.level      = it.start < s.n ? levels[it.start] : (u8)base;
        const u32 end = it.end;
        for (u32 k = it.start + 1; k < end && it.type == IT_TEXT; k++)
            if (levels[k] != levels[k - 1]) {
                it.end = k;
                vec_push(&items, it);
                it.start = k;
                it.level = levels[k];
                it.lca   = ly_parent(it.box);
            }
        it.end = end;
        vec_push(&items, it);
    }
    vec_free(&c->items);
    c->items.p   = items.p;
    c->items.n   = items.n;
    c->items.cap = items.cap;
    return base;
}

/**
 * Shape the texts into the scratch arena, and count the runs and glyphs of all.
 * @param c (Collect*)
 * @param s (Str)
 * @param nruns (size_t*)
 * @param nglyphs (size_t*)
 * @return (void)
 */
static void shape_items(Collect* c, Str s, size_t* nruns, size_t* nglyphs) {
    Layout* L     = c->L;
    const LBox* b = c->b;
    for (size_t i = 0; i < c->items.n; i++) {
        Item* it = &c->items.p[i];
        if (it->type != IT_TEXT)
            continue;
        const Str text = str_sub(s, it->start, it->end);
        it->shy        = it->cs->hyphens != 0;
        if (!it->runs && !shape_joined(L, c->items.p, c->items.n, i, s)) {
            ShapeOpts o;
            ly_shape_opts(it->cs, it->level & 1, &o);
            if (b->b.kind == BOX_MARKER && (u8)s.p[it->start] >= 0x80)
                o.letter_spacing = o.word_spacing = 0;
            it->runs = text_shape(ly_font(L, it->cs)->st, text, &o, &L->tmp, &it->nruns);
        }
        if (b->wm)
            ly_stand_up(it->cs, it->runs, it->nruns, text);
        *nruns += (size_t)it->nruns;
        for (int k = 0; k < it->nruns; k++)
            *nglyphs += (size_t)it->runs[k].n;
    }
}

/**
 * Return where the text of a box starts in the text of all items.
 * @param c (const Collect*)
 * @param o (const LBox*)
 * @return (u32)
 */
static u32 text_offset(const Collect* c, const LBox* o) {
    return o->b.text.n && c->first ? (u32)(o->b.text.p - c->b->ifc->text.p)
                                   : (u32)(uintptr_t)o->b.text.p;
}

/**
 * Move the runs of a text to ru and their glyphs to g, both past them then, and sum its advances.
 * @param f (Ifc*)
 * @param it (Item*)
 * @param ru (ShapedRun**)
 * @param g (ShapedGlyph**)
 * @return (void)
 */
static void copy_runs(Ifc* f, Item* it, ShapedRun** ru, ShapedGlyph** g) {
    const u32 len   = it->end - it->start;
    ShapedRun* mine = *ru;
    for (int k = 0; k < it->nruns; k++) {
        ShapedRun* r = (*ru)++;
        *r           = it->runs[k];
        if (r->n)
            memcpy(*g, r->g, (size_t)r->n * sizeof **g);
        r->g     = *g;
        r->level = it->level;
        for (int q = 0; q < r->n; q++) {
            ShapedGlyph* gl = &r->g[q];
            if (gl->cluster < len)
                f->pos[it->start + gl->cluster] += gl->adv;
            gl->cluster += it->box_off;
        }
        r->start += it->box_off;
        r->end += it->box_off;
        *g += r->n;
    }
    it->runs = mine;
    f64 x    = 0;
    for (u32 k = it->start; k < it->end; k++) {
        x += f->pos[k];
        f->pos[k] = (f32)x;
    }
}

/**
 * Shape what was collected and move it into one block, owned by the caller; frees c.
 * @param c (Collect*)
 * @return (Ifc*)
 */
static Ifc* finish(Collect* c) {
    LBox* b         = c->b;
    const Str s     = buf_str(&c->text);
    int base        = b->b.cs->direction == 1;
    const bool bidi = c->bidi || base || ly_has_rtl(s);
    if (bidi && s.n)
        base = split_levels(c, s);

    size_t nruns = 0, nglyphs = 0;
    shape_items(c, s, &nruns, &nglyphs);
    const size_t n  = c->items.n;
    const u8* edge  = trim_punctuation(c->L, c->items.p, n, s);
    size_t z        = sizeof(Ifc);
    const size_t oi = blob_size(&z, n * sizeof(Item)), op = blob_size(&z, (s.n + 1) * sizeof(f32)),
                 om  = blob_size(&z, c->first ? 0 : (s.n + 1) * sizeof(u32)),
                 oru = blob_size(&z, nruns * sizeof(ShapedRun)),
                 og = blob_size(&z, nglyphs * sizeof(ShapedGlyph)), ot = blob_size(&z, s.n + 1),
                 ob = blob_size(&z, s.n + 1), oe = blob_size(&z, edge ? s.n + 1 : 0);
    char* m = xmalloc(z);
    Ifc* f  = (Ifc*)(void*)m;
    *f      = (Ifc){.text       = {m + ot, s.n},
                    .items      = (Item*)(void*)(m + oi),
                    .n          = (int)n,
                    .brk        = (u8*)m + ob,
                    .pos        = (f32*)(void*)(m + op),
                    .bidi       = bidi,
                    .has_floats = c->has_floats,
                    .base_level = (u8)base,
                    .nseg       = c->nblocks};
    if (s.n)
        memcpy(m + ot, s.p, s.n);
    m[ot + s.n] = 0;
    if (edge) {
        f->edge = (u8*)m + oe;
        memcpy(f->edge, edge, s.n + 1);
    }
    memset(f->pos, 0, (s.n + 1) * sizeof(f32));
    memset(f->brk, 0, s.n + 1);
    if (s.n)
        find_breaks(&(Collect){.L     = c->L,
                               .b     = b,
                               .text  = c->text,
                               .items = {c->items.p, c->items.n, c->items.cap}},
                    f->brk);
    u32* map = c->first ? NULL : (u32*)(void*)(m + om);
    if (map && s.n)
        memcpy(map, c->map.p, s.n * sizeof *map);
    ShapedRun* ru  = (ShapedRun*)(void*)(m + oru);
    ShapedGlyph* g = (ShapedGlyph*)(void*)(m + og);
    for (size_t i = 0; i < n; i++) {
        Item* it = &c->items.p[i];
        if (it->type == IT_TEXT || it->type == IT_TAB || it->type == IT_BR)
            it->box_off = it->type == IT_TEXT || it->box->b.kind == BOX_TEXT
                              ? it->start - text_offset(c, it->box)
                              : 0;
        if (it->type == IT_TEXT)
            copy_runs(f, it, &ru, &g);
        f->items[i] = *it;
    }

    for (size_t i = 0; i < b->ifc_texts.n && !c->first; i++) {
        LBox* t          = b->ifc_texts.p[i];
        const size_t off = (size_t)(uintptr_t)t->b.text.p;
        t->b.text.p      = m + ot + off;
        t->b.text_map    = !t->gen && map ? map + off : NULL;
    }
    vec_free(&c->items);
    vec_free(&c->map);
    buf_free(&c->text);
    buf_free(&c->open);
    return f;
}

/**
 * List the text boxes in the lines of b, descending from p.
 * @param b (LBox*)
 * @param p (LBox*)
 * @return (void)
 */
static void list_texts(LBox* b, LBox* p) {
    EACH_CHILD (c, p)
        if (c->b.kind == BOX_TEXT)
            vec_push(&b->ifc_texts, c);
        else if (c->b.kind == BOX_INLINE && !c->b.oof && !c->b.is_float)
            list_texts(b, c);
}

/**
 * Return the inline content of b, made when needed; first asks for the ::first-line variant.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param first (bool)
 * @return (Ifc*)
 */
Ifc* ly_ifc(Layout* L, LBox* b, bool first) {
    if (b->ifc_dirty) {
        ly_ifc_free(b);
        b->ifc_dirty = false;
    }
    first      = first && b->first_line;
    Ifc** slot = first ? &b->ifc1 : &b->ifc;
    if (*slot)
        return *slot;
    if (first)
        ly_ifc(L, b, false);
    Collect c = {.L = L, .b = b, .first = first, .eat = true};

    u8 ub = b->b.cs->unicode_bidi;
    if (ub == 3 || ub == 4) {
        const char* o = bidi_open[3][b->b.cs->direction == 1];
        put(&c, str_c(o), 0);
        buf_puts(&c.open, str_c(o));
        c.bidi = true;
    }
    collect(&c, b);
    if (!first) {
        b->ifc_texts.n = 0;
        list_texts(b, b);
    }
    *slot = finish(&c);
    if (L->tmp.total > (size_t)1 << 20)
        arena_free(&L->tmp);
    return *slot;
}

/**
 * Free the collected inline content of a box; its text boxes point nowhere then.
 * @param b (LBox*)
 * @return (void)
 */
void ly_ifc_free(LBox* b) {
    free(b->ifc);
    free(b->ifc1);
    b->ifc = b->ifc1 = NULL;
    b->ifc_texts.n   = 0;
}

/**
 * Tell whether an out-of-flow box would have been inline, by its specified display.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_inline_before_oof(const LBox* b) {
    u8 d = b->b.cs->orig_display;
    return d == DISP_INLINE || d == DISP_INLINE_BLOCK || d == DISP_INLINE_FLEX ||
           d == DISP_INLINE_GRID || d == DISP_INLINE_TABLE || d == DISP_CONTENTS;
}

/**
 * Tell whether a length is not zero; calc() counts as not zero.
 * @param l (Len)
 * @return (bool)
 */
static bool nonzero(Len l) {
    return l.kind == LEN_PX ? l.v != 0 : l.kind == LEN_PCT ? l.pct != 0 : l.kind == LEN_CALC;
}

/**
 * Tell whether items from..to need no line box: no text, atomics, or edges of a size.
 * @param f (const Ifc*)
 * @param from (int)
 * @param to (int)
 * @return (bool)
 */
bool ly_ifc_empty(const Ifc* f, int from, int to) {
    for (int i = from; i < to; i++) {
        const Item* it = &f->items[i];
        switch (it->type) {
        case IT_TEXT:
        case IT_TAB:
        case IT_BR:
        case IT_ATOMIC:
        case IT_RUBY:
            return false;
        case IT_OPEN:
        case IT_CLOSE: {
            const ComputedStyle* s = it->box->ps;
            int e = (it->type == IT_OPEN) != (s->direction == 1) ? SIDE_LEFT : SIDE_RIGHT;
            if (nonzero(s->margin[e]) || nonzero(s->padding[e]) || s->border_w[e] > 0)
                return false;
            break;
        }
        default:
            break;
        }
    }
    return true;
}
