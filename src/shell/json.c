#include "import.h"

#define DEPTH_MAX 200
#define VALUES_MAX 4000000

typedef struct Reader {
    Arena* a;
    const char *p, *end;
    Buf text;
    int values, most;
} Reader;

/**
 * Skip white space.
 * @param r (Reader*)
 * @return (void)
 */
static void skip_space(Reader* r) {
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
        r->p++;
}

/**
 * Take a character if it is the next one after white space.
 * @param r (Reader*)
 * @param c (char)
 * @return (bool)
 */
static bool take(Reader* r, char c) {
    skip_space(r);
    if (r->p >= r->end || *r->p != c)
        return false;
    r->p++;
    return true;
}

/**
 * Read four hexadecimal digits; -1 when they are not there.
 * @param r (Reader*)
 * @return (i32)
 */
static i32 hex4(Reader* r) {
    i32 v = 0;
    if (r->end - r->p < 4)
        return -1;
    for (int i = 0; i < 4; i++) {
        int d = ch_hex(*r->p++);
        if (d < 0)
            return -1;
        v = v << 4 | d;
    }
    return v;
}

/**
 * Read what follows a backslash in a string.
 * @param r (Reader*)
 * @return (bool)
 */
static bool escape(Reader* r) {
    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
    if (r->p >= r->end)
        return false;
    char c = *r->p++;
    if (c != 'u') {
        const char* at = c ? strchr(from, c) : NULL;
        if (at)
            buf_putc(&r->text, to[at - from]);
        return at != NULL;
    }
    i32 u = hex4(r);
    if (u < 0)
        return false;
    if (u >= 0xD800 && u < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' && r->p[1] == 'u') {
        const char* back = r->p;
        r->p += 2;
        i32 low = hex4(r);
        if (low >= 0xDC00 && low < 0xE000)
            u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
        else
            r->p = back;
    }
    buf_put_cp(&r->text, (u32)u);
    return true;
}

/**
 * Read a string from its opening quote on.
 * @param r (Reader*)
 * @param out (Str*) copied to the arena
 * @return (bool)
 */
static bool string(Reader* r, Str* out) {
    if (!take(r, '"'))
        return false;
    r->text.n = 0;
    while (r->p < r->end && *r->p != '"') {
        if ((u8)*r->p < 0x20)
            return false;
        if (*r->p != '\\')
            buf_putc(&r->text, *r->p++);
        else {
            r->p++;
            if (!escape(r))
                return false;
        }
    }
    if (r->p >= r->end)
        return false;
    r->p++;
    *out = arena_str(r->a, buf_str(&r->text));
    return true;
}

/**
 * Read a number, true, false or null.
 * @param r (Reader*)
 * @param v (Json*)
 * @return (bool)
 */
static bool scalar(Reader* r, Json* v) {
    const char* start = r->p;
    while (r->p < r->end && (ch_alpha(*r->p) || ch_digit(*r->p) || strchr("+-.", *r->p)) && *r->p)
        r->p++;
    Str word = str_n(start, (size_t)(r->p - start));
    char z[48];
    if (!word.n || word.n >= sizeof z)
        return false;
    memcpy(z, word.p, word.n);
    z[word.n] = 0;
    if (str_eq(word, S("null")))
        return true;
    if (str_eq(word, S("true")) || str_eq(word, S("false"))) {
        v->type   = JSON_BOOL;
        v->number = z[0] == 't';
        return true;
    }
    char* end = z;
    v->type   = JSON_NUMBER;
    v->number = z[0] == '-' || ch_digit(z[0]) ? strtod(z, &end) : 0;
    return end == z + word.n;
}

static Json* value(Reader* r, int depth);

/**
 * Read the elements of an array or the members of an object, up to the closing bracket.
 * @param r (Reader*)
 * @param v (Json*) type is set
 * @param depth (int)
 * @return (bool)
 */
static bool children(Reader* r, Json* v, int depth) {
    char close  = v->type == JSON_OBJECT ? '}' : ']';
    Json** last = &v->child;
    if (take(r, close))
        return true;
    do {
        Str key = {0};
        if (v->type == JSON_OBJECT && (!string(r, &key) || !take(r, ':')))
            return false;
        Json* c = value(r, depth + 1);
        if (!c)
            return false;
        c->key = key;
        *last  = c;
        last   = &c->next;
    } while (take(r, ','));
    return take(r, close);
}

/**
 * Read a value; NULL when there is none, when it is nested too deeply, or after too many.
 * @param r (Reader*)
 * @param depth (int)
 * @return (Json*)
 */
static Json* value(Reader* r, int depth) {
    skip_space(r);
    if (r->p >= r->end || depth > DEPTH_MAX || ++r->values > r->most)
        return NULL;
    Json* v          = arena_new(r->a, Json);
    const char* from = r->p;
    bool ok;
    if (*r->p == '"') {
        v->type = JSON_STRING;
        ok      = string(r, &v->text);
    } else if (*r->p == '{' || *r->p == '[') {
        v->type = *r->p++ == '{' ? JSON_OBJECT : JSON_ARRAY;
        ok      = children(r, v, depth);
    } else
        ok = scalar(r, v);
    v->raw = str_n(from, (size_t)(r->p - from));
    return ok ? v : NULL;
}

/**
 * Parse a JSON text into a tree that lives in an arena; NULL when it is not valid.
 * @param a (Arena*)
 * @param text (Str)
 * @return (const Json*)
 */
const Json* json_parse(Arena* a, Str text) { return json_parse_most(a, text, VALUES_MAX); }

/**
 * Parse a JSON text as json_parse does, but give up on one that has more than a number of values.
 * @param a (Arena*)
 * @param text (Str)
 * @param values (int)
 * @return (const Json*)
 */
const Json* json_parse_most(Arena* a, Str text, int values) {
    if (str_starts(text, S("\xEF\xBB\xBF")))
        text = str_sub(text, 3, text.n);
    Reader r = {.a = a, .p = text.p, .end = text.p + text.n, .most = values};
    Json* v  = value(&r, 0);
    skip_space(&r);
    buf_free(&r.text);
    return r.p == r.end ? v : NULL;
}

/**
 * Return a member of an object, or NULL.
 * @param o (const Json*) may be NULL
 * @param key (const char*)
 * @return (const Json*)
 */
const Json* json_get(const Json* o, const char* key) {
    if (!o || o->type != JSON_OBJECT)
        return NULL;
    const Json* c = o->child;
    while (c && !str_eq(c->key, str_c(key)))
        c = c->next;
    return c;
}

/**
 * Return a member of an object that is a string, or an empty string.
 * @param o (const Json*) may be NULL
 * @param key (const char*)
 * @return (Str)
 */
Str json_text(const Json* o, const char* key) {
    const Json* v = json_get(o, key);
    return v && v->type == JSON_STRING ? v->text : S("");
}

/**
 * Tell whether a member of an object is true.
 * @param o (const Json*) may be NULL
 * @param key (const char*)
 * @return (bool)
 */
bool json_true(const Json* o, const char* key) {
    const Json* v = json_get(o, key);
    return v && v->type == JSON_BOOL && v->number != 0;
}

/**
 * Return a member of an object that is a number.
 * @param o (const Json*) may be NULL
 * @param key (const char*)
 * @param other (f64) when there is none
 * @return (f64)
 */
f64 json_num(const Json* o, const char* key, f64 other) {
    const Json* v = json_get(o, key);
    return v && v->type == JSON_NUMBER ? v->number : other;
}

/**
 * Append a string as JSON writes it; what is no valid UTF-8 is replaced.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
void json_quote(Buf* out, Str s) {
    buf_reserve(out, s.n + 2);
    buf_putc(out, '"');
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u8 c = (u8)*p;
        if (c == '"' || c == '\\') {
            buf_putc(out, '\\');
            buf_putc(out, *p++);
        } else if (c >= 0x20 && c < 0x7f)
            buf_putc(out, *p++);
        else {
            u32 cp = utf8_next(&p, end);
            if (cp < 0x20 || (cp >= 0xD800 && cp < 0xE000) || cp == 0x2028 || cp == 0x2029)
                buf_printf(out, "\\u%04x", cp);
            else
                buf_put_cp(out, cp);
        }
    }
    buf_putc(out, '"');
}
