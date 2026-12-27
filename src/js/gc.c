#include "internal.h"
#include "os.h"
#include "wasm.h"
#include "jit.h"
#include "debug.h"
#include <pthread.h>
#include <setjmp.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/asan_interface.h>
#define GC_CHECKED 1
#define POISON(p, n) __asan_poison_memory_region((p), (n))
#define UNPOISON(p, n) __asan_unpoison_memory_region((p), (n))
const char* __asan_default_options(void);

/**
 * Keep locals on the stack that is scanned: on Linux the sanitizer moves them away by default.
 * @return (const char*)
 */
const char* __asan_default_options(void) { return "detect_stack_use_after_return=0"; }
#endif
#endif
#ifndef POISON
#define GC_CHECKED 0
#define POISON(p, n) ((void)0)
#define UNPOISON(p, n) ((void)0)
#endif

#define BLOCK_SIZE ((size_t)65536)
#define CHUNK_BLOCKS 16
#define BLOCK_HDR 32
#define NATIVE_REACH 512
#define LARGE_MIN 2049
#define MIN_FRESH ((size_t)64 << 20)

struct Block {
    u32 cell_size, ncells;
    u32 cls;
    bool unswept;
    bool finalizers;
    u16 live;
    JSRuntime* rt;
};

typedef struct FreeCell {
    Cell h;
    struct FreeCell* next;
} FreeCell;

typedef struct LargeHdr {
    size_t size;
    u32 index, pad;
} LargeHdr;

_Static_assert(sizeof(Block) <= BLOCK_HDR && sizeof(LargeHdr) == 16, "gc headers");

static const u16 class_size[NSIZECLASSES] = {16,  32,  48,  64,  80,   96,   112,  128, 144, 160,
                                             176, 192, 208, 224, 240,  256,  304,  352, 416, 480,
                                             560, 656, 768, 896, 1072, 1296, 1632, 2048};
static u8 size_to_class[2048 / 16 + 1];

/**
 * Hash a block number (address >> 16) for the block set.
 * @param b (u64)
 * @return (u32)
 */
static inline u32 bhash(u64 b) { return (u32)((b * 0x9E3779B97F4A7C15ull) >> 40); }

/**
 * Insert a block number; the table must have a free entry.
 * @param rt (JSRuntime*)
 * @param b (u64)
 * @return (void)
 */
static void block_set_put(JSRuntime* rt, u64 b) {
    u32 i = bhash(b) & (rt->block_cap - 1);
    while (rt->block_set[i])
        i = (i + 1) & (rt->block_cap - 1);
    rt->block_set[i] = b;
}

/**
 * Register a block number for conservative pointer lookup, growing the table when half full.
 * @param rt (JSRuntime*)
 * @param b (u64)
 * @return (void)
 */
static void block_set_add(JSRuntime* rt, u64 b) {
    if (rt->nblocks * 2 >= rt->block_cap) {
        u32 oc        = rt->block_cap;
        u64* old      = rt->block_set;
        rt->block_cap = oc ? oc * 2 : 256;
        rt->block_set = xcalloc(rt->block_cap, 8);
        for (u32 i = 0; i < oc; i++)
            if (old[i])
                block_set_put(rt, old[i]);
        free(old);
    }
    block_set_put(rt, b);
    rt->nblocks++;
    if (!rt->lo_block || b < rt->lo_block)
        rt->lo_block = b;
    if (b > rt->hi_block)
        rt->hi_block = b;
}

/**
 * Tell whether an address >> 16 is a heap block in use; safe for arbitrary words.
 * @param rt (JSRuntime*)
 * @param b (u64)
 * @return (bool)
 */
static bool block_set_has(JSRuntime* rt, u64 b) {
    if (b < rt->lo_block || b > rt->hi_block)
        return false;
    for (u32 i = bhash(b) & (rt->block_cap - 1); rt->block_set[i];
         i     = (i + 1) & (rt->block_cap - 1))
        if (rt->block_set[i] == b)
            return true;
    return false;
}

/**
 * Refill the block set from the size classes, after blocks went back to the pool.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void block_set_rebuild(JSRuntime* rt) {
    memset(rt->block_set, 0, rt->block_cap * 8);
    rt->nblocks  = 0;
    rt->lo_block = rt->hi_block = 0;
    for (int c = 0; c < NSIZECLASSES; c++)
        for (u32 i = 0; i < rt->sc[c].n; i++)
            block_set_add(rt, (u64)(uintptr_t)rt->sc[c].blocks[i] >> 16);
}

/**
 * Fill the table from size in 16-byte units to size class; runs once per process.
 * @return (void)
 */
static void init_classes(void) {
    int c = 0;
    for (int i = 0; i <= 2048 / 16; i++) {
        while (class_size[c] < i * 16)
            c++;
        size_to_class[i] = (u8)c;
    }
}

/**
 * Set the heap limits of a zeroed runtime; JS_GC_STRESS=n collects at every nth allocation.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void gc_init(JSRuntime* rt) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, init_classes);
    rt->mark       = 1;
    rt->gc_trigger = MIN_FRESH;
    rt->mem_limit  = SIZE_MAX;
    const char* e  = getenv("JS_GC_STRESS");
    if (e)
        rt->stress = atoi(e);
}

/**
 * Return the block of a cell that is not a large one.
 * @param c (const void*)
 * @return (Block*)
 */
static inline Block* block_of(const void* c) {
    return (Block*)((uintptr_t)c & ~(uintptr_t)(BLOCK_SIZE - 1));
}

/**
 * Return the runtime that owns a cell; only for cells that live in blocks (under 2 KB).
 * @param cell (const void*)
 * @return (JSRuntime*)
 */
JSRuntime* gc_runtime_of(const void* cell) { return block_of(cell)->rt; }

#define FINALIZED                                                                                  \
    (1u << T_PROPTABLE | 1u << T_SPARSE | 1u << T_HASH | 1u << T_CODE | 1u << T_SCRIPT |           \
     1u << T_MODULE)

/**
 * Have the finalizer of the cell's class run when it is dead.
 * @param o (JSObject*)
 * @return (void)
 */
void gc_finalized(JSObject* o) {
    if (!(o->h.mark & MARK_LARGE))
        block_of(o)->finalizers = true;
}

/**
 * Free the malloc'd memory a dead cell owns; the cell itself stays.
 * @param rt (JSRuntime*)
 * @param c (Cell*)
 * @return (void)
 */
static void finalize(JSRuntime* rt, Cell* c) {
    switch (c->type) {
    case T_OBJECT: {
        const ClassInfo* ci = &js_classes[c->cls];
        if (ci->finalize)
            ci->finalize(rt, (JSObject*)c);
        break;
    }
    case T_PROPTABLE: {
        PropTable* t = (PropTable*)c;
        free(t->props);
        free(t->hash);
        break;
    }
    case T_SPARSE:
        free(((Sparse*)c)->e);
        break;
    case T_HASH: {
        HashTab* t = (HashTab*)c;
        free(t->e);
        free(t->buckets);
        free(t->remap);
        break;
    }
    case T_CODE: {
        FnCode* f = (FnCode*)c;
        jit_free(f);
        free(f->bc);
        free(f->consts);
        free(f->ics);
        free(f->handlers);
        free(f->pos);
        break;
    }
    case T_SCRIPT: {
        Script* s = (Script*)c;
        free(s->src);
        preparse_free(s);
        free((char*)s->url.p);
        free((char*)s->source_url.p);
        free(s->lines);
        break;
    }
    case T_MODULE:
        jm_finalize(rt, c);
        break;
    default:
        break;
    }
}

/**
 * Rebuilds the block's free cells into the class list. Returns the number of live cells.
 * @param rt (JSRuntime*)
 * @param sc (SizeClass*)
 * @param b (Block*)
 * @return (u32)
 */
static u32 sweep_block(JSRuntime* rt, SizeClass* sc, Block* b) {
    u32 live = 0, size = b->cell_size;
    char* p        = (char*)b + BLOCK_HDR;
    FreeCell* head = sc->free;
    b->unswept     = false;
    for (u32 i = 0; i < b->ncells; i++, p += size) {
        Cell* c = (Cell*)p;
        if (c->type != T_FREE) {
            if ((c->mark & 3) == rt->mark) {
                live++;
                continue;
            }
            if (b->finalizers)
                finalize(rt, c);
            c->type = T_FREE;
            POISON(p + 16, size - 16);
        }
        ((FreeCell*)c)->next = head;
        head                 = (FreeCell*)c;
    }
    sc->free = head;
    return live;
}

/**
 * Sweep every block the last collection left for later.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void finish_sweep(JSRuntime* rt) {
    for (int c = 0; c < NSIZECLASSES; c++) {
        SizeClass* sc = &rt->sc[c];
        for (; sc->sweep_at < sc->n; sc->sweep_at++)
            if (sc->blocks[sc->sweep_at]->unswept)
                sweep_block(rt, sc, sc->blocks[sc->sweep_at]);
    }
}

/**
 * Collect at once and sweep everything, so that gc_each finds living cells only.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void gc_settle(JSRuntime* rt) {
    gc_collect(rt);
    finish_sweep(rt);
}

/**
 * Call fn for every cell of a type, right after gc_settle.
 * @param rt (JSRuntime*)
 * @param type (CellType)
 * @param fn (void (*)(void* ud, void* cell)) must not allocate
 * @param ud (void*)
 * @return (void)
 */
void gc_each(JSRuntime* rt, CellType type, void (*fn)(void* ud, void* cell), void* ud) {
    for (int c = 0; c < NSIZECLASSES; c++)
        for (u32 i = 0; i < rt->sc[c].n; i++) {
            Block* b = rt->sc[c].blocks[i];
            char* p  = (char*)b + BLOCK_HDR;
            for (u32 k = 0; k < b->ncells; k++, p += b->cell_size)
                if (((Cell*)p)->type == type)
                    fn(ud, p);
        }
    for (size_t i = 0; i < rt->large.n; i++) {
        Cell* cell = (Cell*)((LargeHdr*)rt->large.p[i] + 1);
        if (cell->type == type)
            fn(ud, cell);
    }
}

/**
 * Call fn for every cell in use with its size, right after gc_settle.
 * @param rt (JSRuntime*)
 * @param fn (void (*)(void* ud, Cell* c, size_t size)) must not allocate
 * @param ud (void*)
 * @return (void)
 */
void gc_tally(JSRuntime* rt, void (*fn)(void* ud, Cell* c, size_t size), void* ud) {
    for (int c = 0; c < NSIZECLASSES; c++)
        for (u32 i = 0; i < rt->sc[c].n; i++) {
            Block* b = rt->sc[c].blocks[i];
            char* p  = (char*)b + BLOCK_HDR;
            for (u32 k = 0; k < b->ncells; k++, p += b->cell_size)
                if (((Cell*)p)->type != T_FREE)
                    fn(ud, (Cell*)p, b->cell_size);
        }
    for (size_t i = 0; i < rt->large.n; i++) {
        LargeHdr* h = rt->large.p[i];
        fn(ud, (Cell*)(h + 1), h->size);
    }
}

/**
 * Map one more chunk and put its blocks in the pool.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void chunk_new(JSRuntime* rt) {
    size_t size = BLOCK_SIZE * CHUNK_BLOCKS;
    char* at    = os_mem_new(size, BLOCK_SIZE);
    if (!at)
        panic("out of memory");
    vec_push(&rt->chunks, at);
    for (size_t i = CHUNK_BLOCKS; i-- > 0;)
        vec_push(&rt->empty_blocks, at + i * BLOCK_SIZE);
}

/**
 * Give the pages of pooled blocks back to the system, except for a reserve of the ones used last.
 * The first returned_blocks entries of the pool are the ones that have no pages.
 * @param rt (JSRuntime*)
 * @param reserve (size_t) how many blocks keep their pages
 * @return (void)
 */
static void pool_trim(JSRuntime* rt, size_t reserve) {
    for (; rt->returned_blocks + reserve < rt->empty_blocks.n; rt->returned_blocks++)
        os_mem_idle(rt->empty_blocks.p[rt->returned_blocks], BLOCK_SIZE);
}

/**
 * Take a block from the pool, mapping a chunk when it is empty.
 * @param rt (JSRuntime*)
 * @return (Block*)
 */
static Block* pool_take(JSRuntime* rt) {
    if (!rt->empty_blocks.n)
        chunk_new(rt);
    Block* b = vec_pop(&rt->empty_blocks);
    if (rt->empty_blocks.n < rt->returned_blocks) {
        rt->returned_blocks = rt->empty_blocks.n;
        os_mem_use(b, BLOCK_SIZE);
    }
    return b;
}

/**
 * Find or make free cells for size class c; return the head of its free list, never NULL.
 * @param rt (JSRuntime*)
 * @param c (int)
 * @return (void*)
 */
static void* refill(JSRuntime* rt, int c) {
    SizeClass* sc = &rt->sc[c];
    while (sc->sweep_at < sc->n) {
        Block* b = sc->blocks[sc->sweep_at++];
        if (b->unswept)
            sweep_block(rt, sc, b);
        if (sc->free)
            return sc->free;
    }
    Block* b       = pool_take(rt);
    b->cell_size   = class_size[c];
    b->ncells      = (u32)((BLOCK_SIZE - BLOCK_HDR) / b->cell_size);
    b->cls         = (u32)c;
    b->rt          = rt;
    b->unswept     = false;
    b->finalizers  = false;
    char* p        = (char*)b + BLOCK_HDR;
    FreeCell* head = NULL;
    for (u32 i = b->ncells; i-- > 0;) {
        FreeCell* f = (FreeCell*)(p + (size_t)i * b->cell_size);
        f->h.type   = T_FREE;
        f->next     = head;
        head        = f;
        POISON((char*)f + 16, b->cell_size - 16);
    }
    sc->free = head;
    if (sc->n == sc->cap) {
        sc->cap    = sc->cap ? sc->cap * 2 : 8;
        sc->blocks = xreallocarray(sc->blocks, sc->cap, sizeof(Block*));
    }
    sc->blocks[sc->n++] = b;
    sc->sweep_at        = sc->n;
    block_set_add(rt, (u64)(uintptr_t)b >> 16);
    return head;
}

/**
 * Collect unless a collection is running or gc_off forbids it.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void maybe_collect(JSRuntime* rt) {
    if (rt->gc_off || rt->collecting)
        return;
    gc_collect(rt);
}

/**
 * Most cells are so small that a call of memset is the larger part of the work. The barrier keeps
 * the compiler from making it one again.
 * @param p (void*)
 * @param n (size_t)
 * @return (void)
 */
static inline void zero(void* p, size_t n) {
    if (UNLIKELY(n > 256)) {
        memset(p, 0, n);
        return;
    }
    char* c = p;
    for (char* e = c + n; c < e; c += 16) {
        __asm__ volatile("" : "+r"(c));
        memset(c, 0, 16);
    }
}

/**
 * Return a zeroed cell of at least size bytes; may collect first, and aborts when memory is out.
 * @param rt (JSRuntime*)
 * @param size (size_t)
 * @param t (CellType)
 * @return (void*)
 */
void* gc_alloc(JSRuntime* rt, size_t size, CellType t) {
    if (UNLIKELY(rt->alloc_bytes >= rt->gc_trigger))
        maybe_collect(rt);
    if (UNLIKELY(rt->stress) && ++rt->stress_count >= rt->stress) {
        rt->stress_count = 0;
        maybe_collect(rt);
    }
    Cell* c;
    if (LIKELY(size < LARGE_MIN)) {
        int k         = size_to_class[(size + 15) >> 4];
        SizeClass* sc = &rt->sc[k];
        FreeCell* f   = sc->free;
        if (UNLIKELY(!f))
            f = refill(rt, k);
        sc->free = f->next;
        size     = class_size[k];
        UNPOISON(f, size);
        zero(f, size);
        c       = &f->h;
        c->mark = rt->mark;
        if (UNLIKELY(FINALIZED >> t & 1))
            block_of(c)->finalizers = true;
    } else {
        LargeHdr* h = xcalloc(1, sizeof(LargeHdr) + size);
        h->size     = size;
        h->index    = (u32)rt->large.n;
        vec_push(&rt->large, h);
        c       = (Cell*)(h + 1);
        c->mark = rt->mark | MARK_LARGE;
    }
    rt->alloc_bytes += size;
    c->type = (u8)t;
    return c;
}

/**
 * Describe where cells of a size come from to code that takes them off the free list itself; false
 * when only gc_alloc may do that.
 * @param rt (JSRuntime*)
 * @param size (size_t)
 * @param out (GcClass*)
 * @return (bool)
 */
bool gc_class(JSRuntime* rt, size_t size, GcClass* out) {
    if (rt->stress || GC_CHECKED || size >= LARGE_MIN)
        return false;
    u32 k = size_to_class[(size + 15) >> 4];
    *out  = (GcClass){(u32)(offsetof(JSRuntime, sc) + k * sizeof(SizeClass)), class_size[k]};
    return true;
}

/**
 * Count malloc'd bytes owned by cells towards the next collection; negative deltas are ignored.
 * @param rt (JSRuntime*)
 * @param delta (ptrdiff_t)
 * @return (void)
 */
void gc_external(JSRuntime* rt, ptrdiff_t delta) {
    if (delta > 0)
        rt->alloc_bytes += (size_t)delta;
}

/**
 * Tell whether a request fits the memory limit, collecting once if it does not at first.
 * @param rt (JSRuntime*)
 * @param bytes (size_t)
 * @return (bool)
 */
bool gc_fits(JSRuntime* rt, size_t bytes) {
    if (rt->mem_limit == SIZE_MAX)
        return bytes < ((size_t)1 << 36);
    if (rt->live_bytes + rt->alloc_bytes + bytes <= rt->mem_limit)
        return true;
    if (!rt->gc_off && !rt->collecting)
        gc_collect(rt);
    return rt->live_bytes + rt->alloc_bytes + bytes <= rt->mem_limit;
}

/**
 * Make an array with room for cap values, all JS_EMPTY.
 * @param rt (JSRuntime*)
 * @param cap (u32)
 * @return (ValArray*)
 */
ValArray* valarray_new(JSRuntime* rt, u32 cap) {
    ValArray* a = gc_alloc(rt, sizeof(ValArray) + (size_t)cap * 8, T_VALARRAY);
    a->h.aux    = cap;
    return a;
}

/**
 * Return an array of at least cap values with the old contents; large ones are moved, not copied.
 * @param rt (JSRuntime*)
 * @param a (ValArray*)
 * @param cap (u32)
 * @return (ValArray*)
 */
ValArray* valarray_grow(JSRuntime* rt, ValArray* a, u32 cap) {
    u32 oc       = a ? a->h.aux : 0;
    size_t osize = sizeof(ValArray) + (size_t)oc * 8, size = sizeof(ValArray) + (size_t)cap * 8;
    if (cap <= oc)
        return a;
    if (osize >= LARGE_MIN) {
        if (UNLIKELY(rt->alloc_bytes >= rt->gc_trigger))
            maybe_collect(rt);
        LargeHdr* h      = (LargeHdr*)a - 1;
        u32 idx          = h->index;
        h                = xrealloc(h, sizeof(LargeHdr) + size);
        rt->large.p[idx] = h;
        h->size          = size;
        rt->alloc_bytes += size - osize;
        a = (ValArray*)(h + 1);
        memset((char*)a + osize, 0, size - osize);
        a->h.aux = cap;
        return a;
    }
    ValArray* n = valarray_new(rt, cap);
    if (oc)
        memcpy(n->v, a->v, (size_t)oc * 8);
    return n;
}

/**
 * Append a value; past the memory limit the script is stopped at its next interrupt poll.
 * @param rt (JSRuntime*)
 * @param l (JList*)
 * @param v (JSValue)
 * @return (void)
 */
void jlist_push_rt(JSRuntime* rt, JList* l, JSValue v) {
    if (!l->a || l->n == l->a->h.aux) {
        if (l->n >= 4096 && !gc_fits(rt, (size_t)l->n * 8)) {
            rt->out_of_memory = true;
            rt->budget        = 0;
        }
        l->a = valarray_grow(rt, l->a, l->n ? l->n * 2 : 8);
    }
    l->a->v[l->n++] = v;
}

/**
 * Append a value to a list held in a C local.
 * @param cx (JSContext*)
 * @param l (JList*)
 * @param v (JSValue)
 * @return (void)
 */
void jlist_push(JSContext* cx, JList* l, JSValue v) { jlist_push_rt(cx->rt, l, v); }

/**
 * Tell whether the running or last collection reached the cell.
 * @param rt (JSRuntime*)
 * @param c (const void*)
 * @return (bool)
 */
bool gc_is_marked(JSRuntime* rt, const void* c) { return (((const Cell*)c)->mark & 3) == rt->mark; }

/**
 * Tell whether a weakly held value survived the last collection; true for primitives.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_live(JSRuntime* rt, JSValue v) {
    return !js_is_cell(v) || rt->collecting || gc_is_marked(rt, vptr(v));
}

static void weak_key_marked(JSTracer* t, Cell* c);

/**
 * Mark a cell and queue it for tracing, reviving values of weak maps that it is a key of.
 * @param t (JSTracer*)
 * @param c (Cell*)
 * @return (void)
 */
static inline void mark_now(JSTracer* t, Cell* c) {
    if ((c->mark & 3) == t->rt->mark)
        return;
    c->mark = (u8)((c->mark & ~3) | t->rt->mark);
    if (LIKELY(!(c->mark & MARK_LARGE)))
        block_of(c)->live++;
    if (UNLIKELY(c->mark & MARK_WEAKKEY) && t->ephemerons)
        weak_key_marked(t, c);
    if (c->type == T_STRING && !(c->flags & (SF_ROPE | SF_SLICE)))
        return;
    vec_push(&t->stack, c);
}

/**
 * Mark a cell whose contents are held weakly: it survives, and what it refers to is not marked.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void gc_mark_weak_holder(JSTracer* t, void* p) {
    Cell* c = p;
    if ((c->mark & 3) == t->rt->mark)
        return;
    c->mark = (u8)((c->mark & ~3) | t->rt->mark);
    if (!(c->mark & MARK_LARGE))
        block_of(c)->live++;
}

/**
 * Most of the time of a collection is spent waiting for the headers of cells, so each is asked for
 * first and looked at 16 cells later. Hence a cell is only certain to be marked after drain().
 * @param t (JSTracer*)
 * @param p (const void*)
 * @return (void)
 */
void gc_mark_cell(JSTracer* t, const void* p) {
    if (!p)
        return;
    __builtin_prefetch(p, 1);
    Cell **at = &t->ring[t->ring_at++ & 15], *c = *at;
    *at = (Cell*)(uintptr_t)p;
    if (c)
        mark_now(t, c);
}

/**
 * Mark the cell behind a value, if there is one.
 * @param t (JSTracer*)
 * @param v (JSValue)
 * @return (void)
 */
void gc_mark_value(JSTracer* t, JSValue v) {
    if (js_is_cell(v))
        gc_mark_cell(t, vptr(v));
}

/**
 * Keep a value alive; for the trace hooks of host classes.
 * @param t (JSTracer*)
 * @param v (JSValue)
 * @return (void)
 */
void js_trace(JSTracer* t, JSValue v) { gc_mark_value(t, v); }

/**
 * Hash a cell address for the table of pending ephemerons.
 * @param p (const void*)
 * @return (u32)
 */
static u32 cell_hash(const void* p) {
    return (u32)(((u64)(uintptr_t)p >> 4) * 0x9E3779B97F4A7C15ull >> 32);
}

/**
 * Mark the values of all pending weak map entries that have this cell as their key.
 * @param t (JSTracer*)
 * @param c (Cell*)
 * @return (void)
 */
static void weak_key_marked(JSTracer* t, Cell* c) {
    for (u32 i = t->pend_buckets[cell_hash(c) & (t->npend_buckets - 1)]; i;
         i     = t->pend.p[i - 1].next)
        if (t->pend.p[i - 1].key == c)
            gc_mark_value(t, t->pend.p[i - 1].val);
}

/**
 * Remember a weak map entry whose key is not marked yet, so that its value can be marked later.
 * @param t (JSTracer*)
 * @param k (Cell*)
 * @param v (JSValue)
 * @return (void)
 */
static void pend_add(JSTracer* t, Cell* k, JSValue v) {
    if (t->pend.n >= t->npend_buckets) {
        free(t->pend_buckets);
        t->npend_buckets = t->npend_buckets ? t->npend_buckets * 2 : 256;
        t->pend_buckets  = xcalloc(t->npend_buckets, 4);
        for (u32 i = 0; i < t->pend.n; i++) {
            u32* b = &t->pend_buckets[cell_hash(t->pend.p[i].key) & (t->npend_buckets - 1)];
            t->pend.p[i].next = *b;
            *b                = i + 1;
        }
    }
    u32* b = &t->pend_buckets[cell_hash(k) & (t->npend_buckets - 1)];
    vec_push(&t->pend, (PendEph){k, v, *b});
    *b = (u32)t->pend.n;
}

/**
 * Mark every cell in an array of values.
 * @param t (JSTracer*)
 * @param v (const JSValue*)
 * @param n (size_t)
 * @return (void)
 */
static void mark_vals(JSTracer* t, const JSValue* v, size_t n) {
    for (size_t i = 0; i < n; i++)
        gc_mark_value(t, v[i]);
}

static void scan_words(JSTracer* t, const LargeIndex* li, const u64* p, const u64* end);

/**
 * Mark what an object refers to: shape, slots, elements and the fields of its class.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_object(JSTracer* t, JSObject* o) {
    gc_mark_cell(t, o->shape);
    if (o->slots) {
        if (o->h.flags & OF_INLINE)
            mark_vals(t, o->slots, o->h.inline_cap);
        else
            gc_mark_cell(t, VALARRAY_OF(o->slots));
    }
    if (o->elems) {
        if (o->h.flags & OF_SPARSE)
            gc_mark_cell(t, o->elems);
        else
            gc_mark_cell(t, VALARRAY_OF(o->elems));
    }
    const ClassInfo* ci = &js_classes[o->h.cls];
    if (ci->trace)
        ci->trace(t, o);
}

/**
 * Mark what a realm refers to: globals, intrinsics, initial shapes and lexical bindings.
 * @param t (JSTracer*)
 * @param cx (JSContext*)
 * @return (void)
 */
static void trace_realm(JSTracer* t, JSContext* cx) {
    gc_mark_cell(t, cx->global);
    gc_mark_value(t, cx->global_this);
    mark_vals(t, cx->in, I_COUNT);
    Shape** sh = &cx->sh_object;
    for (int i = 0; i < 10; i++)
        gc_mark_cell(t, sh[i]);
    gc_mark_cell(t, cx->lex);
}

/**
 * Mark what a script refers to, the names in functions that are not compiled yet included.
 * @param t (JSTracer*)
 * @param s (const Script*)
 * @return (void)
 */
static void trace_script(JSTracer* t, const Script* s) {
    gc_mark_cell(t, s->cx);
    gc_mark_value(t, s->mod);
    gc_mark_cell(t, s->referrer);
    gc_mark_cell(t, s->origin);
    preparse_trace(t, s);
}

/**
 * Mark what a reaction of a promise refers to.
 * @param t (JSTracer*)
 * @param r (Reaction*)
 * @return (void)
 */
static void trace_reaction(JSTracer* t, Reaction* r) {
    gc_mark_cell(t, r->next);
    gc_mark_cell(t, r->co);
    gc_mark_value(t, r->on_ok);
    gc_mark_value(t, r->on_err);
    gc_mark_value(t, r->promise);
    gc_mark_value(t, r->resolve);
    gc_mark_value(t, r->reject);
}

/**
 * Mark what the description of a scope refers to.
 * @param t (JSTracer*)
 * @param s (const ScopeInfo*)
 * @return (void)
 */
static void trace_scope(JSTracer* t, const ScopeInfo* s) {
    gc_mark_cell(t, s->parent);
    for (u32 i = 0; i < s->n; i++)
        gc_mark_value(t, s->v[i].name);
}

/**
 * Mark everything a cell refers to directly.
 * @param t (JSTracer*)
 * @param c (Cell*)
 * @return (void)
 */
static void trace_cell(JSTracer* t, Cell* c) {
    switch ((CellType)c->type) {
    case T_STRING: {
        JSString* s = (JSString*)c;
        if (c->flags & SF_ROPE) {
            gc_mark_cell(t, s->left);
            gc_mark_cell(t, s->right);
        } else if (c->flags & SF_SLICE)
            gc_mark_cell(t, s->base);
        break;
    }
    case T_SYMBOL:
        gc_mark_value(t, ((JSSymbol*)c)->desc);
        break;
    case T_OBJECT:
        trace_object(t, (JSObject*)c);
        break;
    case T_SHAPE: {
        Shape* s = (Shape*)c;
        gc_mark_value(t, s->proto);
        gc_mark_cell(t, s->parent);
        gc_mark_cell(t, s->table);
        if (s->last)
            gc_mark_value(t, PROP_KEY(s->last));
        break;
    }
    case T_PROPTABLE: {
        PropTable* p = (PropTable*)c;
        for (u32 i = 0; i < p->count; i++)
            gc_mark_value(t, PROP_KEY(p->props[i]));
        gc_mark_cell(t, p->names);
        break;
    }
    case T_REGS:
        scan_words(t, &t->large, ((ValArray*)c)->v, ((ValArray*)c)->v + c->aux);
        break;
    case T_VALARRAY:
        mark_vals(t, ((ValArray*)c)->v, c->aux);
        break;
    case T_ACCESSOR:
        gc_mark_value(t, ((Accessor*)c)->get);
        gc_mark_value(t, ((Accessor*)c)->set);
        break;
    case T_CODE: {
        FnCode* f = (FnCode*)c;
        gc_mark_value(t, f->name);
        gc_mark_value(t, f->inferred);
        gc_mark_cell(t, f->script);
        gc_mark_cell(t, f->outer);
        if (f->consts)
            mark_vals(t, f->consts, f->nconsts);
        for (u32 i = 0; i < f->nics; i++)
            gc_mark_value(t, f->ics[i].key);
        jit_trace(t, f);
        vec_push(&t->codes, f);
        break;
    }
    case T_ENV:
        gc_mark_cell(t, ((Env*)c)->parent);
        mark_vals(t, ((Env*)c)->v, c->aux);
        break;
    case T_BOX:
        gc_mark_value(t, ((Box*)c)->v);
        gc_mark_value(t, ((Box*)c)->name);
        break;
    case T_SCRIPT:
        trace_script(t, (Script*)c);
        break;
    case T_SCOPEINFO:
        trace_scope(t, (const ScopeInfo*)c);
        break;
    case T_SPARSE: {
        Sparse* s = (Sparse*)c;
        for (u32 i = 0; i < s->cap; i++)
            gc_mark_value(t, s->e[i].v);
        break;
    }
    case T_FRAME: {
        Coroutine* co = (Coroutine*)c;
        gc_mark_cell(t, co->code);
        gc_mark_cell(t, co->fn);
        gc_mark_cell(t, co->regs);
        gc_mark_cell(t, co->cx);
        gc_mark_value(t, co->this_val);
        gc_mark_value(t, co->new_target);
        gc_mark_value(t, co->promise);
        gc_mark_value(t, co->gen);
        break;
    }
    case T_REACTION:
        trace_reaction(t, (Reaction*)c);
        break;
    case T_HASH: {
        HashTab* h = (HashTab*)c;
        gc_mark_cell(t, h->next_tab);
        for (u32 i = 0; h->e && i < h->used; i++)
            if (h->e[i].key) {
                gc_mark_value(t, h->e[i].key);
                gc_mark_value(t, h->e[i].val);
            }
        break;
    }
    case T_REALM:
        trace_realm(t, (JSContext*)c);
        break;
    case T_MODULE:
        jm_trace(t, c);
        break;
    case T_BIGINT:
    case T_FREE:
    case T_COUNT:
        break;
    }
}

/**
 * Trace until no marked cell is left untraced and the prefetch ring is empty.
 * @param t (JSTracer*)
 * @return (void)
 */
static void drain(JSTracer* t) {
    for (bool more = true; more;) {
        while (t->stack.n)
            trace_cell(t, vec_pop(&t->stack));
        more = false;
        for (int i = 0; i < 16; i++) {
            Cell* c = t->ring[i];
            if (!c)
                continue;
            t->ring[i] = NULL;
            more       = true;
            mark_now(t, c);
        }
    }
}

/**
 * Return the first slot to probe for a native pointer.
 * @param rt (const JSRuntime*)
 * @param p (u64)
 * @return (u32)
 */
static u32 native_hash(const JSRuntime* rt, u64 p) {
    return (u32)((p >> 4) * 0x9E3779B97F4A7C15ull >> 32) & (rt->native_cap - 1);
}

/**
 * Register a struct whose first member is its owner's value, for the stack scan.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void js_note_native(JSRuntime* rt, void* p) {
    if (rt->nnatives * 2 >= rt->native_cap) {
        u32 oc      = rt->native_cap;
        void** old  = rt->natives;
        rt->natives = xcalloc(rt->native_cap = oc ? oc * 2 : 256, sizeof *old);
        for (u32 k = 0; k < oc; k++)
            if (old[k]) {
                u32 i = native_hash(rt, (u64)(uintptr_t)old[k]);
                while (rt->natives[i])
                    i = (i + 1) & (rt->native_cap - 1);
                rt->natives[i] = old[k];
            }
        free(old);
    }
    u32 i = native_hash(rt, (u64)(uintptr_t)p);
    while (rt->natives[i])
        i = (i + 1) & (rt->native_cap - 1);
    rt->natives[i] = p;
    rt->nnatives++;
    const u64 at  = (u64)(uintptr_t)p;
    rt->native_lo = rt->native_lo ? MIN(rt->native_lo, at) : at;
    rt->native_hi = MAX(rt->native_hi, at + NATIVE_REACH);
}

/**
 * Remove a pointer given to js_note_native; unknown pointers are ignored.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void js_forget_native(JSRuntime* rt, void* p) {
    if (!rt->native_cap)
        return;
    u32 mask = rt->native_cap - 1, i = native_hash(rt, (u64)(uintptr_t)p);
    while (rt->natives[i] && rt->natives[i] != p)
        i = (i + 1) & mask;
    if (!rt->natives[i])
        return;
    rt->nnatives--;
    for (u32 j = i;;) {
        rt->natives[i] = NULL;
        for (;;) {
            j = (j + 1) & mask;
            if (!rt->natives[j])
                return;
            u32 h = native_hash(rt, (u64)(uintptr_t)rt->natives[j]);
            if (i <= j ? h <= i || h > j : h <= i && h > j)
                break;
        }
        rt->natives[i] = rt->natives[j];
        i              = j;
    }
}

/**
 * Order pointers by address, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_ptr(const void* a, const void* b) {
    uintptr_t x = (uintptr_t)*(void* const*)a, y = (uintptr_t)*(void* const*)b;
    return x < y ? -1 : x > y;
}

/**
 * Mark the owner of the noted struct that a word points to or into. A compiler may keep nothing but
 * the address of a field while a function goes on with its struct.
 * @param t (JSTracer*)
 * @param w (u64)
 * @return (bool) false when there is none
 */
static bool mark_native(JSTracer* t, u64 w) {
    const JSRuntime* rt = t->rt;
    if (!rt->nnatives || w < rt->native_lo || w >= rt->native_hi)
        return false;
    w &= ~15ull;
    for (u64 at = w; w - at < NATIVE_REACH && at >= rt->native_lo; at -= 16)
        for (u32 i = native_hash(rt, at); rt->natives[i]; i = (i + 1) & (rt->native_cap - 1))
            if ((u64)(uintptr_t)rt->natives[i] == at) {
                gc_mark_value(t, *(const JSValue*)rt->natives[i]);
                return true;
            }
    return false;
}

/**
 * Mark the cell a word points to or into, if it is a heap address at all.
 * @param t (JSTracer*)
 * @param li (const LargeIndex*)
 * @param w (u64)
 * @return (void)
 */
static void mark_ambiguous(JSTracer* t, const LargeIndex* li, u64 w) {
    if (w >> 48 || w < 4096)
        return;
    JSRuntime* rt = t->rt;
    if (block_set_has(rt, w >> 16)) {
        Block* b = (Block*)(uintptr_t)(w & ~(u64)(BLOCK_SIZE - 1));
        u64 off  = w & (BLOCK_SIZE - 1);
        if (off < BLOCK_HDR)
            return;
        u64 i = (off - BLOCK_HDR) / b->cell_size;
        if (i >= b->ncells)
            return;
        Cell* c = (Cell*)((char*)b + BLOCK_HDR + i * b->cell_size);
        if (c->type != T_FREE)
            gc_mark_cell(t, c);
        return;
    }
    if (mark_native(t, w))
        return;
    if (!li->n || w < (u64)(uintptr_t)li->p[0])
        return;
    size_t lo = 0, hi = li->n;
    while (hi - lo > 1) {
        size_t m = (lo + hi) / 2;
        if ((u64)(uintptr_t)li->p[m] <= w)
            lo = m;
        else
            hi = m;
    }
    LargeHdr* h = li->p[lo];
    if (w < (u64)(uintptr_t)(h + 1) + h->size)
        gc_mark_cell(t, h + 1);
}

/**
 * Treat every word in [p, end) as a possible pointer into the heap.
 * @param t (JSTracer*)
 * @param li (const LargeIndex*)
 * @param p (const u64*)
 * @param end (const u64*)
 * @return (void)
 */
__attribute__((no_sanitize("address", "undefined"), noinline)) static void
scan_words(JSTracer* t, const LargeIndex* li, const u64* p, const u64* end) {
    for (; p < end; p++) {
        u64 w = *p;
        mark_ambiguous(t, li, w);
    }
}

/**
 * Mark what the registers and the C stack of this thread may refer to.
 * @param t (JSTracer*)
 * @param li (const LargeIndex*)
 * @return (void)
 */
__attribute__((noinline)) static void scan_stack(JSTracer* t, const LargeIndex* li) {
    jmp_buf jb;
    memset(&jb, 0, sizeof jb);
    setjmp(jb);
    char *low, *base;
    os_stack_bounds(&low, &base);
    const u64* top = (const u64*)((uintptr_t)__builtin_frame_address(0) & ~(uintptr_t)7);
    scan_words(t, li, (const u64*)(uintptr_t)&jb,
               (const u64*)((uintptr_t)&jb + (sizeof jb & ~(size_t)7)));
    scan_words(t, li, top, (const u64*)(uintptr_t)base);
}

/**
 * Mark values of weak map entries whose keys are alive, until nothing new is reached.
 * @param t (JSTracer*)
 * @return (void)
 */
static void scan_weakmaps(JSTracer* t) {
    size_t done      = 0;
    t->ephemerons    = true;
    t->npend_buckets = 256;
    t->pend_buckets  = xcalloc(256, 4);
    do {
        for (; done < t->weakmaps.n; done++) {
            JSWeakMap* m = t->weakmaps.p[done];
            for (u32 i = 0; i < m->cap; i++) {
                Cell* k = m->e[i].key;
                if ((uintptr_t)k <= 1)
                    continue;
                if (gc_is_marked(t->rt, k))
                    gc_mark_value(t, m->e[i].val);
                else if (js_is_cell(m->e[i].val))
                    pend_add(t, k, m->e[i].val);
            }
        }
        drain(t);
    } while (done < t->weakmaps.n);
}

/**
 * Tell whether a value is a cell that marking did not reach.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (bool)
 */
static bool dead_value(JSRuntime* rt, JSValue v) {
    return js_is_cell(v) && !gc_is_marked(rt, vptr(v));
}

/**
 * Job of a FinalizationRegistry: call the cleanup callback argv[0] with the held value argv[1].
 * @param cx (JSContext*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue finreg_job(JSContext* cx, int argc, const JSValue* argv) {
    return jv_call(cx, argv[0], JS_UNDEFINED, 1, argv + 1);
}

/**
 * Registry cells: a ValArray of triples (target, held, token) in v, cleanup callback in v2, count
 * in pos.
 * @param t (JSTracer*)
 * @return (void)
 */
static void process_finregs(JSTracer* t) {
    JSRuntime* rt = t->rt;
    for (size_t i = 0; i < t->finregs.n; i++) {
        JSBoxObj* r = t->finregs.p[i];
        if (!r->v)
            continue;
        ValArray* a = (ValArray*)vptr(r->v);
        u32 w       = 0;
        for (u32 j = 0; j < r->pos; j += 3) {
            if (dead_value(rt, a->v[j])) {
                vec_push(&t->finreg_calls, vcell(r));
                vec_push(&t->finreg_calls, a->v[j + 1]);
                continue;
            }
            if (dead_value(rt, a->v[j + 2]))
                a->v[j + 2] = JS_UNDEFINED;
            if (w != j)
                memmove(&a->v[w], &a->v[j], 24);
            w += 3;
        }
        for (u32 j = w; j < r->pos; j++)
            a->v[j] = JS_EMPTY;
        r->pos = w;
    }
}

/**
 * Clear the references of inline caches, constructors and compiled code to unmarked cells.
 * @param t (JSTracer*)
 * @return (void)
 */
static void sweep_codes(JSTracer* t) {
    JSRuntime* rt = t->rt;
    for (size_t i = 0; i < t->codes.n; i++) {
        FnCode* c = t->codes.p[i];
        for (u32 j = 0; j < c->nics; j++) {
            IC* ic = &c->ics[j];
            if (ic->kind && ((ic->shape && !gc_is_marked(rt, ic->shape)) ||
                             (ic->holder && !gc_is_marked(rt, ic->holder)))) {
                ic->kind   = IC_NONE;
                ic->shape  = IC_DEAD;
                ic->holder = NULL;
            }
        }
        if (c->ctor_shape && !gc_is_marked(rt, c->ctor_shape))
            c->ctor_shape = NULL, c->ctor_head = 0;
        if (c->jit)
            jit_sweep(rt, c);
    }
}

/**
 * Forget which functions calls have reached when those are unmarked.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void sweep_sites(JSRuntime* rt) {
    for (u32 i = 0; i < CALL_SITES; i++)
        if (rt->sites[i].code > SITE_VARIOUS && !gc_is_marked(rt, rt->sites[i].code))
            rt->sites[i] = (CallSite){0};
        else if (rt->sites[i].fn && !gc_is_marked(rt, rt->sites[i].fn))
            rt->sites[i].fn = NULL;
}

/**
 * Clear every weak reference to an unmarked cell: maps, refs, inline caches, atoms, shapes, realms.
 * @param t (JSTracer*)
 * @return (void)
 */
static void sweep_weak(JSTracer* t) {
    JSRuntime* rt = t->rt;
    for (size_t i = 0; i < t->weakmaps.n; i++) {
        JSWeakMap* m = t->weakmaps.p[i];
        for (u32 j = 0; j < m->cap; j++) {
            Cell* k = m->e[j].key;
            if ((uintptr_t)k > 1 && !gc_is_marked(rt, k)) {
                m->e[j].key = (Cell*)1;
                m->e[j].val = 0;
                m->live--;
            }
        }
    }
    for (size_t i = 0; i < t->weakrefs.n; i++)
        if (dead_value(rt, t->weakrefs.p[i]->v))
            t->weakrefs.p[i]->v = JS_UNDEFINED;
    for (JSWeak* w = rt->weaks; w; w = w->next)
        if (dead_value(rt, w->v))
            w->v = JS_UNDEFINED;
    sweep_codes(t);
    sweep_sites(rt);
    memset(rt->lookup, 0, LOOKUP_CACHE * sizeof(LookupEnt));
    memset(rt->keys, 0, KEY_CACHE * sizeof(KeyEnt));
    u32 live = 0;
    for (u32 i = 0; i < rt->atoms_cap; i++) {
        JSString* s = rt->atoms_tab[i];
        if ((uintptr_t)s <= 1)
            continue;
        if (gc_is_marked(rt, s))
            live++;
        else
            rt->atoms_tab[i] = (JSString*)1;
    }
    rt->atoms_n = live;
    jshape_sweep(rt);
    JSContext** pp = &rt->contexts;
    while (*pp) {
        if (gc_is_marked(rt, *pp))
            pp = &(*pp)->next_ctx;
        else
            *pp = (*pp)->next_ctx;
    }
}

/**
 * Mark all roots: C stack, VM stack and frames, root slots, realms, atoms and queued jobs.
 * @param t (JSTracer*)
 * @param all_dead (bool)
 * @return (void)
 */
static void mark_roots(JSTracer* t, bool all_dead) {
    JSRuntime* rt = t->rt;
    if (all_dead)
        return;
    t->large            = (LargeIndex){xmalloc((rt->large.n + 1) * sizeof(void*)), rt->large.n};
    const LargeIndex li = t->large;
    if (li.n) {
        memcpy(li.p, rt->large.p, li.n * sizeof(void*));
        qsort(li.p, li.n, sizeof(void*), cmp_ptr);
    }
    scan_stack(t, &li);
    JSValue* top = rt->stack;
    for (Frame* f = rt->frames + 1; f <= rt->fp; f++) {
        if (f->regs + f->code->nregs > top)
            top = f->regs + f->code->nregs;
        gc_mark_cell(t, f->code);
        gc_mark_cell(t, f->fn);
        gc_mark_cell(t, f->co);
        gc_mark_value(t, f->this_val);
        gc_mark_value(t, f->new_target);
    }
    scan_words(t, &li, rt->stack, top);
    if (rt->wasm) {
        scan_words(t, &li, (const u64*)rt->wasm->stack, (const u64*)rt->wasm->top);
        for (u32 i = 0; i < rt->wasm->nframes; i++)
            gc_mark_value(t, rt->wasm->frames[i].inst->obj);
    }
    gc_mark_value(t, rt->exc);
    if (rt->fp == rt->frames && !rt->has_exc) {
        rt->thrown    = JS_UNDEFINED;
        rt->thrown_in = NULL;
    }
    gc_mark_value(t, rt->thrown);
    gc_mark_cell(t, rt->thrown_in);
    for (RootSlot* r = rt->roots; r; r = r->next)
        gc_mark_value(t, r->v);
    for (JSContext* c = rt->contexts; c; c = c->next_ctx)
        if (c->rooted)
            gc_mark_cell(t, c);
    mark_vals(t, rt->atoms, ATOM_COUNT);
    mark_vals(t, rt->char_strs, 256);
    gc_mark_cell(t, rt->empty_str);
    gc_mark_cell(t, rt->symbol_registry);
    gc_mark_cell(t, rt->kept_alive);
    if (rt->debug)
        jd_trace(t, rt);
    for (u32 i = 0; i < rt->job_n; i++) {
        Job* j = &rt->jobs[(rt->job_head + i) & (rt->job_cap - 1)];
        gc_mark_cell(t, j->cx);
        gc_mark_cell(t, j->args);
    }
}

/**
 * Free the unmarked large cells and return the bytes in the others.
 * @param rt (JSRuntime*)
 * @return (size_t)
 */
static size_t sweep_large(JSRuntime* rt) {
    size_t live = 0;
    for (size_t i = 0; i < rt->large.n;) {
        LargeHdr* h = rt->large.p[i];
        Cell* c     = (Cell*)(h + 1);
        if ((c->mark & 3) == rt->mark) {
            live += h->size;
            i++;
            continue;
        }
        finalize(rt, c);
        LargeHdr* last = vec_pop(&rt->large);
        if (last != h) {
            rt->large.p[i] = last;
            last->index    = (u32)i;
        }
        free(h);
    }
    return live;
}

/**
 * Finalize the cells of a block in which nothing is marked and return it to the pool.
 * @param rt (JSRuntime*)
 * @param b (Block*)
 * @return (void)
 */
static void release_block(JSRuntime* rt, Block* b) {
    char* p = (char*)b + BLOCK_HDR;
    for (u32 k = 0; b->finalizers && k < b->ncells; k++, p += b->cell_size) {
        Cell* cell = (Cell*)p;
        if (cell->type != T_FREE) {
            finalize(rt, cell);
            cell->type = T_FREE;
        }
    }
    UNPOISON(b, BLOCK_SIZE);
    vec_push(&rt->empty_blocks, b);
}

/**
 * Release the dead blocks, leave the others to be swept lazily and return their live bytes.
 * @param rt (JSRuntime*)
 * @return (size_t)
 */
static size_t sweep_blocks(JSRuntime* rt) {
    size_t live      = 0;
    bool freed_block = false;
    for (int c = 0; c < NSIZECLASSES; c++) {
        SizeClass* sc = &rt->sc[c];
        sc->free      = NULL;
        u32 kept      = 0;
        for (u32 i = 0; i < sc->n; i++) {
            Block* b = sc->blocks[i];
            live += (size_t)b->live * b->cell_size;
            if (!b->live) {
                release_block(rt, b);
                freed_block = true;
                continue;
            }
            b->unswept         = b->live < b->ncells;
            sc->blocks[kept++] = b;
        }
        sc->n        = kept;
        sc->sweep_at = 0;
    }
    if (freed_block)
        block_set_rebuild(rt);
    return live;
}

/**
 * Decide when to collect next and whether the heap limit is exceeded, given the live bytes.
 * @param rt (JSRuntime*)
 * @param live (size_t)
 * @return (void)
 */
static void set_gc_trigger(JSRuntime* rt, size_t live) {
    rt->live_bytes  = live;
    rt->alloc_bytes = 0;
    rt->gc_trigger  = CLAMP(live, MIN_FRESH, (size_t)256 << 20);
    pool_trim(rt, rt->gc_trigger / BLOCK_SIZE);
    rt->out_of_memory = false;
    if (rt->mem_limit == SIZE_MAX)
        return;
    size_t left       = rt->mem_limit > live ? rt->mem_limit - live : 0;
    rt->gc_trigger    = MIN(rt->gc_trigger, MAX(left, (size_t)4 << 20));
    rt->out_of_memory = live > rt->mem_limit;
    if (rt->out_of_memory)
        rt->budget = 0;
}

/**
 * Queue the FinalizationRegistry callbacks that process_finregs found.
 * @param t (const JSTracer*)
 * @return (void)
 */
static void queue_finreg_calls(const JSTracer* t) {
    JSRuntime* rt = t->rt;
    rt->gc_off++;
    for (size_t i = 0; i < t->finreg_calls.n; i += 2) {
        JSBoxObj* r     = as_box(t->finreg_calls.p[i]);
        JSValue args[2] = {r->v2, t->finreg_calls.p[i + 1]};
        jp_enqueue(r->data, finreg_job, 2, args);
    }
    rt->gc_off--;
}

/**
 * Run a full collection; with all_dead nothing is a root, so every cell is finalized.
 * @param rt (JSRuntime*)
 * @param all_dead (bool)
 * @return (void)
 */
static void collect(JSRuntime* rt, bool all_dead) {
    if (rt->collecting)
        return;
    rt->collecting = true;
    finish_sweep(rt);
    rt->mark ^= 3;
    for (int c = 0; c < NSIZECLASSES; c++)
        for (u32 i = 0; i < rt->sc[c].n; i++)
            rt->sc[c].blocks[i]->live = 0;
    rt->gc_epoch++;
    rt->ext_bytes = 0;
    JSTracer t    = {.rt = rt};
    mark_roots(&t, all_dead);
    drain(&t);
    scan_weakmaps(&t);
    if (!all_dead) {
        process_finregs(&t);
        for (size_t i = 0; i < t.finreg_calls.n; i++)
            gc_mark_value(&t, t.finreg_calls.p[i]);
        drain(&t);
    }
    sweep_weak(&t);
    free(t.large.p);
    vec_free(&t.stack);
    vec_free(&t.codes);
    vec_free(&t.weakmaps);
    vec_free(&t.weakrefs);
    vec_free(&t.finregs);
    vec_free(&t.pend);
    free(t.pend_buckets);
    size_t live = sweep_large(rt);
    live += sweep_blocks(rt);
    set_gc_trigger(rt, live + rt->ext_bytes);
    rt->collecting = false;
    queue_finreg_calls(&t);
    vec_free(&t.finreg_calls);
}

/**
 * Mark now and sweep lazily; does nothing while a collection runs.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void gc_collect(JSRuntime* rt) { collect(rt, false); }

/**
 * Collect and sweep completely, so that all finalizers of dead objects have run on return.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void js_gc(JSRuntime* rt) {
    if (rt->gc_off)
        return;
    gc_collect(rt);
    finish_sweep(rt);
    pool_trim(rt, 0);
}

/**
 * Return the number of collections started so far.
 * @param rt (JSRuntime*)
 * @return (u64)
 */
u64 js_gc_epoch(JSRuntime* rt) { return rt->gc_epoch; }

/**
 * Count memory that an object of the embedder holds outside the heap towards the next collection.
 * @param rt (JSRuntime*)
 * @param bytes (size_t)
 * @return (void)
 */
void js_external(JSRuntime* rt, size_t bytes) { gc_external(rt, (ptrdiff_t)bytes); }

/**
 * Return the bytes in use: live at the last collection plus allocated since.
 * @param rt (JSRuntime*)
 * @return (size_t)
 */
size_t js_heap_used(JSRuntime* rt) { return rt->live_bytes + rt->alloc_bytes; }

/**
 * Return the bytes allocated since the last collection.
 * @param rt (JSRuntime*)
 * @return (size_t)
 */
size_t js_heap_fresh(JSRuntime* rt) { return rt->alloc_bytes; }

/**
 * Finalize every cell and free the whole heap; the runtime must not allocate afterwards.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void gc_heap_free(JSRuntime* rt) {
    collect(rt, true);
    finish_sweep(rt);
    for (size_t i = 0; i < rt->empty_blocks.n; i++)
        UNPOISON(rt->empty_blocks.p[i], BLOCK_SIZE);
    for (size_t i = 0; i < rt->chunks.n; i++)
        os_mem_free(rt->chunks.p[i], BLOCK_SIZE * CHUNK_BLOCKS);
    vec_free(&rt->chunks);
    for (int c = 0; c < NSIZECLASSES; c++)
        free(rt->sc[c].blocks);
    vec_free(&rt->empty_blocks);
    vec_free(&rt->large);
    free(rt->block_set);
    free(rt->natives);
}
