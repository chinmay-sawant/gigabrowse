#include "../test.h"
#include "../../src/html/tokenizer.h"
#include <dirent.h>
#define DIR_TOK "third_party/html5lib-tests/tokenizer"

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JKind;
typedef struct Json Json;

struct Json {
    JKind kind;
    bool b;
    Str s;
    Json *kids, *next;
    Str key;
};

typedef struct Rd {
    const char *p, *end;
    Arena* a;
} Rd;

/**
 * Skip white space in the JSON input.
 * @param r (Rd*)
 * @return (void)
 */
static void ws(Rd* r) {
    while (r->p < r->end && (u8)*r->p <= ' ')
        r->p++;
}

/**
 * Consume c after white space; false when something else follows.
 * @param r (Rd*)
 * @param c (char)
 * @return (bool)
 */
static bool eat(Rd* r, char c) {
    ws(r);
    if (r->p < r->end && *r->p == c) {
        r->p++;
        return true;
    }
    return false;
}

/**
 * Return the value of four hexadecimal digits.
 * @param p (const char*)
 * @return (u32)
 */
static u32 hex4(const char* p) {
    char h[5] = {p[0], p[1], p[2], p[3], 0};
    return (u32)strtoul(h, NULL, 16);
}

/**
 * \uXXXX escapes, with surrogate pairs joined; other JSON escapes only when json is set.
 * @param a (Arena*)
 * @param s (Str)
 * @param json (bool)
 * @return (Str)
 */
static Str unescape(Arena* a, Str s, bool json) {
    Buf b = {0};
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] != '\\' || i + 1 >= s.n || (!json && s.p[i + 1] != 'u')) {
            buf_putc(&b, s.p[i]);
            continue;
        }
        char c = s.p[++i];
        if (c == 'u') {
            u32 u = hex4(s.p + i + 1);
            i += 4;
            if (u >= 0xD800 && u < 0xDC00 && i + 6 < s.n && s.p[i + 1] == '\\' &&
                s.p[i + 2] == 'u') {
                u32 lo = hex4(s.p + i + 3);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
            }
            buf_put_cp(&b, u);
        } else
            buf_putc(&b, c == 'n'   ? '\n'
                         : c == 't' ? '\t'
                         : c == 'r' ? '\r'
                         : c == 'b' ? '\b'
                         : c == 'f' ? '\f'
                                    : c);
    }
    Str out = arena_str(a, buf_str(&b));
    buf_free(&b);
    return out;
}

/**
 * Read the rest of a JSON string after its opening quote.
 * @param r (Rd*)
 * @return (Str)
 */
static Str rd_str(Rd* r) {
    const char* from = r->p;
    while (*r->p != '"')
        r->p += *r->p == '\\' ? 2 : 1;
    return unescape(r->a, str_n(from, (size_t)(r->p++ - from)), true);
}

/**
 * Read one JSON value into the arena; the input is trusted test data.
 * @param r (Rd*)
 * @return (Json*)
 */
static Json* rd_value(Rd* r) {
    Json* j = arena_alloc(r->a, sizeof *j);
    *j      = (Json){0};
    if (eat(r, '"')) {
        j->kind = J_STR;
        j->s    = rd_str(r);
    } else if (eat(r, '[') || eat(r, '{')) {
        bool obj    = r->p[-1] == '{';
        j->kind     = obj ? J_OBJ : J_ARR;
        Json** tail = &j->kids;
        while (!eat(r, obj ? '}' : ']')) {
            Str key = {0};
            if (obj) {
                eat(r, '"');
                key = rd_str(r);
                eat(r, ':');
            }
            *tail        = rd_value(r);
            (*tail)->key = key;
            tail         = &(*tail)->next;
            eat(r, ',');
        }
    } else {
        const char* from = r->p;
        while (r->p < r->end && !strchr(",]} \n\r\t", *r->p))
            r->p++;
        j->kind = *from == 'n' ? J_NULL : *from == 't' || *from == 'f' ? J_BOOL : J_NUM;
        j->b    = *from == 't';
    }
    return j;
}

/**
 * Return the member of an object by key, or NULL; a NULL object has none.
 * @param o (const Json*)
 * @param key (const char*)
 * @return (Json*)
 */
static Json* get(const Json* o, const char* key) {
    for (Json* k = o ? o->kids : NULL; k; k = k->next)
        if (str_eq(k->key, str_c(key)))
            return k;
    return NULL;
}

typedef struct Out {
    Buf b;
    bool in_chars;
} Out;

/**
 * Print a string in quotes, or null, and a space.
 * @param o (Out*)
 * @param s (Str)
 * @return (void)
 */
static void put_str(Out* o, Str s) {
    if (!s.p)
        buf_puts(&o->b, S("null"));
    else {
        buf_putc(&o->b, '"');
        buf_puts(&o->b, s);
        buf_putc(&o->b, '"');
    }
    buf_putc(&o->b, ' ');
}

/**
 * Start the line of a new token.
 * @param o (Out*)
 * @param k (const char*)
 * @return (void)
 */
static void kind(Out* o, const char* k) {
    o->in_chars = false;
    buf_puts(&o->b, S("\n"));
    buf_puts(&o->b, str_c(k));
    buf_putc(&o->b, ' ');
}

/**
 * Print characters, joining runs that arrive in pieces.
 * @param o (Out*)
 * @param s (Str)
 * @return (void)
 */
static void put_chars(Out* o, Str s) {
    if (!s.n)
        return;
    if (!o->in_chars) {
        kind(o, "Character");
        o->in_chars = true;
    }
    buf_puts(&o->b, s);
}

typedef struct Pair {
    Str k, v;
} Pair;

/**
 * Order attribute pairs by name for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_key(const void* a, const void* b) {
    Str x = ((const Pair*)a)->k, y = ((const Pair*)b)->k;
    int c = memcmp(x.p, y.p, MIN(x.n, y.n));
    return c ? c : (x.n > y.n) - (x.n < y.n);
}

/**
 * Sort attributes by name and print them.
 * @param o (Out*)
 * @param p (Pair*)
 * @param n (size_t)
 * @return (void)
 */
static void put_pairs(Out* o, Pair* p, size_t n) {
    if (n)
        qsort(p, n, sizeof *p, by_key);
    for (size_t i = 0; i < n; i++) {
        put_str(o, p[i].k);
        put_str(o, p[i].v);
    }
}

/**
 * Print a run of characters (TokSink).
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_chars(void* ud, Str s) { put_chars(ud, s); }

/**
 * Print one token with its attributes or data (TokSink).
 * @param ud (void*)
 * @param t (const Token*)
 * @return (void)
 */
static void on_token(void* ud, const Token* t) {
    Out* o = ud;
    switch (t->type) {
    case TK_START: {
        Pair p[64];
        kind(o, "StartTag");
        put_str(o, atom_str(t->tag));
        for (size_t i = 0; i < t->nattrs && i < 64; i++)
            p[i] = (Pair){atom_str(t->attrs[i].name), t->attrs[i].value};
        put_pairs(o, p, MIN(t->nattrs, 64));
        if (t->self_closing)
            buf_puts(&o->b, S("/"));
        break;
    }
    case TK_END:
        kind(o, "EndTag");
        put_str(o, atom_str(t->tag));
        break;
    case TK_COMMENT:
        kind(o, "Comment");
        put_str(o, t->data);
        break;
    case TK_PI:
        kind(o, "ProcessingInstruction");
        put_str(o, t->name);
        put_str(o, t->data);
        break;
    case TK_DOCTYPE:
        kind(o, "DOCTYPE");
        put_str(o, t->name);
        put_str(o, t->pub);
        put_str(o, t->sys);
        buf_puts(&o->b, t->force_quirks ? S("quirks") : S("correct"));
        break;
    case TK_EOF:
        break;
    }
}

/**
 * Return false: no test tokenizes inside foreign content (TokSink).
 * @param ud (void*)
 * @return (bool)
 */
static bool on_foreign(void* ud) {
    (void)ud;
    return false;
}

/**
 * Print the expected tokens of a test in the same form as the real ones.
 * @param o (Out*)
 * @param arr (const Json*)
 * @param a (Arena*)
 * @param twice (bool)
 * @return (void)
 */
static void expect(Out* o, const Json* arr, Arena* a, bool twice) {
#define X(s) (twice && (s).p ? unescape(a, (s), false) : (s))
    for (const Json* t = arr->kids; t; t = t->next) {
        const Json *k = t->kids, *v = k->next;
        Str n = k->s;
        if (str_eq(n, S("Character"))) {
            put_chars(o, X(v->s));
            continue;
        }
        char name[32];
        snprintf(name, sizeof name, STR_FMT, STR_ARG(n));
        kind(o, name);
        put_str(o, X(v->s));
        if (str_eq(n, S("StartTag"))) {
            Pair p[64];
            size_t np = 0;
            for (const Json* at = v->next->kids; at && np < 64; at = at->next)
                p[np++] = (Pair){X(at->key), X(at->s)};
            put_pairs(o, p, np);
            if (v->next->next && v->next->next->b)
                buf_puts(&o->b, S("/"));
        } else if (str_eq(n, S("ProcessingInstruction")))
            put_str(o, X(v->next->s));
        else if (str_eq(n, S("DOCTYPE"))) {
            put_str(o, X(v->next->s));
            put_str(o, X(v->next->next->s));
            buf_puts(&o->b, v->next->next->next->b ? S("correct") : S("quirks"));
        }
    }
#undef X
}

/**
 * Return the tokenizer state that a test file names.
 * @param s (Str)
 * @return (TokState)
 */
static TokState state_of(Str s) {
    if (str_starts(s, S("RCDATA")))
        return S_RCDATA;
    if (str_starts(s, S("RAWTEXT")))
        return S_RAWTEXT;
    if (str_starts(s, S("Script")))
        return S_SCRIPT;
    if (str_starts(s, S("PLAINTEXT")))
        return S_PLAINTEXT;
    if (str_starts(s, S("CDATA")))
        return S_CDATA;
    CHECK(str_starts(s, S("Data")));
    return S_DATA;
}

static int ran, failed;

/**
 * Run one test from an initial state, whole or byte by byte, and count the outcome.
 * @param file (const char*)
 * @param t (const Json*)
 * @param state (Str)
 * @param a (Arena*)
 * @param bytes (bool)
 * @return (void)
 */
static void run(const char* file, const Json* t, Str state, Arena* a, bool bytes) {
    const Json *twice = get(t, "doubleEscaped"), *last = get(t, "lastStartTag");
    bool esc = twice && twice->b;
    Out want = {0}, got = {0};
    Str in = get(t, "input")->s;
    if (esc)
        in = unescape(a, in, false);
    expect(&want, get(t, "output"), a, esc);
    Tokenizer k;
    tok_init(&k, (TokSink){&got, on_chars, on_token, on_foreign});
    TokState st = state_of(state);
    if (st == S_RCDATA || st == S_RAWTEXT || st == S_SCRIPT)
        tok_set_text(&k, st);
    else
        k.state = st;
    if (last)
        k.last_start = atom(last->s);
    if (bytes)
        for (size_t i = 0; i < in.n; i++) {
            tok_feed(&k, str_sub(in, i, i + 1));
            tok_run(&k);
        }
    else {
        tok_feed(&k, in);
        tok_run(&k);
    }
    tok_eof(&k);
    ran++;
    if (!str_eq(buf_str(&want.b), buf_str(&got.b))) {
        if (failed++ < 20)
            printf("---- %s: " STR_FMT " [" STR_FMT "] bytes=%d\ninput: " STR_FMT "\nwant:" STR_FMT
                   "\ngot:" STR_FMT "\n",
                   file, STR_ARG(get(t, "description")->s), STR_ARG(state), bytes, STR_ARG(in),
                   STR_ARG(buf_str(&want.b)), STR_ARG(buf_str(&got.b)));
    }
    tok_free(&k);
    buf_free(&want.b);
    buf_free(&got.b);
}

/**
 * Run the html5lib tokenizer tests.
 * @return (int)
 */
int main(void) {
    DIR* d = opendir(DIR_TOK);
    CHECK(d);
    if (!d)
        TEST_DONE();
    for (struct dirent* e; (e = readdir(d));) {
        if (!str_ends(str_c(e->d_name), S(".test")) ||
            str_starts(str_c(e->d_name), S("xmlViolation")))
            continue;
        char path[1200];
        snprintf(path, sizeof path, DIR_TOK "/%s", e->d_name);
        Buf b = {0};
        CHECK(file_read(path, &b));
        Arena a          = {0};
        Rd r             = {b.p, b.p + b.n, &a};
        const Json *root = rd_value(&r), *tests = get(root, "tests");
        CHECK(tests);
        for (const Json* t = tests ? tests->kids : NULL; t; t = t->next)
            for (int bytes = 0; bytes < 2; bytes++) {
                const Json* states = get(t, "initialStates");
                if (!states)
                    run(e->d_name, t, S("Data state"), &a, bytes);
                else
                    for (const Json* s = states->kids; s; s = s->next)
                        run(e->d_name, t, s->s, &a, bytes);
            }
        arena_free(&a);
        buf_free(&b);
    }
    closedir(d);
    printf("tokenizer: %d runs, %d failed\n", ran, failed);
    CHECK(ran > 13000);
    CHECK(failed == 0);
    TEST_DONE();
}
