#ifndef TOP500_REPORT_H
#define TOP500_REPORT_H
#include "top500_judge.h"
#include <stdlib.h>

typedef VEC(SiteResult) SiteResults;

typedef struct SiteCause {
    char text[sizeof((SiteResult*)0)->error];
    char hosts[200];
    int sites;
} SiteCause;

typedef VEC(SiteCause) SiteCauses;

/**
 * Find a site among results.
 * @param all (const SiteResults*)
 * @param host (const char*)
 * @return (SiteResult*) or NULL
 */
static SiteResult* results_find(const SiteResults* all, const char* host) {
    for (size_t i = 0; i < all->n; i++)
        if (!strcmp(all->p[i].host, host))
            return &all->p[i];
    return NULL;
}

/**
 * Read the results of a run; of several for one site the last counts.
 * @param run (const char*) its directory
 * @param all (SiteResults*)
 * @return (void)
 */
static void results_load(const char* run, SiteResults* all) {
    char path[600];
    Buf file = {0};
    snprintf(path, sizeof path, "%s/results.tsv", run);
    if (file_read(path, &file))
        for (Str rest = buf_str(&file); rest.n;) {
            SiteResult r;
            if (!result_read(site_take(&rest, '\n'), &r))
                continue;
            SiteResult* old = results_find(all, r.host);
            if (old)
                *old = r;
            else
                vec_push(all, r);
        }
    buf_free(&file);
}

/**
 * Tell whether a page was there to be looked at.
 * @param r (const SiteResult*)
 * @return (bool)
 */
static bool site_shown(const SiteResult* r) { return r->verdict <= SITE_BLANK; }

/**
 * Tell whether something is wrong with a site that may be our fault.
 * @param r (const SiteResult*)
 * @return (bool)
 */
static bool site_bad(const SiteResult* r) {
    return r->verdict != SITE_OK && r->verdict != SITE_REFUSED;
}

/**
 * Order two results for qsort by the name of the site.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_host(const void* a, const void* b) {
    return strcmp(((const SiteResult*)a)->host, ((const SiteResult*)b)->host);
}

/**
 * Order two results for qsort, the one with more processor time first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_cpu(const void* a, const void* b) {
    return ((const SiteResult*)b)->cpu_ms - ((const SiteResult*)a)->cpu_ms;
}

/**
 * Order two results for qsort, the one with more memory first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_memory(const void* a, const void* b) {
    return ((const SiteResult*)b)->mb - ((const SiteResult*)a)->mb;
}

/**
 * Order two causes for qsort, the one on more sites first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_sites(const void* a, const void* b) {
    const SiteCause *x = a, *y = b;
    return x->sites != y->sites ? y->sites - x->sites : strcmp(x->text, y->text);
}

/**
 * Order two int for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_number(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

/**
 * Get a number that a share of the pages that came stay below.
 * @param all (const SiteResults*)
 * @param at (size_t) offset of the number in SiteResult
 * @param share (f64)
 * @return (int)
 */
static int results_share(const SiteResults* all, size_t at, f64 share) {
    VEC(int) v = {0};
    for (size_t i = 0; i < all->n; i++) {
        int one;
        memcpy(&one, (const char*)&all->p[i] + at, sizeof one);
        if (site_shown(&all->p[i]) && one)
            vec_push(&v, one);
    }
    if (v.n)
        qsort(v.p, v.n, sizeof *v.p, by_number);
    const int out = v.n ? v.p[(size_t)((f64)(v.n - 1) * share)] : 0;
    vec_free(&v);
    return out;
}

/**
 * Count the results with a verdict.
 * @param all (const SiteResults*)
 * @param v (SiteVerdict)
 * @return (int)
 */
static int results_count(const SiteResults* all, SiteVerdict v) {
    int n = 0;
    for (size_t i = 0; i < all->n; i++)
        n += all->p[i].verdict == v;
    return n;
}

/**
 * Append a text that a page had a say in, so that it stays within a cell of a table.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_cell(Buf* out, Str s) {
    for (size_t i = 0; i < s.n; i++)
        buf_putc(out, strchr("|<>`[]", s.p[i]) || (u8)s.p[i] < ' ' ? ' ' : s.p[i]);
}

/**
 * Write how many sites there are of each kind, and the usual time and memory.
 * @param out (Buf*)
 * @param now (const SiteResults*)
 * @param was (const SiteResults*) empty: there is no last run
 * @return (void)
 */
static void report_sums(Buf* out, const SiteResults* now, const SiteResults* was) {
    static const char* const meaning[] = {"came and shows something",
                                          "came, but shows an error or next to nothing",
                                          "came, but the picture has one colour",
                                          "the browser ended with a signal",
                                          "the browser had to be stopped",
                                          "the server answered with an error",
                                          "no connection, or no page",
                                          "wants no automated visits; left alone"};

    static const struct {
        const char* name;
        size_t at;
        f64 share;
    } numbers[] = {{"load event, median, ms", offsetof(SiteResult, load_ms), .5},
                   {"load event, nine of ten below, ms", offsetof(SiteResult, load_ms), .9},
                   {"processor time, median, ms", offsetof(SiteResult, cpu_ms), .5},
                   {"processor time, nine of ten below, ms", offsetof(SiteResult, cpu_ms), .9},
                   {"peak memory, median, MB", offsetof(SiteResult, mb), .5},
                   {"peak memory, nine of ten below, MB", offsetof(SiteResult, mb), .9}};

    int errors[2] = {0};
    buf_puts(out, S("| | this run | last run |\n|---|--:|--:|\n"));
    for (int v = 0; v < SITE__N; v++) {
        buf_printf(out, "| %s: %s | %d | ", site_verdicts[v], meaning[v],
                   results_count(now, (SiteVerdict)v));
        buf_printf(out, was->n ? "%d |\n" : "- |\n", results_count(was, (SiteVerdict)v));
    }
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < (k ? was : now)->n; i++)
            errors[k] += (k ? was : now)->p[i].errors > 0;
    buf_printf(out, "| sites with an error that no script caught | %d | ", errors[0]);
    buf_printf(out, was->n ? "%d |\n" : "- |\n", errors[1]);
    for (size_t i = 0; i < ARRAY_LEN(numbers); i++) {
        buf_printf(out, "| %s | %d | ", numbers[i].name,
                   results_share(now, numbers[i].at, numbers[i].share));
        buf_printf(out, was->n ? "%d |\n" : "- |\n",
                   results_share(was, numbers[i].at, numbers[i].share));
    }
}

/**
 * Write what has changed since the last run.
 * @param out (Buf*)
 * @param now (const SiteResults*)
 * @param was (const SiteResults*)
 * @return (void)
 */
static void report_changes(Buf* out, const SiteResults* now, const SiteResults* was) {
    static const char* const heads[] = {"Got worse", "Got better", "Takes half as much time again",
                                        "Takes half as much memory again"};
    buf_puts(out, S("\n## Since the last run\n\n"));
    for (int k = 0; k < 4; k++) {
        int n = 0;
        buf_printf(out, "- %s:", heads[k]);
        for (size_t i = 0; i < now->n; i++) {
            const SiteResult *a = &now->p[i], *b = results_find(was, a->host);
            if (!b)
                continue;
            const bool both   = site_shown(a) && site_shown(b);
            const bool hits[] = {site_bad(a) && b->verdict == SITE_OK,
                                 a->verdict == SITE_OK && site_bad(b),
                                 both && a->cpu_ms > 500 && a->cpu_ms > b->cpu_ms * 3 / 2,
                                 both && a->mb > 200 && a->mb > b->mb * 3 / 2};
            if (!hits[k] || n++ >= 25)
                continue;
            buf_printf(out, "%s %s", n > 1 ? "," : "", a->host);
            if (k < 2)
                buf_printf(out, " (%s, was %s)", site_verdicts[a->verdict],
                           site_verdicts[b->verdict]);
            else
                buf_printf(out, " (%d, was %d)", k == 2 ? a->cpu_ms : a->mb,
                           k == 2 ? b->cpu_ms : b->mb);
        }
        if (n > 25)
            buf_printf(out, " and %d more", n - 25);
        buf_puts(out, n ? S("\n") : S(" none\n"));
    }
}

/**
 * Count an error of a site, once for each site.
 * @param all (SiteCauses*)
 * @param text (const char*)
 * @param host (const char*)
 * @return (void)
 */
static void cause_note(SiteCauses* all, const char* text, const char* host) {
    size_t i = 0;
    while (i < all->n && strcmp(all->p[i].text, text))
        i++;
    if (i == all->n) {
        vec_push(all, ((SiteCause){.sites = 0}));
        snprintf(all->p[i].text, sizeof all->p[i].text, "%s", text);
    }
    SiteCause* c     = &all->p[i];
    const size_t end = strlen(c->hosts), n = strlen(host);
    if (end >= n && !strcmp(c->hosts + end - n, host))
        return;
    c->sites++;
    if (c->sites <= 4)
        snprintf(c->hosts + end, sizeof c->hosts - end, "%s%s", end ? ", " : "", host);
}

/**
 * Write the errors that most sites have in common.
 * @param out (Buf*)
 * @param run (const char*)
 * @param now (const SiteResults*)
 * @return (void)
 */
static void report_causes(Buf* out, const char* run, const SiteResults* now) {
    SiteCauses all = {0};
    for (size_t i = 0; i < now->n; i++) {
        char path[600], text[sizeof all.p->text];
        Buf log      = {0};
        VEC(u64) had = {0};
        snprintf(path, sizeof path, "%s/%s.err", run, now->p[i].host);
        file_read(path, &log);
        for (Str rest = buf_str(&log); site_next_error(&rest, text, sizeof text);) {
            const u64 h = str_hash(str_c(text));
            size_t k    = 0;
            while (k < had.n && had.p[k] != h)
                k++;
            if (k < had.n || had.n >= 100)
                continue;
            vec_push(&had, h);
            cause_note(&all, text, now->p[i].host);
        }
        vec_free(&had);
        buf_free(&log);
    }
    buf_puts(out, S("\n## The most common errors that no script caught\n\n"
                    "| sites | error | for example |\n|--:|---|---|\n"));
    if (all.n)
        qsort(all.p, all.n, sizeof *all.p, by_sites);
    for (size_t i = 0; i < MIN(all.n, (size_t)15); i++) {
        buf_printf(out, "| %d | ", all.p[i].sites);
        put_cell(out, str_c(all.p[i].text));
        buf_printf(out, " | %s |\n", all.p[i].hosts);
    }
    vec_free(&all);
}

/**
 * Write the sites that are bad, those that want no visit, and the ten that cost most.
 * @param out (Buf*)
 * @param now (SiteResults*) is sorted anew
 * @return (void)
 */
static void report_sites(Buf* out, SiteResults* now) {
    qsort(now->p, now->n, sizeof *now->p, by_host);
    buf_puts(out, S("\n## What went wrong\n\n"));
    for (int v = SITE_BROKEN; v < SITE_REFUSED; v++)
        for (size_t i = 0; i < now->n; i++)
            if ((int)now->p[i].verdict == v) {
                buf_printf(out, "- %s, %s: ", now->p[i].host, site_verdicts[v]);
                put_cell(out, str_c(now->p[i].reason));
                buf_putc(out, '\n');
            }
    buf_puts(out, S("\n## Left alone\n\n"));
    for (size_t i = 0, n = 0; i < now->n; i++)
        if (now->p[i].verdict == SITE_REFUSED) {
            buf_printf(out, "%s%s (", n++ ? ", " : "", now->p[i].host);
            put_cell(out, str_c(now->p[i].reason));
            buf_putc(out, ')');
        }
    buf_puts(out, S("\n\n## The ten that cost most\n\n- processor time, ms:"));
    qsort(now->p, now->n, sizeof *now->p, by_cpu);
    for (size_t i = 0; i < MIN(now->n, (size_t)10); i++)
        buf_printf(out, "%s %s %d", i ? "," : "", now->p[i].host, now->p[i].cpu_ms);
    buf_puts(out, S("\n- memory, MB:"));
    qsort(now->p, now->n, sizeof *now->p, by_memory);
    for (size_t i = 0; i < MIN(now->n, (size_t)10); i++)
        buf_printf(out, "%s %s %d", i ? "," : "", now->p[i].host, now->p[i].mb);
    buf_putc(out, '\n');
}

/**
 * Write the page of results of a run.
 * @param run (const char*) its directory
 * @param last (const char*) that of the run to compare with, or empty
 * @param out (Buf*)
 * @return (bool) false when there are no results
 */
static bool report_make(const char* run, const char* last, Buf* out) {
    SiteResults now = {0}, was = {0};
    results_load(run, &now);
    if (*last)
        results_load(last, &was);
    if (now.n) {
        const char *name = strrchr(run, '/'), *before = strrchr(last, '/');
        buf_printf(out, "# The most visited sites, run %s\n\n%zu sites", name ? name + 1 : run,
                   now.n);
        if (was.n)
            buf_printf(out, ", beside the run %s", before ? before + 1 : last);
        buf_puts(out, S(".\n\n"));
        report_sums(out, &now, &was);
        if (was.n)
            report_changes(out, &now, &was);
        report_causes(out, run, &now);
        report_sites(out, &now);
    }
    const bool ok = now.n > 0;
    vec_free(&now);
    vec_free(&was);
    return ok;
}
#endif
