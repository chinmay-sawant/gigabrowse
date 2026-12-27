#ifndef SHRINK_H
#define SHRINK_H
#include "base.h"
#include "os.h"
#include <stdio.h>

#define SHRINK_MS 60000.0

/**
 * Remove ever smaller runs of units for as long as what is left still fails.
 * @param drop (bool*) which are gone already, and afterwards
 * @param n (size_t)
 * @param still (bool (*)(void* ud)) it fails without the dropped ones
 * @param ud (void*)
 * @param end (f64) when to stop, as now_ms
 * @return (bool) something went
 */
static bool shrink_units(bool* drop, size_t n, bool (*still)(void* ud), void* ud, f64 end) {
    bool* was   = xmalloc(n + 1);
    bool shrunk = false;
    for (size_t size = MAX(n / 2, 1); size && now_ms() < end; size = size == 1 ? 0 : size / 2)
        for (size_t i = 0; i < n && now_ms() < end; i += size) {
            bool any = false;
            memcpy(was, drop, n);
            for (size_t k = i; k < MIN(i + size, n); k++) {
                any |= !drop[k];
                drop[k] = true;
            }
            if (any && still(ud))
                shrunk = true;
            else
                memcpy(drop, was, n);
        }
    free(was);
    return shrunk;
}

#ifndef _WIN32
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/**
 * Find the next word that tells of a place in our code in a line of a report.
 * @param line (Str)
 * @param program (Str) name of the program, for the traces that the system writes
 * @param key (Buf*) it is appended
 * @return (bool)
 */
static bool shrink_place(Str line, Str program, Buf* key) {
    ptrdiff_t in = str_find(line, S(" in ")), pc = str_find(line, program),
              plus = str_find(line, S("+0x")), own = str_find(line, S(".c:"));
    if (pc >= 0 && plus > pc && str_find(line, S("#")) >= 0)
        line = str_sub(line, (size_t)plus + 1, line.n - 1);
    else if (in >= 0 && own > in && str_find(line, S(" base.c:")) < 0)
        line = str_sub(line, (size_t)in + 4, line.n);
    else
        return false;
    buf_puts(key, S(" "));
    buf_puts(key, line);
    return true;
}

/**
 * Name a death by the kind of error and the first places in our code. Empty when there was none.
 * @param report (Str) what the process wrote to stderr
 * @param st (int) of waitpid
 * @param program (Str)
 * @param key (Buf*) emptied first
 * @return (void)
 */
static void shrink_key(Str report, int st, Str program, Buf* key) {
    int depth = 0;
    bool kind = false;
    key->n    = 0;
    if (WIFEXITED(st) && !WEXITSTATUS(st))
        return;
    if (WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM) {
        buf_puts(key, S("hang"));
        return;
    }
    while (report.n && depth < 3) {
        ptrdiff_t nl = str_find_ch(report, '\n');
        Str line     = nl < 0 ? report : str_sub(report, 0, (size_t)nl);
        report       = str_sub(report, line.n + 1, report.n);
        ptrdiff_t at = str_find(line, S("AddressSanitizer: ")),
                  ub = str_find(line, S("runtime error: ")), pa = str_find(line, S("panic: "));
        if (!kind && at >= 0) {
            Str w        = str_sub(line, (size_t)at + 18, line.n);
            ptrdiff_t sp = str_find_ch(w, ' ');
            buf_puts(key, sp > 0 ? str_sub(w, 0, (size_t)sp) : w);
            kind = true;
        } else if (!kind && ub >= 0) {
            buf_puts(key, str_sub(line, 0, (size_t)ub));
            kind  = true;
            depth = 2;
        } else if (!kind && pa >= 0) {
            buf_puts(key, str_sub(line, (size_t)pa, (size_t)pa + 80));
            kind = true;
        } else
            depth += shrink_place(line, program, key);
    }
    if (!key->n)
        buf_printf(key, "signal %d exit %d", WIFSIGNALED(st) ? WTERMSIG(st) : 0,
                   WIFEXITED(st) ? WEXITSTATUS(st) : 0);
}

typedef struct ShrinkCase {
    bool (*run)(Str in);
    const char* log;
    Str program;
    Buf* in;
    bool* drop;
    size_t* starts;
    size_t n;
    Buf key, now, rest;
} ShrinkCase;

/**
 * Run an input in a process of its own and name its death.
 * @param c (ShrinkCase*)
 * @param in (Str)
 * @param key (Buf*) empty when it did no harm
 * @return (void)
 */
static void shrink_try(ShrinkCase* c, Str in, Buf* key) {
    int st = 0;
    Buf b  = {0};
    fflush(NULL);
    pid_t pid = fork();
    if (!pid) {
        if (!freopen(c->log, "w", stderr) || !freopen("/dev/null", "w", stdout))
            _exit(0);
        signal(SIGALRM, SIG_DFL);
        alarm(10);
        char* p = xmalloc(in.n + !in.n);
        memcpy(p, in.n ? in.p : "", in.n);
        const bool right = c->run(str_n(p, in.n));
        fflush(stderr);
        _exit(right ? 0 : 3);
    }
    waitpid(pid, &st, 0);
    file_read(c->log, &b);
    shrink_key(buf_str(&b), st, c->program, key);
    buf_free(&b);
}

/**
 * Put together what is left of a case.
 * @param c (ShrinkCase*)
 * @return (void)
 */
static void shrink_rest(ShrinkCase* c) {
    c->rest.n = 0;
    for (size_t i = 0; i < c->n; i++)
        if (!c->drop[i])
            buf_put(&c->rest, c->in->p + c->starts[i], c->starts[i + 1] - c->starts[i]);
}

/**
 * Tell whether what is left of a case dies as the whole did.
 * @param ud (void*) ShrinkCase
 * @return (bool)
 */
static bool shrink_still(void* ud) {
    ShrinkCase* c = ud;
    shrink_rest(c);
    shrink_try(c, buf_str(&c->rest), &c->now);
    return str_eq(buf_str(&c->now), buf_str(&c->key));
}

/**
 * Cut an input down, first by lines and then by bytes, as long as something goes.
 * @param run (bool (*)(Str in)) as in ShrinkCase
 * @param in (Buf*) changed
 * @param program (const char*) path of this one
 * @param log (const char*) a file to use, deleted afterwards
 * @return (bool) false when it does no harm by itself: it is as it was
 */
static bool shrink_input(bool (*run)(Str in), Buf* in, const char* program, const char* log) {
    const char* slash = strrchr(program, '/');
    ShrinkCase c      = {
             .run = run, .log = log, .program = str_c(slash ? slash + 1 : program), .in = in};
    f64 end = now_ms() + SHRINK_MS;
    shrink_try(&c, buf_str(in), &c.key);
    bool more = c.key.n > 0, any = more;
    while (more && now_ms() < end) {
        more = false;
        for (int bytes = 0; bytes < 2; bytes++) {
            c.drop   = xcalloc(in->n + 1, 1);
            c.starts = xcalloc(in->n + 2, sizeof *c.starts);
            c.n      = 0;
            for (size_t i = 0; i < in->n; i++)
                if (!i || bytes || in->p[i - 1] == '\n')
                    c.starts[c.n++] = i;
            c.starts[c.n] = in->n;
            if (shrink_units(c.drop, c.n, shrink_still, &c, end)) {
                more = true;
                shrink_rest(&c);
                in->n = 0;
                buf_puts(in, buf_str(&c.rest));
            }
            free(c.drop);
            free(c.starts);
        }
    }
    unlink(log);
    buf_free(&c.key);
    buf_free(&c.now);
    buf_free(&c.rest);
    return any;
}

enum { SHRINK_NOTE_MAX = 4 << 20 };

static struct ShrinkNote {
    size_t n;
    char p[SHRINK_NOTE_MAX];
}* shrink_noted;

/**
 * Remember the input that is about to be used.
 * @param in (Str)
 * @return (void)
 */
__attribute__((unused)) static void shrink_note(Str in) {
    if (!shrink_noted || in.n > SHRINK_NOTE_MAX)
        return;
    memcpy(shrink_noted->p, in.p, in.n);
    shrink_noted->n = in.n;
}

/**
 * Run the rounds of a fuzzing test in a process of its own. When that dies, or ends at an input
 * whose answer was wrong, the input is cut down and written beside the program.
 * @param rounds (int (*)(void)) the test; it has to end with a code at the first wrong answer
 * @param run (bool (*)(Str in)) one round
 * @param program (const char*)
 * @return (int) the exit code of the test
 */
__attribute__((unused)) static int shrink_guard(int (*rounds)(void), bool (*run)(Str in),
                                                const char* program) {
    int st = 0;
    void* m =
        mmap(NULL, sizeof *shrink_noted, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    shrink_noted = m == MAP_FAILED ? NULL : m;
    fflush(NULL);
    pid_t pid = fork();
    if (pid <= 0)
        return rounds();
    waitpid(pid, &st, 0);
    if (!st || !shrink_noted)
        return st != 0;
    char log[1100], path[1100];
    Buf in = {0};
    snprintf(log, sizeof log, "%s.shrink", program);
    snprintf(path, sizeof path, "%s.case", program);
    buf_put(&in, shrink_noted->p, shrink_noted->n);
    fprintf(stderr, "signal %d, exit %d: ", WIFSIGNALED(st) ? WTERMSIG(st) : 0,
            WIFEXITED(st) ? WEXITSTATUS(st) : 0);
    const bool alone = shrink_input(run, &in, program, log);
    file_write(path, buf_str(&in));
    fprintf(stderr, "%s, %zu bytes in %s:\n%.*s\n",
            alone ? "cut down" : "the last input does no harm by itself", in.n, path,
            (int)MIN(in.n, (size_t)2000), in.p);
    buf_free(&in);
    return 1;
}
#else
/**
 * Remember nothing: a death cannot be looked into here.
 * @param in (Str)
 * @return (void)
 */
__attribute__((unused)) static void shrink_note(Str in) {}

/**
 * Run the rounds of a fuzzing test.
 * @param rounds (int (*)(void))
 * @param run (bool (*)(Str in))
 * @param program (const char*)
 * @return (int)
 */
__attribute__((unused)) static int shrink_guard(int (*rounds)(void), bool (*run)(Str in),
                                                const char* program) {
    return rounds();
}
#endif
#endif
