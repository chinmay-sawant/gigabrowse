#include "internal.h"

/**
 * Tell whether c is white space in PDF.
 * @param c (int)
 * @return (bool)
 */
static bool is_space(int c) {
    return c == 0 || c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

/**
 * Tell whether c ends a name, number or keyword.
 * @param c (int)
 * @return (bool)
 */
static bool is_delim(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' ||
           c == '}' || c == '/' || c == '%';
}

/**
 * Skip white space and comments.
 * @param l (Lexer*)
 * @return (void)
 */
static void skip_space(Lexer* l) {
    while (l->p < l->end) {
        if (*l->p == '%')
            while (l->p < l->end && *l->p != '\n' && *l->p != '\r')
                l->p++;
        else if (is_space(*l->p))
            l->p++;
        else
            break;
    }
}

/**
 * Return the bytes up to the next space or delimiter.
 * @param l (Lexer*)
 * @return (Str)
 */
static Str regular(Lexer* l) {
    const u8* from = l->p;
    while (l->p < l->end && !is_space(*l->p) && !is_delim(*l->p))
        l->p++;
    return str_n((const char*)from, (size_t)(l->p - from));
}

/**
 * Make a name, word or string of borrowed bytes.
 * @param kind (ObjKind)
 * @param s (Str)
 * @return (Obj)
 */
static Obj text_obj(ObjKind kind, Str s) {
    return (Obj){.kind = (u8)kind, .n = (u32)MIN(s.n, UINT32_MAX), .s = s.p};
}

/**
 * Read a name after its slash, with #xx taken apart.
 * @param l (Lexer*)
 * @return (Obj)
 */
static Obj lex_name(Lexer* l) {
    Str s = regular(l);
    if (str_find_ch(s, '#') < 0)
        return text_obj(PO_NAME, s);
    char* o  = arena_alloc(l->mem, s.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '#' && i + 2 < s.n + 0 && ch_hex(s.p[i + 1]) >= 0 &&
            ch_hex(s.p[i + 2]) >= 0) {
            o[n++] = (char)(ch_hex(s.p[i + 1]) << 4 | ch_hex(s.p[i + 2]));
            i += 2;
        } else
            o[n++] = s.p[i];
    }
    return text_obj(PO_NAME, str_n(o, n));
}

/**
 * Append the character that a backslash in a string stands for.
 * @param l (Lexer*)
 * @param b (Buf*)
 * @return (void)
 */
static void string_escape(Lexer* l, Buf* b) {
    static const char from[] = "nrtbf", to[] = "\n\r\t\b\f";
    if (l->p >= l->end)
        return;
    int c         = *l->p++;
    const char* k = c ? strchr(from, c) : NULL;
    if (k)
        buf_putc(b, to[k - from]);
    else if (c >= '0' && c <= '7') {
        int v = c - '0';
        for (int i = 0; i < 2 && l->p < l->end && *l->p >= '0' && *l->p <= '7'; i++)
            v = v * 8 + *l->p++ - '0';
        buf_putc(b, (char)v);
    } else if (c == '\r') {
        if (l->p < l->end && *l->p == '\n')
            l->p++;
    } else if (c != '\n')
        buf_putc(b, (char)c);
}

/**
 * Read a string in parentheses, after the first of them.
 * @param l (Lexer*)
 * @param b (Buf*)
 * @return (void)
 */
static void lex_literal(Lexer* l, Buf* b) {
    for (int depth = 1; l->p < l->end;) {
        int c = *l->p++;
        if (c == '\\') {
            string_escape(l, b);
            continue;
        }
        if (c == '(')
            depth++;
        else if (c == ')' && !--depth)
            return;
        else if (c == '\r') {
            if (l->p < l->end && *l->p == '\n')
                l->p++;
            c = '\n';
        }
        buf_putc(b, (char)c);
    }
}

/**
 * Read a hexadecimal string after its bracket.
 * @param l (Lexer*)
 * @param b (Buf*)
 * @return (void)
 */
static void lex_hex(Lexer* l, Buf* b) {
    int high = -1;
    while (l->p < l->end) {
        int c = *l->p++, h = ch_hex(c);
        if (c == '>')
            break;
        if (h < 0)
            continue;
        if (high < 0)
            high = h;
        else {
            buf_putc(b, (char)(high << 4 | h));
            high = -1;
        }
    }
    if (high >= 0)
        buf_putc(b, (char)(high << 4));
}

/**
 * Read a string and decrypt it when the document is encrypted.
 * @param l (Lexer*)
 * @param hex (bool)
 * @return (Obj)
 */
static Obj lex_string(Lexer* l, bool hex) {
    Buf b = {0};
    if (hex)
        lex_hex(l, &b);
    else
        lex_literal(l, &b);
    if (l->d && crypt_ready(l->d)) {
        Buf clear = {0};
        crypt_string(l->d, l->num, l->gen, buf_str(&b), &clear);
        buf_free(&b);
        b = clear;
    }
    Obj o = text_obj(PO_STRING, arena_str(l->mem, buf_str(&b)));
    buf_free(&b);
    return o;
}

/**
 * Read a number the lenient way: "--5", "1.2.3" and "4-3" are in real files. False: not one.
 * @param s (Str)
 * @param o (Obj*)
 * @return (bool)
 */
static bool to_number(Str s, Obj* o) {
    size_t i = 0;
    bool neg = false, real = false, any = false;
    for (; i < s.n && (s.p[i] == '+' || s.p[i] == '-'); i++)
        neg |= s.p[i] == '-';
    f64 v = 0, place = 1;
    for (; i < s.n; i++) {
        int c = s.p[i];
        if (ch_digit(c)) {
            any = true;
            if (real)
                v += (c - '0') * (place /= 10);
            else
                v = v * 10 + (c - '0');
        } else if (c == '.' && !real)
            real = true;
        else if (any && (c == '-' || c == '.'))
            break;
        else
            return false;
    }
    if (!any && !real)
        return false;
    v  = neg ? -v : v;
    *o = real || fabs(v) > 9e15 ? (Obj){.kind = PO_REAL, .r = v}
                                : (Obj){.kind = PO_INT, .i = (i64)v};
    return true;
}

/**
 * Read one token; brackets, braces and operators come as PO_WORD.
 * @param l (Lexer*)
 * @return (Obj)
 */
Obj lex(Lexer* l) {
    skip_space(l);
    if (l->p >= l->end)
        return (Obj){.kind = PO_END};
    const u8* at = l->p;
    int c        = *l->p;
    if (is_delim(c)) {
        l->p++;
        bool twice = l->p < l->end && *l->p == c;
        switch (c) {
        case '/':
            return lex_name(l);
        case '(':
            return lex_string(l, false);
        case '<':
            if (!twice)
                return lex_string(l, true);
            break;
        case '>':
            break;
        default:
            twice = false;
        }
        l->p += twice;
        return text_obj(PO_WORD, str_n((const char*)at, twice ? 2 : 1));
    }
    Str s = regular(l);
    Obj o;
    if ((ch_digit(c) || c == '-' || c == '+' || c == '.') && to_number(s, &o))
        return o;
    if (str_eq(s, S("true")) || str_eq(s, S("false")))
        return (Obj){.kind = PO_BOOL, .b = s.n == 4};
    return str_eq(s, S("null")) ? (Obj){0} : text_obj(PO_WORD, s);
}

/**
 * Read the rest of "12 0 R" after its first number; without one nothing is consumed.
 * @param l (Lexer*)
 * @param o (Obj*)
 * @return (bool)
 */
static bool parse_ref(Lexer* l, Obj* o) {
    Lexer save = *l;
    if (o->i < 0 || o->i >= MAX_OBJECTS)
        return false;
    skip_space(l);
    if (l->p < l->end && ch_digit(*l->p)) {
        Obj gen = lex(l);
        skip_space(l);
        if (gen.kind == PO_INT && l->p < l->end && *l->p == 'R' &&
            (l->p + 1 == l->end || is_space(l->p[1]) || is_delim(l->p[1]))) {
            l->p++;
            *o = (Obj){.kind = PO_REF, .n = (u32)o->i, .gen = (u16)gen.i};
            return true;
        }
    }
    *l = save;
    return false;
}

static Obj parse_at(Lexer* l, bool refs, int depth);

/**
 * Read the items up to the closing bracket; a keyword that has no place there ends it too.
 * @param l (Lexer*)
 * @param refs (bool)
 * @param depth (int)
 * @param dict (bool)
 * @return (Obj)
 */
static Obj parse_items(Lexer* l, bool refs, int depth, bool dict) {
    VEC(Obj) v = {0};
    for (;;) {
        const u8* at = l->p;
        Obj o        = parse_at(l, refs, depth + 1);
        if (o.kind == PO_END || obj_is(o, dict ? ">>" : "]"))
            break;
        if (o.kind == PO_WORD) {
            if (obj_is(o, "endobj") || obj_is(o, "stream") || obj_is(o, "endstream")) {
                l->p = at;
                break;
            }
            continue;
        }
        if (dict && !(v.n & 1) && o.kind != PO_NAME)
            continue;
        if (v.n < MAX_OBJECTS)
            vec_push(&v, o);
    }
    if (dict)
        v.n &= ~(size_t)1;
    Obj out = {.kind = dict ? PO_DICT : PO_ARRAY, .n = (u32)(dict ? v.n / 2 : v.n)};
    out.v   = arena_array(l->mem, Obj, v.n + 1);
    if (v.n)
        memcpy(out.v, v.p, v.n * sizeof *v.p);
    vec_free(&v);
    return out;
}

/**
 * Read one object at a depth of nesting; too deep ones become null.
 * @param l (Lexer*)
 * @param refs (bool)
 * @param depth (int)
 * @return (Obj)
 */
static Obj parse_at(Lexer* l, bool refs, int depth) {
    Obj o = lex(l);
    if (o.kind == PO_INT && refs)
        parse_ref(l, &o);
    if (o.kind != PO_WORD || depth > MAX_NEST || l->mem->total > MAX_MEMORY)
        return o;
    if (obj_is(o, "["))
        return parse_items(l, refs, depth, false);
    if (obj_is(o, "<<"))
        return parse_items(l, refs, depth, true);
    return o;
}

/**
 * Read one object; refs: "1 0 R" is a reference. Words and PO_END come through as they are.
 * @param l (Lexer*)
 * @param refs (bool)
 * @return (Obj)
 */
Obj parse(Lexer* l, bool refs) { return parse_at(l, refs, 0); }

/**
 * Tell whether o is a name or word of this spelling.
 * @param o (Obj)
 * @param name (const char*)
 * @return (bool)
 */
bool obj_is(Obj o, const char* name) {
    return (o.kind == PO_NAME || o.kind == PO_WORD) && str_eq(str_n(o.s, o.n), str_c(name));
}

/**
 * Borrow the bytes of a name, string or word; empty for others.
 * @param o (Obj)
 * @return (Str)
 */
Str obj_str(Obj o) {
    return o.kind == PO_NAME || o.kind == PO_STRING || o.kind == PO_WORD ? str_n(o.s, o.n)
                                                                         : (Str){0};
}

/**
 * Look up a key of a dictionary or stream without following references; null when absent.
 * @param dict (Obj)
 * @param key (const char*)
 * @return (Obj)
 */
Obj obj_raw(Obj dict, const char* key) {
    if (dict.kind == PO_STREAM)
        dict = *dict.st->dict;
    if (dict.kind != PO_DICT)
        return (Obj){0};
    Str k = str_c(key);
    for (u32 i = dict.n; i-- > 0;)
        if (str_eq(obj_str(dict.v[2 * (size_t)i]), k))
            return dict.v[2 * (size_t)i + 1];
    return (Obj){0};
}

/**
 * Return the value of a number that is finite, else another.
 * @param o (Obj)
 * @param other (f64)
 * @return (f64)
 */
f64 obj_num(Obj o, f64 other) {
    f64 v = o.kind == PO_INT ? (f64)o.i : o.kind == PO_REAL ? o.r : other;
    return isfinite(v) ? CLAMP(v, -1e15, 1e15) : other;
}

/**
 * Return the value of a number as an int, clamped, else another.
 * @param o (Obj)
 * @param other (int)
 * @return (int)
 */
int obj_int(Obj o, int other) { return (int)CLAMP(obj_num(o, other), INT32_MIN, INT32_MAX); }

/**
 * Make a name of a string that stays.
 * @param z (const char*)
 * @return (Obj)
 */
Obj obj_name(const char* z) { return text_obj(PO_NAME, str_c(z)); }
