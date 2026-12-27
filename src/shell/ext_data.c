#include "keeps.h"
#include "ext.h"
#include "window_priv.h"
#include <stdio.h>

enum { QUOTA_LOCAL = 10 << 20, QUOTA_SYNC = 102400, QUOTA_ITEM = 8192, QUOTA_ITEMS = 512 };

/**
 * Return the storage area that a call names.
 * @param c (const ExtCall*) fails when it may not be used from here
 * @param kind (ExtAreaKind*)
 * @return (ExtArea*) or NULL
 */
static ExtArea* area_of(const ExtCall* c, ExtAreaKind* kind) {
    Str s = str_sub(c->name, 8, c->name.n);
    *kind = str_starts(s, S("sync."))      ? AREA_SYNC
            : str_starts(s, S("session.")) ? AREA_SESSION
                                           : AREA_LOCAL;
    if (c->from->role != ROLE_SCRIPT || c->e->area[*kind].open)
        return ext_area(c->e, *kind);
    call_fail(c, "Access to storage is not allowed from this context.");
    return NULL;
}

/**
 * Append a stored value to an object, if there is one.
 * @param a (const ExtArea*)
 * @param key (Str)
 * @param other (Str) JSON to use when nothing is stored, or empty
 * @param b (Buf*)
 * @return (void)
 */
static void put_value(const ExtArea* a, Str key, Str other, Buf* b) {
    const char* v = map_get(&a->vals, key);
    if (!v && !other.n)
        return;
    buf_puts(b, b->p[b->n - 1] == '{' ? S("") : S(","));
    json_quote(b, key);
    buf_putc(b, ':');
    buf_puts(b, v ? str_c(v) : other);
}

/**
 * storage.*.get(keys?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_get(ExtCall* c) {
    ExtAreaKind k;
    const Json* keys = call_arg(c, 0);
    const ExtArea* a = area_of(c, &k);
    Buf b            = {0};
    if (!a)
        return;
    buf_putc(&b, '{');
    if (!keys)
        for (size_t i = 0; i < a->vals.cap; i++)
            if (a->vals.ents[i].used)
                put_value(a, a->vals.ents[i].key, S(""), &b);
    if (keys && keys->type == JSON_STRING)
        put_value(a, keys->text, S(""), &b);
    for (const Json* x = keys ? keys->child : NULL; x; x = x->next)
        if (keys->type == JSON_OBJECT)
            put_value(a, x->key, x->raw, &b);
        else if (x->type == JSON_STRING)
            put_value(a, x->text, S(""), &b);
    buf_putc(&b, '}');
    call_done(c, buf_str(&b));
    buf_free(&b);
}

typedef struct Changes {
    Buf json;
    bool wanted;
} Changes;

/**
 * Change a stored value and note that.
 * @param a (ExtArea*)
 * @param key (Str)
 * @param json (Str) empty to remove it
 * @param ch (Changes*)
 * @return (void)
 */
static void change(ExtArea* a, Str key, Str json, Changes* ch) {
    const char* old = map_get(&a->vals, key);
    if (old ? str_eq(str_c(old), json) : !json.n)
        return;
    if (ch->wanted) {
        Buf* b = &ch->json;
        buf_puts(b, b->n ? S(",") : S("{"));
        json_quote(b, key);
        buf_puts(b, S(":{"));
        if (old) {
            buf_puts(b, S("\"oldValue\":"));
            buf_puts(b, str_c(old));
        }
        buf_puts(b, old && json.n ? S(",") : S(""));
        if (json.n) {
            buf_puts(b, S("\"newValue\":"));
            buf_puts(b, json);
        }
        buf_putc(b, '}');
    }
    area_put(a, key, json);
}

/**
 * Tell whether anything of an extension listens to changes of what it stores.
 * @param e (const Ext*)
 * @return (bool)
 */
static bool changes_wanted(const Ext* e) {
    for (size_t i = 0; i < e->wants.cap; i++)
        if (e->wants.ents[i].used && str_starts(e->wants.ents[i].key, S("storage.")))
            return true;
    for (size_t i = 0; i < peers.n; i++)
        for (size_t k = 0; peers.p[i]->e == e && k < peers.p[i]->listeners.n; k++)
            if (str_starts(peers.p[i]->listeners.p[k]->event, S("storage.")))
                return true;
    return false;
}

/**
 * Tell the contexts of an extension what has changed.
 * @param e (Ext*)
 * @param k (ExtAreaKind)
 * @param ch (Changes*) freed
 * @return (void)
 */
static void changes_tell(Ext* e, ExtAreaKind k, Changes* ch) {
    static const char* const names[] = {"local", "sync", "session"};
    if (ch->json.n) {
        Buf b = {0};
        char event[40];
        snprintf(event, sizeof event, "storage.%s.onChanged", names[k]);
        buf_putc(&b, '[');
        buf_puts(&b, buf_str(&ch->json));
        buf_puts(&b, S("}]"));
        ext_fire(e, str_c(event), buf_str(&b));
        if (e->area[k].open)
            ext_fire_pages(e, str_c(event), buf_str(&b));
        b.n--;
        buf_printf(&b, ",\"%s\"]", names[k]);
        ext_fire(e, S("storage.onChanged"), buf_str(&b));
        if (e->area[k].open)
            ext_fire_pages(e, S("storage.onChanged"), buf_str(&b));
        buf_free(&b);
    }
    buf_free(&ch->json);
}

/**
 * Tell whether new values fit into a storage area.
 * @param c (const ExtCall*) fails when they do not
 * @param a (const ExtArea*)
 * @param k (ExtAreaKind)
 * @param o (const Json*) the values
 * @return (bool)
 */
static bool fits(const ExtCall* c, const ExtArea* a, ExtAreaKind k, const Json* o) {
    size_t more = 0, items = a->vals.n;
    bool big = false;
    for (const Json* x = o->child; x; x = x->next) {
        more += x->key.n + x->raw.n;
        big |= x->key.n + x->raw.n > QUOTA_ITEM;
        const char* old = map_get(&a->vals, x->key);
        items += !old;
        more -= old ? MIN(more, x->key.n + strlen(old)) : 0;
    }
    const size_t limit = k == AREA_SYNC                                   ? QUOTA_SYNC
                         : k == AREA_LOCAL && ext_has(c->e, EP_UNLIMITED) ? (size_t)1 << 30
                                                                          : QUOTA_LOCAL;
    if (a->bytes + more <= limit && (k != AREA_SYNC || (!big && items <= QUOTA_ITEMS)))
        return true;
    call_fail(c, "Resource::kQuotaBytes quota exceeded");
    return false;
}

/**
 * storage.*.set(values).
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_set(ExtCall* c) {
    ExtAreaKind k;
    const Json* o = call_arg(c, 0);
    ExtArea* a    = area_of(c, &k);
    Changes ch    = {.wanted = changes_wanted(c->e)};
    if (!a)
        return;
    if (!o || o->type != JSON_OBJECT)
        call_fail(c, "The values must be an object.");
    else if (fits(c, a, k, o)) {
        for (const Json* x = o->child; x; x = x->next)
            change(a, x->key, x->raw, &ch);
        changes_tell(c->e, k, &ch);
        call_done(c, S(""));
    }
}

/**
 * storage.*.remove(keys) and storage.*.clear().
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_remove(ExtCall* c) {
    ExtAreaKind k;
    ExtNames keys = {0};
    ExtArea* a    = area_of(c, &k);
    Changes ch    = {.wanted = changes_wanted(c->e)};
    Arena ar      = {0};
    if (!a)
        return;
    if (str_ends(c->name, S(".clear"))) {
        for (size_t i = 0; i < a->vals.cap; i++)
            if (a->vals.ents[i].used)
                vec_push(&keys, arena_str(&ar, a->vals.ents[i].key));
    } else
        names_read(call_arg(c, 0), &keys);
    for (size_t i = 0; i < keys.n; i++)
        change(a, keys.p[i], S(""), &ch);
    changes_tell(c->e, k, &ch);
    call_done(c, S(""));
    vec_free(&keys);
    arena_free(&ar);
}

/**
 * storage.*.getKeys().
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_keys(ExtCall* c) {
    ExtAreaKind k;
    const ExtArea* a = area_of(c, &k);
    Buf b            = {0};
    if (!a)
        return;
    buf_putc(&b, '[');
    for (size_t i = 0; i < a->vals.cap; i++)
        if (a->vals.ents[i].used) {
            buf_puts(&b, b.n > 1 ? S(",") : S(""));
            json_quote(&b, a->vals.ents[i].key);
        }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * storage.*.getBytesInUse(keys?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_bytes(ExtCall* c) {
    ExtAreaKind k;
    char num[32];
    ExtNames keys    = {0};
    const ExtArea* a = area_of(c, &k);
    if (!a)
        return;
    size_t n = a->bytes;
    if (call_arg(c, 0)) {
        names_read(call_arg(c, 0), &keys);
        n = 0;
        for (size_t i = 0; i < keys.n; i++) {
            const char* v = map_get(&a->vals, keys.p[i]);
            n += v ? keys.p[i].n + strlen(v) : 0;
        }
    }
    snprintf(num, sizeof num, "%zu", n);
    call_done(c, str_c(num));
    vec_free(&keys);
}

/**
 * storage.*.setAccessLevel({accessLevel}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_level(ExtCall* c) {
    ExtAreaKind k;
    ExtArea* a = c->from->role == ROLE_SCRIPT ? NULL : area_of(c, &k);
    if (!a) {
        call_fail(c, "Context cannot set the storage access level");
        return;
    }
    a->open = str_eq(json_text(call_arg(c, 0), "accessLevel"), S("TRUSTED_AND_UNTRUSTED_CONTEXTS"));
    ext_save(c->e);
    call_done(c, S(""));
}

/**
 * storage.managed.*: nobody manages this browser.
 * @param c (ExtCall*)
 * @return (void)
 */
static void storage_managed(ExtCall* c) {
    call_done(c, str_ends(c->name, S("get"))       ? S("{}")
                 : str_ends(c->name, S("getKeys")) ? S("[]")
                                                   : S("0"));
}

typedef struct CookieFind {
    const Ext* e;
    const Json* filter;
    Url url;
    bool by_url, one;
    Buf out;
    Buf drop;
    int n;
} CookieFind;

/**
 * Tell whether a cookie goes to a host and path.
 * @param c (const CookieInfo*)
 * @param u (const Url*)
 * @return (bool)
 */
static bool cookie_goes(const CookieInfo* c, const Url* u) {
    const bool same = str_eq(u->host, c->domain);
    const bool sub  = !c->host_only && u->host.n > c->domain.n && str_ends(u->host, c->domain) &&
                     u->host.p[u->host.n - c->domain.n - 1] == '.';
    return (same || sub) && str_starts(u->path, c->path) &&
           (!c->secure || str_eq(u->scheme, S("https")));
}

/**
 * Tell whether a cookie is one that a call asks for.
 * @param f (const CookieFind*)
 * @param c (const CookieInfo*)
 * @return (bool)
 */
static bool cookie_wanted(const CookieFind* f, const CookieInfo* c) {
    Str domain = json_text(f->filter, "domain");
    domain     = str_starts(domain, S(".")) ? str_sub(domain, 1, domain.n) : domain;
    if ((f->one && f->n) || c->partition.n || (f->by_url && !cookie_goes(c, &f->url)))
        return false;
    if (json_get(f->filter, "name") && !str_eq(json_text(f->filter, "name"), c->name))
        return false;
    if (domain.n && !str_eq(domain, c->domain) &&
        !(c->domain.n > domain.n && str_ends(c->domain, domain) &&
          c->domain.p[c->domain.n - domain.n - 1] == '.'))
        return false;
    return (!json_get(f->filter, "secure") || json_true(f->filter, "secure") == c->secure) &&
           (!json_get(f->filter, "session") || json_true(f->filter, "session") != c->persistent);
}

/**
 * Tell whether an extension may see the cookies of a cookie's host.
 * @param e (const Ext*)
 * @param c (const CookieInfo*)
 * @return (bool)
 */
static bool cookie_open_to(const Ext* e, const CookieInfo* c) {
    Buf at = {0};
    Url u;
    buf_printf(&at, "%s://" STR_FMT "/", c->secure ? "https" : "http", STR_ARG(c->domain));
    const bool parsed = url_parse(buf_str(&at), NULL, &u);
    const bool may    = parsed && ext_may(e, &u) && ext_allowed(e, u.href);
    if (parsed)
        url_free(&u);
    buf_free(&at);
    return may;
}

/**
 * Append a cookie if it is one that the call asks for and that the extension may see.
 * @param ud (void*) a CookieFind
 * @param c (const CookieInfo*)
 * @return (void)
 */
static void cookie_found(void* ud, const CookieInfo* c) {
    static const char* const same[] = {"unspecified", "no_restriction", "lax", "strict"};
    CookieFind* f                   = ud;
    if (!cookie_wanted(f, c) || !cookie_open_to(f->e, c))
        return;
    buf_puts(&f->out, f->n++ ? S(",{\"storeId\":\"0\"") : S("{\"storeId\":\"0\""));
    json_field(&f->out, "name", c->name);
    json_field(&f->out, "value", c->value);
    buf_puts(&f->out, c->host_only ? S(",\"domain\":\"") : S(",\"domain\":\"."));
    buf_puts(&f->out, c->domain);
    buf_putc(&f->out, '"');
    json_field(&f->out, "path", c->path);
    buf_printf(&f->out,
               ",\"hostOnly\":%s,\"httpOnly\":%s,\"secure\":%s,\"session\":%s,\"sameSite\":\"%s\"",
               c->host_only ? "true" : "false", c->http_only ? "true" : "false",
               c->secure ? "true" : "false", c->persistent ? "false" : "true",
               same[MIN(c->same_site, 3)]);
    if (c->persistent)
        buf_printf(&f->out, ",\"expirationDate\":%.3f", c->expires / 1000);
    buf_putc(&f->out, '}');
    f->drop.n = 0;
    buf_puts(&f->drop, c->name);
    buf_puts(&f->drop, S("=; Max-Age=0; Path="));
    buf_puts(&f->drop, c->path);
    if (!c->host_only) {
        buf_puts(&f->drop, S("; Domain="));
        buf_puts(&f->drop, c->domain);
    }
    buf_puts(&f->drop, c->secure ? S("; Secure") : S(""));
}

/**
 * cookies.get({url, name}), getAll(filter) and remove({url, name}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void cookies_find(ExtCall* c) {
    const bool drop = str_eq(c->name, S("cookies.remove"));
    CookieFind f    = {.e = c->e, .filter = call_arg(c, 0), .one = !str_ends(c->name, S("All"))};
    Str url         = json_text(f.filter, "url");
    if (url.n)
        f.by_url = url_parse(url, NULL, &f.url);
    if (!f.by_url && (f.one || url.n)) {
        call_fail(c, "Invalid url: \"" STR_FMT "\".", STR_ARG(str_cut(url, 200)));
        return;
    }
    if (f.by_url && !ext_may(c->e, &f.url))
        call_fail(c, "No host permissions for cookies at url: \"" STR_FMT "\".",
                  STR_ARG(str_cut(url, 200)));
    else {
        buf_puts(&f.out, f.one ? S("") : S("["));
        cookies_each(browser_net(app.b), cookie_found, &f);
        buf_puts(&f.out, f.one ? S("") : S("]"));
        if (drop && f.n)
            cookies_set(browser_net(app.b), &f.url, buf_str(&f.drop), true);
        call_done(c, f.out.n ? buf_str(&f.out) : S("null"));
    }
    if (f.by_url)
        url_free(&f.url);
    buf_free(&f.out);
    buf_free(&f.drop);
}

/**
 * Tell whether a text can be a part of a cookie line.
 * @param s (Str)
 * @return (bool)
 */
static bool cookie_text(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] < 32 || s.p[i] == ';' || s.p[i] == 127)
            return false;
    return true;
}

/**
 * cookies.set({url, name, value, domain, path, secure, httpOnly, sameSite, expirationDate}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void cookies_put(ExtCall* c) {
    const Json* o = call_arg(c, 0);
    Str name = json_text(o, "name"), value = json_text(o, "value");
    Str domain = json_text(o, "domain"), path = json_text(o, "path"),
        same = json_text(o, "sameSite");
    Url u;
    Buf b = {0};
    if (!url_parse(json_text(o, "url"), NULL, &u)) {
        call_fail(c, "Invalid url.");
        return;
    }
    if (!ext_may(c->e, &u) || !ext_allowed(c->e, u.href))
        call_fail(c, "No host permissions for cookies at this url.");
    else if (!cookie_text(name) || !cookie_text(value) || !cookie_text(domain) ||
             !cookie_text(path) || str_find_ch(name, '=') >= 0)
        call_fail(c, "Failed to parse or set cookie named \"" STR_FMT "\".",
                  STR_ARG(str_cut(name, 100)));
    else {
        buf_printf(&b, STR_FMT "=" STR_FMT "; Path=" STR_FMT, STR_ARG(name), STR_ARG(value),
                   STR_ARG(path.n ? path : S("/")));
        if (domain.n)
            buf_printf(&b, "; Domain=" STR_FMT, STR_ARG(domain));
        if (json_get(o, "expirationDate"))
            buf_printf(&b, "; Max-Age=%.0f", json_num(o, "expirationDate", 0) - wall_ms() / 1000);
        buf_puts(&b, json_true(o, "secure") ? S("; Secure") : S(""));
        buf_puts(&b, json_true(o, "httpOnly") ? S("; HttpOnly") : S(""));
        buf_puts(&b, str_eq(same, S("no_restriction")) ? S("; SameSite=None")
                     : str_eq(same, S("lax"))          ? S("; SameSite=Lax")
                     : str_eq(same, S("strict"))       ? S("; SameSite=Strict")
                                                       : S(""));
        cookies_set(browser_net(app.b), &u, buf_str(&b), true);
        CookieFind f = {.e = c->e, .filter = o, .url = u, .by_url = true, .one = true};
        cookies_each(browser_net(app.b), cookie_found, &f);
        call_done(c, f.out.n ? buf_str(&f.out) : S("null"));
        buf_free(&f.out);
        buf_free(&f.drop);
    }
    buf_free(&b);
    url_free(&u);
}

/**
 * cookies.getAllCookieStores(): there is one.
 * @param c (ExtCall*)
 * @return (void)
 */
static void cookies_stores(ExtCall* c) {
    Buf b      = {0};
    bool first = true;
    buf_puts(&b, S("[{\"id\":\"0\",\"tabIds\":["));
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            if (!ext_knows(app.wins.p[i]->tabs.p[k]))
                continue;
            buf_printf(&b, "%s%d", first ? "" : ",", app.wins.p[i]->tabs.p[k]->id);
            first = false;
        }
    buf_puts(&b, S("]}]"));
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether a text is in another one, whatever the case.
 * @param s (Str)
 * @param want (Str)
 * @return (bool)
 */
static bool has_text(Str s, Str want) {
    for (size_t i = 0; i + want.n <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + want.n), want))
            return true;
    return !want.n;
}

/**
 * history.search({text, startTime, endTime, maxResults}) and topSites.get().
 * @param c (ExtCall*)
 * @return (void)
 */
static void history_search(ExtCall* c) {
    const Json* o   = call_arg(c, 0);
    const bool top  = str_eq(c->name, S("topSites.get"));
    Str text        = json_text(o, "text");
    const f64 from  = json_num(o, "startTime", text.n || top ? 0 : wall_ms() - 864e5);
    const f64 until = json_num(o, "endTime", 1e300),
              max   = json_num(o, "maxResults", top ? 20 : 100);
    int n           = 0;
    Buf b           = {0};
    buf_putc(&b, '[');
    for (size_t i = app.prof.hist.n; i-- > 0 && n < max;) {
        const HistEnt* h = app.prof.hist.p[i];
        if (h->last < from || h->last > until || (top && h->visits < 3) ||
            (!has_text(str_c(h->url), text) && !has_text(str_c(h->title), text)))
            continue;
        buf_printf(&b, "%s{", n++ ? "," : "");
        if (!top)
            buf_printf(&b,
                       "\"id\":\"%zu\",\"lastVisitTime\":%.0f,\"visitCount\":%u,\"typedCount\":%u",
                       i, h->last, h->visits, h->typed);
        json_field(&b, "url", str_c(h->url));
        json_field(&b, "title", str_c(h->title));
        buf_putc(&b, '}');
    }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * history.deleteUrl({url}) and addUrl({url}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void history_change(ExtCall* c) {
    Str url = json_text(call_arg(c, 0), "url");
    if (str_eq(c->name, S("history.deleteUrl")))
        profile_forget(&app.prof, url);
    else if (is_web_url(url))
        profile_visit(&app.prof, url, S(""), false);
    call_done(c, S(""));
}

/**
 * Append a bookmark as extensions see it: all are in one folder.
 * @param i (size_t)
 * @param b (Buf*)
 * @return (void)
 */
static void mark_json(size_t i, Buf* b) {
    const Bookmark* m = &app.prof.marks.p[i];
    buf_printf(b, "{\"id\":\"%zu\",\"parentId\":\"1\",\"index\":%zu,\"syncing\":false", i + 10, i);
    json_field(b, "url", str_c(m->url));
    json_field(b, "title", str_c(m->title));
    buf_putc(b, '}');
}

/**
 * Append the bookmarks in which a text is found.
 * @param text (Str) empty: all
 * @param url (Str) exactly this address, or empty
 * @param recent (size_t) only so many, the newest first; 0: all, the oldest first
 * @param b (Buf*)
 * @return (void)
 */
static void marks_list(Str text, Str url, size_t recent, Buf* b) {
    const size_t all = app.prof.marks.n;
    size_t n         = 0;
    buf_putc(b, '[');
    for (size_t i = 0; i < all && (!recent || n < recent); i++) {
        const size_t at   = recent ? all - 1 - i : i;
        const Bookmark* m = &app.prof.marks.p[at];
        if ((!has_text(str_c(m->url), text) && !has_text(str_c(m->title), text)) ||
            (url.n && !str_eq(url, str_c(m->url))) || keep_hides(str_c(m->url)))
            continue;
        buf_puts(b, n++ ? S(",") : S(""));
        mark_json(at, b);
    }
    buf_putc(b, ']');
}

/**
 * bookmarks.getTree(), getChildren(id), getRecent(n) and search(query).
 * @param c (ExtCall*)
 * @return (void)
 */
static void marks_get(ExtCall* c) {
    const Json* q   = call_arg(c, 0);
    const bool tree = str_ends(c->name, S("getTree"));
    Buf b           = {0};
    if (str_ends(c->name, S("search")))
        marks_list(q && q->type == JSON_STRING ? q->text : json_text(q, "query"),
                   json_text(q, "url"), 0, &b);
    else if (str_ends(c->name, S("getRecent")))
        marks_list(S(""), S(""), q && q->number >= 1 ? (size_t)MIN(q->number, 1e6) : 1, &b);
    else if (!tree && !(q && str_eq(q->text, S("0"))))
        marks_list(S(""), S(""), 0, &b);
    else {
        buf_puts(&b, tree ? S("[{\"id\":\"0\",\"title\":\"\",\"syncing\":false,\"children\":[")
                          : S("["));
        buf_puts(&b, S("{\"id\":\"1\",\"parentId\":\"0\",\"index\":0,\"title\":\"Bookmarks\","
                       "\"syncing\":false,\"children\":"));
        marks_list(S(""), S(""), 0, &b);
        buf_puts(&b, tree ? S("}]}]") : S("}]"));
    }
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * bookmarks.create({url, title}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void marks_create(ExtCall* c) {
    const Json* o = call_arg(c, 0);
    Str url       = json_text(o, "url");
    Buf b         = {0};
    if (!is_web_url(url)) {
        call_fail(c, "This browser has bookmarks of web pages only, and no folders.");
        return;
    }
    if (profile_mark_find(&app.prof, url) < 0)
        profile_mark_add(&app.prof, url, json_text(o, "title"), -1);
    plat_marks_changed();
    const int i = profile_mark_find(&app.prof, url);
    if (i >= 0)
        mark_json((size_t)i, &b);
    call_done(c, buf_str(&b));
    buf_free(&b);
}

const ExtApiRow api_store[] = {
    {"storage.local.get", EPB(STORAGE), true, storage_get},
    {"storage.sync.get", EPB(STORAGE), true, storage_get},
    {"storage.session.get", EPB(STORAGE), true, storage_get},
    {"storage.managed.get", EPB(STORAGE), true, storage_managed},
    {"storage.local.set", EPB(STORAGE), true, storage_set},
    {"storage.sync.set", EPB(STORAGE), true, storage_set},
    {"storage.session.set", EPB(STORAGE), true, storage_set},
    {"storage.local.remove", EPB(STORAGE), true, storage_remove},
    {"storage.sync.remove", EPB(STORAGE), true, storage_remove},
    {"storage.session.remove", EPB(STORAGE), true, storage_remove},
    {"storage.local.clear", EPB(STORAGE), true, storage_remove},
    {"storage.sync.clear", EPB(STORAGE), true, storage_remove},
    {"storage.session.clear", EPB(STORAGE), true, storage_remove},
    {"storage.local.getKeys", EPB(STORAGE), true, storage_keys},
    {"storage.sync.getKeys", EPB(STORAGE), true, storage_keys},
    {"storage.session.getKeys", EPB(STORAGE), true, storage_keys},
    {"storage.managed.getKeys", EPB(STORAGE), true, storage_managed},
    {"storage.local.getBytesInUse", EPB(STORAGE), true, storage_bytes},
    {"storage.sync.getBytesInUse", EPB(STORAGE), true, storage_bytes},
    {"storage.session.getBytesInUse", EPB(STORAGE), true, storage_bytes},
    {"storage.managed.getBytesInUse", EPB(STORAGE), true, storage_managed},
    {"storage.local.setAccessLevel", EPB(STORAGE), true, storage_level},
    {"storage.sync.setAccessLevel", EPB(STORAGE), true, storage_level},
    {"storage.session.setAccessLevel", EPB(STORAGE), true, storage_level},
    {"cookies.get", EPB(COOKIES), false, cookies_find},
    {"cookies.getAll", EPB(COOKIES), false, cookies_find},
    {"cookies.remove", EPB(COOKIES), false, cookies_find},
    {"cookies.set", EPB(COOKIES), false, cookies_put},
    {"cookies.getAllCookieStores", EPB(COOKIES), false, cookies_stores},
    {"history.search", EPB(HISTORY), false, history_search},
    {"history.deleteUrl", EPB(HISTORY), false, history_change},
    {"history.addUrl", EPB(HISTORY), false, history_change},
    {"topSites.get", EPB(TOP_SITES), false, history_search},
    {"bookmarks.getTree", EPB(BOOKMARKS), false, marks_get},
    {"bookmarks.getChildren", EPB(BOOKMARKS), false, marks_get},
    {"bookmarks.getRecent", EPB(BOOKMARKS), false, marks_get},
    {"bookmarks.search", EPB(BOOKMARKS), false, marks_get},
    {"bookmarks.create", EPB(BOOKMARKS), false, marks_create},
    {NULL, 0, false, NULL},
};
