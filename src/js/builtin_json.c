#include "builtin.h"

#define TICK(cx) (UNLIKELY(--(cx)->rt->budget < 0) && !jerr_interrupt(cx))
#define INLINE static inline __attribute__((always_inline))

typedef struct Level {
    u32 base, matched;
    bool obj, plain;
} Level;

typedef struct Parse {
    JSContext* cx;
    JSString* src;
    const u8* l;
    const u16* w;
    u32 i, n;
    JList st, lv;
    VEC(Level) up;
    bool rec;
    JList rs;
    JSValue last;
} Parse;

enum {
    E_TOKEN,
    E_COLON,
    E_PROP_OR_BRACE,
    E_PROP,
    E_COMMA_OBJ,
    E_COMMA_ARR,
    E_CONTROL,
    E_ESCAPE,
    E_UNICODE,
    E_STRING,
    E_EXPONENT,
    E_MINUS,
    E_FRACTION,
    E_AFTER,
    E_NUMBER
};

static const char* const messages[] = {
    [E_COLON]         = "Expected ':' after property name",
    [E_PROP_OR_BRACE] = "Expected property name or '}'",
    [E_PROP]          = "Expected double-quoted property name",
    [E_COMMA_OBJ]     = "Expected ',' or '}' after property value",
    [E_COMMA_ARR]     = "Expected ',' or ']' after array element",
    [E_CONTROL]       = "Bad control character in string literal",
    [E_ESCAPE]        = "Bad escaped character",
    [E_UNICODE]       = "Bad Unicode escape",
    [E_STRING]        = "Unterminated string",
    [E_EXPONENT]      = "Exponent part is missing a number",
    [E_MINUS]         = "No number after minus sign",
    [E_FRACTION]      = "Unterminated fractional number",
    [E_AFTER]         = "Unexpected non-whitespace character after JSON",
    [E_NUMBER]        = "Unexpected number",
};

/**
 * Return code unit i of the source, whatever its width.
 * @param p (const Parse*)
 * @param i (u32)
 * @return (u32)
 */
static u32 unit(const Parse* p, u32 i) { return p->w ? p->w[i] : p->l[i]; }

/**
 * Throw the SyntaxError E_* for position `at`; always returns JS_EXCEPTION.
 * @param p (Parse*)
 * @param at (u32)
 * @param e (int)
 * @return (JSValue)
 */
static JSValue fail(Parse* p, u32 at, int e) {
    JSContext* cx = p->cx;
    if (e == E_TOKEN && at >= p->n)
        return js_throw_error(cx, JS_SYNTAX_ERROR, "Unexpected end of JSON input");
    if (e == E_TOKEN && ch_digit((int)unit(p, at)))
        e = E_NUMBER;
    if (e != E_TOKEN) {
        const char* in = e == E_AFTER ? "" : " in JSON";
        u32 line = 1, col = 1;
        for (u32 i = 0; i < at && i < p->n; i++) {
            u32 u = unit(p, i);
            if (u == '\n' || (u == '\r' && !(i + 1 < p->n && unit(p, i + 1) == '\n'))) {
                line++;
                col = 1;
            } else
                col++;
        }
        return js_throw_error(cx, JS_SYNTAX_ERROR, "%s%s at position %u (line %u column %u)",
                              messages[e], in, at, line, col);
    }
    Buf b                              = {0};
    static const char* const special[] = {"NaN", "Infinity", "undefined", "[object Object]"};
    jstr_to_buf(cx->rt, p->src, &b);
    for (size_t i = 0; i < ARRAY_LEN(special); i++)
        if (b.n < 16 && str_eq(buf_str(&b), str_c(special[i])))
            goto done;
    b.n = 0;
    buf_puts(&b, S("Unexpected token '"));
    jstr_to_buf(cx->rt, as_str(jstr_sub(cx, p->src, at, at + 1)), &b);
    buf_puts(&b, S("', "));
    u32 from = at < 10 || p->n < 21 ? 0 : at - 10,
        to   = p->n < 21 || at + 10 >= p->n ? p->n : at + 10;
    if (from)
        buf_puts(&b, S("..."));
    buf_putc(&b, '"');
    jstr_to_buf(cx->rt, as_str(jstr_sub(cx, p->src, from, to)), &b);
    buf_putc(&b, '"');
    if (to < p->n)
        buf_puts(&b, S("..."));
    js_throw_error(cx, JS_SYNTAX_ERROR, STR_FMT " is not valid JSON", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
done:
    js_throw_error(cx, JS_SYNTAX_ERROR, "\"" STR_FMT "\" is not valid JSON", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
}

#define AT(k) (wide ? (u32)p->w[k] : (u32)p->l[k])

/**
 * Skip JSON white space.
 * @param p (Parse*)
 * @param wide (const bool)
 * @return (void)
 */
INLINE void skip_ws(Parse* p, const bool wide) {
    while (p->i < p->n) {
        u32 u = AT(p->i);
        if (u > ' ' || !(u == ' ' || u == '\n' || u == '\r' || u == '\t'))
            break;
        p->i++;
    }
}

/**
 * Parse the rest of a string that has escapes; its text begins at `from`.
 * @param p (Parse*)
 * @param from (u32)
 * @return (JSValue)
 */
static JSValue string_escaped(Parse* p, u32 from) {
    StrBuild b = {0};
    sb_put_range(p->cx->rt, &b, p->src, from, p->i);
    for (;;) {
        if (p->i >= p->n) {
            sb_free(&b);
            return fail(p, p->i, E_STRING);
        }
        u32 u = unit(p, p->i);
        if (u == '"')
            break;
        if (u < 32) {
            sb_free(&b);
            return fail(p, p->i, E_CONTROL);
        }
        p->i++;
        if (u != '\\') {
            sb_put(&b, u);
            continue;
        }
        if (p->i >= p->n) {
            sb_free(&b);
            return fail(p, p->i, E_STRING);
        }
        u             = unit(p, p->i);
        const char* t = u && u < 128 ? strchr("b\bf\fn\nr\rt\t\"\"\\\\//", (int)u) : NULL;
        if (t && u > 32) {
            sb_put(&b, (u8)t[1]);
            p->i++;
            continue;
        }
        if (u != 'u') {
            sb_free(&b);
            return fail(p, p->i, E_ESCAPE);
        }
        u32 v = 0;
        for (int k = 1; k <= 4; k++) {
            u32 h = p->i + (u32)k < p->n ? unit(p, p->i + (u32)k) : 0;
            int d = h < 128 ? ch_hex((int)h) : -1;
            if (d < 0) {
                sb_free(&b);
                u32 e = p->i + (u32)k;
                return fail(p, MIN(e, p->n), e >= p->n ? E_STRING : E_UNICODE);
            }
            v = v << 4 | (u32)d;
        }
        sb_put(&b, v);
        p->i += 5;
    }
    p->i++;
    return sb_done(p->cx, &b);
}

/**
 * Parse a string whose opening quote was read; clears *plain when the text had escapes.
 * @param p (Parse*)
 * @param wide (const bool)
 * @param key (bool)
 * @param plain (bool*)
 * @return (JSValue)
 */
INLINE JSValue string(Parse* p, const bool wide, bool key, bool* plain) {
    u32 a = p->i, i = a, n = p->n, or = 0;
    for (; i < n; i++) {
        u32 u = AT(i);
        if (u == '"' || u == '\\' || u < 32)
            break;
        or |= u;
    }
    p->i = i;
    if (i < n && AT(i) == '"') {
        JSRuntime* rt = p->cx->rt;
        p->i++;
        if (wide)
            return vcell(jstr_utf16(rt, p->w + a, i - a));
        if (key && or < 128)
            return atom_utf8(rt, (Str){(const char*)p->l + a, i - a});
        return vcell(jstr_latin1(rt, p->l + a, i - a));
    }
    if (plain)
        *plain = false;
    return string_escaped(p, a);
}

/**
 * Convert the number in source range a to b that the fast path cannot do exactly.
 * @param p (Parse*)
 * @param a (u32)
 * @param b (u32)
 * @return (JSValue)
 */
static JSValue number_slow(Parse* p, u32 a, u32 b) {
    char small[64], *t = b - a <= sizeof small ? small : xmalloc(b - a);
    size_t used;
    for (u32 i = a; i < b; i++)
        t[i - a] = (char)unit(p, i);
    f64 d = num_parse(t, b - a, false, &used);
    if (t != small)
        free(t);
    return js_number(d);
}

/**
 * Parse a number, exactly and without a copy up to 15 digits.
 * @param p (Parse*)
 * @param wide (const bool)
 * @return (JSValue)
 */
INLINE JSValue number(Parse* p, const bool wide) {
    static const f64 pow10[] = {1,   1e1, 1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
    u32 a = p->i, i = a, n = p->n, digits = 0, frac = 0;
    u64 m = 0;
#define DIGIT(k) ((k) < n && AT(k) - '0' <= 9)
    bool neg = AT(i) == '-', exp = false;
    if (neg) {
        i++;
        if (!DIGIT(i))
            return fail(p, i, E_MINUS);
    }
    if (AT(i) == '0') {
        i++;
        if (DIGIT(i))
            return fail(p, i, E_NUMBER);
    } else
        for (; DIGIT(i); i++, digits++)
            m = m * 10 + (AT(i) - '0');
    if (i < n && AT(i) == '.') {
        i++;
        if (!DIGIT(i))
            return fail(p, i, E_FRACTION);
        for (; DIGIT(i); i++, frac++)
            m = m * 10 + (AT(i) - '0');
    }
    if (i < n && (AT(i) | 32) == 'e') {
        exp = true;
        i++;
        if (i < n && (AT(i) == '+' || AT(i) == '-'))
            i++;
        if (!DIGIT(i))
            return fail(p, i, E_EXPONENT);
        while (DIGIT(i))
            i++;
    }
#undef DIGIT
    p->i = i;
    if (exp || digits + frac > 15)
        return number_slow(p, a, i);
    if (!frac)
        return neg ? js_number(-(f64)m) : jv_i64((i64)m);
    f64 d = (f64)m / pow10[frac];
    return js_number(neg ? -d : d);
}

/**
 * Shape of the last object finished at this depth, or NULL.
 * @param p (Parse*)
 * @param depth (u32)
 * @return (Shape*)
 */
static Shape* seen_shape(Parse* p, u32 depth) {
    return depth < p->lv.n && p->lv.a->v[depth] ? (Shape*)vptr(p->lv.a->v[depth]) : NULL;
}

/**
 * Build the object from the keys and values on the stack above the level's base.
 * @param p (Parse*)
 * @param l (const Level*)
 * @param depth (u32)
 * @return (JSValue)
 */
static JSValue finish_object(Parse* p, const Level* l, u32 depth) {
    JSContext* cx     = p->cx;
    JSRuntime* rt     = cx->rt;
    u32 n             = (p->st.n - l->base) / 2;
    Shape* sh         = seen_shape(p, depth);
    const JSValue* kv = n ? p->st.a->v + l->base : NULL;
    if (sh && l->matched == n && sh->n == n && n && n <= 32) {
        JSObject* o = jo_alloc(cx, C_OBJECT, sizeof(JSObject) + n * 8, sh, n, sizeof(JSObject));
        for (u32 i = 0; i < n; i++)
            o->slots[i] = kv[2 * i + 1];
        return vcell(o);
    }
    JSObject* o = jo_new_plain(cx, MAX(n, 1u));
    for (u32 i = 0; i < n; i++) {
        PropKey k = kv[2 * i];
        JSValue v = kv[2 * i + 1];
        u32 a;
        if (key_is_index(k)) {
            PropDesc d;
            if (jo_get_own(cx, o, k, &d))
                jo_create_data(cx, o, k, v);
            else
                jo_add(cx, o, k, v, PA_WEC);
            continue;
        }
        i32 s = jshape_find(o->shape, k, &a);
        if (s >= 0)
            o->slots[s] = v;
        else
            jo_add(cx, o, k, v, PA_WEC);
    }
    if (l->plain && o->shape->n == n && n <= 32 && !(o->shape->h.flags & SHAPE_DICT)) {
        while (p->lv.n <= depth)
            jlist_push_rt(rt, &p->lv, JS_EMPTY);
        p->lv.a->v[depth] = vcell(o->shape);
    }
    return vcell(o);
}

/**
 * Build the array from the values on the stack above the level's base.
 * @param p (Parse*)
 * @param l (const Level*)
 * @return (JSValue)
 */
static JSValue finish_array(Parse* p, const Level* l) {
    u32 n = p->st.n - l->base;
    return js_array(p->cx, n ? p->st.a->v + l->base : (JSValue[1]){0}, n);
}

/**
 * Build the parse record of a finished array or object for the reviver.
 * @param p (Parse*)
 * @param l (const Level*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue record_container(Parse* p, const Level* l, JSValue v) {
    JSRuntime* rt = p->cx->rt;
    u32 n         = p->rs.n - l->base;
    ValArray* r   = valarray_new(rt, l->obj ? 2 : n + 1);
    r->v[0]       = v;
    if (!l->obj) {
        if (n)
            memcpy(r->v + 1, p->rs.a->v + l->base, (size_t)n * 8);
        return vcell(r);
    }
    HashTab* t = hash_new(rt);
    for (u32 i = 0; i < n; i += 2)
        t = hash_set(rt, t, p->st.a->v[l->base + i], p->rs.a->v[l->base + i + 1]);
    r->v[1] = vcell(t);
    return vcell(r);
}

/**
 * Push a value, and its record when the caller wants records.
 * @param p (Parse*)
 * @param v (JSValue)
 * @param rec (JSValue)
 * @return (void)
 */
static void push(Parse* p, JSValue v, JSValue rec) {
    ValArray* a = p->st.a;
    if (LIKELY(a && p->st.n < a->h.aux))
        a->v[p->st.n++] = v;
    else
        jlist_push_rt(p->cx->rt, &p->st, v);
    if (p->rec)
        jlist_push_rt(p->cx->rt, &p->rs, rec);
}

/**
 * Match the rest of true, false or null; false with a SyntaxError pending.
 * @param p (Parse*)
 * @param wide (const bool)
 * @param z (const char*)
 * @param len (u32)
 * @return (bool)
 */
INLINE bool literal(Parse* p, const bool wide, const char* z, u32 len) {
    for (u32 k = 1; k < len; k++)
        if (p->i + k >= p->n || AT(p->i + k) != (u8)z[k]) {
            fail(p, p->i + k, E_TOKEN);
            return false;
        }
    p->i += len;
    return true;
}

/**
 * Parse the whole text, with one copy of the code per character width.
 * @param p (Parse*)
 * @param wide (const bool)
 * @return (JSValue)
 */
INLINE JSValue parse_text(Parse* p, const bool wide) {
    JSContext* cx = p->cx;
    JSValue v;
    u32 u, start;
value:
    if (TICK(cx))
        return JS_EXCEPTION;
    skip_ws(p, wide);
    if (p->i >= p->n)
        return fail(p, p->i, E_TOKEN);
    u     = AT(p->i);
    start = p->i;
    switch (u) {
    case '"':
        p->i++;
        v = string(p, wide, false, NULL);
        break;
    case '-':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
        v = number(p, wide);
        break;
    case 't':
        v = literal(p, wide, "true", 4) ? JS_TRUE : JS_EXCEPTION;
        break;
    case 'f':
        v = literal(p, wide, "false", 5) ? JS_FALSE : JS_EXCEPTION;
        break;
    case 'n':
        v = literal(p, wide, "null", 4) ? JS_NULL : JS_EXCEPTION;
        break;
    case '[':
        p->i++;
        vec_push(&p->up, (Level){.base = p->st.n});
        skip_ws(p, wide);
        if (p->i < p->n && AT(p->i) == ']') {
            p->i++;
            goto close;
        }
        goto value;
    case '{':
        p->i++;
        vec_push(&p->up, (Level){.base = p->st.n, .obj = true, .plain = true});
        skip_ws(p, wide);
        if (p->i < p->n && AT(p->i) == '}') {
            p->i++;
            goto close;
        }
        if (p->i >= p->n || AT(p->i) != '"')
            return fail(p, p->i, E_PROP_OR_BRACE);
        goto key;
    default:
        return fail(p, p->i, E_TOKEN);
    }
    if (v == JS_EXCEPTION)
        return v;
    if (p->rec) {
        ValArray* r = valarray_new(cx->rt, 3);
        r->v[0]     = v;
        r->v[1]     = js_int((i32)start);
        r->v[2]     = js_int((i32)p->i);
        p->last     = vcell(r);
    }
have:
    if (!p->up.n) {
        skip_ws(p, wide);
        return p->i < p->n ? fail(p, p->i, E_AFTER) : v;
    }
    push(p, v, p->last);
    skip_ws(p, wide);
    u = p->i < p->n ? AT(p->i) : 0;
    p->i++;
    if (vec_last(&p->up).obj) {
        if (u == '}')
            goto close;
        if (u != ',')
            return fail(p, p->i - 1, E_COMMA_OBJ);
        skip_ws(p, wide);
        if (p->i >= p->n || AT(p->i) != '"')
            return fail(p, p->i, E_PROP);
        goto key;
    }
    if (u == ',')
        goto value;
    if (u != ']')
        return fail(p, p->i - 1, E_COMMA_ARR);
close:;
    {
        Level l = vec_pop(&p->up);
        v       = l.obj ? finish_object(p, &l, (u32)p->up.n) : finish_array(p, &l);
        if (p->rec) {
            p->last = record_container(p, &l, v);
            p->rs.n = l.base;
        }
        p->st.n = l.base;
        goto have;
    }
key: {
    Level* l  = &vec_last(&p->up);
    Shape* sh = seen_shape(p, (u32)p->up.n - 1);
    u32 k     = (p->st.n - l->base) / 2;
    p->i++;
    v = JS_EMPTY;
    if (!wide && sh && l->matched == k && k < sh->n) {
        JSString* want = as_str(PROP_KEY(sh->table->props[k]));
        u32 len        = jstr_len(want);
        if (!jstr_wide(want) && p->n - p->i > len && p->l[p->i + len] == '"' &&
            !memcmp(p->l + p->i, jstr_l(want), len)) {
            v = vcell(want);
            p->i += len + 1;
            l->matched++;
        }
    }
    if (!v) {
        bool plain = true;
        v          = string(p, wide, true, &plain);
        if (v == JS_EXCEPTION)
            return v;
        if (!key_is_index(v))
            v = jstr_to_key(cx->rt, as_str(v));
        l->plain &= plain && !key_is_index(v);
    }
    push(p, v, JS_EMPTY);
    skip_ws(p, wide);
    if (p->i >= p->n || AT(p->i) != ':')
        return fail(p, p->i, E_COLON);
    p->i++;
    goto value;
}
}

/**
 * Parse a text of 8-bit characters.
 * @param p (Parse*)
 * @return (JSValue)
 */
static JSValue parse_latin1(Parse* p) { return parse_text(p, false); }

/**
 * Parse a text of 16-bit characters.
 * @param p (Parse*)
 * @return (JSValue)
 */
static JSValue parse_utf16(Parse* p) { return parse_text(p, true); }

/**
 * Parse a string value; *record gets its parse record unless NULL. JS_EXCEPTION on failure.
 * @param cx (JSContext*)
 * @param text (JSValue)
 * @param record (JSValue*)
 * @return (JSValue)
 */
static JSValue parse(JSContext* cx, JSValue text, JSValue* record) {
    JSString* s = jstr_flat(cx->rt, as_str(text));
    Parse p     = {.cx = cx, .src = s, .n = jstr_len(s), .rec = record != NULL, .last = JS_EMPTY};
    if (jstr_wide(s))
        p.w = jstr_w(s);
    else
        p.l = jstr_l(s);
    JSValue v = p.w ? parse_utf16(&p) : parse_latin1(&p);
    vec_free(&p.up);
    if (record)
        *record = p.last;
    return v;
}

/**
 * Parse without records; the hook behind cx->json_parse.
 * @param cx (JSContext*)
 * @param text (JSValue)
 * @return (JSValue)
 */
static JSValue parse_plain(JSContext* cx, JSValue text) { return parse(cx, text, NULL); }

typedef struct Revive {
    JSContext* cx;
    JSValue fn;
    JSString* src;
} Revive;

static JSValue revive(Revive* r, JSValue holder, PropKey k, ValArray* rec);

/**
 * Revive property k of o, then store the result or delete the property.
 * @param r (Revive*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param rec (ValArray*)
 * @return (bool)
 */
static bool revive_member(Revive* r, JSObject* o, PropKey k, ValArray* rec) {
    JSValue v = revive(r, vcell(o), k, rec);
    if (v == JS_EXCEPTION || TICK(r->cx))
        return false;
    return (js_is_undefined(v) ? jo_delete(r->cx, o, k)
                               : jo_define(r->cx, o, k, &PD_DATA(v, PA_WEC))) >= 0;
}

/**
 * Implement InternalizeJSONProperty; rec is dropped when the value has been changed.
 * @param r (Revive*)
 * @param holder (JSValue)
 * @param k (PropKey)
 * @param rec (ValArray*)
 * @return (JSValue)
 */
static JSValue revive(Revive* r, JSValue holder, PropKey k, ValArray* rec) {
    JSContext* cx = r->cx;
    CHECK_STACK(cx, JS_EXCEPTION);
    JSValue v = TRY(jo_get(cx, as_obj(holder), k, holder)), info = js_object(cx);
    if (rec && !jv_same_value(rec->v[0], v))
        rec = NULL;
    if (v_obj(v)) {
        JSObject* o = as_obj(v);
        int arr     = jv_is_array(cx, v);
        if (arr < 0)
            return JS_EXCEPTION;
        if (arr) {
            i64 n;
            if (!jv_length(cx, o, &n))
                return JS_EXCEPTION;
            for (i64 i = 0; i < n; i++) {
                PropKey ik;
                if (!jv_to_key(cx, jv_i64(i), &ik) ||
                    !revive_member(r, o, ik,
                                   rec && i + 1 < rec->h.aux ? (ValArray*)vptr(rec->v[i + 1])
                                                             : NULL))
                    return JS_EXCEPTION;
            }
        } else {
            JList keys = {0};
            if (!jo_own_keys(cx, o, &keys))
                return JS_EXCEPTION;
            u32 m = 0;
            for (u32 i = 0; i < keys.n; i++) {
                PropDesc d;
                if (key_is_symbol(keys.a->v[i]))
                    continue;
                int f = jo_get_own(cx, o, keys.a->v[i], &d);
                if (f < 0)
                    return JS_EXCEPTION;
                if (f && d.flags & PA_E)
                    keys.a->v[m++] = keys.a->v[i];
            }
            for (u32 i = 0; i < m; i++) {
                JSValue e =
                    rec ? hash_get(cx->rt, (HashTab*)vptr(rec->v[1]), keys.a->v[i]) : JS_EMPTY;
                if (!revive_member(r, o, keys.a->v[i], e ? (ValArray*)vptr(e) : NULL))
                    return JS_EXCEPTION;
            }
        }
    } else if (rec)
        js_define(cx, info, S("source"),
                  jstr_sub(cx, r->src, (u32)js_as_int(rec->v[1]), (u32)js_as_int(rec->v[2])),
                  JS_WEC);
    JSValue a[3] = {key_to_value(cx->rt, k), v, info};
    return jv_call(cx, r->fn, holder, 3, a);
}

/**
 * Implement JSON.parse.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue json_parse(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue s = TRY(jv_to_str(cx, ARG(0))), rec = JS_EMPTY;
    if (!jv_is_callable(ARG(1)))
        return parse(cx, s, NULL);
    JSValue v      = TRY(parse(cx, s, &rec));
    JSObject* root = jo_new_plain(cx, 1);
    jo_add(cx, root, AK(empty), v, PA_WEC);
    Revive r = {cx, ARG(1), as_str(s)};
    return revive(&r, vcell(root), AK(empty), (ValArray*)vptr(rec));
}

#define SHAPE_CACHE 16

typedef struct Out {
    JSContext* cx;
    StrBuild b;
    JSValue fn;
    ValArray* only;
    u32 nonly;
    JSString* gap;
    PropKey toJSON;
    JList stack;

    struct {
        Shape* sh;
        ValArray* keys;
        u32 n;
    } seen[SHAPE_CACHE];
} Out;

/**
 * Append one Latin-1 character, inline while there is room.
 * @param b (StrBuild*)
 * @param ch (u8)
 * @return (void)
 */
INLINE void put(StrBuild* b, u8 ch) {
    if (LIKELY(!b->wide && b->n < b->cap))
        b->p[b->n++] = ch;
    else
        sb_put(b, ch);
}

static const u8 needs_escape[256] = {[0 ... 31] = 1, ['"'] = 1, ['\\'] = 1};

/**
 * Append s with escapes, lone surrogates included; the quotes are the caller's.
 * @param rt (JSRuntime*)
 * @param b (StrBuild*)
 * @param s (JSString*)
 * @return (void)
 */
static void quote_slow(JSRuntime* rt, StrBuild* b, JSString* s) {
    u32 n = jstr_len(s), run = 0;
    for (u32 i = 0; i < n; i++) {
        u32 u = jstr_at(s, i);
        if (u < 256 ? !needs_escape[u] : u < 0xD800 || u > 0xDFFF)
            continue;
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < n && (jstr_at(s, i + 1) & 0xFC00) == 0xDC00) {
            i++;
            continue;
        }
        sb_put_range(rt, b, s, run, i);
        run           = i + 1;
        const char* t = u < 128 ? strchr("\bb\ff\nn\rr\tt\"\"\\\\", (int)u) : NULL;
        char h[8];
        sb_put(b, '\\');
        if (t && *t)
            sb_put(b, (u8)t[1]);
        else {
            snprintf(h, sizeof h, "u%04x", u);
            sb_puts(b, h);
        }
    }
    sb_put_range(rt, b, s, run, n);
}

/**
 * Implement QuoteJSONString: append s in quotes.
 * @param rt (JSRuntime*)
 * @param b (StrBuild*)
 * @param s (JSString*)
 * @return (void)
 */
static void quote(JSRuntime* rt, StrBuild* b, JSString* s) {
    jstr_flat(rt, s);
    u32 n = jstr_len(s), i = 0;
    put(b, '"');
    if (!jstr_wide(s) && !b->wide && b->cap - b->n > n) {
        const u8* p = jstr_l(s);
        u8* d       = b->p + b->n;
        for (; i < n && !needs_escape[p[i]]; i++)
            d[i] = p[i];
        if (i == n)
            b->n += n;
    } else
        i = n + 1;
    if (i != n)
        quote_slow(rt, b, s);
    put(b, '"');
}

/**
 * Append an integer in decimal.
 * @param b (StrBuild*)
 * @param v (i32)
 * @return (void)
 */
static void put_int(StrBuild* b, i32 v) {
    char t[12];
    int n = 0;
    u32 u = v < 0 ? 0u - (u32)v : (u32)v;
    do
        t[n++] = (char)('0' + u % 10);
    while (u /= 10);
    if (v < 0)
        put(b, '-');
    while (n)
        put(b, (u8)t[--n]);
}

/**
 * Start a new line, indented by the number of open containers.
 * @param o (Out*)
 * @return (void)
 */
static void new_line(Out* o) {
    put(&o->b, '\n');
    for (u32 i = 0; i < o->stack.n / 2 && !o->b.overflow; i++)
        sb_put_str(o->cx->rt, &o->b, o->gap);
}

/**
 * Append the constructor name of an object for the message about a cycle.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param b (Buf*)
 * @return (void)
 */
static void ctor_name(JSContext* cx, JSValue v, Buf* b) {
    Buf t = {0};
    jv_describe(cx, v, &t);
    Str s = buf_str(&t);
    if (str_starts(s, S("#<")))
        s = str_sub(s, 2, s.n - 1);
    else if (str_starts(s, S("[object ")))
        s = str_sub(s, 8, s.n - 1);
    else
        s = S("Function");
    buf_puts(b, s);
    buf_free(&t);
}

/**
 * Append how a message names a property key.
 * @param cx (JSContext*)
 * @param k (PropKey)
 * @param b (Buf*)
 * @return (void)
 */
static void key_text(JSContext* cx, PropKey k, Buf* b) {
    if (key_is_index(k)) {
        buf_printf(b, "index %u", (u32)k);
        return;
    }
    buf_puts(b, S("property '"));
    jstr_to_buf(cx->rt, as_str(k), b);
    buf_putc(b, '\'');
}

/**
 * Throw the TypeError for a cycle that `closing` leads back to stack entry `from`.
 * @param o (Out*)
 * @param from (u32)
 * @param closing (PropKey)
 * @return (void)
 */
static void circular(Out* o, u32 from, PropKey closing) {
    JSContext* cx     = o->cx;
    const JSValue* st = o->stack.a->v;
    Buf b             = {0};
    buf_puts(
        &b,
        S("Converting circular structure to JSON\n    --> starting at object with constructor '"));
    ctor_name(cx, st[from], &b);
    buf_putc(&b, '\'');
    for (u32 i = from + 2; i < o->stack.n; i += 2) {
        if (i > from + 2 && i + 2 < o->stack.n) {
            if (i == from + 4)
                buf_puts(&b, S("\n    |     ..."));
            continue;
        }
        buf_puts(&b, S("\n    |     "));
        key_text(cx, st[i + 1], &b);
        buf_puts(&b, S(" -> object with constructor '"));
        ctor_name(cx, st[i], &b);
        buf_putc(&b, '\'');
    }
    buf_puts(&b, S("\n    --- "));
    key_text(cx, closing, &b);
    buf_puts(&b, S(" closes the circle"));
    jerr_type(cx, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
}

static int put_value(Out* o, JSValue holder, PropKey k, JSValue v);

/**
 * Write one property, or roll back when the value has no JSON form.
 * @param o (Out*)
 * @param holder (JSValue)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param first (bool*)
 * @return (bool)
 */
static bool put_member(Out* o, JSValue holder, PropKey k, JSValue v, bool* first) {
    StrBuild* b = &o->b;
    u32 mark    = b->n;
    if (!*first)
        put(b, ',');
    if (o->gap)
        new_line(o);
    if (key_is_index(k)) {
        put(b, '"');
        JSValue s = key_to_value(o->cx->rt, k);
        sb_put_str(o->cx->rt, b, as_str(s));
        put(b, '"');
    } else
        quote(o->cx->rt, b, as_str(k));
    put(b, ':');
    if (o->gap)
        put(b, ' ');
    int r = put_value(o, holder, k, v);
    if (!r)
        b->n = mark;
    else
        *first = false;
    return r >= 0 && !TICK(o->cx);
}

/**
 * Keys and slots of a shape made of plain data properties, or NULL for any other shape.
 * @param o (Out*)
 * @param sh (Shape*)
 * @param n (u32*)
 * @return (ValArray*)
 */
static ValArray* shape_keys(Out* o, Shape* sh, u32* n) {
    u32 h = (u32)((uintptr_t)sh >> 4) % SHAPE_CACHE;
    if (o->seen[h].sh != sh) {
        ValArray* a = valarray_new(o->cx->rt, MAX(2 * sh->n, 1u));
        u32 m       = 0;
        for (u32 i = 0; i < sh->n; i++) {
            u64 p = sh->table->props[i];
            if (vptr(PROP_KEY(p))->type == T_SYMBOL || !(PROP_ATTRS(p) & PA_E))
                continue;
            if (PROP_ATTRS(p) & PA_ACC)
                return NULL;
            a->v[m++] = PROP_KEY(p);
            a->v[m++] = js_int((i32)i);
        }
        o->seen[h].sh   = sh;
        o->seen[h].keys = a;
        o->seen[h].n    = m;
    }
    *n = o->seen[h].n;
    return o->seen[h].keys;
}

/**
 * Implement SerializeJSONObject; false with an exception pending or when too long.
 * @param o (Out*)
 * @param x (JSObject*)
 * @return (bool)
 */
static bool put_object(Out* o, JSObject* x) {
    JSContext* cx = o->cx;
    JSValue xv    = vcell(x);
    bool first    = true;
    u32 n;
    ValArray* keys = NULL;
    put(&o->b, '{');
    if (o->only) {
        for (u32 i = 0; i < o->nonly; i++) {
            JSValue v = jo_get(cx, x, o->only->v[i], xv);
            if (v == JS_EXCEPTION || !put_member(o, xv, o->only->v[i], v, &first))
                return false;
        }
    } else if (!(x->h.flags & (OF_EXOTIC | OF_SPARSE)) && !x->nelems &&
               !(x->shape->h.flags & SHAPE_DICT) && (keys = shape_keys(o, x->shape, &n))) {
        Shape* sh = x->shape;
        for (u32 i = 0; i < n; i += 2) {
            JSValue v = x->shape == sh ? x->slots[js_as_int(keys->v[i + 1])] : JS_EMPTY;
            if (!v)
                v = jo_get(cx, x, keys->v[i], xv);
            if (v == JS_EXCEPTION || !put_member(o, xv, keys->v[i], v, &first))
                return false;
        }
    } else {
        JList l = {0};
        if (!jo_own_keys(cx, x, &l))
            return false;
        n = 0;
        for (u32 i = 0; i < l.n; i++) {
            PropDesc d;
            if (key_is_symbol(l.a->v[i]))
                continue;
            int f = jo_get_own(cx, x, l.a->v[i], &d);
            if (f < 0)
                return false;
            if (f && d.flags & PA_E)
                l.a->v[n++] = l.a->v[i];
        }
        for (u32 i = 0; i < n; i++) {
            JSValue v = jo_get(cx, x, l.a->v[i], xv);
            if (v == JS_EXCEPTION || !put_member(o, xv, l.a->v[i], v, &first))
                return false;
        }
    }
    o->stack.n -= 2;
    if (!first && o->gap)
        new_line(o);
    put(&o->b, '}');
    return true;
}

/**
 * Implement SerializeJSONArray; false with an exception pending or when too long.
 * @param o (Out*)
 * @param x (JSObject*)
 * @return (bool)
 */
static bool put_array(Out* o, JSObject* x) {
    JSContext* cx = o->cx;
    i64 n;
    if (!jv_length(cx, x, &n))
        return false;
    put(&o->b, '[');
    for (i64 i = 0; i < n; i++) {
        JSValue v = JS_EMPTY;
        PropKey k = KEY_INDEX((u32)i);
        if (i)
            put(&o->b, ',');
        if (o->gap)
            new_line(o);
        if (i < x->nelems && obj_is_dense_array(x))
            v = x->elems[i];
        if (!v && (!(i < 0xFFFFFFFF || jv_to_key(cx, jv_i64(i), &k)) ||
                   (v = jo_get(cx, x, k, vcell(x))) == JS_EXCEPTION))
            return false;
        int r = put_value(o, vcell(x), k, v);
        if (r < 0 || o->b.overflow || TICK(cx))
            return false;
        if (!r)
            sb_puts(&o->b, "null");
    }
    o->stack.n -= 2;
    if (n && o->gap)
        new_line(o);
    put(&o->b, ']');
    return true;
}

/**
 * Replace a value by the result of its toJSON method and then of the replacer function.
 * @param o (Out*)
 * @param holder (JSValue)
 * @param k (PropKey)
 * @param v (JSValue)
 * @return (JSValue) JS_EXCEPTION with an error pending
 */
static JSValue replaced(Out* o, JSValue holder, PropKey k, JSValue v) {
    JSContext* cx = o->cx;
    if (js_is_cell(v) && (v_obj(v) || js_is_bigint(v))) {
        JSValue f = jv_get(cx, v, o->toJSON);
        if (f == JS_EXCEPTION)
            return f;
        if (jv_is_callable(f)) {
            JSValue a = key_to_value(cx->rt, k);
            v         = jv_call(cx, f, v, 1, &a);
            if (v == JS_EXCEPTION)
                return v;
        }
    }
    if (o->fn) {
        JSValue a[2] = {key_to_value(cx->rt, k), v};
        v            = jv_call(cx, o->fn, holder, 2, a);
    }
    return v;
}

/**
 * Turn a Number, String, Boolean or BigInt object into its primitive, any other object into itself.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue) JS_EXCEPTION with an error pending
 */
static JSValue unboxed(JSContext* cx, JSValue v) {
    f64 d;
    switch (obj_class(as_obj(v))) {
    case C_NUMBER:
        return jv_to_num(cx, v, &d) ? js_number(d) : JS_EXCEPTION;
    case C_STRING:
        return jv_to_str(cx, v);
    case C_BOOLEAN:
    case C_BIGINT:
        return as_box(v)->v;
    default:
        return v;
    }
}

/**
 * Write a value that is no object: 1 written, 0 no JSON form, -1 stop as for put_value.
 * @param o (Out*)
 * @param v (JSValue)
 * @return (int)
 */
static int put_primitive(Out* o, JSValue v) {
    StrBuild* b = &o->b;
    if (js_is_int(v)) {
        put_int(b, js_as_int(v));
        return 1;
    }
    if (v_str(v)) {
        quote(o->cx->rt, b, as_str(v));
        return b->overflow ? -1 : 1;
    }
    if (js_is_null(v) || js_is_bool(v)) {
        sb_puts(b, js_is_null(v) ? "null" : v == JS_TRUE ? "true" : "false");
        return 1;
    }
    if (js_is_number(v)) {
        char t[NUM_BUF];
        f64 d = js_as_number(v);
        if (isfinite(d))
            sb_putn(b, t, (size_t)num_to_str(d, 10, t));
        else
            sb_puts(b, "null");
        return 1;
    }
    if (js_is_bigint(v)) {
        jerr_type(o->cx, "Do not know how to serialize a BigInt");
        return -1;
    }
    return 0;
}

/**
 * Write a value: 1 written, 0 no JSON form, -1 stop for an exception or a text too long.
 * @param o (Out*)
 * @param holder (JSValue)
 * @param k (PropKey)
 * @param v (JSValue)
 * @return (int)
 */
static int put_value(Out* o, JSValue holder, PropKey k, JSValue v) {
    JSContext* cx = o->cx;
    v             = replaced(o, holder, k, v);
    if (v == JS_EXCEPTION)
        return -1;
    if (v_obj(v)) {
        if (as_obj(v)->h.flags2 & OF2_RAWJSON) {
            sb_put_str(cx->rt, &o->b, as_str(as_obj(v)->slots[0]));
            return 1;
        }
        v = unboxed(cx, v);
        if (v == JS_EXCEPTION)
            return -1;
    }
    if (!v_obj(v))
        return put_primitive(o, v);
    if (jv_is_callable(v))
        return 0;
    CHECK_STACK(cx, -1);
    for (u32 i = o->stack.n; i; i -= 2)
        if (o->stack.a->v[i - 2] == v) {
            circular(o, i - 2, k);
            return -1;
        }
    int arr = jv_is_array(cx, v);
    if (arr < 0)
        return -1;
    jlist_push(cx, &o->stack, v);
    jlist_push(cx, &o->stack, k);
    return (arr ? put_array(o, as_obj(v)) : put_object(o, as_obj(v))) ? 1 : -1;
}

/**
 * Read the property list from a replacer array; false with an exception pending.
 * @param o (Out*)
 * @param r (JSObject*)
 * @return (bool)
 */
static bool replacer_list(Out* o, JSObject* r) {
    JSContext* cx = o->cx;
    i64 n;
    JList l       = {0};
    HashTab* seen = hash_new(cx->rt);
    if (!jv_length(cx, r, &n))
        return false;
    for (i64 i = 0; i < n; i++) {
        PropKey k;
        JSValue v;
        if (TICK(cx) || !jv_to_key(cx, jv_i64(i), &k) ||
            (v = jo_get(cx, r, k, vcell(r))) == JS_EXCEPTION)
            return false;
        if (!v_str(v) && !js_is_number(v) && !v_class(v, C_STRING) && !v_class(v, C_NUMBER))
            continue;
        if ((v = jv_to_str(cx, v)) == JS_EXCEPTION)
            return false;
        k = jstr_to_key(cx->rt, as_str(v));
        if (hash_get(cx->rt, seen, k))
            continue;
        seen = hash_set(cx->rt, seen, k, JS_TRUE);
        jlist_push(cx, &l, k);
    }
    o->only  = l.a ? l.a : valarray_new(cx->rt, 1);
    o->nonly = l.n;
    return true;
}

/**
 * Implement JSON.stringify: a string, undefined, or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param replacer (JSValue)
 * @param space (JSValue)
 * @return (JSValue)
 */
static JSValue stringify(JSContext* cx, JSValue v, JSValue replacer, JSValue space) {
    Out o = {.cx = cx, .toJSON = AK(toJSON)};
    if (jv_is_callable(replacer))
        o.fn = replacer;
    else if (v_obj(replacer)) {
        int arr = jv_is_array(cx, replacer);
        if (arr < 0 || (arr && !replacer_list(&o, as_obj(replacer))))
            return JS_EXCEPTION;
    }
    if (v_class(space, C_NUMBER)) {
        f64 d;
        if (!jv_to_num(cx, space, &d))
            return JS_EXCEPTION;
        space = js_number(d);
    } else if (v_class(space, C_STRING))
        space = TRY(jv_to_str(cx, space));
    if (js_is_number(space)) {
        f64 d;
        jv_to_integer(cx, space, &d);
        if (d >= 1)
            o.gap = jstr_latin1(cx->rt, (const u8*)"          ", (u32)MIN(d, 10.0));
    } else if (v_str(space) && jstr_len(as_str(space)))
        o.gap = as_str(jstr_sub(cx, as_str(space), 0, 10));
    JSValue root = JS_UNDEFINED;
    if (o.fn) {
        root = js_object(cx);
        jo_add(cx, as_obj(root), AK(empty), v, PA_WEC);
    }
    int r = put_value(&o, root, AK(empty), v);
    if (r > 0 || (o.b.overflow && !cx->rt->has_exc))
        return sb_done(cx, &o.b);
    sb_free(&o.b);
    return r < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * The function JSON.stringify.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue json_stringify(JSCall* c) { return stringify(c->cx, ARG(0), ARG(1), ARG(2)); }

/**
 * Implement JSON.rawJSON.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue raw_json(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue s     = TRY(jv_to_str(cx, ARG(0)));
    JSString* t   = jstr_flat(cx->rt, as_str(s));
    u32 n = jstr_len(t), a = n ? jstr_at(t, 0) : ' ', b = n ? jstr_at(t, n - 1) : ' ';
    if (ch_ws((int)a) || ch_ws((int)b) || a == '{' || a == '[')
        return js_throw_error(cx, JS_SYNTAX_ERROR, "Invalid value for JSON.rawJSON");
    TRY(parse(cx, s, NULL));
    JSObject* o = jo_new(cx, JS_NULL);
    jo_add(cx, o, atom_c(cx->rt, "rawJSON"), s, PA_E);
    o->h.flags |= OF_NOEXT;
    o->h.flags2 |= OF2_RAWJSON;
    return vcell(o);
}

/**
 * Implement JSON.isRawJSON.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_raw_json(JSCall* c) {
    return js_bool(v_obj(ARG(0)) && as_obj(ARG(0))->h.flags2 & OF2_RAWJSON);
}

/**
 * Parse UTF-8 text as JSON; JS_EXCEPTION with a SyntaxError pending when malformed.
 * @param cx (JSContext*)
 * @param text (Str)
 * @return (JSValue)
 */
JSValue js_json_parse(JSContext* cx, Str text) { return parse(cx, js_string(cx, text), NULL); }

/**
 * Serialize a value without replacer and indentation; undefined when it has no JSON form.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_json_stringify(JSContext* cx, JSValue v) {
    return stringify(cx, v, JS_UNDEFINED, JS_UNDEFINED);
}

/**
 * Create the JSON object.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_json(JSContext* cx) {
    static const JSPropDef d[] = {
        JS_METHOD("parse", json_parse, 2, 0), JS_METHOD("stringify", json_stringify, 3, 0),
        JS_METHOD("rawJSON", raw_json, 1, 0), JS_METHOD("isRawJSON", is_raw_json, 1, 0),
        JS_STRC("@@toStringTag", "JSON"),
    };
    JSValue o = js_object(cx);
    JB_PROPS(cx, o, d);
    jb_global(cx, "JSON", o);
    cx->json_parse = parse_plain;
}
