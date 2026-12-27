#include "genlib.h"

enum { N = 0x110000, SHIFT = 7, BLOCK = 1 << SHIFT };

static const char *data_dir, *out_dir;

/**
 * Return dir/file as a new path.
 * @param dir (const char*)
 * @param file (const char*)
 * @return (const char*)
 */
static const char* in_dir(const char* dir, const char* file) {
    return arena_printf(&(Arena){0}, "%s/%s", dir, file).p;
}

/**
 * Return the rest of the first line that starts with prefix.
 * @param text (Str)
 * @param prefix (Str)
 * @return (Str)
 */
static Str line_after(Str text, Str prefix) {
    Split s = gen_split(text);
    for (Str l; gen_line(&s, &l);)
        if (str_starts(l, prefix))
            return str_trim(str_sub(l, prefix.n, l.n));
    panic("no line starts with %.*s", STR_ARG(prefix));
}

/**
 * Return the index of s in a list of names, or -1.
 * @param names (const char* const*)
 * @param n (int)
 * @param s (Str)
 * @return (int)
 */
static int index_in(const char* const* names, int n, Str s) {
    for (int i = 0; i < n; i++)
        if (str_eq(s, str_c(names[i])))
            return i;
    return -1;
}

typedef struct Prop {
    u8 status, bidi, jt, flags;
} Prop;

typedef struct Mapping {
    u32 cp[20];
    int n;
} Mapping;

typedef struct Run {
    u32 first, count, stride, len;
    i64 val;
} Run;

typedef VEC(Prop) Combos;
typedef VEC(const u8*) Blocks;
typedef VEC(Run) Runs;

/**
 * OR into (or set) one byte of the properties for each code point whose value is in names.
 * @param file (const char*)
 * @param props (Prop*)
 * @param field (size_t)
 * @param names (const char* const*)
 * @param values (const u8*)
 * @param n (int)
 * @return (void)
 */
static void load(const char* file, Prop* props, size_t field, const char* const* names,
                 const u8* values, int n) {
    Split s = gen_split(gen_read(in_dir(data_dir, file)));
    for (UcdRow r; ucd_next(&s, &r);) {
        int i = index_in(names, n, r.f[1]);
        if (i < 0)
            continue;
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        for (u32 c = lo; c <= hi; c++)
            ((u8*)&props[c])[field] |= values[i];
    }
}

/**
 * Read IdnaMappingTable.txt: the status of every code point and what the mapped ones become.
 * @param table (Str)
 * @param props (Prop*)
 * @param map (Mapping*)
 * @return (void)
 */
static void read_mapping(Str table, Prop* props, Mapping* map) {
    static const char* const STATUS[] = {"valid", "deviation", "mapped", "ignored", "disallowed"};
    static const u8 STATUS_VAL[]      = {0, 0, 1, 2, 3};
    for (u32 c = 0; c < N; c++)
        props[c].status = 3;
    Split s = gen_split(table);
    for (UcdRow r; ucd_next(&s, &r);) {
        int st = index_in(STATUS, ARRAY_LEN(STATUS), r.f[1]);
        if (st < 0)
            panic("unknown status %.*s", STR_ARG(r.f[1]));
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        for (u32 c = lo; c <= hi; c++) {
            props[c].status = STATUS_VAL[st];
            if (STATUS_VAL[st] == 1 &&
                !(map[c].n = ucd_seq(r.f[2], map[c].cp, ARRAY_LEN(map[c].cp))))
                panic("U+%04X maps to nothing", c);
        }
    }
}

/**
 * Read what label validation needs: bidi class, joining type, combining marks and viramas.
 * @param props (Prop*)
 * @return (void)
 */
static void read_validity(Prop* props) {
    static const char* const BIDI[] = {"other", "L",  "R",  "AL", "AN", "EN",
                                       "ES",    "CS", "ET", "ON", "BN", "NSM"};
    static const u8 BIDI_VAL[]      = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    static const char *const JT[] = {"L", "R", "D", "T"}, *const MARKS[] = {"Mn", "Mc", "Me"},
                             *const VIRAMA[] = {"9"};
    static const u8 JT_VAL[] = {1, 2, 3, 4}, MARKS_VAL[] = {1, 1, 1}, VIRAMA_VAL[] = {2};
    load("DerivedBidiClass.txt", props, offsetof(Prop, bidi), BIDI, BIDI_VAL, ARRAY_LEN(BIDI));
    load("DerivedJoiningType.txt", props, offsetof(Prop, jt), JT, JT_VAL, ARRAY_LEN(JT));
    load("DerivedGeneralCategory.txt", props, offsetof(Prop, flags), MARKS, MARKS_VAL,
         ARRAY_LEN(MARKS));
    load("DerivedCombiningClass.txt", props, offsetof(Prop, flags), VIRAMA, VIRAMA_VAL,
         ARRAY_LEN(VIRAMA));
}

/**
 * Collect the distinct records of props in combos and return the index of each code point's.
 * @param props (const Prop*)
 * @param combos (Combos*)
 * @return (u8*)
 */
static u8* number_props(const Prop* props, Combos* combos) {
    u8* ids = xmalloc(N);
    for (u32 c = 0; c < N; c++) {
        Prop k   = props[c].status ? (Prop){.status = props[c].status} : props[c];
        size_t i = 0;
        while (i < combos->n && memcmp(&combos->p[i], &k, sizeof k))
            i++;
        if (i == combos->n)
            vec_push(combos, k);
        if (i > 255)
            panic("too many property combinations");
        ids[c] = (u8)i;
    }
    return ids;
}

/**
 * Cut ids into blocks, each distinct one once, and return how many entries of stage1 are needed.
 * @param ids (const u8*)
 * @param blocks (Blocks*)
 * @param stage1 (u32*)
 * @return (size_t)
 */
static size_t share_blocks(const u8* ids, Blocks* blocks, u32* stage1) {
    Map seen  = {0};
    size_t n1 = N / BLOCK;
    for (u32 i = 0; i < N / BLOCK; i++) {
        Str b     = str_n((const char*)ids + i * BLOCK, BLOCK);
        size_t id = (size_t)map_get(&seen, b);
        if (!id) {
            vec_push(blocks, ids + i * BLOCK);
            map_set(&seen, b, (void*)(id = blocks->n));
        }
        stage1[i] = (u32)id - 1;
    }
    while (n1 > 1 && stage1[n1 - 2] == stage1[N / BLOCK - 1])
        n1--;
    return n1;
}

/**
 * Return the run for the mapping of c to several code points, whose UTF-8 goes to pool.
 * @param c (u32)
 * @param m (const Mapping*)
 * @param pool (Buf*)
 * @return (Run)
 */
static Run pooled_run(u32 c, const Mapping* m, Buf* pool) {
    Buf u = {0};
    for (int i = 0; i < m->n; i++)
        buf_put_cp(&u, m->cp[i]);
    ptrdiff_t off = str_find(buf_str(pool), buf_str(&u));
    if (off < 0) {
        off = (ptrdiff_t)pool->n;
        buf_puts(pool, buf_str(&u));
    }
    return (Run){c, 1, 1, (u32)u.n, off};
}

/**
 * Return the longest run from c of mappings with one constant delta, at stride 1 or 2.
 * @param c (u32)
 * @param map (const Mapping*)
 * @param done (const u8*)
 * @return (Run)
 */
static Run delta_run(u32 c, const Mapping* map, const u8* done) {
    i64 d    = (i64)map[c].cp[0] - c;
    Run best = {c, 1, 1, 0, d};
    for (u32 stride = 1; stride <= 2; stride++) {
        u32 n = 1;
        for (; n < 65535; n++) {
            u32 x = c + n * stride;
            if (x >= N || done[x] || map[x].n != 1 || (i64)map[x].cp[0] - x != d)
                break;
            if (stride == 2 && map[x - 1].n && !done[x - 1])
                break;
        }
        if (n > best.count) {
            best.count  = n;
            best.stride = stride;
        }
    }
    return best;
}

/**
 * Turn all mappings into runs sorted by code point; panics when two of them overlap.
 * @param map (const Mapping*)
 * @param runs (Runs*)
 * @param pool (Buf*)
 * @return (void)
 */
static void make_runs(const Mapping* map, Runs* runs, Buf* pool) {
    u8* done = xcalloc(N, 1);
    for (u32 c = 0; c < N; c++) {
        if (!map[c].n || done[c])
            continue;
        Run r = map[c].n > 1 ? pooled_run(c, &map[c], pool) : delta_run(c, map, done);
        for (u32 i = 0; i < r.count; i++)
            done[c + i * r.stride] = 1;
        vec_push(runs, r);
    }
    for (size_t i = 1; i < runs->n; i++) {
        const Run* a = &runs->p[i - 1];
        if (a->first + (a->count - 1) * a->stride >= runs->p[i].first)
            panic("runs overlap at U+%04X", runs->p[i].first);
    }
}

/**
 * Append the C arrays of the two-stage table of property records.
 * @param o (Buf*)
 * @param combos (const Combos*)
 * @param stage1 (const u32*)
 * @param n1 (size_t)
 * @param blocks (const Blocks*)
 * @return (void)
 */
static void put_stages(Buf* o, const Combos* combos, const u32* stage1, size_t n1,
                       const Blocks* blocks) {
    buf_printf(o, "const IdnaProp idna_props[%zu] = {\n", combos->n);
    for (size_t i = 0; i < combos->n; i++) {
        Prop p = combos->p[i];
        buf_printf(o, "    {%d,%d,%d,%d},\n", p.status, p.bidi, p.jt, p.flags);
    }
    buf_printf(o, "};\nconst size_t idna_stage1_n = %zu;\nconst u16 idna_stage1[%zu] = {\n", n1,
               n1);
    for (size_t i = 0; i < n1; i++)
        buf_printf(o, "%s%u,%s", i % 32 ? "" : "    ", stage1[i],
                   i % 32 == 31 || i + 1 == n1 ? "\n" : "");
    buf_printf(o, "};\nconst u8 idna_stage2[%zu][%d] = {\n", blocks->n, BLOCK);
    for (size_t i = 0; i < blocks->n; i++) {
        static const u8 ZERO[BLOCK];
        buf_puts(o, S("    {"));
        if (!memcmp(blocks->p[i], ZERO, BLOCK))
            buf_putc(o, '0');
        else
            for (int k = 0; k < BLOCK; k++)
                buf_printf(o, "%s%d", k ? "," : "", blocks->p[i][k]);
        buf_puts(o, S("},\n"));
    }
    buf_puts(o, S("};\n"));
}

/**
 * Append the C arrays of the mappings: the runs and the pool of UTF-8 text they point into.
 * @param o (Buf*)
 * @param runs (const Runs*)
 * @param pool (const Buf*)
 * @return (void)
 */
static void put_runs(Buf* o, const Runs* runs, const Buf* pool) {
    buf_printf(o, "const size_t idna_runs_n = %zu;\nconst IdnaRun idna_runs[%zu] = {\n", runs->n,
               runs->n);
    for (size_t i = 0; i < runs->n; i++) {
        Run r = runs->p[i];
        buf_printf(o, "%s{%u,%u,%u,%u,%lld},%s", i % 6 ? " " : "    ", r.first, r.count, r.stride,
                   r.len, (long long)r.val, i % 6 == 5 || i + 1 == runs->n ? "\n" : "");
    }
    buf_printf(o, "};\nconst u8 idna_pool[%zu] = {\n", pool->n);
    for (size_t i = 0; i < pool->n; i++)
        buf_printf(o, "%s%d,%s", i % 32 ? "" : "    ", (u8)pool->p[i],
                   i % 32 == 31 || i + 1 == pool->n ? "\n" : "");
    buf_puts(o, S("};\n"));
}

/**
 * Generate idna_data.c: property tables and mappings for UTS #46.
 * @return (void)
 */
static void idna(void) {
    Prop* props  = xcalloc(N, sizeof *props);
    Mapping* map = xcalloc(N, sizeof *map);
    Str table    = gen_read(in_dir(data_dir, "IdnaMappingTable.txt"));
    read_mapping(table, props, map);
    read_validity(props);

    static u32 stage1[N / BLOCK];
    Combos combos = {0};
    Blocks blocks = {0};
    size_t n1     = share_blocks(number_props(props, &combos), &blocks, stage1);
    Runs runs     = {0};
    Buf pool = {0}, o = {0};
    make_runs(map, &runs, &pool);

    buf_printf(&o,
               "/* Generated by tools/gen_idna.c from IdnaMappingTable.txt and the UCD, version "
               "%.*s. Do not edit. */\n#include \"idna_data.h\"\n",
               STR_ARG(line_after(table, S("# Version:"))));
    put_stages(&o, &combos, stage1, n1, &blocks);
    put_runs(&o, &runs, &pool);
    gen_write(in_dir(out_dir, "idna_data.c"), buf_str(&o));
    printf("idna: %zu props, %zu stage1, %zu blocks, %zu runs, %zu pool bytes\n", combos.n, n1,
           blocks.n, runs.n, pool.n);
}

enum { RULE = 1, WILD = 2, EXC = 4 };
typedef struct Node Node;

struct Node {
    Str label;
    int flags;
    VEC(Node*) kids;
};

/**
 * Encode a label that holds a non-ASCII character by RFC 3492, "xn--" included.
 * @param label (Str)
 * @return (Str)
 */
static Str punycode(Str label) {
    VEC(u32) in = {0};
    Buf o       = {0};
    buf_puts(&o, S("xn--"));
    for (const char *p = label.p, *end = p + label.n; p < end;) {
        u32 c = utf8_next(&p, end);
        vec_push(&in, c);
        if (c < 128)
            buf_putc(&o, (char)ch_lower((int)c));
    }
    u32 basic = (u32)o.n - 4, h = basic, n = 128, delta = 0, bias = 72;
    if (basic)
        buf_putc(&o, '-');
    while (h < in.n) {
        u32 m = UINT32_MAX;
        for (size_t i = 0; i < in.n; i++)
            if (in.p[i] >= n)
                m = MIN(m, in.p[i]);
        delta += (m - n) * (h + 1);
        n = m;
        for (size_t i = 0; i < in.n; i++) {
            if (in.p[i] < n)
                delta++;
            if (in.p[i] != n)
                continue;
            u32 q = delta;
            for (u32 k = 36;; k += 36) {
                u32 t = k <= bias ? 1 : MIN(k - bias, 26u);
                if (q < t)
                    break;
                buf_putc(&o, "abcdefghijklmnopqrstuvwxyz0123456789"[t + (q - t) % (36 - t)]);
                q = (q - t) / (36 - t);
            }
            buf_putc(&o, "abcdefghijklmnopqrstuvwxyz0123456789"[q]);
            delta = h == basic ? delta / 700 : delta / 2;
            delta += delta / (h + 1);
            for (bias = 0; delta > 455; bias += 36)
                delta /= 35;
            bias += 36 * delta / (delta + 38);
            delta = 0;
            h++;
        }
        delta++;
        n++;
    }
    return buf_str(&o);
}

/**
 * Return a label in lower case, as Punycode when it is not ASCII.
 * @param l (Str)
 * @return (Str)
 */
static Str ascii_label(Str l) {
    Buf o = {0};
    for (size_t i = 0; i < l.n; i++) {
        if ((u8)l.p[i] >= 128)
            return punycode(l);
        buf_putc(&o, (char)ch_lower(l.p[i]));
    }
    return buf_str(&o);
}

/**
 * Return the child node with this label, added when it is missing.
 * @param n (Node*)
 * @param label (Str)
 * @return (Node*)
 */
static Node* child(Node* n, Str label) {
    for (size_t i = 0; i < n->kids.n; i++)
        if (str_eq(n->kids.p[i]->label, label))
            return n->kids.p[i];
    Node* k  = xcalloc(1, sizeof *k);
    k->label = label;
    vec_push(&n->kids, k);
    return k;
}

/**
 * Order nodes by label bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_node_label(const void* a, const void* b) {
    return str_cmp((*(Node* const*)a)->label, (*(Node* const*)b)->label);
}

/**
 * Order strings by falling length, then bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int longest_first(const void* a, const void* b) {
    const Str *x = a, *y = b;
    return x->n != y->n ? (x->n < y->n) - (x->n > y->n) : str_cmp(*x, *y);
}

/**
 * Read the rules of the list into a tree of labels, top level first, and return their number.
 * @param text (Str)
 * @param root (Node*)
 * @return (int)
 */
static int read_rules(Str text, Node* root) {
    int rules = 0;
    Split s   = gen_split(text);
    for (Str line; gen_line(&s, &line);) {
        line     = str_trim(line);
        size_t n = 0;
        while (n < line.n && !ch_ws(line.p[n]))
            n++;
        line.n = n;
        if (!n || str_starts(line, S("//")))
            continue;
        rules++;
        int flag = RULE;
        if (line.p[0] == '!') {
            flag = EXC;
            line = str_sub(line, 1, line.n);
        }
        StrVec labels = {0};
        Split sp      = gen_split(line);
        for (Str l; gen_next(&sp, '.', &l);)
            vec_push(&labels, ascii_label(l));
        size_t first = str_eq(labels.p[0], S("*"));
        if (first)
            flag = WILD;
        Node* at = root;
        for (size_t i = labels.n; i-- > first;) {
            if (str_find_ch(labels.p[i], '*') >= 0)
                panic("unsupported rule %.*s", STR_ARG(line));
            at = child(at, labels.p[i]);
        }
        if (at == root)
            panic("a rule without a name");
        at->flags |= flag;
    }
    return rules;
}

/**
 * Append every label of names that pool does not hold yet, the longest first, and sort names so.
 * @param names (StrVec*)
 * @param pool (Buf*)
 * @return (void)
 */
static void pool_labels(StrVec* names, Buf* pool) {
    qsort(names->p, names->n, sizeof *names->p, longest_first);
    for (size_t i = 0; i < names->n; i++)
        if (str_find(buf_str(pool), names->p[i]) < 0)
            buf_puts(pool, names->p[i]);
    if (pool->n >= 1 << 23)
        panic("label pool too large");
}

/**
 * Generate url_psl_data.c: the Public Suffix List as a tree in breadth-first order.
 * @return (void)
 */
static void psl(void) {
    Str text  = gen_read(in_dir(data_dir, "public_suffix_list.dat"));
    Node root = {0};
    int rules = read_rules(text, &root);

    VEC(Node*) nodes  = {0};
    VEC(size_t) first = {0};
    StrVec names      = {0};
    vec_push(&nodes, &root);
    for (size_t i = 0; i < nodes.n; i++) {
        Node* n = nodes.p[i];
        if (n->label.n > 63)
            panic("label too long: %.*s", STR_ARG(n->label));
        vec_push(&names, n->label);
        vec_push(&first, nodes.n);
        if (n->kids.n)
            qsort(n->kids.p, n->kids.n, sizeof *n->kids.p, by_node_label);
        for (size_t k = 0; k < n->kids.n; k++)
            vec_push(&nodes, n->kids.p[k]);
    }
    if (nodes.n > 65535)
        panic("too many nodes");
    Buf pool = {0}, o = {0};
    pool_labels(&names, &pool);

    buf_printf(&o,
               "/* Generated by tools/gen_idna.c from publicsuffix.org's list, version %.*s. Do "
               "not edit. */\n#include \"idna_data.h\"\n"
               "const PslNode psl_nodes[%zu] = {\n",
               STR_ARG(line_after(text, S("// VERSION:"))), nodes.n);
    for (size_t i = 0; i < nodes.n; i++) {
        const Node* n = nodes.p[i];
        buf_printf(&o, "%s{%td,%zu,%d,%zu,%zu},%s", i % 6 ? " " : "    ",
                   str_find(buf_str(&pool), n->label), n->label.n, n->flags,
                   n->kids.n ? first.p[i] : 0, n->kids.n,
                   i % 6 == 5 || i + 1 == nodes.n ? "\n" : "");
    }
    buf_puts(&o, S("};\nconst char psl_pool[] =\n"));
    for (size_t i = 0; i < pool.n; i += 120)
        buf_printf(&o, "    \"%.*s\"\n", STR_ARG(str_sub(buf_str(&pool), i, i + 120)));
    buf_puts(&o, S(";\n"));
    gen_write(in_dir(out_dir, "url_psl_data.c"), buf_str(&o));
    printf("psl: %d rules, %zu nodes, %zu pool bytes\n", rules, nodes.n, pool.n);
}

/**
 * Generate the IDNA and Public Suffix List tables in src/net.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc != 3)
        panic("usage: gen_idna DATA_DIR src/net");
    data_dir = argv[1];
    out_dir  = argv[2];
    idna();
    psl();
}
