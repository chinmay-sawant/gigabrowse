#include "kit/kit.h"
#include "known.h"
#include <unistd.h>

typedef enum { OK, KNOWN, MENDED, FLAKY, BROKEN } Verdict;

typedef struct Result {
    char *name, *why;
    f64 ms;
    Verdict verdict;
} Result;

typedef struct Area {
    char *program, *name;
    VEC(char*) only;
    Child child;
    bool running;
    Buf out;
    char ended[40];
    f64 start, ms;
    int planned;
    VEC(Result) results;
} Area;

static struct {
    const char *browser, *dir;
    VEC(Area) areas;
    int side_by_side;
    bool once;
} run;

/**
 * Start the program of an area.
 * @param a (const Area*)
 * @param dir (const char*)
 * @param options (char* const*) more arguments
 * @param n (size_t)
 * @return (Child)
 */
static Child start(const Area* a, const char* dir, char* const* options, size_t n) {
    Buf b = {0}, d = {0};
    Child c;
    buf_printf(&b, "--browser=%s", run.browser);
    buf_putc(&b, 0);
    buf_printf(&d, "--dir=%s", dir);
    buf_putc(&d, 0);
    VEC(char*) argv = {0};
    vec_push(&argv, a->program);
    vec_push(&argv, b.p);
    vec_push(&argv, d.p);
    for (size_t i = 0; i < n; i++)
        vec_push(&argv, options[i]);
    vec_push(&argv, NULL);
    if (!host_spawn(&c, argv.p, NULL, NULL, 0))
        panic("suite: cannot start %s", a->program);
    vec_free(&argv);
    buf_free(&b);
    buf_free(&d);
    return c;
}

/**
 * Take the lines that are complete out of what an area has printed.
 * @param a (Area*)
 * @return (void)
 */
static void take_lines(Area* a) {
    ptrdiff_t e;
    while ((e = str_find_ch(buf_str(&a->out), '\n')) >= 0) {
        char *line = str_dupz(str_n(a->out.p, (size_t)e)), *at = line;
        char* verdict = strsep(&at, "\t");
        char* name    = strsep(&at, "\t");
        char* ms      = strsep(&at, "\t");
        if (ms) {
            Result r = {.name    = str_dupz(str_c(name)),
                        .why     = str_dupz(str_c(at ? at : "")),
                        .ms      = atof(ms),
                        .verdict = strcmp(verdict, "ok") ? BROKEN : OK};
            vec_push(&a->results, r);
        } else
            a->planned++;
        free(line);
        a->out.n -= (size_t)e + 1;
        memmove(a->out.p, a->out.p + e + 1, a->out.n);
    }
}

/**
 * Read from an area for a moment; notes its end.
 * @param a (Area*)
 * @param ms (int)
 * @return (void)
 */
static void listen_to(Area* a, int ms) {
    char chunk[4096];
    ptrdiff_t n = host_read(&a->child, chunk, sizeof chunk, ms);
    if (n > 0)
        buf_put(&a->out, chunk, (size_t)n);
    take_lines(a);
    if (n >= 0)
        return;
    host_end(&a->child, false, 10000, a->ended, sizeof a->ended);
    a->running = false;
    a->ms      = now_ms() - a->start;
}

/**
 * Run an area to its end, for its list of cases or a single one, and give its results to `a`.
 * @param a (Area*)
 * @param option (char*)
 * @return (void)
 */
static void run_alone(Area* a, char* option) {
    char dir[4200];
    snprintf(dir, sizeof dir, "%s/again", run.dir);
    a->child   = start(a, dir, &option, 1);
    a->running = true;
    while (a->running)
        listen_to(a, 100);
}

/**
 * Run all areas, a few at a time.
 * @return (void)
 */
static void run_all(void) {
    size_t next = 0, left = run.areas.n;
    int busy = 0;
    while (left) {
        while (busy < run.side_by_side && next < run.areas.n) {
            Area* a    = &run.areas.p[next++];
            a->start   = now_ms();
            a->child   = start(a, run.dir, a->only.p, a->only.n);
            a->running = true;
            busy++;
        }
        for (size_t i = 0; i < next; i++)
            if (run.areas.p[i].running) {
                listen_to(&run.areas.p[i], 10);
                if (!run.areas.p[i].running) {
                    fprintf(stderr, "  %s done\n", run.areas.p[i].name);
                    busy--;
                    left--;
                }
            }
    }
}

/**
 * Return the reason why a case is known to fail, or NULL.
 * @param area (const char*)
 * @param name (const char*)
 * @return (const char*)
 */
static const char* known_why(const char* area, const char* name) {
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (!strcmp(known[i].area, area) && !strcmp(known[i].name, name))
            return known[i].why;
    return NULL;
}

/**
 * Decide what a result is worth: repeat a failure, look up what is known.
 * @param a (const Area*)
 * @param r (Result*)
 * @return (void)
 */
static void judge(const Area* a, Result* r) {
    const char* why = known_why(a->name, r->name);
    if (r->verdict == OK) {
        r->verdict = why ? MENDED : OK;
        return;
    }
    if (why) {
        r->verdict = KNOWN;
        return;
    }
    Buf b = {0};
    buf_printf(&b, "--only=%s", r->name);
    buf_putc(&b, 0);
    for (int i = 0; i < 2 && !run.once && r->verdict == BROKEN; i++) {
        Area again = {.program = a->program, .name = a->name};
        run_alone(&again, b.p);
        if (again.results.n == 1 && again.results.p[0].verdict == OK)
            r->verdict = FLAKY;
        for (size_t k = 0; k < again.results.n; k++) {
            free(again.results.p[k].name);
            free(again.results.p[k].why);
        }
        vec_free(&again.results);
        buf_free(&again.out);
    }
    buf_free(&b);
}

/**
 * Print the table and what went wrong.
 * @param ms (f64) how long it took
 * @return (int) how many cases are broken or flaky
 */
static int report(f64 ms) {
    static const char* const words[] = {"ok", "known", "mended", "flaky", "BROKEN"};
    int all[BROKEN + 1] = {0}, missing = 0;
    printf("\n%-14s %6s %6s %6s %6s %6s %8s\n", "area", "cases", "ok", "known", "flaky", "broken",
           "seconds");
    for (size_t i = 0; i < run.areas.n; i++) {
        Area* a           = &run.areas.p[i];
        int n[BROKEN + 1] = {0};
        for (size_t k = 0; k < a->results.n; k++) {
            n[a->results.p[k].verdict]++;
            all[a->results.p[k].verdict]++;
        }
        printf("%-14s %6zu %6d %6d %6d %6d %8.1f\n", a->name, a->results.n, n[OK] + n[MENDED],
               n[KNOWN], n[FLAKY], n[BROKEN], a->ms / 1000);
    }
    for (size_t i = 0; i < run.areas.n; i++) {
        Area* a = &run.areas.p[i];
        for (size_t k = 0; k < a->results.n; k++) {
            Result* r = &a->results.p[k];
            if (r->ms > 5000)
                printf("slow %s/%s: %.1f s\n", a->name, r->name, r->ms / 1000);
            if (r->verdict == OK)
                continue;
            const char* why = known_why(a->name, r->name);
            printf("%s %s/%s: %s\n", words[r->verdict], a->name, r->name,
                   r->verdict == KNOWN    ? why
                   : r->verdict == MENDED ? "passes now: take it off known.h"
                                          : r->why);
        }
        if (!a->results.n || a->results.n != (size_t)a->planned) {
            printf("BROKEN %s: %zu of %d cases ran, then %s\n", a->name, a->results.n, a->planned,
                   a->ended);
            missing++;
        }
    }
    printf("%d ok, %d known failures, %d flaky, %d broken in %.0f s\n", all[OK] + all[MENDED],
           all[KNOWN], all[FLAKY], all[BROKEN] + missing, ms / 1000);
    return all[FLAKY] + all[BROKEN] + missing;
}

/**
 * Add the area of a program when the arguments ask for it.
 * @param program (char*)
 * @param wanted (char**) AREA or AREA/CASE
 * @param n (int) 0: all
 * @return (void)
 */
static void add_area(char* program, char** wanted, int n) {
    char* slash = strrchr(program, '/');
    Area a      = {.program = program, .name = slash ? slash + 1 : program};
    size_t len  = strlen(a.name);
    bool all    = n == 0;
    for (int i = 0; i < n; i++) {
        if (strncmp(wanted[i], a.name, len) || (wanted[i][len] && wanted[i][len] != '/'))
            continue;
        Buf b = {0};
        buf_printf(&b, "--only=%s", wanted[i] + len + (wanted[i][len] == '/'));
        buf_putc(&b, 0);
        vec_push(&a.only, b.p);
        all |= !wanted[i][len];
    }
    if (!all && !a.only.n)
        return;
    if (all)
        a.only.n = 0;
    a.planned = (int)a.only.n;
    if (all) {
        char list[] = "--list";
        run_alone(&a, list);
    }
    vec_push(&run.areas, a);
}

/**
 * Run the suite.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    VEC(char*) programs = {0};
    VEC(char*) wanted   = {0};
    run.dir             = "build/suite";
    run.side_by_side    = 4;
    f64 start_ms        = now_ms();
    bool wants          = false;
    for (int i = 1; i < argc; i++)
        if (!strncmp(argv[i], "--browser=", 10))
            run.browser = argv[i] + 10;
        else if (!strncmp(argv[i], "--dir=", 6))
            run.dir = argv[i] + 6;
        else if (!strcmp(argv[i], "--once"))
            run.once = true;
        else if (!strncmp(argv[i], "-j", 2))
            run.side_by_side = MAX(1, atoi(argv[i] + 2));
        else if (!strcmp(argv[i], "--"))
            wants = true;
        else if (wants)
            vec_push(&wanted, argv[i]);
        else
            vec_push(&programs, argv[i]);
    if (!run.browser || access(run.browser, X_OK) || !programs.n) {
        fprintf(stderr,
                "usage: run --browser=PROGRAM --dir=FOLDER -jN PROGRAM... [-- AREA[/CASE]...]\n");
        return 2;
    }
    for (size_t i = 0; i < programs.n; i++)
        add_area(programs.p[i], wanted.p, (int)wanted.n);
    if (!run.areas.n) {
        fprintf(stderr, "run: no such area\n");
        return 2;
    }
    run_all();
    for (size_t i = 0; i < run.areas.n; i++)
        for (size_t k = 0; k < run.areas.p[i].results.n; k++)
            judge(&run.areas.p[i], &run.areas.p[i].results.p[k]);
    return report(now_ms() - start_ms) ? 1 : 0;
}
