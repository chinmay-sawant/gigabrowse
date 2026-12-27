#include "dev.h"
#include <stdlib.h>

enum { CLASSES_MAX = 400 };

/**
 * Append a time of a recording in microseconds.
 * @param ms (f64)
 * @return (f64)
 */
static f64 micro(f64 ms) { return (f64)(i64)(ms * 1000); }

/**
 * Append the tree of functions: the root, and each function with those it called.
 * @param r (const PageRecord*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_nodes(const PageRecord* r, Buf* out) {
    u32* first = xcalloc(r->nfns + 1, sizeof *first);
    u32* next  = xcalloc(r->nfns + 1, sizeof *next);
    for (size_t i = r->nfns; i > 0; i--) {
        const u32 by = r->fns[i - 1].caller;
        next[i]      = first[by];
        first[by]    = (u32)i;
    }
    buf_puts(out, S("\"nodes\":["));
    for (size_t i = 0; i <= r->nfns; i++) {
        const RecordFn* f = i ? &r->fns[i - 1] : NULL;
        dev_put(out,
                "%r{'id':%d,'callFrame':{'functionName':%z,'scriptId':'0','url':%z,"
                "'lineNumber':%d,'columnNumber':%d},'children':[",
                i ? S(",") : S(""), (int)i + 1, f ? f->name : "(root)", f ? f->url : "",
                f ? f->line - 1 : -1, f ? f->col - 1 : -1);
        for (u32 k = first[i]; k; k = next[k])
            dev_put(out, "%r%d", k == first[i] ? S("") : S(","), (int)k + 1);
        buf_puts(out, S("]}"));
    }
    buf_putc(out, ']');
    free(first);
    free(next);
}

/**
 * Append a recording.
 * @param ud (void*) Buf
 * @param r (const PageRecord*)
 * @return (void)
 */
static void put_record(void* ud, const PageRecord* r) {
    Buf* out = ud;
    f64 last = r->from;
    buf_puts(out, S("{\"profile\":{"));
    put_nodes(r, out);
    dev_put(out, ",'startTime':%f,'endTime':%f,'samples':[", micro(r->from), micro(r->to));
    for (size_t i = 0; i < r->nsamples; i++)
        dev_put(out, "%r%d", i ? S(",") : S(""), (int)r->samples[i].fn + 1);
    buf_puts(out, S("],\"timeDeltas\":["));
    for (size_t i = 0; i < r->nsamples; i++) {
        dev_put(out, "%r%f", i ? S(",") : S(""), micro(r->samples[i].at - last));
        last = r->samples[i].at;
    }
    buf_puts(out, S("]},\"spans\":["));
    for (size_t i = 0; i < r->nspans; i++) {
        const RecordSpan* s = &r->spans[i];
        dev_put(out, "%r[%z,%d,%f,%f]", i ? S(",") : S(""), s->kind, s->depth,
                micro(s->from - r->from), micro(s->to - s->from));
    }
    dev_put(out, "],'cut':%b,'vitals':{'document':%f,'largest':%f,'largestName':%z,", r->cut,
            r->document ? micro(r->document - r->from) : 0,
            r->largest ? micro(r->largest - r->document) : 0,
            r->largest_name ? r->largest_name : "");
    buf_printf(out, "\"shift\":%.4f,\"reply\":%.1f}}", r->shift, r->reply);
}

/**
 * Profiler.start: all that the process of the page does from now on, until somebody stops it.
 * @param c (DevCall*)
 * @return (void)
 */
static void start(DevCall* c) {
    if (c->s->records)
        return;
    c->s->records = page_profile(c->t->page);
    if (!c->s->records)
        dev_fail(c, "Another recording is on in this process");
}

/**
 * Profiler.stop.
 * @param c (DevCall*)
 * @return (void)
 */
static void stop(DevCall* c) {
    if (!c->s->records || !page_profile_end(put_record, &c->out))
        dev_fail(c, "No recording profiles found");
    c->s->records = false;
}

/**
 * A session ends, and with it what it records.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_profile_leave(const DevSession* s) {
    if (s->records)
        page_profile_end(NULL, NULL);
}

/**
 * A document begins in a tab, which may be in another page than the one before: what is recorded
 * is about that from now on.
 * @param tab (int)
 * @param p (const Page*)
 * @return (void)
 */
void dev_profile_page(int tab, const Page* p) {
    EACH_SESSION(s)
    if (s->tab == tab && s->records)
        page_profile_follow(p);
}

typedef struct Class {
    char* name;
    u64 count, bytes;
} Class;

typedef VEC(Class) Classes;

/**
 * Note a class.
 * @param ud (void*) Classes
 * @param name (Str)
 * @param count (u64)
 * @param bytes (u64)
 * @return (void)
 */
static void add_class(void* ud, Str name, u64 count, u64 bytes) {
    vec_push((Classes*)ud, (Class){str_dupz(str_cut(name, 200)), count, bytes});
}

/**
 * Order classes, the one with the most bytes first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_bytes(const void* a, const void* b) {
    const u64 x = ((const Class*)a)->bytes, y = ((const Class*)b)->bytes;
    return (x < y) - (x > y);
}

/**
 * HeapProfiler.getClassCounts: how many objects of which class there are, after a collection, in
 * all pages that share the scripts' heap with this one.
 * @param c (DevCall*)
 * @return (void)
 */
static void classes(DevCall* c) {
    JSRuntime* rt = browser_runtime(dev_side->browser(c->t));
    Web* w        = page_web(c->t->page);
    Classes l     = {0};
    Str file;
    int line, col;
    if (!w || js_running(rt, &file, &line, &col)) {
        dev_fail(c, "A script is running");
        return;
    }
    js_debug_heap(web_context(w), add_class, &l);
    if (l.n)
        qsort(l.p, l.n, sizeof *l.p, by_bytes);
    dev_put(&c->out, "{'usedSize':%f,'classes':[", (f64)js_heap_used(rt));
    for (size_t i = 0; i < l.n; i++) {
        if (i < CLASSES_MAX)
            dev_put(&c->out, "%r{'name':%z,'count':%f,'size':%f}", i ? S(",") : S(""), l.p[i].name,
                    (f64)l.p[i].count, (f64)l.p[i].bytes);
        free(l.p[i].name);
    }
    buf_puts(&c->out, S("]}"));
    vec_free(&l);
}

/**
 * Do nothing, for what is on anyway.
 * @param c (DevCall*)
 * @return (void)
 */
static void nothing(DevCall* c) { UNUSED(c); }

const DevMethod dev_profile_methods[] = {{"Profiler.enable", nothing},
                                         {"Profiler.disable", nothing},
                                         {"Profiler.setSamplingInterval", nothing},
                                         {"Profiler.start", start},
                                         {"Profiler.stop", stop},
                                         {"HeapProfiler.getClassCounts", classes},
                                         {0}};
