#include "keeps.h"
#include "os.h"
#include "searches.h"
#include <math.h>

const SearchEngine search_engines[] = {
    {"DuckDuckGo", "https://duckduckgo.com/?q="},
    {"Google", "https://www.google.com/search?q="},
    {"Bing", "https://www.bing.com/search?q="},
    {"Brave", "https://search.brave.com/search?q="},
    {"Ecosia", "https://www.ecosia.org/search?q="},
    {"Startpage", "https://www.startpage.com/sp/search?query="},
};
const int nsearch_engines = ARRAY_LEN(search_engines);

static const char tlds[] =
    " ac ad ae af ag ai al am ao aq ar as at au aw ax az ba bb bd be bf bg bh bi bj bm bn bo br bs "
    "bt bw by bz ca cc cd cf cg ch ci ck cl cm cn co cr cu cv cw"
    " cx cy cz de dj dk dm do dz ec ee eg er es et eu fi fj fk fm fo fr ga gd ge gf gg gh gi gl gm "
    "gn gp gq gr gs gt gu gw gy hk hm hn hr ht hu id ie il im in"
    " io iq ir is it je jm jo jp ke kg kh ki km kn kp kr kw ky kz la lb lc li lk lr ls lt lu lv ly "
    "ma mc md me mg mh mk ml mm mn mo mp mq mr ms mt mu mv mw mx"
    " my mz na nc ne nf ng ni nl no np nr nu nz om pa pe pf pg ph pk pl pm pn pr ps pt pw py qa re "
    "ro rs ru rw sa sb sc sd se sg sh si sk sl sm sn so sr ss st"
    " su sv sx sy sz tc td tf tg th tj tk tl tm tn to tr tt tv tw tz ua ug uk us uy uz va vc ve vg "
    "vi vn vu wf ws ye yt za zm zw"
    " com org net edu gov mil int info biz name pro aero coop museum mobi asia cat jobs tel travel "
    "xxx post arpa"
    " academy agency ai app art audio band bank bar best bet bike bio blog boutique build builders "
    "business buzz cab cafe camera camp capital car cards care"
    " careers casa cash center chat cheap city clinic cloud club codes coffee community company "
    "computer consulting contact cool country courses credit dance"
    " data date day deals delivery design dev diamonds digital direct directory dog domains "
    "download earth education email energy engineer engineering"
    " enterprises equipment estate events exchange expert express fail family fan farm fashion "
    "film finance financial fish fit fitness flights florist fm"
    " football forsale foundation fun fund furniture fyi gallery game games garden gift gifts "
    "gives glass global gmbh gold golf google graphics gratis green"
    " group guide guru health help hiphop holdings holiday homes horse hospital host hosting hotel "
    "house how industries ink institute insure international"
    " investments jetzt kaufen kitchen kiwi land law lawyer lease legal life lighting limited limo "
    "link live loan loans lol london love ltd luxury maison"
    " management market marketing markets mba media memorial men menu moda moe moi money movie "
    "nagoya network new news ngo ninja now nyc observer one onl"
    " online ooo page paris partners parts party photo photography photos pics pictures pink pizza "
    "place plumbing plus poker press productions promo"
    " properties pub quest racing recipes red rehab reise reisen rent rentals repair report "
    "republican rest restaurant review reviews rich rip rocks rodeo"
    " run sale salon school science services sex sexy shiksha shoes shop shopping show singles "
    "site ski social software solar solutions space store stream"
    " studio study style sucks supplies supply support surf surgery systems tax taxi team tech "
    "technology tennis theater tienda tips tires today tokyo tools"
    " top tours town toys trade training tube university uno vacations vegas ventures vet video "
    "villas vin vip vision vodka vote voyage watch webcam website"
    " wed wedding wiki win wine work works world wtf xyz yoga youtube zip zone ";

/**
 * Tell whether a label is a top-level domain we know, or an xn-- one.
 * @param l (Str)
 * @return (bool)
 */
static bool known_tld(Str l) {
    char t[24];
    if (l.n < 2 || l.n > 20)
        return false;
    if (str_starts(l, S("xn--")))
        return true;
    t[0] = ' ';
    for (size_t i = 0; i < l.n; i++)
        t[i + 1] = (char)ch_lower(l.p[i]);
    t[l.n + 1] = ' ';
    t[l.n + 2] = 0;
    return strstr(tlds, t) != NULL;
}

/**
 * Tell whether h is a dotted IPv4 address.
 * @param h (Str)
 * @return (bool)
 */
static bool is_ipv4(Str h) {
    int parts = 0;
    size_t i  = 0;
    while (i < h.n) {
        int v = 0, d = 0;
        while (i < h.n && ch_digit(h.p[i])) {
            v = v * 10 + h.p[i++] - '0';
            if (++d > 3)
                return false;
        }
        if (!d || v > 255)
            return false;
        parts++;
        if (i < h.n && h.p[i++] != '.')
            return false;
    }
    return parts == 4 && h.p[h.n - 1] != '.';
}

/**
 * Tell whether a text is made of labels with single dots between them, as a host name is.
 * @param h (Str) not empty; a dot at the end is allowed
 * @return (bool)
 */
static bool is_host_name(Str h) {
    for (size_t i = 0; i < h.n; i++) {
        u8 c = (u8)h.p[i];
        if (!(ch_alpha(c) || ch_digit(c) || c == '-' || c == '.' || c == '_' || c >= 128))
            return false;
        if (c == '.' && (i == 0 || h.p[i - 1] == '.'))
            return false;
    }
    return true;
}

/**
 * Rate a top-level domain as host_kind does; one with a digit in it is none.
 * @param tld (Str)
 * @return (int)
 */
static int tld_kind(Str tld) {
    if (str_ieq(tld, S("local")) || str_ieq(tld, S("test")) || str_ieq(tld, S("internal")))
        return 3;
    if (known_tld(tld) || (u8)tld.p[0] >= 128)
        return 2;
    for (size_t i = 0; i < tld.n; i++)
        if (ch_digit(tld.p[i]))
            return 0;
    return 1;
}

/**
 * Rate a host: 0 none, 1 plausible but unknown TLD, 2 certain, 3 local (http by default).
 * @param h (Str)
 * @return (int)
 */
static int host_kind(Str h) {
    if (!h.n)
        return 0;
    if (h.p[0] == '[')
        return h.n > 3 && h.p[h.n - 1] == ']' && str_find_ch(h, ':') > 0 ? 3 : 0;
    if (str_ieq(h, S("localhost")) || is_ipv4(h) ||
        (h.n > 10 && str_ieq(str_sub(h, h.n - 10, h.n), S(".localhost"))))
        return 3;
    if (!is_host_name(h))
        return 0;
    if (h.p[h.n - 1] == '.')
        h.n--;
    size_t dot = h.n;
    while (dot && h.p[dot - 1] != '.')
        dot--;
    return dot ? tld_kind(str_sub(h, dot, h.n)) : 0;
}

/**
 * Write the serialized form of a URL to out; false when it is not valid.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool normalize(Str s, Buf* out) {
    Url u;
    if (!url_parse(s, NULL, &u))
        return false;
    out->n = 0;
    buf_puts(out, u.href);
    url_free(&u);
    return true;
}

/**
 * Write the file: URL of a path, ~ allowed, to out; false when no such file exists.
 * @param path (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool file_url(Str path, Buf* out) {
    Buf p = {0};
    if (path.p[0] == '~') {
        if (path.n > 1 && path.p[1] != '/')
            return false;
        buf_puts(&p, str_c(os_folder(OS_HOME)));
        path = str_sub(path, 1, path.n);
    }
    buf_puts(&p, path);
    buf_putc(&p, 0);
    OsStat st;
    bool ok = os_stat(p.p, &st);
    if (ok) {
        Buf u = {0};
        buf_puts(&u, S("file://"));
        url_percent_encode(str_n(p.p, p.n - 1), "path", &u);
        ok = normalize(buf_str(&u), out);
        buf_free(&u);
    }
    buf_free(&p);
    return ok;
}

/**
 * Tell whether a text has white space in it.
 * @param s (Str)
 * @return (bool)
 */
static bool has_space(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (ch_ws(s.p[i]))
            return true;
    return false;
}

/**
 * Tell whether a text could be the scheme of a URL.
 * @param s (Str) not empty
 * @return (bool)
 */
static bool is_scheme(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        if (!ch_alpha(c) && !ch_digit(c) && c != '+' && c != '-' && c != '.')
            return false;
    }
    return ch_alpha(s.p[0]);
}

/**
 * Tell whether a scheme makes an address without "://" after it. javascript is not one: typing it
 * is how people are talked into attacking themselves, so it is searched for and never run.
 * @param s (Str)
 * @return (bool)
 */
static bool is_bare_scheme(Str s) {
    return str_ieq(s, S("about")) || str_ieq(s, S("data")) || str_ieq(s, S("file")) ||
           str_ieq(s, S("blob"));
}

/**
 * Write the view-source URL of an address, such as example.com; false when it is no address.
 * @param address (Str)
 * @param engine (int)
 * @param url (Buf*)
 * @return (bool)
 */
static bool source_url(Str address, int engine, Buf* url) {
    Buf inner = {0};
    bool ok   = omni_classify(address, engine, &inner) == OMNI_URL &&
                !str_starts(buf_str(&inner), S("view-source:"));
    if (ok) {
        buf_puts(url, S("view-source:"));
        buf_puts(url, buf_str(&inner));
    }
    buf_free(&inner);
    return ok;
}

/**
 * Tell whether a text is a colon and a port of at most five digits.
 * @param s (Str)
 * @return (bool)
 */
static bool is_port(Str s) {
    if (s.n < 2 || s.n > 6 || s.p[0] != ':')
        return false;
    for (size_t i = 1; i < s.n; i++)
        if (!ch_digit(s.p[i]))
            return false;
    return true;
}

/**
 * Tell whether a text is a single label of a host name, as machines in a local network have.
 * @param s (Str)
 * @return (bool)
 */
static bool is_label(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]) && s.p[i] != '-')
            return false;
    return s.n > 1;
}

/**
 * Judge input without a scheme by the host it starts with.
 * @param in (Str) not empty
 * @return (int) as host_kind: 2 and 3 are addresses for https and http, less is none
 */
static int address_kind(Str in) {
    size_t e = 0;
    while (e < in.n && !strchr("/?#", in.p[e]))
        e++;
    Str auth = str_sub(in, 0, e), host = auth;
    bool bracket  = in.p[0] == '[';
    ptrdiff_t end = str_find_ch(auth, bracket ? ']' : ':');
    if (end >= 0 && (!bracket || end > 0))
        host = str_sub(auth, 0, (size_t)end + bracket);
    Str tail = str_sub(auth, host.n, auth.n);
    if ((tail.n && !is_port(tail)) || has_space(auth))
        return 0;
    int k = host_kind(host);
    if (!k && (tail.n || (e == in.n - 1 && in.p[e] == '/' && is_label(host))))
        return 3;
    return k == 1 && (e < in.n || tail.n) && !has_space(in) ? 2 : k;
}

/**
 * Write the URL that input stands for; false when it is no address.
 * @param in (Str) trimmed, not empty
 * @param engine (int)
 * @param url (Buf*)
 * @return (bool)
 */
static bool address_url(Str in, int engine, Buf* url) {
    ptrdiff_t colon = str_find_ch(in, ':');
    if (colon > 0) {
        Str scheme = str_sub(in, 0, (size_t)colon);
        if (str_ieq(scheme, S("view-source")))
            return source_url(str_sub(in, (size_t)colon + 1, in.n), engine, url);
        if (is_bare_scheme(scheme) && normalize(in, url))
            return true;
        if (is_scheme(scheme) && str_starts(str_sub(in, (size_t)colon, in.n), S("://")))
            return normalize(in, url);
    }
    if ((os_is_path(in) || in.p[0] == '~') && file_url(in, url))
        return true;
    int k = address_kind(in);
    if (k < 2)
        return false;
    Buf t = {0};
    buf_puts(&t, k == 3 ? S("http://") : S("https://"));
    buf_puts(&t, in);
    bool ok = normalize(buf_str(&t), url);
    buf_free(&t);
    return ok;
}

/**
 * Write the address that searches for a text to url.
 * @param in (Str)
 * @param engine (int)
 * @param url (Buf*)
 * @return (OmniKind) OMNI_SEARCH, or OMNI_EMPTY when there is no text
 */
OmniKind omni_search(Str in, int engine, Buf* url) {
    in     = str_trim(in);
    url->n = 0;
    if (!in.n)
        return OMNI_EMPTY;
    engine_url(engine, in, url);
    return OMNI_SEARCH;
}

/**
 * Decide whether input is an address or a search and write the URL to load to url.
 * @param in (Str)
 * @param engine (int)
 * @param url (Buf*)
 * @return (OmniKind)
 */
OmniKind omni_classify(Str in, int engine, Buf* url) {
    in     = str_trim(in);
    url->n = 0;
    if (!in.n)
        return OMNI_EMPTY;
    Str words;
    const int site = searches_typed(in, &words);
    if (site >= 0) {
        engine_url(nsearch_engines + site, words, url);
        return OMNI_SEARCH;
    }
    if (address_url(in, engine, url))
        return OMNI_URL;
    return omni_search(in, engine, url);
}

/**
 * Split a URL for display, its host set apart; the parts are slices of url.
 * @param url (Str)
 * @return (UrlDisplay)
 */
UrlDisplay omni_display(Str url) {
    UrlDisplay d = {S(""), S(""), url};
    Str host     = url_host_of(url);
    ptrdiff_t i  = str_find(url, S("://"));
    if (!host.n || i < 0)
        return d;
    d.pre  = str_starts(url, S("https://")) ? S("") : str_sub(url, 0, (size_t)i + 3);
    d.host = host;
    d.rest = str_sub(url, (size_t)(host.p + host.n - url.p), url.n);
    if (str_eq(d.rest, S("/")))
        d.rest = S("");
    if (str_starts(d.host, S("www.")) && d.host.n > 7)
        d.host = str_sub(d.host, 4, d.host.n);
    return d;
}

/**
 * Return a URL without http(s):// and www.
 * @param u (Str)
 * @return (Str)
 */
static Str bare_url(Str u) {
    if (str_starts(u, S("https://")))
        u = str_sub(u, 8, u.n);
    else if (str_starts(u, S("http://")))
        u = str_sub(u, 7, u.n);
    return str_starts(u, S("www.")) ? str_sub(u, 4, u.n) : u;
}

/**
 * Tell whether s starts with p, ignoring ASCII case.
 * @param s (Str)
 * @param p (Str)
 * @return (bool)
 */
static bool istarts(Str s, Str p) { return s.n >= p.n && str_ieq(str_sub(s, 0, p.n), p); }

/**
 * Tell whether every word of q occurs in the title or the URL.
 * @param title (Str)
 * @param url (Str)
 * @param q (Str)
 * @return (bool)
 */
bool omni_match(Str title, Str url, Str q) {
    Words w;
    words_parse(&w, q);
    bool all = words_score(&w, title, url) > 0;
    words_free(&w);
    return all;
}

/**
 * Free the texts of a suggestion.
 * @param s (Suggest*)
 * @return (void)
 */
static void sug_free(Suggest* s) {
    free(s->title);
    free(s->url);
    free(s->note);
}

/**
 * Free the suggestions and close the list.
 * @param o (Omnibox*)
 * @return (void)
 */
void omni_clear(Omnibox* o) {
    for (int i = 0; i < o->n; i++)
        sug_free(&o->s[i]);
    free(o->typed);
    *o = (Omnibox){0};
}

/**
 * Insert a suggestion by score at row `from` or below, unless its page is listed already.
 * @param o (Omnibox*)
 * @param from (int)
 * @param k (SugKind)
 * @param title (Str)
 * @param url (Str)
 * @param score (f64)
 * @return (void)
 */
static void add(Omnibox* o, int from, SugKind k, Str title, Str url, f64 score) {
    for (int i = 0; i < o->n; i++)
        if (o->s[i].url && str_eq(bare_url(str_c(o->s[i].url)), bare_url(url))) {
            if (i >= from && k == SUG_BOOKMARK)
                o->s[i].kind = SUG_BOOKMARK;
            return;
        }
    int at = o->n;
    while (at > from && o->s[at - 1].score < score)
        at--;
    if (at >= SUG_MAX)
        return;
    if (o->n == SUG_MAX)
        sug_free(&o->s[--o->n]);
    memmove(&o->s[at + 1], &o->s[at], sizeof(Suggest) * (size_t)(o->n - at));
    o->n++;
    o->s[at] = (Suggest){(u8)k, str_dupz(title), str_dupz(url), 0, score, NULL};
}

/**
 * Add a row for an open tab or a command.
 * @param o (Omnibox*)
 * @param k (SugKind)
 * @param title (Str)
 * @param url (Str)
 * @param id (int) Suggest.tab
 * @param score (f64)
 * @return (void)
 */
void omni_offer(Omnibox* o, SugKind k, Str title, Str url, int id, f64 score) {
    int from = o->typed && o->n && score < OMNI_FIRST ? 1 : 0;
    for (int i = from; i < o->n; i++)
        if (o->s[i].kind != SUG_TAB && o->s[i].kind != SUG_SEARCH &&
            str_eq(bare_url(str_c(o->s[i].url)), bare_url(url))) {
            sug_free(&o->s[i]);
            memmove(&o->s[i], &o->s[i + 1], sizeof(Suggest) * (size_t)(o->n - i - 1));
            o->n--;
            break;
        }
    int at = from;
    while (at < o->n && o->s[at].score >= score)
        at++;
    if (at >= SUG_MAX)
        return;
    if (o->n == SUG_MAX)
        sug_free(&o->s[--o->n]);
    memmove(&o->s[at + 1], &o->s[at], sizeof(Suggest) * (size_t)(o->n - at));
    o->n++;
    o->s[at] = (Suggest){(u8)k, str_dupz(title), str_dupz(url), id, score, NULL};
}

/**
 * Score a page for what was typed, by visits, age and where the text matches.
 * @param url (Str)
 * @param title (Str)
 * @param visits (u32)
 * @param typed (u32)
 * @param last (f64)
 * @param q (Str)
 * @param now (f64)
 * @return (f64)
 */
static f64 rank(Str url, Str title, u32 visits, u32 typed, f64 last, Str q, f64 now) {
    f64 days = MAX(0, now - last) / 864e5;
    f64 s    = log1p(visits) * 8 + log1p(typed) * 14 + 30 / (1 + days / 7);
    Str b    = bare_url(url);
    if (istarts(b, q))
        s += 60;
    else if (istarts(title, q))
        s += 25;
    return s - (f64)MIN(b.n, (size_t)200) / 20;
}

/**
 * Get how many bytes of a URL a user leaves out: the scheme and "www.", unless typed.
 * @param u (Str)
 * @param q (Str) what was typed
 * @return (size_t)
 */
static size_t untyped(Str u, Str q) {
    if (str_find(q, S("://")) > 0)
        return 0;
    ptrdiff_t k = str_find(u, S("://"));
    size_t skip = k > 0 ? (size_t)k + 3 : 0;
    if (!istarts(q, S("www.")) && str_starts(str_sub(u, skip, u.n), S("www.")))
        skip += 4;
    return skip;
}

/**
 * Find the best page of the history whose address starts with what was typed; NULL if none does.
 * @param p (Profile*)
 * @param q (Str)
 * @param now (f64)
 * @return (HistEnt*)
 */
static HistEnt* best_page(Profile* p, Str q, f64 now) {
    HistEnt* best = NULL;
    f64 top       = 0;
    for (size_t i = 0; i < p->hist.n; i++) {
        HistEnt* h = p->hist.p[i];
        Str full = str_c(h->url), u = str_sub(full, untyped(full, q), full.n);
        if (u.n <= q.n || !istarts(u, q))
            continue;
        f64 s = rank(full, str_c(h->title), h->visits, h->typed, h->last, q, now);
        if (!best || s > top) {
            best = h;
            top  = s;
        }
    }
    return best;
}

/**
 * Complete what was typed to a page of the history and suggest the result.
 * @param o (Omnibox*)
 * @param page (const HistEnt*)
 * @param q (Str)
 * @param completion (Buf*) gets the text to append
 * @return (void)
 */
static void complete_to(Omnibox* o, const HistEnt* page, Str q, Buf* completion) {
    Str u     = str_c(page->url);
    size_t at = untyped(u, q) + q.n, end = u.n;
    bool whole = str_find(q, S("://")) > 0;
    if (whole || str_find_ch(q, '/') < 0) {
        Str host  = url_host_of(u);
        size_t he = (size_t)(host.p + host.n - u.p);
        while (he < u.n && !strchr("/?#", u.p[he]))
            he++;
        if (at <= he)
            end = he;
    }
    buf_puts(completion, str_sub(u, at, end));
    Buf url = {0};
    if (normalize(str_sub(u, 0, end), &url)) {
        bool same = str_eq(buf_str(&url), u);
        add(o, 0, SUG_URL, same ? str_c(page->title) : S(""), buf_str(&url), 0);
    }
    buf_free(&url);
}

/**
 * Suggest what the Return key does with the input: go to the address or search.
 * @param o (Omnibox*)
 * @param p (Profile*)
 * @param q (Str)
 * @return (void)
 */
static void suggest_typed(Omnibox* o, Profile* p, Str q) {
    Buf url    = {0};
    OmniKind k = omni_classify(q, p->set.engine, &url);
    Str words;
    const int site = searches_typed(q, &words);
    if (site >= 0) {
        add(o, 0, SUG_SITE, words, buf_str(&url), 0);
        o->s[0].tab = nsearch_engines + site;
    } else if (k == OMNI_URL)
        add(o, 0, SUG_URL, S(""), buf_str(&url), 0);
    else if (k == OMNI_SEARCH) {
        add(o, 0, SUG_SEARCH, q, buf_str(&url), 0);
        Buf t = {0};
        buf_puts(&t, S("https://"));
        buf_puts(&t, q);
        size_t he = 0;
        while (he < q.n && !strchr("/?#:", q.p[he]))
            he++;
        if (str_find_ch(q, ' ') < 0 && host_kind(str_sub(q, 0, he)) == 1 &&
            normalize(buf_str(&t), &url))
            add(o, 1, SUG_URL, S(""), buf_str(&url), 0);
        buf_free(&t);
    }
    buf_free(&url);
}

/**
 * Suggest the bookmarks and pages of the history that have all the typed words, best first.
 * @param o (Omnibox*)
 * @param p (Profile*)
 * @param q (Str)
 * @param now (f64)
 * @return (void)
 */
static void suggest_seen(Omnibox* o, Profile* p, Str q, f64 now) {
    int from = o->n;
    Words w;
    words_parse(&w, q);
    for (size_t i = 0; i < p->marks.n; i++) {
        Str u = str_c(p->marks.p[i].url), t = str_c(p->marks.p[i].title);
        f32 fit = u.n ? words_score(&w, t, u) : 0;
        if (fit <= 0 || keep_hides(u))
            continue;
        HistEnt* h = map_get(&p->hist_ix, u);
        f64 last   = h ? h->last : now - 30 * 864e5;
        add(o, from, SUG_BOOKMARK, t, u,
            30 + 4 * fit + rank(u, t, h ? h->visits : 1, h ? h->typed : 0, last, q, now));
    }
    for (size_t i = 0; i < p->hist.n; i++) {
        HistEnt* h = p->hist.p[i];
        if (!words_may(&w, &h->pairs, h->title, h->url))
            continue;
        Str u = str_c(h->url), t = str_c(h->title);
        f64 score = rank(u, t, h->visits, h->typed, h->last, q, now);
        if (o->n == SUG_MAX && o->s[o->n - 1].score >= score + 4 * WORDS_BEST)
            continue;
        f32 fit = words_score(&w, t, u);
        if (fit > 0)
            add(o, from, SUG_HISTORY, t, u, score + 4 * fit);
    }
    words_free(&w);
}

/**
 * Tell which site or engine somebody has begun to type the key or the name of.
 * @param q (Str)
 * @return (int) number of the engine, or -1
 */
static int begun_engine(Str q) {
    const int site = searches_begun(q);
    if (site >= 0)
        return nsearch_engines + site;
    for (int i = 0; q.n >= 2 && i < nsearch_engines; i++)
        if (istarts(str_c(search_engines[i].name), q))
            return i;
    return -1;
}

/**
 * Offer to search a site, second in the list, when its key or name has been begun.
 * @param o (Omnibox*)
 * @param q (Str)
 * @return (void)
 */
static void suggest_site(Omnibox* o, Str q) {
    const int i = str_find_ch(q, ' ') < 0 ? begun_engine(q) : -1;
    if (i < 0 || !o->n)
        return;
    const SiteSearch* s = searches_at(i - nsearch_engines);
    Buf typed           = {0};
    if (s)
        buf_printf(&typed, "%s ", s->key);
    else
        buf_puts(&typed, str_c(engine_name(i)));
    if (o->n == SUG_MAX)
        sug_free(&o->s[--o->n]);
    memmove(&o->s[2], &o->s[1], sizeof(Suggest) * (size_t)(o->n - 1));
    o->s[1] = (Suggest){SUG_SITE, str_dupz(buf_str(&typed)), str_dupz(S("")), i, 0, NULL};
    o->n++;
    buf_free(&typed);
}

/**
 * Make a search for the input the last suggestion, in the place of another when the list is full.
 * @param o (Omnibox*)
 * @param engine (int)
 * @param q (Str)
 * @return (void)
 */
static void suggest_search(Omnibox* o, int engine, Str q) {
    if (o->n == SUG_MAX)
        sug_free(&o->s[--o->n]);
    Buf url = {0};
    engine_url(engine, q, &url);
    o->s[o->n++] = (Suggest){SUG_SEARCH, str_dupz(q), str_dupz(buf_str(&url)), 0, 0, NULL};
    buf_free(&url);
}

/**
 * Fill the suggestions for input; completion gets the text to append after it, if any.
 * @param o (Omnibox*)
 * @param p (Profile*)
 * @param input (Str)
 * @param complete (bool)
 * @param completion (Buf*)
 * @return (void)
 */
void omni_update(Omnibox* o, Profile* p, Str input, bool complete, Buf* completion) {
    omni_clear(o);
    completion->n = 0;
    Str q         = str_trim(input);
    if (!q.n)
        return;
    o->typed      = str_dupz(input);
    f64 now       = wall_ms();
    HistEnt* best = NULL;
    if (complete && q.n == input.n && str_find_ch(q, ' ') < 0)
        best = best_page(p, q, now);
    if (best)
        complete_to(o, best, q, completion);
    if (!o->n)
        suggest_typed(o, p, q);
    suggest_seen(o, p, q, now);
    if (o->n && o->s[0].kind != SUG_SEARCH)
        suggest_search(o, p->set.engine, q);
    suggest_site(o, q);
    o->open = o->n > 0;
}
