#include "internal.h"

typedef struct Type1 {
    Buf priv;
    Str* glyph;
    char** names;
    int nglyphs;
    Str* subr;
    int nsubrs;
    int len_iv;
    Mat matrix;
} Type1;

/**
 * Decrypt with the cipher of eexec and charstrings, dropping the first bytes.
 * @param in (Str)
 * @param key (u16)
 * @param drop (size_t)
 * @param out (Buf*)
 * @return (void)
 */
static void decrypt(Str in, u16 key, size_t drop, Buf* out) {
    for (size_t i = 0; i < in.n; i++) {
        u8 c = (u8)in.p[i];
        if (i >= drop)
            buf_putc(out, (char)(c ^ key >> 8));
        key = (u16)((c + key) * 52845u + 22719u);
    }
}

/**
 * Free a font; called by the text module.
 * @param ud (void*)
 * @return (void)
 */
static void type1_drop(void* ud) {
    Type1* t = ud;
    buf_free(&t->priv);
    free(t->glyph);
    for (int i = 0; i < t->nglyphs; i++)
        free(t->names[i]);
    free(t->names);
    free(t->subr);
    free(t);
}

typedef struct Pen {
    const Type1* t;
    Path* out;
    f32 st[64], ps[32];
    int n, nps;
    f32 x, y, lsb;
    bool open, flex, done;
    Point flex_at[8];
    int nflex, ops;
} Pen;

/**
 * Map a point of the glyph to em units, y down.
 * @param p (const Pen*)
 * @param x (f32)
 * @param y (f32)
 * @return (Point)
 */
static Point place(const Pen* p, f32 x, f32 y) {
    Mat m = p->t->matrix;
    return (Point){m.a * x + m.c * y + m.e, -(m.b * x + m.d * y + m.f)};
}

/**
 * Move the pen; within a flex only the point is noted.
 * @param p (Pen*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void move(Pen* p, f32 dx, f32 dy) {
    p->x += dx;
    p->y += dy;
    if (p->flex) {
        if (p->nflex < 8)
            p->flex_at[p->nflex++] = (Point){p->x, p->y};
        return;
    }
    if (p->open)
        path_close(p->out);
    Point a = place(p, p->x, p->y);
    path_move(p->out, a.x, a.y);
    p->open = true;
}

/**
 * Draw a line.
 * @param p (Pen*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void line(Pen* p, f32 dx, f32 dy) {
    p->x += dx;
    p->y += dy;
    Point a = place(p, p->x, p->y);
    path_line(p->out, a.x, a.y);
}

/**
 * Draw a curve given by three steps.
 * @param p (Pen*)
 * @param a (f32)
 * @param b (f32)
 * @param c (f32)
 * @param d (f32)
 * @param e (f32)
 * @param f (f32)
 * @return (void)
 */
static void curve(Pen* p, f32 a, f32 b, f32 c, f32 d, f32 e, f32 f) {
    Point u = place(p, p->x + a, p->y + b), v = place(p, p->x + a + c, p->y + b + d);
    p->x += a + c + e;
    p->y += b + d + f;
    Point w = place(p, p->x, p->y);
    path_cubic(p->out, u.x, u.y, v.x, v.y, w.x, w.y);
}

/**
 * Return the glyph of a name, or -1.
 * @param t (const Type1*)
 * @param name (const char*)
 * @return (int)
 */
static int glyph_named(const Type1* t, const char* name) {
    for (int i = 0; name && i < t->nglyphs; i++)
        if (!strcmp(t->names[i], name))
            return i;
    return -1;
}

static void run(Pen* p, Str cs, int depth);

/**
 * Draw an accented letter from two glyphs named by their places in StandardEncoding.
 * @param p (Pen*)
 * @param depth (int)
 * @return (void)
 */
static void seac(Pen* p, int depth) {
    const u16* e = encoding_standard();
    f32 ox = p->lsb - p->st[0] + p->st[1], oy = p->st[2];
    int code[2] = {(u8)whole(p->st[3]), (u8)whole(p->st[4])};
    for (int i = 0; i < 2; i++) {
        int g = glyph_named(p->t, cp_glyph_name(e[code[i]]));
        if (g < 0)
            continue;
        p->n = 0;
        p->x = i ? ox : 0;
        p->y = i ? oy : 0;
        run(p, p->t->glyph[g], depth + 1);
        p->done = false;
    }
}

/**
 * Call a routine of the interpreter: flex and hint replacement are the ones that exist.
 * @param p (Pen*)
 * @return (void)
 */
static void other_subr(Pen* p) {
    if (p->n < 2)
        return;
    int which = whole(p->st[--p->n]), count = whole(p->st[--p->n]);
    count = CLAMP(count, 0, p->n);
    if (which == 1) {
        p->flex  = true;
        p->nflex = 0;
    } else if (which == 0 && p->flex) {
        p->flex = false;
        if (p->nflex >= 7) {
            const Point* f = p->flex_at;
            for (int k = 1; k < 7; k += 3) {
                Point u = place(p, f[k].x, f[k].y), v = place(p, f[k + 1].x, f[k + 1].y),
                      w = place(p, f[k + 2].x, f[k + 2].y);
                path_cubic(p->out, u.x, u.y, v.x, v.y, w.x, w.y);
            }
        }
        p->nps          = 0;
        p->ps[p->nps++] = p->y;
        p->ps[p->nps++] = p->x;
        p->n -= count;
        return;
    }
    p->nps = 0;
    for (int i = 0; i < count && p->nps < 32; i++)
        p->ps[p->nps++] = p->st[--p->n];
    if (which == 3) {
        p->nps   = 1;
        p->ps[0] = 3;
    }
}

/**
 * Do an operator of two bytes.
 * @param p (Pen*)
 * @param op (int)
 * @param depth (int)
 * @return (void)
 */
static void escape(Pen* p, int op, int depth) {
    f32* s = p->st;
    switch (op) {
    case 6:
        if (p->n >= 5)
            seac(p, depth);
        p->done = true;
        break;
    case 7:
        p->lsb = p->n > 0 ? s[0] : 0;
        p->x += p->lsb;
        p->y += p->n > 1 ? s[1] : 0;
        break;
    case 12:
        if (p->n >= 2) {
            s[p->n - 2] = s[p->n - 1] != 0 ? s[p->n - 2] / s[p->n - 1] : 0;
            p->n--;
        }
        return;
    case 16:
        other_subr(p);
        return;
    case 17:
        if (p->n < 64)
            s[p->n++] = p->nps ? p->ps[--p->nps] : 0;
        return;
    case 33:
        if (p->n >= 2) {
            p->x = s[0];
            p->y = s[1];
        }
        break;
    default:
        break;
    }
    p->n = 0;
}

/**
 * Do an operator of one byte that draws or moves.
 * @param p (Pen*)
 * @param op (int)
 * @return (void)
 */
static void draw_op(Pen* p, int op) {
    f32* s = p->st;
    memset(s + p->n, 0, (size_t)(64 - p->n) * sizeof *s);
    switch (op) {
    case 4:
        move(p, 0, s[0]);
        break;
    case 5:
        line(p, s[0], s[1]);
        break;
    case 6:
        line(p, s[0], 0);
        break;
    case 7:
        line(p, 0, s[0]);
        break;
    case 8:
        curve(p, s[0], s[1], s[2], s[3], s[4], s[5]);
        break;
    case 9:
        if (p->open)
            path_close(p->out);
        p->open = false;
        break;
    case 13:
        p->lsb = s[0];
        p->x += s[0];
        break;
    case 21:
        move(p, s[0], s[1]);
        break;
    case 22:
        move(p, s[0], 0);
        break;
    case 30:
        curve(p, 0, s[0], s[1], s[2], s[3], 0);
        break;
    case 31:
        curve(p, s[0], 0, s[1], s[2], 0, s[3]);
        break;
    default:
        break;
    }
    p->n = 0;
}

/**
 * Run a decrypted charstring.
 * @param p (Pen*)
 * @param cs (Str)
 * @param depth (int)
 * @return (void)
 */
static void run(Pen* p, Str cs, int depth) {
    for (size_t i = 0; i < cs.n && !p->done && depth < 16 && p->ops < 200000;) {
        int b = (u8)cs.p[i++];
        p->ops++;
        if (b >= 32) {
            f32 v;
            if (b <= 246)
                v = (f32)(b - 139);
            else if (b < 255) {
                int w = i < cs.n ? (u8)cs.p[i++] : 0;
                v     = (f32)(b <= 250 ? (b - 247) * 256 + w + 108 : -(b - 251) * 256 - w - 108);
            } else {
                u32 w = 0;
                for (int k = 0; k < 4; k++)
                    w = w << 8 | (i < cs.n ? (u8)cs.p[i++] : 0u);
                v = (f32)(i32)w;
            }
            if (p->n < 63)
                p->st[p->n++] = v;
        } else if (b == 10) {
            int k = p->n ? whole(p->st[--p->n]) : -1;
            if (k >= 0 && k < p->t->nsubrs)
                run(p, p->t->subr[k], depth + 1);
        } else if (b == 11)
            return;
        else if (b == 14)
            p->done = true;
        else if (b == 12)
            escape(p, i < cs.n ? (u8)cs.p[i++] : 0, depth);
        else
            draw_op(p, b);
    }
}

/**
 * Draw a glyph; called by the text module.
 * @param ud (void*)
 * @param gid (u32)
 * @param out (Path*)
 * @return (bool)
 */
static bool type1_outline(void* ud, u32 gid, Path* out) {
    const Type1* t = ud;
    if (gid >= (u32)t->nglyphs)
        return false;
    Pen p = {.t = t, .out = out};
    run(&p, t->glyph[gid], 0);
    if (p.open)
        path_close(out);
    return out->verbs.n > 0;
}

/**
 * Take the segments of a PFB file apart; other files are copied.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void strip_pfb(Str in, Buf* out) {
    if (!in.n || (u8)in.p[0] != 0x80) {
        buf_puts(out, in);
        return;
    }
    for (size_t i = 0; i + 6 <= in.n && (u8)in.p[i] == 0x80 && in.p[i + 1] != 3;) {
        size_t n = (u8)in.p[i + 2] | (size_t)(u8)in.p[i + 3] << 8 | (size_t)(u8)in.p[i + 4] << 16 |
                   (size_t)(u8)in.p[i + 5] << 24;
        buf_puts(out, str_sub(in, i + 6, i + 6 + n));
        i += 6 + n;
    }
}

/**
 * Decrypt what follows "eexec", which may be written in hexadecimal digits.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void read_private(Str in, Buf* out) {
    while (in.n && ch_ws(in.p[0]))
        in = str_sub(in, 1, in.n);
    bool hex = in.n >= 4;
    for (size_t i = 0; i < 4 && hex; i++)
        hex = ch_hex(in.p[i]) >= 0;
    if (!hex) {
        decrypt(in, 55665, 4, out);
        return;
    }
    Buf b    = {0};
    int high = -1;
    for (size_t i = 0; i < in.n; i++) {
        int h = ch_hex(in.p[i]);
        if (h < 0)
            continue;
        if (high < 0)
            high = h;
        else {
            buf_putc(&b, (char)(high << 4 | h));
            high = -1;
        }
    }
    decrypt(buf_str(&b), 55665, 4, out);
    buf_free(&b);
}

/**
 * Decrypt a charstring in place and return what it is without its first bytes.
 * @param t (Type1*)
 * @param at (size_t)
 * @param n (size_t)
 * @return (Str)
 */
static Str charstring(Type1* t, size_t at, size_t n) {
    if (t->len_iv < 0)
        return str_n(t->priv.p + at, n);
    Buf b = {0};
    decrypt(str_n(t->priv.p + at, n), 4330, (size_t)t->len_iv, &b);
    if (b.n)
        memcpy(t->priv.p + at, b.p, b.n);
    Str s = str_n(t->priv.p + at, b.n);
    buf_free(&b);
    return s;
}

/**
 * Read "count RD bytes": a number, a word, one space and that many bytes.
 * @param t (Type1*)
 * @param l (Lexer*)
 * @param out (Str*)
 * @return (bool)
 */
static bool read_binary(Type1* t, Lexer* l, Str* out) {
    Obj n = lex(l), word = lex(l);
    if (n.kind != PO_INT || n.i < 0 || word.kind != PO_WORD || l->p >= l->end)
        return false;
    l->p++;
    if (n.i > l->end - l->p)
        return false;
    *out = charstring(t, (size_t)(l->p - (const u8*)t->priv.p), (size_t)n.i);
    l->p += n.i;
    return true;
}

/**
 * Return a lexer on the private part after a word; false when it is not there.
 * @param t (const Type1*)
 * @param word (Str)
 * @param mem (Arena*)
 * @param l (Lexer*)
 * @return (bool)
 */
static bool find_word(const Type1* t, Str word, Arena* mem, Lexer* l) {
    ptrdiff_t at = str_find(buf_str(&t->priv), word);
    if (at < 0)
        return false;
    const u8* p = (const u8*)t->priv.p;
    *l          = (Lexer){.p = p + at + word.n, .end = p + t->priv.n, .mem = mem};
    return true;
}

/**
 * Read the subroutines.
 * @param t (Type1*)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_subrs(Type1* t, Arena* mem) {
    Lexer l;
    if (!find_word(t, S("/Subrs"), mem, &l))
        return;
    Obj n = lex(&l);
    if (n.kind != PO_INT || n.i <= 0 || n.i > 65536)
        return;
    t->nsubrs = (int)n.i;
    t->subr   = xcalloc((size_t)n.i, sizeof *t->subr);
    for (;;) {
        Obj o = lex(&l);
        if (o.kind == PO_END || obj_is(o, "CharStrings"))
            return;
        if (!obj_is(o, "dup"))
            continue;
        Obj i = lex(&l);
        Str s;
        if (i.kind != PO_INT || !read_binary(t, &l, &s))
            return;
        if (i.i >= 0 && i.i < t->nsubrs)
            t->subr[i.i] = s;
    }
}

/**
 * Read the glyphs and their names.
 * @param t (Type1*)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_glyphs(Type1* t, Arena* mem) {
    Lexer l;
    if (!find_word(t, S("/CharStrings"), mem, &l))
        return;
    VEC(Str) glyphs  = {0};
    VEC(char*) names = {0};
    while (glyphs.n < 65535) {
        Obj o = lex(&l);
        Str s;
        if (o.kind == PO_END || (obj_is(o, "end") && o.kind == PO_WORD && glyphs.n))
            break;
        if (o.kind != PO_NAME)
            continue;
        Str name = arena_str(mem, obj_str(o));
        if (!read_binary(t, &l, &s))
            break;
        vec_push(&glyphs, s);
        vec_push(&names, str_dupz(name));
    }
    t->glyph   = glyphs.p;
    t->names   = names.p;
    t->nglyphs = (int)glyphs.n;
}

/**
 * Read the encoding in the clear part: "dup 65 /A put".
 * @param fp (FontProgram*)
 * @param clear (Str)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_encoding(FontProgram* fp, Str clear, Arena* mem) {
    ptrdiff_t at = str_find(clear, S("/Encoding"));
    if (at < 0)
        return;
    Lexer l = {.p = (const u8*)clear.p + at + 9, .end = (const u8*)clear.p + clear.n, .mem = mem};
    Obj o   = lex(&l);
    if (obj_is(o, "StandardEncoding")) {
        const u16* e = encoding_standard();
        for (int c = 0; c < 256; c++) {
            const char* name = e[c] ? cp_glyph_name(e[c]) : NULL;
            int g            = name ? fontfile_glyph(fp, str_c(name)) : -1;
            fp->encoding[c]  = g > 0 ? (u32)g : 0;
        }
        fp->has_encoding = true;
        return;
    }
    while ((o = lex(&l)).kind != PO_END && !(obj_is(o, "def") || obj_is(o, "readonly"))) {
        if (!obj_is(o, "dup"))
            continue;
        Obj code = lex(&l), name = lex(&l);
        int g = name.kind == PO_NAME ? fontfile_glyph(fp, obj_str(name)) : -1;
        if (code.kind == PO_INT && code.i >= 0 && code.i < 256 && g >= 0) {
            fp->encoding[code.i] = (u32)g;
            fp->has_encoding     = true;
        }
    }
}

/**
 * Read the matrix from the units of the glyphs to the em.
 * @param t (Type1*)
 * @param clear (Str)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_matrix(Type1* t, Str clear, Arena* mem) {
    t->matrix    = (Mat){0.001f, 0, 0, 0.001f, 0, 0};
    ptrdiff_t at = str_find(clear, S("/FontMatrix"));
    if (at < 0)
        return;
    Lexer l = {.p = (const u8*)clear.p + at + 11, .end = (const u8*)clear.p + clear.n, .mem = mem};
    f32 v[6];
    if (!obj_is(lex(&l), "["))
        return;
    for (int i = 0; i < 6; i++)
        v[i] = (f32)obj_num(lex(&l), 0);
    if (v[0] != 0 && v[3] != 0)
        t->matrix = (Mat){v[0], v[1], v[2], v[3], v[4], v[5]};
}

/**
 * Load a Type 1 font; false when it has no glyphs.
 * @param fp (FontProgram*)
 * @param data (Str)
 * @return (bool)
 */
bool type1_load(FontProgram* fp, Str data) {
    Buf file  = {0};
    Arena mem = {0};
    strip_pfb(data, &file);
    ptrdiff_t at = str_find(buf_str(&file), S("eexec"));
    Type1* t     = xcalloc(1, sizeof *t);
    if (at >= 0) {
        Str clear = str_sub(buf_str(&file), 0, (size_t)at);
        read_private(str_sub(buf_str(&file), (size_t)at + 5, file.n), &t->priv);
        Lexer l;
        t->len_iv = find_word(t, S("/lenIV"), &mem, &l) ? obj_int(lex(&l), 4) : 4;
        read_subrs(t, &mem);
        read_glyphs(t, &mem);
        read_matrix(t, clear, &mem);
        fp->nglyphs = t->nglyphs;
        fp->names   = xcalloc((size_t)t->nglyphs + 1, sizeof *fp->names);
        for (int i = 0; i < t->nglyphs; i++)
            fp->names[i] = str_dupz(str_c(t->names[i]));
        read_encoding(fp, clear, &mem);
    }
    buf_free(&file);
    arena_free(&mem);
    if (!t->nglyphs) {
        type1_drop(t);
        return false;
    }
    fp->font = font_custom(t->nglyphs, type1_outline, type1_drop, t);
    return true;
}
