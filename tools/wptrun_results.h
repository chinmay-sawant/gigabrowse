#ifndef WPTRUN_RESULTS_H
#define WPTRUN_RESULTS_H
#include "wptmanifest.h"
#include <stdio.h>

typedef struct Fail {
    Str name, msg;
    const char* status;
} Fail;

typedef struct Res {
    const char *url, *kind, *status;
    Str msg;
    int pass, total, ms;
    bool blank, slow_end;
    VEC(Fail) fails;
    u64* pc;
    int npc, sig;
    bool teardown;
    const WptTest* t;
} Res;

typedef VEC(Res) ResVec;

typedef struct Opt {
    const char *root, *json, *baseline, *images;
    VEC(const char*) prefixes, filters, skips;
    int jobs, mem_mb, sample, top, max, by, shard, shards;
    f64 mult, secs;
    bool kinds[WPT_NKINDS], list, verbose, fails, quiet, shots_all;
} Opt;

static Opt opt = {
    .root = "third_party/wpt", .jobs = 4, .mem_mb = 1500, .top = 25, .mult = 1, .shards = 1};
static Arena A;

/**
 * Write a JSON string of at most max bytes, cut at a character.
 * @param b (Buf*)
 * @param s (Str)
 * @param max (size_t)
 * @return (void)
 */
static void json_str(Buf* b, Str s, size_t max) {
    buf_putc(b, '"');
    const char *p = s.p, *end = s.p + s.n;
    if (s.n > max) {
        end = s.p + max;
        while (end > p && ((u8)*end & 0xC0) == 0x80)
            end--;
    }
    while (p < end) {
        u32 c = utf8_next(&p, end);
        if (c == '"' || c == '\\')
            buf_printf(b, "\\%c", (char)c);
        else if (c < 32 || c == 127 || (c >= 0xD800 && c < 0xE000))
            buf_printf(b, "\\u%04x", c);
        else
            buf_put_cp(b, c);
    }
    buf_putc(b, '"');
}

/**
 * Decode the next string literal of a line and move behind it. false: there is none.
 * @param p (const char**)
 * @param end (const char*)
 * @param out (Str*)
 * @return (bool)
 */
static bool json_next(const char** p, const char* end, Str* out) {
    const char* c = *p;
    while (c < end && *c != '"')
        c++;
    if (c >= end)
        return false;
    Buf b = {0};
    for (c++; c < end && *c != '"'; c++) {
        if (*c != '\\' || c + 1 >= end) {
            buf_putc(&b, *c);
            continue;
        }
        c++;
        if (*c == 'u' && c + 4 < end) {
            u32 v = 0;
            for (int i = 1; i <= 4; i++)
                v = v * 16 + (u32)MAX(ch_hex(c[i]), 0);
            buf_put_cp(&b, v);
            c += 4;
        } else
            buf_putc(&b, *c == 'n' ? '\n' : *c == 't' ? '\t' : *c);
    }
    *p   = c + 1;
    *out = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return true;
}

static const char* const statuses[] = {
    "OK",    "PASS", "FAIL", "ERROR", "TIMEOUT", "CRASH", "OOM", "HANG", "PRECONDITION_FAILED",
    "NOTRUN"};

/**
 * Return the static name of a status, or an empty string.
 * @param s (Str)
 * @return (const char*)
 */
static const char* status_of(Str s) {
    for (size_t i = 0; i < ARRAY_LEN(statuses); i++)
        if (str_eq(s, str_c(statuses[i])))
            return statuses[i];
    return "ERROR";
}

/**
 * Return true if the test and all its subtests passed.
 * @param r (const Res*)
 * @return (bool)
 */
static bool res_good(const Res* r) {
    return !strcmp(r->status, "PASS") ||
           (!strcmp(r->status, "OK") && r->total && r->pass == r->total);
}

/**
 * Return true if the test's process crashed.
 * @param r (const Res*)
 * @return (bool)
 */
static bool res_crashed(const Res* r) { return !strcmp(r->status, "CRASH"); }

/**
 * Return the symbol of an address, NULL if it is not known.
 * @param syms (Map*)
 * @param pc (u64)
 * @return (const char*)
 */
static const char* sym_of(Map* syms, u64 pc) {
    char k[24];
    snprintf(k, sizeof k, "%llx", (unsigned long long)pc);
    const char* s = map_get(syms, str_c(k));
    return s ? s : "?";
}

/**
 * Write results as JSON. false: the file cannot be written.
 * @param path (const char*)
 * @param v (Res*)
 * @param n (size_t)
 * @param syms (Map*)
 * @return (bool)
 */
static bool write_json(const char* path, Res* v, size_t n, Map* syms) {
    Buf b = {0};
    buf_printf(&b, "{\"tests\":[\n");
    for (size_t i = 0, first = 1; i < n; i++) {
        Res* r = &v[i];
        if (!r->status)
            continue;
        if (!first)
            buf_puts(&b, S(",\n"));
        first = 0;
        buf_puts(&b, S("{\"test\":"));
        json_str(&b, str_c(r->url), 4000);
        buf_printf(&b, ",\"kind\":\"%s\",\"status\":\"%s\",\"pass\":%d,\"total\":%d,\"ms\":%d",
                   r->kind, r->status, r->pass, r->total, r->ms);
        if (r->blank)
            buf_puts(&b, S(",\"blank\":true"));
        buf_puts(&b, S(",\"message\":"));
        json_str(&b, r->msg, 400);
        buf_puts(&b, S(",\"fails\":["));
        for (size_t k = 0; k < r->fails.n; k++) {
            Fail* f = &r->fails.p[k];
            buf_printf(&b, "%s[", k ? "," : "");
            json_str(&b, f->name, 4000);
            buf_printf(&b, ",\"%s\",", f->status);
            json_str(&b, f->msg, 300);
            buf_putc(&b, ']');
        }
        buf_putc(&b, ']');
        if (r->npc) {
            buf_printf(&b, ",\"%s\":[", r->teardown ? "teardown_stack" : "stack");
            for (int k = 0; k < r->npc; k++) {
                if (k)
                    buf_putc(&b, ',');
                json_str(&b, str_c(sym_of(syms, r->pc[k])), 300);
            }
            buf_putc(&b, ']');
        }
        buf_putc(&b, '}');
    }
    buf_puts(&b, S("\n]}\n"));
    bool ok = file_write(path, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Return the integer after "key": in a line, 0 if it is missing.
 * @param line (Str)
 * @param key (const char*)
 * @return (int)
 */
static int json_int(Str line, const char* key) {
    ptrdiff_t k = str_find(line, str_c(key));
    return k < 0 ? 0 : atoi(line.p + k + strlen(key));
}

/**
 * Read results that write_json wrote into a map from URL to Res. false: the file cannot be read.
 * @param path (const char*)
 * @param out (Map*)
 * @return (bool)
 */
static bool read_json(const char* path, Map* out) {
    Buf b = {0};
    if (!file_read(path, &b))
        return false;
    buf_putc(&b, 0);
    b.n--;
    for (const char *p = b.p, *end = b.p + b.n; p < end;) {
        const char* nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl)
            nl = end;
        Str line = {p, (size_t)(nl - p)}, k, s;
        p        = nl + 1;
        if (!str_starts(line, S("{\"test\":")))
            continue;
        const char *c = line.p, *e = line.p + line.n;
        Res* r = arena_new(&A, Res);
        if (!json_next(&c, e, &k) || !json_next(&c, e, &k))
            continue;
        r->url   = k.p;
        Str rest = {c, (size_t)(e - c)};
        json_next(&c, e, &k);
        json_next(&c, e, &k);
        r->kind = k.p;
        json_next(&c, e, &k);
        json_next(&c, e, &k);
        r->status = status_of(k);
        r->pass   = json_int(rest, "\"pass\":");
        r->total  = json_int(rest, "\"total\":");
        while (json_next(&c, e, &k) && !str_eq(k, S("message"))) {
        }
        json_next(&c, e, &r->msg);
        json_next(&c, e, &k);
        while (c < e && *c != '[')
            c++;
        for (c++; c < e && *c != ']';) {
            Fail f;
            if (*c == ',') {
                c++;
                continue;
            }
            if (*c != '[' || !json_next(&c, e, &f.name) || !json_next(&c, e, &s) ||
                !json_next(&c, e, &f.msg))
                break;
            f.status = status_of(s);
            vec_push(&r->fails, f);
            if (c < e)
                c++;
        }
        map_set(out, str_c(r->url), r);
    }
    buf_free(&b);
    return true;
}
#endif
