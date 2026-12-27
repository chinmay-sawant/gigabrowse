typedef enum { J_NULL, J_FALSE, J_TRUE, J_NUM, J_STR, J_ARR, J_OBJ } JKind;

typedef struct J {
    JKind t;
    Str s, key;
    struct J *kid, *last, *next;
} J;

/**
 * Make a JSON value; s is borrowed.
 * @param q (Rq*)
 * @param t (JKind)
 * @param s (Str)
 * @return (J*)
 */
static J* j_new(Rq* q, JKind t, Str s) {
    J* j = arena_new(&q->a, J);
    j->t = t;
    j->s = s;
    return j;
}

/**
 * Append a value to an array, or a member to an object. Returns `to`.
 * @param to (J*)
 * @param key (Str)
 * @param v (J*)
 * @return (J*)
 */
static J* j_add(J* to, Str key, J* v) {
    v->key  = key;
    v->next = NULL;
    if (to->last)
        to->last->next = v;
    else
        to->kid = v;
    to->last = v;
    return to;
}

/**
 * Return a member of an object, NULL if there is none or o is no object.
 * @param o (const J*)
 * @param key (Str)
 * @return (J*)
 */
static J* j_get(const J* o, Str key) {
    if (o && o->t == J_OBJ)
        for (J* k = o->kid; k; k = k->next)
            if (str_eq(k->key, key))
                return k;
    return NULL;
}

/**
 * Set a member of an object in its place, or append it. Returns o.
 * @param q (Rq*)
 * @param o (J*)
 * @param key (Str)
 * @param v (J)
 * @return (J*)
 */
static J* j_set(Rq* q, J* o, Str key, J v) {
    J* k = j_get(o, key);
    if (!k) {
        k = arena_new(&q->a, J);
        j_add(o, key, k);
    }
    k->t    = v.t;
    k->s    = v.s;
    k->kid  = v.kid;
    k->last = v.last;
    return o;
}

/**
 * Return the text of a string or number, else dflt.
 * @param j (const J*)
 * @param dflt (Str)
 * @return (Str)
 */
static Str j_text(const J* j, Str dflt) {
    return j && (j->t == J_STR || j->t == J_NUM) ? j->s : dflt;
}

/**
 * Make a string from UTF-8, or null from an absent one.
 * @param q (Rq*)
 * @param s (Str)
 * @return (J*)
 */
static J* j_utf8(Rq* q, Str s) { return s.p ? j_new(q, J_STR, s) : j_new(q, J_NULL, ABSENT); }

/**
 * Make a string from bytes read as Latin-1, or null from an absent one.
 * @param q (Rq*)
 * @param s (Str)
 * @return (J*)
 */
static J* j_raw(Rq* q, Str s) {
    if (!s.p)
        return j_new(q, J_NULL, ABSENT);
    Buf b = {0};
    latin1_to_utf8((const u8*)s.p, s.n, &b);
    return j_new(q, J_STR, take_buf(q, &b));
}

/**
 * Make a number.
 * @param q (Rq*)
 * @param n (i64)
 * @return (J*)
 */
static J* j_int(Rq* q, i64 n) { return j_new(q, J_NUM, arena_printf(&q->a, "%lld", (long long)n)); }

/**
 * Make true or false.
 * @param q (Rq*)
 * @param v (bool)
 * @return (J*)
 */
static J* j_bool(Rq* q, bool v) { return j_new(q, v ? J_TRUE : J_FALSE, ABSENT); }

typedef struct JP {
    Rq* q;
    const char *p, *e;
    bool bad;
} JP;

/**
 * Skip white space.
 * @param p (JP*)
 * @return (void)
 */
static void jp_ws(JP* p) {
    while (p->p < p->e && (*p->p == ' ' || *p->p == '\n' || *p->p == '\r' || *p->p == '\t'))
        p->p++;
}

/**
 * Read the four hex digits of a \u escape.
 * @param p (JP*)
 * @return (u32)
 */
static u32 jp_hex4(JP* p) {
    u32 v = 0;
    if (p->e - p->p < 4) {
        p->bad = true;
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        int h = ch_hex((u8)*p->p++);
        if (h < 0)
            p->bad = true;
        v = v * 16 + (u32)(h & 15);
    }
    return v;
}

/**
 * Read a string; the position is at its opening quote.
 * @param p (JP*)
 * @return (Str)
 */
static Str jp_str(JP* p) {
    Buf b = {0};
    p->p++;
    while (p->p < p->e && *p->p != '"' && !p->bad) {
        char c = *p->p++;
        if ((u8)c < 32) {
            p->bad = true;
            break;
        }
        if (c != '\\') {
            buf_putc(&b, c);
            continue;
        }
        if (p->p == p->e)
            break;
        c = *p->p++;
        switch (c) {
        case 'n':
            buf_putc(&b, '\n');
            break;
        case 't':
            buf_putc(&b, '\t');
            break;
        case 'r':
            buf_putc(&b, '\r');
            break;
        case 'b':
            buf_putc(&b, '\b');
            break;
        case 'f':
            buf_putc(&b, '\f');
            break;
        case 'u': {
            u32 u = jp_hex4(p);
            if (u >= 0xD800 && u < 0xDC00 && p->e - p->p >= 6 && p->p[0] == '\\' &&
                p->p[1] == 'u') {
                p->p += 2;
                u32 l = jp_hex4(p);
                u     = 0x10000 + ((u - 0xD800) << 10) + (l & 0x3FF);
            }
            buf_put_cp(&b, u);
            break;
        }
        case '"':
        case '\\':
        case '/':
            buf_putc(&b, c);
            break;
        default:
            p->bad = true;
        }
    }
    if (p->p == p->e)
        p->bad = true;
    else
        p->p++;
    return take_buf(p->q, &b);
}

/**
 * Read any value.
 * @param p (JP*)
 * @param depth (int)
 * @return (J*)
 */
static J* jp_val(JP* p, int depth) {
    J* r = j_new(p->q, J_NULL, ABSENT);
    jp_ws(p);
    if (p->p == p->e || depth > 64) {
        p->bad = true;
        return r;
    }
    char c = *p->p;
    if (c == '"') {
        r->t = J_STR;
        r->s = jp_str(p);
        return r;
    }
    if (c == '[' || c == '{') {
        char end = c == '[' ? ']' : '}';
        r->t     = c == '[' ? J_ARR : J_OBJ;
        p->p++;
        jp_ws(p);
        if (p->p < p->e && *p->p == end) {
            p->p++;
            return r;
        }
        while (!p->bad) {
            Str k = ABSENT;
            jp_ws(p);
            if (c == '{') {
                if (p->p == p->e || *p->p != '"') {
                    p->bad = true;
                    break;
                }
                k = jp_str(p);
                jp_ws(p);
                if (p->p == p->e || *p->p++ != ':') {
                    p->bad = true;
                    break;
                }
            }
            J* v = jp_val(p, depth + 1);
            if (k.p && j_get(r, k))
                j_set(p->q, r, k, *v);
            else
                j_add(r, k, v);
            jp_ws(p);
            if (p->p == p->e) {
                p->bad = true;
                break;
            }
            char d = *p->p++;
            if (d == end)
                break;
            if (d != ',')
                p->bad = true;
        }
        return r;
    }

    static const struct {
        Str w;
        JKind t;
    } words[] = {{{"null", 4}, J_NULL}, {{"true", 4}, J_TRUE}, {{"false", 5}, J_FALSE}};

    for (size_t i = 0; i < 3; i++)
        if ((size_t)(p->e - p->p) >= words[i].w.n && !memcmp(p->p, words[i].w.p, words[i].w.n)) {
            p->p += words[i].w.n;
            r->t = words[i].t;
            return r;
        }
    const char* s = p->p;
    f64 v;
    while (p->p < p->e && (ch_digit(*p->p) || strchr("+-.eE", *p->p)))
        p->p++;
    r->t = J_NUM;
    r->s = str_n(s, (size_t)(p->p - s));
    if (!parse_num(r->s, &v))
        p->bad = true;
    return r;
}

/**
 * Parse JSON. NULL: it is malformed or absent.
 * @param q (Rq*)
 * @param s (Str)
 * @return (J*)
 */
static J* j_try(Rq* q, Str s) {
    JP p = {q, s.p, s.p + s.n, false};
    if (!s.p)
        return NULL;
    J* j = jp_val(&p, 0);
    jp_ws(&p);
    return p.bad || p.p != p.e ? NULL : j;
}

/**
 * Parse JSON; fails the request when it is malformed.
 * @param q (Rq*)
 * @param s (Str)
 * @return (J*)
 */
static J* j_parse(Rq* q, Str s) {
    J* j = j_try(q, s);
    if (!j)
        fail(q, 500, "handler: invalid JSON");
    return j;
}

/**
 * Write a string with everything outside ASCII escaped.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void j_put_str(Buf* b, Str s) {
    buf_putc(b, '"');
    for (const char *p = s.p, *e = s.p + s.n; p < e;) {
        u32 c = utf8_next(&p, e);
        if (c == '"' || c == '\\') {
            buf_putc(b, '\\');
            buf_putc(b, (char)c);
        } else if (c == '\n')
            buf_puts(b, S("\\n"));
        else if (c == '\r')
            buf_puts(b, S("\\r"));
        else if (c == '\t')
            buf_puts(b, S("\\t"));
        else if (c > 0xFFFF)
            buf_printf(b, "\\u%04x\\u%04x", 0xD800 + ((c - 0x10000) >> 10),
                       0xDC00 + ((c - 0x10000) & 0x3FF));
        else if (c < 32 || c > 126)
            buf_printf(b, "\\u%04x", c);
        else
            buf_putc(b, (char)c);
    }
    buf_putc(b, '"');
}

/**
 * Write a value the way json.dumps does. indent < 0: on one line.
 * @param b (Buf*)
 * @param j (const J*)
 * @param indent (int)
 * @param level (int)
 * @return (void)
 */
static void j_put(Buf* b, const J* j, int indent, int level) {
    if (j->t <= J_TRUE) {
        buf_puts(b, j->t == J_NULL ? S("null") : j->t == J_TRUE ? S("true") : S("false"));
        return;
    }
    if (j->t == J_NUM) {
        buf_puts(b, j->s);
        return;
    }
    if (j->t == J_STR) {
        j_put_str(b, j->s);
        return;
    }
    buf_putc(b, j->t == J_ARR ? '[' : '{');
    for (J* k = j->kid; k; k = k->next) {
        if (indent >= 0)
            buf_printf(b, "\n%*s", indent * (level + 1), "");
        if (j->t == J_OBJ) {
            j_put_str(b, k->key);
            buf_puts(b, S(": "));
        }
        j_put(b, k, indent, level + 1);
        if (k->next)
            buf_puts(b, indent >= 0 ? S(",") : S(", "));
    }
    if (indent >= 0 && j->kid)
        buf_printf(b, "\n%*s", indent * level, "");
    buf_putc(b, j->t == J_ARR ? ']' : '}');
}

/**
 * Return a value as JSON on one line.
 * @param q (Rq*)
 * @param j (const J*)
 * @return (Str)
 */
static Str j_dump(Rq* q, const J* j) {
    Buf b = {0};
    j_put(&b, j, -1, 0);
    return take_buf(q, &b);
}

/**
 * Return the request's headers as an object: lower-case name to joined value.
 * @param q (Rq*)
 * @return (J*)
 */
static J* j_headers(Rq* q) {
    J* o = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < q->h.n; i++) {
        Str n = lower(q, q->h.p[i].name);
        if (!j_get(o, n))
            j_add(o, n, j_raw(q, hdrz(q, n)));
    }
    return o;
}

/**
 * Return the nth string literal after anchor in a Python file, adjacent ones joined and escapes
 * decoded.
 * @param q (Rq*)
 * @param file (Str)
 * @param anchor (const char*)
 * @param nth (int)
 * @return (Str)
 */
static Str py_lit_in(Rq* q, Str file, const char* anchor, int nth) {
    Str src      = file_or_fail(q, file);
    ptrdiff_t at = str_find(src, str_c(anchor));
    if (at < 0)
        fail(q, 500, "py_lit: anchor not found");
    size_t i = (size_t)at + strlen(anchor);
    Buf b    = {0};
    bool in  = false;
    while (i < src.n) {
        size_t s   = i;
        bool bytes = false, raw = false;
        char c = src.p[i];
        if (c == '#') {
            while (i < src.n && src.p[i] != '\n')
                i++;
            continue;
        }
        if (wordch((u8)c)) {
            while (i < src.n && wordch((u8)src.p[i]))
                i++;
            if (i - s > 2 || i == src.n || (src.p[i] != '"' && src.p[i] != '\'')) {
                if (in && !nth)
                    break;
                continue;
            }
            for (size_t k = s; k < i; k++) {
                bytes |= src.p[k] == 'b';
                raw |= src.p[k] == 'r';
            }
            c = src.p[i];
        }
        if (c != '"' && c != '\'') {
            if (in && !ch_ws((u8)c) && c != '\\') {
                in = false;
                if (!nth--)
                    break;
                buf_free(&b);
            }
            i++;
            continue;
        }
        size_t w = i + 2 < src.n && src.p[i + 1] == c && src.p[i + 2] == c ? 3 : 1;
        i += w;
        in = true;
        while (i < src.n && !(src.p[i] == c && (w == 1 || (i + 2 < src.n && src.p[i + 1] == c &&
                                                           src.p[i + 2] == c)))) {
            char d = src.p[i++];
            if (d != '\\' || raw || i >= src.n) {
                buf_putc(&b, d);
                continue;
            }
            d             = src.p[i++];
            size_t digits = d == 'x' ? 2 : d == 'u' && !bytes ? 4 : 0;
            if (digits) {
                u32 v = 0;
                for (size_t k = 0; k < digits && i < src.n; k++)
                    v = v * 16 + (u32)(ch_hex((u8)src.p[i++]) & 15);
                if (bytes)
                    buf_putc(&b, (char)v);
                else
                    buf_put_cp(&b, v);
                continue;
            }
            switch (d) {
            case 'n':
                buf_putc(&b, '\n');
                break;
            case 'r':
                buf_putc(&b, '\r');
                break;
            case 't':
                buf_putc(&b, '\t');
                break;
            case '0':
                buf_putc(&b, 0);
                break;
            case '\n':
                break;
            case '\\':
            case '\'':
            case '"':
                buf_putc(&b, d);
                break;
            default:
                buf_putc(&b, '\\');
                buf_putc(&b, d);
            }
        }
        i += w;
    }
    if (nth > 0) {
        buf_free(&b);
        fail(q, 500, "py_lit: no such literal");
    }
    return take_buf(q, &b);
}

/**
 * Return a string literal of the handler's own source, as py_lit_in does.
 * @param q (Rq*)
 * @param anchor (const char*)
 * @param nth (int)
 * @return (Str)
 */
static Str py_lit(Rq* q, const char* anchor, int nth) {
    return py_lit_in(q, q->dpath, anchor, nth);
}

/**
 * Format t like Python's % does for string arguments: %s-like conversions in order, or %(name)s
 * looked up in keys.
 * @param q (Rq*)
 * @param t (Str)
 * @param n (size_t)
 * @param keys (const char* const*)
 * @param vals (const Str*)
 * @return (Str)
 */
static Str pct(Rq* q, Str t, size_t n, const char* const* keys, const Str* vals) {
    Buf b       = {0};
    size_t used = 0;
    for (size_t i = 0; i < t.n; i++) {
        if (t.p[i] != '%' || i + 1 == t.n) {
            buf_putc(&b, t.p[i]);
            continue;
        }
        if (t.p[++i] == '%') {
            buf_putc(&b, '%');
            continue;
        }
        if (t.p[i] == '(') {
            size_t s = ++i;
            while (i < t.n && t.p[i] != ')')
                i++;
            for (size_t k = 0; keys && k < n; k++)
                if (str_eq(str_sub(t, s, i), str_c(keys[k])))
                    buf_puts(&b, vals[k]);
            i++;
        } else if (used < n)
            buf_puts(&b, vals[used++]);
    }
    return take_buf(q, &b);
}

#define PCT(q, tmpl, ...)                                                                          \
    pct(q, tmpl, sizeof((Str[]){__VA_ARGS__}) / sizeof(Str), NULL, (Str[]){__VA_ARGS__})

#define H(name) static void name(Rq* q)
#define CTYPE(lit) ADDL("Content-Type", lit)

/**
 * Return a number as text.
 * @param q (Rq*)
 * @param v (i64)
 * @return (Str)
 */
static Str num(Rq* q, i64 v) { return arena_printf(&q->a, "%lld", (long long)v); }

/**
 * Return a random fraction as text.
 * @param q (Rq*)
 * @return (Str)
 */
static Str rnd(Rq* q) { return arena_printf(&q->a, "0.%09u", arc4random_uniform(1000000000)); }

/**
 * Return the Origin header, or dflt.
 * @param q (Rq*)
 * @param dflt (Str)
 * @return (Str)
 */
static Str origin_or(Rq* q, Str dflt) { return or_(HDR("Origin"), dflt); }

/**
 * Return the directory of the request's path.
 * @param q (Rq*)
 * @return (Str)
 */
static Str method_dir(Rq* q) { return dir_of(q->path); }

/**
 * Return the query parameter "status" as a number, dflt when it is missing or no integer.
 * @param q (Rq*)
 * @param dflt (int)
 * @return (int)
 */
static int status_arg(Rq* q, int dflt) {
    f64 v;
    Str s = ARG("status");
    return s.p && parse_num(s, &v) && v == floor(v) && fabs(v) < 1e6 ? (int)v : dflt;
}

/**
 * Allow the request's origin, with credentials.
 * @param q (Rq*)
 * @return (void)
 */
static void set_cors(Rq* q) {
    SET("Access-Control-Allow-Origin", HDR("Origin"));
    SETL("Access-Control-Allow-Credentials", "true");
}

/**
 * Set the status and its reason phrase.
 * @param q (Rq*)
 * @param code (int)
 * @param why (Str)
 * @return (void)
 */
static void status_reason(Rq* q, int code, Str why) {
    q->status = code;
    q->reason = why;
}

/**
 * Send no Server, Date and Content-Length headers (add_required_headers = False).
 * @param q (Rq*)
 * @return (void)
 */
static void bare(Rq* q) { q->bare = true; }

/**
 * Send the head and then these bytes at once.
 * @param q (Rq*)
 * @param b (Str)
 * @return (void)
 */
static void bare_body(Rq* q, Str b) {
    send_head(q);
    wr(q, b);
}

/**
 * Set the three headers that forbid caching.
 * @param q (Rq*)
 * @return (void)
 */
static void nocache3(Rq* q) {
    SETL("Cache-Control", "no-cache, no-store, must-revalidate");
    SETL("Pragma", "no-cache");
    SETL("Expires", "0");
}

/**
 * Write one chunk of a chunked body.
 * @param q (Rq*)
 * @param d (Str)
 * @return (bool)
 */
static bool wr_chunk(Rq* q, Str d) {
    return wr(q, arena_printf(&q->a, "%zx\r\n", d.n)) && wr(q, d) && wr(q, S("\r\n"));
}

/**
 * Return the MD5 digest in hex.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str md5_hex(Rq* q, Str s) {
    u8 md[16];
    unsigned n;
    char* o = arena_alloc(&q->a, 33);
    EVP_Digest(s.p, s.n, md, &n, EVP_md5(), NULL);
    for (int i = 0; i < 16; i++)
        snprintf(o + 2 * i, 3, "%02x", md[i]);
    return str_n(o, 32);
}

/**
 * Encode bytes, read as Latin-1, as Python's quote_plus does.
 * @param q (Rq*)
 * @param bytes (Str)
 * @return (Str)
 */
static Str urlencode1(Rq* q, Str bytes) {
    Buf u = {0}, b = {0};
    latin1_to_utf8((const u8*)bytes.p, bytes.n, &u);
    for (size_t i = 0; i < u.n; i++) {
        int c = (u8)u.p[i];
        if (wordch(c) || c == '.' || c == '-' || c == '~')
            buf_putc(&b, (char)c);
        else if (c == ' ')
            buf_putc(&b, '+');
        else
            buf_printf(&b, "%%%02X", c);
    }
    buf_free(&u);
    return take_buf(q, &b);
}

/**
 * Encode the query again without the parameter skip. Absent skip: only the first of each name
 * stays, as in a dict.
 * @param q (Rq*)
 * @param skip (Str)
 * @return (Str)
 */
static Str urlencode_get(Rq* q, Str skip) {
    Buf b = {0};
    need_get(q);
    for (size_t i = 0; i < q->get.n; i++) {
        Param p   = q->get.p[i];
        bool seen = str_eq(p.k, skip);
        for (size_t k = 0; k < i && !skip.p; k++)
            seen |= str_eq(q->get.p[k].k, p.k);
        if (seen)
            continue;
        Str k = urlencode1(q, p.k), v = urlencode1(q, p.v);
        buf_printf(&b, "%s" STR_FMT "=" STR_FMT, b.n ? "&" : "", STR_ARG(k), STR_ARG(v));
    }
    return take_buf(q, &b);
}

/**
 * Set a cookie with the attributes that Response.set_cookie of wptserve writes.
 * @param q (Rq*)
 * @param name (Str)
 * @param value (Str)
 * @param expire_days (int)
 * @param max_age0 (bool)
 * @param secure (bool)
 * @return (void)
 */
static void set_cookie(Rq* q, Str name, Str value, int expire_days, bool max_age0, bool secure) {
    static const char* const mon[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                      "jul", "aug", "sep", "oct", "nov", "dec"};
    Str exp                        = S("");
    if (expire_days) {
        time_t t = time(NULL) + expire_days * 86400;
        struct tm m;
        gmtime_r(&t, &m);
        exp = arena_printf(&q->a, "; expires=%02d %s %04d %02d:%02d:%02d GMT", m.tm_mday,
                           mon[m.tm_mon], m.tm_year + 1900, m.tm_hour, m.tm_min, m.tm_sec);
    }
    ADD("Set-Cookie", CAT(q, name, S("="), value, exp, max_age0 ? S("; Max-Age=0") : S(""),
                          S("; Path=/"), secure ? S("; Secure") : S("")));
}

H(h_fixed) {
    if (q->row->c)
        q->status = atoi(q->row->c);
    if (q->row->a)
        addz(q, S("Content-Type"), str_c(q->row->a));
    if (q->row->b)
        body(q, str_c(q->row->b));
}

H(h_CustomCorsResponse) {
    J *h = j_parse(q, ARGD("headers", "\"{}\"")),
      *c = j_parse(q, ARGD("content", "\"/* CustomCorsResponse.py content */\""));
    if (h->t != J_OBJ)
        fail(q, 500, "headers must be a JSON object");
    for (J* k = h->kid; k; k = k->next)
        setz(q, latin1(q, k->key), latin1(q, j_text(k, S(""))));
    j_parse(q, ARGD("status", "200"));
    body(q, j_text(c, S("")));
}

H(h_echo) {
    SETL("X-XSS-Protection", "0");
    SETL("Content-Type", "text/html");
    body(q, NEED("content"));
}

H(h_redirect) {
    q->status = status_arg(q, 302);
    SET("Location", NEED("location"));
}

H(h_redirect_opt_in) {
    h_redirect(q);
    SETL("Timing-Allow-Origin", "*");
}

H(h_common_redirect) {
    h_redirect(q);
    if (HAS("enable-cors") && origin_or(q, S("")).n) {
        SETL("Content-Type", "text/plain");
        set_cors(q);
    }
}

H(h_refresh) {
    CTYPE("text/html");
    ADD("Refresh", CAT(q, S("0; URL="), NEED("location")));
    BODYL("");
}

H(h_slow_redirect) {
    f64 d = 2;
    Str s = ARG("delay");
    if (s.p)
        parse_num(s, &d);
    q->status = status_arg(q, 302);
    nap(q, d);
    SET("Location", NEED("location"));
}

H(h_slow) {
    nap(q, to_num(q, ARGD("delay", "2000")) / 1000);
    BODYL("");
}

H(h_dispatcher) {
    const Str at = S("/common/dispatcher");
    SETL("Access-Control-Allow-Credentials", "true");
    SETL("Access-Control-Allow-Methods", "OPTIONS, GET, POST");
    SETL("Access-Control-Allow-Headers", "Content-Type");
    SET("Access-Control-Allow-Origin", origin_or(q, S("*")));
    SET("Cache-Control",
        HAS("cacheable") ? S("max-age=31536000") : S("no-cache, no-store, must-revalidate"));
    if (is_method(q, "OPTIONS")) {
        BODYL("");
        return;
    }
    Str id = NEED("uuid"), item = HAS("show-headers")    ? j_dump(q, j_headers(q))
                                  : is_method(q, "POST") ? q->body
                                                         : ABSENT;
    u32 n;
    stash_lock(q);
    Str queue = or_(stash_take_at(q, id, at), S(""));
    if (item.p) {
        n     = (u32)item.n;
        queue = CAT(q, queue, str_n((char*)&n, 4), item);
        body(q, HAS("show-headers") ? S("") : S("done"));
    } else if (!queue.n)
        BODYL("not ready");
    else {
        memcpy(&n, queue.p, 4);
        body(q, str_sub(queue, 4, 4 + (size_t)n));
        if (!n)
            BODYL("");
        queue = str_sub(queue, 4 + (size_t)n, queue.n);
    }
    stash_put_at(q, id, queue.n ? queue : S(""), at);
    stash_unlock(q);
}

static const char* const sf_dir = "/common/security-features/subresource/";

/**
 * Read a template of the security-features tests.
 * @param q (Rq*)
 * @param name (const char*)
 * @return (Str)
 */
static Str sf_template(Rq* q, const char* name) {
    return file_or_fail(q, CAT(q, str_c(sf_dir), S("template/"), str_c(name)));
}

/**
 * Return the request's headers as indented JSON; repeated ones become lists.
 * @param q (Rq*)
 * @return (Str)
 */
static Str sf_headers(Rq* q) {
    J* o  = j_new(q, J_OBJ, ABSENT);
    Buf b = {0};
    for (size_t i = 0; i < q->h.n; i++) {
        Str n   = lower(q, q->h.p[i].name);
        J *have = j_get(o, n), *v = j_raw(q, q->h.p[i].value);
        if (!have) {
            j_add(o, n, v);
            continue;
        }
        if (have->t == J_STR) {
            J* first = j_new(q, J_STR, have->s);
            have->t  = J_ARR;
            j_add(have, ABSENT, first);
        }
        j_add(have, ABSENT, v);
    }
    j_put(&b, o, 4, 0);
    return take_buf(q, &b);
}

/**
 * Return the request's headers wrapped in an object with the member "headers".
 * @param q (Rq*)
 * @return (Str)
 */
static Str sf_json(Rq* q) { return CAT(q, S("{\"headers\": "), sf_headers(q), S("}")); }

/**
 * Return the request's URL with another scheme or host, and without the parameter drop.
 * @param q (Rq*)
 * @param swap_scheme (bool)
 * @param swap_origin (bool)
 * @param downgrade (bool)
 * @param drop (Str)
 * @return (Str)
 */
static Str sf_url(Rq* q, bool swap_scheme, bool swap_origin, bool downgrade, Str drop) {
    Str host = q->hostname, scheme = q->scheme;
    int port = q->port;
    if (swap_scheme) {
        scheme = q->c->ssl ? S("http") : S("https");
        port   = q->s->port[WPT_HTTPS];
    }
    if (downgrade) {
        if (!q->c->ssl)
            fail(q, 500, "downgrade redirection from http");
        scheme = S("http");
        port   = q->s->port[WPT_HTTPS];
    }
    if (swap_origin)
        host = str_starts(host, S("www1.")) ? str_sub(host, 5, host.n) : CAT(q, S("www1."), host);
    Str qs = urlencode_get(q, drop);
    return CAT(q, scheme, S("://"), host, S(":"), num(q, port), q->path, qs.n ? S("?") : S(""), qs);
}

/**
 * Do the redirection or stash action that every subresource shares. true: the answer is sent.
 * @param q (Rq*)
 * @return (bool)
 */
static bool sf_common(Rq* q) {
    Str r = ARG("redirection"), act = ARG("action"), key, value;
    bare(q);
    if (r.p && !str_eq(r, S("no-redirect"))) {
        bool ss = str_eq(r, S("swap-scheme")), so = str_eq(r, S("swap-origin")),
             dg = str_eq(r, S("downgrade"));
        if (!ss && !so && !dg && !str_eq(r, S("keep-scheme")) && !str_eq(r, S("keep-origin")))
            fail(q, 500, "invalid redirection type");
        q->status = 301;
        SETL("access-control-allow-origin", "*");
        SET("location", sf_url(q, ss, so, dg, S("redirection")));
        bare_body(q, S(""));
        return true;
    }
    if (!act.p)
        return false;
    key      = NEED("key");
    Str path = or_(ARG("path"), str_sub(q->url, 0, q->url.n - (q->target.n - q->path.n)));
    J* o     = j_new(q, J_OBJ, ABSENT);
    if (str_eq(act, S("put"))) {
        put_over(q, key, NEED("value"), path);
        j_add(j_add(o, S("status"), j_utf8(q, S("success"))), S("result"), j_raw(q, key));
    } else if (str_eq(act, S("take"))) {
        value = stash_take_at(q, key, path);
        j_add(j_add(o, S("status"),
                    j_utf8(q, !value.p                       ? S("allowed")
                              : str_eq(value, S("upgraded")) ? S("upgraded")
                                                             : S("blocked"))),
              S("result"), j_raw(q, value));
    } else {
        if (str_eq(act, S("purge")) || str_eq(act, S("check-scheme")))
            stash_take_at(q, key, path);
        if (str_eq(act, S("check-scheme")) && q->c->ssl)
            stash_put_at(q, key, S("upgraded"), path);
        return false;
    }
    SETL("content-type", "text/javascript");
    SETL("cache-control", "no-cache; must-revalidate");
    bare_body(q, j_dump(q, o));
    return true;
}

/**
 * Set the three headers that every subresource has.
 * @param q (Rq*)
 * @param ctype (Str)
 * @param cache (Str)
 * @return (void)
 */
static void sf_head(Rq* q, Str ctype, Str cache) {
    SETL("access-control-allow-origin", "*");
    SET("content-type", ctype);
    SET("cache-control", cache);
}

#define SF_NOCACHE S("no-cache; must-revalidate")

H(h_sf_template) {
    if (sf_common(q))
        return;
    sf_head(q, str_c(q->row->a), SF_NOCACHE);
    bare_body(q, q->row->b ? pct(q, sf_template(q, q->row->b), 1, (const char* const[]){"headers"},
                                 (Str[]){sf_headers(q)})
                           : S(""));
}

H(h_sf_xhr) {
    if (sf_common(q))
        return;
    sf_head(q, S("application/json"), S("no-store"));
    bare_body(q, sf_json(q));
}

H(h_sf_media) {
    if (sf_common(q))
        return;
    Str d = file_or_fail(q, str_c(q->row->b));
    sf_head(q, str_c(q->row->a), SF_NOCACHE);
    bare_body(q, d);
}

/**
 * Do sf_common, or answer ?report-headers with what an earlier request of the same id stashed.
 * true: the answer is sent.
 * @param q (Rq*)
 * @return (bool)
 */
static bool sf_report(Rq* q) {
    if (sf_common(q))
        return true;
    if (!HAS("report-headers"))
        return false;
    Str v = take(q, NEED("id"));
    sf_head(q, S("application/json"), SF_NOCACHE);
    bare_body(q, or_(v, S("")));
    return true;
}

/**
 * Stash the request's headers under ?id, if there is one. over: replace an old value.
 * @param q (Rq*)
 * @param over (bool)
 * @return (void)
 */
static void sf_stash(Rq* q, bool over) {
    Str id = ARG("id");
    if (!id.p)
        return;
    if (over)
        put_over(q, id, sf_json(q), ABSENT);
    else
        put(q, id, sf_json(q));
}

H(h_sf_font) {
    if (sf_report(q))
        return;
    sf_stash(q, false);
    Str d = b64_decode(q, py_lit(q, "decodebytes(", 0));
    sf_head(q, S("application/x-font-truetype"), SF_NOCACHE);
    bare_body(q, d);
}

/**
 * Fill in a template with ?id and ?property.
 * @param q (Rq*)
 * @param tmpl (const char*)
 * @return (Str)
 */
static Str sf_id_prop(Rq* q, const char* tmpl) {
    return pct(q, sf_template(q, tmpl), 2, (const char* const[]){"id", "property"},
               (Str[]){NEED("id"), or_(ARG("property"), S(""))});
}

H(h_sf_svg) {
    if (sf_report(q))
        return;
    Str d = S("<svg xmlns='http://www.w3.org/2000/svg'></svg>");
    if (HAS("embedded-svg"))
        d = sf_id_prop(q, "svg.embedded.template");
    else
        sf_stash(q, true);
    sf_head(q, S("image/svg+xml"), SF_NOCACHE);
    bare_body(q, d);
}

H(h_sf_stylesheet) {
    if (sf_report(q))
        return;
    Str t = ARGD("type", "image"), d = S("");
    if (HAS("import-rule"))
        d = CAT(q, S("@import url('"), sf_url(q, false, true, false, S("import-rule")), S("');"));
    else {
        sf_stash(q, false);
        if (str_eq(t, S("image")) || str_eq(t, S("font")) || str_eq(t, S("svg")))
            d = sf_id_prop(q, t.p[0] == 'i'   ? "image.css.template"
                              : t.p[0] == 'f' ? "font.css.template"
                                              : "svg.css.template");
    }
    sf_head(q, S("text/css"), SF_NOCACHE);
    SET("Referrer-Policy", ARGD("referrer-policy", "unsafe-url"));
    bare_body(q, d);
}

H(h_sf_image) {
    if (sf_report(q))
        return;
    sf_stash(q, false);
    Str d     = sf_json(q);
    size_t px = d.n * 3, side = (size_t)ceil(sqrt((f64)px)), row = (side * 3 + 3) & ~(size_t)3;
    Buf b       = {0};
    u8 head[54] = {'B', 'M'};
    u32 size = (u32)(54 + 3 * side * side), w = (u32)side;
    memcpy(head + 2, &size, 4);
    head[10] = 54;
    head[14] = 40;
    memcpy(head + 18, &w, 4);
    memcpy(head + 22, &w, 4);
    head[26] = 1;
    head[28] = 24;
    buf_put(&b, head, sizeof head);
    buf_reserve(&b, row * side);
    memset(b.p + b.n, 0, row * side);
    for (size_t i = 0; i < d.n * 9; i++) {
        size_t bit = i % 9, p = i / 3, y = p / side, x = p % side;
        if (bit < 8 && ((u8)d.p[i / 9] >> (7 - bit) & 1))
            b.p[b.n + (side - 1 - y) * row + x * 3 + (2 - i % 3)] = (char)255;
    }
    b.n += row * side;
    sf_head(q, S("image/bmp"), SF_NOCACHE);
    bare_body(q, take_buf(q, &b));
}

H(h_sf_static_import) {
    static const char* const csp[][2] = {{"script-src-wildcard", "script-src * 'unsafe-inline'"},
                                         {"script-src-self", "script-src 'self' 'unsafe-inline'"},
                                         {"script-src-none", "script-src 'none'"},
                                         {"worker-src-wildcard", "worker-src *"},
                                         {"worker-src-self", "worker-src 'self'"},
                                         {"worker-src-none", "worker-src 'none'"}};
    if (sf_common(q))
        return;
    sf_head(q, S("application/javascript"), SF_NOCACHE);
    Str v = ARG("contentSecurityPolicy");
    if (v.p) {
        v     = unquote(q, v, false);
        Str h = ABSENT;
        for (size_t i = 0; i < ARRAY_LEN(csp); i++)
            if (str_eq(v, str_c(csp[i][0])))
                h = str_c(csp[i][1]);
        SET("Content-Security-Policy", h);
    }
    bare_body(q, pct(q, sf_template(q, "static-import.js.template"), 1,
                     (const char* const[]){"import_url"},
                     (Str[]){unquote(q, NEED("import_url"), false)}));
}

H(h_sf_referrer) {
    CTYPE("text/javascript");
    body(q, CAT(q, S("window.referrer = '"), or_(HDR("Referer"), S("")), S("'")));
}

H(h_sf_scope) {
    bool doc = q->row->a, rp;
    Str meta = S(""), error = S("");
    J* list = j_parse(q, ARGD("policyDeliveries", "[]"));
    sf_head(q, doc ? S("text/html") : S("text/javascript"), SF_NOCACHE);
    bare(q);
    for (J* d = list->kid; d; d = d->next) {
        Str t = j_text(j_get(d, S("deliveryType")), S("")), k = j_text(j_get(d, S("key")), S("")),
            v = j_text(j_get(d, S("value")), S(""));
        rp    = str_eq(k, S("referrerPolicy"));
        if (str_eq(t, S("meta"))) {
            if (!doc)
                error = S("<meta> cannot be used in WorkerGlobalScope");
            else if (rp)
                meta = CAT(q, meta, S("<meta name=\"referrer\" content=\""), v, S("\">"));
            else
                error = S("invalid delivery key");
        } else if (str_eq(t, S("http-rp"))) {
            if (rp)
                SET("Referrer-Policy", latin1(q, v));
            else if (!doc && str_eq(k, S("mixedContent")) && str_eq(v, S("opt-in")))
                SETL("Content-Security-Policy", "block-all-mixed-content");
            else if (!doc && str_eq(k, S("upgradeInsecureRequests")) && str_eq(v, S("upgrade")))
                SETL("Content-Security-Policy", "upgrade-insecure-requests");
            else
                error = doc ? S("invalid delivery key")
                            : CAT(q, S("invalid delivery key for http-rp: "), k);
        } else
            error = doc ? S("invalid deliveryType") : CAT(q, S("invalid deliveryType: "), t);
    }
    Str origin = arena_printf(&q->a, STR_FMT "://" STR_FMT ":%d", STR_ARG(q->scheme),
                              STR_ARG(q->hostname), q->port),
        common = CAT(q, origin, S("/common/security-features/resources/common.sub.js"));
    Str import = str_eq(ARGD("type", "classic"), S("classic"))
                     ? CAT(q, S("importScripts(\""), common, S("\");"))
                     : CAT(q, S("import \""), common, S("\";"));
    Str t      = file_or_fail(q, CAT(q, S("/common/security-features/scope/template/"),
                                doc ? S("document.html.template") : S("worker.js.template")));
    bare_body(q, pct(q, t, 4, (const char* const[]){"meta", "error", "scriptOrigin", "import"},
                     (Str[]){meta, error, origin, import}));
}

/**
 * Set the headers that every cookie handler sends.
 * @param q (Rq*)
 * @return (void)
 */
static void ck_headers(Rq* q) {
    CTYPE("application/json");
    ADDL("Access-Control-Allow-Credentials", "true");
    ADD("Access-Control-Allow-Origin", origin_or(q, S("*")));
    ADDL("Cache-Control", "no-cache");
    ADDL("Expires", "Fri, 01 Jan 1990 00:00:00 GMT");
}

/**
 * Return the request's cookies as an object.
 * @param q (Rq*)
 * @return (J*)
 */
static J* ck_json(Rq* q) {
    Cookies c = cookies_of(q);
    J* o      = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < c.v.n; i++)
        j_add(o, c.v.p[i].k, j_raw(q, unquote(q, c.v.p[i].v, false)));
    return o;
}

#define CK_OK BODYL("{\"success\": true}")

H(h_ck_cookie) {
    ck_headers(q);
    Str s = ARG("set"), loc = ARG("location");
    if (s.p) {
        Buf b = {0};
        latin1_to_utf8((const u8*)s.p, s.n, &b);
        J* j = j_parse(q, take_buf(q, &b));
        for (J* k = j->t == J_ARR ? j->kid : j; k; k = k->next)
            ADD("Set-Cookie", latin1(q, j_text(k, ABSENT)));
    }
    if (loc.p) {
        ADD("Location", loc);
        q->status = 302;
        BODYL("{\"redirect\": true}");
    } else
        CK_OK;
}

/**
 * Return a Set-Cookie value that expires a cookie.
 * @param q (Rq*)
 * @param name (Str)
 * @param secure (bool)
 * @return (Str)
 */
static Str drop_line(Rq* q, Str name, bool secure) {
    return CAT(q, name, S("=; max-age=0; path=/"), secure ? S("; secure") : S(""));
}

H(h_ck_drop) {
    ck_headers(q);
    Str n = ABSENT;
    need_get(q);
    for (size_t i = 0; i < q->get.n && !n.p; i++)
        if (str_eq(q->get.p[i].k, S("name")) && q->get.p[i].v.n)
            n = str_trim(q->get.p[i].v);
    if (!n.n) {
        q->status = 500;
        BODYL("{\"error\" : \"Empty or missing name parameter.\"}");
        return;
    }
    ADD("Set-Cookie", drop_line(q, n, q->c->ssl != NULL));
    CK_OK;
}

H(h_ck_drop_list) {
    ck_headers(q);
    for (Str rest = str_c(q->row->a), n; rest.n;) {
        cut(rest, S(" "), &n, &rest);
        bool sec = str_ends(n, S("!"));
        ADD("Set-Cookie", drop_line(q, str_sub(n, 0, n.n - sec), sec));
    }
    CK_OK;
}

H(h_ck_set_list) {
    ck_headers(q);
    if (q->row->b)
        CTYPE("text/html; charset=utf-8");
    for (Str rest = str_c(q->row->a), l, n, at; rest.n;) {
        cut(rest, S("\n"), &l, &rest);
        cut(l, S("|"), &n, &at);
        ADD("Set-Cookie",
            CAT(q, n, S("="), q->query, S("; "), replace(q, at, S("$H"), q->hostname)));
    }
    if (q->row->b)
        body(q, py_lit(q, "document = ", 0));
    else
        CK_OK;
}

H(h_ck_echo_json) {
    CTYPE("application/json");
    ADDL("Access-Control-Allow-Credentials", "true");
    if (HDR("Origin").p)
        ADD("Access-Control-Allow-Origin", HDR("Origin"));
    Cookies c = cookies_of(q);
    Str b     = S("{ ");
    for (size_t i = 0; i < c.v.n; i++)
        b = CAT(q, b, i ? S(",\"") : S("\""), c.v.p[i].k, S("\": \""),
                unquote(q, c.v.p[i].v, false), S("\""));
    body(q, CAT(q, b, S(" }")));
}

H(h_ck_img) {
    ck_headers(q);
    Str n = str_trim(NEED("name")), v = str_trim(NEED("value")), have = cookie(q, n);
    if (have.p && str_eq(unquote(q, have, false), v)) {
        CTYPE("image/gif");
        body(q, py_lit(q, "gif = ", 0));
    } else {
        q->status = 500;
        BODYL("{\"error\": {\"message\": \"The cookie's value did not match the given value.\"}}");
    }
}

H(h_ck_list) {
    ck_headers(q);
    body(q, j_dump(q, ck_json(q)));
}

H(h_ck_list_script) {
    ck_headers(q);
    SETL("Content-Type", "text/javascript");
    Cookies c = cookies_of(q);
    Str b     = S("self._cookies = [");
    for (size_t i = 0; i < c.v.n; i++)
        b = CAT(q, b, i ? S(", \"") : S("\""), c.v.p[i].k, S("\""));
    body(q, CAT(q, b, S("];\n")));
}

H(h_ck_post) {
    ck_headers(q);
    CTYPE("text/html; charset=utf-8");
    body(q, PCT(q, py_lit(q, "tmpl = ", 0), j_dump(q, ck_json(q))));
}

H(h_ck_redirect) {
    q->status = status_arg(q, 302);
    ck_headers(q);
    ADD("Location", NEED("location"));
    BODYL("");
}

H(h_ck_set_cookie) {
    time_t t = time(NULL);
    struct tm m;
    gmtime_r(&t, &m);
    Str ss = ARG("samesite"), o = HDR("Origin");
    CTYPE("application/json");
    ADD("Set-Cookie",
        CAT(q, NEED("name"), S("=1; Path="), NEED("path"),
            arena_printf(&q->a, "; Expires=09 Jun %d 10:18:14 GMT", m.tm_year + 1901),
            ss.n ? CAT(q, S(";SameSite="), ss) : S(""), HAS("secure") ? S(";Secure") : S("")));
    if (o.p && !str_eq(o, S("null"))) {
        ADD("Access-Control-Allow-Origin", o);
        ADDL("Access-Control-Allow-Credentials", "true");
    }
    BODYL("var dummy='value';");
}

H(h_ck_set) {
    ck_headers(q);
    ADD("Set-Cookie", unquote(q, q->query, false));
    CK_OK;
}

H(h_ck_path_echo) {
    CTYPE("text/plain");
    ADDL("Cache-Control", "no-store");
    ADDL("Access-Control-Allow-Origin", "*");
    body(q, or_(HDR("Cookie"), S("")));
}

H(h_ck_redirect_echo) {
    q->status = 302;
    SET("Location", CAT(q, NEED("location"), S("?cookies="), or_(HDR("Cookie"), S(""))));
}

H(h_ck_idn) {
    static const struct {
        const char *op, *name, *var;
    } t[] = {{"utf8-dot", "utf8-dot", "utf8_dot_subdomain"},
             {"wrong-utf8", "wrong-utf8", "wrong_utf8_subdomain"},
             {"punycode", "punycode", "punycode_subdomain"},
             {"wrong-punycode", "wrong-punycode", "wrong_punycode_subdomain"},
             {"invalid-byte", "invalid-byte", "invalid_byte_subdomain"}};

    Str host = or_(ARG("host"), S(""));
    bool did = false;
#define IDN(op, name, var, on)                                                                     \
    ADD("Set-Cookie", CAT(q, str_c(name), on ? S("=set;") : S("=unset;Max-Age=0;"),                \
                          py_lit(q, arena_printf(&q->a, "\n%s = ", var).p, 0), host))
    if (HAS("set-utf8")) {
        IDN(0, "utf8", "utf8_subdomain", true);
        BODYL("set");
    }
    for (size_t i = 0; i < ARRAY_LEN(t) && !did; i++)
        if (argz(q, CAT(q, S("set-"), str_c(t[i].op))).p) {
            IDN(0, t[i].name, t[i].var, true);
            BODYL("set");
            did = true;
        }
    if (!did && HAS("get")) {
        body(q, or_(HDR("Cookie"), S("no cookies")));
        did = true;
    }
    if (!did && HAS("delete-utf8")) {
        IDN(0, "utf8", "utf8_subdomain", false);
        BODYL("delete");
        did = true;
    }
    for (size_t i = 0; i < ARRAY_LEN(t) && !did; i++)
        if (argz(q, CAT(q, S("delete-"), str_c(t[i].op))).p) {
            IDN(0, t[i].name, t[i].var, false);
            BODYL("delete");
            did = true;
        }
    CTYPE("text/plain");
}

H(h_f_authentication) {
    Str u, p;
    auth_basic(q, &u, &p);
    if (str_eq(u, S("user")) && str_eq(p, S("password"))) {
        BODYL("Authentication done");
        return;
    }
    status_reason(q, 401, S("Unauthorized"));
    ADD("WWW-Authenticate", CAT(q, S("Basic realm=\""), ARGD("realm", "test"), S("\"")));
    BODYL("Please login with credentials 'user' and 'password'");
}

/**
 * Send chunks with pauses and then garbage instead of the last one.
 * @param q (Rq*)
 * @param delay (f64)
 * @param count (int)
 * @return (void)
 */
static void bad_chunks(Rq* q, f64 delay, int count) {
    SETL("Transfer-Encoding", "chunked");
    q->close = true;
    send_head(q);
    nap(q, delay);
    for (int i = 0; i < count && wr(q, S("a\r\nTEST_CHUNK\r\n")); i++)
        nap(q, delay);
    wr(q, S("garbage"));
}

H(h_f_bad_chunk) {
    f64 d = to_num(q, ARGD("ms", "1000")) / 1000;
    int n = to_int(q, ARGD("count", "50"));
    nap(q, d);
    bad_chunks(q, d, n);
}

H(h_x_bad_chunk) {
    nap(q, 0.1);
    SETL("Content-Type", "text/plain");
    SETL("X-Content-Type-Options", "nosniff");
    SETL("Connection", "close");
    bad_chunks(q, 0.1, 5);
}

H(h_f_cache) {
    Str inm = HDR("If-None-Match");
    if (inm.p && str_eq(inm, S("\"123abc\""))) {
        SETL("X-HTTP-STATUS", "304");
        q->status = 304;
        BODYL("");
        return;
    }
    SETL("ETag", "\"123abc\"");
    SETL("Content-Type", "text/plain");
    BODYL("lorem ipsum dolor sit amet");
}

H(h_f_clean_stash) { body(q, take(q, NEED("token")).p ? S("1") : S("0")); }

H(h_f_dump_auth) {
    Str acrh = or_(HDR("Access-Control-Request-Headers"), S("")), o = HDR("Origin");
    CTYPE("text/html");
    ADDL("Cache-Control", "no-cache");
    if (or_(ARG("strip_auth_header"), S("")).n && is_method(q, "OPTIONS") &&
        str_find(lower(q, acrh), S("authorization")) >= 0) {
        q->status = 500;
        BODYL("fail");
        return;
    }
    if (o.p) {
        ADD("Access-Control-Allow-Origin", o);
        ADDL("Access-Control-Allow-Credentials", "true");
    } else
        ADDL("Access-Control-Allow-Origin", "*");
    ADDL("Access-Control-Allow-Headers", "Authorization");
    body(q, or_(HDR("Authorization"), S("none")));
}

/**
 * Report method, length and type of the request in response headers.
 * @param q (Rq*)
 * @return (void)
 */
static void req_info(Rq* q) {
    ADD("X-Request-Method", q->method);
    ADD("X-Request-Content-Length", or_(HDR("Content-Length"), S("NO")));
    ADD("X-Request-Content-Type", or_(HDR("Content-Type"), S("NO")));
}

H(h_f_echo_content) {
    req_info(q);
    CTYPE("text/plain");
    body(q, q->body);
}

H(h_echo_escaped) {
    req_info(q);
    CTYPE("text/plain; charset=UTF-8");
    Buf b = {0};
    for (size_t i = 0; i < q->body.n; i++) {
        u8 c = (u8)q->body.p[i];
        if (c < 0x20 || c >= 0x7f)
            buf_printf(&b, "\\x%02x", c);
        else {
            if (c == '\\')
                buf_putc(&b, '\\');
            buf_putc(&b, (char)c);
        }
    }
    body(q, take_buf(q, &b));
}

H(h_f_echo_header_bytes) {
    CTYPE("text/plain");
    Buf b = {0};
    for (Str rest = NEED("headers"), n; rest.p;) {
        if (!cut(rest, S("|"), &n, &rest))
            rest = ABSENT;
        Str v = or_(hdrz(q, n), S(""));
        if (b.n)
            buf_putc(&b, '\n');
        buf_puts(&b, n);
        buf_puts(&b, S(": "));
        for (size_t i = 0; i < v.n; i++)
            buf_printf(&b, "%02x", (u8)v.p[i]);
    }
    body(q, take_buf(q, &b));
}

H(h_f_huge) {
    SETL("Content-type", "text/plain");
    SETL("Content-Length", "8589934592");
    SETL("Cache-Control", "max-age=86400");
    q->close = true;
    send_head(q);
    char* z = arena_alloc(&q->a, 1 << 20);
    for (int i = 0; i < 8192 && wr(q, str_n(z, 1 << 20)); i++) {
    }
}

H(h_f_infinite) {
    Str st = ARGD("stateKey", ""), ab = ARGD("abortKey", ""), dir = method_dir(q);
    if (st.n)
        put_over(q, st, S("open"), dir);
    SETL("Content-type", "text/plain");
    send_head(q);
    char dots[2048];
    memset(dots, '.', sizeof dots);
    wr(q, str_n(dots, sizeof dots));
    while (wr(q, S("."))) {
        if (ab.n && stash_take_at(q, ab, dir).n)
            break;
        if (!nap(q, 0.01))
            break;
    }
    if (st.n)
        put_over(q, st, S("closed"), dir);
}

H(h_f_inspect_headers) {
    Str list = ARG("headers"), n, exposed = S("");
    for (Str rest = list; rest.p;) {
        if (!cut(rest, S("|"), &n, &rest))
            rest = ABSENT;
        exposed = CAT(q, exposed, exposed.n ? S(", ") : S(""), S("x-request-"), n);
        Str v   = hdrz(q, n);
        if (v.p)
            addz(q, CAT(q, S("x-request-"), n), v);
    }
    if (HAS("cors")) {
        ADD("Access-Control-Allow-Origin", origin_or(q, S("*")));
        ADDL("Access-Control-Allow-Credentials", "true");
        ADDL("Access-Control-Allow-Methods", "GET, POST, HEAD");
        if (!list.p)
            fail(q, 500, "inspect-headers.py: cors without headers");
        ADD("Access-Control-Expose-Headers", exposed);
        Str all = ARG("allow_headers");
        if (!all.p) {
            all = S("");
            for (J* k = j_headers(q)->kid; k; k = k->next)
                all = CAT(q, all, all.n ? S(", ") : S(""), k->key);
        }
        ADD("Access-Control-Allow-Headers", all);
    }
    ADDL("content-type", "text/plain");
    BODYL("");
}

H(h_f_method) {
    if (HAS("cors")) {
        ADDL("Access-Control-Allow-Origin", "*");
        ADDL("Access-Control-Allow-Credentials", "true");
        ADDL("Access-Control-Allow-Methods", "GET, POST, PUT, FOO");
        ADDL("Access-Control-Allow-Headers", "x-test, x-foo");
        ADDL("Access-Control-Expose-Headers", "x-request-method");
    }
    ADD("x-request-method", q->method);
    static const char* const h[] = {"content-type", "content-length", "content-encoding",
                                    "content-language", "content-location"};
    for (size_t i = 0; i < ARRAY_LEN(h); i++)
        addz(q, CAT(q, S("x-request-"), str_c(h[i])), or_(hdrz(q, str_c(h[i])), S("NO")));
    body(q, q->body);
}

H(h_f_preflight_unterminated) {
    ADD("Access-Control-Allow-Origin", origin_or(q, S("*")));
    ADDL("Access-Control-Allow-Methods", "GET");
    ADDL("Access-Control-Allow-Headers", "x-preflight-test");
    ADDL("Access-Control-Max-Age", "0");
    CTYPE("text/plain");
    if (!is_method(q, "OPTIONS")) {
        BODYL("actual request");
        return;
    }
    send_head(q);
    char dots[1024];
    memset(dots, '.', sizeof dots);
    while (wr(q, str_n(dots, sizeof dots)) && nap(q, 0.01)) {
    }
}

H(h_f_preflight) {
    Str tok = or_(ARG("token"), S("")), had = tok.n ? take(q, tok) : ABSENT;
    J* st = had.p ? j_parse(q, had)
                  : j_parse(q, S("{\"crh\": \"\", \"pre\": \"0\", \"ref\": \"\", \"ua\": \"\", "
                                 "\"count\": 0, \"fail\": false}"));
#define ST(k) j_text(j_get(st, S(k)), S(""))
#define SAVE()                                                                                     \
    do {                                                                                           \
        if (tok.n)                                                                                 \
            put(q, tok, j_dump(q, st));                                                            \
    } while (0)
    Str o    = ARG("origin"), one;
    bool opt = is_method(q, "OPTIONS");
    CTYPE("text/plain");
    if (!opt && j_get(st, S("fail"))->t == J_TRUE)
        j_set(q, st, S("fail"), *j_bool(q, false));
    else if (!o.p)
        ADDL("Access-Control-Allow-Origin", "*");
    else
        for (Str rest = o; rest.p;) {
            if (!cut(rest, S(", "), &one, &rest))
                rest = ABSENT;
            ADD("Access-Control-Allow-Origin", one);
        }
    if (HAS("clear-stash")) {
        body(q, str_eq(ST("pre"), S("1")) ? S("1") : S("0"));
        return;
    }
    if (HAS("options-count")) {
        body(q, ST("count"));
        SAVE();
        return;
    }
    if (HAS("fail-next")) {
        j_set(q, st, S("fail"), *j_bool(q, true));
        SAVE();
        BODYL("1");
        return;
    }
    if (HAS("credentials"))
        ADDL("Access-Control-Allow-Credentials", "true");
    if (opt) {
        if (!HDR("Access-Control-Request-Method").p) {
            json_error(q, 400, S(""));
            BODYL("ERROR: No access-control-request-method in preflight!");
            return;
        }
        if (!str_eq(HDR("Accept"), S("*/*"))) {
            json_error(q, 400, S(""));
            BODYL("ERROR: Invalid access in preflight!");
            return;
        }
        if (HAS("control_request_headers"))
            j_set(q, st, S("crh"), *j_raw(q, HDR("Access-Control-Request-Headers")));
        if (HAS("max_age"))
            ADD("Access-Control-Max-Age", ARG("max_age"));
        if (HAS("allow_headers"))
            ADD("Access-Control-Allow-Headers", ARG("allow_headers"));
        if (HAS("allow_methods"))
            ADD("Access-Control-Allow-Methods", ARG("allow_methods"));
        q->status = to_int(q, ARGD("preflight_status", "200"));
        j_set(q, st, S("pre"), *j_utf8(q, S("1")));
        j_set(q, st, S("ref"), *j_raw(q, or_(HDR("Referer"), S(""))));
        j_set(q, st, S("ua"), *j_raw(q, or_(HDR("User-Agent"), S(""))));
        j_set(q, st, S("count"), *j_int(q, to_int(q, ST("count")) + 1));
        SAVE();
        BODYL("");
        return;
    }
    if (HAS("checkUserAgentHeaderInPreflight") &&
        !str_eq(or_(HDR("User-Agent"), S("")), latin1(q, ST("ua")))) {
        q->status = 400;
        BODYL("ERROR: No user-agent header in preflight");
        return;
    }
    ADDL("Access-Control-Expose-Headers",
         "x-did-preflight, x-control-request-headers, x-referrer, x-preflight-referrer, x-origin");
    ADD("x-did-preflight", ST("pre"));
    if (j_get(st, S("crh"))->t != J_NULL)
        ADD("x-control-request-headers", latin1(q, ST("crh")));
    ADD("x-preflight-referrer", latin1(q, ST("ref")));
    ADD("x-referrer", or_(HDR("Referer"), S("")));
    ADD("x-origin", or_(HDR("Origin"), S("")));
    SAVE();
    BODYL("");
}

H(h_f_redirect_empty) {
    q->status = to_int(q, ARGD("status", "302"));
    ADDL("Location", "");
    BODYL("");
}

H(h_f_redirect) {
    Str tok = or_(ARG("token"), S("")), had = tok.p && HAS("token") ? take(q, tok) : ABSENT,
        o = HDR("Origin"), loc = ARG("location"), rs;
    int count = had.p ? to_int(q, had) : 0;
    CTYPE("text/plain");
    ADDL("Cache-Control", "no-cache");
    ADDL("Pragma", "no-cache");
    if (o.p) {
        ADD("Access-Control-Allow-Origin", o);
        ADDL("Access-Control-Allow-Credentials", "true");
    } else
        ADDL("Access-Control-Allow-Origin", "*");
    if (is_method(q, "OPTIONS")) {
        if (HAS("allow_headers"))
            ADD("Access-Control-Allow-Headers", ARG("allow_headers"));
        if (!HAS("redirect_preflight")) {
            if (tok.n)
                put(q, tok, num(q, count));
            BODYL("");
            return;
        }
    }
    rs = ARG("redirect_status");
    if (!rs.p)
        rs = POST("redirect_status");
    int status = rs.p ? to_int(q, rs) : 302;
    count++;
    if (loc.p) {
        ptrdiff_t c = str_find_ch(loc, ':'), cut_ = str_find_ch(loc, '/');
        Str scheme = c > 0 && (cut_ < 0 || c < cut_) ? str_sub(loc, 0, (size_t)c) : S("");
        if (!HAS("simple") &&
            (!scheme.n || str_ieq(scheme, S("http")) || str_ieq(scheme, S("https"))))
            loc = CAT(q, loc, str_find_ch(loc, '?') >= 0 ? S("&") : S("?"),
                      urlencode_get(q, ABSENT), S("&count="), num(q, count));
        ADD("Location", loc);
    }
    if (HAS("redirect_referrerpolicy"))
        ADD("Referrer-Policy", ARG("redirect_referrerpolicy"));
    if (HAS("delay"))
        nap(q, to_num(q, ARG("delay")) / 1000);
    if (tok.n) {
        put(q, tok, num(q, count));
        if (HAS("max_count") && count > to_int(q, ARG("max_count"))) {
            q->rh.n = 0;
            body(q, num(q, count - 1));
            return;
        }
    }
    q->status = status;
    BODYL("");
}

H(h_f_script_header) {
    ADD("Content-type", NEED("mime"));
    body(q, str_eq(ARGD("content", ""), S("empty")) ? S("") : S("console.log('Script loaded')"));
}

H(h_f_stash_put) {
    if (is_method(q, "OPTIONS")) {
        SETL("Access-Control-Allow-Origin", "*");
        SETL("Access-Control-Allow-Methods", "*");
        SETL("Access-Control-Allow-Headers", "*");
        BODYL("done");
        return;
    }
    if (!HAS("disallow_cross_origin"))
        SETL("Access-Control-Allow-Origin", "*");
    else if (!str_eq(NEED("mode"), S("no-cors")))
        fail(q, 500, "stash-put.py: assertion");
    stash_put_at(q, NEED("key"), NEED("value"), method_dir(q));
    BODYL("done");
}

H(h_f_stash_take) {
    SETL("Access-Control-Allow-Origin", "*");
    Str v = stash_take_at(q, NEED("key"), method_dir(q));
    SETL("Content-Type", "application/json");
    body(q, j_dump(q, j_raw(q, v)));
}

H(h_f_stashed_chunk) {
    SETL("Content-Type", "application/octet-stream");
    SETL("Cache-Control", "no-store");
    send_head(q);
    char b[4096];
    for (int i = 0; i < 3; i++) {
        memset(b, 'A' + i, sizeof b);
        wr(q, str_n(b, sizeof b));
        nap(q, i < 2 ? 0.1 : 5);
    }
}

H(h_status) {
    status_reason(q, to_int(q, ARGD("code", "200")), ARGD("text", "OMG"));
    ADD("Content-Type", ARGD("type", ""));
    ADD("X-Request-Method", q->method);
    body(q, ARGD("content", ""));
}

/**
 * Send lines with a pause after each.
 * @param q (Rq*)
 * @param delay (f64)
 * @param count (int)
 * @return (void)
 */
static void trickle_lines(Rq* q, f64 delay, int count) {
    send_head(q);
    nap(q, delay);
    for (int i = 0; i < count && wr(q, S("TEST_TRICKLE\n")); i++)
        nap(q, delay);
}

H(h_f_trickle) {
    f64 d = to_num(q, ARGD("ms", "500")) / 1000;
    int n = to_int(q, ARGD("count", "50"));
    nap(q, d);
    if (!HAS("notype"))
        SETL("Content-type", "text/plain");
    trickle_lines(q, d, n);
}

H(h_x_trickle) {
    f64 d = to_num(q, ARGD("ms", "500")) / 1000;
    int n = to_int(q, ARGD("count", "50"));
    if (HAS("specifylength"))
        SET("Content-Length", num(q, n * 13));
    nap(q, d);
    SETL("Content-type", "text/plain");
    trickle_lines(q, d, n);
}

H(h_f_request_cache) {
    Str tok = NEED("token"), tag = or_(ARG("tag"), S("")), date = ARG("date"), v,
        inm = HDR("If-None-Match"), ims = HDR("If-Modified-Since");
    if (HAS("querystate")) {
        SETL("Content-Type", "text/plain");
        body(q, or_(take(q, tok), S("null")));
        return;
    }
    if (tag.n)
        tag = CAT(q, S("\""), tag, S("\""));
    Str had = take(q, tok);
    J *list = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT), *st = j_new(q, J_OBJ, ABSENT);
    static const char* const names[] = {"If-None-Match", "If-Modified-Since", "Pragma",
                                        "Cache-Control"};
    if (!HAS("ignore"))
        for (size_t i = 0; i < 4; i++)
            if ((v = hdrz(q, str_c(names[i]))).n)
                j_add(st, str_c(names[i]), j_raw(q, v));
    put(q, tok, j_dump(q, j_add(list, ABSENT, st)));
    if (tag.n)
        SET("ETag", tag);
    else if (or_(date, S("")).n)
        SET("Last-Modified", date);
    if ((v = ARG("expires")).n)
        SET("Expires", v);
    if ((v = ARG("vary")).n)
        SET("Vary", v);
    if ((v = ARG("cache_control")).n)
        SET("Cache-Control", v);
    SETL("Access-Control-Allow-Origin", "*");
    if ((v = ARG("redirect")).n) {
        SET("Location", v);
        status_reason(q, 302, S("Redirect"));
        BODYL("");
        return;
    }
    if ((inm.p && tag.n && str_eq(inm, tag)) || (ims.p && date.p && str_eq(ims, date))) {
        q->status = 304;
        BODYL("");
        return;
    }
    SETL("Content-Type", "text/plain");
    if (HAS("content"))
        body(q, ARG("content"));
}

H(h_partition_key) {
    SETL("Cache-Control", "no-store");
    SETL("Content-Type", "text/plain");
    Str dis = ARG("dispatch"), id = ARG("uuid"), pid = ARG("partition_id");
    bool failed = false;
    int reqs = 0, conns = 0;
    if (!or_(dis, S("")).n || !or_(id, S("")).n || !or_(pid, S("")).n) {
        status_reason(q, 404, S("Not found"));
        BODYL("Invalid query parameters");
        return;
    }
    if (!str_eq(ARGD("nocheck_partition", ""), S("True"))) {
        Str addr = arena_printf(&q->a, "a%d|%d", q->c->peer_port, q->port);
        stash_lock(q);
        Str had = take(q, id);
        J *st   = had.p ? j_parse(q, had)
                        : j_parse(q, S("{\"failed\": false, \"reqs\": 0, \"conns\": 0}")),
          *seen = j_get(st, addr);
        reqs    = to_int(q, j_text(j_get(st, S("reqs")), S("0"))) + 1;
        j_set(q, st, S("reqs"), *j_int(q, reqs));
        if (seen) {
            if (!str_eq(latin1(q, seen->s), pid))
                j_set(q, st, S("failed"), *j_bool(q, true));
        } else {
            conns = to_int(q, j_text(j_get(st, S("conns")), S("0"))) + 1;
            j_set(q, st, S("conns"), *j_int(q, conns));
        }
        j_set(q, st, addr, *j_raw(q, pid));
        failed = j_get(st, S("failed"))->t == J_TRUE;
        put(q, id, j_dump(q, st));
        stash_unlock(q);
    }
    if (or_(HDR("Origin"), S("")).n)
        set_cors(q);
    if (is_method(q, "OPTIONS")) {
        SETL("Access-Control-Allow-Methods", "GET");
        SETL("Access-Control-Allow-Headers", "header-to-force-cors");
        SETL("Access-Control-Max-Age", "86400");
        BODYL("Preflight request");
        return;
    }
    if (str_eq(dis, S("fetch_file"))) {
        Str so = ARGD("subresource_origin", ""), rel = ARGD("path", ""),
            cr = ARGD("include_credentials", ""), oo = ARGD("other_origin", "");
        if (!so.n || !rel.n || !cr.n) {
            status_reason(q, 404, S("Not found"));
            BODYL("Invalid query parameters");
            return;
        }
        Str f    = try_file(q, CAT(q, S("/"), rel)),
            tail = CAT(q, q->dpath, S("?partition_id="), pid, S("&uuid="), id,
                       S("&subresource_origin="), so, S("&include_credentials="), cr);
        if (!f.p) {
            status_reason(q, 404, S("Not found"));
            BODYL("Invalid path");
            return;
        }
        if (str_eq(ARGD("sandbox", ""), S("true")))
            SETL("Content-Security-Policy", "sandbox allow-scripts");
        f = replace(q, f, S("SUBRESOURCE_PREFIX:"), CAT(q, so, tail));
        if (oo.n)
            f = replace(q, f, S("OTHER_PREFIX:"), CAT(q, oo, tail));
        SET("Content-Type", guess_type(rel));
        body(q, f);
    } else if (str_eq(dis, S("check_partition"))) {
        status_reason(q, to_int(q, ARGD("status", "200")), S("OK"));
        if (failed)
            BODYL("Multiple partition IDs used on a socket");
        else
            body(q, ARGD("addcounter", "").n
                        ? arena_printf(
                              &q->a, "ok. Request was sent %d times. %d connections were created.",
                              reqs, conns)
                        : S("ok"));
    } else if (str_eq(dis, S("clean_up"))) {
        take(q, id);
        body(q, failed ? S("Test failed, but cleanup completed.") : S("cleanup complete"));
    } else {
        q->status = 404;
        body(q, CAT(q, S("Unrecognized dispatch parameter: "), dis));
    }
}

H(h_content_disposition) {
    SETL("content-type", "text/plain");
    EACH_ARG("value", v) ADD("content-disposition", v);
    BODYL("Test.\n");
}

H(h_bad_encoding) {
    addz(q, S("Content-Encoding"), str_c(q->row->a));
    body(q, str_c(q->row->b));
}

H(h_raw_length) {
    wr(q,
       CAT(q,
           S("HTTP/1.1 200 OK\r\nContent-Type: text/plain;charset=UTF-8\r\nConnection: close\r\n"),
           NEED("length"), S("\r\n\r\nFact: this is really forty-two bytes long.")));
}

H(h_raw_ctype) {
    Str c = ARGD("content", "<b>hi</b>\n"), h = S("");
    bool one = HAS("single_header");
    EACH_ARG("value", v)
    h = one ? CAT(q, h, h.n ? S(", ") : S(""), v) : CAT(q, h, S("Content-Type: "), v, S("\r\n"));
    if (one)
        h = CAT(q, S("Content-Type: "), h, S("\r\n"));
    wr(q, CAT(q, S("HTTP/1.1 200 OK\r\nX-Content-Type-Options: nosniff\r\n"), h,
              S("Content-Length: "), num(q, (i64)c.n), S("\r\nConnection: close\r\n\r\n"), c));
}

H(h_raw_nosniff) {
    wr(q, CAT(q,
              S("HTTP/1.1 220 YOU HAVE NO POWER HERE\r\nContent-Length: 22\r\nConnection: "
                "close\r\nContent-Type: x/x\r\n"),
              NEED("nosniff"), S("\r\n\r\n// nothing to see here")));
}

H(h_raw_message) { wr(q, NEED("message")); }

H(h_raw_status) { wr(q, CAT(q, S("HTTP/1.1 "), NEED("input"), S("\nheader-parsing: is sad\n"))); }

/**
 * Send a body with only a length and, unless absent, a type.
 * @param q (Rq*)
 * @param type (Str)
 * @param d (Str)
 * @return (void)
 */
static void bare_typed(Rq* q, Str type, Str d) {
    bare(q);
    SET("content-length", num(q, (i64)d.n));
    if (type.p)
        SET("content-type", type);
    bare_body(q, d);
}

H(h_sniffable) { bare_typed(q, NEED("type"), NEED("body")); }

H(h_corp) {
    ADD("Cross-Origin-Resource-Policy", NEED("corp"));
    if (HDR("Origin").p)
        ADD("Access-Control-Allow-Origin", HDR("Origin"));
    body(q, str_c(q->row->b));
}

H(h_corp_iframe) {
    CTYPE("text/html");
    ADD("Cross-Origin-Resource-Policy", NEED("corp"));
    body(q, py_lit(q, "return 200, headers, ", 0));
}

H(h_corp_image) {
    Str d = file_or_fail(q, S("green.png"));
    if (HAS("corp"))
        SET("cross-origin-resource-policy", ARG("corp"));
    if (HAS("acao"))
        SET("access-control-allow-origin", ARG("acao"));
    bare_typed(q, ARG("type"), d);
}

H(h_corp_redirect) {
    q->status = 302;
    ADD("Location", NEED("redirectTo"));
    if (HAS("corp"))
        ADD("Cross-Origin-Resource-Policy", ARG("corp"));
    BODYL("");
}

H(h_nul_header) {
    addz(q, S("Content-Type"), str_c(q->row->a));
    addz(q, S("Custom"), str_n("\0", 1));
    body(q, str_c(q->row->b));
}

H(h_cached_pragma) {
    SETL("X-XSS-Protection", "0");
    SETL("Content-Type", "text/html");
    setz(q, S("Cache-Control"), str_c(q->row->a));
    SETL("Pragma", "no-cache");
    body(q, CAT(q, S("Token: "), uuid4(q)));
}

H(h_http_cache) {
    Str dis = ARGD("dispatch", ""), id = ARGD("uuid", ""), v;
    SETL("Access-Control-Allow-Credentials", "true");
    if (is_method(q, "OPTIONS")) {
        SET("Access-Control-Allow-Origin", origin_or(q, S("*")));
        SETL("Access-Control-Allow-Methods", "GET");
        SET("Access-Control-Allow-Headers", or_(HDR("Access-Control-Request-Headers"), S("*")));
        SETL("Access-Control-Max-Age", "86400");
        BODYL("Preflight request");
        return;
    }
    if (!id.n) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("UUID not found");
        return;
    }
    if (str_eq(dis, S("state"))) {
        SETL("Content-Type", "text/plain");
        body(q, or_(take(q, id), S("null")));
        return;
    }
    if (!str_eq(dis, S("test"))) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("Fallthrough");
        return;
    }
    Str had  = take(q, id);
    J *state = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT),
      *reqs  = j_try(q, b64_decode(q, or_(HDR("Test-Requests"), S(""))));
    int n    = 0;
    if (!reqs || reqs->t != J_ARR) {
        q->status = 400;
        SETL("Content-Type", "text/plain");
        BODYL("No or bad Test-Requests request header");
        return;
    }
    J* cfg = reqs->kid;
    for (J* k = state->kid; k; k = k->next) {
        n++;
        if (cfg)
            cfg = cfg->next;
    }
    if (!cfg)
        fail(q, 500, "http-cache.py: more requests than configured");
    if (cfg->t != J_OBJ || !cfg->kid) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("Config not found");
        return;
    }
    J *noted = j_new(q, J_OBJ, ABSENT), *rh = j_get(cfg, S("response_headers"));
    f64 now = wall_ms() / 1000, d;
    for (J* h = rh ? rh->kid : NULL; h; h = h->next) {
        if (!h->kid || !h->kid->next)
            continue;
        Str name = h->kid->s, low = lower(q, name);
        J* val = h->kid->next;
        v      = j_text(val, S(""));
        if (str_eq(low, S("location")) || str_eq(low, S("content-location")))
            v = v.n ? CAT(q, q->url, S("&target="), v) : q->url;
        if (val->t == J_NUM && parse_num(v, &d) &&
            (str_eq(low, S("date")) || str_eq(low, S("expires")) ||
             str_eq(low, S("last-modified"))))
            v = rq_date(q, (time_t)(now + d));
        setz(q, latin1(q, name), latin1(q, v));
        if (str_eq(low, S("content-type")) || str_eq(low, S("access-control-allow-origin")) ||
            str_eq(low, S("last-modified")) || str_eq(low, S("etag")))
            j_set(q, noted, low, *j_utf8(q, v));
    }
    J* st = j_new(q, J_OBJ, ABSENT);
    j_add(st, S("now"), j_new(q, J_NUM, arena_printf(&q->a, "%.6f", now)));
    j_add(st, S("request_method"), j_utf8(q, q->method));
    j_add(st, S("request_headers"), j_headers(q));
    j_add(st, S("response_headers"), noted);
    put(q, id, j_dump(q, j_add(state, ABSENT, st)));
    n++;
    if (!j_get(noted, S("access-control-allow-origin")))
        SETL("Access-Control-Allow-Origin", "*");
    if (!j_get(noted, S("content-type")))
        SETL("Content-Type", "text/plain");
    SET("Server-Request-Count", num(q, n));
    J* rs      = j_get(cfg, S("response_status"));
    int code   = 200;
    Str phrase = S("OK");
    if (rs && rs->kid && rs->kid->next) {
        code   = to_int(q, rs->kid->s);
        phrase = j_text(rs->kid->next, S(""));
    }
    if (str_ends(j_text(j_get(cfg, S("expected_type")), S("")), S("validated"))) {
        J* ref = j_get(state->kid, S("response_headers"));
        Str lm = j_text(j_get(ref, S("last-modified")), S("")),
            et = j_text(j_get(ref, S("etag")), S(""));
        if ((lm.n && str_eq(or_(HDR("If-Modified-Since"), S("")), latin1(q, lm))) ||
            (et.n && str_eq(or_(HDR("If-None-Match"), S("")), latin1(q, et)))) {
            code   = 304;
            phrase = S("Not Modified");
        }
        if (code != 304) {
            code   = 999;
            phrase = S("304 Not Generated");
        }
    }
    status_reason(q, code, phrase);
    J* rb = j_get(cfg, S("response_body"));
    body(q, code == 204 || code == 304 ? S("") : rb ? j_text(rb, S("")) : id);
}

H(h_securedimage) {
    Str a = HDR("Authorization");
    if (!a.p) {
        q->status = 401;
        SETL("WWW-Authenticate", "Basic");
        return;
    }
    if (!str_eq(a, S("Basic dGVzdHVzZXI6dGVzdHBhc3M="))) {
        json_error(q, 403, CAT(q, S("Invalid username or password - "), a));
        return;
    }
    q->status = 301;
    SET("Location",
        replace(q, q->url, S("fetch/http-cache/resources/securedimage.py"), S("images/green.png")));
}

H(h_lna_target) {
    Str mode = ARGD("final-headers", ""), f = ARG("file"), b = ARG("body");
    if (str_eq(mode, S("cors")) || str_eq(mode, S("cors+sw"))) {
        ADD("Access-Control-Allow-Methods", q->method);
        ADDL("Access-Control-Allow-Origin", "*");
        if (mode.n > 4)
            ADDL("Access-Control-Allow-Headers", "Service-Worker");
    }
    if (str_eq(mode, S("navigation"))) {
        ADD("Access-Control-Allow-Methods", q->method);
        ADD("Access-Control-Allow-Origin", HDR("Origin"));
        ADDL("Access-Control-Allow-Credentials", "true");
    }
    if (HAS("redirect")) {
        q->status = 301;
        ADD("Location", ARG("redirect"));
        BODYL("");
        return;
    }
    if (HAS("mime-type"))
        ADD("Content-Type", ARG("mime-type"));
    if (ARGD("is-loaded-in-fenced-frame", "").n)
        ADDL("Supports-Loading-Mode", "fenced-frame");
    if (!f.p) {
        body(q, b.n ? b : S("success"));
        return;
    }
    f = file_or_fail(q, f);
    body(q, ARGD("random-js-prefix", "").n ? CAT(q,
                                                 arena_printf(&q->a, "// Random value: %u\n\n",
                                                              arc4random_uniform(1000000000)),
                                                 f)
                                           : f);
}

H(h_nosniff_css) {
    SETL("x-content-type-options", "nosniff");
    bool re   = HDR("If-Modified-Since").p;
    q->status = re ? 304 : 200;
    bare_typed(q, ARG("type"), re ? S("") : S("/* nothing to see here */"));
}

H(h_nosniff_image) {
    Str t = ARG("type"),
        d = file_or_fail(q, t.p && str_find(t, S("svg")) >= 0 ? S("/images/green-96x96.svg")
                                                              : S("/images/blue96x96.png"));
    SETL("x-content-type-options", "nosniff");
    bare_typed(q, t, d);
}

H(h_nosniff_js) {
    Str t = ARG("type");
    SETL("x-content-type-options", "nosniff");
    bare_typed(q, t,
               CAT(q, S("// nothing to see here\n"),
                   str_eq(ARGD("outcome", "f"), S("f"))
                       ? CAT(q, S("log('FAIL: "), or_(t, S("Content-Type missing")), S("')"))
                       : S("p()")));
}

H(h_nosniff_worker) {
    SETL("x-content-type-options", "nosniff");
    bare_typed(q, ARG("type"), S("// nothing to see here\nthis.postMessage('hi')"));
}

H(h_orb_ping) {
    Str id = NEED("id");
    if (!is_method(q, "POST")) {
        CTYPE("application/json");
        ADDL("Cache-Control", "no-store");
        body(q, or_(take(q, id), S("null")));
        return;
    }
    J* o = j_new(q, J_OBJ, ABSENT);
    j_add(o, S("method"), j_utf8(q, q->method));
    j_add(o, S("contentType"), j_raw(q, or_(HDR("Content-Type"), S(""))));
    j_add(o, S("body"), j_raw(q, q->body));
    j_add(o, S("pingTo"), j_raw(q, or_(HDR("Ping-To"), S(""))));
    put(q, id, j_dump(q, o));
    q->status = to_int(q, NEED("status"));
    ADD("Content-Type", NEED("type"));
    ADDL("X-Content-Type-Options", "nosniff");
    ADDL("Cache-Control", "no-store");
    body(q, q->status != 204 ? S("{\"ping\": true}") : S(""));
}

H(h_origin_stash) {
    Str key = NEED("stash"), had = take(q, key), loc = ARG("location");
    bool js = HAS("dummyJS");
    if (HAS("dump")) {
        SETL("Content-Type", "application/json");
        body(q, or_(had, S("null")));
        return;
    }
    J* l = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT);
    put(q, key, j_dump(q, j_add(l, ABSENT, j_raw(q, origin_or(q, S("no Origin header"))))));
    if (loc.p) {
        q->status = 308;
        SET("Location", js ? CAT(q, loc, S("&dummyJS")) : loc);
        return;
    }
    SETL("Content-Type", "text/html");
    SETL("Access-Control-Allow-Origin", "*");
    body(q,
         js ? S("console.log('dummy JS')")
            : S("<meta "
                "charset=utf-8>\n<body><script>parent.postMessage('loaded','*')</script></body>"));
}

H(h_origin_policy) {
    if (HAS("referrerPolicy"))
        SET("Referrer-Policy", ARG("referrerPolicy"));
    SETL("Content-Type", "text/html");
    BODYL("<meta charset=utf-8>\n<body><script>parent.postMessage('action','*')</script></body>");
}

/**
 * Parse "bytes=a-b", where either may be empty. false: it is something else.
 * @param h (Str)
 * @param a (Str*)
 * @param b (Str*)
 * @return (bool)
 */
static bool range_of(Str h, Str* a, Str* b) {
    if (!str_starts(h, S("bytes=")) || !cut(str_sub(h, 6, h.n), S("-"), a, b))
        return false;
    for (size_t i = 0; i < a->n; i++)
        if (!ch_digit(a->p[i]))
            return false;
    for (size_t i = 0; i < b->n; i++)
        if (!ch_digit(b->p[i]))
            return false;
    return true;
}

H(h_long_wav) {
    const Str at    = S("/fetch/range/");
    const u32 total = 8000 * 300;
    Str r = or_(HDR("Range"), S("")), rk = ARGD("range-received-key", ""),
        ak = ARGD("accept-encoding-key", ""), a, b;
    i64 lo = 0, left = total;
    if (is_method(q, "OPTIONS")) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("Preflight not accepted");
        return;
    }
    SETL("Content-Type", "audio/wav");
    SETL("Accept-Ranges", "bytes");
    SETL("Cache-Control", "no-cache");
    SET("Access-Control-Allow-Origin", origin_or(q, S("")));
    if (rk.n && r.n)
        put_over(q, rk, S("range-header-received"), at);
    if (ak.n)
        put_over(q, ak, or_(HDR("Accept-Encoding"), S("")), at);
    u8 wav[44]         = "RIFF....WAVEfmt ";
    const u32 w32[][2] = {{4, 36 + total}, {16, 16}, {24, 8000}, {28, 8000}, {40, total}};
    const u16 w16[][2] = {{20, 1}, {22, 1}, {32, 1}, {34, 8}};
    for (size_t i = 0; i < ARRAY_LEN(w32); i++)
        memcpy(wav + w32[i][0], &w32[i][1], 4);
    for (size_t i = 0; i < ARRAY_LEN(w16); i++)
        memcpy(wav + w16[i][0], &w16[i][1], 2);
    memcpy(wav + 36, "data", 4);
    if (range_of(r, &a, &b)) {
        q->status = 206;
        lo        = to_int(q, a);
        i64 hi    = b.n ? to_int(q, b) : 0;
        left      = hi ? hi + 1 - lo : (i64)total - lo;
        SET("Content-Range", arena_printf(&q->a, "bytes %lld-%lld/%u", (long long)lo,
                                          (long long)(hi ? hi : (i64)total - 1), total));
    }
    if (left < 0)
        fail(q, 500, "long-wav.py: bad range");
    SET("Content-Length", num(q, left));
    send_head(q);
    if (lo < 44) {
        Str h = str_n((char*)wav + lo, (size_t)MIN(44 - lo, left));
        wr(q, h);
        left -= (i64)h.n;
    }
    char z[8000] = {0};
    while (left > 0) {
        i64 k = MIN(left, 8000);
        left -= k;
        if (!wr(q, str_n(z, (size_t)k)) || !nap(q, 0.5))
            break;
    }
    if (left > 0)
        q->close = true;
}

H(h_partial_script) {
    int off = to_int(q, ARGD("pretend-offset", "0"));
    Str t = ARGD("type", "text/plain"), d = str_eq(t, S("image/png"))
                                                ? py_lit(q, "png_data = ", 0)
                                                : S("self.scriptExecuted = true;");
    int n = (int)d.n;
    if (ARGD("require-range", "").n && !or_(HDR("Range"), S("")).n) {
        json_error(q, 412, S("Range header required"));
        return;
    }
    SET("Content-Type", t);
    SETL("Accept-Ranges", "bytes");
    SETL("Cache-Control", "no-cache");
    SET("Content-Length", num(q, n));
    body(q, d);
    if (ARGD("range-not-satisfiable", "").n) {
        q->status = 416;
        SET("Content-Range", arena_printf(&q->a, "bytes */%d", off + n));
    } else {
        q->status = 206;
        SET("Content-Range", arena_printf(&q->a, "bytes %d-%d/%d", off, off + n - 1, off + n));
    }
}

H(h_partial_text) {
    int total = to_int(q, ARGD("length", "100"));
    Str t = ARGD("type", "text/plain"), r = or_(HDR("Range"), S("")), a, b;
    int lo = 0, hi = total;
    if (total < 0 || total > 1 << 28)
        fail(q, 500, "partial-text.py: bad length");
    if (r.n) {
        if (!range_of(r, &a, &b))
            fail(q, 500, "partial-text.py: bad range");
        lo = to_int(q, a);
        if (b.n)
            hi = to_int(q, b);
        if (hi - lo <= 0 || hi > total) {
            json_error(q, 416, S("Range Not Satisfiable"));
            SET("Content-Type", t);
            return;
        }
        q->status = to_int(q, ARGD("partial", "206"));
        SETL("Accept-Ranges", "bytes");
        SET("Content-Range", arena_printf(&q->a, "bytes %d-%d/%d", lo, hi, total));
    }
    char* z = arena_alloc(&q->a, (size_t)(hi - lo) + 1);
    memset(z, '0', (size_t)(hi - lo));
    SET("Content-Type", t);
    SETL("Cache-Control", "no-cache");
    SET("Content-Length", num(q, hi - lo));
    body(q, str_n(z, (size_t)(hi - lo)));
}

H(h_range_take) {
    Str v = stash_take_at(q, NEED("key"), S("/fetch/range/"));
    SETL("Content-Type", "application/json");
    body(q, j_dump(q, j_raw(q, v)));
}

H(h_aged_video) {
    Str d = file_or_fail(q, S("/media/sine440.mp3")), a = S(""), b = S("");
    bool r = range_of(or_(HDR("Range"), S("")), &a, &b);
    i64 lo = 0, hi = (i64)d.n;
    f64 v;
    if (r) {
        if (parse_num(a, &v))
            lo = (i64)v;
        if (parse_num(b, &v) && v > 0)
            hi = (i64)v;
        q->status = 206;
        ADD("Content-Range",
            arena_printf(&q->a, "bytes %lld-%lld/%zu", (long long)lo, (long long)hi, d.n));
        ADDL("Accept-Ranges", "bytes");
        ADDL("ETag", "\"sine440-v1\"");
        d = str_sub(d, (size_t)lo, (size_t)hi + 1);
    } else if (HDR("If-Modified-Since").n || HDR("If-Not-Match").n) {
        q->status = 304;
        hi        = 0;
        d         = S("");
    } else {
        ADDL("Age", "86400");
        ADDL("Expires", "Wed, 21 Oct 2015 07:28:00 GMT");
        ADDL("Last-Modified", "Wed, 21 Oct 2015 07:28:00 GMT");
        ADDL("ETag", "\"sine440-v1\"");
    }
    ADD("Content-Length", num(q, hi - lo));
    CTYPE("audio/mp3");
    body(q, d);
}

H(h_video_range) {
    Str d = file_or_fail(q, S("/media/sine440.mp3")), a = ABSENT, b = ABSENT;
    J* rw  = j_parse(q, ARGD("rewrites", "[]"));
    bool r = or_(HDR("Range"), S("")).n, over = false;
    if (r)
        range_of(HDR("Range"), &a, &b);
    int st = r ? 206 : 200;
    f64 v;
    i64 lo = 0, hi = (i64)d.n;
    for (J* w = rw->kid; w; w = w->next) {
        J *rq = j_get(w, S("request")), *rs = j_get(w, S("response")), *s = j_get(w, S("status"));
        if (!rq || !rq->kid || !rq->kid->next)
            continue;
        Str x = j_text(rq->kid, S("")), y = j_text(rq->kid->next, S(""));
        if (!(str_eq(x, S("*")) || (a.p && str_eq(a, x))) ||
            !(str_eq(y, S("*")) || (b.p && str_eq(b, y))))
            continue;
        if (rs && rs->kid && rs->kid->next) {
            a    = j_text(rs->kid, ABSENT);
            b    = j_text(rs->kid->next, ABSENT);
            over = true;
        }
        if (s)
            st = to_int(q, j_text(s, S("200")));
    }
    if (st == 200 && !over)
        a = b = ABSENT;
    if (a.n && parse_num(a, &v))
        lo = (i64)v;
    if (b.n && parse_num(b, &v) && v > 0)
        hi = (i64)v;
    q->status = st;
    if (st == 206) {
        ADD("Content-Range",
            arena_printf(&q->a, "bytes %lld-%lld/%zu", (long long)lo, (long long)hi - 1, d.n));
        ADDL("Accept-Ranges", "bytes");
    }
    CTYPE("audio/mp3");
    ADD("Content-Length", num(q, hi - lo));
    ADDL("Cache-Control", "no-cache");
    body(q, str_sub(d, (size_t)MAX(lo, 0), (size_t)MAX(lo, 0) + (size_t)MAX(hi, 0)));
}

H(h_found_post) {
    if (is_method(q, "POST")) {
        bare(q);
        q->status = 302;
        SET("Location", q->url);
        bare_body(q, S(""));
        return;
    }
    CTYPE("text/plain");
    body(q, is_method(q, "GET") ? S("OK") : S("FAIL"));
}

/**
 * Count requests with this token. true: this one only asked for the count, and is answered.
 * @param q (Rq*)
 * @param count (int*)
 * @return (bool)
 */
static bool stale_count(Rq* q, int* count) {
    Str tok    = NEED("token");
    bool query = HAS("query");
    f64 v      = 0;
    stash_lock(q);
    Str had = take(q, tok);
    if (had.p)
        parse_num(had, &v);
    *count = (int)v + !query;
    if (!query || *count < 2)
        put(q, tok, num(q, *count));
    stash_unlock(q);
    if (query) {
        ADD("Count", num(q, *count));
        BODYL("");
    }
    return query;
}

H(h_stale_css) {
    int n;
    if (stale_count(q, &n))
        return;
    CTYPE("text/css");
    ADDL("Cache-Control", "private, max-age=0, stale-while-revalidate=60");
    body(q, n > 1 ? S("body { background: rgb(255, 0, 0); }")
                  : S("body { background: rgb(0, 128, 0); }"));
}

H(h_stale_image) {
    int n;
    if (stale_count(q, &n))
        return;
    Str d = file_or_fail(q, n > 1 ? S("/images/green-256x256.png") : S("/images/green-16x16.png"));
    SETL("Cache-Control", "private, max-age=0, stale-while-revalidate=60");
    bare_typed(q, S("image/png"), d);
}

H(h_stale_script) {
    int n;
    if (stale_count(q, &n))
        return;
    char id[20];
    for (int i = 0; i < 20; i++)
        id[i] = (char)('a' + arc4random_uniform(26));
    CTYPE("text/javascript");
    ADDL("Cache-Control", "private, max-age=0, stale-while-revalidate=60");
    Str s = arena_str(&q->a, str_n(id, 20));
    ADD("Unique-Id", s);
    body(q, CAT(q, S("report('"), s, S("')")));
}

H(h_cd_clear) {
    SET("Clear-Site-Data", CAT(q, S("\""), NEED("directive"), S("\"")));
    BODYL("OK");
}

H(h_cd_compressed) {
    ADDL("Access-Control-Allow-Origin", "*");
    CTYPE("text/plain");
    ADDL("Vary", "available-dictionary,accept-encoding");
    if (HAS("cacheable"))
        ADDL("Cache-Control", "max-age=3600");
    Str e = ARG("content_encoding"), d = S("");
    bool big = HAS("large"), b = str_eq(e, S("dcb")), z = str_eq(e, S("dcz"));
    if (e.p)
        ADD("Content-Encoding", e);
    if (b || z)
        d = py_lit(q,
                   b     ? (big ? "\n    large_dcb_data = " : "\n    dcb_data = ")
                   : big ? "\n    large_dcz_data = "
                         : "\n    dcz_data = ",
                   0);
    if (HAS("hash_mismatch") && d.n > 40) {
        char zero[32] = {0};
        size_t o      = b ? 4 : 8;
        d             = CAT(q, str_sub(d, 0, o), str_n(zero, 32), str_sub(d, o + 32, d.n));
    }
    body(q, d);
}

H(h_cd_echo) {
    SETL("Access-Control-Allow-Origin", "*");
    Str r = j_dump(q, j_headers(q)), cb = ARG("callback");
    body(q, cb.p ? CAT(q, cb, S("("), r, S(");")) : r);
}

H(h_cd_neterror) {
    q->status = 302;
    SETL("Location", "about:blank");
}

H(h_cd_register) {
    SETL("Access-Control-Allow-Origin", "*");
    Str c = ARGD("content", "This is a test dictionary.\n"), t = ARG("save_header"),
        pt = ARG("get_previous_header"), u = ARG("use-as-dictionary"), e = ARG("content_encoding");
    if (t.p)
        put(q, t, j_dump(q, j_headers(q)));
    if (pt.p) {
        Str had = take(q, pt);
        body(q, had.p ? CAT(q, S("{\"headers\": "), had, S("}")) : S("{}"));
        return;
    }
    if (!u.p) {
        u = CAT(q, S("match=\""), ARGD("match", "/fetch/compression-dictionary/resources/*"),
                S("\""));
        if (HAS("id"))
            u = CAT(q, u, S(", id=\""), ARG("id"), S("\""));
        if (HAS("type"))
            u = CAT(q, u, S(", type="), ARG("type"));
        if (HAS("match-dest"))
            u = CAT(q, u, S(", match-dest="), ARG("match-dest"));
        if (HAS("extra-header-option"))
            u = CAT(q, u, S(", "), ARG("extra-header-option"));
    }
    SET("Use-As-Dictionary", u);
    SET("Cache-Control", or_(ARG("cache-control"), CAT(q, S("max-age="), ARGD("max-age", "3600"))));
    if (HAS("age"))
        SET("Age", ARG("age"));
    SETL("Vary", "available-dictionary,accept-encoding");
    if (e.p) {
        static const char* const names[] = {"gzip", "br", "zstd", "dcb", "dcz"};
        SET("Content-Encoding", e);
        for (size_t i = 0; i < ARRAY_LEN(names); i++)
            if (str_eq(e, str_c(names[i])))
                c = py_lit_in(q,
                              S("/fetch/compression-dictionary/resources/register-dictionary.py"),
                              arena_printf(&q->a, "\n    %s_data = ", names[i]).p, 0);
    }
    body(q, c);
}

H(h_beacon_get) {
    Str id = ARG("uuid");
    if (!id.p) {
        q->status = 400;
        BODYL("Must provide a UUID to store beacon data");
        return;
    }
    stash_lock(q);
    Str d = stash_take_at(q, id, S("beacon_data"));
    if (d.p)
        stash_put_at(q, id, d, S("beacon_data"));
    stash_unlock(q);
    CTYPE("text/plain");
    body(q, CAT(q, S("{\"data\": "), or_(d, S("[]")), S("}")));
}

H(h_beacon_set) {
    Str id = ARG("uuid"), want = ARG("expectOrigin"), o = HDR("Origin"), d = ABSENT;
    bool creds = str_eq(ARGD("expectCredentials", ""), S("true")), ck = HDR("Cookie").p;
    if (!id.p) {
        q->status = 400;
        BODYL("Must provide a UUID to store beacon data");
        return;
    }
    if (o.p ? want.n && !str_eq(want, o) : want.p != NULL)
        fail(q, 500, "set_beacon.py: unexpected origin");
    if (o.p)
        SET("Access-Control-Allow-Origin", o);
    if (is_method(q, "OPTIONS")) {
        if (!str_eq(ARGD("expectPreflight", ""), S("true")) || ck ||
            str_find(or_(HDR("Access-Control-Request-Headers"), S("")), S("content-type")) < 0 ||
            !str_eq(or_(HDR("Access-Control-Request-Method"), S("")), S("POST")))
            fail(q, 500, "set_beacon.py: unexpected preflight");
        SETL("Access-Control-Allow-Headers", "content-type");
        SETL("Access-Control-Allow-Methods", "POST");
        return;
    }
    if (creds != ck)
        fail(q, 500, "set_beacon.py: unexpected credentials");
    if (is_method(q, "POST")) {
        if (str_find(or_(HDR("Content-Type"), S("")), S("multipart/form-data")) >= 0)
            d = POST("payload");
        else if (q->body.n) {
            Str a, b;
            d = q->body;
            if (str_starts(d, S("payload="))) {
                cut(str_sub(d, 8, d.n), S("payload="), &a, &b);
                d = a.n ? a : S("");
            }
        }
    }
    stash_lock(q);
    Str had = stash_take_at(q, id, S("beacon_data"));
    J* l    = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT);
    stash_put_at(q, id, j_dump(q, j_add(l, ABSENT, j_utf8(q, d))), S("beacon_data"));
    stash_unlock(q);
}

/**
 * Return the four Sec-Fetch-* headers as JSON.
 * @param q (Rq*)
 * @return (Str)
 */
static Str sec_fetch(Rq* q) {
    static const char* const k[] = {"dest", "mode", "site", "user"};
    J* o                         = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < 4; i++)
        j_add(o, str_c(k[i]), j_raw(q, or_(hdrz(q, CAT(q, S("sec-fetch-"), str_c(k[i]))), S(""))));
    return j_dump(q, o);
}

H(h_fm_json) {
    if (is_method(q, "OPTIONS") && !str_eq(or_(HDR("Sec-Fetch-Mode"), S("")), S("cors"))) {
        status_reason(q, 403, S("Failed"));
        BODYL("");
        return;
    }
    CTYPE("application/json");
    ADDL("Access-Control-Allow-Credentials", "true");
    if (HDR("Origin").p)
        ADD("Access-Control-Allow-Origin", HDR("Origin"));
    if (is_method(q, "OPTIONS")) {
        ADDL("Access-Control-Allow-Methods", "*");
        ADDL("Access-Control-Allow-Headers", "*");
        BODYL("");
    } else
        body(q, sec_fetch(q));
}

H(h_fm_script) {
    CTYPE("text/javascript");
    body(q, CAT(q, S("var header = "), sec_fetch(q), S(";")));
}

H(h_fm_link) {
    CTYPE("text/html");
    ADD("Link", CAT(q, S("<"), NEED("location"), S(">; rel="), NEED("rel")));
    BODYL("");
}

H(h_fm_owner) {
    CTYPE("text/html");
    ADDL("Cache-Control", "no-cache, no-store, must-revalidate");
    body(q, PCT(q, py_lit(q, "body = ", 0), sec_fetch(q)));
}

H(h_fm_record) {
    static const struct {
        const char *prefix, *type, *body;
    } t[] = {
        {"image", "image/png", "/media/1x1-green.png"},
        {"track", NULL, "WEBVTT"},
        {"sharedworker", "application/javascript", "/fetch/metadata/resources/sharedWorker.js"},
        {"font", "application/x-font-ttf", "/fonts/Ahem.ttf"},
        {"audio", "audio/mpeg", "/media/sound_5.mp3"},
        {"video", "video/mp4", "/media/A4.mp4"},
        {"style", "text/css", "div { }"},
        {"embed", "text/html", "<html>EMBED!</html>"},
        {"object", "text/html", "<html>EMBED!</html>"},
        {"redirect", "image/jpeg", "/media/1x1-green.png"},
        {"text", "text/plain", ""},
        {"worker", "application/javascript", "self.postMessage('loaded');"},
        {"worklet", "application/javascript", ""},
        {"xslt", "text/xsl", NULL},
        {"script", "application/javascript", "void 0;"}};

    Str key = q->query.n ? NEED("file") : POST("file");
    if (!key.p)
        fail(q, 500, "record-header.py: no file parameter");
    Str id = md5_hex(q, key);
    if (HAS("retrieve")) {
        SETL("Connection", "close");
        q->close = true;
        send_head(q);
        wr(q, or_(take(q, id), S("")));
        return;
    }
    put(q, id, sec_fetch(q));
    SETL("Access-Control-Allow-Origin", "*");
    nocache3(q);
    if (str_starts(key, S("serviceworker")))
        SETL("Content-Type", "application/javascript");
    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (str_starts(key, str_c(t[i].prefix))) {
            if (t[i].type)
                SET("Content-Type", str_c(t[i].type));
            body(q, !t[i].body            ? py_lit(q, "b\"text/xsl\")", 0)
                    : t[i].body[0] == '/' ? file_or_fail(q, str_c(t[i].body))
                                          : str_c(t[i].body));
            return;
        }
}

H(h_fm_records) {
    if (HAS("requireOPTIONS"))
        return;
    Str key = or_(ARG("key"), POST("key"));
    if (!key.p)
        fail(q, 500, "record-headers.py: no key");
    Str id = md5_hex(q, key);
    if (HAS("retrieve")) {
        Str v = take(q, id);
        if (!v.p)
            q->status = 204;
        body(q, or_(v, S("")));
        return;
    }
    J* o = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < q->h.n; i++) {
        Str n = lower(q, q->h.p[i].name);
        if (!j_get(o, n))
            j_add(o, n, j_new(q, J_ARR, ABSENT));
        j_add(j_get(o, n), ABSENT, j_utf8(q, q->h.p[i].value));
    }
    put(q, id, j_dump(q, o));
    SETL("Access-Control-Allow-Origin", "*");
    nocache3(q);
    if (HAS("mime"))
        SET("Content-Type", ARG("mime"));
    body(q, or_(ARG("body"), or_(POST("body"), S(""))));
}

H(h_fm_redirect_stashed) {
    Str key = md5_hex(q, S("fetch-metadata-stashed-redirect")),
        raw = or_(ARG("location"), POST("location")), had;
    CTYPE("text/plain");
    ADDL("Cache-Control", "no-cache, no-store, must-revalidate");
    ADDL("Pragma", "no-cache");
    stash_lock(q);
    had = take(q, key);
    if (!raw.p)
        raw = had;
    J *l = raw.p ? j_parse(q, raw) : NULL, *first = l ? l->kid : NULL;
    if (first && first->next) {
        l->kid = first->next;
        put(q, key, j_dump(q, l));
    }
    stash_unlock(q);
    if (!first) {
        q->status = 400;
        BODYL("Missing stashed redirect location");
        return;
    }
    q->status = 302;
    ADD("Location", latin1(q, j_text(first, S(""))));
    BODYL("");
}

H(h_x_accept_lists) {
    if (HAS("origin"))
        SET("Access-Control-Allow-Origin", ARG("origin"));
    if (HAS("headers"))
        SET("Access-Control-Allow-Headers", ARG("headers"));
    if (HAS("methods"))
        SET("Access-Control-Allow-Methods", ARG("methods"));
    body(q, j_dump(q, j_headers(q)));
}

H(h_x_echo_header) {
    CTYPE("text/plain");
    body(q, or_(hdrz(q, str_c(q->row->a)), S("NO")));
}

H(h_x_allow_body) {
    SETL("Cache-Control", "no-store");
    SETL("Access-Control-Allow-Headers", "X-Requested-With");
    SETL("Access-Control-Max-Age", "0");
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Access-Control-Allow-Methods", "*");
    SETL("Vary", "Accept-Encoding");
    SETL("Content-Type", "text/plain");
    BODYL("PASS");
}

H(h_x_auth_basic) {
    SETL("Cache-Control", "no-store");
    set_cors(q);
    Str uid = or_(ARG("uid"), S("")), u, p;
    if (is_method(q, "OPTIONS")) {
        SETL("Access-Control-Allow-Methods", "PUT");
        return;
    }
    auth_basic(q, &u, &p);
    if (!u.n || !str_eq(u, uid)) {
        SETL("WWW-Authenticate", "Basic realm='Test Realm/Cross Origin'");
        q->status = 401;
        BODYL("Authentication cancelled");
        return;
    }
    body(q, CAT(q, S("User: "), u, S(", Password: "), p));
}

#define X_PASS BODYL("PASS: Cross-domain access allowed.")

H(h_x_allow) {
    SETL("Content-Type", "text/plain");
    if (q->row->a[0] == '*')
        SETL("Access-Control-Allow-Origin", "*");
    else if (q->row->a[0] == 'c')
        set_cors(q);
    else
        SET("Access-Control-Allow-Origin", HDR("Origin"));
    X_PASS;
}

H(h_x_safelisted) {
    SETL("Cache-Control", "no-store");
    if (!is_method(q, "POST")) {
        q->status = 400;
        return;
    }
    set_cors(q);
    static const char* const h[] = {"Accept", "Accept-Language", "Content-Language",
                                    "Content-Type"};
    Str b                        = S("");
    for (size_t i = 0; i < 4; i++) {
        Str v = hdrz(q, str_c(h[i]));
        b     = CAT(q, b, str_c(h[i]), S(": "), v.n ? v : S("<None>"), S("\n"));
    }
    body(q, b);
}

H(h_x_safelisted_resp) {
    SETL("content-type", "text/plain");
    SETL("cache-control", "no cache");
    SETL("content-language", "en");
    SETL("expires", "Fri, 30 Oct 1998 14:19:41 GMT");
    SETL("last-modified", "Tue, 15 Nov 1994 12:45:26 GMT");
    SETL("pragma", "no-cache");
    SETL("x-test", "foobar");
    SETL("Access-Control-Allow-Origin", "*");
    X_PASS;
}

H(h_x_denied) {
    SETL("Cache-Control", "no-store");
    SETL("Content-Type", "text/plain");
}

H(h_x_no_options) {
    SETL("Cache-Control", "no-store");
    if (is_method(q, "OPTIONS"))
        q->status = 400;
    else if (HDR("Origin").p)
        set_cors(q);
    else
        q->status = 500;
}

H(h_x_preflight_cache) {
    char k  = q->row->a[0];
    Str tok = NEED("token"), st = or_(take(q, tok), S("")), bad;
    bool opt = is_method(q, "OPTIONS"), pt = is_method(q, "PUT");
    set_cors(q);
    if (!st.n)
        st = S("Uninitialized");
    bad = st;
    if (str_eq(st, S("Uninitialized"))) {
        if (opt) {
            SETL("Access-Control-Allow-Methods", "PUT");
            if (k == 't')
                SETL("Access-Control-Allow-Headers", "x-test");
            SET("Access-Control-Max-Age", k == 't' ? S("1") : S("10"));
            put(q, tok, S("OPTIONSSent"));
            return;
        }
    } else if (str_eq(st, S("OPTIONSSent"))) {
        if (pt) {
            put(q, tok, S("FirstPUTSent"));
            BODYL("PASS: First PUT request.");
            return;
        }
    } else if (str_eq(st, S("FirstPUTSent"))) {
        if (opt) {
            SET("Access-Control-Allow-Methods", k == 'i' ? S("PUT, XMETHOD") : S("PUT"));
            if (k != 'c')
                SETL("Access-Control-Allow-Headers", "x-test");
            put(q, tok, k == 'c' ? S("FAILSecondOPTIONSSent") : S("SecondOPTIONSSent"));
            return;
        }
        if (pt) {
            if (k == 'c') {
                BODYL("PASS: Second PUT request. Preflight worked.");
                return;
            }
            bad = S("Second PUT request sent without preflight");
        }
    } else if (str_eq(st, S("SecondOPTIONSSent")) &&
               (pt || (k == 'i' && is_method(q, "XMETHOD")))) {
        BODYL("PASS: Second OPTIONS request was sent.");
        return;
    } else if (str_eq(st, S("FAILSecondOPTIONSSent")) && pt)
        bad = S("Second OPTIONS request was sent. Preflight failed.");
    body(q, CAT(q, S("FAIL "), q->method, S(": "), bad));
    if (k == 'c')
        q->status = 400;
}

H(h_x_put_allow) {
    SETL("Content-Type", "text/plain");
    bool opt = is_method(q, "OPTIONS");
    if (!opt && !is_method(q, "PUT")) {
        body(q, CAT(q, S("Wrong method: "), q->method));
        return;
    }
    set_cors(q);
    if (opt)
        SETL("Access-Control-Allow-Methods", "PUT");
    else
        body(q, CAT(q, S("PASS: Cross-domain access allowed.\n"), q->body));
}

H(h_x_ac_cookie) {
    Str n = ARGD("cookie_name", "");
    SETL("Cache-Control", "no-store");
    set_cors(q);
    Cookies c = cookies_of(q);
    for (size_t i = 0; i < c.v.n; i++)
        set_cookie(q, c.v.p[i].k, S("deleted"), -1, false, false);
    if (n.n)
        set_cookie(q, n, S("COOKIE"), 1, false, false);
}

H(h_x_origin_header) {
    SETL("Content-Type", "text/plain");
    SETL("Cache-Control", "no-cache, no-store");
    SETL("Access-Control-Allow-External", "true");
    SETL("Access-Control-Allow-Origin", "*");
    Str o = HDR("Origin");
    if (!o.p)
        fail(q, 500, "no Origin");
    body(q, CAT(q, S("PASS: Cross-domain access allowed.\nHTTP_ORIGIN: "), o));
}

H(h_x_preflight_denied) {
    SETL("Cache-Control", "no-store");
    SET("Access-Control-Allow-Origin", HDR("Origin"));
    SETL("Access-Control-Max-Age", "1");
    Str tok = NEED("token"), st = or_(take(q, tok), S("")), cmd = ARGD("command", ""), bad = ABSENT,
        next = ABSENT;
    bool get = is_method(q, "GET");
    if (str_eq(cmd, S("reset"))) {
        if (get) {
            next = S("");
            BODYL("Server state reset");
        } else
            bad = S("Invalid Method.");
    } else if (!st.n) {
        if (is_method(q, "OPTIONS")) {
            next = S("Denied");
            BODYL("This request should not be displayed.");
        } else
            bad = S("Uninitialized");
    } else if (str_eq(st, S("Denied"))) {
        if (get && str_eq(cmd, S("complete"))) {
            next = S("");
            BODYL("Request successfully blocked.");
        } else {
            next = S("Deny Ignored");
            bad  = S("The request was not denied.");
        }
    } else {
        next = S("");
        bad  = str_eq(st, S("Deny Ignored")) ? st : S("Unknown Error.");
    }
    if (next.p)
        put(q, tok, next);
    if (bad.p) {
        q->status = 400;
        body(q, CAT(q, S("FAIL: "), bad));
    }
}

H(h_x_pf_star) {
    if (is_method(q, "OPTIONS")) {
        SET("Access-Control-Allow-Origin", q->row->b ? HDR("Origin") : S("*"));
        SET("Access-Control-Allow-Headers", str_c(q->row->a));
        return;
    }
    if (!is_method(q, "GET"))
        return;
    SETL("Access-Control-Allow-Origin", "*");
    if (or_(HDR("X-Test"), S("")).n) {
        SETL("Content-Type", "text/plain");
        BODYL("PASS");
    } else
        q->status = 400;
}

H(h_x_pf_lower) {
    SETL("Cache-Control", "no-store");
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Access-Control-Max-Age", "0");
    bool found = false;
    Str n;
    if (is_method(q, "OPTIONS")) {
        Str r = HDR("Access-Control-Request-Headers");
        if (!r.p)
            fail(q, 500, "no Access-Control-Request-Headers");
        while (r.n) {
            cut(r, S(","), &n, &r);
            found |= str_eq(str_trim(n), S("x-test"));
        }
        if (found)
            SETL("Access-Control-Allow-Headers", "X-Test");
        else
            q->status = 400;
    } else if (is_method(q, "GET")) {
        if (or_(HDR("X-Test"), S("")).n)
            BODYL("PASS");
        else
            q->status = 400;
    }
}

H(h_x_pf_sorted) {
    const Str want = S("x-custom-s,x-custom-test,x-custom-u,x-custom-ua,x-custom-v");
    SETL("Cache-Control", "no-store");
    SET("Access-Control-Allow-Origin", HDR("Origin"));
    if (is_method(q, "OPTIONS")) {
        SETL("Access-Control-Max-Age", "0");
        SET("Access-Control-Allow-Headers", want);
        if (!str_eq(or_(HDR("Access-Control-Request-Headers"), S("")), want))
            q->status = 400;
    } else if (or_(HDR("x-custom-s"), S("")).n)
        BODYL("PASS");
    else {
        q->status = 400;
        BODYL("FAIL");
    }
}

H(h_x_pf_origin) {
    SETL("Cache-Control", "no-store");
    SETL("Access-Control-Allow-Origin", "*");
    if (!is_method(q, "OPTIONS")) {
        if (HDR("x-pass").p)
            body(q, HDR("x-pass"));
        return;
    }
    Str r = HDR("Access-Control-Request-Headers");
    if (!r.p)
        fail(q, 500, "no Access-Control-Request-Headers");
    if (str_find(lower(q, r), S("origin")) >= 0) {
        q->status = 400;
        BODYL("Error: 'origin' included in Access-Control-Request-Headers");
    } else
        SETL("Access-Control-Allow-Headers", "x-pass");
}

H(h_x_pf_status) {
    f64 c = 0;
    Str s = ARG("code");
    if (s.p)
        parse_num(s, &c);
    if (is_method(q, "OPTIONS")) {
        if (c)
            q->status = (int)CLAMP(c, 0, 9999);
        SETL("Access-Control-Max-Age", "1");
        SETL("Access-Control-Allow-Headers", "x-pass");
    }
    SETL("Cache-Control", "no-store");
    SET("Access-Control-Allow-Origin", HDR("Origin"));
}

H(h_x_pf_cookie) {
    Str c = cookie(q, S("foo"));
    if (is_method(q, "OPTIONS") && c.p) {
        q->status = 400;
        return;
    }
    SETL("Cache-Control", "no-store");
    set_cors(q);
    SETL("Access-Control-Allow-Headers", "X-Proprietary-Header");
    SETL("Connection", "close");
    q->close = true;
    if (c.p)
        body(q, c);
}

H(h_x_authentication) {
    Str u, p, tok = HDR("X-User");
    auth_basic(q, &u, &p);
    if (!u.p && !p.p) {
        if (tok.p && take(q, tok).p) {
            BODYL("FAIL (did not authorize)");
            return;
        }
        if (tok.p)
            put(q, tok, S("1"));
        status_reason(q, 401, S("Unauthorized"));
        ADDL("WWW-Authenticate", "Basic realm=\"test\"");
        BODYL("FAIL (should be transparent)");
        return;
    }
    if (!tok.p)
        fail(q, 500, "authentication.py: no X-User");
    bool did = str_eq(or_(take(q, tok), S("")), S("1"));
    ADD("XHR-USER", tok);
    ADD("SES-USER", u);
    ADD("X-challenge", did ? S("DID") : S("DID-NOT"));
    body(q, CAT(q, u, S("\n"), p));
}

H(h_x_corsenabled_auth) {
    set_cors(q);
    SETL("Access-Control-Allow-Methods", "GET");
    SET("Access-Control-Allow-Headers", str_c(q->row->a));
    SETL("Access-Control-Expose-Headers", "x-challenge, xhr-user, ses-user");
    if (is_method(q, "OPTIONS"))
        BODYL("");
    else
        h_x_authentication(q);
}

H(h_x_auth_fixed) {
    Str u, p;
    auth_basic(q, &u, &p);
    bool ok = str_eq(u, S("usr")) && str_eq(p, S("secret"));
    if (!u.p && !q->row->a)
        fail(q, 500, "auth.py: no credentials");
    if (ok)
        SETL("Content-type", "text/plain");
    else {
        q->status = 401;
        SETL("Status", "401 Authorization required");
        SETL("WWW-Authenticate", "Basic realm=\"test\"");
    }
    body(q, CAT(q, ok ? S("") : S("User name/password wrong or not given: "), or_(u, S("")),
                S("\n"), or_(p, S(""))));
}

H(h_x_chunked) {
    static const char* const c[] = {"First chunk\r\n", "Second chunk\r\n",
                                    "Yet another (third) chunk\r\n",
                                    "Yet another (fourth) chunk\r\n"};
    SETL("Transfer-Encoding", "chunked");
    SETL("Trailer", "X-Test-Me");
    SETL("Content-Type", "text/plain");
    send_head(q);
    for (size_t i = 0; i < 4; i++)
        wr_chunk(q, str_c(c[i]));
    wr(q, S("0\r\nX-Test-Me: Trailer header value\r\n\r\n"));
}

H(h_x_conditional) {
    Str tag = ARG("tag"), date = ARGD("date", ""), m = HDR("If-None-Match"),
        ims   = HDR("If-Modified-Since");
    bool cors = ARGD("cors", "").n;
    if (is_method(q, "OPTIONS")) {
        SETL("Access-Control-Allow-Origin", "*");
        SETL("Access-Control-Allow-Headers", "IF-NONE-MATCH");
        BODYL("");
        return;
    }
    if (tag.n)
        SET("ETag", CAT(q, S("\""), tag, S("\"")));
    else if (date.n)
        SET("Last-Modified", date);
    if (cors)
        SETL("Access-Control-Allow-Origin", "*");
    if ((m.p && tag.p && str_eq(m, tag)) || (ims.p && str_eq(ims, date))) {
        status_reason(q, 304, S("SUPERCOOL"));
        BODYL("");
        return;
    }
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Content-Type", "text/plain");
    BODYL("MAYBE NOT");
}

H(h_x_in_chunks) {
    f64 d = to_num(q, ARGD("ms", "100")) / 1000;
    SET("Content-Type", ARGD("type", "text/plain"));
    SETL("Transfer-Encoding", "chunked");
    send_head(q);
    EACH_ARG("chunk", h) {
        char* o = arena_alloc(&q->a, h.n / 2 + 1);
        for (size_t i = 0; i + 1 < h.n; i += 2)
            o[i / 2] = (char)(ch_hex((u8)h.p[i]) * 16 + ch_hex((u8)h.p[i + 1]));
        nap(q, d);
        wr_chunk(q, str_n(o, h.n / 2));
    }
    wr(q, S("0\r\n\r\n"));
}

/**
 * Report method, query, length and type of the request in response headers.
 * @param q (Rq*)
 * @return (void)
 */
static void x_info(Rq* q) {
    ADD("X-Request-Method", q->method);
    ADD("X-Request-Query", q->query.n ? q->query : S("NO"));
    ADD("X-Request-Content-Length", or_(HDR("Content-Length"), S("NO")));
    ADD("X-Request-Content-Type", or_(HDR("Content-Type"), S("NO")));
}

H(h_x_content) {
    Str cs = ARG("response_charset_label");
    ADD("Content-type", cs.p ? CAT(q, S("text/plain;charset="), cs) : S("text/plain"));
    x_info(q);
    body(q, or_(ARG("content"), q->body));
}

H(h_x_upload_timing) {
    SETL("Cache-Control", "no-store");
    Str id = NEED("id"), had;
    if (HAS("read")) {
        SETL("Access-Control-Allow-Origin", "*");
        SETL("Content-Type", "application/json");
        body(q, or_(take(q, id), S("[]")));
        return;
    }
    stash_lock(q);
    had  = take(q, id);
    J* l = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT);
    put(q, id, j_dump(q, j_add(l, ABSENT, j_utf8(q, q->method))));
    stash_unlock(q);
    if (str_eq(NEED("cors"), S("allow"))) {
        SETL("Access-Control-Allow-Origin", "*");
        SETL("Access-Control-Allow-Methods", "POST");
        SETL("Access-Control-Max-Age", "0");
    }
    SETL("Content-Type", "text/plain");
    body(q, is_method(q, "OPTIONS") ? S("") : q->body);
}

H(h_x_corsenabled) {
    ADDL("Access-Control-Allow-Origin", "*");
    ADDL("Access-Control-Allow-Credentials", "true");
    ADDL("Access-Control-Allow-Methods", "GET, POST, PUT, FOO");
    ADDL("Access-Control-Allow-Headers", "x-test, x-foo");
    ADDL("Access-Control-Expose-Headers",
         "x-request-method, x-request-content-type, x-request-query, x-request-content-length, "
         "x-request-data");
    if (HAS("delay"))
        nap(q, to_int(q, ARG("delay")));
    if (HAS("safelist_content_type"))
        ADDL("Access-Control-Allow-Headers", "content-type");
    x_info(q);
    ADD("X-Request-Data", q->body);
    BODYL("Test");
}

H(h_x_delay) {
    nap(q, to_num(q, ARGD("ms", "500")) / 1000);
    ADDL("Access-Control-Allow-Origin", "*");
    ADDL("Access-Control-Allow-Methods", "YO");
    ADDL("Content-type", "text/plain");
    BODYL("TEST_DELAY");
}

H(h_x_echo_cors) {
    req_info(q);
    ADDL("Access-Control-Allow-Credentials", "true");
    CTYPE("text/plain");
    Str g = ARG("origin"), v;
    if ((v = or_(g, HDR("Origin"))).p)
        ADD("Access-Control-Allow-Origin", v);
    if ((v = or_(g, HDR("Access-Control-Request-Headers"))).p)
        ADD("Access-Control-Allow-Headers", v);
    if ((v = or_(g, HDR("Access-Control-Request-Method"))).p)
        ADD("Access-Control-Allow-Methods", CAT(q, S("OPTIONS, "), v));
    body(q, q->body);
}

H(h_x_echo_ctype) {
    SETL("Content-Type", "text/plain");
    SETL("Connection", "close");
    q->close = true;
    if (HDR("Content-Type").p)
        body(q, HDR("Content-Type"));
}

/**
 * Return the request's headers as lines of text, with an empty one at the end.
 * @param q (Rq*)
 * @return (Str)
 */
static Str raw_headers(Rq* q) {
    Buf b = {0};
    for (size_t i = 0; i < q->h.n; i++) {
        buf_puts(&b, q->h.p[i].name);
        buf_puts(&b, S(": "));
        buf_puts(&b, q->h.p[i].value);
        buf_putc(&b, '\n');
    }
    buf_putc(&b, '\n');
    return take_buf(q, &b);
}

H(h_x_echo_headers) {
    SETL("Content-Type", "text/plain");
    SETL("Connection", "close");
    q->close = true;
    body(q, raw_headers(q));
}

H(h_x_echo_method) {
    wr(q, CAT(q, S("HTTP/1.1 200 OK\nContent-type: text/plain\nContent-Length: "),
              num(q, (i64)q->method.n), S("\n\n"), q->method));
}

H(h_x_form) {
    Str i = POST("id"), v = POST("value");
    if (!i.p || !v.p)
        fail(q, 500, "form.py: missing field");
    body(q, CAT(q, S("id:"), i, S(";value:"), v, S(";")));
}

H(h_x_get_set_cookie) {
    SETL("Content-type", "text/plain");
    int e = ARGD("clear", "").n ? -1 : 0;
    set_cookie(q, S("WK-test"), S("1"), e, false, false);
    set_cookie(q, S("WK-test-secure"), S("1"), e, false, true);
    Cookies c = cookies_of(q);
    Str b     = S("");
    for (size_t i = 0; i < c.v.n; i++)
        b = CAT(q, b, S(" "), c.v.p[i].k, S("="), c.v.p[i].v);
    body(q, b);
}

H(h_x_compress) {
    Buf z  = {0};
    Str in = or_(ARG("content"), q->body);
    if (q->row->a[0] == 'g')
        deflate_gzip(in, &z);
    else
        deflate_zlib(in, &z);
    ADDL("Content-type", "text/plain");
    ADD("Content-Encoding", str_c(q->row->a));
    x_info(q);
    body(q, take_buf(q, &z));
}

H(h_x_user_agent) {
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Access-Control-Max-Age", "0");
    SETL("Access-Control-Allow-Headers", "x-test");
    bool ua = or_(HDR("User-Agent"), S("")).n, opt = is_method(q, "OPTIONS");
    if (!ua) {
        q->status = 400;
        body(q, opt ? S("FAIL: User-Agent header missing in preflight request.")
                    : S("FAIL: User-Agent header missing in request"));
    } else if (!opt)
        BODYL("PASS");
}

H(h_x_headers) {
    SETL("Content-Type", "text/plain");
    SETL("X-Custom-Header", "test");
    SETL("Set-Cookie", "test");
    SETL("Set-Cookie2", "test");
    SETL("X-Custom-Header-Empty", "");
    ADDL("X-Custom-Header-Comma", "1");
    ADDL("X-Custom-Header-Comma", "2");
    SETL("X-Custom-Header-Bytes", "\xE2\x80\xA6");
    BODYL("TEST");
}

H(h_x_infinite_redirect) {
    bool alt = str_eq(ARGD("page", ""), S("alternate")), mix = str_eq(ARGD("mix", ""), S("1"));
    int t = str_eq(ARGD("type", ""), S("301")) ? 301 : 302;
    if (mix)
        t = t == 301 ? 302 : 301;
    Str loc   = arena_printf(&q->a, STR_FMT "://" STR_FMT ":%d" STR_FMT "?page=%s&type=%d&mix=%d",
                             STR_ARG(q->scheme), STR_ARG(q->hostname), q->port, STR_ARG(q->path),
                           alt ? "default" : "alternate", t, mix);
    q->status = 301;
    ADDL("Cache-Control", "no-cache");
    ADDL("Pragma", "no-cache");
    ADD("Location", loc);
    body(q, CAT(q, S("Hello guest. You have been redirected to "), loc));
}

H(h_x_inspect_headers) {
    if (HAS("cors")) {
        ADDL("Access-Control-Allow-Origin", "*");
        ADDL("Access-Control-Allow-Credentials", "true");
        ADDL("Access-Control-Allow-Methods", "GET, POST, PUT, FOO");
        ADDL("Access-Control-Allow-Headers", "x-test, x-foo");
        ADDL("Access-Control-Expose-Headers",
             "x-request-method, x-request-content-type, x-request-query, x-request-content-length");
    }
    ADDL("content-type", "text/plain");
    Str fv = ARGD("filter_value", ""), fn = ARGD("filter_name", "");
    Buf b = {0};
    for (size_t i = 0; i < q->h.n; i++) {
        Header h = q->h.p[i];
        if (fv.n) {
            if (str_eq(h.value, fv)) {
                buf_puts(&b, h.name);
                buf_putc(&b, ',');
            }
        } else if (str_ieq(h.name, fn)) {
            buf_puts(&b, h.name);
            buf_puts(&b, S(": "));
            buf_puts(&b, h.value);
            buf_putc(&b, '\n');
        }
    }
    body(q, take_buf(q, &b));
}

H(h_x_last_modified) {
    char full[PATH_MAX];
    struct stat st;
    if (!fs_path(q->s, S("/xhr/resources/well-formed.xml"), full) || stat(full, &st))
        fail(q, 500, "well-formed.xml is missing");
    SET("Last-Modified", rq_date(q, st.st_mtime));
    SETL("Content-Type", "application/xml");
    body(q, file_or_fail(q, S("well-formed.xml")));
}

H(h_x_no_custom) {
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Access-Control-Allow-Headers", "x-test");
    SETL("Access-Control-Max-Age", "0");
    Str tok = NEED("token"), v;
    bool x  = or_(HDR("x-test"), S("")).n;
    if (is_method(q, "OPTIONS")) {
        if (x) {
            BODYL("FAIL: Invalid header in preflight request.");
            q->status = 400;
        } else
            put(q, tok, S("PASS"));
    } else if (x) {
        v = or_(take(q, tok), S(""));
        body(q, v.n ? v : S("Uninitialized"));
    } else {
        BODYL("FAIL: X-Test header missing in request");
        q->status = 400;
    }
}

H(h_x_parse_headers) {
    if (HAS("my-custom-header"))
        SET("My-Custom-Header", ARG("my-custom-header"));
    BODYL("");
}

H(h_x_redirect_cors) {
    Str loc  = NEED("location");
    bool opt = is_method(q, "OPTIONS");
    if (opt) {
        if (HAS("redirect_preflight")) {
            q->status = 302;
            SET("Location", loc);
        }
        SETL("Access-Control-Allow-Methods", "GET");
        SETL("Access-Control-Max-Age", "1");
    } else if (is_method(q, "GET")) {
        q->status = 302;
        SET("Location", loc);
    }
    if (HAS("allow_origin"))
        SET("Access-Control-Allow-Origin", HDR("Origin"));
    if (HAS("allow_header"))
        SET("Access-Control-Allow-Headers", ARG("allow_header"));
}

H(h_x_redirect) {
    int code = to_int(q, ARGD("code", "302"));
    Str loc  = or_(ARG("location"), CAT(q, q->path, S("?followed"))), rest;
    if (loc.n) {
        cut(loc, S("&"), &loc, &rest);
        loc = unquote(q, loc, true);
        if (str_starts(loc, S("redirect.py")))
            loc = CAT(q, loc, S("&code="), num(q, code));
    }
    if (HAS("delay"))
        nap(q, to_num(q, ARG("delay")) / 1000);
    if (HAS("followed")) {
        ADDL("Content:Type", "text/plain");
        BODYL("MAGIC HAPPENED");
    } else {
        status_reason(q, code, S("WEBSRT MARKETING"));
        ADD("Location", loc);
        BODYL("TEST");
    }
}

H(h_x_requri) { body(q, HAS("full") ? q->url : q->target); }

H(h_x_reset_token) {
    SET("Access-Control-Allow-Origin", HDR("Origin"));
    put(q, NEED("token"), S(""));
    BODYL("PASS");
}

/**
 * Order parameters by name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_param(const void* a, const void* b) {
    return str_cmp(((const Param*)a)->k, ((const Param*)b)->k);
}

H(h_x_upload) {
    need_post(q);
    Buf b    = {0};
    Param* p = arena_array(&q->a, Param, q->post.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < q->post.n; i++) {
        bool dup = false;
        for (size_t k = 0; k < n; k++)
            dup |= str_eq(p[k].k, q->post.p[i].k);
        if (!dup)
            p[n++] = q->post.p[i];
    }
    qsort(p, n, sizeof *p, cmp_param);
    for (size_t i = 0; i < n; i++)
        if (!p[i].is_file) {
            buf_puts(&b, p[i].k);
            buf_putc(&b, '=');
            buf_puts(&b, p[i].v);
            buf_putc(&b, ',');
        }
    buf_putc(&b, '\n');
    for (size_t i = 0; i < n; i++)
        if (p[i].is_file) {
            buf_puts(&b, p[i].k);
            buf_putc(&b, '=');
            buf_puts(&b, p[i].filename);
            buf_putc(&b, ':');
            buf_puts(&b, or_(p[i].ctype, S("None")));
            buf_printf(&b, ":%zu,", p[i].v.n);
        }
    body(q, take_buf(q, &b));
}

H(h_json_charset) {
    Str cs = ARG("charset"), t = ARGD("type", "application/json");
    SET("Content-Type", cs.p ? CAT(q, t, S(";charset="), cs) : t);
    SETL("X-Content-Type-Options", "nosniff");
    BODYL("{\"text\":\"\xE2\x98\x83\xC3\xA9\"}");
}

H(h_single_byte) {
    char* b = arena_alloc(&q->a, 256);
    for (int i = 0; i < 255; i++)
        b[i] = (char)i;
    SET("Content-Type", CAT(q, S("text/plain;charset="), NEED("label")));
    body(q, str_n(b, 255));
}

H(h_html_meta_charset) {
    SETL("Content-Type", "text/html");
    Buf b = {0};
    html_open(q, &b, "meta", "charset", NEED("label"), NULL);
    buf_puts(&b, S("hello encoding"));
    body(q, take_buf(q, &b));
}

H(h_text_charset) {
    SET("Content-Type", CAT(q, S("text/plain;charset="), NEED("label")));
    BODYL("hello encoding");
}

H(h_dom_encoding) {
    body(q, CAT(q, S("<!doctype html><meta charset=\""), html_escape(q, NEED("label")), S("\">")));
}

H(h_ctype_setter) {
    Str t = ARGD("type", ""), s = ARGD("subtype", ""), m = ARGD("mime", "");
    if (t.n && s.n && !ARGD("removeContentType", "").n)
        SET("Content-Type", CAT(q, t, S("/"), s));
    body(q, CAT(q, S("<head>"),
                m.n ? CAT(q, S("<meta http-equiv=\"Content-Type\" content=\""), m,
                          S("; charset=utf-8\"/>"))
                    : S(""),
                S("</head>")));
}

H(h_percent_encoding) {
    Str v = b64_decode(q, replace(q, NEED("value"), S(" "), S("+")));
    Buf b = {0};
    for (const char *p = v.p, *e = v.p + v.n; p < e;)
        buf_printf(&b, "&#x%X;", utf8_next(&p, e));
    Str r = take_buf(q, &b);
    ADD("Content-Type", CAT(q, S("text/html;charset="), NEED("encoding")));
    body(q, CAT(q, S("<!doctype html>\n<a href=\"https://doesnotmatter.invalid/?"), r, S("#"), r,
                S("\">test</a>\n")));
}

H(h_file) {
    SET("Content-Type", str_c(q->row->a));
    if (q->row->c)
        SET("Cache-Control", str_c(q->row->c));
    body(q, file_or_fail(q, str_c(q->row->b)));
}

H(h_ws_set_cookie) {
    SET("Set-Cookie", unquote(q, q->query, false));
    CTYPE("text/plain");
    BODYL("");
}

H(h_ws_redirect) {
    status_reason(q, 301, S("moved"));
    ADDL("Location", "/echo");
    BODYL("");
}

H(h_ws_check) { body(q, HDR("Sec-WebSocket-Key").p ? S("FAIL") : S("PASS")); }

/**
 * Return the Sec-WebSocket-Accept value for a key.
 * @param q (Rq*)
 * @param key (Str)
 * @return (Str)
 */
static Str ws_accept(Rq* q, Str key) {
    u8 md[20];
    unsigned n;
    Str s = CAT(q, key, S("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    EVP_Digest(s.p, s.n, md, &n, EVP_sha1(), NULL);
    return b64_encode(q, str_n((char*)md, 20));
}

H(h_ws_accept) {
    Str k = HDR("Sec-WebSocket-Key");
    if (!k.p)
        fail(q, 500, "no Sec-WebSocket-Key");
    char junk[512];
    wr(q, CAT(q,
              S("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: "
                "Upgrade\r\nSec-WebSocket-Accept: "),
              ws_accept(q, k), S("\r\n\r\n")));
    while (conn_recv(q->c, junk, sizeof junk, 60) > 0) {
    }
}

/**
 * Wait until something is stashed under a key, and take it. false: it took longer than limit
 * seconds.
 * @param q (Rq*)
 * @param key (Str)
 * @param path (Str)
 * @param step (f64)
 * @param limit (f64)
 * @return (bool)
 */
static bool wait_key(Rq* q, Str key, Str path, f64 step, f64 limit) {
    for (f64 end = now_ms() + limit * 1000; !stash_take_at(q, key, path).p;)
        if (now_ms() > end || !nap(q, step))
            return false;
    return true;
}

H(h_font_change) {
    Str k = NEED("key");
    if (is_method(q, "POST")) {
        put(q, k, S("1"));
        BODYL("");
        return;
    }
    if (!wait_key(q, k, ABSENT, 0.01, 3600))
        fail(q, 500, "gone");
    SETL("Content-Type", "font/ttf");
    SETL("Cache-Control", "max-age=3600");
    body(q, file_or_fail(q, S("/fonts/Ahem.ttf")));
}

H(h_object_fit_stale) {
    const Str tag = S("\"object-fit-stale-image\"");
    SETL("Cache-Control", "max-age=0");
    SET("ETag", tag);
    SETL("Content-Type", "image/png");
    if (str_eq(or_(HDR("If-None-Match"), S("")), tag)) {
        nap(q, 2);
        q->status = 304;
        BODYL("");
    } else
        body(q, file_or_fail(q, S("object-fit-stale-image.png")));
}

H(h_stash_body) {
    Str k = needz(q, str_c(q->row->c)), at = q->row->a ? str_c(q->row->a) : ABSENT;
    if (is_method(q, "POST")) {
        stash_put_at(q, k, q->body, at);
        body(q, str_c(q->row->b));
        return;
    }
    Str v = stash_take_at(q, k, at);
    if (v.p)
        body(q, v);
}

H(h_slow_image) {
    nap(q, 0.5);
    body(q, file_or_fail(q, NEED("name")));
    SETL("Content-Type", "image");
    SETL("Cache-control", "no-cache, must-revalidate");
}

H(h_cross_origin_credentials) {
    bool has  = str_find(or_(HDR("Cookie"), S("")), CAT(q, NEED("cookie"), S("=1"))) >= 0,
         pass = has == str_eq(NEED("expect"), S("cookie"));
    ADDL("cache-control", "no-store");
    if (str_eq(NEED("acao"), S("origin"))) {
        ADD("access-control-allow-origin", origin_or(q, S("")));
        ADDL("access-control-allow-credentials", "true");
    } else
        ADDL("access-control-allow-origin", "*");
    if (str_eq(NEED("kind"), S("font"))) {
        if (!pass) {
            q->status = 404;
            BODYL("");
            return;
        }
        ADDL("content-type", "font/ttf");
        body(q, file_or_fail(q, S("/fonts/Ahem.ttf")));
    } else {
        ADDL("content-type", "image/png");
        body(q, file_or_fail(q, pass ? S("/css/support/1x1-green.png")
                                     : S("/css/support/1x1-red.png")));
    }
}

/**
 * Compare the Referer header with ?expected_referrer: 1 match, 0 mismatch, -1 unknown expectation.
 * @param q (Rq*)
 * @return (int)
 */
static int referrer_ok(Rq* q) {
    Str e = NEED("expected_referrer"), r = or_(HDR("Referer"), S(""));
    return str_eq(e, S("none"))     ? !r.n
           : str_eq(e, S("origin")) ? str_eq(r, NEED("origin"))
           : str_eq(e, S("url"))    ? str_eq(r, NEED("url"))
                                    : -1;
}

H(h_referrer_css) {
    int m     = referrer_ok(q);
    bool font = q->row->c, css = !strcmp(q->row->a, "text/css");
    SETL("access-control-allow-origin", "*");
    SETL("cache-control", "no-cache; must-revalidate");
    Str d = m == 1 ? (q->row->b[0] == '/' ? file_or_fail(q, str_c(q->row->b)) : str_c(q->row->b))
            : css  ? S("#test { color: red; }")
                   : S("");
    bare_typed(q, font && m != 1 ? S("text/plain") : str_c(q->row->a), d);
}

H(h_referrer_image) {
    int m = referrer_ok(q);
    Str d = file_or_fail(q, m == 1   ? S("1x1-green.png")
                            : m == 0 ? S("1x1-red.png")
                                     : S("1x1-navy.png"));
    SETL("content-type", "image/png");
    if (HAS("corp"))
        SET("cross-origin-resource-policy", ARG("corp"));
    if (HAS("acao"))
        SET("access-control-allow-origin", ARG("acao"));
    SETL("cache-control", "no-cache; must-revalidate");
    bare_typed(q, S("image/png"), d);
}

H(h_render_blocking) {
    Str k = NEED("key");
    if (is_method(q, "POST")) {
        put(q, k, S("doResponse"));
        BODYL("done");
        return;
    }
    wait_key(q, k, ABSENT, 0.1, 3600);
    CTYPE("text/css");
    BODYL("");
}

H(h_echo_css) {
    SETL("Content-Type", "text/css");
    if (HAS("content"))
        body(q, ARG("content"));
}

H(h_css_echo_headers) {
    Str tok = NEED("token"), loc = NEED("location"), had = take(q, tok);
    if (str_eq(loc, S("echo"))) {
        if (had.p)
            body(q, had);
        return;
    }
    J* o = had.p ? j_parse(q, had) : j_new(q, J_OBJ, ABSENT);
    j_set(q, o, loc, *j_headers(q));
    put(q, tok, j_dump(q, o));
    q->status = 302;
    SET("Location", loc);
}

H(h_stall_resume) {
    Str k = NEED("key");
    if (is_method(q, "POST")) {
        put(q, k, S("1"));
        nap(q, 5);
        take(q, k);
        body(q, CAT(q, S("put b'"), k, S("' into stash")));
        return;
    }
    Str d = file_or_fail(q, S("/media/movie_300.webm"));
    bare(q);
    SETL("Content-Type", "video/webm");
    SET("Content-Length", num(q, (i64)d.n));
    q->close = true;
    send_head(q);
    wr(q, str_sub(d, 0, 4096));
    if (wait_key(q, k, ABSENT, 0.1, 30)) {
        put(q, k, S("1"));
        wr(q, str_sub(d, 4096, d.n));
    }
}

H(h_bfcache_slow) {
    f64 a = to_num(q, ARGD("delayBeforeHeader", "0")) / 1000,
        b = to_num(q, ARGD("delayBeforeBody", "0")) / 1000;
    nap(q, a);
    if (HAS("cors"))
        SETL("Access-Control-Allow-Origin", "*");
    send_head(q);
    nap(q, b);
    wr(q, S("Body"));
}

H(h_name_stash) {
    Str k = NEED("id");
    if (is_method(q, "POST")) {
        put_over(q, k, NEED("value"), ABSENT);
        BODYL("OK");
    } else
        body(q, or_(take(q, k), S("NONE")));
}

H(h_refresh_svg) {
    SETL("Content-Type", "image/svg+xml");
    SETL("Refresh", "0;./refreshed.txt");
    body(q, py_lit(q, "response.content = ", 0));
}

H(h_refresh_txt) {
    SETL("Content-Type", "text/plain");
    SETL("Refresh", "0;./refreshed.txt?\x80\xFF");
    BODYL("Not refreshed.\n");
}

H(h_single_redirect) {
    SETL("Cache-Control", "no-store");
    Str id = NEED("uuid");
    if (take(q, id).p) {
        CTYPE("text/html");
        BODYL("No redirect");
        return;
    }
    q->status = 302;
    SET("Location", NEED("location"));
    put(q, id, S("sentinel value"));
}

H(h_sleep_html) {
    nap(q, 2);
    CTYPE("text/html");
    BODYL("");
}

H(h_executor_window) {
    q->status = HAS("status") ? to_int(q, ARG("status")) : 200;
    Str hs = S(""), sc = S(""), so = ARGD("startOn", "");
    CTYPE("text/html");
    for (J* k = j_headers(q)->kid; k; k = k->next)
        for (size_t i = 0; i < q->h.n; i++)
            if (str_ieq(q->h.p[i].name, k->key))
                hs = CAT(q, hs, S("window.__requestHeaders.append("), j_dump(q, j_utf8(q, k->key)),
                         S(", "), j_dump(q, j_utf8(q, q->h.p[i].value)), S(");\n"));
    EACH_ARG("script", s)
    if (s.n)
        sc = CAT(q, sc, sc.n ? S("\n") : S(""), S("<script src='"), html_escape(q, s),
                 S("'></script>"));
    Str t = py_lit(q, "return (status, headers, ", 0);
    t     = replace(q, t, S("{html.escape(request.url)}"), html_escape(q, q->url));
    t     = replace(q, t, S("{scripts_s}"), sc);
    t     = replace(q, t, S("{initRequestHeaders}"), hs);
    t     = replace(q, t, S("{uuid}"), NEED("uuid"));
    body(q, replace(q, t, S("{start_on_s}"), so.n ? CAT(q, S("'"), so, S("'")) : S("null")));
}

H(h_reload_post) {
    CTYPE("text/html");
    body(q, py_lit(q, "return headers, ", 0));
}

H(h_oac) {
    Str h  = ARG("header");
    bool m = HAS("send-loaded-message");
    if (HAS("redirect-first")) {
        q->status = 302;
        ADD("Location", CAT(q, q->dpath, S("?"), h.p ? CAT(q, S("header="), h) : S(""),
                            h.p && m ? S("&") : S(""), m ? S("send-loaded-message") : S("")));
        BODYL("");
        return;
    }
    if (h.p)
        SET("Origin-Agent-Cluster", h);
    SETL("Content-Type", "text/html");
    body(q, py_lit(q, "\"text/html\")\n\n    return ", 0));
}

H(h_none_to_credentialless) {
    q->status = 302;
    SET("Location", CAT(q, NEED("redirectTo"), S("&pipe="), str_c(q->row->a)));
}

H(h_soft_update_sw) {
    CTYPE("text/javascript");
    ADDL("Cross-Origin-Embedder-Policy", "credentialless");
    body(q, PCT(q, py_lit(q, "script = ", 0), arena_printf(&q->a, "%.6f", wall_ms() / 1000)));
}

/**
 * Allow POST with a Content-Type from any origin.
 * @param q (Rq*)
 * @return (void)
 */
static void allow_post(Rq* q) {
    SETL("Access-Control-Allow-Origin", "*");
    SETL("Access-Control-Allow-Methods", "OPTIONS, GET, POST");
    SETL("Access-Control-Allow-Headers", "Content-Type");
}

H(h_corp_png) {
    allow_post(q);
    if (is_method(q, "OPTIONS")) {
        BODYL("");
        return;
    }
    SET("Cache-Control", str_eq(ARGD("revalidate", ""), S("true")) ? S("max-age=0, must-revalidate")
                                                                   : S("max-age=3600"));
    if (str_eq(or_(HDR("If-None-Match"), S("")), S("some-etag"))) {
        q->status = 304;
        BODYL("");
        return;
    }
    if (ARGD("corp-cross-origin", "").n)
        SETL("Cross-Origin-Resource-Policy", "cross-origin");
    SETL("Etag", "some-etag");
    SETL("Content-Type", "image/png");
    body(q, b64_decode(q, py_lit(q, "IMAGE = ", 0)));
}

H(h_revalidating_worker) {
    if (or_(HDR("If-None-Match"), S("")).n) {
        q->status = 304;
        BODYL("");
        return;
    }
    CTYPE("text/javascript");
    ADDL("Cross-Origin-Embedder-Policy", "require-corp");
    ADDL("Cache-Control", "private, max-age=0, must-revalidate");
    ADDL("ETag", "abcdef");
    BODYL("self.onmessage = (e) => { self.postMessage('LOADED'); };");
}

H(h_policy_values) {
    addz(q, S("Content-Type"), str_c(q->row->a));
    EACH_ARG("value", v) addz(q, str_c(q->row->b), v);
    body(q, q->row->c ? py_lit(q, q->row->c, 0) : S(""));
}

H(h_report) {
    allow_post(q);
    SETL("Cache-Control", "no-cache, no-store, must-revalidate");
    if (q->row->a)
        SETL("Cross-Origin-Resource-Policy", "cross-origin");
    if (is_method(q, "OPTIONS")) {
        BODYL("");
        return;
    }
    Str e = ARGD("endpoint", ""), k = ARG("key"), at = method_dir(q);
    if (!k.p)
        k = str_eq(e, S("endpoint"))               ? S("01234567-0123-0123-0123-0123456789AB")
            : str_eq(e, S("report-only-endpoint")) ? S("01234567-0123-0123-0123-0123456789CD")
                                                   : ABSENT;
    if (!k.p) {
        q->status = 400;
        BODYL("invalid endpoint");
        return;
    }
    if (is_method(q, "POST")) {
        J* in = j_parse(q, q->body);
        stash_lock(q);
        Str had = stash_take_at(q, k, at);
        J* l    = had.p ? j_parse(q, had) : j_new(q, J_ARR, ABSENT);
        for (J *r = in->kid, *nx; r; r = nx) {
            nx = r->next;
            j_add(l, ABSENT, r);
        }
        stash_put_at(q, k, j_dump(q, l), at);
        stash_unlock(q);
        BODYL("done");
    } else if (is_method(q, "GET")) {
        SETL("Content-Type", "application/json");
        body(q, or_(stash_take_at(q, k, at), S("[]")));
    } else {
        q->status = 400;
        BODYL("invalid method");
    }
}

H(h_coop_coep) {
    bool post = is_method(q, "POST");
#define RD(name) (post ? POST(name) : ARG(name))
    static const char* const keys[] = {"navHistory", "avoidBackAndForth", "navigate",
                                       "channel",    "responseToken",     "iframeToken"};
    Str coop = RD("coop"), coep = RD("coep"), v;
    if (!coop.p || !coep.p)
        fail(q, 500, "coop-coep.py: coop and coep are required");
    if (coop.n)
        SET("Cross-Origin-Opener-Policy", coop);
    if ((v = RD("coop-report-only")).p)
        SET("Cross-Origin-Opener-Policy-Report-Only", v);
    if (coep.n)
        SET("Cross-Origin-Embedder-Policy", coep);
    if ((v = RD("coep-report-only")).p)
        SET("Cross-Origin-Embedder-Policy-Report-Only", v);
    if (RD("cache").p)
        SETL("Cache-Control", "max-age=3600");
    if ((v = RD("redirect")).p) {
        q->status = 302;
        SET("Location", v);
        return;
    }
    J* o = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < ARRAY_LEN(keys); i++) {
        v = post ? postz(q, str_c(keys[i])) : argz(q, str_c(keys[i]));
        j_add(o, str_c(keys[i]), j_utf8(q, v));
    }
    body(q, PCT(q, py_lit(q, "response.content = ", 0), j_dump(q, o)));
}

H(h_csp_sandbox) {
    SET("Cross-Origin-Opener-Policy", NEED("coop"));
    SET("Cross-Origin-Embedder-Policy", NEED("coep"));
    SET("Content-Security-Policy", CAT(q, S("sandbox "), NEED("sandbox"), S(";")));
    body(q, py_lit(q, "response.content = ", 0));
}

H(h_coop_redirect) {
    Str a, b;
    q->status = 302;
    SET("Location", cut(q->url, S("?"), &a, &b) ? b : q->url);
}

H(h_dom_image) {
    Str id = NEED("id");
    stash_lock(q);
    bool again = take(q, id).p;
    if (!again)
        put(q, id, S("1"));
    stash_unlock(q);
    Str d = file_or_fail(q, again ? S("/images/red.png") : S("/images/green.png"));
    SETL("etag", "abcdef");
    SET("content-length", num(q, (i64)d.n));
    SETL("content-type", "image/png");
    SETL("cache-control", "public, max-age=31536000, no-cache");
    body(q, d);
}

H(h_chunked_html) {
    Str act = ARGD("action", ""), k = ARG("key"), v;
    if (str_eq(act, S("continue"))) {
        put_over(q, NEED("key"), S("continue"), ABSENT);
        CTYPE("text/plain");
        BODYL("ok");
        return;
    }
    if (str_eq(act, S("check_chunk1"))) {
        stash_lock(q);
        v = take(q, NEED("key"));
        if (v.p)
            put(q, k, v);
        stash_unlock(q);
        CTYPE("text/plain");
        body(q, str_eq(or_(v, S("")), S("chunk1_sent")) ? S("ready") : S("waiting"));
        return;
    }
    SET("Content-Type", ARGD("mime", "text/fragment"));
    if (str_eq(ARGD("cors", "0"), S("1")))
        SETL("Access-Control-Allow-Origin", "*");
    f64 d = to_num(q, ARGD("delay", "300")) / 1000;
    send_head(q);
    wr(q, ARGD("chunk1", ""));
    if (k.n) {
        put(q, k, S("chunk1_sent"));
        for (int i = 0; i < 200; i++) {
            stash_lock(q);
            v       = take(q, k);
            bool go = str_eq(or_(v, S("")), S("continue"));
            if (v.p && !go)
                put(q, k, v);
            stash_unlock(q);
            if (go || !nap(q, 0.05))
                break;
        }
    } else
        nap(q, d);
    wr(q, ARGD("chunk2", ""));
}

H(h_partial_delay) {
    nap(q, to_int(q, NEED("delay")) / 1000.0);
    BODYL("OK");
}

H(h_32mb) {
    char* c = arena_alloc(&q->a, 1 << 19);
    for (int i = 0; i < 1 << 19; i++)
        c[i] = i & 1 ? 'b' : 'a';
    CTYPE("text/plain");
    send_head(q);
    for (int i = 0; i < 64 && wr(q, str_n(c, 1 << 19)); i++) {
    }
}

/**
 * Encode ASCII text as UTF-16 if enc names it, with a byte order mark for plain "utf-16".
 * @param q (Rq*)
 * @param s (Str)
 * @param enc (Str)
 * @return (Str)
 */
static Str encode_as(Rq* q, Str s, Str enc) {
    bool be = str_ieq(enc, S("utf-16be")), any = str_ieq(enc, S("utf-16"));
    if (!be && !any && !str_ieq(enc, S("utf-16le")))
        return s;
    char* o  = arena_alloc(&q->a, s.n * 2 + 3);
    size_t n = 0;
    if (any) {
        o[n++] = (char)0xFF;
        o[n++] = (char)0xFE;
    }
    for (size_t i = 0; i < s.n; i++) {
        if (be)
            o[n++] = 0;
        o[n++] = s.p[i];
        if (!be)
            o[n++] = 0;
    }
    return str_n(o, n);
}

H(h_qe_blank) {
    ADD("Content-Type", CAT(q, S("text/html; charset="), NEED("encoding")));
    BODYL("");
}

H(h_qe_css_tmpl) {
    Str e = NEED("encoding");
    ADD("Content-Type", CAT(q, S("text/css; charset="), e));
    body(q, encode_as(q, PCT(q, NEED("tmpl"), S("\\0000E5")), e));
}

/**
 * Return the parameter q without decoding it; fails the request when it is missing or empty.
 * @param q (Rq*)
 * @return (Str)
 */
static Str raw_q(Rq* q) {
    Str a, b, v;
    if (!cut(q->query, S("q="), &a, &b))
        fail(q, 500, "no q parameter");
    cut(b, S("&"), &v, &a);
    if (!v.n)
        fail(q, 500, "empty q parameter");
    return v;
}

H(h_qe_resource) {
    Str t = NEED("type"), e = NEED("encoding"), v = raw_q(q), u8_ = S("; charset=utf-8");
    if (str_eq(t, S("html"))) {
        ADD("Content-Type", CAT(q, S("text/html"), u8_));
        body(q, v);
    } else if (str_eq(t, S("css"))) {
        ADD("Content-Type", CAT(q, S("text/css"), u8_));
        body(q, CAT(q, S("#test::before { content:'"), v, S("' }")));
    } else if (str_eq(t, S("js"))) {
        ADD("Content-Type", CAT(q, S("text/javascript"), u8_));
        body(q, CAT(q, NEED("var"), S(" = '"), v, S("';")));
    } else if (str_eq(t, S("worker"))) {
        CTYPE("text/javascript");
        body(q, CAT(q, S("postMessage('"), v, S("'); close();")));
    } else if (str_eq(t, S("sharedworker"))) {
        CTYPE("text/javascript");
        body(q, CAT(q, S("onconnect = function(e) { e.source.postMessage('"), v,
                    S("'); close(); };")));
    } else if (str_starts(t, S("worker_")) || str_starts(t, S("sharedworker_"))) {
        ADD("Content-Type", CAT(q, S("text/javascript; charset="), e));
        body(q, PCT(q, py_lit(q, CAT(q, S("== b'"), t, S("':")).p, 2), e));
    } else if (str_eq(t, S("eventstream"))) {
        CTYPE("text/event-stream");
        body(q, CAT(q, S("data: "), v, S("\n\n")));
    } else if (str_eq(t, S("svg"))) {
        CTYPE("image/svg+xml");
        body(q, CAT(q, S("<svg xmlns='http://www.w3.org/2000/svg'>"), v, S("</svg>")));
    } else if (str_eq(t, S("xmlstylesheet_css"))) {
        ADD("Content-Type", CAT(q, S("application/xhtml+xml; charset="), e));
        body(q, encode_as(q, PCT(q, py_lit(q, "== b'xmlstylesheet_css':", 2), e), e));
    } else if (str_eq(t, S("webvtt"))) {
        CTYPE("text/vtt");
        body(q, CAT(q, S("WEBVTT\n\n00:00:00.000 --> 00:00:01.000\n"), v));
    } else {
        int k                          = str_eq(v, S("%E5")) || str_eq(v, S("%26%23229%3B")) ? 0
                                         : str_eq(v, S("%C3%A5"))                            ? 1
                                         : str_eq(v, S("%3F"))                               ? 2
                                                                                             : 3;
        static const char *const png[] = {"green-1x1", "green-2x2", "green-16x16", "green-256x256"},
                                 *const vid[] = {"A4", "movie_5", "green-at-15", "movie_300"};
        if (str_eq(t, S("png"))) {
            CTYPE("image/png");
            body(q, file_or_fail(q, CAT(q, S("/images/"), str_c(png[k]), S(".png"))));
        } else if (str_eq(t, S("video"))) {
            Str x = NEED("ext");
            body(q, file_or_fail(q, CAT(q, S("/media/"), str_c(vid[k]), S("."), x)));
            ADD("Content-Type", CAT(q, S("video/"), str_eq(x, S("ogv")) ? S("ogg") : x));
        }
    }
}

H(h_qe_stash) {
    Str id = NEED("id"), v;
    if (str_eq(NEED("action"), S("put"))) {
        v = raw_q(q);
        put(q, id, v);
        CTYPE("text/html");
        body(q, CAT(q, S("Put "), v));
        return;
    }
    v = take(q, id);
    if (v.p)
        CTYPE("text/html");
    body(q, or_(v, S("")));
}

H(h_echo_req_header) {
    Str r = str_c(q->row->c), cors, a, b;
    cut(r, S("|"), &cors, &r);
    cut(r, S("|"), &a, &b);
    addz(q, S("Content-Type"), str_c(q->row->a));
    if (cors.n)
        ADDL("Access-Control-Allow-Origin", "*");
    body(q, CAT(q, a, or_(hdrz(q, str_c(q->row->b)), S("")), b));
}

H(h_styling_css) {
    if (HAS("delay"))
        nap(q, to_int(q, ARG("delay")));
    body(q,
         HAS("stylesNotMatchingEnvironment") ? S("h1 {color: brown;}") : S("h1 {color: purple;}"));
}

H(h_css_types) {
    Str one = S("");
    bool j  = HAS("single_header");
    EACH_ARG("value", v) {
        if (j)
            one = CAT(q, one, one.n ? S(", ") : S(""), v);
        else
            ADD("Content-Type", v);
    }
    if (j)
        ADD("Content-Type", one);
    bare(q);
    bare_body(q, S("#target { color: rgb(0, 128, 0) }"));
}

H(h_link_css) {
    bare(q);
    if (HAS("content_type"))
        SET("Content-Type", ARG("content_type"));
    if (HAS("nosniff"))
        SETL("x-content-type-options", "nosniff");
    if (HAS("cors"))
        SETL("Access-Control-Allow-Origin", "*");
    bare_body(q, S("body { background:red }"));
}

H(h_link_header_css) {
    ADDL("Cache-Control", "no-store");
    if (HAS("css")) {
        CTYPE("text/css");
        if (HAS("cors"))
            ADDL("Access-Control-Allow-Origin", "*");
        BODYL(":root { color: rgb(0, 128, 0) }");
        return;
    }
    Str x = ARG("crossorigin");
    ADD("Link", CAT(q, S("<"), NEED("href"), S(">; rel=stylesheet"),
                    x.p ? S("; crossorigin") : S(""), x.n ? CAT(q, S("="), x) : S("")));
    CTYPE("text/html");
    BODYL("<!doctype html>");
}

H(h_count_css) {
    Str id = NEED("id"), v = or_(take(q, id), S("0"));
    if (HAS("count")) {
        body(q, v);
        return;
    }
    put(q, id, num(q, to_int(q, v) + 1));
    CTYPE("text/css");
    BODYL("body {color: red;}");
}

H(h_module_css_controlled) {
    Str k = NEED("key"), act = ARGD("action", "fetch"), o = HDR("Origin"), had;
    bool fetch = str_eq(act, S("fetch"));
    stash_lock(q);
    had   = take(q, k);
    J* st = had.p ? j_parse(q, had)
                  : j_parse(q, S("{\"count\": 0, \"released\": false, \"status\": 200, \"type\": "
                                 "\"text/css\", \"headers\": []}"));
    if (str_eq(act, S("release")))
        j_set(q, st, S("released"), *j_bool(q, true));
    else if (str_eq(act, S("configure"))) {
        j_set(q, st, S("status"), *j_int(q, to_int(q, ARGD("status", "200"))));
        j_set(q, st, S("type"), *j_utf8(q, ARGD("type", "text/css")));
    } else if (fetch) {
        j_set(q, st, S("count"), *j_int(q, to_int(q, j_text(j_get(st, S("count")), S("0"))) + 1));
        J* h = j_new(q, J_OBJ, ABSENT);
        j_add(h, S("referer"), j_utf8(q, or_(HDR("Referer"), S(""))));
        j_add(h, S("cookie"), j_utf8(q, or_(HDR("Cookie"), S(""))));
        j_add(h, S("origin"), j_utf8(q, or_(o, S(""))));
        j_add(j_get(st, S("headers")), ABSENT, h);
    }
    put(q, k, j_dump(q, st));
    stash_unlock(q);
    ADDL("Cache-Control", "no-store");
    if (o.p) {
        ADD("Access-Control-Allow-Origin", o);
        ADDL("Access-Control-Allow-Credentials", "true");
    }
    if (!fetch) {
        CTYPE("application/json");
        body(q, j_dump(q, st));
        return;
    }
    for (f64 end = now_ms() + 60000; j_get(st, S("released"))->t != J_TRUE && now_ms() < end;) {
        if (!nap(q, 0.01))
            return;
        stash_lock(q);
        had = take(q, k);
        if (had.p) {
            put(q, k, had);
            st = j_parse(q, had);
        }
        stash_unlock(q);
    }
    q->status = to_int(q, j_text(j_get(st, S("status")), S("200")));
    ADD("Content-Type", j_text(j_get(st, S("type")), S("")));
    BODYL("span { color: rgb(0, 0, 255); }");
}

H(h_module_css_encoding) {
    CTYPE("text/css; charset=windows-1252");
    body(q, CAT(q, HAS("bom") ? S("\xEF\xBB\xBF") : S(""),
                S("span::before { content: \"\xC3\xA9\"; }")));
}

H(h_meta_refresh_support) {
    SETL("Content-Type", "text/html");
    SET("Refresh", NEED("input"));
    BODYL("<!doctype html>refresh.py\n");
}

H(h_delayed_fail) {
    nap(q, 0.1);
    CTYPE("text/plain");
    BODYL("FAIL");
}

H(h_cors_tester) {
    if (!is_method(q, "GET"))
        fail(q, 400, "Method was not GET");
    if (!HAS("id"))
        fail(q, 400, "No id");
    Str id = ARG("id"), d, line, ck;
    if (HAS("read")) {
        d = take(q, id);
        if (!d.p) {
            json_error(q, 404, S("Tried to read data not yet set"));
            return;
        }
        CTYPE("text/plain");
        body(q, d);
        return;
    }
    if (HAS("cleanup")) {
        take(q, id);
        BODYL("OK");
        return;
    }
    if (HAS("delete-cookie")) {
        set_cookie(q, id, S(""), -1, true, false);
        CTYPE("text/plain");
        BODYL("OK");
        return;
    }
    if (HAS("origin")) {
        SET("Access-Control-Allow-Origin", ARG("origin"));
        SETL("Access-Control-Allow-Credentials", "true");
    }
    ck   = cookie(q, id);
    line = CAT(q, S("cors = "), origin_or(q, S("no")), S(" | cookie = "), or_(ck, S("no")));
    d    = take(q, id);
    put(q, id, d.p ? CAT(q, d, S("\n"), line) : line);
    if (HAS("redirect")) {
        q->status = 302;
        SET("Location", ARG("redirect"));
    } else
        BODYL("WEBVTT\n\n00:00:00.000 --> 00:00:10.000\nTest");
}

H(h_download_stash) {
    Str t = NEED("token"), d = ARG("finish-delay");
    CTYPE("text/html");
    ADDL("X-Content-Type-Options", "nosniff");
    if (HAS("verify-token")) {
        body(q, take(q, t).p ? S("TOKEN_SET") : S("TOKEN_NOT_SET"));
        return;
    }
    if (!d.p) {
        put(q, t, S("1"));
        return;
    }
    f64 s = to_num(q, d) / 1e4;
    ADDL("Content-Disposition", "attachment");
    send_head(q);
    for (int i = 0; i < 10; i++) {
        nap(q, s);
        if (!wr(q, S("\n")))
            return;
    }
    put(q, t, S("1"));
}

H(h_404_image) {
    q->status = 404;
    CTYPE("image/png");
    body(q, b64_decode(q, py_lit(q, "decodebytes(", 0)));
}

H(h_alternate_image) {
    Str id = S("882e0112-2a43-4ff1-9503-658b1a2a8e67");
    stash_lock(q);
    bool on = str_eq(or_(take(q, id), S("0")), S("1"));
    put(q, id, on ? S("0") : S("1"));
    stash_unlock(q);
    CTYPE("image/png");
    ADDL("Cache-Control", "no-store");
    body(q, file_or_fail(q, on ? S("blue-10.png") : S("green.png")));
}

H(h_image_and_stash) {
    Str i = ARG("increment"), r = ARG("read");
    if (r.p && !i.p) {
        body(q, num(q, stash_add(q, r, 0)));
        return;
    }
    if (i.p) {
        stash_add(q, i, 1);
        if (HAS("delay"))
            nap(q, to_num(q, ARG("delay")));
    }
    if (!i.p || HAS("broken")) {
        q->status = 404;
        BODYL("Not found");
        return;
    }
    CTYPE("image/png");
    body(q, file_or_fail(q, S("image.png")));
}

H(h_referrer_img) {
    CTYPE("image/png");
    if (str_eq(or_(HDR("Referer"), S("")), ARGD("expected_referrer", "")))
        body(q, file_or_fail(q, S("image.png")));
    else {
        q->status = 404;
        BODYL("Not found");
    }
}

H(h_timeout_on_seek) {
    Str x = NEED("extension"), d = file_or_fail(q, CAT(q, S("/media/movie_300."), x)),
        r = or_(HDR("Range"), S("")), a = S(""), b = S("");
    f64 v;
    range_of(r, &a, &b);
    i64 lo = parse_num(a, &v) ? (i64)v : 0, hi = parse_num(b, &v) ? (i64)v : (i64)d.n - 1,
        g0 = (i64)d.n / 2, g1 = (i64)((f64)d.n * 0.95);
    bare(q);
    q->close  = true;
    q->status = r.n ? 206 : 200;
    SETL("Accept-Ranges", "bytes");
    SET("Content-Type", CAT(q, S("video/"), x));
    if (r.n)
        SET("Content-Range",
            arena_printf(&q->a, "bytes %lld-%lld/%zu", (long long)lo, (long long)hi, d.n));
    SET("Content-Length", num(q, hi - lo + 1));
    send_head(q);
    if (lo > g0 && lo < g1)
        return;
    if (lo < g0)
        hi = MIN(hi, g0);
    if (hi >= lo && lo >= 0)
        wr(q, str_sub(d, (size_t)lo, (size_t)hi + 1));
}

H(h_form_echo) {
    CTYPE("text/plain");
    Buf b = {0};
    for (size_t i = 0; i < q->body.n; i++)
        buf_printf(&b, "%s%02x", i ? " " : "", (u8)q->body.p[i]);
    body(q, take_buf(q, &b));
}

H(h_file_submission) {
    Str v = POST("testinput");
    if (!v.p)
        fail(q, 500, "no testinput");
    CTYPE("text/html");
    body(q,
         CAT(q, S("<script>parent.postMessage("), j_dump(q, j_raw(q, v)), S(", '*');</script>")));
}

H(h_form_submission) {
    Str ct = or_(HDR("Content-Type"), S("")), eb = ARGD("expected_body", "");
    bool ok = false;
    if (str_eq(ARGD("query", ""), S("1")))
        ok = str_eq(ct, S("application/x-www-form-urlencoded")) ? str_eq(q->body, S("foo=bara"))
             : str_eq(ct, S("text/plain"))                      ? str_eq(q->body, S("qux=baz\r\n"))
                                           : str_eq(or_(POST("foo"), S("")), S("bar"));
    else if (eb.n)
        ok = str_eq(q->body, eb);
    CTYPE("text/plain");
    body(q, ok ? S("OK") : S("FAIL"));
}

H(h_form_header_helper) {
    Str a, b, c;
    if (!cut(q->body, S("="), &a, &b))
        fail(q, 500, "no channel name");
    cut(b, S("="), &c, &a);
    CTYPE("text/html");
    body(q, CAT(q, S("\n<script>\nconst channel = new BroadcastChannel('"), c,
                S("');\nchannel.postMessage('"),
                or_(HDR("Content-Type"), S("")).n ? S("OK") : S("FAIL"),
                S("', '*');\nwindow.close();\n</script>\n")));
}

H(h_inspect_header) {
    Str c = lower(q, NEED("cmd")), id = NEED("id"), h = NEED("header"), v;
    if (str_eq(c, S("put")))
        put(q, id, or_(hdrz(q, h), S("")));
    else if (str_eq(c, S("get"))) {
        v = take(q, id);
        if (v.p)
            addz(q, CAT(q, S("x-request-"), h), v);
    } else {
        json_error(q, 400, S("Bad Command"));
        BODYL("ERROR: Bad Command!");
        return;
    }
    CTYPE("text/plain");
    BODYL("");
}

H(h_ping_headers) {
    Str id = NEED("id");
    BODYL("");
    if (is_method(q, "POST")) {
        J* o = j_new(q, J_OBJ, ABSENT);
        j_add(o, S("content-type"),
              j_raw(q, or_(HDR("Content-Type"), S("no content-type header"))));
        j_add(o, S("ping-from"), j_raw(q, or_(HDR("Ping-From"), S("no ping-from header"))));
        j_add(o, S("ping-to"), j_raw(q, or_(HDR("Ping-To"), S("no ping-to header"))));
        put(q, id, j_dump(q, o));
        q->status = 204;
    } else if (is_method(q, "GET")) {
        CTYPE("application/json");
        body(q, or_(take(q, id), S("\"no headers yet\"")));
    } else
        q->status = 405;
}

H(h_controlled_response) {
    Str k = NEED("key");
    if (str_eq(ARGD("action", "response"), S("release"))) {
        put(q, k, S("1"));
        BODYL("released");
        return;
    }
    SET("Content-Type", NEED("type"));
    SETL("Cache-Control", "no-store");
    if (!wait_key(q, k, ABSENT, 0.01, 30)) {
        q->status = 504;
        BODYL("The test did not release this response");
        return;
    }
    body(q, NEED("body"));
}

H(h_throw) {
    CTYPE("text/javascript");
    ADDL("Cache-control", "public, max-age=100");
    BODYL("throw('fox');");
}

H(h_milk) {
    addz(q, S("Content-Type"), str_c(q->row->a));
    ADD("Access-Control-Allow-Origin", NEED("origin"));
    ADDL("Access-Control-Allow-Credentials", "true");
    body(q, str_c(str_eq(or_(cookie(q, S("milk")), S("")), S("1")) ? q->row->b : q->row->c));
}

H(h_milk_script) {
    if (HDR("Origin").p) {
        set_cors(q);
        SETL("Access-Control-Allow-Methods", "GET");
    }
    if (is_method(q, "OPTIONS")) {
        BODYL("");
        return;
    }
    CTYPE("text/javascript");
    body(q, str_eq(or_(cookie(q, S("milk")), S("")), S("1")) ? S("var included = true;")
                                                             : S("var included = false;"));
}

H(h_load_error) {
    Str t = NEED("test");
    if (!t.n)
        fail(q, 500, "bad test name");
    for (size_t i = 0; i < t.n; i++)
        if (!wordch((u8)t.p[i]))
            fail(q, 500, "bad test name");
    CTYPE("text/javascript");
    if (str_find(t, S("_load")) >= 0) {
        body(q, CAT(q, str_c(q->row->a), t, S(".executed = true;")));
        return;
    }
    if (q->row->c)
        q->status = 404;
    body(q, CAT(q, str_c(q->row->b), t,
                S(".test.step(function() { assert_unreached(\"404 script should not be "
                  "executed\"); });")));
}

H(h_record_fetch) {
    Str k = ARG("key"), a = ARG("action");
    if (!k.p || !a.p) {
        json_error(q, 400, S("Not enough parameters"));
        return;
    }
    int n = to_int(q, or_(take(q, k), S("0")));
    if (str_eq(a, S("incCount"))) {
        put(q, k, num(q, n + 1));
        SETL("Content-Type", "text/css");
        BODYL("#test { background-color: #FF0000; }");
    } else if (str_eq(a, S("getCount"))) {
        SETL("Content-Type", "text/json");
        body(q, arena_printf(&q->a, "{\"count\": %d }", n));
    } else
        json_error(q, 400, S("Invalid action"));
}

H(h_log) {
    int id = to_int(q, NEED("id")), s = to_int(q, NEED("sec"));
    CTYPE("text/javascript");
    nap(q, s);
    body(q, arena_printf(&q->a, "log('%d')", id));
}

H(h_module_fetch) {
    Str k = NEED("key"), m = ARGD("mode", "fail-first");
    if (str_eq(ARGD("action", ""), S("stat"))) {
        SETL("Content-Type", "text/plain");
        body(q, num(q, stash_add(q, k, 0)));
        return;
    }
    int n = stash_add(q, k, 1);
    if (str_eq(m, S("always-fail")) || (str_eq(m, S("fail-first")) && n == 1)) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("not found");
    } else {
        SETL("Content-Type", "application/javascript");
        BODYL("export default 'hello';");
    }
}

H(h_check_cookie) {
    Str id = NEED("id"), c = cookie(q, NEED("cookieName"));
    CTYPE("text/javascript");
    ADD("Access-Control-Allow-Origin", NEED("origin"));
    ADDL("Access-Control-Allow-Credentials", "true");
    body(q, CAT(q, S("window."), id, S(" = '"),
                !c.p                ? S("not found")
                : str_eq(c, S("1")) ? S("found")
                                    : CAT(q, S("different value: "), c),
                S("';")));
}

H(h_delayed_module) {
    nap(q, to_num(q, ARGD("ms", "500")) / 1000);
    ADDL("Content-type", "text/javascript");
    BODYL("export let delayedLoaded = true;");
}

H(h_moving_iframe) {
    Str kind = ARGD("inlineOrExternal", "null"), res = ARGD("result", "success"),
        t   = str_eq(ARGD("type", "classic"), S("classic")) ? S("text/javascript") : S("module"), b;
    bool in = str_eq(kind, S("inline")), ex = str_eq(kind, S("external")),
         em   = str_eq(kind, S("empty-src"));
    char* pad = arena_alloc(&q->a, 100001);
    memset(pad, 'A', 100000);
    SETL("Content-Type", "text/html; charset=utf-8");
    SETL("Transfer-Encoding", "chunked");
    b = CAT(q, py_lit(q, "Start parsing.", 0),
            str_eq(ARGD("hasBlockingStylesheet", "true"), S("true"))
                ? PCT(q, py_lit(q, "if hasBlockingStylesheet:", 0), rnd(q))
                : S(""),
            py_lit(q, "random.random()", 0),
            in || ex || em ? py_lit(q, "inlineOrExternal == b\"empty-src\":\n        body += ", 0)
                           : S(""),
            str_n(pad, 100000));
    send_head(q);
    wr_chunk(q, b);
    if (in || ex || em)
        nap(q, 1);
    b = S("");
    if (in)
        b = CAT(q, PCT(q, py_lit(q, "if inlineOrExternal == b\"inline\":\n", 0), t),
                str_eq(res, S("parse-error")) ? S("1=2 parse error\n") : S(""),
                py_lit(q, "1=2 parse error\\n\"", 0));
    else if (ex)
        b = PCT(q, py_lit(q, "elif inlineOrExternal == b\"external\":", 0), t, res, rnd(q));
    else if (em)
        b = PCT(q, py_lit(q, "elif inlineOrExternal == b\"empty-src\":", 0), t);
    pad = arena_alloc(&q->a, 100001);
    memset(pad, 'B', 100000);
    wr_chunk(q, CAT(q, b, str_n(pad, 100000)));
    wr(q, S("0\r\n\r\n"));
}

H(h_slow_flag) {
    Str r = ARGD("result", "success");
    if (str_eq(r, S("css"))) {
        nap(q, 3);
        CTYPE("text/css");
        BODYL("");
        return;
    }
    nap(q, 2);
    if (str_eq(r, S("fetch-error"))) {
        q->status = 404;
        CTYPE("text/plain");
        BODYL("window.didExecute = \"fetch error\";");
        return;
    }
    CTYPE("text/javascript");
    body(q, str_eq(r, S("parse-error")) ? S("1=2 parse error;") : py_lit(q, "time.sleep(2)", 0));
}

/**
 * Send an empty line every 10 ms until something is stashed under tok, at most limit seconds.
 * @param q (Rq*)
 * @param tok (Str)
 * @param limit (f64)
 * @return (void)
 */
static void drip_until(Rq* q, Str tok, f64 limit) {
    for (f64 end = now_ms() + limit * 1000; !take(q, tok).p && now_ms() < end;)
        if (!wr(q, S("\n")) || !nap(q, 0.01))
            return;
}

H(h_controlled_css) {
    Str t = NEED("token");
    SETL("Cache-Control", "no-store");
    if (is_method(q, "POST")) {
        put(q, t, S("1"));
        BODYL("");
        return;
    }
    SETL("Content-Type", "text/css");
    send_head(q);
    drip_until(q, t, 3600);
}

H(h_slow_js) {
    Str t = NEED("token");
    SETL("Cache-Control", "no-store");
    if (is_method(q, "POST")) {
        put_over(q, t, S("1"), ABSENT);
        BODYL("");
        return;
    }
    SETL("Content-Type", "text/javascript");
    send_head(q);
    drip_until(q, t, 5);
    wr(q, S("window.oldScriptRan = true;\n"));
}

H(h_custom_response) {
    Str k = ARG("key"), had, act = ARGD("action", ""), v, a, b, type = S("application/javascript");
    int ne = 0, runs = 0, st = 200;
    if (!k.p) {
        json_error(q, 400, S("Error: no key"));
        return;
    }
    had = take(q, k);
    if (had.p) {
        cut(had, S(" "), &a, &had);
        ne = to_int(q, a);
        cut(had, S(" "), &a, &had);
        runs = to_int(q, a);
        cut(had, S(" "), &a, &b);
        st   = to_int(q, a);
        type = b;
    }
#define KEEP() put(q, k, CAT(q, arena_printf(&q->a, "%d %d %d ", ne, runs, st), type))
    if (str_eq(act, S("stat"))) {
        KEEP();
        SETL("Content-Type", "text/plain");
        body(q, num(q, runs));
        return;
    }
    if (str_eq(act, S("reset-stat"))) {
        runs = 0;
        KEEP();
        SETL("Content-Type", "text/plain");
        BODYL("OK");
        return;
    }
    if (str_eq(act, S("set"))) {
        if ((v = ARG("code")).p)
            st = to_int(q, v);
        if ((v = ARG("content-type")).p)
            type = v;
        if ((v = ARG("network-error")).p)
            ne = str_ieq(v, S("true"));
        KEEP();
        SETL("Content-Type", "text/plain");
        BODYL("OK");
        return;
    }
    runs++;
    KEEP();
    if (ne) {
        q->close = true;
        wr(q, S(""));
        return;
    }
    SET("Content-Type", type);
    q->status = st;
    body(q, str_eq(type, S("application/javascript")) ? S("export default 'hello';")
            : str_eq(type, S("application/json"))     ? S("{\"hello\": \"world\"}")
            : str_eq(type, S("text/css")) ? S("#test { background-color: rgb(0, 255, 0); }")
                                          : S("42"));
}

H(h_with_ctype) {
    Str f = ARG("fn"), t = ARG("ct"), d = f.n && t.p ? try_file(q, f) : ABSENT;
    if (!d.p) {
        json_error(q, 400, S("Not enough parameters or file not found"));
        return;
    }
    SET("Content-Type", t);
    body(q, d);
}

H(h_text_js_swap) {
    Str k = ARG("key");
    if (!k.p) {
        json_error(q, 400, S("Not enough parameters"));
        return;
    }
    bool first = stash_add(q, k, 1) == 1;
    if (first == (q->row->a != NULL)) {
        SETL("Content-Type", "application/javascript");
        BODYL("export default 'world';");
    } else {
        SETL("Content-Type", "text/plain");
        BODYL("hello");
    }
}

H(h_a_download_404) {
    Str s = S("Some content for the masses."), b = S("");
    for (int i = 0; i < 100; i++)
        b = CAT(q, b, s);
    q->status = 404;
    CTYPE("text/html");
    body(q, b);
}

H(h_chunked_response) {
    Str k = NEED("key");
    if (str_eq(ARGD("action", ""), S("continue"))) {
        put_over(q, k, S("continue"), ABSENT);
        CTYPE("text/plain");
        ADDL("Cache-Control", "no-store");
        BODYL("ok");
        return;
    }
    SET("Content-Type", ARGD("content_type", "text/html; charset=utf-8"));
    SETL("Cache-Control", "no-store");
    SETL("X-Content-Type-Options", "nosniff");
    send_head(q);
    wr(q, ARGD("chunk1", ""));
    wait_key(q, k, ABSENT, 0.02, 5);
    wr(q, ARGD("chunk2", ""));
}

H(h_spec_charset_script) {
    Str t = NEED("uuid"), c = NEED("character"), old = take(q, t);
    if (!old.n) {
        put(q, t, c);
        old = S("NOT LOADED PREVIOUSLY");
    }
    bare(q);
    SETL("Content-Type", "text/javascript");
    bare_body(q, CAT(q, S("parent.postMessage(\"token: "), t, S(", character: "), c,
                     S(", previous character: "), old, S(", byte: \xE6\", \"*\");")));
}

H(h_spec_charset_page) {
    Str t = NEED("uuid");
    bare(q);
    SETL("Content-Type", "text/html");
    bare_body(q, CAT(q, S("<!DOCTYPE html><script src=\"script.py?uuid="), t,
                     S("&character=&#x03B6;\"></script>")));
    nap(q, 0.2);
    wr(q, S("<meta charset=\"windows-1251\"><p>Test: \xE6</p>"));
}

H(h_no_linked_stash) {
    Str id = NEED("uuid"), at = S("/expect-no-linked-resources/");
    if (str_eq(NEED("action"), S("put"))) {
        stash_put_at(q, id, id, at);
        BODYL("ok");
        return;
    }
    Str v = stash_take_at(q, id, at);
    if (v.p)
        body(q, v);
}

H(h_spec_stash) {
    Str id = NEED("uuid"), a, b, l;
    if (!str_eq(NEED("action"), S("put"))) {
        l = take(q, id);
        if (l.p)
            body(q, l);
        return;
    }
    if (!cut(q->query, S("&encodingcheck="), &a, &b))
        fail(q, 500, "no encodingcheck");
    cut(b, S("&encodingcheck="), &a, &l);
    l        = CAT(q, S("param-encodingcheck: "), a, S("\r\n"));
    bool any = false;
    for (size_t i = 0; i < q->h.n; i++) {
        Header h = q->h.p[i];
        if (!str_eq(h.name, S("Origin")) && !str_eq(h.name, S("Accept")) &&
            !str_eq(h.name, S("Referer")))
            continue;
        l   = CAT(q, l, any ? S("\r\n") : S(""), h.name, S(": "), h.value);
        any = true;
    }
    put(q, id, l);
    BODYL("");
}

H(h_xmldecl_trickle) {
    bare(q);
    SETL("Content-Type", "text/html");
    send_head(q);
    Str s = S("<?xml version=\"1.0\" encoding=\"windows-1251\"?");
    for (size_t i = 0; i < s.n && wr(q, str_sub(s, i, i + 1)); i++)
        nap(q, 0.05);
    wr(q, py_lit(q, "time.sleep(0.05)", 0));
}

H(h_slow_executor) {
    nap(q, to_num(q, ARGD("delay", "4")));
    CTYPE("text/html");
    ADDL("Cache-Control", "no-store");
    body(q, py_lit(q, "b\"no-store\")], ", 0));
}

H(h_active_parser) {
    CTYPE("text/html; charset=utf-8");
    ADDL("Cache-Control", "no-store");
    body(q, CAT(q,
                S("<!DOCTYPE html>\n<div id=\"before-open\">initial</div>\n<script>setTimeout(() "
                  "=> window.parent.onFrameActiveParserReady(), 0);</script>\n<script "
                  "src=\"slow-js.py?token="),
                ARGD("token", "0"),
                S("\"></script>\n<div id=\"after-blocked-script\">unreachable</div>\n")));
}

H(h_http_refresh) {
    ADD("Refresh", q->query.n ? q->query : S("0"));
    CTYPE("text/html");
    BODYL("");
}

H(h_meta_refresh) {
    CTYPE("text/html");
    body(q, CAT(q, S("<meta http-equiv=refresh content="), q->query.n ? q->query : S("0"), S(">")));
}

H(h_slow_png) {
    nap(q, 2);
    body(q, b64_decode(q, py_lit(q, "decodebytes(", 0)));
}

H(h_promise_script) {
    CTYPE("application/javascript");
    if (!str_eq(ARGD("allow", "false"), S("false")))
        ADDL("Access-Control-Allow-Origin", "*");
    body(q, py_lit(q, "body = ", 0));
}

#include "wptserve_sw.h"

#define FC "/fetch/compression-dictionary/resources/"
#define FA "/fetch/api/resources/"
#define FCO "/fetch/cross-origin-resource-policy/resources/"
#define SFS "/common/security-features/subresource/"
#define CK "/cookies/resources/"
#define XR "/xhr/resources/"
#define SCR "/html/semantics/scripting-1/the-script-element/"
#define LNK "/html/semantics/document-metadata/the-link-element/"
#define OIS "/html/webappapis/dynamic-markup-insertion/opening-the-input-stream/resources/"
#define COEP "/html/cross-origin-embedder-policy/"
#define QE "/html/infrastructure/urls/resolving-urls/query-encoding/resources/"
#define NAV "/html/browsers/browsing-the-web/"
#define URLS "/css/css-values/urls/support/"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
static const PyRow py_rows[] = {
    {"/common/CustomCorsResponse.py", h_CustomCorsResponse},
    {"/common/echo.py", h_echo},
    {"/common/redirect-opt-in.py", h_redirect_opt_in},
    {"/common/redirect.py", h_common_redirect},
    {"/common/refresh.py", h_refresh},
    {"/common/slow-redirect.py", h_slow_redirect},
    {"/common/slow.py", h_slow},
    {"/common/dispatcher/dispatcher.py", h_dispatcher},
    {SFS "empty.py", h_sf_template, "text/plain"},
    {SFS "document.py", h_sf_template, "text/html", "document.html.template"},
    {SFS "worker.py", h_sf_template, "application/javascript", "worker.js.template"},
    {SFS "shared-worker.py", h_sf_template, "application/javascript", "shared-worker.js.template"},
    {SFS "script.py", h_sf_template, "application/javascript", "script.js.template"},
    {SFS "xhr.py", h_sf_xhr},
    {SFS "audio.py", h_sf_media, "audio/wav", "/webaudio/resources/sin_440Hz_-6dBFS_1s.wav"},
    {SFS "video.py", h_sf_media, "video/webm", "/media/movie_5.webm"},
    {SFS "font.py", h_sf_font},
    {SFS "svg.py", h_sf_svg},
    {SFS "stylesheet.py", h_sf_stylesheet},
    {SFS "image.py", h_sf_image},
    {SFS "static-import.py", h_sf_static_import},
    {SFS "referrer.py", h_sf_referrer},
    {"/common/security-features/scope/document.py", h_sf_scope, "document"},
    {"/common/security-features/scope/worker.py", h_sf_scope},
    {CK "cookie.py", h_ck_cookie},
    {CK "drop.py", h_ck_drop},
    {CK "dropSameSite.py", h_ck_drop_list,
     "samesite_strict samesite_lax samesite_none samesite_unspecified"},
    {CK "dropSameSiteMultiAttribute.py", h_ck_drop_list,
     "samesite_unsupported! samesite_unsupported_none! samesite_unsupported_lax "
     "samesite_unsupported_strict samesite_none_unsupported! samesite_lax_unsupported! "
     "samesite_strict_unsupported! samesite_lax_none!"},
    {CK "dropSameSiteNone.py", h_ck_drop_list, "samesite_none_insecure samesite_none_secure!"},
    {CK "dropSecure.py", h_ck_drop_list, "alone_secure alone_insecure"},
    {CK "echo-json.py", h_ck_echo_json},
    {CK "imgIfMatch.py", h_ck_img},
    {CK "list-cookies-for-script.py", h_ck_list_script},
    {CK "list.py", h_ck_list},
    {CK "postToParent.py", h_ck_post},
    {CK "redirectWithCORSHeaders.py", h_ck_redirect},
    {CK "set-cookie.py", h_ck_set_cookie},
    {CK "set.py", h_ck_set},
    {CK "setSameSite.py", h_ck_set_list,
     "samesite_strict|SameSite=Strict; path=/\nsamesite_lax|SameSite=Lax; "
     "path=/\nsamesite_none|SameSite=None; path=/; Secure\nsamesite_unspecified|path=/",
     "nav"},
    {CK "setSameSiteDomain.py", h_ck_set_list,
     "samesite_strict|SameSite=Strict; path=/; domain=$H\nsamesite_lax|SameSite=Lax; path=/; "
     "domain=$H\nsamesite_none|SameSite=None; path=/; Secure; "
     "domain=$H\nsamesite_unspecified|path=/; domain=$H",
     "nav"},
    {CK "setSameSiteMultiAttribute.py", h_ck_set_list,
     "samesite_unsupported|SameSite=Unsupported; path=/; "
     "Secure\nsamesite_unsupported_none|SameSite=None; path=/; "
     "Secure\nsamesite_unsupported_lax|SameSite=Lax; path=/\n"
     "samesite_unsupported_strict|SameSite=Strict; "
     "path=/\nsamesite_none_unsupported|SameSite=Unsupported; path=/; "
     "Secure\nsamesite_lax_unsupported|SameSite=Unsupported; path=/; "
     "Secure\nsamesite_strict_unsupported|SameSite=Unsupported; path=/; Secure\n"
     "samesite_lax_none|SameSite=None; path=/; Secure\nsamesite_lax_strict|SameSite=Strict; "
     "path=/\nsamesite_strict_lax|SameSite=Lax; path=/",
     "nav"},
    {CK "setSameSiteNone.py", h_ck_set_list,
     "samesite_none_insecure|SameSite=None; path=/\nsamesite_none_secure|SameSite=None; Secure; "
     "path=/"},
    {CK "setSecure.py", h_ck_set_list, "alone_secure|secure; path=/\nalone_insecure|path=/"},
    {"/cookies/path/resources/echo.py", h_ck_path_echo},
    {"/cookies/partitioned-cookies/resources/redirect-and-echo-cookie-header.py",
     h_ck_redirect_echo},
    {"/cookies/domain/support/idn.py", h_ck_idn},
    {FA "authentication.py", h_f_authentication},
    {FA "stored-credentials/authentication.py", h_f_authentication},
    {FA "bad-chunk-encoding.py", h_f_bad_chunk},
    {FA "cache.py", h_f_cache},
    {FA "clean-stash.py", h_f_clean_stash},
    {FA "dump-authorization-header.py", h_f_dump_auth},
    {FA "stored-credentials/dump-authorization-header.py", h_f_dump_auth},
    {FA "echo-content.py", h_f_echo_content},
    {"/FileAPI/file/resources/echo-content-escaped.py", h_echo_escaped},
    {FA "echo-header-bytes.py", h_f_echo_header_bytes},
    {FA "huge-response.py", h_f_huge},
    {FA "infinite-slow-response.py", h_f_infinite},
    {FA "inspect-headers.py", h_f_inspect_headers},
    {FA "method.py", h_f_method},
    {FA "preflight-unterminated-body.py", h_f_preflight_unterminated},
    {FA "preflight.py", h_f_preflight},
    {FA "redirect-empty-location.py", h_f_redirect_empty},
    {FA "redirect.py", h_f_redirect},
    {FA "script-with-header.py", h_f_script_header},
    {FA "stash-put.py", h_f_stash_put},
    {FA "stash-take.py", h_f_stash_take},
    {FA "stashed-chunk.py", h_f_stashed_chunk},
    {FA "status.py", h_status},
    {FA "trickle.py", h_f_trickle},
    {"/fetch/api/request/resources/cache.py", h_f_request_cache},
    {"/fetch/connection-pool/resources/network-partition-key.py", h_partition_key},
    {"/fetch/content-disposition/resources/multiple-content-disposition.h2.py",
     h_content_disposition},
    {"/fetch/content-encoding/br/resources/bad-br-body.py", h_bad_encoding, "br",
     "not actually br"},
    {"/fetch/content-encoding/gzip/resources/bad-gzip-body.py", h_bad_encoding, "gzip",
     "not actually gzip"},
    {"/fetch/content-encoding/zstd/resources/bad-zstd-body.py", h_bad_encoding, "zstd",
     "not actually zstd"},
    {"/fetch/content-length/resources/content-length.py", h_raw_length},
    {"/fetch/content-type/resources/content-type.py", h_raw_ctype},
    {"/fetch/corb/resources/sniffable-resource.py", h_sniffable},
    {FCO "hello.py", h_corp, NULL, "hello"},
    {FCO "script.py", h_corp, NULL, ""},
    {FCO "iframe.py", h_corp_iframe},
    {FCO "image.py", h_corp_image},
    {FCO "redirect.py", h_corp_redirect},
    {"/fetch/h1-parsing/resources/document-with-0x00-in-header.py", h_nul_header, "text/html",
     "<!doctype html><script>top.frameLoaded=true</script><b>This is a document.</b>"},
    {"/fetch/h1-parsing/resources/script-with-0x00-in-header.py", h_nul_header, "text/javascript",
     "var thisIsJavaScript = 0"},
    {"/fetch/h1-parsing/resources/message.py", h_raw_message},
    {"/fetch/h1-parsing/resources/status-code.py", h_raw_status},
    {"/fetch/http-cache/resources/cached_pragma_immutable_rand.py", h_cached_pragma,
     "max-age=2592000, immutable"},
    {"/fetch/http-cache/resources/cached_pragma_rand.py", h_cached_pragma,
     "max-age=2592000, public"},
    {"/fetch/http-cache/resources/http-cache.py", h_http_cache},
    {"/fetch/http-cache/resources/securedimage.py", h_securedimage},
    {"/fetch/local-network-access/resources/target.py", h_lna_target},
    {"/fetch/nosniff/resources/css.py", h_nosniff_css},
    {"/fetch/nosniff/resources/image.py", h_nosniff_image},
    {"/fetch/nosniff/resources/js.py", h_nosniff_js},
    {"/fetch/nosniff/resources/nosniff.py", h_raw_nosniff},
    {"/fetch/nosniff/resources/worker.py", h_nosniff_worker},
    {"/fetch/orb/resources/ping.py", h_orb_ping},
    {"/fetch/origin/resources/redirect-and-stash.py", h_origin_stash},
    {"/fetch/origin/resources/referrer-policy.py", h_origin_policy},
    {"/fetch/range/resources/long-wav.py", h_long_wav},
    {"/fetch/range/resources/partial-script.py", h_partial_script},
    {"/fetch/range/resources/partial-text.py", h_partial_text},
    {"/fetch/range/resources/stash-take.py", h_range_take},
    {"/fetch/range/resources/video-with-aged-proxy-cache.py", h_aged_video},
    {"/fetch/range/resources/video-with-range.py", h_video_range},
    {"/fetch/redirect-navigate/302-found-post-handler.py", h_found_post},
    {"/fetch/stale-while-revalidate/resources/stale-css.py", h_stale_css},
    {"/fetch/stale-while-revalidate/resources/stale-image.py", h_stale_image},
    {"/fetch/stale-while-revalidate/resources/stale-script.py", h_stale_script},
    {FC "clear-site-data.py", h_cd_clear},
    {FC "compressed-data.py", h_cd_compressed},
    {FC "echo-headers.py", h_cd_echo},
    {FC "echo-headers2.py", h_cd_echo},
    {FC "register-dictionary-network-error.py", h_cd_neterror},
    {FC "register-dictionary.py", h_cd_register},
    {FC "register-dictionary.h2.py", h_cd_register},
    {"/fetch/fetch-later/resources/get_beacon.py", h_beacon_get},
    {"/fetch/fetch-later/resources/set_beacon.py", h_beacon_set},
    {"/fetch/metadata/resources/echo-as-json.py", h_fm_json},
    {"/fetch/metadata/resources/echo-as-script.py", h_fm_script},
    {"/fetch/metadata/resources/header-link.py", h_fm_link},
    {"/fetch/metadata/resources/post-to-owner.py", h_fm_owner},
    {"/fetch/metadata/resources/record-header.py", h_fm_record},
    {"/fetch/metadata/resources/record-headers.py", h_fm_records},
    {"/fetch/metadata/resources/redirect-stashed.py", h_fm_redirect_stashed},
    {XR "accept.py", h_x_echo_header, "accept"},
    {XR "access-control-allow-lists.py", h_x_accept_lists},
    {XR "access-control-allow-with-body.py", h_x_allow_body},
    {XR "access-control-auth-basic.py", h_x_auth_basic},
    {XR "access-control-basic-allow-no-credentials.py", h_x_allow, "o"},
    {XR "access-control-basic-allow-star.py", h_x_allow, "*"},
    {XR "access-control-basic-allow.py", h_x_allow, "c"},
    {XR "access-control-basic-cors-safelisted-request-headers.py", h_x_safelisted},
    {XR "access-control-basic-cors-safelisted-response-headers.py", h_x_safelisted_resp},
    {XR "access-control-basic-denied.py", h_x_denied},
    {XR "access-control-basic-options-not-supported.py", h_x_no_options},
    {XR "access-control-basic-preflight-cache-invalidation.py", h_x_preflight_cache, "i"},
    {XR "access-control-basic-preflight-cache-timeout.py", h_x_preflight_cache, "t"},
    {XR "access-control-basic-preflight-cache.py", h_x_preflight_cache, "c"},
    {XR "access-control-basic-put-allow.py", h_x_put_allow},
    {XR "access-control-cookie.py", h_x_ac_cookie},
    {XR "access-control-origin-header.py", h_x_origin_header},
    {XR "access-control-preflight-denied.py", h_x_preflight_denied},
    {XR "access-control-preflight-request-allow-headers-returns-star.py", h_x_pf_star, "*"},
    {XR "access-control-preflight-request-header-returns-origin.py", h_x_pf_star, "X-Test", "o"},
    {XR "access-control-preflight-request-header-lowercase.py", h_x_pf_lower},
    {XR "access-control-preflight-request-header-sorted.py", h_x_pf_sorted},
    {XR "access-control-preflight-request-headers-origin.py", h_x_pf_origin},
    {XR "access-control-preflight-request-invalid-status.py", h_x_pf_status},
    {XR "access-control-preflight-request-must-not-contain-cookie.py", h_x_pf_cookie},
    {XR "authentication.py", h_x_authentication},
    {XR "auth1/auth.py", h_x_authentication},
    {XR "auth2/auth.py", h_x_authentication},
    {XR "auth3/auth.py", h_x_authentication},
    {XR "auth4/auth.py", h_x_authentication},
    {XR "auth9/auth.py", h_x_authentication},
    {XR "auth10/auth.py", h_x_authentication},
    {XR "auth11/auth.py", h_x_authentication},
    {XR "auth2/corsenabled.py", h_x_corsenabled_auth, "authorization, x-user, x-pass"},
    {XR "auth7/corsenabled.py", h_x_corsenabled_auth, "authorization, x-user, x-pass"},
    {XR "auth8/corsenabled-no-authorize.py", h_x_corsenabled_auth, "x-user, x-pass"},
    {XR "auth5/auth.py", h_x_auth_fixed, "lenient"},
    {XR "auth6/auth.py", h_x_auth_fixed},
    {XR "bad-chunk-encoding.py", h_x_bad_chunk},
    {XR "chunked.py", h_x_chunked},
    {XR "conditional.py", h_x_conditional},
    {XR "content-in-chunks.py", h_x_in_chunks},
    {XR "content.py", h_x_content},
    {XR "cors-upload-listener-timing.py", h_x_upload_timing},
    {XR "corsenabled.py", h_x_corsenabled},
    {XR "delay.py", h_x_delay},
    {XR "echo-content-cors.py", h_x_echo_cors},
    {XR "echo-content-type.py", h_x_echo_ctype},
    {XR "echo-headers.py", h_x_echo_headers},
    {XR "echo-method.py", h_x_echo_method},
    {XR "empty-div-utf8-html.py", h_fixed, "text/html;charset=utf-8", "<!DOCTYPE html><div></div>"},
    {XR "form.py", h_x_form},
    {XR "get-set-cookie.py", h_x_get_set_cookie},
    {XR "gzip.py", h_x_compress, "gzip"},
    {XR "zlib.py", h_x_compress, "deflate"},
    {XR "header-user-agent.py", h_x_user_agent},
    {XR "headers.py", h_x_headers},
    {XR "img-utf8-html.py", h_fixed, "text/html;charset=utf-8", "<img>foo"},
    {XR "infinite-redirects.py", h_x_infinite_redirect},
    {XR "inspect-headers.py", h_x_inspect_headers},
    {XR "invalid-utf8-html.py", h_fixed, "text/html;charset=utf-8", "\xFF"},
    {XR "invalid-utf8.py", h_fixed, "application/json", "{\"key\":\"\xFF\"}"},
    {XR "json-with-bom.py", h_fixed, "application/json", "\xEF\xBB\xBF{\"key\":\"value\"}"},
    {XR "last-modified.py", h_x_last_modified},
    {XR "no-custom-header-on-preflight.py", h_x_no_custom},
    {XR "parse-headers.py", h_x_parse_headers},
    {XR "redirect-cors.py", h_x_redirect_cors},
    {XR "redirect.py", h_x_redirect},
    {XR "requri.py", h_x_requri},
    {XR "reset-token.py", h_x_reset_token},
    {XR "shift-jis-html.py", h_fixed, "text/html;charset=shift-jis", "\x83\x65\x83\x58\x83\x67"},
    {XR "status.py", h_status},
    {XR "trickle.py", h_x_trickle},
    {XR "upload.py", h_x_upload},
    {XR "win-1252-html.py", h_fixed, "text/html;charset=windows-1252", "\xC3\xBF"},
    {XR "win-1252-xml.py", h_fixed, "application/xml;charset=windows-1252", "<\xFF/>"},
    {"/encoding/resources/json-charset.py", h_json_charset},
    {"/encoding/resources/single-byte-raw.py", h_single_byte},
    {"/encoding/resources/text-html-meta-charset.py", h_html_meta_charset},
    {"/encoding/resources/text-plain-charset.py", h_text_charset},
    {"/dom/nodes/encoding.py", h_dom_encoding},
    {"/dom/nodes/Document-contentType/support/contenttype_setter.py", h_ctype_setter},
    {"/url/resources/percent-encoding.py", h_percent_encoding},
    {"/images/blue-png-cachable.py", h_file, "image/png", "/images/blue.png", "max-age=3600"},
    {"/websockets/cookies/support/set-cookie.py", h_ws_set_cookie},
    {"/websockets/opening-handshake/resources/redirect_response.py", h_ws_redirect},
    {"/websockets/security/check.py", h_ws_check},
    {"/websockets/resources/accept-handshake.py", h_ws_accept},
    {"/css/css-fonts/font-display/support/optional-font-stylesheet-change.py", h_font_change},
    {"/css/css-images/support/object-fit-stale-image.py", h_object_fit_stale},
    {"/css/css-scroll-snap/scroll-initial-target/stash.py", h_stash_body, NULL, "ok", "key"},
    {"/css/css-scroll-snap/snap-after-relayout/multiple-aligned-targets/stash.py", h_stash_body,
     NULL, "ok", "key"},
    {"/css/css-sizing/responsive-iframe/resources/slow-image.py", h_slow_image},
    {URLS "cross-origin-credentials.py", h_cross_origin_credentials},
    {URLS "font-referrer-policy.py", h_referrer_css, "font/truetype", "/fonts/Ahem.ttf", "font"},
    {URLS "image-referrer-policy.py", h_referrer_image},
    {URLS "stylesheet-referrer-policy.py", h_referrer_css, "text/css", "#test { color: green; }"},
    {URLS "svg-filter-referrer-policy.py", h_referrer_css, "image/svg+xml",
     "<svg width=\"0\" height=\"0\" xmlns=\"http://www.w3.org/2000/svg\" "
     "version=\"1.1\"><defs><filter id=\"MyFilter\" "
     "color-interpolation-filters=\"sRGB\"><feColorMatrix type=\"hueRotate\" "
     "values=\"90\"/></filter></defs></svg>"},
    {"/css/css-view-transitions/navigation/resources/render-blocking-stylesheet.py",
     h_render_blocking},
    {"/css/fetching/support/echo-css.py", h_echo_css},
    {"/css/fetching/support/echo-headers.py", h_css_echo_headers},
    {"/css/selectors/media/support/stall-resume.py", h_stall_resume},
    {NAV "back-forward-cache/resources/slow.py", h_bfcache_slow},
    {NAV "history-traversal/resources/unset_context_name_stash.py", h_name_stash},
    {"/html/browsers/windows/resources/window-name-stash.py", h_name_stash},
    {NAV "navigating-across-documents/refresh/resources/refresh-with-svg.py", h_refresh_svg},
    {NAV "navigating-across-documents/refresh/resources/refresh.py", h_refresh_txt},
    {NAV "navigating-across-documents/resources/no-cache-single-redirect.py", h_single_redirect},
    {NAV "navigating-across-documents/resources/redirect.py", h_redirect},
    {NAV "overlapping-navigations-and-traversals/resources/slow.py", h_sleep_html},
    {NAV "remote-context-helper/resources/executor-window.py", h_executor_window},
    {"/html/browsers/history/the-location-interface/resources/reload_post_1-1.py", h_reload_post},
    {"/html/browsers/origin/origin-keyed-agent-clusters/resources/send-oac-header.py", h_oac},
    {COEP "credentialless/resources/redirect_none_to_credentialless.py", h_none_to_credentialless,
     "|header(cross-origin-embedder-policy, credentialless)|header(cross-origin-resource-policy, "
     "cross-origin)"},
    {"/html/document-isolation-policy/resources/redirect_none_to_credentialless.py",
     h_none_to_credentialless, "|header(document-isolation-policy, isolate-and-credentialless)"},
    {COEP "credentialless/resources/soft-update-sw.py", h_soft_update_sw},
    {COEP "resources/corp-image.py", h_corp_png},
    {COEP "resources/dedicated-worker-supporting-revalidation.py", h_revalidating_worker},
    {COEP "resources/empty-coep.py", h_policy_values, "text/html", "Cross-Origin-Embedder-Policy"},
    {COEP "resources/report.py", h_report},
    {COEP "resources/shared-worker-fetch.js.py", h_policy_values, "text/javascript",
     "Cross-Origin-Embedder-Policy", "body = "},
    {"/html/document-isolation-policy/resources/shared-worker-fetch.js.py", h_policy_values,
     "text/javascript", "Document-Isolation-Policy", "body = "},
    {"/html/document-isolation-policy/resources/header-parsing-frame.py", h_policy_values,
     "text/html", "Document-Isolation-Policy", "body = "},
    {"/html/document-isolation-policy/resources/report.py", h_report, "corp"},
    {"/html/cross-origin-opener-policy/resources/coop-coep.py", h_coop_coep},
    {"/html/cross-origin-opener-policy/resources/csp-sandbox.py", h_csp_sandbox},
    {"/html/cross-origin-opener-policy/resources/redirect.py", h_coop_redirect},
    {"/html/dom/elements/images/image.py", h_dom_image},
    {"/html/dom/partial-updates/tentative/resources/chunked-html.py", h_chunked_html},
    {"/html/dom/partial-updates/tentative/resources/delay.py", h_partial_delay},
    {"/html/editing/dnd/resources/32mb.py", h_32mb},
    {QE "blank.py", h_qe_blank},
    {QE "css-tmpl.py", h_qe_css_tmpl},
    {QE "resource.py", h_qe_resource},
    {QE "stash.py", h_qe_stash},
    {"/html/infrastructure/urls/terminology-0/resources/echo-referrer-text.py", h_echo_req_header,
     "text/plain", "Referer", "||"},
    {"/html/semantics/document-metadata/interactions-of-styling-and-scripting/stylesheet.py",
     h_styling_css},
    {LNK "resources/css-content-types.py", h_css_types},
    {LNK "resources/css.py", h_link_css},
    {LNK "resources/link-header-stylesheet-crossorigin.py", h_link_header_css},
    {LNK "stylesheet.py", h_count_css},
    {LNK "tentative/module-stylesheet-controlled.py", h_module_css_controlled},
    {LNK "tentative/module-stylesheet-encoding.py", h_module_css_encoding},
    {"/html/semantics/document-metadata/the-meta-element/pragma-directives/"
     "attr-meta-http-equiv-refresh/support/refresh.py",
     h_meta_refresh_support},
    {"/html/semantics/embedded-content/media-elements/loading-the-media-resource/resources/"
     "delayed-broken-video.py",
     h_delayed_fail},
    {"/html/semantics/embedded-content/media-elements/track/track-element/cors/support/"
     "cors-tester.py",
     h_cors_tester},
    {"/html/semantics/embedded-content/the-iframe-element/stash.py", h_stash_body, NULL, "", "id"},
    {"/html/semantics/embedded-content/the-iframe-element/support/download_stash.py",
     h_download_stash},
    {"/html/semantics/embedded-content/the-img-element/404-response-with-actual-image-data.py",
     h_404_image},
    {"/html/semantics/embedded-content/the-img-element/resources/image-alternate-no-store.py",
     h_alternate_image},
    {"/html/semantics/embedded-content/the-img-element/resources/image-and-stash.py",
     h_image_and_stash},
    {"/html/semantics/embedded-content/the-img-element/resources/referrer-checker-img.py",
     h_referrer_img},
    {"/html/semantics/embedded-content/the-video-element/timeout_on_seek.py", h_timeout_on_seek},
    {"/html/semantics/forms/form-submission-0/form-echo.py", h_form_echo},
    {"/html/semantics/forms/form-submission-0/resources/file-submission.py", h_file_submission},
    {"/html/semantics/forms/form-submission-0/resources/form-submission.py", h_form_submission},
    {"/html/semantics/forms/form-submission-target/form-target-iframe-helper.py", h_fixed,
     "text/plain", "OK"},
    {"/html/semantics/forms/form-submission-target/resources/form-target-request-header-helper.py",
     h_form_header_helper},
    {"/html/semantics/links/downloading-resources/resources/inspect-header.py", h_inspect_header},
    {"/html/semantics/links/hyperlink-auditing/resources/stash-headers.py", h_ping_headers},
    {"/html/semantics/resources/controlled-response.py", h_controlled_response},
    {"/html/semantics/text-level-semantics/the-a-element/a-download-404.py", h_a_download_404},
    {SCR "cacheable-script-throw.py", h_throw},
    {SCR "css-module/resources/cross-origin.py", h_milk, "text/css", ".requestHadCookies { }",
     ".requestDidNotHaveCookies { }"},
    {SCR "json-module/cross-origin.py", h_milk, "application/json", "{\"requestHadCookies\": true}",
     "{\"requestHadCookies\": false}"},
    {SCR "text-module/cross-origin.py", h_milk, "text/plain", "request had cookies",
     "request did not have cookies"},
    {SCR "resources/cross-origin.py", h_milk_script},
    {SCR "css-module/resources/load-error-events.py", h_load_error,
     "import \"./basic.css\" with { type: \"css\"}; ",
     "import \"./not_found.css\" with { type: \"css\"}; "},
    {SCR "json-module/load-error-events.py", h_load_error,
     "import \"./module.json\" with { type: \"json\"}; ",
     "import \"./not_found.json\" with { type: \"json\"}; "},
    {SCR "text-module/load-error-events.py", h_load_error,
     "import \"./file.txt\" with { type: \"text\" }; ",
     "import \"./not_found.txt\" with { type: \"text\" }; "},
    {SCR "resources/load-error-events.py", h_load_error, "\"use strict\"; ", "\"use strict\"; ",
     "404"},
    {SCR "css-module/resources/record-fetch.py", h_record_fetch},
    {SCR "css-module/resources/referrer-checker.py", h_echo_req_header, "text/css", "Referer",
     "cors|.referrer { content: \"|\" }"},
    {SCR "json-module/referrer-checker.py", h_echo_req_header, "application/json", "Referer",
     "cors|{\"referrer\": \"|\"}"},
    {SCR "text-module/referrer-checker.py", h_echo_req_header, "text/plain", "Referer", "cors||"},
    {SCR "module/resources/referrer-checker.py", h_echo_req_header, "text/javascript", "Referer",
     "cors|export const referrer = '|';"},
    {SCR "json-module/http-accept-header-checker.py", h_echo_req_header, "application/json",
     "Accept", "cors|{\"accept\": \"|\"}"},
    {SCR "text-module/http-accept-header-checker.py", h_echo_req_header, "text/plain", "Accept",
     "cors||"},
    {SCR "log.py", h_log},
    {SCR "module-fetch-tester.py", h_module_fetch},
    {SCR "module/dynamic-import/beta/redirect.py", h_redirect},
    {SCR "module/resources/check-cookie.py", h_check_cookie},
    {SCR "module/resources/delayed-modulescript.py", h_delayed_module},
    {SCR "moving-between-documents/resources/moving-between-documents-iframe.py", h_moving_iframe},
    {SCR "moving-between-documents/resources/slow-flag-setter.py", h_slow_flag},
    {SCR "resources/controlled-stylesheet.py", h_controlled_css},
    {SCR "script-not-found-not-executed.py", h_fixed, "text/javascript",
     "test1_token = \"script executed\";", "404"},
    {SCR "script-not-found-not-executed-2.py", h_fixed, "text/javascript",
     "test2_token = \"script executed\";"},
    {SCR "serve-custom-response.py", h_custom_response},
    {SCR "serve-with-content-type.py", h_with_ctype},
    {SCR "text-module/serve-js-then-text.py", h_text_js_swap, "js first"},
    {SCR "text-module/serve-text-then-js.py", h_text_js_swap},
    {"/html/syntax/charset/resources/bogus-charset-http-valid-meta.py", h_fixed,
     "text/html;charset=this-is-not-a-charset", "<meta charset=windows-1251>\xA2\n"},
    {"/html/syntax/charset/resources/bogus-charset-http.py", h_fixed,
     "text/html;charset=this-is-not-a-charset", "\xA2\n"},
    {"/html/syntax/parsing/resources/chunked-response.py", h_chunked_response},
    {"/html/syntax/speculative-charset/support/script.py", h_spec_charset_script},
    {"/html/syntax/speculative-charset/support/speculative-script.py", h_spec_charset_page},
    {"/html/syntax/speculative-parsing/expect-no-linked-resources/resources/stash.py",
     h_no_linked_stash},
    {"/html/syntax/speculative-parsing/resources/stash.py", h_spec_stash},
    {"/html/syntax/xmldecl/support/trickle.py", h_xmldecl_trickle},
    {"/html/user-activation/resources/slow-remote-executor.py", h_slow_executor},
    {OIS "active-parser-frame.py", h_active_parser},
    {OIS "http-refresh.py", h_http_refresh},
    {OIS "meta-refresh.py", h_meta_refresh},
    {OIS "slow-js.py", h_slow_js},
    {OIS "slow-png.py", h_slow_png},
    {"/html/webappapis/scripting/processing-model-2/unhandled-promise-rejections/support/"
     "promise-access-control.py",
     h_promise_script},
};
#pragma clang diagnostic pop

/**
 * Return the table row of a handler's path, NULL if there is none.
 * @param path (Str)
 * @return (const PyRow*)
 */
static const PyRow* py_find(Str path) {
    for (size_t i = 0; i < ARRAY_LEN(py_rows); i++)
        if (str_eq(path, str_c(py_rows[i].path)))
            return &py_rows[i];
    for (size_t i = 0; i < ARRAY_LEN(sw_rows); i++)
        if (str_eq(path, str_c(sw_rows[i].path)))
            return &sw_rows[i];
    return NULL;
}
