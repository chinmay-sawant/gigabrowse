#include "engine.h"
#include "wptserve.h"
#include "wptrun_child.h"
#include "wptrun_report.h"
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/wait.h>

typedef struct Job {
    pid_t pid;
    int fd;
    Buf in;
    Res* r;
    f64 t0, limit, killed;
    bool eof, oom, results_in;
    int mem_mb;
} Job;

enum { MAX_JOBS = 8 };

static volatile sig_atomic_t stopping;

/**
 * Signal handler: start no more tests, and report what there is.
 * @param s (int)
 * @return (void)
 */
static void on_int(int s) { stopping = 1; }

/**
 * Print the options.
 * @param f (FILE*)
 * @return (void)
 */
static void usage(FILE* f) {
    fputs(
        "usage: wptrun [options] [path-prefix...]      e.g. wptrun dom/nodes css/css-flexbox\n"
        "  -jN                 processes at once (4, at most 8)\n"
        "  --filter=TEXT       only tests whose URL contains TEXT (repeatable: any of them)     "
        "--skip=TEXT  leave out\n"
        "  --kind=LIST         testharness,reftest,crashtest (default: these three),print-reftest\n"
        "  --sample=N          every Nth test, always the same ones    --shard=I/N  part I (from "
        "1) of N    --max=N  first N\n"
        "  --time=SECONDS      run in a mixed order and start nothing new after this long: what "
        "did run is a fair sample\n"
        "  --timeout-mult=F    times the 10 s, or 60 s for long tests, that a test may take (1)\n"
        "  --mem=MB            memory limit of one test (1500)\n"
        "  --fails             print each failing test with its messages     --quiet  no "
        "progress line\n"
        "  --json=FILE         write the results     --baseline=FILE  compare with such a file "
        "and list what got worse (exit code 1)\n"
        "  --images=DIR        write test and reference pictures of failing reftests "
        "(--images-all: the test's always)\n"
        "  --top=N             how many failure messages to list (25)     --by=N  path "
        "components per summary row\n"
        "  --verbose           pass the pages' console and the engine's log through     --list  "
        "names only\n"
        "  --root=DIR          the checkout (third_party/wpt)\n",
        f);
}

/**
 * Match an option of the form --name=value. true: *v is the value.
 * @param a (const char*)
 * @param name (const char*)
 * @param v (const char**)
 * @return (bool)
 */
static bool val(const char* a, const char* name, const char** v) {
    size_t n = strlen(name);
    if (strncmp(a, name, n) || a[n] != '=')
        return false;
    *v = a + n + 1;
    return true;
}

/**
 * Read the command line into opt. -1: go on, else the exit code, after which usage is due if not 0.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
static int parse_args(int argc, char** argv) {
    const char* v;
    bool kinds = false;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] != '-') {
            while (*a == '/')
                a++;
            if (!strncmp(a, opt.root, strlen(opt.root))) {
                a += strlen(opt.root);
                while (*a == '/')
                    a++;
            }
            vec_push(&opt.prefixes, a);
        } else if (!strncmp(a, "-j", 2) && ch_digit(a[2]))
            opt.jobs = atoi(a + 2);
        else if (val(a, "--filter", &v))
            vec_push(&opt.filters, v);
        else if (val(a, "--skip", &v))
            vec_push(&opt.skips, v);
        else if (val(a, "--kind", &v)) {
            kinds = true;
            for (int k = 0; k < WPT_NKINDS; k++) {
                const char* p = strstr(v, wpt_kind_names[k]);
                if (p && (p == v || p[-1] == ','))
                    opt.kinds[k] = true;
            }
        } else if (val(a, "--sample", &v))
            opt.sample = atoi(v);
        else if (val(a, "--shard", &v)) {
            if (sscanf(v, "%d/%d", &opt.shard, &opt.shards) != 2 || opt.shards < 1 ||
                opt.shard < 1 || opt.shard > opt.shards)
                return 2;
            opt.shard--;
        } else if (val(a, "--max", &v))
            opt.max = atoi(v);
        else if (val(a, "--timeout-mult", &v))
            opt.mult = atof(v);
        else if (val(a, "--time", &v))
            opt.secs = atof(v);
        else if (val(a, "--mem", &v))
            opt.mem_mb = atoi(v);
        else if (val(a, "--json", &v))
            opt.json = v;
        else if (val(a, "--baseline", &v))
            opt.baseline = v;
        else if (val(a, "--images", &v))
            opt.images = v;
        else if (val(a, "--top", &v))
            opt.top = atoi(v);
        else if (val(a, "--by", &v))
            opt.by = atoi(v);
        else if (val(a, "--root", &v))
            opt.root = v;
        else if (!strcmp(a, "--images-all"))
            opt.shots_all = true;
        else if (!strcmp(a, "--fails"))
            opt.fails = true;
        else if (!strcmp(a, "--quiet"))
            opt.quiet = true;
        else if (!strcmp(a, "--verbose"))
            opt.verbose = true;
        else if (!strcmp(a, "--list"))
            opt.list = true;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "wptrun: unknown option %s\n", a);
            return 2;
        }
    }
    if (!kinds)
        opt.kinds[WPT_TESTHARNESS] = opt.kinds[WPT_REFTEST] = opt.kinds[WPT_CRASHTEST] = true;
    if (opt.jobs < 1 || opt.jobs > MAX_JOBS || !(opt.mult > 0) || opt.mem_mb < 64 ||
        opt.sample < 0) {
        fprintf(stderr, "wptrun: a number is out of range\n");
        return 2;
    }
    if (opt.kinds[WPT_MANUAL] || opt.kinds[WPT_VISUAL]) {
        fprintf(stderr, "wptrun: only testharness, reftest, print-reftest and crashtest can run\n");
        return 2;
    }
    if (!opt.prefixes.n)
        vec_push(&opt.prefixes, "");
    return -1;
}

static int serve_ctl = -1;

/**
 * Start the server in a process of its own and learn its ports.
 * @return (bool)
 */
static bool serve(void) {
    int up[2], ctl[2];
    if (pipe(up) || pipe(ctl))
        return false;
    pid_t pid = fork();
    if (pid < 0)
        return false;
    if (!pid) {
        close(up[0]);
        close(ctl[1]);
        signal(SIGINT, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);
        const char* err = "?";
        WptServer* s    = wpt_serve_start(&(WptServeConfig){.root      = opt.root,
                                                            .support   = "third_party/wpt-support",
                                                            .ephemeral = true,
                                                            .verbose   = opt.verbose},
                                          &err);
        if (!s) {
            fprintf(stderr, "wptrun: server: %s\n", err);
            _exit(1);
        }
        int port[WPT_NPORTS];
        for (int i = 0; i < WPT_NPORTS; i++)
            port[i] = wpt_serve_port(s, (WptPort)i);
        if (!opt.verbose)
            freopen("/dev/null", "w", stderr);
        if (write(up[1], port, sizeof port) != sizeof port)
            _exit(1);
        char c;
        while (read(ctl[0], &c, 1) < 0 && errno == EINTR) {
        }
        _exit(0);
    }
    close(up[1]);
    close(ctl[0]);
    serve_ctl = ctl[1];
    bool ok   = read(up[0], cfg.port, sizeof cfg.port) == sizeof cfg.port;
    close(up[0]);
    return ok;
}

static char tmp_dir[PATH_MAX];
static const char* program;

/**
 * Return the path of a process slot's log file.
 * @param path (char*)
 * @param n (size_t)
 * @param slot (int)
 * @return (void)
 */
static void job_log(char* path, size_t n, int slot) {
    snprintf(path, n, "%s/log%d", tmp_dir, slot);
}

/**
 * Go on with a test in a program that is started anew; returns only when that fails.
 * @param t (const WptTest*)
 * @return (void)
 */
static void job_alone(const WptTest* t) {
    char arg[4][32], ports[WPT_NPORTS * 8];
    size_t n = 0;
    snprintf(arg[0], sizeof arg[0], "%d", out_fd);
    snprintf(arg[1], sizeof arg[1], "%g", cfg.mult);
    snprintf(arg[2], sizeof arg[2], "%d", cfg.verbose);
    snprintf(arg[3], sizeof arg[3], "%d", t->timeout_long | t->https << 1 | t->h2 << 2);
    for (int i = 0; i < WPT_NPORTS; i++)
        n += (size_t)snprintf(ports + n, sizeof ports - n, "%d,", cfg.port[i]);
    execl(program, program, "--alone", arg[0], arg[1], arg[2], arg[3], ports, t->path, t->url,
          NULL);
}

/**
 * Run the test that job_alone describes.
 * @param argv (char**)
 * @return (void)
 */
static _Noreturn void alone(char** argv) {
    const int flags   = atoi(argv[5]);
    const char* ports = argv[6];
    out_fd            = atoi(argv[2]);
    cfg.mult          = atof(argv[3]);
    cfg.verbose       = atoi(argv[4]);
    for (int i = 0; i < WPT_NPORTS && ports; i++, ports = strchr(ports, ',') + 1)
        cfg.port[i] = atoi(ports);
    child_main(&(WptTest){.kind         = WPT_TESTHARNESS,
                          .path         = argv[7],
                          .url          = argv[8],
                          .timeout_long = flags & 1,
                          .https        = flags & 2,
                          .h2           = flags & 4});
}

/**
 * Fork the process of one test.
 * @param j (Job*)
 * @param r (Res*)
 * @param slot (int)
 * @return (void)
 */
static void job_start(Job* j, Res* r, int slot) {
    int fd[2];
    char log[PATH_MAX];
    job_log(log, sizeof log, slot);
    if (pipe(fd))
        panic("wptrun: pipe: %s", strerror(errno));
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0)
        panic("wptrun: fork: %s", strerror(errno));
    if (!pid) {
        close(fd[0]);
        close(serve_ctl);
        out_fd = fd[1];
        for (int i = 3; i < 64; i++)
            if (i != out_fd)
                close(i);
        int null = open("/dev/null", O_RDWR);
        dup2(null, 0);
        dup2(null, 1);
        if (!opt.verbose) {
            int l = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (l >= 0)
                dup2(l, 2);
        }
        setrlimit(RLIMIT_CORE, &(struct rlimit){0, 0});
        setrlimit(RLIMIT_FSIZE, &(struct rlimit){256 << 20, 256 << 20});
        gfx_font_smoothing(false);
        if (needs_services(r->t))
            job_alone(r->t);
        child_main(r->t);
    }
    close(fd[1]);
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    f64 lim = test_limit(r->t) * (r->t->nrefs ? 1 + r->t->nrefs : 1) + 4000;
    *j      = (Job){.pid = pid, .fd = fd[0], .in = j->in, .r = r, .t0 = now_ms(), .limit = lim};
    j->in.n = 0;
}

/**
 * Return the text up to sep and move behind it.
 * @param s (Str*)
 * @param sep (char)
 * @return (Str)
 */
static Str field(Str* s, char sep) {
    ptrdiff_t k = str_find_ch(*s, sep);
    Str a       = k < 0 ? *s : str_sub(*s, 0, (size_t)k);
    *s          = k < 0 ? S("") : str_sub(*s, (size_t)k + 1, s->n);
    return a;
}

typedef struct Records {
    Buf results;
    Str first_error, how_ended;
    bool ended, in_teardown;
} Records;

/**
 * Note the stack of a crash or a hang.
 * @param r (Res*)
 * @param crashed (bool)
 * @param d (Str)
 * @return (void)
 */
static void read_stack(Res* r, bool crashed, Str d) {
    u64 head[2];
    memcpy(head, d.p, sizeof head);
    r->sig = (int)head[0];
    r->npc = (int)(d.n / 8 - 2);
    r->pc  = arena_array(&A, u64, r->npc);
    memcpy(r->pc, d.p + sizeof head, (size_t)r->npc * 8);
    if (crashed)
        r->msg = arena_printf(&A, "%s at address 0x%llx", strsignal(r->sig),
                              (unsigned long long)head[1]);
}

/**
 * Read the records a test's process sent. A final status goes straight into r.
 * @param in (Str)
 * @param r (Res*)
 * @param out (Records*)
 * @return (void)
 */
static void read_records(Str in, Res* r, Records* out) {
    u32 len;
    for (size_t at = 0; at + 5 <= in.n; at += len) {
        char type = in.p[at];
        memcpy(&len, in.p + at + 1, 4);
        at += 5;
        if (len > in.n - at)
            break;
        Str d = {in.p + at, len};
        if (type == 'R')
            buf_puts(&out->results, d);
        else if (type == 'F') {
            r->status = status_of(field(&d, 0x1f));
            r->blank |= str_eq(d, S("blank"));
            if (!str_eq(d, S("blank")))
                r->msg = arena_str(&A, d);
        } else if (type == 'X')
            out->first_error = d;
        else if (type == 'I')
            out->how_ended = d;
        else if (type == 'T')
            out->in_teardown = true;
        else if (type == 'Z')
            out->ended = true;
        else if ((type == 'C' || type == 'K') && len >= 24)
            read_stack(r, type == 'C', d);
    }
}

/**
 * Work out the result of a testharness test.
 * @param r (Res*)
 * @param records (const Records*)
 * @return (void)
 */
static void read_results(Res* r, const Records* records) {
    static const char *const subtest[]        = {"PASS", "FAIL", "TIMEOUT", "NOTRUN",
                                                 "PRECONDITION_FAILED"},
                             *const harness[] = {"OK", "ERROR", "TIMEOUT", "PRECONDITION_FAILED"};
    Str rest = buf_str(&records->results), head = field(&rest, 0x1e), code = field(&head, 0x1f);
    int c     = code.n ? code.p[0] - '0' : 1;
    r->status = harness[CLAMP(c, 0, 3)];
    r->msg    = arena_str(&A, head);
    while (rest.n) {
        Str one = field(&rest, 0x1e), kind = field(&one, 0x1f), name = field(&one, 0x1f);
        int k = kind.n ? CLAMP(kind.p[0] - '0', 0, 4) : 1;
        r->total++;
        if (!k)
            r->pass++;
        else
            vec_push(&r->fails,
                     (Fail){arena_str(&A, name), arena_str(&A, str_sub(one, 0, 600)), subtest[k]});
    }
    if (!r->msg.n && c && records->first_error.n)
        r->msg = arena_str(&A, records->first_error);
    if (c == 2)
        r->msg = arena_printf(&A, "%s%s" STR_FMT,
                              str_eq(records->how_ended, S("idle")) ? "went idle without finishing"
                                                                    : "ran out of time",
                              r->msg.n ? ": " : "", STR_ARG(r->msg));
}

/**
 * Return the line of a log that says why the process died: a sanitizer's finding or the last one.
 * @param log (Str)
 * @return (Str)
 */
static Str last_words(Str log) {
    Str last = {0};
    while (log.n) {
        Str line = str_trim(field(&log, '\n'));
        if (str_find(line, S("ERROR: AddressSanitizer")) >= 0 ||
            str_find(line, S("runtime error")) >= 0)
            return line;
        if (line.n)
            last = line;
    }
    return last;
}

/**
 * Describe how a process died that crashed or was killed.
 * @param j (const Job*)
 * @param slot (int)
 * @param exit_status (int)
 * @param in_teardown (bool)
 * @return (void)
 */
static void describe_death(const Job* j, int slot, int exit_status, bool in_teardown) {
    Res* r = j->r;
    if (in_teardown) {
        r->teardown = true;
        if (!r->status)
            r->status = "ERROR";
        r->msg = arena_printf(&A, STR_FMT "%s[%s in teardown]", STR_ARG(r->msg),
                              r->msg.n ? " " : "", j->killed ? "hang" : "crash");
        return;
    }
    r->status = j->oom ? "OOM" : j->killed ? "HANG" : "CRASH";
    if (j->oom)
        r->msg = arena_printf(&A, "over %d MB", opt.mem_mb);
    else if (j->killed)
        r->msg = S("did not return to the event loop");
    else if (!r->sig)
        r->msg = WIFSIGNALED(exit_status)
                     ? arena_printf(&A, "%s", strsignal(WTERMSIG(exit_status)))
                     : arena_printf(&A, "exit code %d", WEXITSTATUS(exit_status));
    char path[PATH_MAX];
    Buf log = {0};
    job_log(path, sizeof path, slot);
    if (!j->killed && !opt.verbose && (!r->sig || r->sig == SIGABRT) && file_read(path, &log)) {
        Str last = last_words(buf_str(&log));
        if (last.n)
            r->msg = arena_printf(&A, STR_FMT ": " STR_FMT, STR_ARG(r->msg),
                                  STR_ARG(str_sub(last, 0, 300)));
    }
    buf_free(&log);
}

/**
 * Take in the end of a test's process and work out its result from the records it sent.
 * @param j (Job*)
 * @param slot (int)
 * @return (void)
 */
static void job_finish(Job* j, int slot) {
    int exit_status = 0;
    while (waitpid(j->pid, &exit_status, 0) < 0 && errno == EINTR) {
    }
    close(j->fd);
    Res* r          = j->r;
    r->ms           = (int)(now_ms() - j->t0);
    Records records = {0};
    read_records(buf_str(&j->in), r, &records);
    if (records.results.n)
        read_results(r, &records);
    if (!records.ended || j->killed)
        describe_death(j, slot, exit_status, records.in_teardown || j->results_in);
    else if (r->sig == SIGUSR1)
        r->npc = 0;
    if (!r->status) {
        r->status = "ERROR";
        r->msg    = S("no result");
    }
    buf_free(&records.results);
    j->pid = 0;
}

/**
 * Kill a test that is over its limit of time or memory, after asking a hung one for its stack.
 * @param j (Job*)
 * @return (void)
 */
static void job_check(Job* j) {
    f64 now = now_ms();
    if (j->killed) {
        if (now - j->killed > 1500)
            kill(j->pid, SIGKILL);
        return;
    }
    if (child_memory(j->pid) >> 20 > (u64)opt.mem_mb) {
        j->oom    = true;
        j->killed = now;
        kill(j->pid, SIGUSR1);
        return;
    }
    if (now - j->t0 > j->limit) {
        j->killed = now;
        kill(j->pid, SIGUSR1);
    }
}

typedef struct Progress {
    size_t next, done, good, crashed, total;
    f64 start, told, checked;
} Progress;

/**
 * Read what a test's process has sent, without waiting. Too much of it ends the process.
 * @param j (Job*)
 * @return (void)
 */
static void job_read(Job* j) {
    char b[65536];
    for (;;) {
        ssize_t r = read(j->fd, b, sizeof b);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            j->eof |= !r;
            return;
        }
        buf_put(&j->in, b, (size_t)r);
        if (j->in.n > 512u << 20) {
            kill(j->pid, SIGKILL);
            j->eof = true;
        }
    }
}

/**
 * Wait for output of the running tests, at most 100 ms, and take in those that ended.
 * @param jobs (Job*)
 * @param p (Progress*)
 * @return (int)
 */
static int jobs_poll(Job* jobs, Progress* p) {
    struct pollfd f[MAX_JOBS];
    int slot[MAX_JOBS], k = 0, ended = 0;
    for (int i = 0; i < opt.jobs; i++)
        if (jobs[i].pid) {
            f[k]      = (struct pollfd){.fd = jobs[i].fd, .events = POLLIN};
            slot[k++] = i;
        }
    poll(f, (nfds_t)k, 100);
    for (int i = 0; i < k; i++) {
        Job* j = &jobs[slot[i]];
        if (f[i].revents)
            job_read(j);
        if (!j->eof)
            continue;
        job_finish(j, slot[i]);
        ended++;
        p->good += res_good(j->r);
        p->crashed += res_crashed(j->r);
        if (j->in.cap > 4u << 20)
            buf_free(&j->in);
    }
    p->done += (size_t)ended;
    return ended;
}

/**
 * Every 100 ms, check the limits of the running tests, or kill them all when stopping.
 * @param jobs (Job*)
 * @param p (Progress*)
 * @return (void)
 */
static void jobs_check(Job* jobs, Progress* p) {
    f64 now = now_ms();
    if (now - p->checked <= 100)
        return;
    p->checked = now;
    for (int i = 0; i < opt.jobs; i++) {
        if (!jobs[i].pid)
            continue;
        if (stopping)
            kill(jobs[i].pid, SIGKILL);
        else
            job_check(&jobs[i]);
    }
}

/**
 * Print the progress line: twice a second on a terminal, else every 20 seconds.
 * @param p (Progress*)
 * @return (void)
 */
static void tell_progress(Progress* p) {
    bool terminal = isatty(2);
    f64 now       = now_ms();
    if (opt.quiet || !p->done || now - p->told <= (terminal ? 500 : 20000))
        return;
    p->told = now;
    fprintf(stderr, "%s%zu/%zu  pass %zu  crash %zu  %.0f s%s", terminal ? "\r" : "", p->done,
            p->total, p->good, p->crashed, (now - p->start) / 1000, terminal ? "  " : "\n");
}

/**
 * Run tests, several at once, until all are done or the time is up.
 * @param v (Res*)
 * @param n (size_t)
 * @return (void)
 */
static void run_all(Res* v, size_t n) {
    Job jobs[MAX_JOBS] = {0};
    Progress p         = {.total = n, .start = now_ms()};
    p.told             = p.start;
    for (int running = 0; running || (p.next < n && !stopping);) {
        if (opt.secs > 0 && p.next < n && now_ms() - p.start > opt.secs * 1000) {
            fprintf(stderr, "wptrun: time is up, %zu of %zu tests were started\n", p.next, n);
            p.next = n;
        }
        for (int i = 0; i < opt.jobs && p.next < n && !stopping; i++)
            if (!jobs[i].pid) {
                job_start(&jobs[i], &v[p.next++], i);
                running++;
            }
        running -= jobs_poll(jobs, &p);
        jobs_check(jobs, &p);
        tell_progress(&p);
    }
    if (!opt.quiet && isatty(2) && n)
        fputc('\n', stderr);
    if (stopping) {
        for (size_t i = 0; i < n; i++)
            if (v[i].sig == 0 && v[i].status && res_crashed(&v[i]) &&
                (str_starts(v[i].msg, S("Killed")) || str_starts(v[i].msg, S("Terminated"))))
                v[i].status = NULL;
        fprintf(stderr, "wptrun: interrupted, %zu of %zu tests ran\n", p.done, n);
    }
    for (int i = 0; i < MAX_JOBS; i++)
        buf_free(&jobs[i].in);
}

/**
 * Look up all addresses of all stacks with one command.
 * @param v (Res*)
 * @param n (size_t)
 * @param syms (Map*)
 * @return (void)
 */
static void symbolize(Res* v, size_t n, Map* syms) {
    char in[PATH_MAX], cmd[3 * PATH_MAX];
    Dl_info self;
    VEC(u64) own = {0};
    Buf b        = {0};
    if (!dladdr((void*)(uintptr_t)symbolize, &self))
        return;
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < v[i].npc; k++) {
            u64 pc = v[i].pc[k], at = k ? pc - 1 : pc;
            char key[24];
            snprintf(key, sizeof key, "%llx", (unsigned long long)pc);
            if (map_has(syms, str_c(key)))
                continue;
            Dl_info d;
            bool ok = dladdr((void*)(uintptr_t)pc, &d);
            map_set(
                syms, str_c(key),
                (void*)(uintptr_t)arena_printf(&A, "%s", ok && d.dli_sname ? d.dli_sname : "?").p);
            if (ok && d.dli_fbase == self.dli_fbase) {
                vec_push(&own, pc);
                buf_printf(&b, "0x%llx\n", (unsigned long long)at);
            }
        }
    if (!own.n)
        return;
    snprintf(in, sizeof in, "%s/addrs", tmp_dir);
    file_write(in, buf_str(&b));
    buf_free(&b);
    FILE* f = symbols_command(cmd, sizeof cmd, self.dli_fbase, in) ? popen(cmd, "r") : NULL;
    char line[2048];
    for (size_t i = 0; f && i < own.n && fgets(line, sizeof line, f); i++) {
        Str s       = str_trim(str_c(line));
        ptrdiff_t k = str_find(s, S(" (in ")),
                  e = k < 0 ? -1 : str_find_ch(str_sub(s, (size_t)k + 5, s.n), ')');
        if (!s.n || str_starts(s, S("0x")))
            continue;
        Str name  = k < 0 ? s : str_sub(s, 0, (size_t)k),
            where = e < 0 ? S("") : str_sub(s, (size_t)k + 5 + (size_t)e + 1, s.n);
        char key[24];
        snprintf(key, sizeof key, "%llx", (unsigned long long)own.p[i]);
        map_set(
            syms, str_c(key),
            (void*)(uintptr_t)arena_printf(&A, STR_FMT STR_FMT, STR_ARG(name), STR_ARG(where)).p);
    }
    if (f)
        pclose(f);
    vec_free(&own);
    unlink(in);
}

/**
 * Run again what is worse than in the baseline, so that load on the machine is not reported.
 * @param v (Res*)
 * @param n (size_t)
 * @param old (const Map*)
 * @return (void)
 */
static void retry_worse(Res* v, size_t n, const Map* old) {
    VEC(Res) again = {0};
    VEC(size_t) at = {0};
    int k;
    for (size_t i = 0; i < n; i++) {
        const Res* o = v[i].status ? map_get(old, str_c(v[i].url)) : NULL;
        if (o && res_worse(&v[i], o, NULL, 0, &k)) {
            vec_push(&again, (Res){.url = v[i].url, .kind = v[i].kind, .t = v[i].t});
            vec_push(&at, i);
        }
    }
    if (again.n && !stopping) {
        fprintf(stderr, "wptrun: running %zu tests again that did worse than the baseline\n",
                again.n);
        run_all(again.p, again.n);
        for (size_t i = 0; i < again.n; i++) {
            Res *r = &again.p[i], *q = &v[at.p[i]];
            if (!r->status)
                continue;
            if (!res_worse(r, map_get(old, str_c(r->url)), NULL, 0, &k)) {
                vec_free(&q->fails);
                *q = *r;
            } else
                vec_free(&r->fails);
        }
    }
    vec_free(&again);
    vec_free(&at);
}

/**
 * Hash a URL for an order that is mixed but always the same.
 * @param url (const char*)
 * @return (u64)
 */
static u64 mix(const char* url) {
    u64 h = 0xcbf29ce484222325u;
    for (; *url; url++)
        h = (h ^ (u8)*url) * 0x100000001b3u;
    return h ^ h >> 29;
}

/**
 * Order tests in the mixed order, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_mix(const void* a, const void* b) {
    u64 x = mix(((const Res*)a)->url), y = mix(((const Res*)b)->url);
    return (x > y) - (x < y);
}

/**
 * Order tests by URL, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_url(const void* a, const void* b) {
    return strcmp(((const Res*)a)->url, ((const Res*)b)->url);
}

/**
 * Return true if the options select this test.
 * @param t (const WptTest*)
 * @return (bool)
 */
static bool wanted(const WptTest* t) {
    if (!opt.kinds[t->kind] || t->h2)
        return false;
    if (opt.filters.n) {
        bool any = false;
        for (size_t i = 0; i < opt.filters.n; i++)
            any |= strstr(t->url, opt.filters.p[i]) != NULL;
        if (!any)
            return false;
    }
    for (size_t i = 0; i < opt.skips.n; i++)
        if (strstr(t->url, opt.skips.p[i]))
            return false;
    u64 h = mix(t->url);
    return (opt.sample < 2 || h % (u64)opt.sample == 0) &&
           (int)(h / 64 % (u64)opt.shards) == opt.shard;
}

/**
 * Return the path of the file that a test's URL comes from: a/b.any.worker.html?x is made from
 * a/b.any.js.
 * @param url (const char*)
 * @return (Str)
 */
static Str test_source(const char* url) {
    static const char* const gen[] = {".any.", ".window.", ".worker."};
    const char* q                  = strpbrk(url, "?#");
    Str s                          = str_n(url, q ? (size_t)(q - url) : strlen(url));
    if (str_ends(s, S(".html")))
        for (size_t i = 0; i < ARRAY_LEN(gen); i++) {
            ptrdiff_t k = str_find(s, str_c(gen[i]));
            if (k >= 0)
                return arena_printf(&A, STR_FMT "%sjs", STR_ARG(str_sub(s, 0, (size_t)k)), gen[i]);
        }
    return arena_str(&A, s);
}

/**
 * List the tests that the options select. -1: *v has some, else the exit code.
 * @param v (ResVec*)
 * @param ms (WptManifest*)
 * @return (int)
 */
static int select_tests(ResVec* v, WptManifest* ms) {
    Map seen  = {0};
    size_t h2 = 0;
    for (size_t i = 0; i < opt.prefixes.n; i++) {
        const char* one = opt.prefixes.p[i];
        while (*one == '/')
            one++;
        Str src    = test_source(one);
        bool named = !str_eq(src, str_c(one));
        if (!wpt_manifest_scan(opt.root, src.p, &ms[i])) {
            fprintf(stderr, "wptrun: no such path in %s: %s\n", opt.root, one);
            return 2;
        }
        for (size_t k = 0; k < ms[i].n; k++) {
            const WptTest* t = &ms[i].v[k];
            h2 += t->h2;
            if (named && !str_starts(str_c(t->url + 1), str_c(one)))
                continue;
            if (!wanted(t) || map_has(&seen, str_c(t->url)) || (opt.max && (int)v->n >= opt.max))
                continue;
            map_set(&seen, str_c(t->url), (void*)1);
            vec_push(v, (Res){.url = t->url, .kind = wpt_kind_names[t->kind], .t = t});
        }
    }
    map_free(&seen);
    if (opt.list) {
        for (size_t i = 0; i < v->n; i++)
            printf("%s\t%s\n", v->p[i].kind, v->p[i].url);
        return 0;
    }
    if (v->n)
        return -1;
    fprintf(stderr, "wptrun: no tests%s\n", h2 ? " (HTTP/2 tests cannot run)" : "");
    return 2;
}

/**
 * Run the tests; with --time in a mixed order, so that what did run is a fair sample.
 * @param v (ResVec*)
 * @param old (const Map*)
 * @return (void)
 */
static void run_selected(ResVec* v, const Map* old) {
    dom_init();
    text_init();
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = {.sa_handler = on_int};
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    if (opt.secs > 0)
        qsort(v->p, v->n, sizeof *v->p, by_mix);
    run_all(v->p, v->n);
    if (opt.secs > 0) {
        qsort(v->p, v->n, sizeof *v->p, by_url);
        opt.secs = 0;
    }
    if (opt.baseline)
        retry_worse(v->p, v->n, old);
}

/**
 * Print the reports and write the JSON file. Returns the exit code.
 * @param v (ResVec*)
 * @param old (const Map*)
 * @return (int)
 */
static int report(ResVec* v, const Map* old) {
    Map syms = {0};
    int rc   = 0;
    symbolize(v->p, v->n, &syms);
    if (opt.fails)
        print_failures(v);
    messages(v->p, v->n);
    crashes(v->p, v->n, &syms);
    summary(v->p, v->n);
    if (opt.json && !write_json(opt.json, v->p, v->n, &syms)) {
        fprintf(stderr, "wptrun: cannot write %s\n", opt.json);
        rc = 2;
    }
    if (opt.baseline && !rc)
        rc = compare_baseline(v->p, v->n, old);
    map_free(&syms);
    return rc;
}

/**
 * Make the directory for logs. false: that failed, and the reason is printed.
 * @return (bool)
 */
static bool make_tmp_dir(void) {
    const char* base = getenv("TMPDIR");
    snprintf(tmp_dir, sizeof tmp_dir, "%s/wptrun-XXXXXX", base && *base ? base : "/tmp");
    if (mkdtemp(tmp_dir))
        return true;
    perror("wptrun: mkdtemp");
    return false;
}

/**
 * End the server, wait for it and remove the logs.
 * @return (void)
 */
static void clean_up(void) {
    if (serve_ctl >= 0)
        close(serve_ctl);
    while (wait(NULL) > 0) {
    }
    for (int i = 0; i < MAX_JOBS; i++) {
        char p[PATH_MAX];
        job_log(p, sizeof p, i);
        unlink(p);
    }
    rmdir(tmp_dir);
}

/**
 * Select tests, start the server, run them and report. Exit code 2: a mistake in the call or no
 * server.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    allow_forks(argv);
    program = argv[0];
    if (argc == 9 && !strcmp(argv[1], "--alone"))
        alone(argv);
    int rc = parse_args(argc, argv);
    if (rc >= 0) {
        if (rc)
            usage(stderr);
        return rc;
    }
    WptManifest* ms = xcalloc(opt.prefixes.n, sizeof *ms);
    ResVec v        = {0};
    Map old         = {0};
    rc              = select_tests(&v, ms);
    if (rc >= 0)
        return rc;
    if (opt.baseline && !read_json(opt.baseline, &old)) {
        fprintf(stderr, "wptrun: cannot read %s\n", opt.baseline);
        return 2;
    }
    if (!make_tmp_dir())
        return 2;
    cfg.mult      = opt.mult;
    cfg.images    = opt.images;
    cfg.verbose   = opt.verbose;
    cfg.shots_all = opt.shots_all;
    if (opt.images)
        mkdir(opt.images, 0755);
    rc = 2;
    if (serve()) {
        run_selected(&v, &old);
        rc = report(&v, &old);
    }
    clean_up();
    return rc;
}
