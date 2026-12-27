#include "inspect.h"
#include "words.h"
#include <stdlib.h>

enum { MAP_LONG = 64 << 20 };

typedef struct ILoad {
    Inspect* v;
    char* script;
    Buf got;
    NetRequest* r;
    bool bad;
    struct ILoad* next;
} ILoad;

/**
 * Take a load out of the list of its tools and free it.
 * @param l (ILoad*)
 * @return (void)
 */
static void load_free(ILoad* l) {
    for (ILoad** at = (ILoad**)&l->v->loads; *at; at = &(*at)->next)
        if (*at == l) {
            *at = l->next;
            break;
        }
    free(l->script);
    buf_free(&l->got);
    free(l);
}

/**
 * NetCallbacks.headers.
 * @param ud (void*) ILoad
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    ILoad* l = ud;
    l->bad |= r->status != 200;
}

/**
 * NetCallbacks.data.
 * @param ud (void*) ILoad
 * @param chunk (Str)
 * @return (void)
 */
static void on_data(void* ud, Str chunk) {
    ILoad* l = ud;
    if (l->got.n + chunk.n > MAP_LONG)
        l->bad = true;
    if (!l->bad)
        buf_puts(&l->got, chunk);
}

/**
 * NetCallbacks.done.
 * @param ud (void*) ILoad
 * @param error (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* error) {
    ILoad* l   = ud;
    Inspect* v = l->v;
    IScript* s = inspect_script(v, str_c(l->script));
    Tab* t     = dev_tab(v->tab);
    if (s && (error || l->bad)) {
        s->asked = 2;
        inspect_log(v, tr_text(S("A source map could not be loaded")), INK_DIM);
    } else if (s)
        inspect_map_came(v, s, buf_str(&l->got));
    load_free(l);
    if (t && t->win)
        win_dirty(t->win, DIRTY(L_INSPECT));
}

/**
 * Take a source map that is in the script itself.
 * @param v (Inspect*)
 * @param s (IScript*)
 * @param url (Str) data:
 * @return (void)
 */
static void inside(Inspect* v, IScript* s, Str url) {
    const ptrdiff_t comma = str_find_ch(url, ',');
    Buf b                 = {0};
    if (comma < 0)
        return;
    const Str head = str_sub(url, 0, (size_t)comma), body = str_sub(url, (size_t)comma + 1, url.n);
    if (str_ends(head, S(";base64")))
        base64_decode_forgiving(body, &b);
    else
        url_percent_decode(body, &b);
    inspect_map_came(v, s, buf_str(&b));
    buf_free(&b);
}

/**
 * Fetch the source map of a script.
 * @param v (Inspect*)
 * @param s (IScript*)
 * @return (void)
 */
void iload_map(Inspect* v, IScript* s) {
    const Tab* t  = dev_tab(v->tab);
    const Str map = str_c(s->map);
    s->asked      = 2;
    if (str_starts(map, S("data:"))) {
        inside(v, s, map);
        return;
    }
    Url from = {0}, to = {0};
    Buf a = {0}, b = {0};
    if (t && t->page && url_parse(str_c(s->url), NULL, &from) && url_parse(map, &from, &to)) {
        url_origin(&from, &a);
        url_origin(&to, &b);
        const bool web = str_eq(to.scheme, S("https")) || str_eq(to.scheme, S("http"));
        Url page       = {0};
        Buf own        = {0};
        if (url_parse(str_c(t->url), NULL, &page))
            url_origin(&page, &own);
        const u8 outside = str_eq(buf_str(&own), buf_str(&b)) ? 0 : NEAR_ALL;
        url_free(&page);
        buf_free(&own);
        if (web && a.n && str_eq(buf_str(&a), buf_str(&b))) {
            ILoad* l        = xcalloc(1, sizeof *l);
            *l              = (ILoad){.v = v, .script = str_dupz(str_c(s->id)), .next = v->loads};
            NetFetch f      = {.method          = S("GET"),
                               .url             = to.href,
                               .mode            = MODE_SAME_ORIGIN,
                               .origin          = buf_str(&a),
                               .top_origin      = buf_str(&a),
                               .cred            = CRED_OMIT,
                               .redirect        = REDIR_ERROR,
                               .outside         = outside,
                               .referrer_policy = S("no-referrer")};
            NetCallbacks cb = {.ud = l, .headers = on_headers, .data = on_data, .done = on_done};
            Net* net        = browser_net(tab_browser(t));
            v->loads        = l;
            s->asked        = 1;
            NetRequest* r   = net ? net_fetch(net, &f, &cb) : NULL;
            if (v->loads == l && r)
                l->r = r;
            else if (!r && v->loads == l) {
                s->asked = 2;
                load_free(l);
            }
        } else
            inspect_log(v, tr_text(S("A source map is on another site: it was not loaded")),
                        INK_DIM);
    }
    url_free(&from);
    url_free(&to);
    buf_free(&a);
    buf_free(&b);
}

/**
 * Give up all that is on its way.
 * @param v (Inspect*)
 * @return (void)
 */
void iload_drop(Inspect* v) {
    while (v->loads) {
        ILoad* l = v->loads;
        if (l->r)
            net_cancel(l->r);
        load_free(l);
    }
}
