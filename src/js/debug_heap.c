#include "debug.h"
#include "internal.h"

typedef struct Alike {
    JSObject* one;
    u64 count, bytes;
} Alike;

typedef struct Tally {
    Map shapes;
    u64 count[T_COUNT], bytes[T_COUNT];
} Tally;

typedef struct Sum {
    u64 count, bytes;
} Sum;

/**
 * Tell which functions are at work, the outermost first.
 * @param rt (JSRuntime*)
 * @param fn (void (*)(void* ud, Str name, Str url, int line, int col)) name may be empty
 * @param ud (void*)
 * @return (void)
 */
void js_debug_stack(JSRuntime* rt, void (*fn)(void* ud, Str name, Str url, int line, int col),
                    void* ud) {
    Buf b = {0};
    for (const Frame* f = rt->frames + 1; f <= rt->fp; f++) {
        const FnCode* c = f->code;
        int line = 0, col = 0;
        if (!c || c->script->internal)
            continue;
        const JSValue name = c->inferred && !(js_is_string(c->name) && jstr_len(as_str(c->name)))
                                 ? c->inferred
                                 : c->name;
        b.n                = 0;
        if (js_is_string(name))
            jstr_to_buf(rt, as_str(name), &b);
        jscript_linecol(c->script, c->src_start, &line, &col);
        fn(ud, buf_str(&b), c->script->source_url.n ? c->script->source_url : c->script->url, line,
           col);
    }
    buf_free(&b);
}

/**
 * Count a cell.
 * @param ud (void*) Tally
 * @param c (Cell*)
 * @param size (size_t)
 * @return (void)
 */
static void count(void* ud, Cell* c, size_t size) {
    Tally* t = ud;
    if (c->type != T_OBJECT) {
        t->count[c->type]++;
        t->bytes[c->type] += size;
        return;
    }

    struct {
        const Shape* shape;
        u64 cls;
    } key = {((JSObject*)c)->shape, c->cls};

    const Str k = {(const char*)&key, sizeof key};
    Alike* a    = map_get(&t->shapes, k);
    if (!a) {
        a      = xcalloc(1, sizeof *a);
        a->one = (JSObject*)c;
        map_set(&t->shapes, k, a);
    }
    a->count++;
    a->bytes += size;
}

/**
 * Add objects to the sum of their class.
 * @param sums (Map*) name -> Sum*
 * @param name (Str)
 * @param n (u64)
 * @param bytes (u64)
 * @return (void)
 */
static void add(Map* sums, Str name, u64 n, u64 bytes) {
    Sum* s = map_get(sums, name);
    if (!s) {
        s = xcalloc(1, sizeof *s);
        map_set(sums, name, s);
    }
    s->count += n;
    s->bytes += bytes;
}

/**
 * Collect garbage and tell what the heap is made of.
 * @param cx (JSContext*)
 * @param fn (void (*)(void* ud, Str name, u64 count, u64 bytes)) in no order
 * @param ud (void*)
 * @return (void)
 */
void js_debug_heap(JSContext* cx, void (*fn)(void* ud, Str name, u64 count, u64 bytes), void* ud) {
    static const char* const kinds[T_COUNT] = {[T_STRING]    = "(strings)",
                                               [T_SYMBOL]    = "(symbols)",
                                               [T_BIGINT]    = "(big numbers)",
                                               [T_SHAPE]     = "(shapes of objects)",
                                               [T_PROPTABLE] = "(shapes of objects)",
                                               [T_VALARRAY]  = "(lists of values)",
                                               [T_SPARSE]    = "(lists of values)",
                                               [T_CODE]      = "(code)",
                                               [T_SCRIPT]    = "(code)",
                                               [T_SCOPEINFO] = "(code)",
                                               [T_ENV]       = "(variables)",
                                               [T_BOX]       = "(variables)",
                                               [T_HASH]      = "(tables)"};

    JSRuntime* rt = cx->rt;
    Tally t       = {0};
    Map sums      = {0};
    Buf name      = {0};
    gc_settle(rt);
    gc_tally(rt, count, &t);
    rt->gc_off++;
    for (size_t i = 0; i < t.shapes.cap; i++) {
        if (!t.shapes.ents[i].used)
            continue;
        Alike* a = t.shapes.ents[i].val;
        name.n   = 0;
        js_debug_class(cx, vcell(a->one), &name);
        add(&sums, name.n ? buf_str(&name) : S("(objects)"), a->count, a->bytes);
        free(a);
    }
    rt->gc_off--;
    for (int i = T_FREE + 1; i < T_COUNT; i++)
        if (t.count[i])
            add(&sums, str_c(kinds[i] ? kinds[i] : "(other)"), t.count[i], t.bytes[i]);
    for (size_t i = 0; i < sums.cap; i++)
        if (sums.ents[i].used) {
            const Sum* s = sums.ents[i].val;
            fn(ud, sums.ents[i].key, s->count, s->bytes);
            free(sums.ents[i].val);
        }
    map_free(&t.shapes);
    map_free(&sums);
    buf_free(&name);
}
