#include "feed.h"
#include "dom.h"
#include "import.h"
#include "net.h"
#include <stdio.h>
#include <stdlib.h>

#define TITLE_BYTES 300
#define TEASER_BYTES 120
#define FIELD_BYTES 8192
#define JSON_VALUES 200000
#define PAGE_BYTES 400000

typedef struct Draft {
    Buf title, id, link, file, date, text;
    bool markup;
    bool id_links;
} Draft;

typedef struct Reading {
    Feed* out;
    Str url;
    Str prefix;
    Buf base;
    bool inside;
    bool atom, in_item;
    Draft head, item;
    Buf* field;
    Str name;
    int same;
    Map seen;
    f64 now;
} Reading;

/**
 * Empty a draft for the next entry; it keeps its memory.
 * @param d (Draft*)
 * @return (void)
 */
static void draft_clear(Draft* d) {
    d->title.n = d->id.n = d->link.n = d->file.n = d->date.n = d->text.n = 0;
    d->markup = d->id_links = false;
}

/**
 * Free a draft.
 * @param d (Draft*)
 * @return (void)
 */
static void draft_free(Draft* d) {
    buf_free(&d->title);
    buf_free(&d->id);
    buf_free(&d->link);
    buf_free(&d->file);
    buf_free(&d->date);
    buf_free(&d->text);
}

/**
 * Return the title of a draft as it is shown, or else the beginning of its text.
 * @param d (const Draft*)
 * @return (char*) malloc'd; NULL when it has neither
 */
static char* draft_title(const Draft* d) {
    Buf b = {0};
    text_plain(buf_str(&d->title), d->markup, &b);
    Str s = str_cut(buf_str(&b), TITLE_BYTES);
    if (!s.n) {
        text_plain(buf_str(&d->text), true, &b);
        s = str_cut(buf_str(&b), TEASER_BYTES);
        if (s.n < b.n) {
            b.n = s.n;
            buf_puts(&b, S("\xE2\x80\xA6"));
            s = buf_str(&b);
        }
    }
    char* out = s.n ? str_dupz(s) : NULL;
    buf_free(&b);
    return out;
}

/**
 * Add an entry to the feed; one without an address that can be opened is left out.
 * @param r (Reading*)
 * @param d (const Draft*)
 * @return (void)
 */
static void add_item(Reading* r, const Draft* d) {
    Buf url  = {0};
    Str base = buf_str(&r->base);
    if (r->out->items.n >= FEED_ITEMS)
        return;
    bool ok = text_address(buf_str(&d->link), base, r->inside, &url) ||
              (d->id_links && text_address(buf_str(&d->id), base, r->inside, &url)) ||
              text_address(buf_str(&d->file), base, r->inside, &url);
    if (ok) {
        Str id     = str_trim(buf_str(&d->id));
        u64 key    = stable_hash(id.n ? id : buf_str(&url));
        FeedItem i = {.key   = key ? key : 1,
                      .when  = text_date(buf_str(&d->date)),
                      .order = (int)r->out->items.n};
        Str seen   = str_n((const char*)&i.key, sizeof i.key);
        if (!map_has(&r->seen, seen)) {
            map_set(&r->seen, seen, (void*)1);
            i.url   = str_dupz(buf_str(&url));
            i.title = draft_title(d);
            if (!i.title)
                i.title = str_dupz(str_cut(buf_str(&url), TITLE_BYTES));
            if (i.when > r->now)
                i.when = 0;
            vec_push(&r->out->items, i);
        }
    }
    buf_free(&url);
}

/**
 * Order entries for qsort: the newest first, those of one time as they came.
 * @param a (const void*) FeedItem*
 * @param b (const void*)
 * @return (int)
 */
static int by_time(const void* a, const void* b) {
    const FeedItem *x = a, *y = b;
    return x->when != y->when ? (x->when < y->when) - (x->when > y->when) : x->order - y->order;
}

/**
 * Put the newest entries first. One without a date, or with one that is still to come, stays with
 * the one before it.
 * @param f (Feed*)
 * @return (void)
 */
static void sort_items(Feed* f) {
    f64 last = 0;
    for (size_t i = 0; i < f->items.n && !last; i++)
        last = f->items.p[i].when;
    for (size_t i = 0; i < f->items.n; i++)
        last = f->items.p[i].when = f->items.p[i].when ? f->items.p[i].when : last;
    if (f->items.n)
        qsort(f->items.p, f->items.n, sizeof *f->items.p, by_time);
}

/**
 * Return a name without the prefix that the root element has.
 * @param r (const Reading*)
 * @param name (Str)
 * @return (Str)
 */
static Str bare(const Reading* r, Str name) {
    return r->prefix.n && str_starts(name, r->prefix) ? str_sub(name, r->prefix.n, name.n) : name;
}

/**
 * Take over a relation of an entry or a feed to an address, as Atom writes it.
 * @param d (Draft*)
 * @param m (const Mark*) with a href
 * @return (void)
 */
static void atom_link(Draft* d, const Mark* m) {
    Buf rel   = {0};
    bool page = !mark_attr(m, "rel", &rel) || str_ieq(str_trim(buf_str(&rel)), S("alternate"));
    Buf* to   = page ? &d->link : str_ieq(buf_str(&rel), S("enclosure")) ? &d->file : NULL;
    if (to && !to->n)
        mark_attr(m, "href", to);
    buf_free(&rel);
}

/**
 * Return where the text of an element belongs.
 * @param r (const Reading*)
 * @param d (Draft*)
 * @param name (Str)
 * @return (Buf*) NULL when it is of no use
 */
static Buf* field_of(const Reading* r, Draft* d, Str name) {
    static const char* const dates[] = {"pubDate", "published", "dc:date", "updated", "date"};
    static const char* const texts[] = {"description", "summary", "content", "content:encoded"};
    if (str_eq(name, S("title")))
        return &d->title;
    if (str_eq(name, S("link")))
        return &d->link;
    if (str_eq(name, S("id")) || str_eq(name, S("guid")))
        return &d->id;
    for (size_t i = 0; i < ARRAY_LEN(dates); i++)
        if (str_eq(name, str_c(dates[i])))
            return &d->date;
    for (size_t i = 0; i < ARRAY_LEN(texts) && r->in_item; i++)
        if (str_eq(name, str_c(texts[i])))
            return &d->text;
    return NULL;
}

/**
 * Begin an entry; one that did not end is taken for whole.
 * @param r (Reading*)
 * @param m (const Mark*)
 * @return (void)
 */
static void item_begin(Reading* r, const Mark* m) {
    if (r->in_item)
        add_item(r, &r->item);
    else if (!r->atom && !r->out->items.n) {
        Buf site = {0};
        if (text_address(buf_str(&r->head.link), buf_str(&r->base), r->inside, &site)) {
            r->base.n = 0;
            buf_puts(&r->base, buf_str(&site));
        }
        buf_free(&site);
    }
    draft_clear(&r->item);
    r->in_item = !m->shut;
    r->field   = NULL;
    r->name    = S("");
    Buf id     = {0};
    if (mark_attr(m, "rdf:about", &id))
        buf_puts(&r->item.id, buf_str(&id));
    buf_free(&id);
}

/**
 * Take in the beginning of an element of the feed or of an entry.
 * @param r (Reading*)
 * @param m (const Mark*)
 * @return (void)
 */
static void open_part(Reading* r, const Mark* m) {
    Str name = bare(r, m->s);
    Draft* d = r->in_item ? &r->item : &r->head;
    Buf v    = {0};
    if (str_eq(name, S("channel")))
        return;
    r->field = field_of(r, d, name);
    if (str_eq(name, S("link")) && mark_attr(m, "href", &v)) {
        atom_link(d, m);
        r->field = NULL;
    } else if (str_eq(name, S("enclosure")) && !d->file.n)
        mark_attr(m, "url", &d->file);
    else if (r->field == &d->id) {
        d->id_links = !mark_attr(m, "isPermaLink", &v) || !str_ieq(buf_str(&v), S("false"));
        d->id.n     = 0;
    } else if (r->field == &d->title) {
        d->markup  = !r->atom || (mark_attr(m, "type", &v) && str_ieq(buf_str(&v), S("html")));
        d->title.n = 0;
    } else if (r->field && r->field->n)
        r->field = NULL;
    buf_free(&v);
    if (!m->shut) {
        r->name = m->s;
        r->same = 0;
    }
}

/**
 * Take in a tag or a text.
 * @param r (Reading*)
 * @param m (const Mark*)
 * @return (void)
 */
static void step(Reading* r, const Mark* m) {
    Str name  = bare(r, m->s);
    bool tag  = m->kind == MARK_OPEN || m->kind == MARK_CLOSE;
    bool item = tag && (str_eq(name, S("item")) || str_eq(name, S("entry")));
    if (!tag) {
        if (!r->field || r->field->n > FIELD_BYTES)
            return;
        Str s = str_sub(m->s, 0, FIELD_BYTES);
        if (m->kind == MARK_RAW)
            buf_puts(r->field, s);
        else
            text_unescape(s, r->field);
    } else if (item && m->kind == MARK_OPEN)
        item_begin(r, m);
    else if (item) {
        if (r->in_item)
            add_item(r, &r->item);
        r->in_item = false;
        r->field   = NULL;
        r->name    = S("");
    } else if (r->name.n && str_eq(m->s, r->name)) {
        r->same += m->kind == MARK_CLOSE ? -1 : !m->shut;
        if (r->same < 0) {
            r->field = NULL;
            r->name  = S("");
        }
    } else if (!r->name.n && m->kind == MARK_OPEN)
        open_part(r, m);
}

/**
 * Read a feed in XML.
 * @param r (Reading*)
 * @param s (Str) UTF-8
 * @return (bool) false when it is something else
 */
static bool read_xml(Reading* r, Str s) {
    Mark m;
    while ((m = mark_next(&s)).kind != MARK_END && m.kind != MARK_OPEN)
        ;
    ptrdiff_t colon = str_find_ch(m.s, ':');
    Str root        = str_sub(m.s, (size_t)(colon + 1), m.s.n);
    r->atom         = str_eq(root, S("feed"));
    if (m.kind != MARK_OPEN || (!r->atom && !str_ieq(root, S("rss")) && !str_eq(root, S("RDF"))))
        return false;
    if (!str_eq(root, S("RDF")))
        r->prefix = str_sub(m.s, 0, (size_t)(colon + 1));
    Buf base = {0}, at = {0};
    if (mark_attr(&m, "xml:base", &base) && text_address(buf_str(&base), r->url, r->inside, &at)) {
        r->base.n = 0;
        buf_puts(&r->base, buf_str(&at));
    }
    buf_free(&base);
    buf_free(&at);
    while ((m = mark_next(&s)).kind != MARK_END)
        step(r, &m);
    return true;
}

/**
 * Take over an entry of a JSON Feed.
 * @param r (Reading*)
 * @param o (const Json*)
 * @return (void)
 */
static void json_item(Reading* r, const Json* o) {
    Draft* d         = &r->item;
    const Json* id   = json_get(o, "id");
    const char* text = json_text(o, "summary").n ? "summary" : "content_text";
    draft_clear(d);
    if (id && id->type == JSON_NUMBER)
        buf_printf(&d->id, "%.17g", id->number);
    buf_puts(&d->id, json_text(o, "id"));
    buf_puts(&d->link, json_text(o, "url"));
    if (!d->link.n)
        buf_puts(&d->link, json_text(o, "external_url"));
    buf_puts(&d->title, json_text(o, "title"));
    buf_puts(&d->date, json_text(o, "date_published"));
    if (!d->date.n)
        buf_puts(&d->date, json_text(o, "date_modified"));
    buf_puts(&d->text, str_sub(json_text(o, text), 0, FIELD_BYTES));
    if (!d->text.n)
        buf_puts(&d->text, str_sub(json_text(o, "content_html"), 0, FIELD_BYTES));
    d->id_links = true;
    add_item(r, d);
}

/**
 * Take over an issue or a pull request of GitHub.
 * @param r (Reading*)
 * @param o (const Json*)
 * @return (void)
 */
static void github_item(Reading* r, const Json* o) {
    Draft* d       = &r->item;
    const Json* nr = json_get(o, "number");
    Str url        = json_text(o, "html_url");
    if (!str_starts(url, S("https://github.com/")))
        return;
    draft_clear(d);
    buf_puts(&d->link, url);
    buf_puts(&d->title, json_text(o, "title"));
    if (nr && nr->type == JSON_NUMBER && nr->number > 0 && nr->number < 1e9)
        buf_printf(&d->title, " #%d", (int)nr->number);
    buf_puts(&d->date, json_text(o, "created_at"));
    add_item(r, d);
}

/**
 * Read a JSON Feed, or an answer of the interface of GitHub.
 * @param r (Reading*)
 * @param s (Str)
 * @return (bool) false when it is something else
 */
static bool read_json(Reading* r, Str s) {
    Arena a           = {0};
    const Json* o     = json_parse_most(&a, s, JSON_VALUES);
    const Json* items = json_get(o, "items");
    bool github       = str_starts(r->url, S("https://api.github.com/"));
    bool ok           = items && items->type == JSON_ARRAY &&
              (github || str_find(json_text(o, "version"), S("jsonfeed.org/version/")) >= 0);
    if (ok && !github) {
        buf_puts(&r->head.title, json_text(o, "title"));
        text_address(json_text(o, "home_page_url"), r->url, r->inside, &r->head.link);
    }
    for (const Json* i = ok ? items->child : NULL; i; i = i->next)
        (github ? github_item : json_item)(r, i);
    arena_free(&a);
    return ok;
}

/**
 * Tell whether a link of this type leads to a feed.
 * @param mime (Str)
 * @return (bool)
 */
bool feed_type(Str mime) {
    static const char* const types[] = {"application/rss+xml", "application/atom+xml",
                                        "application/feed+json"};
    ptrdiff_t semi                   = str_find_ch(mime, ';');
    mime                             = str_trim(semi < 0 ? mime : str_sub(mime, 0, (size_t)semi));
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        if (str_ieq(mime, str_c(types[i])))
            return true;
    return false;
}

/**
 * Add a feed that a page names, unless it is known or there are enough.
 * @param f (Feed*)
 * @param url (Str)
 * @param title (Str)
 * @return (void)
 */
void feed_add_link(Feed* f, Str url, Str title) {
    Buf b = {0};
    for (size_t i = 0; i < f->links.n; i++)
        if (str_eq(str_c(f->links.p[i].url), url))
            return;
    if (f->links.n >= FEED_LINKS)
        return;
    text_plain(title, false, &b);
    vec_push(&f->links, (FeedLink){str_dupz(url), str_dupz(str_cut(buf_str(&b), TITLE_BYTES))});
    buf_free(&b);
}

/**
 * Find the feeds that a web page names.
 * @param r (Reading*)
 * @param s (Str)
 * @return (void)
 */
static void read_page(Reading* r, Str s) {
    Mark m;
    s = str_sub(s, 0, PAGE_BYTES);
    while ((m = mark_next(&s)).kind != MARK_END) {
        Buf rel = {0}, type = {0}, href = {0}, title = {0}, url = {0};
        if (m.kind == MARK_OPEN && (str_ieq(m.s, S("script")) || str_ieq(m.s, S("style")))) {
            ptrdiff_t end = str_find(s, str_ieq(m.s, S("script")) ? S("</script") : S("</style"));
            s             = str_sub(s, end < 0 ? s.n : (size_t)end, s.n);
        } else if (m.kind == MARK_OPEN && str_ieq(m.s, S("link")) && mark_attr(&m, "rel", &rel) &&
                   str_ieq(str_trim(buf_str(&rel)), S("alternate")) &&
                   mark_attr(&m, "type", &type) && feed_type(buf_str(&type)) &&
                   mark_attr(&m, "href", &href) &&
                   text_address(buf_str(&href), r->url, r->inside, &url)) {
            mark_attr(&m, "title", &title);
            feed_add_link(r->out, buf_str(&url), buf_str(&title));
        }
        buf_free(&rel);
        buf_free(&type);
        buf_free(&href);
        buf_free(&title);
        buf_free(&url);
    }
}

/**
 * Decode what came to UTF-8. What says that it is UTF-8 and is not is taken for Windows-1252.
 * @param bytes (Str)
 * @param cut (bool) its last character may be damaged
 * @param type (Str) Content-Type
 * @param out (Buf*)
 * @return (void)
 */
static void decode(Str bytes, bool cut, Str type, Buf* out) {
    const char* name = enc_sniff_xml(bytes, type);
    bool utf8        = str_eq(str_c(name), S("UTF-8"));
    for (int turn = 0; turn < 2; turn++) {
        EncDecoder* d = enc_decoder_new(turn ? "windows-1252" : name, utf8 && !turn, false);
        out->n        = 0;
        bool ok       = d && enc_decode(d, bytes, !cut, out);
        if (d)
            enc_decoder_free(d);
        if (ok)
            return;
    }
}

/**
 * Tell whether a text begins as web pages do.
 * @param s (Str)
 * @return (bool)
 */
static bool is_page(Str s) {
    s = str_sub(s, 0, 2000);
    while (str_starts(s, S("<!--"))) {
        ptrdiff_t end = str_find(s, S("-->"));
        s             = str_trim(str_sub(s, end < 0 ? s.n : (size_t)end + 3, s.n));
    }
    return str_ieq(str_sub(s, 0, 14), S("<!doctype html")) || str_ieq(str_sub(s, 0, 5), S("<html"));
}

/**
 * Read a feed.
 * @param bytes (Str) the first FEED_BYTES at most
 * @param cut (bool) there was more
 * @param content_type (Str)
 * @param url (Str) where it came from
 * @param now (f64) wall_ms
 * @param out (Feed*) empty; to be freed whatever is returned
 * @return (FeedKind)
 */
FeedKind feed_parse(Str bytes, bool cut, Str content_type, Str url, f64 now, Feed* out) {
    Buf text  = {0};
    Reading r = {.out = out, .url = url, .now = now, .inside = host_is_inside(url_host_of(url))};
    buf_puts(&r.base, url);
    decode(bytes, cut, content_type, &text);
    Str s     = str_trim(buf_str(&text));
    s         = str_starts(s, S("\xEF\xBB\xBF")) ? str_trim(str_sub(s, 3, s.n)) : s;
    bool json = s.n && s.p[0] == '{', page = is_page(s);
    bool ok = json ? read_json(&r, s) : !page && read_xml(&r, s);
    if (page)
        read_page(&r, s);
    if (ok) {
        sort_items(out);
        out->title = draft_title(&r.head);
    }
    draft_free(&r.head);
    draft_free(&r.item);
    map_free(&r.seen);
    buf_free(&r.base);
    buf_free(&text);
    return ok ? FEED_OK : page ? FEED_PAGE : FEED_NONE;
}

/**
 * Free what feed_parse found.
 * @param f (Feed*)
 * @return (void)
 */
void feed_free(Feed* f) {
    for (size_t i = 0; i < f->items.n; i++) {
        free(f->items.p[i].url);
        free(f->items.p[i].title);
    }
    for (size_t i = 0; i < f->links.n; i++) {
        free(f->links.p[i].url);
        free(f->links.p[i].title);
    }
    vec_free(&f->items);
    vec_free(&f->links);
    free(f->title);
    *f = (Feed){0};
}
