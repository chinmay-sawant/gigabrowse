#include "ext.h"
#include "regexp.h"

enum {
    RULES_MAX = 400000,
    URL_MAX_  = 32768,
    MAGIC     = 0x32524e44,
    WORD_MIN  = 3,
    PAIRS     = 4,
    NO_PAIR   = 0xffff
};

typedef enum {
    LIST_TO,
    LIST_NOT_TO,
    LIST_FROM,
    LIST_NOT_FROM,
    LIST_TABS,
    LIST_NOT_TABS,
    LIST__N
} RuleList;

enum { ANY_CASE = 1, REGEX = 2, AT_START = 4, AT_END = 8, AT_LABEL = 16, FIRST = 32, THIRD = 64 };

enum { UNDER_TO = 1, UNDER_FROM, UNDER_WORD, UNDER_ALL };

typedef struct Rule {
    u64 rank;
    u32 id, kinds;
    u32 text, text_n;
    u32 what, what_n;
    u32 list[LIST__N], list_n[LIST__N];
    u16 pairs[PAIRS];
    u16 methods;
    u8 action, flags;
} Rule;

typedef struct Head {
    u32 magic, size;
    u64 sum;
    u32 nrules, mask;
    u32 rules, hashes, starts, entries, texts;
    u32 nregex;
} Head;

struct Rules {
    Buf mem;
    const Head* h;
    Regexp** regex;
    VEC(u32) off;
};

const char* const kind_names[] = {
#define X(id, name) name,
    EXT_KINDS(X)
#undef X
        NULL};
static const char* const methods[] = {"connect", "delete", "get", "head",  "options",
                                      "patch",   "post",   "put", "other", NULL};
static const char* const actions[] = {
    "", "redirect", "upgradeScheme", "block", "allowAllRequests", "allow", "modifyHeaders", NULL};

/**
 * Mix the hash of a name with what it is the name of.
 * @param h (u64)
 * @param under (u32)
 * @return (u32)
 */
static u32 file_under(u64 h, u32 under) {
    h = (h ^ under) * 0x9E3779B97F4A7C15ull;
    return (u32)(h >> 32);
}

/**
 * Tell whether a character is part of a word of an address.
 * @param c (char)
 * @return (bool)
 */
static bool in_word(char c) { return ch_alpha(c) || ch_digit(c) || c == '%'; }

/**
 * Hash a word.
 * @param s (Str)
 * @return (u32)
 */
static u32 word_hash(Str s) {
    u32 h = 2166136261u;
    for (size_t i = 0; i < s.n; i++)
        h = (h ^ (u8)ch_lower(s.p[i])) * 16777619u;
    return h;
}

/**
 * Return the checksum of a block.
 * @param s (Str) what comes after the checksum
 * @return (u64)
 */
static u64 checksum(Str s) {
    u64 h    = s.n, v;
    size_t i = 0;
    for (; i + 8 <= s.n; i += 8) {
        memcpy(&v, s.p + i, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < s.n; i++)
        h = (h ^ (u8)s.p[i]) * 1099511628211ull;
    return h;
}

/**
 * Number a pair of characters, below 1024.
 * @param p (const char*)
 * @return (u16)
 */
static u16 pair_of(const char* p) {
    return (u16)(((u32)ch_lower((u8)p[0]) * 37 + (u32)ch_lower((u8)p[1]) * 641) & 1023);
}

typedef struct Entry {
    u32 key, rule;
} Entry;

typedef struct Compiler {
    VEC(Rule) rules;
    VEC(u64) hashes;
    VEC(Entry) entries;
    Buf texts;
    u32 used[4096];
    u32 nregex;
    const char* wrong;
} Compiler;

/**
 * Compare two hashes, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_hash(const void* a, const void* b) {
    const u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y;
}

/**
 * Add a list of domains or tabs to a rule.
 * @param c (Compiler*)
 * @param r (Rule*)
 * @param which (RuleList)
 * @param list (const Json*) may be NULL
 * @return (void)
 */
static void add_list(Compiler* c, Rule* r, RuleList which, const Json* list) {
    char low[256];
    if (!list)
        return;
    r->list[which] = (u32)c->hashes.n;
    for (const Json* x = list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next) {
        if (x->type == JSON_NUMBER) {
            vec_push(&c->hashes, (u64)(i64)x->number);
            continue;
        }
        if (x->type != JSON_STRING || !x->text.n || x->text.n > sizeof low)
            c->wrong = "has a domain that is none";
        else {
            for (size_t i = 0; i < x->text.n; i++)
                low[i] = (char)ch_lower(x->text.p[i]);
            vec_push(&c->hashes, str_hash(str_n(low, x->text.n)));
        }
    }
    r->list_n[which] = (u32)c->hashes.n - r->list[which];
    if (r->list_n[which])
        qsort(c->hashes.p + r->list[which], r->list_n[which], sizeof(u64), by_hash);
    else if (which == LIST_TO || which == LIST_FROM || which == LIST_TABS)
        c->wrong = "has an empty list";
}

/**
 * Return the bits of a list of names.
 * @param list (const Json*)
 * @param names (const char* const*) ends with NULL
 * @param wrong (const char**) set when a name is unknown
 * @return (u32)
 */
static u32 bits_of(const Json* list, const char* const* names, const char** wrong) {
    u32 bits = 0;
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next) {
        int i = 0;
        while (names[i] && !str_eq(str_c(names[i]), x->text))
            i++;
        if (names[i])
            bits |= 1u << i;
        else
            *wrong = "has a name that is not known in a list";
    }
    return bits;
}

/**
 * Return the bits that a condition asks for, given lists of what to have and what not to have.
 * @param cond (const Json*)
 * @param in (const char*)
 * @param out (const char*)
 * @param names (const char* const*)
 * @param dflt (u32) with neither list
 * @param wrong (const char**)
 * @return (u32)
 */
static u32 bits_wanted(const Json* cond, const char* in, const char* out, const char* const* names,
                       u32 dflt, const char** wrong) {
    const Json *yes = json_get(cond, in), *no = json_get(cond, out);
    if (yes) {
        const u32 bits = bits_of(yes, names, wrong);
        if (!bits)
            *wrong = "has an empty list";
        return bits;
    }
    return no ? ~bits_of(no, names, wrong) : dflt;
}

/**
 * Keep a text.
 * @param c (Compiler*)
 * @param s (Str)
 * @param small (bool) in small letters
 * @return (u32) where it is
 */
static u32 add_text(Compiler* c, Str s, bool small) {
    const u32 at = (u32)c->texts.n;
    buf_puts(&c->texts, s);
    for (size_t i = at; small && i < c->texts.n; i++)
        c->texts.p[i] = (char)ch_lower(c->texts.p[i]);
    return at;
}

/**
 * Read the pattern of a rule.
 * @param c (Compiler*)
 * @param r (Rule*)
 * @param cond (const Json*)
 * @return (void)
 */
static void add_pattern(Compiler* c, Rule* r, const Json* cond) {
    Str regex = json_text(cond, "regexFilter"), s = json_text(cond, "urlFilter");
    if (!json_true(cond, "isUrlFilterCaseSensitive"))
        r->flags |= ANY_CASE;
    if (regex.n) {
        r->flags |= REGEX;
        c->nregex++;
        s = regex;
        if (!rules_regex_ok(regex, r->flags & ANY_CASE))
            c->wrong = "has a regular expression that is wrong or too large";
    } else {
        if (str_starts(s, S("||"))) {
            r->flags |= AT_LABEL;
            s = str_sub(s, 2, s.n);
        } else if (str_starts(s, S("|"))) {
            r->flags |= AT_START;
            s = str_sub(s, 1, s.n);
        }
        if (str_ends(s, S("|"))) {
            r->flags |= AT_END;
            s = str_sub(s, 0, s.n - 1);
        }
    }
    r->text   = add_text(c, s, r->flags & ANY_CASE && !regex.n);
    r->text_n = (u32)s.n;
    size_t n  = 0;
    for (size_t i = 0; i + 1 < s.n && !regex.n; i++)
        if (!strchr("*^", s.p[i]) && !strchr("*^", s.p[i + 1])) {
            if (n < PAIRS || i % 3 == 0)
                r->pairs[n % PAIRS] = pair_of(s.p + i);
            n++;
        }
    for (; n < PAIRS; n++)
        r->pairs[n] = NO_PAIR;
}

/**
 * File a rule.
 * @param c (Compiler*)
 * @param key (u32)
 * @param rule (u32)
 * @return (void)
 */
static void file_rule(Compiler* c, u32 key, u32 rule) {
    c->used[key % ARRAY_LEN(c->used)]++;
    vec_push(&c->entries, (Entry){key, rule});
}

/**
 * File a rule under the least used word that every address it fits must have, if there is one.
 * @param c (Compiler*)
 * @param r (const Rule*)
 * @param rule (u32)
 * @return (bool)
 */
static bool file_word(Compiler* c, const Rule* r, u32 rule) {
    Str s    = str_n(c->texts.p + r->text, r->text_n);
    u32 best = 0, key, fewest = UINT32_MAX;
    for (size_t a = 0; a < s.n; a++) {
        size_t b = a;
        while (b < s.n && in_word(s.p[b]))
            b++;
        const bool left  = a ? s.p[a - 1] != '*' : r->flags & (AT_START | AT_LABEL);
        const bool right = b < s.n ? s.p[b] != '*' : r->flags & AT_END;
        if (b - a >= WORD_MIN && left && right) {
            key           = file_under(word_hash(str_sub(s, a, b)), UNDER_WORD);
            const u32 use = c->used[key % ARRAY_LEN(c->used)];
            if (use < fewest) {
                fewest = use;
                best   = key;
            }
        }
        a = b;
    }
    if (fewest != UINT32_MAX)
        file_rule(c, best, rule);
    return fewest != UINT32_MAX;
}

/**
 * File a rule under what a request must have.
 * @param c (Compiler*)
 * @param r (const Rule*)
 * @param rule (u32) its index
 * @return (void)
 */
static void add_entries(Compiler* c, const Rule* r, u32 rule) {
    if (r->list_n[LIST_TO]) {
        for (u32 i = 0; i < r->list_n[LIST_TO]; i++)
            file_rule(c, file_under(c->hashes.p[r->list[LIST_TO] + i], UNDER_TO), rule);
        return;
    }
    Str s    = str_n(c->texts.p + r->text, r->flags & REGEX ? 0 : r->text_n);
    size_t n = 0;
    while (n < s.n && (ch_alpha(s.p[n]) || ch_digit(s.p[n]) || s.p[n] == '.' || s.p[n] == '-'))
        n++;
    if (r->flags & AT_LABEL && r->flags & ANY_CASE && n &&
        (n < s.n ? s.p[n] == '^' || s.p[n] == '/' || s.p[n] == ':' : r->flags & AT_END))
        file_rule(c, file_under(str_hash(str_sub(s, 0, n)), UNDER_TO), rule);
    else if (s.n && file_word(c, r, rule))
        return;
    else if (r->list_n[LIST_FROM])
        for (u32 i = 0; i < r->list_n[LIST_FROM]; i++)
            file_rule(c, file_under(c->hashes.p[r->list[LIST_FROM] + i], UNDER_FROM), rule);
    else
        file_rule(c, file_under(0, UNDER_ALL), rule);
}

/**
 * Compile a rule.
 * @param c (Compiler*) wrong is set when it is no rule
 * @param j (const Json*)
 * @return (void)
 */
static void add_rule(Compiler* c, const Json* j) {
    const Json *cond = json_get(j, "condition"), *act = json_get(j, "action");
    const f64 id = json_num(j, "id", 0), priority = json_num(j, "priority", 1);
    Str type = json_text(act, "type"), domains = json_text(cond, "domainType");
    Rule r = {.id = id >= 1 && id < 4294967295.0 ? (u32)id : 0};
    while (actions[r.action] && (!r.action || !str_eq(str_c(actions[r.action]), type)))
        r.action++;
    if (!r.id || priority < 1 || priority > 2147483647.0 || !cond || cond->type != JSON_OBJECT)
        c->wrong = "has no good id, priority or condition";
    else if (!actions[r.action])
        c->wrong = "has an action that is not known";
    else if (json_get(cond, "responseHeaders") || json_get(cond, "excludedResponseHeaders"))
        c->wrong = "asks for headers of the answer, which this browser does not do";
    if (c->wrong)
        return;
    r.rank  = (u64)priority << 3 | r.action;
    r.kinds = bits_wanted(cond, "resourceTypes", "excludedResourceTypes", kind_names,
                          r.action == ACT_ALLOW_ALL ? 0 : ~(1u << KIND_MAIN), &c->wrong);
    r.methods =
        (u16)bits_wanted(cond, "requestMethods", "excludedRequestMethods", methods, ~0u, &c->wrong);
    r.flags              = str_eq(domains, S("thirdParty"))   ? THIRD
                           : str_eq(domains, S("firstParty")) ? FIRST
                                                              : 0;
    const Json* old      = json_get(cond, "domains");
    const Json* from     = json_get(cond, "initiatorDomains");
    const Json* no_old   = json_get(cond, "excludedDomains");
    const Json* not_from = json_get(cond, "excludedInitiatorDomains");
    add_list(c, &r, LIST_TO, json_get(cond, "requestDomains"));
    add_list(c, &r, LIST_NOT_TO, json_get(cond, "excludedRequestDomains"));
    add_list(c, &r, LIST_FROM, from ? from : old);
    add_list(c, &r, LIST_NOT_FROM, not_from ? not_from : no_old);
    add_list(c, &r, LIST_TABS, json_get(cond, "tabIds"));
    add_list(c, &r, LIST_NOT_TABS, json_get(cond, "excludedTabIds"));
    add_pattern(c, &r, cond);
    if (r.action != ACT_BLOCK && r.action != ACT_ALLOW && r.action != ACT_ALLOW_ALL) {
        r.what   = add_text(c, act->raw, false);
        r.what_n = (u32)act->raw.n;
    }
    if (c->wrong)
        return;
    add_entries(c, &r, (u32)c->rules.n);
    vec_push(&c->rules, r);
}

/**
 * Append a part of the block at an offset that suits any type.
 * @param out (Buf*)
 * @param p (const void*)
 * @param n (size_t)
 * @return (u32) where it is
 */
static u32 put_part(Buf* out, const void* p, size_t n) {
    while (out->n % 8)
        buf_putc(out, 0);
    const u32 at = (u32)out->n;
    if (n)
        buf_put(out, p, n);
    return at;
}

/**
 * Put the compiled rules into one block.
 * @param c (const Compiler*)
 * @param out (Buf*)
 * @return (void)
 */
static void link_rules(const Compiler* c, Buf* out) {
    Head h = {.magic = MAGIC, .nrules = (u32)c->rules.n, .nregex = c->nregex};
    u32 n  = 16;
    while (n < c->entries.n)
        n *= 2;
    h.mask       = n - 1;
    u32* starts  = xcalloc(n + 1, sizeof *starts);
    u32* next    = xcalloc(n + 1, sizeof *next);
    u32* entries = xcalloc(c->entries.n + 1, sizeof *entries);
    for (size_t i = 0; i < c->entries.n; i++)
        starts[(c->entries.p[i].key & h.mask) + 1]++;
    for (u32 i = 0; i < n; i++)
        starts[i + 1] += starts[i];
    memcpy(next, starts, (n + 1) * sizeof *next);
    for (size_t i = 0; i < c->entries.n; i++)
        entries[next[c->entries.p[i].key & h.mask]++] = c->entries.p[i].rule;
    buf_put(out, &h, sizeof h);
    h.rules   = put_part(out, c->rules.p, c->rules.n * sizeof *c->rules.p);
    h.hashes  = put_part(out, c->hashes.p, c->hashes.n * sizeof *c->hashes.p);
    h.starts  = put_part(out, starts, (n + 1) * sizeof *starts);
    h.entries = put_part(out, entries, c->entries.n * sizeof *entries);
    h.texts   = put_part(out, c->texts.p, c->texts.n);
    h.size    = (u32)out->n;
    memcpy(out->p, &h, sizeof h);
    h.sum = checksum(str_sub(buf_str(out), 16, out->n));
    memcpy(out->p, &h, sizeof h);
    free(starts);
    free(next);
    free(entries);
}

/**
 * Compile a list of rules.
 * @param json (Str)
 * @param strict (bool) a wrong rule spoils the whole list; otherwise it is left out
 * @param why (Buf*) gets what is wrong, for the developer
 * @return (Rules*) or NULL
 */
Rules* rules_compile(Str json, bool strict, Buf* why) {
    Arena a          = {0};
    Compiler* c      = xcalloc(1, sizeof *c);
    Buf out          = {0};
    const Json* list = json_parse(&a, json);
    if (!list || list->type != JSON_ARRAY)
        buf_puts(why, S("The rules are no list."));
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL;
         x && c->rules.n < RULES_MAX && !(strict && why->n); x = x->next) {
        c->wrong = NULL;
        add_rule(c, x);
        if (c->wrong && (strict || why->n < 4096))
            buf_printf(why, "Rule with id %.0f %s.", json_num(x, "id", 0), c->wrong);
    }
    const bool good = list && list->type == JSON_ARRAY && !(strict && why->n);
    if (good)
        link_rules(c, &out);
    vec_free(&c->rules);
    vec_free(&c->hashes);
    vec_free(&c->entries);
    buf_free(&c->texts);
    free(c);
    arena_free(&a);
    return good ? rules_load(&out) : NULL;
}

/**
 * Make rules from a block that rules_bytes returned at some time.
 * @param bytes (Buf*) taken over, whatever comes back
 * @return (Rules*) NULL when it is damaged or of another version
 */
Rules* rules_load(Buf* bytes) {
    Head h;
    if (bytes->n >= sizeof h)
        memcpy(&h, bytes->p, sizeof h);
    if (bytes->n < sizeof h || h.magic != MAGIC || h.size != bytes->n ||
        h.sum != checksum(str_sub(buf_str(bytes), 16, bytes->n))) {
        buf_free(bytes);
        return NULL;
    }
    Rules* r = xcalloc(1, sizeof *r);
    r->mem   = *bytes;
    *bytes   = (Buf){0};
    r->h     = (const Head*)(const void*)r->mem.p;
    r->regex = h.nregex ? xcalloc(h.nrules, sizeof *r->regex) : NULL;
    return r;
}

/**
 * Return the block of compiled rules.
 * @param r (const Rules*)
 * @return (Str)
 */
Str rules_bytes(const Rules* r) { return buf_str(&r->mem); }

/**
 * Free rules; NULL is allowed.
 * @param r (Rules*)
 * @return (void)
 */
void rules_free(Rules* r) {
    if (!r)
        return;
    for (u32 i = 0; r->regex && i < r->h->nrules; i++)
        re_free(r->regex[i]);
    free(r->regex);
    vec_free(&r->off);
    buf_free(&r->mem);
    free(r);
}

/**
 * Return how many rules there are.
 * @param r (const Rules*)
 * @return (int)
 */
int rules_count(const Rules* r) { return (int)r->h->nrules; }

/**
 * Switch off the rules with some identifiers, and all others on.
 * @param r (Rules*)
 * @param ids (const u32*)
 * @param n (size_t)
 * @return (void)
 */
void rules_disable(Rules* r, const u32* ids, size_t n) {
    r->off.n = 0;
    for (size_t i = 0; i < n; i++)
        vec_push(&r->off, ids[i]);
}

/**
 * Compile a regular expression of a rule.
 * @param s (Str)
 * @param any_case (bool)
 * @return (Regexp*) or NULL
 */
static Regexp* regex_new(Str s, bool any_case) {
    const char* err;
    if (!s.n || s.n > 4096)
        return NULL;
    u16* u     = xcalloc(s.n + 1, sizeof *u);
    Regexp* re = re_compile(u, utf8_to_utf16(s, u), any_case ? RE_ICASE : 0, &err);
    free(u);
    return re;
}

/**
 * Tell whether a rule can have a regular expression.
 * @param regex (Str)
 * @param any_case (bool)
 * @return (bool)
 */
bool rules_regex_ok(Str regex, bool any_case) {
    Regexp* re = regex_new(regex, any_case);
    re_free(re);
    return re != NULL;
}

/**
 * Stop a regular expression that takes too long.
 * @param ud (void*) when, as f64*
 * @return (bool)
 */
static bool too_long(void* ud) { return now_ms() > *(f64*)ud; }

/**
 * Collect the hashes of a host and of the domains above it.
 * @param host (Str) in small letters, as addresses have it
 * @param q (RuleAsk*)
 * @param from (bool) the host that asks
 * @return (void)
 */
static void host_hashes(Str host, RuleAsk* q, bool from) {
    for (int k = 0; host.n && k < 32; k++) {
        const u64 h = str_hash(host);
        if (from)
            vec_push(&q->from, h);
        else
            vec_push(&q->to, h);
        ptrdiff_t dot = str_find_ch(host, '.');
        host          = dot < 0 ? S("") : str_sub(host, (size_t)dot + 1, host.n);
    }
}

/**
 * Prepare the questions about a request.
 * @param q (RuleAsk*) overwritten; to be freed with ask_free
 * @param u (const Url*)
 * @param from_host (Str) of the page that asks, or empty
 * @param kind (u32) bit of an ExtKind
 * @param method (Str)
 * @param third (bool) another site asks
 * @param tab (int) or -1
 * @return (void)
 */
void ask_start(RuleAsk* q, const Url* u, Str from_host, u32 kind, Str method, bool third, int tab) {
    *q = (RuleAsk){.kind = kind, .third = third, .by_page = from_host.n > 0, .tab = tab};
    Str s =
        u->has_fragment ? str_sub(u->href, 0, (size_t)(u->fragment.p - u->href.p) - 1) : u->href;
    s     = str_sub(s, 0, URL_MAX_);
    int m = 0;
    while (methods[m] && !str_ieq(str_c(methods[m]), method))
        m++;
    q->method = 1u << (methods[m] ? m : m - 1);
    buf_puts(&q->url, s);
    buf_puts(&q->lower, s);
    for (size_t i = 0; i < s.n; i++)
        q->lower.p[i] = (char)ch_lower(s.p[i]);
    if (u->host.n && u->host.p >= u->href.p) {
        q->host     = MIN((size_t)(u->host.p - u->href.p), s.n);
        q->host_end = MIN(q->host + u->host.n, s.n);
    }
    for (size_t i = 0; i + 1 < s.n; i++) {
        const u16 pair = pair_of(s.p + i);
        q->pairs[pair / 64] |= 1ull << pair % 64;
    }
    host_hashes(str_sub(s, q->host, q->host_end), q, false);
    host_hashes(from_host, q, true);
    for (size_t a = 0; a < s.n; a++) {
        size_t b = a;
        while (b < s.n && in_word(s.p[b]))
            b++;
        if (b - a >= WORD_MIN && q->words.n < 4096)
            vec_push(&q->words, word_hash(str_sub(s, a, b)));
        a = b;
    }
}

/**
 * Free what a question holds.
 * @param q (RuleAsk*)
 * @return (void)
 */
void ask_free(RuleAsk* q) {
    buf_free(&q->url);
    buf_free(&q->lower);
    vec_free(&q->words);
    vec_free(&q->to);
    vec_free(&q->from);
}

/**
 * Tell whether a sorted list of hashes has one of some others.
 * @param r (const Rules*)
 * @param rule (const Rule*)
 * @param which (RuleList)
 * @param want (const u64*)
 * @param n (size_t)
 * @return (bool)
 */
static bool list_has(const Rules* r, const Rule* rule, RuleList which, const u64* want, size_t n) {
    const u64* p = (const u64*)(const void*)(r->mem.p + r->h->hashes) + rule->list[which];
    for (size_t i = 0; i < n && rule->list_n[which]; i++) {
        size_t lo = 0, hi = rule->list_n[which];
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (p[mid] < want[i])
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo < rule->list_n[which] && p[lo] == want[i])
            return true;
    }
    return false;
}

/**
 * Tell whether an address fits a pattern from a place on.
 * @param p (Str) with * and ^
 * @param s (Str)
 * @param k (size_t) where to begin
 * @param floating (bool) or anywhere after it
 * @param end (bool) the pattern has to reach the end
 * @return (bool)
 */
static bool fits_at(Str p, Str s, size_t k, bool floating, bool end) {
    size_t i = 0, star = floating ? 0 : SIZE_MAX, mark = k;
    for (;;) {
        while (i < p.n && p.p[i] == '*') {
            star = ++i;
            mark = k;
        }
        if (i == p.n && (!end || k == s.n || star == p.n))
            return true;
        if (k < s.n && i < p.n &&
            (p.p[i] == s.p[k] || (p.p[i] == '^' && !ch_alpha(s.p[k]) && !ch_digit(s.p[k]) &&
                                  s.p[k] >= 0 && !strchr("_-.%", s.p[k])))) {
            i++;
            k++;
        } else if (k == s.n) {
            while (i < p.n && (p.p[i] == '^' || p.p[i] == '*'))
                i++;
            return i == p.n && p.n;
        } else if (star != SIZE_MAX) {
            i = star;
            k = ++mark;
        } else
            return false;
    }
}

/**
 * Tell whether the address of a request fits the pattern of a rule.
 * @param r (Rules*)
 * @param i (u32) index of the rule
 * @param rule (const Rule*)
 * @param q (const RuleAsk*)
 * @return (bool)
 */
static bool pattern_ok(Rules* r, u32 i, const Rule* rule, const RuleAsk* q) {
    Str p = str_n(r->mem.p + r->h->texts + rule->text, rule->text_n);
    Str s = buf_str(rule->flags & ANY_CASE ? &q->lower : &q->url);
    if (!p.n)
        return true;
    if (rule->flags & REGEX) {
        if (!r->regex[i])
            r->regex[i] = regex_new(p, rule->flags & ANY_CASE);
        if (!r->regex[i])
            return false;
        VEC(i32) caps = {0};
        f64 until     = now_ms() + 20;
        vec_reserve(&caps, 2 * (size_t)re_ngroups(r->regex[i]));
        const int got = re_exec(r->regex[i], q->url.p, 1, q->url.n, 0, caps.p, too_long, &until);
        vec_free(&caps);
        return got == 1;
    }
    const bool end = rule->flags & AT_END;
    if (!(rule->flags & AT_LABEL))
        return fits_at(p, s, 0, !(rule->flags & AT_START), end);
    for (size_t k = q->host; k < q->host_end; k++)
        if ((k == q->host || s.p[k - 1] == '.') && fits_at(p, s, k, false, end))
            return true;
    return false;
}

/**
 * Tell whether a rule is about a request.
 * @param r (Rules*)
 * @param i (u32) index of the rule
 * @param rule (const Rule*)
 * @param q (const RuleAsk*)
 * @return (bool)
 */
static bool rule_fits(Rules* r, u32 i, const Rule* rule, const RuleAsk* q) {
    const u64 tab = (u64)(i64)q->tab;
    for (int k = 0; k < PAIRS && rule->pairs[k] != NO_PAIR; k++)
        if (!(q->pairs[rule->pairs[k] / 64] >> rule->pairs[k] % 64 & 1))
            return false;
    if (!(rule->kinds & q->kind) || !(rule->methods & q->method) ||
        rule->flags & (q->third ? FIRST : THIRD))
        return false;
    if (rule->list_n[LIST_TO] && !list_has(r, rule, LIST_TO, q->to.p, q->to.n))
        return false;
    if (rule->list_n[LIST_FROM] && !list_has(r, rule, LIST_FROM, q->from.p, q->from.n))
        return false;
    if (rule->list_n[LIST_TABS] && !list_has(r, rule, LIST_TABS, &tab, 1))
        return false;
    if (list_has(r, rule, LIST_NOT_TO, q->to.p, q->to.n) ||
        list_has(r, rule, LIST_NOT_FROM, q->from.p, q->from.n) ||
        list_has(r, rule, LIST_NOT_TABS, &tab, 1) || !pattern_ok(r, i, rule, q))
        return false;
    for (size_t k = 0; k < r->off.n; k++)
        if (r->off.p[k] == rule->id)
            return false;
    return true;
}

/**
 * Look at the rules that are filed under a key.
 * @param r (Rules*)
 * @param key (u32)
 * @param q (const RuleAsk*)
 * @param out (RuleHits*)
 * @return (void)
 */
static void ask_key(Rules* r, u32 key, const RuleAsk* q, RuleHits* out) {
    const u32* starts  = (const u32*)(const void*)(r->mem.p + r->h->starts);
    const u32* entries = (const u32*)(const void*)(r->mem.p + r->h->entries);
    const Rule* rules  = (const Rule*)(const void*)(r->mem.p + r->h->rules);
    const char* texts  = r->mem.p + r->h->texts;
    for (u32 e = starts[key & r->h->mask]; e < starts[(key & r->h->mask) + 1]; e++) {
        const Rule* rule = &rules[entries[e]];
        if ((rule->action != ACT_HEADERS && rule->rank <= out->best.rank) ||
            !rule_fits(r, entries[e], rule, q))
            continue;
        const RuleHit hit = {.action = rule->action,
                             .id     = rule->id,
                             .rank   = rule->rank,
                             .what   = str_n(texts + rule->what, rule->what_n),
                             .regex  = rule->flags & REGEX ? str_n(texts + rule->text, rule->text_n)
                                                           : (Str){0}};
        if (rule->action != ACT_HEADERS) {
            out->best = hit;
            continue;
        }
        size_t k = 0;
        while (k < out->headers.n && out->headers.p[k].what.p != hit.what.p)
            k++;
        if (k == out->headers.n && k < 256)
            vec_push(&out->headers, hit);
    }
}

/**
 * Ask what the rules say about a request.
 * @param r (Rules*)
 * @param q (const RuleAsk*)
 * @param out (RuleHits*) what other rules said, or empty; the best stays
 * @return (void)
 */
void rules_ask(Rules* r, const RuleAsk* q, RuleHits* out) {
    for (size_t i = 0; i < q->to.n; i++)
        ask_key(r, file_under(q->to.p[i], UNDER_TO), q, out);
    for (size_t i = 0; i < q->from.n; i++)
        ask_key(r, file_under(q->from.p[i], UNDER_FROM), q, out);
    for (size_t i = 0; i < q->words.n; i++)
        ask_key(r, file_under(q->words.p[i], UNDER_WORD), q, out);
    ask_key(r, file_under(0, UNDER_ALL), q, out);
}

/**
 * Append a value for a query, with what has a meaning there written as %XX.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void query_escape(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        if (ch_alpha(s.p[i]) || ch_digit(s.p[i]) || (s.p[i] > 0 && strchr("-_.!~*'()", s.p[i])))
            buf_putc(out, s.p[i]);
        else
            buf_printf(out, "%%%02X", (unsigned)(u8)s.p[i]);
}

/**
 * Change the parameters of a query.
 * @param t (const Json*) queryTransform
 * @param query (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void query_change(const Json* t, Str query, Buf* out) {
    const Json *drop = json_get(t, "removeParams"), *put = json_get(t, "addOrReplaceParams");
    u64 done = 0;
    for (size_t a = 0; a < query.n;) {
        size_t b = a, i = 0;
        while (b < query.n && query.p[b] != '&')
            b++;
        Str part      = str_sub(query, a, b);
        ptrdiff_t eq  = str_find_ch(part, '=');
        Str key       = eq < 0 ? part : str_sub(part, 0, (size_t)eq);
        a             = b + 1;
        const Json* x = drop && drop->type == JSON_ARRAY ? drop->child : NULL;
        while (x && !str_eq(x->text, key))
            x = x->next;
        if (x)
            continue;
        x = put && put->type == JSON_ARRAY ? put->child : NULL;
        for (; x && !str_eq(json_text(x, "key"), key); x = x->next)
            i++;
        buf_puts(out, out->n ? S("&") : S(""));
        buf_puts(out, x ? key : part);
        if (x) {
            buf_putc(out, '=');
            query_escape(json_text(x, "value"), out);
            done |= i < 64 ? 1ull << i : 0;
        }
    }
    size_t i = 0;
    for (const Json* x = put && put->type == JSON_ARRAY ? put->child : NULL; x && i < 64;
         x             = x->next, i++) {
        if (done >> i & 1 || json_true(x, "replaceOnly"))
            continue;
        buf_puts(out, out->n ? S("&") : S(""));
        query_escape(json_text(x, "key"), out);
        buf_putc(out, '=');
        query_escape(json_text(x, "value"), out);
    }
}

/**
 * Write an address with parts of it changed.
 * @param t (const Json*) a transform
 * @param u (const Url*)
 * @param to (Buf*)
 * @return (void)
 */
static void url_change(const Json* t, const Url* u, Buf* to) {
    const Json *scheme = json_get(t, "scheme"), *host = json_get(t, "host");
    const Json *port = json_get(t, "port"), *path = json_get(t, "path");
    const Json *query = json_get(t, "query"), *params = json_get(t, "queryTransform");
    const Json* fragment = json_get(t, "fragment");
    buf_puts(to, scheme ? scheme->text : u->scheme);
    buf_puts(to, S("://"));
    buf_puts(to, host ? host->text : u->host);
    if (port ? port->text.n > 0 : u->port >= 0) {
        buf_putc(to, ':');
        if (port)
            buf_puts(to, port->text);
        else
            buf_printf(to, "%d", u->port);
    }
    buf_puts(to, path && !str_starts(path->text, S("/")) ? S("/") : S(""));
    buf_puts(to, path ? path->text : u->path);
    if (query)
        buf_puts(to, query->text);
    else if (params) {
        Buf q = {0};
        query_change(params, u->query, &q);
        buf_puts(to, q.n ? S("?") : S(""));
        buf_puts(to, buf_str(&q));
        buf_free(&q);
    } else if (u->has_query) {
        buf_putc(to, '?');
        buf_puts(to, u->query);
    }
    if (fragment)
        buf_puts(to, fragment->text);
    else if (u->has_fragment) {
        buf_putc(to, '#');
        buf_puts(to, u->fragment);
    }
}

/**
 * Write an address with what a regular expression fits replaced; \0 to \9 stand for its groups.
 * @param h (const RuleHit*)
 * @param by (Str)
 * @param s (Str)
 * @param to (Buf*)
 * @return (void)
 */
static void regex_change(const RuleHit* h, Str by, Str s, Buf* to) {
    Regexp* re  = regex_new(h->regex, true);
    f64 until   = now_ms() + 20;
    const int n = re ? re_ngroups(re) : 0;
    i32* caps   = xcalloc(2 * (size_t)n + 2, sizeof *caps);
    if (re && re_exec(re, s.p, 1, s.n, 0, caps, too_long, &until) == 1) {
        buf_puts(to, str_sub(s, 0, (size_t)caps[0]));
        for (size_t i = 0; i < by.n; i++) {
            const int g =
                by.p[i] == '\\' && i + 1 < by.n && ch_digit(by.p[i + 1]) ? by.p[++i] - '0' : -1;
            if (g < 0)
                buf_putc(to, by.p[i]);
            else if (g < n && caps[2 * g] >= 0)
                buf_puts(to, str_sub(s, (size_t)caps[2 * g], (size_t)caps[2 * g + 1]));
        }
        buf_puts(to, str_sub(s, (size_t)caps[1], s.n));
    }
    free(caps);
    re_free(re);
}

/**
 * Write where a rule sends a request.
 * @param h (const RuleHit*)
 * @param u (const Url*) of the request
 * @param files (Str) what the path of a file of the extension is relative to, without a slash
 * @param to (Buf*)
 * @return (bool) false when it stays where it is
 */
bool rules_redirect(const RuleHit* h, const Url* u, Str files, Buf* to) {
    Arena a            = {0};
    const Json* r      = json_get(json_parse(&a, h->what), "redirect");
    const Json* change = json_get(r, "transform");
    Str path = json_text(r, "extensionPath"), by = json_text(r, "regexSubstitution");
    to->n = 0;
    if (h->action == ACT_UPGRADE) {
        if (str_eq(u->scheme, S("http"))) {
            buf_puts(to, S("https"));
            buf_puts(to, str_sub(u->href, 4, u->href.n));
        }
    } else if (path.n) {
        buf_puts(to, files);
        buf_puts(to, path.p[0] == '/' ? S("") : S("/"));
        buf_puts(to, path);
    } else if (change)
        url_change(change, u, to);
    else if (by.n)
        regex_change(h, by, u->href, to);
    else
        buf_puts(to, json_text(r, "url"));
    arena_free(&a);
    Url next;
    const bool good  = to->n && url_parse(buf_str(to), NULL, &next);
    const bool other = good && !str_eq(next.href, u->href);
    if (good)
        url_free(&next);
    return other;
}
