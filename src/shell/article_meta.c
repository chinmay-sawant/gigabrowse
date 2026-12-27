#include "article.h"

#define MAX_TITLE 300
#define MAX_BYLINE 120
#define MAX_LINE 400

/**
 * Append a text on one line, with single spaces.
 * @param out (Buf*)
 * @param s (Str)
 * @param max (size_t) bytes from which on words are left out
 * @return (void)
 */
static void one_line(Buf* out, Str s, size_t max) {
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t a = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        if (i == a || out->n + i - a >= max)
            break;
        if (out->n)
            buf_putc(out, ' ');
        buf_puts(out, str_sub(s, a, i));
    }
}

/**
 * Return the next letter or digit of a text as lower case, 0 at the end.
 * @param s (Str)
 * @param i (size_t*) goes on after it
 * @return (int)
 */
static int next_letter(Str s, size_t* i) {
    while (*i < s.n) {
        u8 c = (u8)s.p[(*i)++];
        if (c >= 0x80 || ch_digit(c) || (c >= 'a' && c <= 'z'))
            return c;
        if (c >= 'A' && c <= 'Z')
            return c + 32;
    }
    return 0;
}

/**
 * Count the letters and digits that two texts have in common from their start.
 * @param a (Str)
 * @param b (Str)
 * @param all (bool*) whether that is all of a
 * @return (size_t)
 */
static size_t common(Str a, Str b, bool* all) {
    size_t i = 0, k = 0, n = 0;
    int x, y;
    while ((x = next_letter(a, &i)) != 0 && x == (y = next_letter(b, &k)))
        n++;
    *all = !x;
    return n;
}

/**
 * Tell whether two titles have the same letters and digits.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
bool art_same_title(Str a, Str b) {
    bool x, y;
    return common(a, b, &x) && x && common(b, a, &y) && y;
}

/**
 * Return the content of the first <meta> with one of the names; empty when there is none.
 * @param d (Document*)
 * @param names (const char* const*) ends with NULL
 * @return (Str)
 */
static Str meta(Document* d, const char* const* names) {
    Element* head = doc_head(d);
    Atom property = ATOM("property"), prop = ATOM("itemprop");
    for (const char* const* n = names; head && *n; n++)
        for (Node* c = head->n.first; c; c = c->next) {
            if (!el_is(c, T_meta))
                continue;
            Element* e = (Element*)c;
            Str v = str_trim(el_get(e, A_content)), k = str_c(*n);
            if (v.n && (str_ieq(el_get(e, property), k) || str_ieq(el_get(e, A_name), k) ||
                        str_ieq(el_get(e, prop), k)))
                return v;
        }
    return S("");
}

/**
 * Append a JSON string that starts after its quote, with escapes undone and tags kept as text.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void json_string(Str s, Buf* out) {
    for (size_t i = 0; i < s.n && s.p[i] != '"' && out->n < 1000; i++) {
        if (s.p[i] != '\\' || i + 1 >= s.n) {
            buf_putc(out, s.p[i]);
            continue;
        }
        char c = s.p[++i];
        if (c != 'u' || i + 4 >= s.n) {
            buf_putc(out, c == 'n' || c == 't' || c == 'r' ? ' ' : c);
            continue;
        }
        char hex[5] = {s.p[i + 1], s.p[i + 2], s.p[i + 3], s.p[i + 4], 0};
        u32 cp      = (u32)strtoul(hex, NULL, 16);
        if (cp && (cp < 0xD800 || cp > 0xDFFF))
            buf_put_cp(out, cp);
        i += 4;
    }
}

/**
 * Append the string that follows a key somewhere in JSON; nothing when another value does.
 * @param s (Str)
 * @param key (Str) with its quotes
 * @param inner (Str) a key inside the value to look for when that is no string; or empty
 * @param out (Buf*)
 * @return (void)
 */
static void json_find(Str s, Str key, Str inner, Buf* out) {
    ptrdiff_t at = str_find(s, key);
    if (at < 0)
        return;
    s = str_trim(str_sub(s, (size_t)at + key.n, s.n));
    if (!s.n || s.p[0] != ':')
        return;
    s = str_trim(str_sub(s, 1, s.n));
    if (s.n && s.p[0] == '"')
        json_string(str_sub(s, 1, s.n), out);
    else if (inner.n && s.n && (s.p[0] == '{' || s.p[0] == '['))
        json_find(str_sub(s, 0, (size_t)MAX(str_find_ch(s, '}'), 0)), inner, S(""), out);
}

/**
 * Take author and date from data for search engines (JSON-LD) where they are still missing. The
 * date of a text that was changed in a later year, as in an encyclopedia, is that of the change.
 * @param d (Document*)
 * @param author (Buf*)
 * @param date (Buf*)
 * @return (bool) the date is that of a change
 */
static bool from_json(Document* d, Buf* author, Buf* date) {
    Element* root = doc_element(d);
    Buf changed   = {0};
    bool given    = date->n > 0;
    for (Node* n = root ? &root->n : NULL; n && !(author->n && date->n);
         n       = node_next(n, &root->n)) {
        if (!el_is(n, T_script) || !n->first || !is_text(n->first) ||
            !str_ieq(el_get((Element*)n, A_type), S("application/ld+json")))
            continue;
        Str s = buf_str(&as_text(n->first)->data);
        if (!author->n)
            json_find(s, S("\"author\""), S("\"name\""), author);
        if (!date->n)
            json_find(s, S("\"datePublished\""), S(""), date);
        if (!changed.n)
            json_find(s, S("\"dateModified\""), S(""), &changed);
    }
    bool later = !given && date->n >= 10 && changed.n >= 10 && memcmp(changed.p, date->p, 4) > 0;
    if (later) {
        date->n = 0;
        buf_puts(date, buf_str(&changed));
    }
    buf_free(&changed);
    return later;
}

/**
 * Append a date like 2026-12-25T10:00:00Z as people write it; nothing when it is something else.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void write_date(Str s, Buf* out) {
    static const char* const months[] = {"January",   "February", "March",    "April",
                                         "May",       "June",     "July",     "August",
                                         "September", "October",  "November", "December"};
    if (s.n < 10 || s.p[4] != '-' || s.p[7] != '-')
        return;
    int v[3] = {0};
    for (int i = 0, k = 0; i < 10; i++) {
        if (i == 4 || i == 7)
            k++;
        else if (ch_digit(s.p[i]))
            v[k] = v[k] * 10 + s.p[i] - '0';
        else
            return;
    }
    if (v[0] >= 1600 && v[1] >= 1 && v[1] <= 12 && v[2] >= 1 && v[2] <= 31)
        buf_printf(out, "%d %s %d", v[2], months[v[1] - 1], v[0]);
}

/**
 * Keep a byline that names someone: without "By", and no address or long text.
 * @param s (Str)
 * @param out (Buf*) empty
 * @return (void)
 */
static void write_byline(Str s, Buf* out) {
    s = str_trim(s);
    if (str_starts(s, S("http")) || str_starts(s, S("@")) || s.n > MAX_BYLINE * 2)
        return;
    one_line(out, s, MAX_BYLINE);
    if (out->n > 3 && str_ieq(str_sub(buf_str(out), 0, 3), S("by "))) {
        memmove(out->p, out->p + 3, out->n - 3);
        out->n -= 3;
    }
}

/**
 * Take byline and date from what the page shows where they are still missing.
 * @param s (const ArtScan*)
 * @param author (Buf*)
 * @param date (Buf*)
 * @return (void)
 */
static void from_page(const ArtScan* s, Buf* author, Buf* date) {
    static const char* const names[] = {"byline", "=author", "authors", NULL};
    Atom prop                        = ATOM("itemprop");
    for (size_t i = 0; i < s->v.n && i < s->v.p[s->root].end && !(author->n && date->n); i++) {
        Element* e = s->v.p[i].e;
        if (e->ns != NS_HTML || s->v.p[i].text > MAX_LINE)
            continue;
        if (!date->n && e->tag == T_time)
            buf_puts(date, str_trim(el_get(e, ATOM("datetime"))));
        if (author->n || (!str_eq(el_get(e, A_rel), S("author")) &&
                          !str_eq(el_get(e, prop), S("author")) && !art_words(e, names)))
            continue;
        Buf t = {0};
        node_text_content(&e->n, &t);
        Str line = str_trim(buf_str(&t));
        if (line.n >= 4 && line.n <= 80 && str_find_ch(line, '\n') < 0)
            buf_puts(author, line);
        buf_free(&t);
    }
}

/**
 * Append a title without the name of the site after the last bar or dash.
 * @param t (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void without_site(Str t, Buf* out) {
    static const char* const marks[] = {" | ",        " - ",  " \xE2\x80\x94 ", " \xE2\x80\x93 ",
                                        " \xC2\xB7 ", " :: ", " \xC2\xAB "};
    size_t cut                       = 0;
    for (size_t i = 0; i < t.n; i++)
        for (size_t k = 0; k < ARRAY_LEN(marks); k++)
            if (str_starts(str_sub(t, i, t.n), str_c(marks[k])))
                cut = i;
    one_line(out, cut >= 12 ? str_sub(t, 0, cut) : t, MAX_TITLE);
}

/**
 * Tell whether a heading says what one of the titles of the document says.
 * @param t (Str)
 * @param title (Str)
 * @param og (Str) the one for previews
 * @return (bool)
 */
static bool says_title(Str t, Str title, Str og) {
    bool a, b, c;
    common(t, title, &a);
    common(t, og, &b);
    common(og, t, &c);
    return t.n > 1 && (a || b || (og.n > 8 && c));
}

/**
 * Find the title: the heading that says what the document title says, the only main heading that
 * the article has, or that title.
 * @param s (const ArtScan*)
 * @param d (Document*)
 * @param out (Buf*)
 * @return (void)
 */
static void find_title(const ArtScan* s, Document* d, Buf* out) {
    Str og    = meta(d, (const char* const[]){"og:title", "twitter:title", NULL});
    Buf doc_t = {0};
    for (Node* n = doc_head(d) ? doc_head(d)->n.first : NULL; n && !doc_t.n; n = n->next)
        if (el_is(n, T_title))
            node_text_content(n, &doc_t);
    Buf only = {0};
    int n    = 0;
    bool own = false;
    for (size_t i = 0; i < s->v.n && i < s->v.p[s->root].end && !out->n; i++) {
        Element* e = s->v.p[i].e;
        if (!el_is(&e->n, T_h1) || s->v.p[i].text > MAX_LINE ||
            (s->v.p[i].skip && s->v.p[i].end == i + 1 && e->n.first))
            continue;
        Buf raw = {0}, t = {0};
        node_text_content(&e->n, &raw);
        one_line(&t, buf_str(&raw), MAX_TITLE);
        buf_free(&raw);
        if (says_title(buf_str(&t), buf_str(&doc_t), og))
            buf_puts(out, buf_str(&t));
        else if (t.n > 1 && !n++) {
            buf_puts(&only, buf_str(&t));
            own = i > (size_t)s->root && !s->v.p[i].skip;
        }
        buf_free(&t);
    }
    bool shown = n == 1 && (own || (!og.n && only.n > 12));
    if (!out->n && shown)
        buf_puts(out, buf_str(&only));
    else if (!out->n)
        without_site(og.n ? og : buf_str(&doc_t), out);
    buf_free(&only);
    buf_free(&doc_t);
}

/**
 * Return the largest picture in a srcset that is no wider than 1800 pixels, or else the first.
 * @param set (Str)
 * @return (Str) borrowed
 */
static Str from_srcset(Str set) {
    Str best = {0};
    f64 bw   = 0;
    for (size_t i = 0; i < set.n;) {
        while (i < set.n && (ch_ws(set.p[i]) || set.p[i] == ','))
            i++;
        size_t a = i;
        while (i < set.n && !ch_ws(set.p[i]))
            i++;
        Str url = str_sub(set, a, i);
        while (url.n && url.p[url.n - 1] == ',')
            url.n--;
        a = i;
        while (i < set.n && set.p[i] != ',')
            i++;
        Str how = str_trim(str_sub(set, a, i));
        f64 w   = how.n && how.p[0] >= '1' && how.p[0] <= '9' ? strtod(how.p, NULL) : 1;
        w *= how.n && how.p[how.n - 1] == 'x' ? 600 : 1;
        if (url.n && (!best.n || (w > bw && w <= 1800) || (bw > 1800 && w < bw))) {
            best = url;
            bw   = w;
        }
    }
    return best;
}

/**
 * Return the address of a picture as an absolute URL, or empty when it is of another kind.
 * @param raw (Str)
 * @param base (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str allowed(Str raw, Str base, Arena* a) {
    raw = str_trim(raw);
    if (!raw.n)
        return raw;
    if (str_starts(raw, S("data:")))
        return str_starts(raw, S("data:image/")) && raw.n > 400 ? raw : S("");
    Str u = url_resolve(a, base, raw);
    return str_starts(u, S("https://")) || str_starts(u, S("http://")) ? u : S("");
}

/**
 * Return the address of the picture an <img> shows, or would once a script had loaded it.
 * @param img (Element*)
 * @param base (Str)
 * @param a (Arena*) holds the result
 * @return (Str) http, https or data; empty when there is none
 */
Str art_pic_url(Element* img, Str base, Arena* a) {
    static const char* const later[] = {"data-src", "data-original", "data-lazy-src",
                                        "data-actualsrc", "data-hi-res-src"};
    int w, h;
    bool complete, broken;
    page_image_surface(NULL, img, &w, &h, &complete, &broken);
    Str u = w > 2 && h > 2 ? allowed(page_image_src(NULL, img), base, a) : S("");
    if (u.n)
        return u;
    for (size_t i = 0; i < ARRAY_LEN(later); i++)
        if ((u = allowed(el_get(img, atom(str_c(later[i]))), base, a)).n)
            return u;
    if ((u = allowed(from_srcset(el_get(img, ATOM("data-srcset"))), base, a)).n ||
        (u = allowed(from_srcset(el_get(img, A_srcset)), base, a)).n)
        return u;
    for (Node* n = el_is(img->n.parent, T_picture) ? img->n.parent->first : NULL; n; n = n->next)
        if (el_is(n, T_source)) {
            Str set = el_get((Element*)n, A_srcset);
            set     = set.n ? set : el_get((Element*)n, ATOM("data-srcset"));
            if ((u = allowed(from_srcset(set), base, a)).n)
                return u;
        }
    return allowed(el_get(img, A_src), base, a);
}

/**
 * Return the file name in a URL, which stays the same for a picture in another size.
 * @param u (Str)
 * @return (Str)
 */
static Str file_name(Str u) {
    size_t end = 0;
    while (end < u.n && u.p[end] != '?' && u.p[end] != '#')
        end++;
    size_t a = end;
    while (a && u.p[a - 1] != '/')
        a--;
    return str_sub(u, a, end);
}

/**
 * Tell what a picture outside the text is to the article.
 * @param s (const ArtScan*)
 * @param i (size_t) the picture
 * @return (int) 1 in a box of facts, -1 beside the article or of its author, 0 for all others
 */
static int pic_role(const ArtScan* s, size_t i) {
    static const char* const facts[]  = {"infobox", NULL};
    static const char* const beside[] = {"author", "avatar", "byline", "advert", "=ad", NULL};
    for (int k = (int)i; k > 0; k = s->v.p[k].up) {
        Element* e = s->v.p[k].e;
        if (art_words(e, facts))
            return 1;
        if (e->tag == T_aside || art_words(e, beside))
            return -1;
    }
    return 0;
}

/**
 * Find a picture to put before the text: one the page shows large above it, or the one it gives
 * for previews if that is somewhere on the page, or that of a box of facts beside the text. None
 * when the article begins with one.
 * @param s (const ArtScan*)
 * @param d (Document*)
 * @param out (ArtInfo*)
 * @return (void)
 */
static void find_lead(const ArtScan* s, Document* d, ArtInfo* out) {
    Arena a      = {0};
    Str base     = d->base_url.n ? d->base_url : d->url;
    Str og       = file_name(meta(d, (const char* const[]){"og:image", "twitter:image", NULL}));
    u32 read     = 0;
    bool in_head = false;
    for (size_t i = 0; i < s->v.n && i < s->v.p[s->root].end && read < 400; i++) {
        const ArtNode* n = &s->v.p[i];
        bool inside      = i > (size_t)s->root;
        read += inside && !n->skip && n->end == i + 1 ? n->text : 0;
        in_head = in_head || el_is(&n->e->n, T_h1);
        int w, h;
        if (!el_is(&n->e->n, T_img) || !art_pic_size(n->e, &w, &h) || w < 200 || h < 120)
            continue;
        bool out_of_text = !inside;
        for (int k = (int)i; k > s->root && !out_of_text; k = s->v.p[k].up)
            out_of_text = s->v.p[k].skip;
        if (!out_of_text)
            break;
        int role = pic_role(s, i);
        Str u    = art_pic_url(n->e, base, &a);
        if (u.n && role >= 0 &&
            (role || (in_head && w >= 400) || (og.n > 4 && str_find(u, og) >= 0))) {
            buf_puts(&out->lead, u);
            out->lead_w = w;
            out->lead_h = h;
            break;
        }
    }
    arena_free(&a);
}

/**
 * Find what stands above an article.
 * @param s (const ArtScan*) not empty
 * @param d (Document*)
 * @param out (ArtInfo*) empty
 * @return (void)
 */
void art_info(const ArtScan* s, Document* d, ArtInfo* out) {
    Buf author = {0}, date = {0};
    buf_puts(&author, meta(d, (const char* const[]){"author", "article:author", "parsely-author",
                                                    "sailthru.author", "dc.creator", "byl", NULL}));
    if (str_starts(buf_str(&author), S("http")))
        author.n = 0;
    buf_puts(&date, meta(d, (const char* const[]){"article:published_time", "datePublished",
                                                  "parsely-pub-date", "dc.date", "date", "pubdate",
                                                  NULL}));
    if (from_json(d, &author, &date))
        buf_puts(&out->date, S("Updated "));
    from_page(s, &author, &date);
    write_byline(buf_str(&author), &out->byline);
    write_date(buf_str(&date), &out->date);
    if (str_eq(buf_str(&out->date), S("Updated ")))
        out->date.n = 0;
    find_title(s, d, &out->title);
    Str host        = {0};
    ptrdiff_t slash = str_find(d->url, S("://"));
    if (slash >= 0 && str_starts(d->url, S("http"))) {
        host  = str_sub(d->url, (size_t)slash + 3, d->url.n);
        slash = str_find_ch(host, '/');
        host  = slash < 0 ? host : str_sub(host, 0, (size_t)slash);
        host  = str_starts(host, S("www.")) ? str_sub(host, 4, host.n) : host;
    }
    buf_puts(&out->site, host);
    if (art_same_title(buf_str(&out->byline), host) ||
        art_same_title(buf_str(&out->byline), buf_str(&out->title)))
        out->byline.n = 0;
    find_lead(s, d, out);
    buf_free(&author);
    buf_free(&date);
}

/**
 * Free what stands above an article.
 * @param i (ArtInfo*)
 * @return (void)
 */
void art_info_free(ArtInfo* i) {
    buf_free(&i->title);
    buf_free(&i->byline);
    buf_free(&i->date);
    buf_free(&i->site);
    buf_free(&i->lead);
}
