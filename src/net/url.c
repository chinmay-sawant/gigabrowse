#include "internal.h"
#include "dom.h"

typedef struct Part {
    size_t at, n;
} Part;

typedef struct Rec {
    Buf b;
    Part scheme, user, pass, host, path, query, frag;
    i32 port;
    bool has_host, has_query, has_frag, opaque, special, file;
} Rec;

/**
 * Return a part of the record, borrowed until the next addition; never a NULL Str.
 * @param r (const Rec*)
 * @param p (Part)
 * @return (Str)
 */
static Str part(const Rec* r, Part p) { return p.n ? str_n(r->b.p + p.at, p.n) : S(""); }

/**
 * Append a string to the record's buffer as a new part.
 * @param r (Rec*)
 * @param s (Str)
 * @return (Part)
 */
static Part add(Rec* r, Str s) {
    Part p = {r->b.n, s.n};
    buf_puts(&r->b, s);
    return p;
}

/**
 * Append a string, percent-encoded with a PE_* set, as a new part.
 * @param r (Rec*)
 * @param s (Str)
 * @param set (u8)
 * @return (Part)
 */
static Part add_enc(Rec* r, Str s, u8 set) {
    Part p = {r->b.n, 0};
    pe_encode(s, set, &r->b);
    p.n = r->b.n - p.at;
    return p;
}

/**
 * Tell whether a scheme is special and give its default port, -1 when it has none.
 * @param s (Str)
 * @param port (i32*)
 * @return (bool)
 */
static bool scheme_info(Str s, i32* port) {
    static const struct {
        Str name;
        i32 port;
    } t[] = {{S("https"), 443}, {S("http"), 80}, {S("file"), -1},
             {S("wss"), 443},   {S("ws"), 80},   {S("ftp"), 21}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (str_eq(s, t[i].name)) {
            *port = t[i].port;
            return true;
        }
    *port = -1;
    return false;
}

/**
 * Return the default port of the record's scheme, or -1.
 * @param r (const Rec*)
 * @return (i32)
 */
static i32 default_port(const Rec* r) {
    i32 p;
    scheme_info(part(r, r->scheme), &p);
    return p;
}

/**
 * Set the scheme, lower-cased, and the flags that follow from it.
 * @param r (Rec*)
 * @param s (Str)
 * @return (void)
 */
static void set_scheme(Rec* r, Str s) {
    i32 port;
    r->scheme = add(r, s);
    for (size_t i = 0; i < s.n; i++)
        r->b.p[r->scheme.at + i] = (char)ch_lower((u8)s.p[i]);
    r->special = scheme_info(part(r, r->scheme), &port);
    r->file    = str_eq(part(r, r->scheme), S("file"));
}

/**
 * Run the URL serializer: lay the parts out as an href in one allocation, with slices for each.
 * @param r (const Rec*)
 * @param out (Url*)
 * @return (void)
 */
static void finish(const Rec* r, Url* out) {
    Str scheme = part(r, r->scheme), user = part(r, r->user), pass = part(r, r->pass),
        host = part(r, r->host), path = part(r, r->path), query = part(r, r->query),
        frag = part(r, r->frag);
    Buf h    = {0};
    buf_reserve(&h, scheme.n + user.n + pass.n + host.n + path.n + query.n + frag.n + 20);
    Url u = {.port         = r->port,
             .has_host     = r->has_host,
             .has_query    = r->has_query,
             .has_fragment = r->has_frag,
             .opaque_path  = r->opaque};
#define PUT(field, s)                                                                              \
    do {                                                                                           \
        buf_puts(&h, s);                                                                           \
        u.field = str_n(h.p + h.n - (s).n, (s).n);                                                 \
    } while (0)
    PUT(scheme, scheme);
    buf_putc(&h, ':');
    if (r->has_host)
        buf_puts(&h, S("//"));
    PUT(username, user);
    if (pass.n)
        buf_putc(&h, ':');
    PUT(password, pass);
    if (user.n || pass.n)
        buf_putc(&h, '@');
    PUT(host, host);
    if (r->port >= 0)
        buf_printf(&h, ":%d", r->port);
    if (!r->has_host && !r->opaque && path.n >= 2 && path.p[0] == '/' && path.p[1] == '/')
        buf_puts(&h, S("/."));
    PUT(path, path);
    if (r->has_query)
        buf_putc(&h, '?');
    PUT(query, query);
    if (r->has_frag)
        buf_putc(&h, '#');
    PUT(fragment, frag);
#undef PUT
    u.href = buf_str(&h);
    *out   = u;
}

typedef struct P {
    Rec r;
    Str s;
    const Url* base;
    const char* enc;
} P;

/**
 * Return the byte at i, or -1 at the end of the input.
 * @param p (const P*)
 * @param i (size_t)
 * @return (int)
 */
static int at(const P* p, size_t i) { return i < p->s.n ? (u8)p->s.p[i] : -1; }

/**
 * Tell whether c separates path segments; a backslash does in special URLs.
 * @param p (const P*)
 * @param c (int)
 * @return (bool)
 */
static bool slash(const P* p, int c) { return c == '/' || (c == '\\' && p->r.special); }

/**
 * Return the index of the first byte at or after i that is no slash or backslash.
 * @param p (const P*)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t skip_slashes(const P* p, size_t i) {
    while (at(p, i) == '/' || at(p, i) == '\\')
        i++;
    return i;
}

/**
 * Return the index of the first / ? # (and \ when special), or of the end.
 * @param p (const P*)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t authority_end(const P* p, size_t i) {
    while (i < p->s.n && !slash(p, at(p, i)) && at(p, i) != '?' && at(p, i) != '#')
        i++;
    return i;
}

/**
 * Tell whether s is a Windows drive letter such as "C:" or "C|".
 * @param s (Str)
 * @return (bool)
 */
static bool drive_letter(Str s) {
    return s.n == 2 && ch_alpha((u8)s.p[0]) && (s.p[1] == ':' || s.p[1] == '|');
}

/**
 * Tell whether the input at i starts with a Windows drive letter.
 * @param p (const P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool starts_with_drive(const P* p, size_t i) {
    int c = at(p, i + 2);
    return drive_letter(str_sub(p->s, i, i + 2)) &&
           (c < 0 || c == '/' || c == '\\' || c == '?' || c == '#');
}

/**
 * Run "percent-encode after encoding" for a legacy encoding. enc_encode() writes unencodable
 * characters as "&#N;", which must come out as %26%23N%3B while real ampersands stay. So real ones
 * travel as \1\3, and \1 as \1\2; ASCII passes through every legacy encoder unchanged.
 * @param s (Str)
 * @param enc (const char*)
 * @param set (u8)
 * @param out (Buf*)
 * @return (void)
 */
static void encode_legacy(Str s, const char* enc, u8 set, Buf* out) {
    Buf in = {0}, bytes = {0};
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '&')
            buf_puts(&in, S("\1\3"));
        else if (s.p[i] == 1)
            buf_puts(&in, S("\1\2"));
        else
            buf_putc(&in, s.p[i]);
    }
    enc_encode(enc, buf_str(&in), true, &bytes);
    bool ref = false, wide = false, jis = !strcmp(enc, "ISO-2022-JP");
    for (size_t i = 0; i < bytes.n; i++) {
        char c = bytes.p[i];
        if (jis && c == 0x1B && i + 1 < bytes.n)
            wide = bytes.p[i + 1] == '$';
        if (wide) {
            pe_encode(str_n(&c, 1), set, out);
            continue;
        }
        if (c == 1 && i + 1 < bytes.n) {
            buf_puts(out, bytes.p[++i] == 3 ? S("&") : S("%01"));
            continue;
        }
        if (c == '&') {
            ref = true;
            buf_puts(out, S("%26"));
        } else if (ref && c == '#')
            buf_puts(out, S("%23"));
        else if (ref && c == ';') {
            ref = false;
            buf_puts(out, S("%3B"));
        } else
            pe_encode(str_n(&c, 1), set, out);
    }
    buf_free(&in);
    buf_free(&bytes);
}

/**
 * Set the query, in the document's legacy encoding for special URLs that have one.
 * @param p (P*)
 * @param q (Str)
 * @return (void)
 */
static void set_query(P* p, Str q) {
    Rec* r       = &p->r;
    u8 set       = r->special ? PE_SPECIAL_QUERY : PE_QUERY;
    Str sch      = part(r, r->scheme);
    r->has_query = true;
    if (p->enc && r->special && !str_eq(sch, S("ws")) && !str_eq(sch, S("wss"))) {
        r->query.at = r->b.n;
        encode_legacy(q, p->enc, set, &r->b);
        r->query.n = r->b.n - r->query.at;
    } else
        r->query = add_enc(r, q, set);
}

/**
 * Set the percent-encoded fragment.
 * @param p (P*)
 * @param f (Str)
 * @return (void)
 */
static void set_fragment(P* p, Str f) {
    p->r.has_frag = true;
    p->r.frag     = add_enc(&p->r, f, PE_FRAGMENT);
}

/**
 * Parse query and fragment from i, which is at '?', '#' or the end; always true.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool tail(P* p, size_t i) {
    if (at(p, i) == '?') {
        size_t j = ++i;
        while (j < p->s.n && p->s.p[j] != '#')
            j++;
        set_query(p, str_sub(p->s, i, j));
        i = j;
    }
    if (at(p, i) == '#')
        set_fragment(p, str_sub(p->s, i + 1, p->s.n));
    return true;
}

/**
 * Shorten the path by one segment; the drive letter of a file URL stays.
 * @param r (Rec*)
 * @return (void)
 */
static void shorten(Rec* r) {
    Str path = part(r, r->path);
    if (r->file && path.n == 3 && ch_alpha((u8)path.p[1]) && path.p[2] == ':')
        return;
    while (path.n && path.p[--path.n] != '/') {
    }
    r->path.n = path.n;
    r->b.n    = r->path.at + path.n;
}

/**
 * Number of dots in a "." or ".." segment, with "%2e" spellings; else 0.
 * @param s (Str)
 * @return (int)
 */
static int dot_segment(Str s) {
    int n = 0;
    for (size_t i = 0; i < s.n; n++) {
        if (s.p[i] == '.')
            i++;
        else if (i + 2 < s.n && s.p[i] == '%' && s.p[i + 1] == '2' && (s.p[i + 2] | 32) == 'e')
            i += 3;
        else
            return 0;
        if (n == 2)
            return 0;
    }
    return n;
}

/**
 * Start an empty path at the end of the buffer.
 * @param r (Rec*)
 * @return (void)
 */
static void path_begin(Rec* r) { r->path = (Part){r->b.n, 0}; }

/**
 * Run the path state from i. With `whole`, '?' and '#' belong to the path (pathname setter).
 * r->path must be the last part.
 * @param p (P*)
 * @param i (size_t)
 * @param whole (bool)
 * @return (bool)
 */
static bool parse_path(P* p, size_t i, bool whole) {
    Rec* r = &p->r;
    for (;;) {
        size_t j = i;
        int c;
        while ((c = at(p, j)) >= 0 && !slash(p, c) && (whole || (c != '?' && c != '#')))
            j++;
        Str seg   = str_sub(p->s, i, j);
        int dots  = dot_segment(seg);
        bool more = slash(p, c);
        if (dots == 2)
            shorten(r);
        if (dots) {
            if (!more)
                buf_putc(&r->b, '/');
        } else {
            bool drive = r->file && r->path.n == 0 && drive_letter(seg);
            buf_putc(&r->b, '/');
            pe_encode(seg, PE_PATH, &r->b);
            if (drive)
                r->b.p[r->b.n - 1] = ':';
        }
        r->path.n = r->b.n - r->path.at;
        if (!more)
            return whole || tail(p, j);
        i = j + 1;
    }
}

/**
 * Run the path start state: parse path, query and fragment from i.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool path_start(P* p, size_t i) {
    path_begin(&p->r);
    int c = at(p, i);
    if (!p->r.special && (c < 0 || c == '?' || c == '#'))
        return tail(p, i);
    return parse_path(p, i + slash(p, c), false);
}

/**
 * Run the opaque path state: everything from i up to query and fragment is one path.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool parse_opaque(P* p, size_t i) {
    size_t j = i, k;
    while (j < p->s.n && p->s.p[j] != '?' && p->s.p[j] != '#')
        j++;
    k           = j > i && j < p->s.n && p->s.p[j - 1] == ' ' ? j - 1 : j;
    p->r.opaque = true;
    p->r.path   = add_enc(&p->r, str_sub(p->s, i, k), PE_C0);
    if (k < j) {
        buf_puts(&p->r.b, S("%20"));
        p->r.path.n += 3;
    }
    return tail(p, j);
}

/**
 * Parse and set the host; false when it is invalid or missing where a scheme needs one.
 * @param r (Rec*)
 * @param h (Str)
 * @return (bool)
 */
static bool set_host(Rec* r, Str h) {
    size_t from = r->b.n;
    if (h.n ? !host_parse(h, !r->special, &r->b) : r->special && !r->file)
        return false;
    r->host = (Part){from, r->b.n - from};
    if (r->file && str_eq(part(r, r->host), S("localhost")))
        r->host.n = 0;
    r->has_host = true;
    return true;
}

/**
 * Return the index of the colon before the port in [i, e), or e; brackets hide colons.
 * @param p (const P*)
 * @param i (size_t)
 * @param e (size_t)
 * @return (size_t)
 */
static size_t host_end(const P* p, size_t i, size_t e) {
    bool brackets = false;
    for (; i < e; i++) {
        char c = p->s.p[i];
        if (c == '[')
            brackets = true;
        else if (c == ']')
            brackets = false;
        else if (c == ':' && !brackets)
            break;
    }
    return i;
}

/**
 * Set the port from digits, at least one; false above 65535.
 * @param r (Rec*)
 * @param digits (Str)
 * @return (bool)
 */
static bool set_port(Rec* r, Str digits) {
    u32 v = 0;
    for (size_t i = 0; i < digits.n; i++)
        if ((v = v * 10 + (u32)(digits.p[i] - '0')) > 65535)
            return false;
    r->port = (i32)v == default_port(r) ? -1 : (i32)v;
    return true;
}

/**
 * Return the index of the first byte at or after i that is no digit.
 * @param p (const P*)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t digits_end(const P* p, size_t i) {
    while (at(p, i) >= 0 && ch_digit(at(p, i)))
        i++;
    return i;
}

/**
 * Run the authority, host and port states, then parse the rest; i is behind the slashes.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool parse_authority(P* p, size_t i) {
    Rec* r   = &p->r;
    size_t e = authority_end(p, i), user_end = e;
    while (user_end > i && p->s.p[user_end - 1] != '@')
        user_end--;
    if (user_end > i) {
        size_t c = i, last = user_end - 1;
        while (c < last && p->s.p[c] != ':')
            c++;
        r->user = add_enc(r, str_sub(p->s, i, c), PE_USERINFO);
        r->pass = add_enc(r, str_sub(p->s, c + 1, last), PE_USERINFO);
        i       = user_end;
        if (i == e)
            return false;
    }
    size_t h = host_end(p, i, e);
    if ((h == i && h < e) || !set_host(r, str_sub(p->s, i, h)))
        return false;
    if (h < e) {
        size_t d = digits_end(p, h + 1);
        if (d != e || (d > h + 1 && !set_port(r, str_sub(p->s, h + 1, d))))
            return false;
    }
    return path_start(p, e);
}

/**
 * Take user, password, host and port from the base URL.
 * @param p (P*)
 * @return (void)
 */
static void copy_authority(P* p) {
    Rec* r       = &p->r;
    const Url* b = p->base;
    r->user      = add(r, b->username);
    r->pass      = add(r, b->password);
    r->host      = add(r, b->host);
    r->has_host  = b->has_host;
    r->port      = b->port;
}

/**
 * Take the query from the base URL.
 * @param p (P*)
 * @return (void)
 */
static void copy_query(P* p) {
    p->r.has_query = p->base->has_query;
    p->r.query     = add(&p->r, p->base->query);
}

/**
 * Run the relative state: parse from i against a base URL of the same scheme that has a path.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool parse_relative(P* p, size_t i) {
    Rec* r = &p->r;
    if (slash(p, at(p, i))) {
        int c = at(p, i + 1);
        if (r->special && slash(p, c))
            return parse_authority(p, skip_slashes(p, i + 2));
        if (c == '/')
            return parse_authority(p, i + 2);
        copy_authority(p);
        path_begin(r);
        return parse_path(p, i + 1, false);
    }
    copy_authority(p);
    r->path = add(r, p->base->path);
    if (at(p, i) < 0 || at(p, i) == '#')
        copy_query(p);
    if (at(p, i) < 0 || at(p, i) == '#' || at(p, i) == '?')
        return tail(p, i);
    shorten(r);
    return parse_path(p, i, false);
}

/**
 * Run the file state: parse from i, against the base when that is a file URL too.
 * @param p (P*)
 * @param i (size_t)
 * @return (bool)
 */
static bool parse_file(P* p, size_t i) {
    Rec* r       = &p->r;
    const Url* b = p->base && str_eq(p->base->scheme, S("file")) ? p->base : NULL;
    r->has_host  = true;
    if (slash(p, at(p, i))) {
        if (slash(p, at(p, i + 1))) {
            i += 2;
            size_t e = authority_end(p, i);
            Str h    = str_sub(p->s, i, e);
            if (drive_letter(h)) {
                path_begin(r);
                return parse_path(p, i, false);
            }
            return set_host(r, h) && path_start(p, e);
        }
        i++;
        if (b)
            r->host = add(r, b->host);
        path_begin(r);
        if (b && !starts_with_drive(p, i) && b->path.n >= 3 && ch_alpha((u8)b->path.p[1]) &&
            b->path.p[2] == ':' && (b->path.n == 3 || b->path.p[3] == '/'))
            r->path = add(r, str_sub(b->path, 0, 3));
        return parse_path(p, i, false);
    }
    if (!b) {
        path_begin(r);
        return parse_path(p, i, false);
    }
    r->host = add(r, b->host);
    r->path = add(r, b->path);
    if (at(p, i) < 0 || at(p, i) == '#')
        copy_query(p);
    if (at(p, i) < 0 || at(p, i) == '#' || at(p, i) == '?')
        return tail(p, i);
    if (starts_with_drive(p, i))
        path_begin(r);
    else
        shorten(r);
    return parse_path(p, i, false);
}

/**
 * Return the length of the scheme at the start of the input, 0 when there is none.
 * @param p (const P*)
 * @return (size_t)
 */
static size_t scheme_end(const P* p) {
    size_t i = 0;
    int c;
    if (at(p, 0) >= 0 && ch_alpha(at(p, 0)))
        while ((c = at(p, i)) >= 0 &&
               (ch_alpha(c) || ch_digit(c) || c == '+' || c == '-' || c == '.'))
            i++;
    return i;
}

/**
 * Run the basic URL parser over the cleaned input; false on failure.
 * @param p (P*)
 * @return (bool)
 */
static bool parse(P* p) {
    Rec* r       = &p->r;
    const Url* b = p->base;
    size_t i     = scheme_end(p);
    if (i && at(p, i) == ':') {
        set_scheme(r, str_sub(p->s, 0, i++));
        if (r->file)
            return parse_file(p, i);
        bool two = at(p, i) == '/' && at(p, i + 1) == '/';
        if (r->special)
            return b && !two && str_eq(b->scheme, part(r, r->scheme))
                       ? parse_relative(p, i)
                       : parse_authority(p, skip_slashes(p, i));
        if (two)
            return parse_authority(p, i + 2);
        if (at(p, i) != '/')
            return parse_opaque(p, i);
        path_begin(r);
        return parse_path(p, i + 1, false);
    }
    if (!b || (b->opaque_path && at(p, 0) != '#'))
        return false;
    set_scheme(r, b->scheme);
    if (b->opaque_path) {
        r->opaque = true;
        r->path   = add(r, b->path);
        copy_query(p);
        return tail(p, 0);
    }
    return r->file ? parse_file(p, 0) : parse_relative(p, 0);
}

/**
 * Return the scalar value string without tabs and newlines. Borrows `in` when it is already clean.
 * @param in (Str)
 * @param trim (bool)
 * @param tmp (Buf*)
 * @return (Str)
 */
static Str clean(Str in, bool trim, Buf* tmp) {
    if (trim) {
        while (in.n && (u8)in.p[0] <= ' ') {
            in.p++;
            in.n--;
        }
        while (in.n && (u8)in.p[in.n - 1] <= ' ')
            in.n--;
    }
    size_t i = 0;
#define DIRTY(c) ((c) >= 0x80 || (c) == '\t' || (c) == '\n' || (c) == '\r')
    while (i < in.n && !DIRTY((u8)in.p[i]))
        i++;
    if (i == in.n)
        return in;
    buf_reserve(tmp, in.n + 8);
    buf_put(tmp, in.p, i);
    for (const char *p = in.p + i, *e = in.p + in.n; p < e;) {
        u8 c = (u8)*p;
        if (!DIRTY(c)) {
            buf_putc(tmp, *p++);
            continue;
        }
        if (c < 0x80) {
            p++;
            continue;
        }
        u32 cp = utf8_next(&p, e);
        buf_put_cp(tmp, cp >= 0xD800 && cp <= 0xDFFF ? CP_BAD : cp);
    }
#undef DIRTY
    return buf_str(tmp);
}

/**
 * Return name, or NULL for UTF-8 and every encoding whose output encoding is UTF-8.
 * @param name (const char*)
 * @return (const char*)
 */
static const char* output_encoding(const char* name) {
    if (!name || !*name)
        return NULL;
    Str s = str_c(name);
    if (str_ieq(s, S("utf-8")) || str_ieq(s, S("utf8")) || str_ieq(s, S("replacement")) ||
        str_ieq(str_sub(s, 0, 6), S("utf-16")))
        return NULL;
    return name;
}

/**
 * Parse a URL whose query is encoded in a legacy encoding; NULL means UTF-8. As url_parse.
 * @param in (Str)
 * @param base (const Url*)
 * @param query_encoding (const char*)
 * @param out (Url*)
 * @return (bool)
 */
bool url_parse_enc(Str in, const Url* base, const char* query_encoding, Url* out) {
    Buf tmp = {0};
    P p     = {.r.port = -1, .base = base, .enc = output_encoding(query_encoding)};
    p.s     = clean(in, true, &tmp);
    bool ok = parse(&p);
    if (ok)
        finish(&p.r, out);
    else
        *out = (Url){.port = -1};
    buf_free(&p.r.b);
    buf_free(&tmp);
    return ok;
}

/**
 * Parse a URL against an optional base; false on failure, else release out with url_free.
 * @param in (Str)
 * @param base (const Url*)
 * @param out (Url*)
 * @return (bool)
 */
bool url_parse(Str in, const Url* base, Url* out) { return url_parse_enc(in, base, NULL, out); }

/**
 * Free a URL and reset it to an empty one.
 * @param u (Url*)
 * @return (void)
 */
void url_free(Url* u) {
    free((char*)u->href.p);
    *u = (Url){.port = -1};
}

/**
 * Break a URL up into a record that the setters can change.
 * @param r (Rec*)
 * @param u (const Url*)
 * @return (void)
 */
static void load(Rec* r, const Url* u) {
    *r = (Rec){.port      = u->port,
               .has_host  = u->has_host,
               .has_query = u->has_query,
               .has_frag  = u->has_fragment,
               .opaque    = u->opaque_path};
    buf_reserve(&r->b, u->href.n + 64);
    set_scheme(r, u->scheme);
    r->user  = add(r, u->username);
    r->pass  = add(r, u->password);
    r->host  = add(r, u->host);
    r->path  = add(r, u->path);
    r->query = add(r, u->query);
    r->frag  = add(r, u->fragment);
}

/**
 * Make an independent copy; out is not freed first.
 * @param u (const Url*)
 * @param out (Url*)
 * @return (void)
 */
void url_copy(const Url* u, Url* out) {
    if (!u->href.p) {
        *out = *u;
        return;
    }
    Rec r;
    load(&r, u);
    finish(&r, out);
    buf_free(&r.b);
}

/**
 * Tell whether the scheme is special: http, https, ws, wss, ftp or file.
 * @param u (const Url*)
 * @return (bool)
 */
bool url_is_special(const Url* u) {
    i32 port;
    return scheme_info(u->scheme, &port);
}

/**
 * Run the protocol setter; false when no scheme parses, true also when the change is not allowed.
 * @param p (P*)
 * @return (bool)
 */
static bool set_protocol(P* p) {
    Rec* r   = &p->r;
    size_t i = scheme_end(p);
    if (!i || (i < p->s.n && p->s.p[i] != ':'))
        return false;
    Part old     = r->scheme;
    bool special = r->special, file = r->file;
    set_scheme(r, str_sub(p->s, 0, i));
    if (special != r->special || (r->file && (r->user.n || r->pass.n || r->port >= 0)) ||
        (file && !r->host.n)) {
        r->scheme  = old;
        r->special = special;
        r->file    = file;
    } else if (r->port == default_port(r))
        r->port = -1;
    return true;
}

/**
 * Run the host setter, or the hostname setter when name_only is set; false when invalid.
 * @param p (P*)
 * @param name_only (bool)
 * @return (bool)
 */
static bool set_host_port(P* p, bool name_only) {
    Rec* r   = &p->r;
    size_t e = authority_end(p, 0), h = r->file ? e : host_end(p, 0, e);
    if (h < e && (!h || name_only))
        return false;
    if (!h && (r->user.n || r->pass.n || r->port >= 0))
        return false;
    if (!set_host(r, str_sub(p->s, 0, h)))
        return false;
    size_t d = digits_end(p, h + 1);
    return h == e || (d > h + 1 && set_port(r, str_sub(p->s, h + 1, d)));
}

/**
 * Set user name or password, percent-encoded. They do not go through the parser, so tabs and
 * newlines survive as escapes.
 * @param r (Rec*)
 * @param which (UrlPart)
 * @param v (Str)
 * @return (void)
 */
static void set_user_info(Rec* r, UrlPart which, Str v) {
    Buf b = {0};
    for (const char *q = v.p, *e = q + v.n; q < e;) {
        u32 cp = utf8_next(&q, e);
        buf_put_cp(&b, cp >= 0xD800 && cp <= 0xDFFF ? CP_BAD : cp);
    }
    *(which == URL_USERNAME ? &r->user : &r->pass) = add_enc(r, buf_str(&b), PE_USERINFO);
    buf_free(&b);
}

/**
 * Set a part of the record from the cleaned value in p; empty when the value had nothing at all.
 * @param p (P*)
 * @param which (UrlPart)
 * @param empty (bool)
 * @return (bool) false when the value does not parse for that part
 */
static bool set_parsed(P* p, UrlPart which, bool empty) {
    Rec* r = &p->r;
    switch (which) {
    case URL_PROTOCOL:
        return set_protocol(p);
    case URL_HOST:
        return set_host_port(p, false);
    case URL_HOSTNAME:
        return set_host_port(p, true);
    case URL_PORT: {
        size_t d = digits_end(p, 0);
        if (!empty)
            return d && set_port(r, str_sub(p->s, 0, d));
        r->port = -1;
        break;
    }
    case URL_PATHNAME:
        path_begin(r);
        if (r->special || p->s.n)
            parse_path(p, slash(p, at(p, 0)), true);
        else if (!r->has_host)
            r->path = add(r, S("/"));
        break;
    case URL_SEARCH:
        if (!empty) {
            set_query(p, p->s);
            break;
        }
        r->has_query = false;
        r->query.n   = 0;
        break;
    case URL_HASH:
        if (!empty) {
            set_fragment(p, p->s);
            break;
        }
        r->has_frag = false;
        r->frag.n   = 0;
        break;
    default:
        break;
    }
    return true;
}

/**
 * Run the URL API's setter for one part, reserializing u; false when v does not parse.
 * @param u (Url*)
 * @param which (UrlPart)
 * @param v (Str)
 * @return (bool)
 */
bool url_set(Url* u, UrlPart which, Str v) {
    Url n;
    if (which == URL_HREF) {
        if (!url_parse(v, NULL, &n))
            return false;
        url_free(u);
        *u = n;
        return true;
    }
    bool user_info    = which == URL_USERNAME || which == URL_PASSWORD;
    bool no_authority = !u->has_host || !u->host.n || str_eq(u->scheme, S("file"));
    if ((user_info || which == URL_PORT) && no_authority)
        return true;
    if ((which == URL_HOST || which == URL_HOSTNAME || which == URL_PATHNAME) && u->opaque_path)
        return true;
    Buf tmp = {0};
    P p     = {0};
    bool ok = true, empty = !v.n;
    load(&p.r, u);
    if (v.n && ((which == URL_SEARCH && v.p[0] == '?') || (which == URL_HASH && v.p[0] == '#')))
        v = str_sub(v, 1, v.n);
    if (user_info)
        set_user_info(&p.r, which, v);
    else {
        p.s = clean(v, false, &tmp);
        ok  = set_parsed(&p, which, empty);
    }
    finish(&p.r, &n);
    url_free(u);
    *u = n;
    buf_free(&p.r.b);
    buf_free(&tmp);
    return ok;
}

/**
 * Return the URL whose scheme, host and port form u's tuple origin (tmp for blob:), or NULL when
 * the origin is opaque.
 * @param u (const Url*)
 * @param tmp (Url*)
 * @return (const Url*)
 */
static const Url* tuple_origin(const Url* u, Url* tmp) {
    i32 port;
    if (str_eq(u->scheme, S("blob"))) {
        if (!url_parse(u->path, NULL, tmp))
            return NULL;
        return str_eq(tmp->scheme, S("http")) || str_eq(tmp->scheme, S("https")) ||
                       url_is_extension(tmp)
                   ? tmp
                   : NULL;
    }
    if (url_is_extension(u))
        return u->host.n ? u : NULL;
    return scheme_info(u->scheme, &port) && !str_eq(u->scheme, S("file")) ? u : NULL;
}

/**
 * Append the serialized origin of a URL, "null" when it is opaque.
 * @param u (const Url*)
 * @param out (Buf*)
 * @return (void)
 */
void url_origin(const Url* u, Buf* out) {
    Url tmp      = {0};
    const Url* o = tuple_origin(u, &tmp);
    if (!o)
        buf_puts(out, S("null"));
    else {
        buf_printf(out, STR_FMT "://" STR_FMT, STR_ARG(o->scheme), STR_ARG(o->host));
        if (o->port >= 0)
            buf_printf(out, ":%d", o->port);
    }
    url_free(&tmp);
}

/**
 * Map ws to http and wss to https; other schemes stay.
 * @param s (Str)
 * @return (Str)
 */
static Str http_scheme(Str s) {
    return str_eq(s, S("ws")) ? S("http") : str_eq(s, S("wss")) ? S("https") : s;
}

/**
 * Compare the tuple origins of two URLs, by site instead when asked; opaque ones never match.
 * @param a (const Url*)
 * @param b (const Url*)
 * @param site (bool)
 * @return (bool)
 */
static bool compare_origins(const Url* a, const Url* b, bool site) {
    Url ta = {0}, tb = {0};
    const Url *x = tuple_origin(a, &ta), *y = tuple_origin(b, &tb);
    bool same = false;
    if (x && y)
        same = site
                   ? str_eq(http_scheme(x->scheme), http_scheme(y->scheme)) &&
                         host_same_site(x->host, y->host)
                   : str_eq(x->scheme, y->scheme) && str_eq(x->host, y->host) && x->port == y->port;
    url_free(&ta);
    url_free(&tb);
    return same;
}

/**
 * Append one part of a URL as the Location getters serialize it; the origin for other parts.
 * @param u (const Url*)
 * @param part (UrlPart)
 * @param out (Buf*)
 * @return (void)
 */
void url_part_text(const Url* u, UrlPart part, Buf* out) {
    switch (part) {
    case URL_HREF:
        buf_puts(out, u->href);
        break;
    case URL_PROTOCOL:
        buf_puts(out, u->scheme);
        buf_putc(out, ':');
        break;
    case URL_HOST:
    case URL_HOSTNAME:
        buf_puts(out, u->host);
        if (part == URL_HOST && u->port >= 0)
            buf_printf(out, ":%d", u->port);
        break;
    case URL_PORT:
        if (u->port >= 0)
            buf_printf(out, "%d", u->port);
        break;
    case URL_PATHNAME:
        buf_puts(out, u->path);
        break;
    case URL_SEARCH:
        if (u->query.n) {
            buf_putc(out, '?');
            buf_puts(out, u->query);
        }
        break;
    case URL_HASH:
        if (u->fragment.n) {
            buf_putc(out, '#');
            buf_puts(out, u->fragment);
        }
        break;
    default:
        url_origin(u, out);
    }
}

/**
 * Tell whether two URLs have the same tuple origin; false when one is opaque.
 * @param a (const Url*)
 * @param b (const Url*)
 * @return (bool)
 */
bool url_same_origin(const Url* a, const Url* b) { return compare_origins(a, b, false); }

/**
 * Tell whether two URLs are schemefully same-site, ws counting as http.
 * @param a (const Url*)
 * @param b (const Url*)
 * @return (bool)
 */
bool url_same_site(const Url* a, const Url* b) { return compare_origins(a, b, true); }

/**
 * Resolve rel against base and return the href from the arena; a NULL Str on failure.
 * @param a (Arena*)
 * @param base (Str)
 * @param rel (Str)
 * @return (Str)
 */
Str url_resolve(Arena* a, Str base, Str rel) {
    Url b = {0}, u = {0};
    Str r = {0};
    if ((!base.n || url_parse(base, NULL, &b)) && url_parse(rel, base.n ? &b : NULL, &u))
        r = arena_str(a, u.href);
    url_free(&b);
    url_free(&u);
    return r;
}
