#include "searches.h"
#include "window_priv.h"
#include <stdio.h>
#include <string.h>

#define SEARCHES_MAX 200
#define KEY_MAX 24

static const SiteSearch shipped[] = {
    {"yt", "YouTube", "https://www.youtube.com/results?search_query=%s"},
    {"wiki", "Wikipedia", "https://en.wikipedia.org/w/index.php?search=%s"},
    {"gh", "GitHub", "https://github.com/search?q=%s"},
    {"osm", "OpenStreetMap", "https://www.openstreetmap.org/search?query=%s"},
};

static struct {
    VEC(SiteSearch) list;
    bool own;
    char* first;
} g_searches;

/**
 * Free the texts of a search.
 * @param s (SiteSearch*)
 * @return (void)
 */
void searches_drop(SiteSearch* s) {
    free(s->key);
    free(s->name);
    free(s->url);
    *s = (SiteSearch){0};
}

/**
 * Go back to the searches that come with the browser.
 * @return (void)
 */
void searches_reset(void) {
    for (size_t i = 0; i < g_searches.list.n; i++)
        searches_drop(&g_searches.list.p[i]);
    g_searches.list.n = 0;
    g_searches.own    = false;
    set_z(&g_searches.first, S(""));
    for (size_t i = 0; i < ARRAY_LEN(shipped); i++) {
        const SiteSearch* s = &shipped[i];
        vec_push(&g_searches.list, (SiteSearch){str_dupz(str_c(s->key)), str_dupz(str_c(s->name)),
                                                str_dupz(str_c(s->url))});
    }
}

/**
 * Return how many searches there are.
 * @return (int)
 */
int searches_count(void) { return (int)g_searches.list.n; }

/**
 * Return a search, or NULL when there is none with that number.
 * @param i (int)
 * @return (const SiteSearch*)
 */
const SiteSearch* searches_at(int i) {
    return i >= 0 && i < searches_count() ? &g_searches.list.p[i] : NULL;
}

/**
 * Find a search by its key.
 * @param key (Str)
 * @return (int) -1 when there is none
 */
int searches_find(Str key) {
    for (int i = 0; i < searches_count(); i++)
        if (str_ieq(key, str_c(g_searches.list.p[i].key)))
            return i;
    return -1;
}

/**
 * Tell which site an input such as "yt cats" searches.
 * @param in (Str)
 * @param words (Str*) what is searched for
 * @return (int) -1 when it is no such thing
 */
int searches_typed(Str in, Str* words) {
    in           = str_trim(in);
    ptrdiff_t sp = str_find_ch(in, ' ');
    if (sp <= 0)
        return -1;
    *words = str_trim(str_sub(in, (size_t)sp, in.n));
    return searches_find(str_sub(in, 0, (size_t)sp));
}

/**
 * Tell which search somebody has begun to type the key or the name of.
 * @param in (Str)
 * @return (int) -1 when it is none
 */
int searches_begun(Str in) {
    int i = searches_find(in);
    if (i >= 0 || in.n < 2)
        return i;
    for (i = 0; i < searches_count(); i++) {
        Str key = str_c(g_searches.list.p[i].key), name = str_c(g_searches.list.p[i].name);
        if ((key.n > in.n && str_ieq(str_sub(key, 0, in.n), in)) ||
            (name.n >= in.n && str_ieq(str_sub(name, 0, in.n), in)))
            return i;
    }
    return -1;
}

/**
 * Tell whether an address can be searched with: one of the web that says where the words go.
 * @param url (Str)
 * @return (bool)
 */
bool searches_template(Str url) {
    Url u;
    ptrdiff_t at = str_find(url, S("%s"));
    Str host     = url_host_of(url);
    if (at < 0 || !host.n || url.n > 2000 || !url_parse(url, NULL, &u))
        return false;
    const bool web = str_eq(u.scheme, S("https")) || str_eq(u.scheme, S("http"));
    url_free(&u);
    return web && url.p + at > host.p + host.n;
}

/**
 * Tell what is wrong with a key; NULL when nothing is.
 * @param i (int) the search it is for, or -1
 * @param key (Str)
 * @return (const char*)
 */
static const char* key_wrong(int i, Str key) {
    const int other = searches_find(key);
    if (!key.n || key.n > KEY_MAX)
        return "Give it a short word, such as \"yt\".";
    for (size_t k = 0; k < key.n; k++)
        if ((u8)key.p[k] <= ' ' || strchr("/:.?#", key.p[k]))
            return "The short word cannot have spaces, dots or any of / : ? # in it.";
    return other >= 0 && other != i ? "Another search has this short word." : NULL;
}

/**
 * Save the list, which private windows share with the others: to add a search is to ask for it to
 * be kept.
 * @return (void)
 */
void searches_save(void) {
    profile_save_settings(&app.prof);
    if (app.prof.incognito)
        profile_save_settings(&app_home()->prof);
}

/**
 * Change a search or add one, and save the list.
 * @param i (int) the one to change, or -1
 * @param key (Str)
 * @param name (Str) empty: the key
 * @param url (Str)
 * @param why (const char**) what is wrong
 * @return (bool)
 */
bool searches_put(int i, Str key, Str name, Str url, const char** why) {
    key  = str_trim(key);
    name = str_trim(name);
    url  = str_trim(url);
    *why = key_wrong(i, key);
    if (!*why && !searches_template(url))
        *why = "The address has to begin with https:// and have %s where the words go.";
    if (!*why && i < 0 && searches_count() >= SEARCHES_MAX)
        *why = "There are too many searches.";
    if (*why)
        return false;
    SiteSearch s = {str_dupz(key), str_dupz(str_cut(name.n ? name : key, 80)), str_dupz(url)};
    if (searches_at(i)) {
        searches_drop(&g_searches.list.p[i]);
        g_searches.list.p[i] = s;
    } else
        vec_push(&g_searches.list, s);
    g_searches.own = true;
    searches_save();
    return true;
}

/**
 * Take a search out of the list and save it. The engine to search with stays the same, or becomes
 * the first when it was this one.
 * @param i (int)
 * @return (SiteSearch) the caller's; all NULL when there is none
 */
SiteSearch searches_take(int i) {
    if (!searches_at(i))
        return (SiteSearch){0};
    SiteSearch s = g_searches.list.p[i];
    vec_remove(&g_searches.list, (size_t)i);
    g_searches.own = true;
    int* engine    = &app.prof.set.engine;
    if (*engine == nsearch_engines + i)
        *engine = 0;
    else if (*engine > nsearch_engines + i)
        --*engine;
    searches_save();
    return s;
}

/**
 * Put a search back where it was, unless its key was given to another since.
 * @param i (int)
 * @param s (SiteSearch*) emptied
 * @return (int) where it is now, or -1
 */
int searches_restore(int i, SiteSearch* s) {
    i = CLAMP(i, 0, searches_count());
    if (!s->key || searches_find(str_c(s->key)) >= 0) {
        searches_drop(s);
        return -1;
    }
    vec_insert(&g_searches.list, (size_t)i, *s);
    *s = (SiteSearch){0};
    if (app.prof.set.engine >= nsearch_engines + i)
        app.prof.set.engine++;
    searches_save();
    return i;
}

/**
 * Make a key for a site from its name, with a number when others have it.
 * @param host (Str)
 * @param out (Buf*)
 * @return (void)
 */
void searches_free_key(Str host, Buf* out) {
    if (str_starts(host, S("www.")))
        host = str_sub(host, 4, host.n);
    for (size_t i = 0; i < host.n && out->n < 12; i++) {
        const int c = ch_lower(host.p[i]);
        if (c == '.' || c == ':')
            break;
        if (ch_alpha(c) || ch_digit(c))
            buf_putc(out, (char)c);
    }
    if (!out->n)
        buf_puts(out, S("s"));
    const size_t n = out->n;
    for (int k = 2; searches_find(buf_str(out)) >= 0; k++) {
        out->n = n;
        buf_printf(out, "%d", k);
    }
}

/**
 * Return how many engines can be searched with.
 * @return (int)
 */
int engine_count(void) { return nsearch_engines + searches_count(); }

/**
 * Return the name of an engine; of the first when there is none with that number.
 * @param engine (int)
 * @return (const char*)
 */
const char* engine_name(int engine) {
    const SiteSearch* s = searches_at(engine - nsearch_engines);
    return s ? s->name : search_engines[engine > 0 && engine < nsearch_engines ? engine : 0].name;
}

/**
 * Append the address that searches for words with an engine.
 * @param engine (int)
 * @param words (Str)
 * @param out (Buf*)
 * @return (void)
 */
void engine_url(int engine, Str words, Buf* out) {
    const SiteSearch* s = searches_at(engine - nsearch_engines);
    if (!s) {
        buf_puts(out,
                 str_c(search_engines[engine > 0 && engine < nsearch_engines ? engine : 0].url));
        url_percent_encode(words, "component", out);
        return;
    }
    Str t = str_c(s->url);
    for (ptrdiff_t at; (at = str_find(t, S("%s"))) >= 0;) {
        buf_puts(out, str_sub(t, 0, (size_t)at));
        url_percent_encode(words, "component", out);
        t = str_sub(t, (size_t)at + 2, t.n);
    }
    buf_puts(out, t);
}

/**
 * Take over a line of the settings file. The first one about searches ends the list that comes
 * with the browser.
 * @param f (const Str*) key and values
 * @param n (int) number of fields
 * @return (bool) false when it is about something else
 */
bool searches_load(const Str* f, int n) {
    if (n == 2 && str_eq(f[0], S("search-with"))) {
        set_z(&g_searches.first, f[1]);
        return true;
    }
    if (n == 2 && str_eq(f[0], S("searches"))) {
        for (size_t i = 0; i < g_searches.list.n; i++)
            searches_drop(&g_searches.list.p[i]);
        g_searches.list.n = 0;
        g_searches.own    = true;
        return true;
    }
    if (n != 4 || !str_eq(f[0], S("site-search")))
        return false;
    if (g_searches.own && !key_wrong(-1, f[1]) && searches_template(f[3]) &&
        searches_count() < SEARCHES_MAX)
        vec_push(&g_searches.list,
                 (SiteSearch){str_dupz(f[1]), str_dupz(str_cut(f[2], 80)), str_dupz(f[3])});
    return true;
}

/**
 * Choose the engine of the user's own that the settings name.
 * @param s (Settings*)
 * @return (void)
 */
void searches_loaded(Settings* s) {
    int i = g_searches.first && *g_searches.first ? searches_find(str_c(g_searches.first)) : -1;
    if (i >= 0)
        s->engine = nsearch_engines + i;
}

/**
 * Append the lines of the settings file. Versions that do not know them leave them out and search
 * with the built-in engine that is named beside.
 * @param s (const Settings*)
 * @param out (Buf*)
 * @return (void)
 */
void searches_store(const Settings* s, Buf* out) {
    const SiteSearch* with = searches_at(s->engine - nsearch_engines);
    if (with)
        put_rec(out, 2, (Str[]){S("search-with"), str_c(with->key)});
    if (!g_searches.own)
        return;
    put_rec(out, 2, (Str[]){S("searches"), S("own")});
    for (size_t i = 0; i < g_searches.list.n; i++) {
        const SiteSearch* e = &g_searches.list.p[i];
        put_rec(out, 4, (Str[]){S("site-search"), str_c(e->key), str_c(e->name), str_c(e->url)});
    }
}
