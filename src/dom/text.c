#include "dom_int.h"

/**
 * Tell whether s ends in a WTF-8 encoded lone high surrogate.
 * @param s (Str)
 * @return (bool)
 */
static bool lone_high_at_end(Str s) {
    return s.n >= 3 && (u8)s.p[s.n - 3] == 0xED && ((u8)s.p[s.n - 2] & 0xF0) == 0xA0;
}

/**
 * Tell whether s starts with a WTF-8 encoded lone low surrogate.
 * @param s (Str)
 * @return (bool)
 */
static bool lone_low_at_start(Str s) {
    return s.n >= 3 && (u8)s.p[0] == 0xED && ((u8)s.p[1] & 0xF0) == 0xB0;
}

/**
 * Append s and join a surrogate pair that is split across the seam.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void wtf8_append(Buf* b, Str s) {
    if (lone_low_at_start(s) && lone_high_at_end(buf_str(b))) {
        const char *h = b->p + b->n - 3, *l = s.p;
        u32 hi = utf8_next(&h, b->p + b->n), lo = utf8_next(&l, s.p + s.n);
        b->n -= 3;
        buf_put_cp(b, 0x10000 + ((hi & 0x3FF) << 10) + (lo & 0x3FF));
        s = str_sub(s, 3, s.n);
    }
    buf_puts(b, s);
}

/**
 * Units = bytes - continuation bytes + 4-byte leads.
 * @param s (Str)
 * @return (size_t)
 */
static size_t len16_of(Str s) {
    size_t n = 0;
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        n += ((c & 0xC0) != 0x80) + (c >= 0xF0);
    }
    return n;
}

/**
 * Return the length in UTF-16 units, cached except for processing instructions.
 * @param t (const Text*)
 * @return (size_t)
 */
size_t text_len16(const Text* t) {
    if (t->n.type == NODE_PI)
        return len16_of(buf_str(&t->data));
    TextX* x = (TextX*)(uintptr_t)t;
    if (x->bytes != t->data.n) {
        x->len16 = len16_of(buf_str(&t->data));
        x->bytes = t->data.n;
    }
    return x->len16;
}

/**
 * Byte position of a UTF-16 offset. *split: the offset falls inside a surrogate pair, and the
 * position is that of the 4-byte character.
 * @param t (const Text*)
 * @param off (size_t)
 * @param split (bool*)
 * @return (size_t)
 */
static size_t byte_pos(const Text* t, size_t off, bool* split) {
    *split = false;
    if (text_len16(t) == t->data.n)
        return off;
    const u8* p = (const u8*)t->data.p;
    size_t i    = 0;
    while (off && i < t->data.n) {
        u8 c = p[i];
        if (c >= 0xF0 && off == 1) {
            *split = true;
            return i;
        }
        off -= (c & 0xC0) == 0x80 ? 0 : c >= 0xF0 ? 2 : 1;
        do
            i++;
        while (i < t->data.n && (p[i] & 0xC0) == 0x80);
    }
    return i;
}

/**
 * One half of the 4-byte character at s[0]. Returns its length in bytes.
 * @param b (Buf*)
 * @param s (Str)
 * @param high (bool)
 * @return (size_t)
 */
static size_t put_half(Buf* b, Str s, bool high) {
    const char* p = s.p;
    u32 c         = (utf8_next(&p, s.p + s.n) - 0x10000) & 0xFFFFF;
    buf_put_cp(b, high ? 0xD800 | c >> 10 : 0xDC00 | (c & 0x3FF));
    return (size_t)(p - s.p);
}

/**
 * Mark a text node for layout and bump the document version.
 * @param t (Text*)
 * @return (void)
 */
static void text_dirty(Text* t) {
    dom_mark(&t->n, MARK_TREE | MARK_LAYOUT);
    t->n.doc->version++;
}

/**
 * DOM "replace data" with UTF-16 offsets, clamped; may split and join surrogate pairs.
 * @param t (Text*)
 * @param off (size_t)
 * @param count (size_t)
 * @param with (Str)
 * @return (void)
 */
void text_replace(Text* t, size_t off, size_t count, Str with) {
    size_t len = text_len16(t);
    if (off > len)
        off = len;
    if (count > len - off)
        count = len - off;
    size_t added = utf8_to_utf16_len(with);
    size_t old_n = t->data.n;
    if (t->n.type == NODE_PI)
        pi_renamed(&t->n);
    if (off == len && !(lone_low_at_start(with) && lone_high_at_end(buf_str(&t->data)))) {
        buf_puts(&t->data, with);
        if (t->n.type != NODE_PI) {
            ((TextX*)t)->len16 = len + added;
            ((TextX*)t)->bytes = t->data.n;
        }
        text_dirty(t);
        DOM_NOTIFY(t->n.doc, text_changed, t, (u32)off, 0, (u32)added, str_n(t->data.p, old_n));
        return;
    }
    bool sa, sb;
    size_t a = byte_pos(t, off, &sa), b = byte_pos(t, off + count, &sb);
    Buf old = t->data, out = {0};
    buf_reserve(&out, a + with.n + (old.n - b) + 8);
    buf_put(&out, old.p, a);
    if (sa)
        put_half(&out, str_n(old.p + a, old.n - a), true);
    wtf8_append(&out, with);
    if (sb) {
        Buf half = {0};
        b += put_half(&half, str_n(old.p + b, old.n - b), false);
        wtf8_append(&out, buf_str(&half));
        buf_free(&half);
    }
    wtf8_append(&out, str_n(old.p + b, old.n - b));
    t->data = out;
    if (t->n.type != NODE_PI) {
        ((TextX*)t)->len16 = len - count + added;
        ((TextX*)t)->bytes = out.n;
    }
    text_dirty(t);
    DOM_NOTIFY(t->n.doc, text_changed, t, (u32)off, (u32)count, (u32)added, buf_str(&old));
    buf_free(&old);
}

/**
 * Replace all data of t.
 * @param t (Text*)
 * @param s (Str)
 * @return (void)
 */
void text_set(Text* t, Str s) { text_replace(t, 0, SIZE_MAX, s); }

/**
 * Move the data from UTF-16 offset off into a new next sibling and return that node.
 * @param t (Text*)
 * @param off (size_t)
 * @return (Node*)
 */
Node* text_split(Text* t, size_t off) {
    size_t len = text_len16(t);
    if (off > len)
        off = len;
    bool split;
    size_t b = byte_pos(t, off, &split);
    Buf tail = {0};
    if (split)
        b += put_half(&tail, str_n(t->data.p + b, t->data.n - b), false);
    buf_put(&tail, t->data.p + b, t->data.n - b);
    Node* n = t->n.type == NODE_CDATA ? cdata_new(t->n.doc, buf_str(&tail))
                                      : text_new(t->n.doc, buf_str(&tail));
    buf_free(&tail);
    if (t->n.parent) {
        node_insert(t->n.parent, n, t->n.next);
        DOM_NOTIFY(t->n.doc, text_moved, t, (u32)off, (Text*)n, 0);
    }
    text_replace(t, off, SIZE_MAX, (Str){"", 0});
    return n;
}

/**
 * Tell whether c is an XML NameStartChar.
 * @param c (u32)
 * @return (bool)
 */
static bool name_start(u32 c) {
    static const u32 r[][2] = {
        {':', ':'},       {'A', 'Z'},       {'_', '_'},       {'a', 'z'},
        {0xC0, 0xD6},     {0xD8, 0xF6},     {0xF8, 0x2FF},    {0x370, 0x37D},
        {0x37F, 0x1FFF},  {0x200C, 0x200D}, {0x2070, 0x218F}, {0x2C00, 0x2FEF},
        {0x3001, 0xD7FF}, {0xF900, 0xFDCF}, {0xFDF0, 0xFFFD}, {0x10000, 0xEFFFF}};
    for (size_t i = 0; i < ARRAY_LEN(r); i++)
        if (c >= r[i][0] && c <= r[i][1])
            return true;
    return false;
}

/**
 * Tell whether c is an XML NameChar.
 * @param c (u32)
 * @return (bool)
 */
static bool name_char(u32 c) {
    return name_start(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7 ||
           (c >= 0x300 && c <= 0x36F) || c == 0x203F || c == 0x2040;
}

/**
 * Tell whether c is an XML 1.0 Char.
 * @param c (u32)
 * @return (bool)
 */
static bool xml_char(u32 c) {
    return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c <= 0xD7FF) ||
           (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF);
}

/**
 * Return the first position in [p, e) that is not XML white space, or e.
 * @param p (const char*)
 * @param e (const char*)
 * @return (const char*)
 */
static const char* skip_ws(const char* p, const char* e) {
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    return p;
}

/**
 * p is after '&'. Returns NULL unless it is a character reference or a predefined entity.
 * @param p (const char*)
 * @param e (const char*)
 * @param out (Buf*)
 * @return (const char*)
 */
static const char* pseudo_ref(const char* p, const char* e, Buf* out) {
    const char* semi = memchr(p, ';', (size_t)(e - p));
    if (!semi)
        return NULL;
    Str r = str_n(p, (size_t)(semi - p));

    static const struct {
        const char* n;
        char c;
    } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};

    for (size_t i = 0; i < ARRAY_LEN(named); i++)
        if (str_eq(r, str_c(named[i].n))) {
            buf_putc(out, named[i].c);
            return semi + 1;
        }
    if (r.n < 2 || r.p[0] != '#')
        return NULL;
    bool hex = r.p[1] == 'x';
    u32 v    = 0;
    size_t i = hex ? 2 : 1;
    if (i == r.n)
        return NULL;
    for (; i < r.n; i++) {
        int d = hex ? ch_hex(r.p[i]) : ch_digit(r.p[i]) ? r.p[i] - '0' : -1;
        if (d < 0)
            return NULL;
        v = v * (hex ? 16 : 10) + (u32)d;
        if (v > 0x10FFFF)
            return NULL;
    }
    if (!xml_char(v))
        return NULL;
    buf_put_cp(out, v);
    return semi + 1;
}

/**
 * Call each for every pseudo-attribute; false when malformed, then ignore what each got.
 * @param pi (const ProcInst*)
 * @param each (void (*)(void* ud, Str name, Str value))
 * @param ud (void*)
 * @return (bool)
 */
bool pi_attrs(const ProcInst* pi, void (*each)(void* ud, Str name, Str value), void* ud) {
    const char *p = pi->t.data.p, *e = p + pi->t.data.n;
    VEC(Str) seen = {0};
    Buf val       = {0};
    bool ok       = true;
    if (p)
        p = skip_ws(p, e);
    while (p && p < e) {
        ok                = false;
        const char *start = p, *q = p;
        u32 c = utf8_next(&q, e);
        if (!name_start(c))
            break;
        do
            p = q;
        while (q < e && name_char(c = utf8_next(&q, e)));
        Str name = str_n(start, (size_t)(p - start));
        bool dup = false;
        for (size_t i = 0; i < seen.n && !dup; i++)
            dup = str_eq(seen.p[i], name);
        if (dup || seen.n > 256)
            break;
        vec_push(&seen, name);
        p = skip_ws(p, e);
        if (p == e || *p++ != '=')
            break;
        p = skip_ws(p, e);
        if (p == e || (*p != '"' && *p != '\''))
            break;
        char quote = *p++;
        val.n      = 0;
        while (p && p < e && *p != quote && *p != '<') {
            if (*p == '&')
                p = pseudo_ref(p + 1, e, &val);
            else
                buf_putc(&val, *p++);
        }
        if (!p || p == e || *p != quote)
            break;
        p++;
        each(ud, name, val.n ? buf_str(&val) : S(""));
        q = skip_ws(p, e);
        if (q < e && q == p)
            break;
        p  = q;
        ok = true;
    }
    vec_free(&seen);
    buf_free(&val);
    return ok;
}

typedef struct PiFind {
    Str want;
    Buf* out;
    bool found;
} PiFind;

/**
 * Copy the value into the output when the name is the wanted one (callback of pi_attrs).
 * @param ud (void*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
static void pi_find(void* ud, Str name, Str value) {
    PiFind* f = ud;
    if (str_eq(name, f->want)) {
        f->found  = true;
        f->out->n = 0;
        buf_puts(f->out, value);
    }
}

/**
 * Write the value of one pseudo-attribute to out; false when absent or data is malformed.
 * @param pi (const ProcInst*)
 * @param want (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool pi_attr(const ProcInst* pi, Str want, Buf* out) {
    PiFind f = {want, out, false};
    return pi_attrs(pi, pi_find, &f) && f.found;
}

/**
 * Tell whether name is an XML name and value has only XML characters.
 * @param name (Str)
 * @param value (Str)
 * @return (bool)
 */
bool pi_attr_valid(Str name, Str value) {
    const char *p = name.p, *e = p + name.n;
    if (!name.n || !name_start(utf8_next(&p, e)))
        return false;
    while (p < e)
        if (!name_char(utf8_next(&p, e)))
            return false;
    for (p = value.p, e = p + value.n; p < e;)
        if (!xml_char(utf8_next(&p, e)))
            return false;
    return true;
}
