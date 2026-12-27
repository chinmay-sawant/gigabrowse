#include "sync.h"
#include <math.h>
#include <stdio.h>

/**
 * Make a number out of what something is, the same on all devices.
 * @param a (Str)
 * @param b (Str)
 * @param n (u64)
 * @return (u64) never 0
 */
u64 sync_hash(Str a, Str b, u64 n) {
    Buf t = {0};
    buf_puts(&t, a);
    buf_putc(&t, '\n');
    buf_puts(&t, b);
    buf_printf(&t, "\n%llu", (unsigned long long)n);
    const u64 h = stable_hash(buf_str(&t));
    buf_free(&t);
    return h ? h : 1;
}

/**
 * Write the key of a node.
 * @param out (char[32])
 * @param kind (char)
 * @param id (u64)
 * @return (void)
 */
void sync_node_key(char out[32], char kind, u64 id) {
    snprintf(out, 32, "%c:%016llx", kind, (unsigned long long)id);
}

/**
 * Read an id.
 * @param s (Str) hexadecimal digits
 * @return (u64)
 */
static u64 number_of(Str s) {
    u64 v = 0;
    for (size_t i = 0; i < s.n && i < 16 && ch_hex(s.p[i]) >= 0; i++)
        v = v << 4 | (u64)ch_hex(s.p[i]);
    return v;
}

/**
 * Give an id to the nodes that have none, or one that another node has too.
 * @param nodes (SyncNodes*)
 * @param used (Map*) gets the keys of all
 * @param kind (char)
 * @return (void)
 */
static void give_ids(SyncNodes* nodes, Map* used, char kind) {
    char key[32], up[32];
    for (size_t i = 0; i < nodes->n; i++) {
        SyncNode* n = &nodes->p[i];
        sync_node_key(key, kind, n->id);
        if (n->id && map_has(used, str_c(key)))
            n->id = 0;
        if (n->id)
            map_set(used, str_c(key), n);
    }
    for (size_t i = 0; i < nodes->n; i++) {
        SyncNode* n = &nodes->p[i];
        sync_node_key(up, n->folder ? 'f' : 'l', n->up < 0 ? 0 : nodes->p[n->up].id);
        for (u64 k = 0; !n->id; k++) {
            const u64 id = sync_hash(str_c(up), n->what, k);
            sync_node_key(key, kind, id);
            if (map_has(used, str_c(key)))
                continue;
            n->id = id;
            map_set(used, str_c(key), n);
        }
    }
}

/**
 * Mark the longest row of places that already go up, so that as few as possible change.
 * @param pos (const f64*) NAN for those that have none
 * @param n (size_t)
 * @param stays (bool*)
 * @return (void)
 */
static void longest_rise(const f64* pos, size_t n, bool* stays) {
    size_t *last = xcalloc(n + 1, sizeof *last), *prev = xcalloc(n + 1, sizeof *prev), len = 0;
    for (size_t i = 0; i < n; i++) {
        if (isnan(pos[i]))
            continue;
        size_t lo = 0, hi = len;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (pos[last[mid]] < pos[i])
                lo = mid + 1;
            else
                hi = mid;
        }
        prev[i]  = lo ? last[lo - 1] : n;
        last[lo] = i;
        len      = MAX(len, lo + 1);
    }
    for (size_t i = len ? last[len - 1] : n; i < n; i = prev[i])
        stays[i] = true;
    free(last);
    free(prev);
}

/**
 * Give places to what has none, between those that stay.
 * @param pos (f64*) in the order of the list
 * @param n (size_t)
 * @return (void)
 */
static void give_places(f64* pos, size_t n) {
    bool* stays = xcalloc(n + 1, sizeof *stays);
    longest_rise(pos, n, stays);
    bool fits = true;
    for (size_t i = 0; i < n;) {
        if (stays[i]) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < n && !stays[end])
            end++;
        const size_t gap = end - i;
        const f64 step   = !i || end == n ? 1 : (pos[end] - pos[i - 1]) / (f64)(gap + 1);
        const f64 from   = i ? pos[i - 1] : end < n ? pos[end] - (f64)gap - 1 : 0;
        for (size_t k = 0; k < gap; k++)
            pos[i + k] = from + step * (f64)(k + 1);
        i = end;
    }
    for (size_t i = 1; i < n; i++)
        fits &= pos[i - 1] < pos[i];
    for (size_t i = 0; !fits && i < n; i++)
        pos[i] = (f64)(i + 1);
    free(stays);
}

/**
 * Read what the record of a node says about its place.
 * @param l (const SyncLog*)
 * @param kind (char)
 * @param n (const SyncNode*)
 * @param up (u64) the folder it is in now
 * @return (f64) NAN when it was not there before
 */
static f64 place_of(const SyncLog* l, char kind, const SyncNode* n, u64 up) {
    char key[32];
    sync_node_key(key, kind, n->id);
    const SyncRec* r = sync_find(l, key);
    Buf hold         = {0};
    Str f[SYNC_NODE_FIELDS];
    f64 pos = NAN;
    if (r && (!r->dead || n->still)) {
        sync_fields(r, &hold, f, SYNC_NODE_FIELDS);
        if (n->still || number_of(f[NODE_UP]) == up)
            pos = to_num(f[NODE_POS]);
    }
    buf_free(&hold);
    return pos;
}

/**
 * Note a node.
 * @param l (SyncLog*)
 * @param kind (char)
 * @param n (const SyncNode*)
 * @param up (u64)
 * @param pos (f64)
 * @return (void)
 */
static void put_node(SyncLog* l, char kind, const SyncNode* n, u64 up, f64 pos) {
    char key[32], in[24], at[32];
    Buf val = {0};
    sync_node_key(key, kind, n->id);
    snprintf(in, sizeof in, "%llx", (unsigned long long)up);
    snprintf(at, sizeof at, "%.17g", pos);
    sync_value(&val, SYNC_NODE_FIELDS,
               (Str[]){n->folder ? S("1") : S("0"), str_c(in), str_c(at), n->what, n->f[0], n->f[1],
                       n->f[2], n->f[3]});
    sync_put(l, key, buf_str(&val));
    buf_free(&val);
}

/**
 * Bring the records up to date with a list: what is new, was changed, moved or is gone.
 * @param l (SyncLog*)
 * @param kind (char) the first letter of their keys
 * @param nodes (SyncNodes*) those without an id get one
 * @return (void)
 */
void sync_tree_note(SyncLog* l, char kind, SyncNodes* nodes) {
    Map used       = {0};
    const size_t n = nodes->n;
    give_ids(nodes, &used, kind);
    size_t *first = xcalloc(n + 1, sizeof *first), *next = xcalloc(n + 1, sizeof *next),
           *group = xcalloc(n + 1, sizeof *group);
    f64* pos      = xcalloc(n + 1, sizeof *pos);
    for (size_t i = n; i-- > 0;) {
        const size_t up = (size_t)(nodes->p[i].up + 1);
        next[i]         = first[up];
        first[up]       = i + 1;
    }
    for (size_t up = 0; up <= n; up++) {
        const u64 in = up ? nodes->p[up - 1].id : 0;
        size_t k     = 0;
        for (size_t i = first[up]; i; i = next[i - 1]) {
            group[k] = i - 1;
            pos[k++] = place_of(l, kind, &nodes->p[i - 1], in);
        }
        if (!k || !nodes->p[group[0]].still)
            give_places(pos, k);
        else
            for (size_t i = 0; i < k; i++)
                pos[i] = isnan(pos[i]) ? (f64)(i + 1) : pos[i];
        for (size_t i = 0; i < k; i++)
            put_node(l, kind, &nodes->p[group[i]], in, pos[i]);
    }
    for (size_t i = 0; i < l->recs.n; i++)
        if (l->recs.p[i]->key[0] == kind && !map_has(&used, str_c(l->recs.p[i]->key)))
            sync_kill(l, l->recs.p[i]);
    free(first);
    free(next);
    free(group);
    free(pos);
    map_free(&used);
}

/**
 * Order nodes by place, those at the same one by id.
 * @param pa (const void*) SyncLeaf*
 * @param pb (const void*)
 * @return (int)
 */
static int by_place(const void* pa, const void* pb) {
    const SyncLeaf *a = pa, *b = pb;
    if (a->pos != b->pos)
        return a->pos < b->pos ? -1 : 1;
    return a->id < b->id ? -1 : a->id > b->id;
}

typedef struct Walk {
    SyncTree* from;
    size_t *first, *next;
    bool* seen;
    SyncTree out;
} Walk;

/**
 * Append a node and all that is in it. Folders deeper than any list goes are left for later: they
 * are taken for those that go round in circles.
 * @param w (Walk*)
 * @param i (size_t) in w->from
 * @param in (int) index of its folder in the result
 * @param depth (int)
 * @return (void)
 */
static void walk(Walk* w, size_t i, int in, int depth) {
    enum { DEEPEST = 64 };

    if (w->seen[i])
        return;
    w->seen[i]   = true;
    SyncLeaf x   = w->from->all.p[i];
    x.in         = in;
    const int at = (int)w->out.all.n;
    vec_push(&w->out.all, x);
    for (size_t k = w->first[i + 1]; k; k = w->next[k - 1])
        if (depth < DEEPEST || !w->from->all.p[k - 1].folder)
            walk(w, k - 1, at, depth + 1);
}

/**
 * Read the records of a kind that are there, with deleted folders, into a list in no order.
 * @param l (const SyncLog*)
 * @param kind (char)
 * @param t (SyncTree*)
 * @return (void)
 */
static void read_nodes(const SyncLog* l, char kind, SyncTree* t) {
    size_t need = 1;
    for (size_t i = 0; i < l->recs.n; i++)
        need += l->recs.p[i]->key[0] == kind ? l->recs.p[i]->val.n + 1 : 0;
    buf_reserve(&t->hold, need);
    for (size_t i = 0; i < l->recs.n; i++) {
        SyncRec* r = l->recs.p[i];
        if (r->key[0] != kind || r->key[1] != ':' || !r->val.n)
            continue;
        Buf line = {.p = t->hold.p + t->hold.n, .n = r->val.n};
        buf_puts(&t->hold, buf_str(&r->val));
        buf_putc(&t->hold, 0);
        Str f[SYNC_NODE_FIELDS] = {0};
        size_t pos              = 0;
        const int n             = next_rec(&line, &pos, f, SYNC_NODE_FIELDS);
        SyncLeaf x              = {.rec = r, .folder = str_eq(f[NODE_FOLDER], S("1")), .in = -1};
        if (n <= NODE_WHAT || (r->dead && !x.folder))
            continue;
        x.id   = number_of(str_c(r->key + 2));
        x.up   = number_of(f[NODE_UP]);
        x.pos  = to_num(f[NODE_POS]);
        x.what = f[NODE_WHAT];
        for (int k = 0; k < (int)ARRAY_LEN(x.f); k++)
            x.f[k] = NODE_VAL + k < n ? f[NODE_VAL + k] : S("");
        vec_push(&t->all, x);
    }
}

/**
 * Leave out the deleted folders that nothing is in. One with something in it stays: what was put
 * there on one device while another deleted it is not to be lost.
 * @param t (SyncTree*) in its final order
 * @return (void)
 */
static void drop_deleted(SyncTree* t) {
    const size_t n = t->all.n;
    bool* need     = xcalloc(n + 1, sizeof *need);
    int* to        = xcalloc(n + 1, sizeof *to);
    size_t left    = 0;
    for (size_t i = n; i-- > 0;) {
        need[i] |= !t->all.p[i].rec->dead;
        if (need[i] && t->all.p[i].in >= 0)
            need[t->all.p[i].in] = true;
    }
    for (size_t i = 0; i < n; i++) {
        if (!need[i])
            continue;
        SyncLeaf x       = t->all.p[i];
        x.in             = x.in < 0 ? -1 : to[x.in];
        to[i]            = (int)left;
        t->all.p[left++] = x;
    }
    t->all.n = left;
    free(need);
    free(to);
}

/**
 * List the nodes of a kind in their order, folders before what is in them. Folders that two devices
 * put into each other are taken apart the same way everywhere.
 * @param l (const SyncLog*)
 * @param kind (char)
 * @param out (SyncTree*) empty; free it with sync_tree_free
 * @return (void)
 */
void sync_tree_list(const SyncLog* l, char kind, SyncTree* out) {
    read_nodes(l, kind, out);
    const size_t n = out->all.n;
    if (n)
        qsort(out->all.p, n, sizeof *out->all.p, by_place);
    Walk w = {.from  = out,
              .first = xcalloc(n + 1, sizeof *w.first),
              .next  = xcalloc(n + 1, sizeof *w.next),
              .seen  = xcalloc(n + 1, sizeof *w.seen)};
    Map ix = {0};
    for (size_t i = 0; i < n; i++)
        map_set(&ix, str_c(out->all.p[i].rec->key), (void*)(i + 1));
    for (size_t i = n; i-- > 0;) {
        char key[32];
        sync_node_key(key, kind, out->all.p[i].up);
        size_t up   = (size_t)map_get(&ix, str_c(key));
        up          = up && out->all.p[up - 1].folder ? up : 0;
        w.next[i]   = w.first[up];
        w.first[up] = i + 1;
    }
    for (size_t k = w.first[0]; k; k = w.next[k - 1])
        walk(&w, k - 1, -1, 0);
    for (;;) {
        size_t least = n;
        for (size_t i = 0; i < n; i++)
            if (!w.seen[i] && out->all.p[i].folder &&
                (least == n || out->all.p[i].id < out->all.p[least].id))
                least = i;
        if (least == n)
            break;
        walk(&w, least, -1, 0);
    }
    vec_free(&out->all);
    out->all.p   = w.out.all.p;
    out->all.n   = w.out.all.n;
    out->all.cap = w.out.all.cap;
    drop_deleted(out);
    free(w.first);
    free(w.next);
    free(w.seen);
    map_free(&ix);
}

/**
 * Free a list.
 * @param t (SyncTree*)
 * @return (void)
 */
void sync_tree_free(SyncTree* t) {
    vec_free(&t->all);
    buf_free(&t->hold);
}
