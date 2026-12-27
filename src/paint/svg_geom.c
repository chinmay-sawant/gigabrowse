#include "svg_int.h"
#include "net.h"

SvNames sv_n;

/**
 * Make the atoms of the names in SV_NAMES, once.
 * @return (void)
 */
static void names_init(void) {
    if (sv_n.stitchTiles)
        return;
#define X(id, s) sv_n.id = ATOM(s);
    SV_NAMES(X)
#undef X
}

/**
 * Set up a context at the root space of env with a fresh budget; false without a style engine.
 * @param cx (Cx*)
 * @param sh (Shared*)
 * @param env (const SvgEnv*)
 * @param e (Element*)
 * @return (bool)
 */
bool cx_init(Cx* cx, Shared* sh, const SvgEnv* env, Element* e) {
    names_init();
    if (!sh->budget) {
        sh->budget = 400000;
        sh->pixels = 3000000000ll;
    }
    *cx = (Cx){.sh    = sh,
               .env   = env,
               .se    = env->se,
               .fs    = env->fs,
               .doc   = e->n.doc,
               .base  = MAT_ID,
               .m     = MAT_ID,
               .alpha = 1,
               .vw    = env->viewport.w,
               .vh    = env->viewport.h};
    return env->se != NULL;
}

/**
 * Free the arena and the styles of <use> content that an entry point collected.
 * @param sh (Shared*)
 * @return (void)
 */
void shared_free(Shared* sh) {
    for (u32 i = 0; i < sh->inst_cap; i++)
        style_unref(sh->inst[i].cs);
    free(sh->inst);
    arena_free(&sh->a);
}

/**
 * Take one element from the budget where content can repeat; false when it is used up.
 * @param cx (Cx*)
 * @return (bool)
 */
bool sv_spend(Cx* cx) { return !cx->counted || cx->sh->budget-- > 0; }

/**
 * Tell whether a reference to e is being followed already, or the chain is over 64 long.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @return (bool)
 */
bool sv_active(const Cx* cx, const Element* e) {
    int n = 0;
    for (const Active* a = cx->active; a; a = a->up)
        if (a->e == e || ++n > 64)
            return true;
    return false;
}

/**
 * Return the style of e; under <use> that of the instance, inherited from parent.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param parent (const ComputedStyle*)
 * @return (const ComputedStyle*)
 */
const ComputedStyle* sv_style(Cx* cx, Element* e, const ComputedStyle* parent) {
    if (!cx->inst)
        return style_of(cx->se, e);
    Shared* s = cx->sh;
    if (s->ninst * 2 >= s->inst_cap) {
        u32 cap             = s->inst_cap ? s->inst_cap * 2 : 256;
        struct InstStyle* n = xcalloc(cap, sizeof *n);
        for (u32 i = 0; i < s->inst_cap; i++) {
            if (!s->inst[i].e)
                continue;
            u32 h = (u32)(((uintptr_t)s->inst[i].e >> 4 ^ (uintptr_t)s->inst[i].parent >> 3) *
                              0x9E3779B97F4A7C15ull >>
                          32);
            while (n[h & (cap - 1)].e)
                h++;
            n[h & (cap - 1)] = s->inst[i];
        }
        free(s->inst);
        s->inst     = n;
        s->inst_cap = cap;
    }
    u32 h = (u32)(((uintptr_t)e >> 4 ^ (uintptr_t)parent >> 3) * 0x9E3779B97F4A7C15ull >> 32);
    for (;; h++) {
        struct InstStyle* i = &s->inst[h & (s->inst_cap - 1)];
        if (i->e == e && i->parent == parent)
            return i->cs;
        if (i->e)
            continue;
        *i = (struct InstStyle){e, parent, style_of_instance(cx->se, e, (ComputedStyle*)parent)};
        s->ninst++;
        return i->cs;
    }
}

/**
 * Return the trimmed href or xlink:href of an element, empty without one.
 * @param e (const Element*)
 * @return (Str)
 */
Str sv_href(const Element* e) {
    const Attr* a = el_attr(e, A_href);
    if (!a)
        a = el_attr_ns(e, atom(ns_uri(NS_XLINK)), A_href);
    if (!a)
        a = el_attr(e, A_xlink_href);
    return a ? str_trim(a->value) : (Str){0};
}

/**
 * Find an element by a percent-encoded id, first in the shadow tree or fragment of from.
 * @param cx (Cx*)
 * @param from (const Element*)
 * @param id (Str)
 * @return (Element*)
 */
static Element* by_id(Cx* cx, const Element* from, Str id) {
    Buf b = {0};
    if (str_find_ch(id, '%') >= 0) {
        url_percent_decode(id, &b);
        id = buf_str(&b);
    }
    Atom a = id.n ? atom_find(id) : 0;
    buf_free(&b);
    if (!a)
        return NULL;
    if (from && from->n.doc == cx->doc && (from->n.in_shadow || !from->n.in_document)) {
        Node* root = node_root((Node*)from);
        for (Node* n = root; n; n = node_next(n, root))
            if (is_el(n) && ((Element*)n)->id == a)
                return (Element*)n;
        if (!from->n.in_shadow)
            return NULL;
    }
    return doc_by_id(cx->doc, a);
}

/**
 * Return a url up to its #.
 * @param u (Str)
 * @return (Str)
 */
static Str no_fragment(Str u) {
    ptrdiff_t i = str_find_ch(u, '#');
    return i < 0 ? u : str_sub(u, 0, (size_t)i);
}

/**
 * Return the SVG element of this document that a url with a fragment names, or NULL.
 * @param cx (Cx*)
 * @param from (const Element*)
 * @param url (Str)
 * @return (Element*)
 */
Element* sv_ref(Cx* cx, const Element* from, Str url) {
    ptrdiff_t i = str_find_ch(url, '#');
    if (i < 0)
        return NULL;
    Str file = str_sub(url, 0, (size_t)i), id = str_sub(url, (size_t)i + 1, url.n);
    if (file.n && !str_eq(file, no_fragment(cx->doc->url)) &&
        !str_eq(file, no_fragment(cx->doc->base_url)))
        return NULL;
    Element* e = by_id(cx, from, id);
    return e && e->ns == NS_SVG ? e : NULL;
}

/**
 * Read an SVG number after white space and move *pp past it; false when there is none.
 * @param pp (const char**)
 * @param e (const char*)
 * @param out (f32*)
 * @return (bool)
 */
static bool num_raw(const char** pp, const char* e, f32* out) {
    const char* p = *pp;
    while (p < e && ch_ws((u8)*p))
        p++;
    bool neg = p < e && *p == '-';
    if (p < e && (*p == '-' || *p == '+'))
        p++;
    f64 v      = 0;
    int digits = 0, scale = 0;
    for (; p < e && ch_digit((u8)*p); p++, digits++)
        v = v * 10 + (*p - '0');
    if (e - p > 1 && *p == '.' && ch_digit((u8)p[1]))
        for (p++; p < e && ch_digit((u8)*p); p++, digits++)
            if (scale > -300) {
                v = v * 10 + (*p - '0');
                scale--;
            }
    if (!digits)
        return false;
    if (e - p > 1 && (*p | 32) == 'e' &&
        (ch_digit((u8)p[1]) || (p + 2 < e && (p[1] == '-' || p[1] == '+') && ch_digit((u8)p[2])))) {
        const char* q = p + 1;
        bool en       = *q == '-';
        if (*q == '-' || *q == '+')
            q++;
        int x = 0;
        for (; q < e && ch_digit((u8)*q); q++)
            x = MIN(x * 10 + (*q - '0'), 9999);
        scale += en ? -x : x;
        p = q;
    }
    if (scale)
        v = v * pow(10, scale);
    if (!isfinite(v))
        return false;
    *out = (f32)CLAMP(neg ? -v : v, -1e30, 1e30);
    *pp  = p;
    return true;
}

/**
 * Skip white space and at most one comma.
 * @param p (const char**)
 * @param e (const char*)
 * @return (void)
 */
static void comma(const char** p, const char* e) {
    while (*p < e && ch_ws((u8) * *p))
        ++*p;
    if (*p < e && **p == ',') {
        ++*p;
        while (*p < e && ch_ws((u8) * *p))
            ++*p;
    }
}

/**
 * Read a number and the comma after it, moving *p; false when there is none.
 * @param p (const char**)
 * @param e (const char*)
 * @param out (f32*)
 * @return (bool)
 */
bool sv_num(const char** p, const char* e, f32* out) {
    if (!num_raw(p, e, out))
        return false;
    comma(p, e);
    return true;
}

/**
 * Read a list of numbers and return how many; -1 when there is junk or more than max.
 * @param s (Str)
 * @param out (f32*)
 * @param max (int)
 * @return (int)
 */
int sv_nums(Str s, f32* out, int max) {
    const char *p = s.p, *e = s.p + s.n;
    int n = 0;
    f32 v;
    while (sv_num(&p, e, &v)) {
        if (n == max)
            return -1;
        out[n++] = v;
    }
    while (p < e && ch_ws((u8)*p))
        p++;
    return p < e ? -1 : n;
}

/**
 * Return what percentages refer to: viewport width, height, or the diagonal over sqrt(2).
 * @param cx (const Cx*)
 * @param axis (int)
 * @return (f32)
 */
f32 sv_basis(const Cx* cx, int axis) {
    return axis == AX_X   ? cx->vw
           : axis == AX_Y ? cx->vh
                          : sqrtf((cx->vw * cx->vw + cx->vh * cx->vh) / 2);
}

/**
 * Return the x-height of a style's font in px, half the font size when it is not known.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @return (f32)
 */
static f32 ex_of(const Cx* cx, const ComputedStyle* cs) {
    FontDesc d;
    font_desc_of(cs, &d);
    f32 x = cx->fs
                ? font_metrics(fontstack_primary(fontstack_get(cx->fs, &d)), cs->font_size).x_height
                : 0;
    return x > 0 ? x : cs->font_size / 2;
}

/**
 * Read a length, percentage of basis, plain number or calc() sum in px; false on an error.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @param s (Str)
 * @param basis (f32)
 * @param out (f32*)
 * @return (bool)
 */
bool sv_len(const Cx* cx, const ComputedStyle* cs, Str s, f32 basis, f32* out) {
    s = str_trim(s);
    if (s.n > 6 && str_ieq(str_sub(s, 0, 5), S("calc(")) && s.p[s.n - 1] == ')') {
        const char *p = s.p + 5, *e = s.p + s.n - 1;
        f32 sum = 0, sign = 1;
        for (;;) {
            while (p < e && ch_ws((u8)*p))
                p++;
            const char* q = p;
            while (q < e && !ch_ws((u8)*q))
                q++;
            f32 v;
            if (q == p || !sv_len(cx, cs, str_n(p, (size_t)(q - p)), basis, &v))
                return false;
            sum += sign * v;
            p = q;
            while (p < e && ch_ws((u8)*p))
                p++;
            if (p == e) {
                *out = sum;
                return true;
            }
            if ((*p != '+' && *p != '-') || p + 1 >= e || !ch_ws((u8)p[1]))
                return false;
            sign = *p++ == '+' ? 1 : -1;
        }
    }
    const char *p = s.p, *e = s.p + s.n;
    f32 v, k;
    if (!num_raw(&p, e, &v))
        return css_parse_length(s, cs ? cs->font_size : 16, out);
    Str u = str_n(p, (size_t)(e - p));

    static const struct {
        const char* u;
        f32 k;
    } abs[] = {{"px", 1},  {"pt", 4 / 3.f}, {"mm", 96 / 25.4f}, {"cm", 96 / 2.54f},
               {"in", 96}, {"pc", 16},      {"q", 96 / 101.6f}};

    if (!u.n)
        k = 1;
    else if (u.n == 1 && u.p[0] == '%')
        k = basis / 100;
    else if (str_ieq(u, S("em")))
        k = cs ? cs->font_size : 16;
    else if (str_ieq(u, S("ex")))
        k = cs ? ex_of(cx, cs) : 8;
    else {
        k = 0;
        for (size_t i = 0; i < ARRAY_LEN(abs) && !k; i++)
            if (str_ieq(u, str_c(abs[i].u)))
                k = abs[i].k;
        if (!k)
            return css_parse_length(s, cs ? cs->font_size : 16, out);
    }
    *out = v * k;
    return isfinite(*out);
}

/**
 * Return an attribute as a length in px, dflt when it is missing or invalid.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @param e (const Element*)
 * @param name (Atom)
 * @param basis (f32)
 * @param dflt (f32)
 * @return (f32)
 */
f32 sv_attr_len(const Cx* cx, const ComputedStyle* cs, const Element* e, Atom name, f32 basis,
                f32 dflt) {
    const Attr* a = el_attr(e, name);
    f32 v;
    return a && sv_len(cx, cs, a->value, basis, &v) ? v : dflt;
}

/**
 * Return an attribute as a number, dflt when it is missing or invalid.
 * @param e (const Element*)
 * @param name (Atom)
 * @param dflt (f32)
 * @return (f32)
 */
f32 sv_attr_num(const Element* e, Atom name, f32 dflt) {
    const Attr* a = el_attr(e, name);
    f32 v;
    return a && sv_nums(a->value, &v, 1) == 1 ? v : dflt;
}

/**
 * Return a geometry property (x, y, cx, cy, r, rx, ry) in px; NAN for an auto rx or ry.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @param prop (int)
 * @param axis (int)
 * @return (f32)
 */
f32 sv_prop(const Cx* cx, const ComputedStyle* cs, int prop, int axis) {
    Str t = style_text(cs, prop);
    f32 v;
    if (!t.n)
        return prop == PROP_svg_rx || prop == PROP_svg_ry ? NAN : 0;
    return sv_len(cx, cs, t, sv_basis(cx, axis), &v)    ? v
           : prop == PROP_svg_rx || prop == PROP_svg_ry ? NAN
                                                        : 0;
}

/**
 * Return a width or height in px, dflt for auto and other keywords.
 * @param cx (const Cx*)
 * @param l (Len)
 * @param axis (int)
 * @param dflt (f32)
 * @return (f32)
 */
f32 sv_size(const Cx* cx, Len l, int axis, f32 dflt) {
    return l.kind == LEN_PX || len_has_pct(l) ? len_resolve(l, sv_basis(cx, axis)) : dflt;
}

/**
 * Tell whether an attribute, trimmed, is exactly the word v.
 * @param e (const Element*)
 * @param name (Atom)
 * @param v (const char*)
 * @return (bool)
 */
bool sv_keyword(const Element* e, Atom name, const char* v) {
    const Attr* a = el_attr(e, name);
    return a && str_eq(str_trim(a->value), str_c(v));
}

/**
 * Return the matrix that moves by x, y.
 * @param x (f32)
 * @param y (f32)
 * @return (Mat)
 */
Mat mat_translate(f32 x, f32 y) { return (Mat){1, 0, 0, 1, x, y}; }

/**
 * Tell whether a matrix is finite and can be inverted.
 * @param m (Mat)
 * @return (bool)
 */
bool mat_ok(Mat m) {
    Mat i;
    return isfinite(m.e) && isfinite(m.f) && mat_invert(m, &i);
}

/**
 * Parse a transform attribute into one matrix; false, with *out unset, on any error.
 * @param s (Str)
 * @param out (Mat*)
 * @return (bool)
 */
bool sv_transform_attr(Str s, Mat* out) {
    static const char* const names[] = {"matrix", "translate", "scale", "rotate", "skewX", "skewY"};
    const char *p = s.p, *e = s.p + s.n;
    Mat m = MAT_ID;
    for (;;) {
        comma(&p, e);
        if (p >= e) {
            *out = m;
            return true;
        }
        const char* q = p;
        while (p < e && ch_alpha((u8)*p))
            p++;
        Str name = str_n(q, (size_t)(p - q));
        size_t k = 0;
        while (k < 6 && !str_eq(name, str_c(names[k])))
            k++;
        while (p < e && ch_ws((u8)*p))
            p++;
        if (k == 6 || p >= e || *p++ != '(')
            return false;
        f32 v[6];
        int n = 0;
        while (n < 6 && sv_num(&p, e, &v[n]))
            n++;
        while (p < e && ch_ws((u8)*p))
            p++;
        if (!n || p >= e || *p++ != ')')
            return false;
        Mat t = MAT_ID;
        f32 r = v[0] * (f32)M_PI / 180;
        switch (k) {
        case 0:
            if (n != 6)
                return false;
            t = (Mat){v[0], v[1], v[2], v[3], v[4], v[5]};
            break;
        case 1:
            if (n > 2)
                return false;
            t = mat_translate(v[0], n > 1 ? v[1] : 0);
            break;
        case 2:
            if (n > 2)
                return false;
            t.a = v[0];
            t.d = n > 1 ? v[1] : v[0];
            break;
        case 3:
            if (n != 1 && n != 3)
                return false;
            t = (Mat){cosf(r), sinf(r), -sinf(r), cosf(r), 0, 0};
            if (n == 3)
                t = mat_mul(mat_translate(v[1], v[2]), mat_mul(t, mat_translate(-v[1], -v[2])));
            break;
        case 4:
            if (n != 1)
                return false;
            t.c = tanf(r);
            break;
        default:
            if (n != 1)
                return false;
            t.b = tanf(r);
        }
        m = mat_mul(m, t);
    }
}

/**
 * Parse a viewBox; false when it is malformed or negative in size, but it may be empty.
 * @param s (Str)
 * @param out (Rect*)
 * @return (bool)
 */
bool sv_view_box(Str s, Rect* out) {
    f32 v[4];
    if (sv_nums(s, v, 4) != 4 || v[2] < 0 || v[3] < 0)
        return false;
    *out = (Rect){v[0], v[1], v[2], v[3]};
    return true;
}

/**
 * Return the matrix that fits a viewBox into w by h as preserveAspectRatio says.
 * @param vb (Rect)
 * @param par (Str)
 * @param w (f32)
 * @param h (f32)
 * @param slice (bool*)
 * @return (Mat)
 */
Mat sv_fit(Rect vb, Str par, f32 w, f32 h, bool* slice) {
    f32 ax = 0.5f, ay = 0.5f;
    bool none = false, sl = false;
    par = str_trim(par);
    if (str_starts(par, S("none")))
        none = true;
    else if (par.n >= 8 && par.p[0] == 'x' && par.p[4] == 'Y') {
        ax = par.p[2] == 'i' && par.p[3] == 'n' ? 0 : par.p[2] == 'a' ? 1 : 0.5f;
        ay = par.p[6] == 'i' && par.p[7] == 'n' ? 0 : par.p[6] == 'a' ? 1 : 0.5f;
        sl = str_find(par, S("slice")) >= 0;
    }
    if (slice)
        *slice = sl;
    if (!(vb.w > 0) || !(vb.h > 0))
        return MAT_ID;
    f32 sx = w / vb.w, sy = h / vb.h;
    if (none)
        return (Mat){sx, 0, 0, sy, -vb.x * sx, -vb.y * sy};
    f32 k = sl ? MAX(sx, sy) : MIN(sx, sy);
    return (Mat){k, 0, 0, k, (w - vb.w * k) * ax - vb.x * k, (h - vb.h * k) * ay - vb.y * k};
}

typedef struct M4 {
    f64 v[16];
} M4;

/**
 * Return the matrix that applies b first and then a.
 * @param a (M4)
 * @param b (M4)
 * @return (M4)
 */
static M4 m4_mul(M4 a, M4 b) {
    M4 r;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++) {
            f64 s = 0;
            for (int k = 0; k < 4; k++)
                s += a.v[k * 4 + i] * b.v[c * 4 + k];
            r.v[c * 4 + i] = s;
        }
    return r;
}

/**
 * Return the matrix of a transform function; percentages refer to w and h.
 * @param t (const Transform*)
 * @param w (f32)
 * @param h (f32)
 * @return (M4)
 */
static M4 m4_of(const Transform* t, f32 w, f32 h) {
    M4 m          = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    const f64 rad = M_PI / 180;
    switch (t->kind) {
    case TF_TRANSLATE:
        m.v[12] = len_resolve(t->lx, w);
        m.v[13] = len_resolve(t->ly, h);
        m.v[14] = t->v[0];
        break;
    case TF_SCALE:
        m.v[0]  = t->v[0];
        m.v[5]  = t->v[1];
        m.v[10] = t->v[2];
        break;
    case TF_ROTATE:
        m.v[0] = m.v[5] = cos(t->v[0] * rad);
        m.v[1]          = sin(t->v[0] * rad);
        m.v[4]          = -m.v[1];
        break;
    case TF_SKEW:
        m.v[4] = tan(t->v[0] * rad);
        m.v[1] = tan(t->v[1] * rad);
        break;
    case TF_MATRIX:
        m.v[0]  = t->v[0];
        m.v[1]  = t->v[1];
        m.v[4]  = t->v[2];
        m.v[5]  = t->v[3];
        m.v[12] = t->v[4];
        m.v[13] = t->v[5];
        break;
    case TF_MATRIX3D:
        for (int i = 0; i < 16; i++)
            m.v[i] = t->v[i];
        break;
    case TF_PERSPECTIVE:
        if (t->v[0] > 0)
            m.v[11] = -1 / t->v[0];
        break;
    case TF_ROTATE3D: {
        f64 x = t->v[0], y = t->v[1], z = t->v[2], l = sqrt(x * x + y * y + z * z);
        if (!(l > 0))
            break;
        x /= l;
        y /= l;
        z /= l;
        f64 c = cos(t->v[3] * rad), s = sin(t->v[3] * rad), k = 1 - c;
        f64 r[9] = {x * x * k + c,     y * x * k + z * s, z * x * k - y * s,
                    x * y * k - z * s, y * y * k + c,     z * y * k + x * s,
                    x * z * k + y * s, y * z * k - x * s, z * z * k + c};
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                m.v[i * 4 + j] = r[i * 3 + j];
        break;
    }
    }
    return m;
}

/**
 * Tell whether a style has any transform, individual or offset-path ones included.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool sv_has_transform(const ComputedStyle* cs) {
    return cs->motion || cs->ntransform || cs->indiv_transform[0] || cs->indiv_transform[1] ||
           cs->indiv_transform[2];
}

/**
 * Return the transform of e as a 2D matrix, perspective flattened; all 0 behind the eye.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (Mat)
 */
Mat sv_css_transform(Cx* cx, Element* e, const ComputedStyle* cs) {
    if (!sv_has_transform(cs))
        return MAT_ID;
    Rect box = {0, 0, cx->vw, cx->vh};
    if (cs->transform_box)
        box = sv_ref_box(cx, e, cs, cs->transform_box == 2 || cs->transform_box == 4 ? 7 : 4);
    f32 ox = box.x + len_resolve(cs->torigin_x, box.w),
        oy = box.y + len_resolve(cs->torigin_y, box.h);
    M4 m   = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, ox, oy, 0, 1}};
    for (int i = 0; i < 3; i++)
        if (cs->indiv_transform[i])
            m = m4_mul(m, m4_of(cs->indiv_transform[i], box.w, box.h));
    Mat go;
    const f32 square[BOX_CORNERS] = {0};
    if (cs->motion &&
        motion_transform(e, cs, (Rect){-box.x, -box.y, cx->vw, cx->vh}, square, square, box.w,
                         box.h, (Point){ox - box.x, oy - box.y}, &go)) {
        if (cs->motion->path.kind == CLIP_PATH) {
            go.e -= box.x;
            go.f -= box.y;
        }
        m = m4_mul(m, (M4){{go.a, go.b, 0, 0, go.c, go.d, 0, 0, 0, 0, 1, 0, go.e, go.f, 0, 1}});
    }
    for (int i = 0; i < cs->ntransform; i++)
        m = m4_mul(m, m4_of(&cs->transform[i], box.w, box.h));
    Element* up              = e->n.parent && is_el(e->n.parent) ? (Element*)e->n.parent : NULL;
    const ComputedStyle* pcs = up && up->ns == NS_SVG ? up->style : NULL;
    if (pcs && pcs->perspective.kind == LEN_PX) {
        Rect b = up->tag == T_svg ? (Rect){0, 0, cx->vw, cx->vh} : sv_ref_box(cx, up, pcs, 4);
        f64 x = b.x + len_resolve(pcs->persp_x, b.w), y = b.y + len_resolve(pcs->persp_y, b.h);
        M4 to   = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, 0, 1}},
           from = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, 0, 1}};
        M4 view = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -1 / MAX(pcs->perspective.v, 1), 0, 0, 0, 1}};
        m       = m4_mul(m4_mul(to, view), m4_mul(from, m));
    }
    f64 w = m.v[15];
    if (!(w > 1e-6))
        return (Mat){0};
    Mat r = {(f32)(m.v[0] / w), (f32)(m.v[1] / w),  (f32)(m.v[4] / w),
             (f32)(m.v[5] / w), (f32)(m.v[12] / w), (f32)(m.v[13] / w)};
    return mat_mul(r, mat_translate(-ox, -oy));
}

/**
 * Tell whether an element is a <path> or one of the basic shapes.
 * @param e (const Element*)
 * @return (bool)
 */
bool sv_is_shape(const Element* e) {
    switch (e->tag) {
    case T_path:
    case T_rect:
    case T_circle:
    case T_ellipse:
    case T_line:
    case T_polyline:
    case T_polygon:
        return e->ns == NS_SVG;
    default:
        return false;
    }
}

/**
 * Append the path of the d property; false when it is not set. *ok: something was appended.
 * @param cs (const ComputedStyle*)
 * @param out (Path*)
 * @param ok (bool*)
 * @return (bool)
 */
static bool path_prop(const ComputedStyle* cs, Path* out, bool* ok) {
    Str t       = style_text(cs, PROP_svg_d);
    ptrdiff_t a = str_find_ch(t, '"');
    if (!t.n || a < 0)
        return false;
    size_t b = t.n;
    while (b > (size_t)a + 1 && t.p[b - 1] != '"')
        b--;
    path_svg(out, str_sub(t, (size_t)a + 1, b - 1));
    *ok = out->verbs.n > 0;
    return true;
}

/**
 * Append the outline of a shape in user space; false when e is none or draws nothing.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param out (Path*)
 * @return (bool)
 */
bool sv_shape(const Cx* cx, const Element* e, const ComputedStyle* cs, Path* out) {
    if (e->ns != NS_SVG)
        return false;
    switch (e->tag) {
    case T_path: {
        bool ok = false;
        if (path_prop(cs, out, &ok))
            return ok;
        const Attr* d = el_attr(e, A_d);
        if (!d)
            return false;
        path_svg(out, d->value);
        return out->verbs.n > 0;
    }
    case T_rect: {
        Rect r = {sv_prop(cx, cs, PROP_svg_x, AX_X), sv_prop(cx, cs, PROP_svg_y, AX_Y),
                  sv_size(cx, cs->width, AX_X, 0), sv_size(cx, cs->height, AX_Y, 0)};
        if (rect_empty(r))
            return false;
        f32 rx = sv_prop(cx, cs, PROP_svg_rx, AX_X), ry = sv_prop(cx, cs, PROP_svg_ry, AX_Y);
        if (isnan(rx) || rx < 0)
            rx = ry;
        if (isnan(ry) || ry < 0)
            ry = rx;
        rx = rx > 0 ? MIN(rx, r.w / 2) : 0;
        ry = ry > 0 ? MIN(ry, r.h / 2) : 0;
        if (rx > 0 && ry > 0)
            path_rrect(out, r, (f32[8]){rx, ry, rx, ry, rx, ry, rx, ry});
        else
            path_rect(out, r);
        return true;
    }
    case T_circle:
    case T_ellipse: {
        f32 x = sv_prop(cx, cs, PROP_svg_cx, AX_X), y = sv_prop(cx, cs, PROP_svg_cy, AX_Y), rx, ry;
        if (e->tag == T_circle)
            rx = ry = sv_prop(cx, cs, PROP_svg_r, AX_D);
        else {
            rx = sv_prop(cx, cs, PROP_svg_rx, AX_X);
            ry = sv_prop(cx, cs, PROP_svg_ry, AX_Y);
            if (isnan(rx))
                rx = ry;
            if (isnan(ry))
                ry = rx;
        }
        if (!(rx > 0) || !(ry > 0))
            return false;
        path_move(out, x + rx, y);
        path_arc(out, x, y, rx, ry, 0, 0, 2 * (f32)M_PI, false);
        path_close(out);
        return true;
    }
    case T_line:
        path_move(out, sv_attr_len(cx, cs, e, A_x1, cx->vw, 0),
                  sv_attr_len(cx, cs, e, A_y1, cx->vh, 0));
        path_line(out, sv_attr_len(cx, cs, e, A_x2, cx->vw, 0),
                  sv_attr_len(cx, cs, e, A_y2, cx->vh, 0));
        return true;
    case T_polyline:
    case T_polygon: {
        Str s         = el_get(e, A_points);
        const char *p = s.p, *end = s.p + s.n;
        f32 x, y;
        for (bool first = true; sv_num(&p, end, &x) && sv_num(&p, end, &y); first = false)
            if (first)
                path_move(out, x, y);
            else
                path_line(out, x, y);
        if (!out->verbs.n)
            return false;
        if (e->tag == T_polygon)
            path_close(out);
        return true;
    }
    default:
        return false;
    }
}

/**
 * Tell whether the stroke width is in screen pixels (vector-effect: non-scaling-stroke).
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool sv_non_scaling(const ComputedStyle* cs) {
    return str_eq(style_text(cs, PROP_vector_effect), S("non-scaling-stroke"));
}

/**
 * Get stroke width, joins and dashes in user units, dashes in the arena; false: no stroke.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param s (Stroke*)
 * @return (bool)
 */
bool sv_stroke_of(const Cx* cx, const Element* e, const ComputedStyle* cs, const Path* p,
                  Stroke* s) {
    f32 diag = sv_basis(cx, AX_D);
    *s       = (Stroke){.width = len_resolve(cs->stroke_width, diag),
                        .miter = MAX(cs->stroke_miter, 1),
                        .cap   = cs->stroke_cap,
                        .join  = cs->stroke_join};
    if (!(s->width > 0) || !isfinite(s->width))
        return false;
    if (!cs->nstroke_dash)
        return true;
    f32 k = 1, sum = 0;
    const Attr* pl = e ? el_attr(e, sv_n.pathLength) : NULL;
    if (pl && p) {
        f32 want = sv_attr_num(e, sv_n.pathLength, -1), have = path_length(p);
        if (want >= 0)
            k = want > 0 ? have / want : 0;
    }
    int n  = cs->nstroke_dash;
    f32* d = arena_array(&cx->sh->a, f32, n);
    for (int i = 0; i < n; i++) {
        d[i] = len_resolve(cs->stroke_dash[i], diag) * k;
        if (!(d[i] >= 0))
            return true;
        sum += d[i];
    }
    if (!(sum > 0) || !isfinite(sum))
        return true;
    s->dash     = d;
    s->ndash    = n;
    s->dash_off = len_resolve(cs->stroke_dashoff, diag) * k;
    return true;
}

/**
 * Return by how much a matrix magnifies lengths on average, never 0.
 * @param m (Mat)
 * @return (f32)
 */
static f32 mat_scale_of(Mat m) { return sqrtf(MAX(fabsf(m.a * m.d - m.b * m.c), 1e-12f)); }

/**
 * Append the outline of the stroke of p in user space; nothing when there is no stroke.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param out (Path*)
 * @return (void)
 */
void sv_stroke_outline(const Cx* cx, const Element* e, const ComputedStyle* cs, const Path* p,
                       Path* out) {
    Stroke s;
    if (!sv_stroke_of(cx, e, cs, p, &s))
        return;
    Mat inv;
    f32 scale = mat_scale_of(mat_mul(cx->base, cx->m));
    if (!sv_non_scaling(cs) || !mat_invert(cx->m, &inv)) {
        path_stroke(p, &s, scale, out);
        return;
    }
    Path t = {0}, o = {0};
    path_append(&t, p, cx->m);
    path_stroke(&t, &s, mat_scale_of(cx->base), &o);
    path_append(out, &o, inv);
    path_free(&t);
    path_free(&o);
}

/**
 * Tell whether a list of languages names English, which is the language of the interface.
 * @param list (Str)
 * @return (bool)
 */
static bool lang_matches(Str list) {
    size_t i = 0;
    while (i < list.n) {
        size_t j = i;
        while (j < list.n && list.p[j] != ',')
            j++;
        Str t = str_trim(str_sub(list, i, j));
        if (str_ieq(t, S("en")) || (t.n > 3 && str_ieq(str_sub(t, 0, 3), S("en-"))))
            return true;
        i = j + 1;
    }
    return false;
}

/**
 * Tell whether systemLanguage and requiredExtensions let an element take part.
 * @param e (const Element*)
 * @return (bool)
 */
bool sv_conditions(const Element* e) {
    if (!e->attrs.n)
        return true;
    const Attr *l = el_attr(e, sv_n.systemLanguage), *x = el_attr(e, sv_n.requiredExtensions);
    if (l && !lang_matches(l->value))
        return false;
    if (!x)
        return true;
    Str s = str_trim(x->value);
    return str_eq(s, ns_uri(NS_HTML)) || str_eq(s, ns_uri(NS_MATHML));
}

/**
 * Tell whether an element can be painted as a child at all.
 * @param e (const Element*)
 * @return (bool)
 */
bool sv_rendered(const Element* e) {
    if (e->ns != NS_SVG)
        return false;
    switch (e->tag) {
    case T_g:
    case T_a:
    case T_svg:
    case T_use:
    case T_text:
    case T_image:
    case T_foreignObject:
        return true;
    default:
        return sv_is_shape(e) || e->tag == sv_n.switch_;
    }
}

/**
 * Return the child of a <switch> to show, the first whose conditions hold, or NULL.
 * @param e (Element*)
 * @return (Element*)
 */
Element* sv_switch_pick(Element* e) {
    for (Element* k = el_first_child(&e->n); k; k = el_next_sibling(k))
        if (sv_rendered(k) && sv_conditions(k))
            return k;
    return NULL;
}

/**
 * Get the viewport that an <svg> or <symbol> opens, sized by use if given; false when empty.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param use (const Element*)
 * @param ucs (const ComputedStyle*)
 * @param f (Frame*)
 * @return (bool)
 */
bool sv_viewport(const Cx* cx, const Element* e, const ComputedStyle* cs, const Element* use,
                 const ComputedStyle* ucs, Frame* f) {
    f32 w, h, x = 0, y = 0;
    if (e->tag == T_symbol) {
        x = sv_attr_len(cx, cs, e, A_x, cx->vw, 0);
        y = sv_attr_len(cx, cs, e, A_y, cx->vh, 0);
        w = sv_attr_len(cx, cs, e, A_width, cx->vw, cx->vw);
        h = sv_attr_len(cx, cs, e, A_height, cx->vh, cx->vh);
    } else {
        x = sv_prop(cx, cs, PROP_svg_x, AX_X);
        y = sv_prop(cx, cs, PROP_svg_y, AX_Y);
        w = sv_size(cx, cs->width, AX_X, cx->vw);
        h = sv_size(cx, cs->height, AX_Y, cx->vh);
    }
    if (use) {
        w = sv_attr_len(cx, ucs, use, A_width, cx->vw, sv_size(cx, ucs->width, AX_X, w));
        h = sv_attr_len(cx, ucs, use, A_height, cx->vh, sv_size(cx, ucs->height, AX_Y, h));
    }
    if (!(w > 0) || !(h > 0))
        return false;
    Rect vb;
    f->m       = mat_translate(x, y);
    f->vw      = w;
    f->vh      = h;
    f->clip    = (Rect){0, 0, w, h};
    f->clipped = cs->overflow_x != OVF_VISIBLE && cs->overflow_x != OVF_AUTO;
    if (sv_view_box(el_get(e, A_viewBox), &vb)) {
        if (rect_empty(vb))
            return false;
        Mat t = sv_fit(vb, el_get(e, A_preserveAspectRatio), w, h, NULL), inv;
        if (!mat_invert(t, &inv))
            return false;
        f->m    = mat_mul(f->m, t);
        f->vw   = vb.w;
        f->vh   = vb.h;
        f->clip = mat_rect(inv, f->clip);
    }
    return true;
}

/**
 * Find what a <use> shows and set up in, slot, style and offset for it; NULL when nothing.
 * @param cx (Cx*)
 * @param use (Element*)
 * @param cs (const ComputedStyle*)
 * @param in (Cx*)
 * @param slot (Active*)
 * @param tcs (const ComputedStyle**)
 * @param m (Mat*)
 * @return (Element*)
 */
Element* sv_use_target(Cx* cx, Element* use, const ComputedStyle* cs, Cx* in, Active* slot,
                       const ComputedStyle** tcs, Mat* m) {
    Str href = sv_href(use);
    if (!href.n)
        return NULL;
    *in            = *cx;
    Element* t     = NULL;
    ptrdiff_t hash = str_find_ch(href, '#');
    if (hash == 0)
        t = by_id(cx, use, str_sub(href, 1, href.n));
    else {
        Str abs = url_resolve(&cx->sh->a, cx->doc->base_url, href);
        if (!abs.n)
            return NULL;
        t = sv_ref(cx, use, abs);
        if (!t && cx->env->hooks && cx->env->hooks->external && cx->se == cx->env->se) {
            SvgDoc* d = cx->env->hooks->external(cx->env->hooks->ud, no_fragment(abs));
            if (!d)
                return NULL;
            in->se  = d->se;
            in->fs  = d->fs;
            in->doc = d->d;
            t       = hash < 0 ? d->root : by_id(in, NULL, str_sub(href, (size_t)hash + 1, href.n));
        }
    }
    if (!t || t->ns != NS_SVG || sv_active(cx, t) ||
        (t->n.doc == use->n.doc && node_contains(&t->n, &use->n)))
        return NULL;
    if (t->tag != T_symbol && !sv_rendered(t))
        return NULL;
    in->inst = in->counted = true;
    *slot                  = (Active){t, cx->active};
    in->active             = slot;
    in->depth++;
    *tcs = sv_style(in, t, cs);
    *m   = mat_translate(sv_prop(cx, cs, PROP_svg_x, AX_X), sv_prop(cx, cs, PROP_svg_y, AX_Y));
    return in->depth < SV_MAX_DEPTH && *tcs && (*tcs)->display != DISP_NONE ? t : NULL;
}

/**
 * Grow *a to contain r; a negative width of *a means that it is not set yet.
 * @param a (Rect*)
 * @param r (Rect)
 * @return (void)
 */
void rect_join(Rect* a, Rect r) {
    if (r.w < 0 || !isfinite(r.x + r.w) || !isfinite(r.y + r.h))
        return;
    if (a->w < 0) {
        *a = r;
        return;
    }
    f32 x1 = MAX(a->x + a->w, r.x + r.w), y1 = MAX(a->y + a->h, r.y + r.h);
    a->x = MIN(a->x, r.x);
    a->y = MIN(a->y, r.y);
    a->w = x1 - a->x;
    a->h = y1 - a->y;
}

typedef struct MarkBox {
    Mat m;
    Rect* acc;
    int parts;
} MarkBox;

/**
 * Add the bounds of one marker, at the place f, to the box being collected.
 * @param ud (void*)
 * @param cx (Cx*)
 * @param mk (Element*)
 * @param mcs (const ComputedStyle*)
 * @param f (const Frame*)
 * @return (void)
 */
static void marker_bounds(void* ud, Cx* cx, Element* mk, const ComputedStyle* mcs, const Frame* f) {
    MarkBox* b = ud;
    Rect r     = {0, 0, -1, -1};
    Mat m      = mat_mul(b->m, f->m);
    if (f->clipped)
        rect_join(&r, mat_rect(m, f->clip));
    else
        for (Element* k = el_first_child(&mk->n); k; k = el_next_sibling(k)) {
            const ComputedStyle* kcs = sv_rendered(k) ? sv_style(cx, k, mcs) : NULL;
            if (kcs && kcs->display != DISP_NONE)
                sv_bounds(cx, k, kcs, b->parts, mat_mul(m, sv_css_transform(cx, k, kcs)), &r);
        }
    rect_join(b->acc, r);
}

/**
 * Add the bounds of a child with its transform to acc; false when the budget is used up.
 * @param cx (Cx*)
 * @param k (Element*)
 * @param parent (const ComputedStyle*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (bool)
 */
static bool child_bounds(Cx* cx, Element* k, const ComputedStyle* parent, int parts, Mat m,
                         Rect* acc) {
    if (!sv_rendered(k) || !sv_conditions(k))
        return true;
    const ComputedStyle* cs = sv_style(cx, k, parent);
    if (!cs || cs->display == DISP_NONE)
        return true;
    Mat t = sv_css_transform(cx, k, cs);
    Cx in = *cx;
    in.m  = mat_mul(cx->m, t);
    in.depth++;
    return in.depth < SV_MAX_DEPTH && sv_bounds(&in, k, cs, parts, mat_mul(m, t), acc);
}

/**
 * Add the bounds of e cut to its clip-path; false when the budget is used up.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (bool)
 */
static bool clipped_bounds(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Mat m,
                           Rect* acc) {
    Rect own             = {0, 0, -1, -1}, c;
    ComputedStyle plain  = *cs;
    plain.clip_path.kind = CLIP_NONE;
    if (!sv_bounds(cx, e, &plain, parts, m, &own))
        return false;
    Rect box    = sv_ref_box(cx, e, cs, cs->clip_path.kind == CLIP_URL ? 4 : cs->clip_path.box);
    Path p      = {0};
    Element* cl = cs->clip_path.kind == CLIP_URL ? sv_ref(cx, e, cs->clip_path.str) : NULL;
    bool eo, have = cl ? cl->tag == T_clipPath && sv_clip_simple(cx, cl, box, &p, &eo)
                       : clip_shape_path(&cs->clip_path, box, &p);
    if (have) {
        Path q = {0};
        path_append(&q, &p, m);
        c = path_bounds(&q);
        path_free(&q);
        own = own.w < 0 ? own : rect_intersect(own, c);
    }
    path_free(&p);
    rect_join(acc, own);
    return true;
}

/**
 * Add the bounds of a shape, of its stroke and of its markers as far as parts asks for them.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (void)
 */
static void shape_bounds(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Mat m, Rect* acc) {
    Path p = {0}, q = {0};
    if (sv_shape(cx, e, cs, &p)) {
        path_append(&q, &p, m);
        rect_join(acc, path_bounds(&q));
        if (parts & SVG_BOX_STROKE && cs->stroke_kind &&
            !(parts & SV_BOX_FIXED && sv_non_scaling(cs))) {
            Path o = {0};
            sv_stroke_outline(cx, e, cs, &p, &o);
            q.verbs.n = q.pts.n = 0;
            path_append(&q, &o, m);
            if (q.verbs.n)
                rect_join(acc, path_bounds(&q));
            path_free(&o);
        }
        if (parts & SVG_BOX_MARKERS && sv_has_markers(e, cs))
            sv_markers(cx, e, cs, &p, marker_bounds, &(MarkBox){m, acc, parts});
    }
    path_free(&p);
    path_free(&q);
}

/**
 * Add the bounds of what a <use> shows; false when the budget is used up.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (bool)
 */
static bool use_bounds(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Mat m, Rect* acc) {
    Cx in;
    Active slot;
    const ComputedStyle* tcs;
    Mat t;
    Element* x = sv_use_target(cx, e, cs, &in, &slot, &tcs, &t);
    if (!x)
        return true;
    t    = mat_mul(t, sv_css_transform(&in, x, tcs));
    in.m = mat_mul(cx->m, t);
    m    = mat_mul(m, t);
    if (x->tag != T_svg && x->tag != T_symbol)
        return sv_bounds(&in, x, tcs, parts, m, acc);
    Frame f;
    if (!sv_viewport(&in, x, tcs, e, cs, &f))
        return true;
    in.vw = f.vw;
    in.vh = f.vh;
    in.m  = mat_mul(in.m, f.m);
    for (Element* k = el_first_child(&x->n); k; k = el_next_sibling(k))
        if (!child_bounds(&in, k, tcs, parts, mat_mul(m, f.m), acc))
            return false;
    return true;
}

/**
 * Add the bounds of e without its own transform, mapped by m; false when the budget is used up.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (bool)
 */
bool sv_bounds(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Mat m, Rect* acc) {
    if (!sv_spend(cx))
        return false;
    if (parts & SVG_BOX_CLIPPED && cs->clip_path.kind != CLIP_NONE)
        return clipped_bounds(cx, e, cs, parts, m, acc);
    if (sv_is_shape(e)) {
        shape_bounds(cx, e, cs, parts, m, acc);
        return true;
    }
    switch (e->tag) {
    case T_g:
    case T_a:
        for (Element* k = el_first_child(&e->n); k; k = el_next_sibling(k))
            if (!child_bounds(cx, k, cs, parts, m, acc))
                return false;
        return true;
    case T_svg:
    case T_symbol: {
        Frame f;
        if (!sv_viewport(cx, e, cs, NULL, NULL, &f))
            return true;
        Cx in = *cx;
        in.vw = f.vw;
        in.vh = f.vh;
        in.m  = mat_mul(cx->m, f.m);
        for (Element* k = el_first_child(&e->n); k; k = el_next_sibling(k))
            if (!child_bounds(&in, k, cs, parts, mat_mul(m, f.m), acc))
                return false;
        return true;
    }
    case T_use:
        return use_bounds(cx, e, cs, parts, m, acc);
    case T_text:
        sv_text_bounds(cx, sv_text(cx, e, cs), parts, m, acc);
        return true;
    case T_image:
    case T_foreignObject: {
        Rect r;
        if (sv_image_rect(cx, e, cs, &r))
            rect_join(acc, mat_rect(m, r));
        return true;
    }
    default:
        if (e->tag == sv_n.switch_) {
            Element* k = sv_switch_pick(e);
            return !k || child_bounds(cx, k, cs, parts, m, acc);
        }
        return true;
    }
}

/**
 * Get the bounds of e in its user space; false, and an empty box, when it has none.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param parts (int)
 * @param out (Rect*)
 * @return (bool)
 */
bool sv_bbox(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Rect* out) {
    Rect r = {0, 0, -1, -1};
    sv_bounds(cx, e, cs, parts, MAT_ID, &r);
    *out = r.w < 0 ? (Rect){0, 0, 0, 0} : r;
    return r.w >= 0;
}

/**
 * Return the address in a computed url("..."), absolute unless it is a mere #id.
 * @param cx (Cx*)
 * @param t (Str)
 * @return (Str)
 */
Str sv_css_url(Cx* cx, Str t) {
    if (!str_starts(t, S("url(")))
        return (Str){0};
    size_t a = 4, b = t.n;
    while (b > a && t.p[b - 1] != ')')
        b--;
    if (b <= a)
        return (Str){0};
    Str u = str_trim(str_sub(t, a, b - 1));
    if (u.n > 1 && (u.p[0] == '"' || u.p[0] == '\''))
        u = str_sub(u, 1, u.n - 1);
    return u.n && u.p[0] != '#' ? url_resolve(&cx->sh->a, cx->doc->base_url, u) : u;
}

/**
 * Return the matrix from objectBoundingBox units to user space.
 * @param b (Rect)
 * @return (Mat)
 */
Mat sv_bbox_mat(Rect b) { return (Mat){b.w, 0, 0, b.h, b.x, b.y}; }
