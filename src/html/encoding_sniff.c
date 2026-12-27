#include "dom.h"

typedef struct Scan {
    const u8 *p, *end;
    bool eof;
} Scan;

typedef struct MetaAttr {
    Buf name, value;
} MetaAttr;

/**
 * Return the encoding that a byte order mark tells, or NULL.
 * @param b (Str)
 * @return (const char*)
 */
static const char* bom(Str b) {
    if (str_starts(b, S("\xEF\xBB\xBF")))
        return "UTF-8";
    if (str_starts(b, S("\xFE\xFF")))
        return "UTF-16BE";
    if (str_starts(b, S("\xFF\xFE")))
        return "UTF-16LE";
    return NULL;
}

/**
 * The charset parameter of a Content-Type value, parsed as the MIME Sniffing Standard does.
 * @param ct (Str)
 * @return (const char*)
 */
static const char* transport_charset(Str ct) {
    ptrdiff_t semi = str_find_ch(ct, ';');
    size_t i       = semi < 0 ? ct.n : (size_t)semi;
    char val[64];
    while (i < ct.n) {
        i++;
        while (i < ct.n && ch_ws(ct.p[i]))
            i++;
        size_t start = i;
        while (i < ct.n && ct.p[i] != ';' && ct.p[i] != '=')
            i++;
        Str name = str_n(ct.p + start, i - start);
        if (i >= ct.n)
            break;
        if (ct.p[i] == ';')
            continue;
        i++;
        size_t n = 0;
        if (i < ct.n && ct.p[i] == '"') {
            for (i++; i < ct.n && ct.p[i] != '"'; i++) {
                if (ct.p[i] == '\\' && i + 1 < ct.n)
                    i++;
                if (n < sizeof val)
                    val[n++] = ct.p[i];
            }
            while (i < ct.n && ct.p[i] != ';')
                i++;
        } else {
            for (; i < ct.n && ct.p[i] != ';'; i++)
                if (n < sizeof val)
                    val[n++] = ct.p[i];
            if (n == 0)
                continue;
        }
        if (str_ieq(name, S("charset")))
            return n < sizeof val ? enc_for_label(str_n(val, n)) : NULL;
    }
    return NULL;
}

/**
 * Tell whether c is ASCII whitespace or a slash.
 * @param c (int)
 * @return (bool)
 */
static bool ws_or_slash(int c) { return ch_ws(c) || c == '/'; }

/**
 * Current byte, or -1 with eof set, which aborts the prescan.
 * @param s (Scan*)
 * @return (int)
 */
static int cur(Scan* s) {
    if (s->p < s->end)
        return *s->p;
    s->eof = true;
    return -1;
}

/**
 * Skip ASCII whitespace.
 * @param s (Scan*)
 * @return (void)
 */
static void skip_ws(Scan* s) {
    while (s->p < s->end && ch_ws(*s->p))
        s->p++;
}

/**
 * "get an attribute". False when there is none or the bytes ran out.
 * @param s (Scan*)
 * @param a (MetaAttr*)
 * @return (bool)
 */
static bool get_attribute(Scan* s, MetaAttr* a) {
    a->name.n = a->value.n = 0;
    while (s->p < s->end && ws_or_slash(*s->p))
        s->p++;
    int c = cur(s);
    if (c < 0 || c == '>')
        return false;
    for (;; s->p++) {
        c = cur(s);
        if (c < 0)
            return false;
        if (c == '=' && a->name.n) {
            s->p++;
            break;
        }
        if (ch_ws(c)) {
            skip_ws(s);
            if ((c = cur(s)) < 0)
                return false;
            if (c != '=')
                return true;
            s->p++;
            break;
        }
        if (c == '/' || c == '>')
            return true;
        buf_putc(&a->name, (char)ch_lower(c));
    }
    skip_ws(s);
    c = cur(s);
    if (c < 0)
        return false;
    if (c == '"' || c == '\'') {
        int q = c;
        for (s->p++;; s->p++) {
            if ((c = cur(s)) < 0)
                return false;
            if (c == q) {
                s->p++;
                return true;
            }
            buf_putc(&a->value, (char)ch_lower(c));
        }
    }
    if (c == '>')
        return true;
    for (;; s->p++) {
        if ((c = cur(s)) < 0)
            return false;
        if (ch_ws(c) || c == '>')
            return true;
        buf_putc(&a->value, (char)ch_lower(c));
    }
}

/**
 * "extracting a character encoding from a meta element"; s is already lowercase.
 * @param s (Str)
 * @return (const char*)
 */
static const char* charset_in_content(Str s) {
    for (;;) {
        ptrdiff_t at = str_find(s, S("charset"));
        if (at < 0)
            return NULL;
        s = str_sub(s, (size_t)at + 7, s.n);
        while (s.n && ch_ws(s.p[0]))
            s = str_sub(s, 1, s.n);
        if (s.n && s.p[0] == '=')
            break;
    }
    s = str_sub(s, 1, s.n);
    while (s.n && ch_ws(s.p[0]))
        s = str_sub(s, 1, s.n);
    if (!s.n)
        return NULL;
    if (s.p[0] == '"' || s.p[0] == '\'') {
        ptrdiff_t e = str_find_ch(str_sub(s, 1, s.n), s.p[0]);
        return e < 0 ? NULL : enc_for_label(str_sub(s, 1, (size_t)e + 1));
    }
    size_t e = 0;
    while (e < s.n && !ch_ws(s.p[e]) && s.p[e] != ';')
        e++;
    return enc_for_label(str_sub(s, 0, e));
}

/**
 * Return UTF-8 instead of a UTF-16 encoding, any other name unchanged.
 * @param e (const char*)
 * @return (const char*)
 */
static const char* not_utf16(const char* e) {
    return e && str_starts(str_c(e), S("UTF-16")) ? "UTF-8" : e;
}

/**
 * Handles "<meta" followed by a space or slash.
 * @param s (Scan*)
 * @param a (MetaAttr*)
 * @return (const char*)
 */
static const char* scan_meta(Scan* s, MetaAttr* a) {
    bool pragma = false, seen_equiv = false, seen_content = false, seen_charset = false;
    int need            = -1;
    const char* charset = NULL;
    while (get_attribute(s, a)) {
        Str name = buf_str(&a->name), value = buf_str(&a->value);
        if (str_eq(name, S("http-equiv")) && !seen_equiv) {
            seen_equiv = true;
            pragma     = str_eq(value, S("content-type"));
        } else if (str_eq(name, S("content")) && !seen_content) {
            seen_content  = true;
            const char* e = need < 0 ? charset_in_content(value) : NULL;
            if (e) {
                charset = e;
                need    = 1;
            }
        } else if (str_eq(name, S("charset")) && !seen_charset) {
            seen_charset = true;
            charset      = enc_for_label(value);
            need         = 0;
        }
    }
    if (s->eof || need < 0 || (need && !pragma) || !charset)
        return NULL;
    if (!strcmp(charset, "x-user-defined"))
        return "windows-1252";
    return not_utf16(charset);
}

/**
 * Tell whether a tag name at the cursor is exactly name, without case.
 * @param s (const Scan*)
 * @param name (Str)
 * @return (bool)
 */
static bool tag_is(const Scan* s, Str name) {
    if ((size_t)(s->end - s->p) <= name.n || !str_ieq(str_n((const char*)s->p, name.n), name))
        return false;
    return ws_or_slash(s->p[name.n]) || s->p[name.n] == '>';
}

/**
 * Moves past "</name", when the element's content is raw text.
 * @param s (Scan*)
 * @param name (Str)
 * @return (void)
 */
static void skip_raw_text(Scan* s, Str name) {
    for (; s->end - s->p > (ptrdiff_t)name.n + 2; s->p++) {
        if (s->p[0] != '<' || s->p[1] != '/')
            continue;
        Scan t = {s->p + 2, s->end, false};
        if (tag_is(&t, name))
            return;
    }
    s->p = s->end;
}

/**
 * Skip the tag at lt, with raw text after it; false when it is one that ends the head.
 * @param s (Scan*)
 * @param lt (const u8*)
 * @param a (MetaAttr*)
 * @return (bool)
 */
static bool skip_tag(Scan* s, const u8* lt, MetaAttr* a) {
    static const char* const raw_tags[] = {"script", "style",  "title",   "noscript", "textarea",
                                           "xmp",    "iframe", "noembed", "noframes"};

    enum { RAW_IN_HEAD = 4 };

    static const char* const head_tags[] = {"html", "head", "link", "base", "object", "meta"};
    const char* rawtag                   = NULL;
    s->p                                 = lt + 1;
    bool in_head = lt[1] == '/' && !tag_is(&(Scan){lt + 2, s->end, false}, S("head"));
    for (size_t i = 0; i < ARRAY_LEN(raw_tags); i++)
        if (tag_is(s, str_c(raw_tags[i]))) {
            rawtag  = raw_tags[i];
            in_head = i < RAW_IN_HEAD;
        }
    for (size_t i = 0; i < ARRAY_LEN(head_tags); i++)
        in_head |= tag_is(s, str_c(head_tags[i]));
    while (s->p < s->end && !ch_ws(*s->p) && *s->p != '>')
        s->p++;
    while (get_attribute(s, a)) {
    }
    if (rawtag)
        skip_raw_text(s, str_c(rawtag));
    return in_head;
}

/**
 * The prescan, except that it steps over raw text elements: the standard's version would take a
 * <meta> inside a script, but browsers do not (whatwg/html#6962, wpt html/syntax/charset). Tags
 * starting in the first kilobyte count; with late set, so do later ones while still in <head>.
 * @param b (Str)
 * @param late (bool)
 * @return (const char*)
 */
static const char* prescan(Str b, bool late) {
    Scan s            = {(const u8*)b.p, (const u8*)b.p + b.n, false};
    MetaAttr a        = {0};
    const char* found = NULL;
    const u8* limit   = s.p + MIN(b.n, 1024);
    bool head_over    = !late;
    while (!found && s.p < s.end) {
        const u8* lt = memchr(s.p, '<', (size_t)(s.end - s.p));
        if (!lt || s.end - lt < 2 || (lt >= limit && head_over))
            break;
        s.p   = lt;
        int c = lt[1];
        if (s.end - lt >= 4 && !memcmp(lt, "<!--", 4)) {
            ptrdiff_t e = str_find(str_n((const char*)lt + 2, (size_t)(s.end - lt - 2)), S("-->"));
            if (e < 0)
                break;
            s.p = lt + 2 + e + 3;
        } else if (s.end - lt >= 6 && str_ieq(str_n((const char*)lt, 5), S("<meta")) &&
                   ws_or_slash(lt[5])) {
            s.p   = lt + 5;
            found = scan_meta(&s, &a);
        } else if (ch_alpha(c) || (c == '/' && s.end - lt >= 3 && ch_alpha(lt[2]))) {
            head_over = !skip_tag(&s, lt, &a) || head_over;
        } else if (c == '!' || c == '/' || c == '?') {
            const u8* gt = memchr(lt, '>', (size_t)(s.end - lt));
            if (!gt)
                break;
            s.p = gt;
        } else
            s.p++;
    }
    buf_free(&a.name);
    buf_free(&a.value);
    return found;
}

/**
 * "get an XML encoding", as far as the label.
 * @param b (Str)
 * @param label (Str*)
 * @return (bool)
 */
static bool xml_encoding_label(Str b, Str* label) {
    if (!str_starts(b, S("<?xml")))
        return false;
    ptrdiff_t gt = str_find_ch(b, '>');
    if (gt < 0)
        return false;
    ptrdiff_t at = str_find(str_sub(b, 0, (size_t)gt), S("encoding"));
    if (at < 0)
        return false;
    size_t i = (size_t)at + 8;
    while (i < b.n && (u8)b.p[i] <= 0x20)
        i++;
    if (i >= b.n || b.p[i] != '=')
        return false;
    i++;
    while (i < b.n && (u8)b.p[i] <= 0x20)
        i++;
    if (i >= b.n || (b.p[i] != '"' && b.p[i] != '\''))
        return false;
    ptrdiff_t e = str_find_ch(str_sub(b, i + 1, b.n), b.p[i]);
    if (e < 0)
        return false;
    *label = str_sub(b, i + 1, i + 1 + (size_t)e);
    for (size_t k = 0; k < label->n; k++)
        if ((u8)label->p[k] <= 0x20)
            return false;
    return true;
}

/**
 * Return the encoding of an HTML document, windows-1252 when nothing tells it.
 * @param bytes (Str)
 * @param content_type (Str)
 * @return (const char*)
 */
const char* enc_sniff_html(Str bytes, Str content_type) {
    return enc_sniff_html_or(bytes, content_type, "windows-1252");
}

/**
 * Return the encoding of an HTML document, or fallback when nothing tells it.
 * @param bytes (Str)
 * @param content_type (Str)
 * @param fallback (const char*)
 * @return (const char*)
 */
const char* enc_sniff_html_or(Str bytes, Str content_type, const char* fallback) {
    const char* e = bom(bytes);
    if (!e)
        e = transport_charset(content_type);
    if (e)
        return e;
    if (str_starts(bytes, S("<\0?\0x\0")))
        return "UTF-16LE";
    if (str_starts(bytes, S("\0<\0?\0x")))
        return "UTF-16BE";
    Str label;
    bool decl = xml_encoding_label(bytes, &label) && (e = not_utf16(enc_for_label(label)));

    const char* meta = prescan(bytes, !decl);
    if (meta || decl)
        return meta ? meta : e;
    return fallback;
}

/**
 * Return the encoding of an XML document, UTF-8 when nothing tells it.
 * @param bytes (Str)
 * @param content_type (Str)
 * @return (const char*)
 */
const char* enc_sniff_xml(Str bytes, Str content_type) {
    const char* e = bom(bytes);
    if (!e)
        e = transport_charset(content_type);
    if (e)
        return e;
    if (str_starts(bytes, S("<\0?\0")))
        return "UTF-16LE";
    if (str_starts(bytes, S("\0<\0?")))
        return "UTF-16BE";
    Str label;
    if (xml_encoding_label(bytes, &label) && (e = enc_for_label(label)))
        return not_utf16(e);
    return "UTF-8";
}
