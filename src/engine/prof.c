#include "internal.h"
#include "os.h"

static const char* const names[PROF_COUNT] = {"other", "wait",      "network", "parse",  "script",
                                              "style", "layout",    "sheets",  "images", "fonts",
                                              "scan",  "observers", "paint"};

static struct {
    f64 t[PROF_COUNT], since;
    int n[PROF_COUNT];
    u8 stack[64];
    int depth, over;
    f64 start, mark[MARK_COUNT];
} P;

static int g_room = (int)ARRAY_LEN(P.stack) - 1;

static struct {
    pthread_t thread;
    _Atomic(JSRuntime*) rt;
    _Atomic bool due;
    Map hits;
    u32 total;
} g_sampler;

/**
 * Ask for a sample every millisecond until the sampler is stopped.
 * @param arg (void*) unused
 * @return (void*)
 */
static void* sampler_main(void* arg) {
    UNUSED(arg);
    for (JSRuntime* rt; (rt = g_sampler.rt); os_sleep(1)) {
        g_sampler.due = true;
        js_poll_soon(rt);
    }
    return NULL;
}

/**
 * Start noting which script function runs. One runtime at a time.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void prof_script_start(JSRuntime* rt) {
    if (g_sampler.rt)
        return;
    g_sampler.rt = rt;
    if (pthread_create(&g_sampler.thread, NULL, sampler_main, NULL))
        g_sampler.rt = NULL;
}

/**
 * Tell whether somebody notes already which function runs.
 * @return (bool)
 */
bool prof_scripts(void) { return g_sampler.rt != NULL; }

/**
 * Name a section.
 * @param k (ProfKind)
 * @return (const char*) always the same one
 */
const char* prof_name(ProfKind k) { return names[k]; }

/**
 * End the sampler and forget its samples.
 * @return (void)
 */
void prof_script_stop(void) {
    if (!g_sampler.rt)
        return;
    g_sampler.rt = NULL;
    pthread_join(g_sampler.thread, NULL);
    map_free(&g_sampler.hits);
    g_sampler.total = 0;
}

/**
 * Count one sample for the running function when one is due.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void prof_script_sample(JSRuntime* rt) {
    Str file;
    int line, col;
    if (!g_sampler.due || !js_running(rt, &file, &line, &col))
        return;
    g_sampler.due = false;
    if (!g_room) {
        record_sample(rt, (ProfKind)P.stack[P.depth], P.depth);
        return;
    }
    Buf key = {0};
    buf_printf(&key, STR_FMT ":%d:%d", STR_ARG(str_sub(file, 0, 160)), line, col);
    map_set(&g_sampler.hits, buf_str(&key),
            (void*)((uintptr_t)map_get(&g_sampler.hits, buf_str(&key)) + 1));
    g_sampler.total++;
    buf_free(&key);
}

/**
 * Order functions by samples, most first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_hits(const void* a, const void* b) {
    uintptr_t x = (uintptr_t)((const MapEnt*)a)->val, y = (uintptr_t)((const MapEnt*)b)->val;
    return (x < y) - (x > y);
}

/**
 * Write the functions that were seen running most often.
 * @param out (Buf*)
 * @return (void)
 */
static void sampler_report(Buf* out) {
    VEC(MapEnt) all = {0};
    for (size_t i = 0; i < g_sampler.hits.cap; i++)
        if (g_sampler.hits.ents[i].used && g_sampler.hits.ents[i].val)
            vec_push(&all, g_sampler.hits.ents[i]);
    if (all.n)
        qsort(all.p, all.n, sizeof *all.p, by_hits);
    for (size_t i = 0; i < MIN(all.n, (size_t)25); i++)
        buf_printf(out, "%6.1f%%  " STR_FMT "\n",
                   100.0 * (f64)(uintptr_t)all.p[i].val / g_sampler.total, STR_ARG(all.p[i].key));
    vec_free(&all);
}

/**
 * Zero all times and marks and start counting now; sections that are open stay open.
 * @return (void)
 */
void prof_reset(void) {
    f64 now = now_ms();
    int d   = P.depth;
    u8 s[64];
    memcpy(s, P.stack, sizeof s);
    memset(&P, 0, sizeof P);
    P.start = P.since = now;
    P.depth           = d;
    memcpy(P.stack, s, sizeof s);
}

/**
 * Charge time to section k until the matching prof_leave; sections nest.
 * @param k (ProfKind)
 * @return (void)
 */
void prof_enter(ProfKind k) {
    if (P.depth >= g_room) {
        if (P.depth >= (int)ARRAY_LEN(P.stack) - 1) {
            P.over++;
            return;
        }
        record_enter(k, P.depth);
    }
    f64 now = now_ms();
    P.t[P.stack[P.depth]] += now - P.since;
    P.since            = now;
    P.stack[++P.depth] = (u8)k;
    P.n[k]++;
}

/**
 * Close the innermost section and charge time to the one around it again.
 * @return (void)
 */
void prof_leave(void) {
    if (P.over) {
        P.over--;
        return;
    }
    if (!P.depth)
        return;
    f64 now = now_ms();
    P.t[P.stack[P.depth--]] += now - P.since;
    P.since = now;
    if (P.depth >= g_room)
        record_leave(P.depth);
}

/**
 * Have all sections told to record.c, or none.
 * @param on (bool)
 * @return (void)
 */
void prof_record(bool on) { g_room = on ? 0 : (int)ARRAY_LEN(P.stack) - 1; }

/**
 * Record that a milestone was reached; only the first time after a reset counts.
 * @param m (ProfMark)
 * @return (void)
 */
void prof_mark(ProfMark m) {
    if (!P.mark[m])
        P.mark[m] = now_ms();
}

/**
 * Append the milestones and the time per kind of work since the last reset, as text.
 * @param b (Browser*)
 * @param out (Buf*)
 * @return (void)
 */
void browser_timing(Browser* b, Buf* out) {
    static const char* const marks[MARK_COUNT] = {"response", "commit", "first layout",
                                                  "DOMContentLoaded", "load"};
    f64 now                                    = now_ms();
    buf_puts(out, S("milestones (ms):"));
    for (int i = 0; i < MARK_COUNT; i++)
        if (P.mark[i])
            buf_printf(out, "  %s %.0f", marks[i], P.mark[i] - P.start);
    if (b->unsent)
        buf_printf(out, "  unsent requests %d", b->unsent);
    buf_printf(out, "  now %.0f\nwork (ms, times entered):", now - P.start);
    for (int i = 0; i < PROF_COUNT; i++)
        if (P.t[i] >= 0.05)
            buf_printf(out, "  %s %.1f/%d", names[i], P.t[i], P.n[i]);
    buf_putc(out, '\n');
    if (g_sampler.total) {
        buf_printf(out, "script functions (%u samples):\n", g_sampler.total);
        sampler_report(out);
    }
}

/**
 * Why the page is not idle, for whoever waits for it.
 * @param top (Page*)
 * @param out (Buf*)
 * @return (void)
 */
void page_pending(Page* top, Buf* out) {
    ViewList vs = {0};
    views_of(top, &vs);
    for (size_t i = 0; i < vs.n; i++) {
        View* v = vs.p[i];
        buf_printf(out,
                   "%s" STR_FMT ": stage %d nblock %d decoding %d css %d tasks %zu%s%s%s%s async "
                   "%zu inorder %zu defer %zu modules %d timer %.0f\n",
                   v->p->parent ? "  " : "", STR_ARG(str_sub(v->url.href, 0, 100)), v->stage,
                   v->nblock, v->ndecode, v->css_block, v->tasks.n, v->p->nav ? " nav" : "",
                   v->blocking ? " blocked-by-script" : "", view_dirty(v) ? " dirty" : "",
                   v->eof ? "" : " no-eof", v->async.n, v->inorder.n, v->defer.n, v->nmodule,
                   v->web ? web_next_timer(v->web) - now_ms() : INFINITY);
        int k = 0;
        for (Req* q = v->reqs; q && k < 40; q = q->next, k++)
            buf_printf(out, "    %s%s%s " STR_FMT " " STR_FMT " %zu bytes\n",
                       q->blocks ? "blocking " : "", q->pass ? "fetch" : "load",
                       q->from ? " (from preload)" : "", STR_ARG(q->dest),
                       STR_ARG(str_sub(q->url, 0, 140)), q->body.n);
    }
    vec_free(&vs);
}
