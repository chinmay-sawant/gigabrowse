#ifndef TOOLS_FUZZ_H
#define TOOLS_FUZZ_H
#include "../tests/shrink.h"
#include "base.h"
#include "os.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct FuzzTarget {
    const char* name;
    void (*run)(Str in);
    const Str* seeds;
    size_t nseeds;
    void (*more)(void (*put)(Str seed));
} FuzzTarget;

extern const FuzzTarget fuzz_targets[];

static const FuzzTarget* fuzz_target;
static const char* fuzz_dir;
static int fuzz_written;

/**
 * Return the text of an option "--name=text", or NULL when a is another one.
 * @param a (const char*)
 * @param name (const char*)
 * @return (const char*)
 */
static const char* fuzz_option(const char* a, const char* name) {
    size_t n = strlen(name);
    return !strncmp(a, name, n) && a[n] == '=' ? a + n + 1 : NULL;
}

/**
 * Write one seed into the folder of --seeds.
 * @param seed (Str)
 * @return (void)
 */
static void fuzz_put_seed(Str seed) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s-%d", fuzz_dir, fuzz_target->name, fuzz_written++);
    file_write(path, seed);
}

/**
 * Read --target and --seeds; false, with the names of the targets, when there is no such target.
 * @param argc (int)
 * @param argv (char**)
 * @return (bool)
 */
static bool fuzz_choose(int argc, char** argv) {
    const char* want = "";
    for (int i = 1; i < argc; i++) {
        const char *t = fuzz_option(argv[i], "--target"), *d = fuzz_option(argv[i], "--seeds");
        want     = t ? t : want;
        fuzz_dir = d ? d : fuzz_dir;
    }
    for (const FuzzTarget* t = fuzz_targets; t->name; t++)
        if (!strcmp(t->name, want))
            fuzz_target = t;
    if (!fuzz_target) {
        fprintf(stderr, "--target is one of");
        for (const FuzzTarget* t = fuzz_targets; t->name; t++)
            fprintf(stderr, " %s", t->name);
        fprintf(stderr, "\n");
        return false;
    }
    if (fuzz_dir) {
        os_make_dirs(fuzz_dir);
        for (size_t i = 0; i < fuzz_target->nseeds; i++)
            fuzz_put_seed(fuzz_target->seeds[i]);
        if (fuzz_target->more)
            fuzz_target->more(fuzz_put_seed);
    }
    return true;
}

#ifdef FUZZ_GUIDED
int LLVMFuzzerInitialize(int* argc, char*** argv);
int LLVMFuzzerTestOneInput(const u8* p, size_t n);

/**
 * Called by libFuzzer before anything else.
 * @param argc (int*)
 * @param argv (char***)
 * @return (int)
 */
int LLVMFuzzerInitialize(int* argc, char*** argv) {
    signal(SIGPIPE, SIG_IGN);
    if (!fuzz_choose(*argc, *argv))
        exit(2);
    if (fuzz_dir)
        exit(0);
    return 0;
}

/**
 * Called by libFuzzer with each input.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (int)
 */
int LLVMFuzzerTestOneInput(const u8* p, size_t n) {
    fuzz_target->run(str_n((const char*)p, n));
    return 0;
}
#else
typedef VEC(Str) FuzzInputs;

static u64 fuzz_rs;

/**
 * Return a random number below n, 0 when n is 0 (xorshift64*).
 * @param n (size_t)
 * @return (size_t)
 */
static size_t fuzz_rnd(size_t n) {
    fuzz_rs ^= fuzz_rs << 13;
    fuzz_rs ^= fuzz_rs >> 7;
    fuzz_rs ^= fuzz_rs << 17;
    return n ? (size_t)((fuzz_rs * 0x2545F4914F6CDD1Dull) >> 20) % n : 0;
}

/**
 * Add a file, or all files of a folder and those in it.
 * @param l (FuzzInputs*)
 * @param path (const char*)
 * @param depth (int)
 * @return (void)
 */
static void fuzz_add(FuzzInputs* l, const char* path, int depth) {
    OsDir* d = depth < 8 ? os_dir_open(path) : NULL;
    if (!d) {
        Buf b = {0};
        if (file_read(path, &b))
            vec_push(l, buf_str(&b));
        return;
    }
    for (const char* n; (n = os_dir_next(d));) {
        char in[1200];
        snprintf(in, sizeof in, "%s/%s", path, n);
        fuzz_add(l, in, depth + 1);
    }
    os_dir_close(d);
}

/**
 * Make an input: one of the list with a few places changed, cut out, doubled or taken from another.
 * @param l (const FuzzInputs*)
 * @param out (Buf*)
 * @return (void)
 */
static void fuzz_mutate(const FuzzInputs* l, Buf* out) {
    static const u8 odd[] = {0, 1, 0x7F, 0x80, 0xFF, ' ', '\n', '"', '(', '{', '<', '-', '9'};
    out->n                = 0;
    if (l->n)
        buf_puts(out, l->p[fuzz_rnd(l->n)]);
    for (size_t k = 1 + fuzz_rnd(8); k--;) {
        size_t at = fuzz_rnd(out->n + 1), some = 1 + fuzz_rnd(fuzz_rnd(4) ? 8 : 200);
        Str from = l->n ? l->p[fuzz_rnd(l->n)] : S("");
        switch (fuzz_rnd(6)) {
        case 0:
        case 1:
            if (at < out->n)
                out->p[at] = (char)(fuzz_rnd(2) ? odd[fuzz_rnd(sizeof odd)] : fuzz_rnd(256));
            break;
        case 2:
            if (at < out->n)
                out->p[at] ^= (char)(1 << fuzz_rnd(8));
            break;
        case 3:
            some = MIN(some, out->n - at);
            memmove(out->p + at, out->p + at + some, out->n - at - some);
            out->n -= some;
            break;
        default: {
            size_t start = fuzz_rnd(from.n + 1);
            Buf b        = {0};
            buf_put(&b, out->p, at);
            buf_puts(&b, str_sub(from, start, MIN(start + some, from.n)));
            buf_put(&b, out->p + at, out->n - at);
            buf_free(out);
            *out = b;
        }
        }
    }
}

/**
 * Run the target on a copy that is just as long as the input, so that reading past it is found.
 * @param in (Str)
 * @return (void)
 */
static void fuzz_once(Str in) {
    char* p = xmalloc(in.n + !in.n);
    memcpy(p, in.n ? in.p : "", in.n);
    fuzz_target->run(str_n(p, in.n));
    free(p);
}

/**
 * Run the target for shrink_input.
 * @param in (Str)
 * @return (bool) true
 */
static bool fuzz_run(Str in) {
    fuzz_target->run(in);
    return true;
}

/**
 * Run changed inputs until the time is up; each stretch of rounds has a process of its own.
 * @param l (const FuzzInputs*)
 * @param seed (u64) the first round
 * @param secs (f64)
 * @param out (const char*) where the inputs that kill go
 * @param program (const char*) path of this one
 * @return (int) how many died
 */
static int fuzz_loop(const FuzzInputs* l, u64 seed, f64 secs, const char* out,
                     const char* program) {
    volatile u64* at =
        mmap(NULL, sizeof *at, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    int died = 0;
    Buf b    = {0};
    *at      = seed;
    for (f64 end = now_ms() + secs * 1000; now_ms() < end;) {
        fflush(NULL);
        pid_t pid = fork();
        if (!pid) {
            signal(SIGALRM, SIG_DFL);
            for (u64 stop = *at + 500; *at < stop && now_ms() < end; ++*at) {
                alarm(20);
                fuzz_rs = *at * 0x9E3779B97F4A7C15ull | 1;
                fuzz_mutate(l, &b);
                fuzz_once(buf_str(&b));
            }
            _exit(0);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        if (!st)
            continue;
        char path[1024];
        fuzz_rs = *at * 0x9E3779B97F4A7C15ull | 1;
        fuzz_mutate(l, &b);
        snprintf(path, sizeof path, "%s/%s-%llu", out, fuzz_target->name, (unsigned long long)*at);
        char log[1040];
        snprintf(log, sizeof log, "%s.log", path);
        const size_t was = b.n;
        const bool alone = shrink_input(fuzz_run, &b, program, log);
        file_write(path, buf_str(&b));
        printf("%s after signal %d, exit %d: --seed=%llu, %zu bytes, %s %zu in %s\n",
               WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM ? "hang" : "death",
               WIFSIGNALED(st) ? WTERMSIG(st) : 0, WIFEXITED(st) ? WEXITSTATUS(st) : 0,
               (unsigned long long)*at, was, alone ? "cut down to" : "harmless alone,", b.n, path);
        died++;
        ++*at;
    }
    printf("%s: rounds %llu to %llu, %d deaths\n", fuzz_target->name, (unsigned long long)seed,
           (unsigned long long)*at, died);
    buf_free(&b);
    return died;
}

/**
 * Run the inputs of the command line, as they are or changed.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    FuzzInputs l    = {0};
    f64 secs        = 0;
    u64 seed        = 1;
    const char* out = ".";
    signal(SIGPIPE, SIG_IGN);
    if (!fuzz_choose(argc, argv))
        return 2;
    for (int i = 1; i < argc; i++) {
        const char* v;
        if ((v = fuzz_option(argv[i], "--time")))
            secs = atof(v);
        else if ((v = fuzz_option(argv[i], "--seed")))
            seed = strtoull(v, NULL, 10);
        else if ((v = fuzz_option(argv[i], "--out")))
            out = v;
        else if (argv[i][0] != '-')
            fuzz_add(&l, argv[i], 0);
    }
    if (secs > 0) {
        for (size_t i = 0; i < fuzz_target->nseeds; i++)
            vec_push(&l, fuzz_target->seeds[i]);
        return fuzz_loop(&l, seed, secs, out, argv[0]) ? 1 : 0;
    }
    for (size_t i = 0; i < l.n; i++)
        fuzz_once(l.p[i]);
    printf("%s: %zu inputs\n", fuzz_target->name, l.n);
    return 0;
}
#endif

/**
 * Take the first byte off an input, 0 when it is empty.
 * @param in (Str*)
 * @return (u8)
 */
__attribute__((unused)) static u8 fuzz_byte(Str* in) {
    u8 b = in->n ? (u8)in->p[0] : 0;
    *in  = str_sub(*in, MIN(in->n, (size_t)1), in->n);
    return b;
}

/**
 * Take a line off an input, without its end.
 * @param in (Str*)
 * @return (Str)
 */
__attribute__((unused)) static Str fuzz_line(Str* in) {
    ptrdiff_t nl = str_find_ch(*in, '\n');
    size_t n     = nl < 0 ? in->n : (size_t)nl;
    Str line     = str_sub(*in, 0, n);
    *in          = str_sub(*in, MIN(n + 1, in->n), in->n);
    return line;
}

/**
 * Stop with both texts when they differ.
 * @param a (Str)
 * @param b (Str)
 * @param what (const char*)
 * @return (void)
 */
__attribute__((unused)) static void fuzz_same(Str a, Str b, const char* what) {
    if (str_eq(a, b))
        return;
    fprintf(stderr, "[" STR_FMT "]\n[" STR_FMT "]\n", STR_ARG(a), STR_ARG(b));
    panic("%s changes when it is read back", what);
}
#endif
