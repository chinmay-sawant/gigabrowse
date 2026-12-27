#include "feed.h"
#include "dom.h"
#include "net.h"

#define ADDRESS_MAX 4000

/**
 * Take a number of bytes off the front.
 * @param s (Str*)
 * @param n (size_t)
 * @return (Str)
 */
static Str take(Str* s, size_t n) {
    Str front = str_sub(*s, 0, n);
    *s        = str_sub(*s, front.n, s->n);
    return front;
}

/**
 * Take what comes before an end mark off the front, and the mark; all there is without one.
 * @param s (Str*)
 * @param end (Str)
 * @return (Str)
 */
static Str take_until(Str* s, Str end) {
    ptrdiff_t at = str_find(*s, end);
    Str front    = take(s, at < 0 ? s->n : (size_t)at);
    take(s, end.n);
    return front;
}

/**
 * Skip a document type with all that it declares.
 * @param s (Str*) after "<!"
 * @return (void)
 */
static void skip_doctype(Str* s) {
    int inside = 0;
    char quote = 0;
    size_t i   = 0;
    for (; i < s->n; i++) {
        char c = s->p[i];
        if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'')
            quote = c;
        else if (c == '[' || c == ']')
            inside = c == '[';
        else if (c == '>' && !inside)
            break;
    }
    take(s, i + 1);
}

/**
 * Return the length of a tag up to its ">", which quotes may hold too.
 * @param s (Str) after "<"
 * @return (size_t) s.n when it does not end
 */
static size_t tag_length(Str s) {
    char quote = 0;
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '>')
            return i;
        else if ((c == '"' || c == '\'') && i && (s.p[i - 1] == '=' || ch_ws(s.p[i - 1])))
            quote = c;
    }
    return s.n;
}

/**
 * Take the next tag or piece of text; comments, instructions and declarations are passed over.
 * @param rest (Str*)
 * @return (Mark) MARK_END at the end, and when a tag does not end
 */
Mark mark_next(Str* rest) {
    while (rest->n) {
        if (rest->p[0] != '<') {
            ptrdiff_t at = str_find_ch(*rest, '<');
            return (Mark){.kind = MARK_TEXT, .s = take(rest, at < 0 ? rest->n : (size_t)at)};
        }
        if (str_starts(*rest, S("<!--"))) {
            take(rest, 4);
            take_until(rest, S("-->"));
        } else if (str_starts(*rest, S("<![CDATA["))) {
            take(rest, 9);
            return (Mark){.kind = MARK_RAW, .s = take_until(rest, S("]]>"))};
        } else if (str_starts(*rest, S("<?")))
            take_until(rest, S("?>"));
        else if (str_starts(*rest, S("<!"))) {
            take(rest, 2);
            skip_doctype(rest);
        } else {
            take(rest, 1);
            size_t n = tag_length(*rest);
            if (n == rest->n)
                break;
            Str t      = take(rest, n);
            bool close = t.n && t.p[0] == '/', shut = t.n && t.p[t.n - 1] == '/';
            t        = str_sub(t, close, t.n - shut);
            size_t k = 0;
            while (k < t.n && !ch_ws(t.p[k]) && t.p[k] != '/')
                k++;
            take(rest, 1);
            return (Mark){close ? MARK_CLOSE : MARK_OPEN, str_sub(t, 0, k), str_sub(t, k, t.n),
                          shut};
        }
    }
    return (Mark){.kind = MARK_END};
}

/**
 * Take the value of an attribute off the front, quoted or not.
 * @param s (Str*) after its "="
 * @return (Str)
 */
static Str take_value(Str* s) {
    size_t n = 0;
    *s       = str_trim(*s);
    if (s->n && (s->p[0] == '"' || s->p[0] == '\'')) {
        char q[2] = {s->p[0], 0};
        take(s, 1);
        return take_until(s, str_c(q));
    }
    while (n < s->n && !ch_ws(s->p[n]))
        n++;
    return take(s, n);
}

/**
 * Append the value of an attribute of a tag, its references decoded.
 * @param m (const Mark*)
 * @param name (const char*)
 * @param out (Buf*)
 * @return (bool) false when the tag has none of that name
 */
bool mark_attr(const Mark* m, const char* name, Buf* out) {
    Str s = m->attrs;
    while ((s = str_trim(s)).n) {
        size_t n = 0;
        while (n < s.n && !ch_ws(s.p[n]) && s.p[n] != '=')
            n++;
        Str key = take(&s, n);
        s       = str_trim(s);
        if (!s.n || s.p[0] != '=')
            continue;
        take(&s, 1);
        Str v = take_value(&s);
        if (!str_ieq(key, str_c(name)))
            continue;
        text_unescape(str_sub(v, 0, 2 * ADDRESS_MAX), out);
        return true;
    }
    return false;
}

/**
 * Append the character of a numeric reference.
 * @param s (Str) between "&#" and ";"
 * @param out (Buf*)
 * @return (bool) false when it is none
 */
static bool put_number(Str s, Buf* out) {
    bool hex = s.n && ch_lower(s.p[0]) == 'x';
    u32 cp   = 0;
    s        = str_sub(s, hex, s.n);
    if (!s.n || s.n > 8)
        return false;
    for (size_t i = 0; i < s.n; i++) {
        int d = hex ? ch_hex(s.p[i]) : ch_digit(s.p[i]) ? s.p[i] - '0' : -1;
        if (d < 0)
            return false;
        cp = cp * (hex ? 16 : 10) + (u32)d;
    }
    bool ok = cp && cp < 0x110000 && !(cp >= 0xD800 && cp < 0xE000);
    buf_put_cp(out, ok ? cp : CP_BAD);
    return true;
}

/**
 * Append a text with its character references decoded once: numbers and the names of HTML. What a
 * document declares itself stays as it is written.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void text_unescape(Str s, Buf* out) {
    while (s.n) {
        ptrdiff_t amp = str_find_ch(s, '&');
        buf_puts(out, take(&s, amp < 0 ? s.n : (size_t)amp));
        if (!s.n)
            return;
        ptrdiff_t end = str_find_ch(str_sub(s, 0, 40), ';');
        Str name      = end > 1 ? str_sub(s, 1, (size_t)end) : S("");
        Str known     = name.n && name.p[0] != '#' ? xml_html_entity(name) : S("");
        if (known.n)
            buf_puts(out, known);
        else if (!name.n || name.p[0] != '#' || !put_number(str_sub(name, 1, name.n), out)) {
            buf_puts(out, take(&s, 1));
            continue;
        }
        take(&s, (size_t)end + 1);
    }
}

/**
 * Tell whether "<" begins a tag of HTML rather than something that an author wrote about.
 * @param s (Str) from the "<" on
 * @param out (Str*) its name
 * @return (bool)
 */
static bool html_tag(Str s, Str* out) {
    static const char* const tags[] = {
        "a",      "abbr",    "acronym", "b",     "big",    "blockquote", "br",   "center",
        "cite",   "code",    "del",     "dfn",   "div",    "em",         "font", "h1",
        "h2",     "h3",      "h4",      "h5",    "h6",     "hr",         "i",    "iframe",
        "img",    "ins",     "kbd",     "li",    "mark",   "nobr",       "ol",   "p",
        "pre",    "q",       "s",       "samp",  "script", "small",      "span", "strike",
        "strong", "style",   "sub",     "sup",   "svg",    "table",      "td",   "th",
        "time",   "title",   "tr",      "tt",    "u",      "ul",         "var",  "video",
        "wbr",    "input",   "button",  "form",  "object", "embed",      "link", "meta",
        "base",   "picture", "source",  "audio", "figure", "figcaption"};
    size_t a = s.n > 1 && s.p[1] == '/' ? 2 : 1, n = a;
    while (n < s.n && (ch_alpha(s.p[n]) || ch_digit(s.p[n])))
        n++;
    *out = str_sub(s, a, n);
    if (n < s.n && !ch_ws(s.p[n]) && s.p[n] != '>' && s.p[n] != '/')
        return false;
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        if (str_ieq(*out, str_c(tags[i])))
            return true;
    return false;
}

/**
 * Append a text without the tags of HTML in it, and without what scripts and styles hold.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void strip_tags(Str s, Buf* out) {
    while (s.n) {
        ptrdiff_t at = str_find_ch(s, '<');
        buf_puts(out, take(&s, at < 0 ? s.n : (size_t)at));
        Str name = {0};
        if (str_starts(s, S("<!--"))) {
            take_until(&s, S("-->"));
            continue;
        }
        if (!s.n || !html_tag(s, &name)) {
            buf_puts(out, take(&s, 1));
            continue;
        }
        bool close = s.p[1] == '/';
        take(&s, tag_length(str_sub(s, 1, s.n)) + 2);
        if (!close && (str_ieq(name, S("script")) || str_ieq(name, S("style")))) {
            ptrdiff_t end = str_find(s, str_ieq(name, S("script")) ? S("</script") : S("</style"));
            take(&s, end < 0 ? s.n : (size_t)end);
        }
        if (!close && (str_ieq(name, S("br")) || str_ieq(name, S("p"))))
            buf_putc(out, ' ');
    }
}

/**
 * Tell whether a character does nothing but mislead in a line of text: controls, marks that turn
 * the direction of what follows, and what cannot be seen.
 * @param c (u32)
 * @return (bool)
 */
static bool unfit(u32 c) {
    return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || c == 0x61C || c == 0x200B ||
           c == 0x200E || c == 0x200F || (c >= 0x2060 && c <= 0x2064) || c == 0x3164 ||
           (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF ||
           (c >= 0xD800 && c < 0xE000) || (c >= 0xE0000 && c < 0xE0080);
}

/**
 * Append a text as one line without controls, its white space collapsed.
 * @param s (Str) already decoded once, as its document has it
 * @param html (bool) it is markup, to be decoded once more
 * @param out (Buf*)
 * @return (void)
 */
void text_plain(Str s, bool html, Buf* out) {
    Buf bare = {0}, all = {0};
    if (html) {
        strip_tags(s, &bare);
        text_unescape(buf_str(&bare), &all);
        s = buf_str(&all);
    }
    bool gap      = false;
    size_t before = out->n;
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u32 c = utf8_next(&p, end);
        if (c == ' ' || c == 0xA0 || ch_ws((int)MIN(c, 0x7F)) || c == 0x2028 || c == 0x2029)
            gap = true;
        else if (!unfit(c) && (out->n > before || (c != 0x200C && c != 0x200D))) {
            if (gap && out->n > before)
                buf_putc(out, ' ');
            gap = false;
            buf_put_cp(out, c);
        }
    }
    buf_free(&bare);
    buf_free(&all);
}

/**
 * Take a number of up to four digits off the front, after what is no digit.
 * @param s (Str*)
 * @param digits (int*) how many it had
 * @return (int) -1 when there is none
 */
static int take_number(Str* s, int* digits) {
    int v = -1;
    while (s->n && !ch_digit(s->p[0]))
        take(s, 1);
    for (*digits = 0; s->n && ch_digit(s->p[0]) && *digits < 4; ++*digits)
        v = MAX(v, 0) * 10 + (take(s, 1).p[0] - '0');
    return v;
}

/**
 * Return the days from 1970 to a day of the Gregorian calendar.
 * @param y (int)
 * @param m (int) 1 to 12
 * @param d (int)
 * @return (i64)
 */
static i64 days_of(int y, int m, int d) {
    y -= m <= 2;
    i64 era = y / 400, yoe = y - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/**
 * Read how far a clock is ahead of the one in Greenwich.
 * @param s (Str) what follows the time
 * @return (int) minutes; 0 for names that say nothing
 */
static int zone_of(Str s) {
    static const struct {
        const char* name;
        int hours;
    } names[] = {{"EST", -5}, {"EDT", -4}, {"CST", -6}, {"CDT", -5}, {"MST", -7}, {"MDT", -6},
                 {"PST", -8}, {"PDT", -7}, {"CET", 1},  {"CEST", 2}, {"BST", 1}};

    s = str_trim(s);
    if (s.n >= 2 && s.p[0] == '.')
        while (s.n > 1 && (s.p[0] == '.' || ch_digit(s.p[0])))
            take(&s, 1);
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_c(names[i].name)))
            return names[i].hours * 60;
    if (!s.n || (s.p[0] != '+' && s.p[0] != '-'))
        return 0;
    int sign = s.p[0] == '-' ? -1 : 1, n, h, m = 0;
    h = take_number(&s, &n);
    if (n == 4)
        m = h % 100, h /= 100;
    else if (s.n && s.p[0] == ':')
        m = take_number(&s, &n);
    return h < 0 || h > 14 || m < 0 || m > 59 ? 0 : sign * (h * 60 + m);
}

/**
 * Read the time of day and put it together with a day.
 * @param days (i64) from 1970
 * @param s (Str) the rest of the date
 * @return (f64) wall_ms
 */
static f64 time_of(i64 days, Str s) {
    int n, h = 0, m = 0, sec = 0, zone = 0;
    if (str_find_ch(s, ':') > 0) {
        h = take_number(&s, &n);
        m = take_number(&s, &n);
        if (s.n && s.p[0] == ':')
            sec = take_number(&s, &n);
        zone = zone_of(s);
    }
    if (h < 0 || h > 24 || m < 0 || m > 59 || sec < 0 || sec > 61)
        h = m = sec = zone = 0;
    return ((f64)days * 86400 + h * 3600 + (m - zone) * 60 + sec) * 1000;
}

/**
 * Read a date as RSS and Atom write it.
 * @param s (Str)
 * @return (f64) wall_ms; 0 when it is none that makes sense
 */
f64 text_date(Str s) {
    static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    int n, y, m, d;
    s = str_trim(str_sub(s, 0, 80));
    if (s.n >= 10 && ch_digit(s.p[0]) && s.p[4] == '-') {
        y = take_number(&s, &n);
        m = take_number(&s, &n);
        d = take_number(&s, &n);
    } else {
        d = take_number(&s, &n);
        s = str_trim(s);
        s = str_sub(s, s.n && s.p[0] == '-', s.n);
        if (s.n < 3)
            return 0;
        for (m = 0; m < 12; m++)
            if (str_ieq(str_sub(s, 0, 3), str_n(months + (ptrdiff_t)m * 3, 3)))
                break;
        m++;
        y = take_number(&s, &n);
        y += n == 2 ? (y < 70 ? 2000 : 1900) : 0;
    }
    if (y < 1970 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31)
        return 0;
    return MAX(1, time_of(days_of(y, m, d), s));
}

/**
 * Append an address that an entry may lead to.
 * @param s (Str) as written, relative or not
 * @param base (Str)
 * @param inside (bool) it may be of this computer or the local network
 * @param out (Buf*)
 * @return (bool) false for scripts, files, data and whatever else is not a page of the web
 */
bool text_address(Str s, Str base, bool inside, Buf* out) {
    Url b, u;
    s = str_trim(s);
    if (!s.n || s.n > ADDRESS_MAX)
        return false;
    bool based = url_parse(base, NULL, &b), ok = url_parse(s, based ? &b : NULL, &u);
    if (ok) {
        ok = u.href.n <= ADDRESS_MAX &&
             (str_eq(u.scheme, S("https")) || str_eq(u.scheme, S("http"))) && u.host.n &&
             (inside || !host_is_inside(u.host));
        if (ok && (u.username.n || u.password.n)) {
            url_set(&u, URL_USERNAME, S(""));
            url_set(&u, URL_PASSWORD, S(""));
        }
        if (ok)
            buf_puts(out, u.href);
        url_free(&u);
    }
    if (based)
        url_free(&b);
    return ok;
}
