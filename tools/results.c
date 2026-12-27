#include "image.h"
#include <stdio.h>
#include <stdlib.h>

#define HEAD "gigabrowse results 1\n"
#define FILE_MOST ((size_t)256 << 20)

typedef enum How {
    PASSED  = 'p',
    FAILED  = 'f',
    ERRORED = 'e',
    TIMED   = 't',
    ENDED   = 'c',
    SKIPPED = 's'
} How;

typedef struct Test {
    Str name;
    char how;
    int pass, total;
} Test;

typedef struct Set {
    Str version;
    VEC(Test) v;
} Set;

static Arena g_mem;

/**
 * Say what is wrong and end.
 * @param what (const char*)
 * @param which (const char*)
 * @return (void)
 */
static _Noreturn void die(const char* what, const char* which) {
    fprintf(stderr, "results: %s %s\n", what, which);
    exit(2);
}

/**
 * Take a line off the front of a text.
 * @param s (Str*)
 * @return (Str) without its end
 */
static Str line_of(Str* s) {
    ptrdiff_t end = str_find_ch(*s, '\n');
    Str line      = end < 0 ? *s : str_sub(*s, 0, (size_t)end);
    *s            = str_sub(*s, line.n + 1, s->n);
    return line;
}

/**
 * Return what is between two marks of a line, or an empty string.
 * @param line (Str)
 * @param from (Str)
 * @param to (Str)
 * @return (Str)
 */
static Str between(Str line, Str from, Str to) {
    ptrdiff_t a = str_find(line, from);
    if (a < 0)
        return S("");
    line        = str_sub(line, (size_t)a + from.n, line.n);
    ptrdiff_t b = str_find(line, to);
    return b < 0 ? S("") : str_sub(line, 0, (size_t)b);
}

/**
 * Return the number at the start of a string, 0 when there is none.
 * @param s (Str)
 * @return (int)
 */
static int number(Str s) {
    int n = 0;
    for (size_t i = 0; i < s.n && ch_digit(s.p[i]) && n < 100000000; i++)
        n = n * 10 + (s.p[i] - '0');
    return n;
}

/**
 * Tell how a test went from the word that wptrun or t262 has for it.
 * @param word (Str)
 * @param all (bool) all its parts passed
 * @return (char) 0: no such word
 */
static char how_of(Str word, bool all) {
    static const struct {
        const char* word;
        char how;
    } words[] = {{"PASS", PASSED},   {"FAIL", FAILED},   {"SKIP", SKIPPED},
                 {"ERROR", ERRORED}, {"TIMEOUT", TIMED}, {"PRECONDITION_FAILED", FAILED},
                 {"NOTRUN", FAILED}, {"CRASH", ENDED},   {"OOM", ENDED},
                 {"HANG", ENDED}};

    if (str_eq(word, S("OK")))
        return all ? PASSED : FAILED;
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        if (str_eq(word, str_c(words[i].word)))
            return words[i].how;
    return 0;
}

/**
 * Read one line of a run.
 * @param line (Str) {"test":"/a.html","kind":"reftest","status":"PASS",... or PASS a.js
 * @param t (Test*)
 * @return (bool) false when it tells of no test
 */
static bool read_run_line(Str line, Test* t) {
    Buf name = {0};
    *t       = (Test){0};
    if (str_starts(line, S("{\"test\":\""))) {
        t->pass  = number(between(line, S(",\"pass\":"), S(",")));
        t->total = number(between(line, S(",\"total\":"), S(",")));
        t->how =
            how_of(between(line, S(",\"status\":\""), S("\"")), t->total && t->pass == t->total);
        buf_puts(&name, S("wpt/"));
        buf_puts(&name, between(line, S("\",\"kind\":\""), S("\"")));
        buf_puts(&name, between(line, S("{\"test\":\""), S("\",\"kind\":")));
    } else {
        ptrdiff_t gap = str_find_ch(line, ' ');
        Str path      = gap < 0 ? S("") : str_sub(line, (size_t)gap + 1, line.n);
        t->how        = how_of(str_sub(line, 0, line.n - path.n - (gap >= 0)), false);
        buf_puts(&name, S("test262/"));
        buf_puts(&name, path);
        t->how = path.n ? t->how : 0;
    }
    if (t->how && str_find_ch(buf_str(&name), '\t') < 0)
        t->name = arena_str(&g_mem, buf_str(&name));
    buf_free(&name);
    return t->name.n > 0;
}

/**
 * Order tests by name, for sort_stable.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return str_cmp(((const Test*)a)->name, ((const Test*)b)->name);
}

/**
 * Write a set as a file.
 * @param path (const char*)
 * @param s (const Set*)
 * @return (void)
 */
static void write_set(const char* path, const Set* s) {
    Buf text = {0}, small = {0};
    Str last = {0};
    buf_printf(&text, HEAD STR_FMT "\n", STR_ARG(s->version));
    for (size_t i = 0; i < s->v.n; i++) {
        const Test* t = &s->v.p[i];
        size_t same   = 0;
        while (same < last.n && same < t->name.n && last.p[same] == t->name.p[same])
            same++;
        buf_printf(&text, "%zu\t" STR_FMT "\t%c", same, STR_ARG(str_sub(t->name, same, t->name.n)),
                   t->how);
        if (t->total)
            buf_printf(&text, "%d/%d", t->pass, t->total);
        buf_putc(&text, '\n');
        last = t->name;
    }
    deflate_gzip(buf_str(&text), &small);
    if (!file_write(path, buf_str(&small)))
        die("cannot write", path);
    printf("%s: %zu tests of " STR_FMT ", %zu bytes\n", path, s->v.n, STR_ARG(s->version), small.n);
    buf_free(&text);
    buf_free(&small);
}

/**
 * Read a file that write_set made.
 * @param path (const char*)
 * @return (Set)
 */
static Set read_set(const char* path) {
    Set s      = {0};
    Buf packed = {0}, text = {0};
    if (!file_read(path, &packed) || !inflate_gzip(buf_str(&packed), &text, FILE_MOST) ||
        !str_starts(buf_str(&text), S(HEAD)))
        die("no results in", path);
    Str rest = str_sub(buf_str(&text), strlen(HEAD), text.n), last = {0};
    s.version = arena_str(&g_mem, line_of(&rest));
    while (rest.n) {
        Str line = line_of(&rest), tail = between(line, S("\t"), S("\t"));
        size_t same = MIN((size_t)number(line), last.n);
        ptrdiff_t a = str_find_ch(line, '\t');
        Str result  = str_sub(line, (size_t)MAX(a, 0) + tail.n + 2, line.n);
        if (a < 0 || !result.n)
            die("a damaged line in", path);
        Buf name = {0};
        buf_puts(&name, str_sub(last, 0, same));
        buf_puts(&name, tail);
        ptrdiff_t of = str_find_ch(result, '/');
        Test t       = {.name  = arena_str(&g_mem, buf_str(&name)),
                        .how   = result.p[0],
                        .pass  = number(str_sub(result, 1, result.n)),
                        .total = of < 0 ? 0 : number(str_sub(result, (size_t)of + 1, result.n))};
        buf_free(&name);
        vec_push(&s.v, t);
        last = t.name;
    }
    buf_free(&packed);
    buf_free(&text);
    return s;
}

/**
 * Join runs to the set of a version.
 * @param path (const char*)
 * @param version (const char*)
 * @param runs (char**)
 * @param n (int)
 * @return (int) the exit code
 */
static int keep(const char* path, const char* version, char** runs, int n) {
    Set s = {.version = str_c(version)};
    for (int i = 0; i < n; i++) {
        Buf b = {0};
        if (!file_read(runs[i], &b))
            die("cannot read", runs[i]);
        size_t before = s.v.n;
        Test t;
        for (Str rest = buf_str(&b); rest.n;)
            if (read_run_line(line_of(&rest), &t))
                vec_push(&s.v, t);
        if (s.v.n == before)
            die("no results in", runs[i]);
        buf_free(&b);
    }
    sort_stable(s.v.p, s.v.n, sizeof *s.v.p, by_name);
    size_t k = 0;
    for (size_t i = 0; i < s.v.n; i++)
        if (i + 1 == s.v.n || !str_eq(s.v.p[i].name, s.v.p[i + 1].name))
            s.v.p[k++] = s.v.p[i];
    s.v.n = k;
    write_set(path, &s);
    vec_free(&s.v);
    return 0;
}

typedef enum Change { WORSE, LESS, BETTER, MORE, GONE, NEW, SAME, CHANGES } Change;

static const char* const change_names[CHANGES] = {"worse: passed before",
                                                  "worse in part: failed before, now more of it",
                                                  "better: pass now",
                                                  "better in part: fail as before, now less of it",
                                                  "gone",
                                                  "new",
                                                  "as before"};

static const char* const short_names[CHANGES] = {
    "worse", "worse in part", "better", "better in part", "gone", "new", "same"};

/**
 * Tell what became of a test.
 * @param a (const Test*) or NULL
 * @param b (const Test*) or NULL
 * @return (Change)
 */
static Change change_of(const Test* a, const Test* b) {
    if (!a || !b)
        return a ? GONE : NEW;
    if (a->how == SKIPPED || b->how == SKIPPED)
        return a->how == b->how ? SAME : b->how == SKIPPED ? GONE : NEW;
    if ((a->how == PASSED) != (b->how == PASSED))
        return a->how == PASSED ? WORSE : BETTER;
    if (a->how == PASSED || a->pass == b->pass)
        return SAME;
    return b->pass < a->pass ? LESS : MORE;
}

/**
 * Tell the suite of a test, the first part of its name.
 * @param t (const Test*)
 * @return (int) 0 wpt, 1 test262
 */
static int suite_of(const Test* t) { return str_starts(t->name, S("test262/")); }

/**
 * Print a line about a test that changed.
 * @param a (const Test*) or NULL
 * @param b (const Test*) or NULL
 * @return (void)
 */
static void print_change(const Test* a, const Test* b) {
    const Test* two[] = {a, b};
    printf("  ");
    for (int i = 0; i < 2; i++) {
        if (!two[i])
            printf("-");
        else if (two[i]->total)
            printf("%c %d/%d", two[i]->how, two[i]->pass, two[i]->total);
        else
            printf("%c", two[i]->how);
        printf(i ? "  " : " > ");
    }
    printf(STR_FMT "\n", STR_ARG((b ? b : a)->name));
}

/**
 * Tell what became better or worse from one version to another.
 * @param old_path (const char*)
 * @param new_path (const char*)
 * @param most (int) of each kind are listed
 * @return (int) the exit code: 1 when something got worse
 */
static int compare(const char* old_path, const char* new_path, int most) {
    typedef struct Pair {
        const Test *a, *b;
    } Pair;

    Set old = read_set(old_path), now = read_set(new_path);
    VEC(Pair) of[CHANGES] = {0};
    int count[2][CHANGES] = {0};
    for (size_t i = 0, k = 0; i < old.v.n || k < now.v.n;) {
        const Test *a = i < old.v.n ? &old.v.p[i] : NULL, *b = k < now.v.n ? &now.v.p[k] : NULL;
        int order = !a ? 1 : !b ? -1 : str_cmp(a->name, b->name);
        Pair p    = {order <= 0 ? a : NULL, order >= 0 ? b : NULL};
        i += order <= 0;
        k += order >= 0;
        Change c = change_of(p.a, p.b);
        count[suite_of(p.a ? p.a : p.b)][c]++;
        vec_push(&of[c], p);
    }
    for (int c = 0; c < SAME; c++) {
        if (of[c].n && most)
            printf("%s: %zu\n", change_names[c], of[c].n);
        for (size_t i = 0; i < of[c].n && i < (size_t)most; i++)
            print_change(of[c].p[i].a, of[c].p[i].b);
        if (most && of[c].n > (size_t)most)
            printf("  and %zu more\n", of[c].n - (size_t)most);
    }
    printf("from " STR_FMT " to " STR_FMT "\n", STR_ARG(old.version), STR_ARG(now.version));
    for (int s = 0; s < 2; s++) {
        printf("%s:", s ? "test262" : "wpt");
        for (int c = 0; c < CHANGES; c++)
            printf("%s %s %d", c ? "," : "", short_names[c], count[s][c]);
        printf("\n");
    }
    bool worse = of[WORSE].n > 0;
    for (int c = 0; c < CHANGES; c++)
        vec_free(&of[c]);
    vec_free(&old.v);
    vec_free(&now.v);
    return worse;
}

enum { SETS_MOST = 4 };

typedef struct Row {
    Str name;
    int tests, passed[SETS_MOST], pass, total, by[128];
} Row;

typedef VEC(Row) Rows;

/**
 * Return the row of a name, making it when it is new.
 * @param rows (Rows*)
 * @param name (Str)
 * @return (Row*)
 */
static Row* row_of(Rows* rows, Str name) {
    for (size_t i = rows->n; i-- > 0;)
        if (str_eq(rows->p[i].name, name))
            return &rows->p[i];
    vec_push(rows, (Row){.name = name});
    return &rows->p[rows->n - 1];
}

/**
 * Return the first parts of a path.
 * @param path (Str)
 * @param parts (int)
 * @return (Str)
 */
static Str front(Str path, int parts) {
    for (size_t i = 0; i < path.n; i++)
        if (path.p[i] == '/' && !--parts)
            return str_sub(path, 0, i);
    return path;
}

/**
 * Add a test to its row and to the sum.
 * @param rows (Rows*)
 * @param sum (Row*)
 * @param name (Str)
 * @param t (const Test*)
 * @param set (int) 0 for the newest results, which alone count for more than the passes
 * @return (void)
 */
static void add_up(Rows* rows, Row* sum, Str name, const Test* t, int set) {
    Row* two[] = {row_of(rows, name), sum};
    for (int i = 0; i < 2; i++) {
        two[i]->passed[set] += t->how == PASSED;
        if (set)
            continue;
        two[i]->tests++;
        two[i]->pass += t->pass;
        two[i]->total += t->total;
        two[i]->by[t->how & 127]++;
    }
}

/**
 * Order rows by name, for sort_stable.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int row_order(const void* a, const void* b) {
    return str_cmp(((const Row*)a)->name, ((const Row*)b)->name);
}

/**
 * Print a row of a table.
 * @param r (const Row*)
 * @param sets (int)
 * @return (void)
 */
static void print_row(const Row* r, int sets) {
    printf("| " STR_FMT " | %d |", STR_ARG(r->name), r->tests);
    for (int i = sets; i-- > 0;)
        printf(" %d |", r->passed[i]);
    printf(" %.1f | %d | %d | %d | %d | %d |\n", r->tests ? 100.0 * r->passed[0] / r->tests : 0.0,
           r->pass, r->total, r->by[ERRORED], r->by[TIMED], r->by[ENDED]);
}

/**
 * Print a table of all tests whose name begins so.
 * @param sets (const Set*) the newest first
 * @param n (int)
 * @param what (const char*) heading of the first column
 * @param below (Str) such as wpt/
 * @param by_kind (bool) one row for each kind of test, else for each directory
 * @param parts (int) of a path that make a row
 * @return (void)
 */
static void table(const Set* sets, int n, const char* what, Str below, bool by_kind, int parts) {
    Rows rows = {0};
    Row sum   = {.name = S("**total**")};
    bool wpt  = str_starts(below, S("wpt/"));
    for (int s = 0; s < n; s++)
        for (size_t i = 0; i < sets[s].v.n; i++) {
            const Test* t = &sets[s].v.p[i];
            if (!str_starts(t->name, S("wpt/")) == wpt || t->how == SKIPPED)
                continue;
            Str path = str_sub(t->name, wpt ? 4 : 8, t->name.n), kind = front(path, 1);
            if (wpt)
                path = str_sub(path, kind.n + 1, path.n);
            Str in = str_sub(below, wpt ? 4 : 8, below.n);
            if (str_starts(path, in))
                add_up(&rows, &sum, by_kind ? kind : front(path, parts), t, s);
        }
    if (!rows.n)
        return;
    sort_stable(rows.p, rows.n, sizeof *rows.p, row_order);
    printf("\n| %s | tests |", what);
    for (int s = n; s-- > 0;)
        printf(" " STR_FMT " |", STR_ARG(sets[s].version));
    printf(" %% | subtests passed | of | error | timeout | crash, hang |\n|---|--:|");
    for (int s = 0; s < n + 6; s++)
        printf("--:|");
    printf("\n");
    for (size_t i = 0; i < rows.n; i++)
        print_row(&rows.p[i], n);
    print_row(&sum, n);
    vec_free(&rows);
}

/**
 * Print the tables of a version, with the passes of older ones beside it.
 * @param paths (char**) the newest first
 * @param n (int)
 * @return (int) the exit code
 */
static int show(char** paths, int n) {
    Set sets[SETS_MOST];
    for (int i = 0; i < n; i++)
        sets[i] = read_set(paths[i]);
    table(sets, n, "test262", S("test262/"), false, 1);
    table(sets, n, "directory", S("wpt/"), false, 1);
    table(sets, n, "kind", S("wpt/"), true, 1);
    table(sets, n, "directory", S("wpt/css/"), false, 2);
    table(sets, n, "directory", S("wpt/html/"), false, 2);
    for (int i = 0; i < n; i++)
        vec_free(&sets[i].v);
    return 0;
}

/**
 * Do what the command line says.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    int code = 2;
    if (argc >= 5 && !strcmp(argv[1], "keep"))
        code = keep(argv[2], argv[3], argv + 4, argc - 4);
    else if ((argc == 4 || argc == 5) && !strcmp(argv[1], "compare"))
        code = compare(argv[2], argv[3], argc == 5 ? MAX(0, atoi(argv[4])) : 50);
    else if (argc >= 3 && argc <= 2 + SETS_MOST && !strcmp(argv[1], "show"))
        code = show(argv + 2, argc - 2);
    else
        fprintf(stderr, "usage: results keep FILE VERSION RUN... | compare OLD NEW [MOST] | "
                        "show FILE [OLD...]\n");
    arena_free(&g_mem);
    return code;
}
