#include "http.h"
#include <stdio.h>

static const struct {
    NetDns about;
    const char* at[4];
} known[] = {
    {{"Quad9", "https://dns.quad9.net/dns-query",
      "A foundation in Switzerland. It does not find names that are known for malware."},
     {"9.9.9.9", "149.112.112.112", "2620:fe::fe", "2620:fe::9"}},
    {{"Cloudflare", "https://cloudflare-dns.com/dns-query",
      "A company in the United States that also carries a large part of all websites."},
     {"1.1.1.1", "1.0.0.1", "2606:4700:4700::1111", "2606:4700:4700::1001"}},
    {{"Google", "https://dns.google/dns-query",
      "The company in the United States that also sells most of the ads on the web."},
     {"8.8.8.8", "8.8.4.4", "2001:4860:4860::8888", "2001:4860:4860::8844"}},
};

enum {
    TYPE_A     = 1,
    TYPE_AAAA  = 28,
    TYPE_OPT   = 41,
    TYPE_HTTPS = 65,
    PAD_TO     = 128,
    MAX_ANSWER = 65535
};

enum { NO_NAME = 3, MAX_EACH = 8 };

#define ASK_LIMIT_MS 10000.0
#define KEYS_WAIT_MS 2000.0
#define TTL_LEAST_S 10
#define TTL_MOST_S 3600

struct DohServer {
    struct DohServer* next;
    Str host, authority, target;
    int port, known;
};

typedef struct DohPart {
    struct DohAsk* ask;
    u32 type;
    Xfer x;
    Buf query, body;
    int status;
    bool over, ok;
} DohPart;

struct DohAsk {
    struct DohAsk* next;
    Str key, host;
    DohPart part[3];
    f64 began, addressed;
};

typedef struct Found {
    const struct DohAsk* ask;
    OsAddr a[2][MAX_EACH];
    size_t n[2];
    u32 type, priority;
    Str ech;
    bool h3;
} Found;

/**
 * Return a name server that is known by name.
 * @param i (size_t)
 * @return (const NetDns*) NULL behind the last one
 */
const NetDns* net_dns_known(size_t i) { return i < ARRAY_LEN(known) ? &known[i].about : NULL; }

/**
 * Read the address of a name server as its operator writes it.
 * @param url (Str)
 * @param u (Url*) to be freed when true
 * @return (bool)
 */
static bool read_server(Str url, Url* u) {
    ptrdiff_t form = str_find_ch(url, '{');
    if (!url_parse(form < 0 ? url : str_sub(url, 0, (size_t)form), NULL, u))
        return false;
    if (str_eq(u->scheme, S("https")) && u->host.n && !u->username.n && !u->password.n &&
        !port_blocked(u))
        return true;
    url_free(u);
    return false;
}

/**
 * Append the host in the address of a name server.
 * @param url (Str)
 * @param host (Buf*)
 * @param port (int*)
 * @return (bool)
 */
bool doh_host(Str url, Buf* host, int* port) {
    Url u;
    if (!read_server(url, &u))
        return false;
    buf_puts(host, u.host);
    *port = u.port >= 0 ? u.port : 443;
    url_free(&u);
    return true;
}

/**
 * Tell whether an address can be that of a name server.
 * @param url (Str)
 * @return (bool)
 */
bool net_dns_url_ok(Str url) {
    Url u;
    if (!read_server(url, &u))
        return false;
    url_free(&u);
    return true;
}

/**
 * Look names up at a server over HTTPS from now on.
 * @param n (Net*)
 * @param url (Str) empty: the way the system does
 * @return (void)
 */
void net_set_dns(Net* n, Str url) {
    Buf b = {0};
    buf_puts(&b, url);
    n->names_hidden = url.n > 0;
    post_cmd(n, (Cmd){.type = CMD_DNS, .data = b});
}

/**
 * Take over the choice.
 * @param n (Net*)
 * @param url (Str)
 * @return (void)
 */
void doh_use(Net* n, Str url) {
    Url u;
    if (n->wire) {
        netwire_dns(n, url);
        return;
    }
    dns_expire(n);
    n->doh_on = url.n > 0;
    if (!url.n)
        return;
    struct DohServer* s = xcalloc(1, sizeof *s);
    s->known            = -1;
    s->next             = n->doh;
    n->doh              = s;
    if (!read_server(url, &u))
        return;
    Buf b = {0};
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (str_eq(url, str_c(known[i].about.url)))
            s->known = (int)i;
    s->host = str_own(u.host);
    s->port = u.port < 0 ? 443 : u.port;
    url_part_text(&u, URL_HOST, &b);
    s->authority = str_own(buf_str(&b));
    b.n          = 0;
    buf_puts(&b, u.path);
    if (u.has_query)
        buf_printf(&b, "?" STR_FMT, STR_ARG(u.query));
    s->target = str_own(buf_str(&b));
    buf_free(&b);
    url_free(&u);
}

/**
 * Tell whether a name means something in the local network only, so that nobody else can know it.
 * @param host (Str)
 * @return (bool)
 */
bool dns_local_name(Str host) {
    static const char* const ends[] = {".local", ".lan", ".home.arpa", ".internal", ".localdomain"};
    if (host.n && host.p[host.n - 1] == '.')
        host.n--;
    for (size_t i = 0; i < ARRAY_LEN(ends); i++)
        if (str_ends(host, str_c(ends[i])))
            return true;
    return str_find_ch(host, '.') < 0;
}

/**
 * Tell whether a group carries our own questions.
 * @param g (const Group*)
 * @return (bool)
 */
static bool our_own(const Group* g) { return str_starts(g->dns_key, S(DOH_PARTITION "|")); }

/**
 * Tell whether the chosen server is to be asked for the name of a group.
 * @param n (const Net*)
 * @param g (const Group*)
 * @return (bool)
 */
bool doh_wanted(const Net* n, const Group* g) {
    return n->doh_on && !g->proxy && !our_own(g) && !dns_local_name(g->host);
}

/**
 * Tell whether a name may only be asked for at the chosen server, or by the proxy.
 * @param n (Net*)
 * @param host (Str) no address
 * @return (bool)
 */
bool net_dns_hides(Net* n, Str host) {
    return (n->names_hidden && !dns_local_name(host)) || proxy_has_names(n, host);
}

/**
 * Return the addresses of a known name server that we connect to for our questions.
 * @param n (const Net*)
 * @param g (const Group*)
 * @param port (int)
 * @param out (OsAddr*) four
 * @return (size_t) 0 for all others
 */
size_t doh_server_addrs(const Net* n, const Group* g, int port, OsAddr* out) {
    size_t k = 0;
    if (!n->doh || n->doh->known < 0 || !our_own(g) || !str_eq(g->host, n->doh->host))
        return 0;
    for (size_t i = 0; i < 4 && known[n->doh->known].at[i]; i++)
        if (os_addr_parse(known[n->doh->known].at[i], &out[k]))
            out[k++].port = (u16)port;
    return k;
}

/**
 * Write a question (RFC 1035, 4), with nothing in it that differs from one to the next, and filled
 * up so that its size does not tell the name (RFC 8467).
 * @param host (Str)
 * @param type (u32)
 * @param out (Buf*)
 * @return (bool) false when it is no name
 */
bool doh_question(Str host, u32 type, Buf* out) {
    buf_put(out, "\0\0\1\0\0\1\0\0\0\0\0\1", 12);
    if (host.n && host.p[host.n - 1] == '.')
        host.n--;
    if (!host.n || host.n > 253)
        return false;
    while (host.n) {
        ptrdiff_t dot = str_find_ch(host, '.');
        size_t len    = dot < 0 ? host.n : (size_t)dot;
        if (!len || len > 63)
            return false;
        buf_putc(out, (char)len);
        buf_puts(out, str_sub(host, 0, len));
        host = str_sub(host, MIN(len + 1, host.n), host.n);
    }
    buf_put(out, (u8[]){0, (u8)(type >> 8), (u8)type, 0, 1}, 5);
    size_t end = out->n + 15, pad = (PAD_TO - end % PAD_TO) % PAD_TO;
    buf_put(out, (u8[]){0, 0, TYPE_OPT, 0x10, 0, 0, 0, 0, 0, 0, (u8)(pad + 4), 0, 12, 0, (u8)pad},
            15);
    while (pad--)
        buf_putc(out, 0);
    return true;
}

/**
 * Note the status of an answer (XferOps).
 * @param x (Xfer*)
 * @param status (int)
 * @param reason (Str)
 * @param h (Headers*)
 * @return (void)
 */
static void on_head(Xfer* x, int status, Str reason, Headers* h) {
    ((DohPart*)x->owner)->status = status;
}

/**
 * Collect an answer (XferOps).
 * @param x (Xfer*)
 * @param d (Str)
 * @return (void)
 */
static void on_data(Xfer* x, Str d) {
    DohPart* p = x->owner;
    if (p->body.n + d.n <= MAX_ANSWER)
        buf_puts(&p->body, d);
    else
        p->status = 0;
}

/**
 * Note the end of an answer; doh_timers does the rest, outside the work on this connection.
 * @param x (Xfer*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(Xfer* x, const char* err) {
    DohPart* p   = x->owner;
    p->over      = true;
    p->ok        = !err && p->status == 200;
    x->net->pump = true;
}

/**
 * Ask the chosen server for a name; dns_answered gets the result.
 * @param n (Net*)
 * @param key (Str) of the entry in the cache
 * @param host (Str)
 * @return (void)
 */
void doh_ask(Net* n, Str key, Str host) {
    static const XferOps ops  = {.headers = on_head, .data = on_data, .done = on_done};
    static const u32 types[]  = {TYPE_AAAA, TYPE_A, TYPE_HTTPS};
    const struct DohServer* s = n->doh;
    struct DohAsk* a          = xcalloc(1, sizeof *a);
    a->next                   = n->doh_asks;
    a->key                    = str_own(key);
    a->host                   = str_own(host);
    a->began                  = now_ms();
    n->doh_asks               = a;
    n->pump                   = true;
    for (size_t i = 0; i < ARRAY_LEN(types); i++) {
        DohPart* p = &a->part[i];
        p->ask     = a;
        p->type    = types[i];
        p->over    = !s->host.n || !doh_question(host, types[i], &p->query);
        if (p->over)
            continue;
        p->x = (Xfer){.ops       = &ops,
                      .owner     = p,
                      .method    = S("POST"),
                      .scheme    = S("https"),
                      .host      = s->host,
                      .port      = s->port,
                      .target    = s->target,
                      .authority = s->authority,
                      .partition = S(DOH_PARTITION),
                      .proxy     = n->doh_proxy,
                      .body      = buf_str(&p->query),
                      .priority  = 1 << 20,
                      .urgency   = 1};
        char len[16];
        snprintf(len, sizeof len, "%zu", p->query.n);
        headers_add(&p->x.h, S("Content-Length"), str_c(len));
        headers_add(&p->x.h, S("Accept"), S("application/dns-message"));
        headers_add(&p->x.h, S("Content-Type"), S("application/dns-message"));
        xfer_start(n, &p->x);
    }
}

/**
 * End the questions that go another way than a new one would; nobody hears an answer.
 * @param n (Net*)
 * @return (void)
 */
void doh_proxy_changed(Net* n) {
    for (struct DohAsk* a = n->doh_asks; a; a = a->next)
        for (size_t i = 0; i < ARRAY_LEN(a->part); i++) {
            DohPart* p = &a->part[i];
            if (p->over || p->x.waits ||
                p->x.proxy == (n->server ? n->doh_proxy : proxy_for(n, true, p->x.host, p->x.port)))
                continue;
            xfer_cancel(&p->x);
            p->over = true;
            n->pump = true;
        }
}

/**
 * Take one record of an answer (HttpsRrFn).
 * @param ud (void*) Found
 * @param d (Str)
 * @return (void)
 */
static void on_record(void* ud, Str d) {
    Found* f = ud;
    int v4   = f->type == TYPE_A;
    if (f->type == TYPE_HTTPS) {
        u32 priority;
        Str ech;
        bool h3;
        if (!https_rr_read(d, f->ask->host, 443, &priority, &ech, &h3))
            return;
        f->h3 |= h3;
        if (ech.n && (!f->ech.n || priority < f->priority)) {
            f->ech      = ech;
            f->priority = priority;
        }
        return;
    }
    if (d.n != (v4 ? 4u : 16u) || f->n[v4] == MAX_EACH)
        return;
    OsAddr* a = &f->a[v4][f->n[v4]++];
    *a        = (OsAddr){.v6 = !v4};
    memcpy(a->ip, d.p, d.n);
}

/**
 * Put together what the answers say, and hand it over.
 * @param n (Net*)
 * @param a (struct DohAsk*)
 * @return (void)
 */
static void conclude(Net* n, struct DohAsk* a) {
    Found f    = {.ask = a};
    u32 ttl    = TTL_MOST_S;
    bool heard = false, rr_heard = false;
    OsAddr all[2 * MAX_EACH];
    size_t k = 0;
    for (size_t i = 0; i < ARRAY_LEN(a->part); i++) {
        DohPart* p = &a->part[i];
        u32 code   = 0;
        f.type     = p->type;
        if (!p->ok || !dns_message(buf_str(&p->body), p->type, &code, &ttl, on_record, &f))
            continue;
        bool said = !code || code == NO_NAME;
        heard |= p->type != TYPE_HTTPS && said;
        rr_heard |= p->type == TYPE_HTTPS && said;
    }
    for (size_t i = 0; i < MAX_EACH; i++)
        for (int v = 0; v < 2; v++)
            if (i < f.n[v])
                all[k++] = f.a[v][i];
    dns_answered(n, a->key,
                 &(DnsAnswer){.a          = all,
                              .n          = k,
                              .err        = heard ? "dns: host not found"
                                                  : "dns: the encrypted name server did not answer",
                              .ttl_ms     = MAX(ttl, (u32)TTL_LEAST_S) * 1000.0,
                              .ech        = f.ech,
                              .h3         = f.h3,
                              .rr_unknown = !rr_heard});
}

/**
 * Free the questions about a name.
 * @param a (struct DohAsk*)
 * @return (void)
 */
static void ask_free(struct DohAsk* a) {
    for (size_t i = 0; i < ARRAY_LEN(a->part); i++) {
        if (a->part[i].x.net)
            xfer_free(&a->part[i].x);
        buf_free(&a->part[i].query);
        buf_free(&a->part[i].body);
    }
    str_free(&a->key);
    str_free(&a->host);
    free(a);
}

/**
 * Hand over what is known by now, and wait no longer than makes sense.
 * @param n (Net*)
 * @param now (f64)
 * @param wake (f64*)
 * @return (void)
 */
void doh_timers(Net* n, f64 now, f64* wake) {
    struct DohAsk* ready = NULL;
    for (struct DohAsk** p = &n->doh_asks; *p;) {
        struct DohAsk* a = *p;
        bool addressed   = a->part[0].over && a->part[1].over;
        if (addressed && !a->addressed)
            a->addressed = now;
        f64 until =
            MIN(a->began + ASK_LIMIT_MS, addressed ? a->addressed + KEYS_WAIT_MS : INFINITY);
        if ((addressed && a->part[2].over) || now >= until) {
            *p      = a->next;
            a->next = ready;
            ready   = a;
            continue;
        }
        *wake = MIN(*wake, until);
        p     = &a->next;
    }
    if (ready)
        *wake = now;
    while (ready) {
        struct DohAsk* a = ready;
        ready            = a->next;
        conclude(n, a);
        ask_free(a);
    }
}

/**
 * Forget the servers and the questions under way, without answers.
 * @param n (Net*)
 * @return (void)
 */
void doh_free(Net* n) {
    while (n->doh_asks) {
        struct DohAsk* a = n->doh_asks;
        n->doh_asks      = a->next;
        ask_free(a);
    }
    while (n->doh) {
        struct DohServer* s = n->doh;
        n->doh              = s->next;
        str_free(&s->host);
        str_free(&s->authority);
        str_free(&s->target);
        free(s);
    }
}
