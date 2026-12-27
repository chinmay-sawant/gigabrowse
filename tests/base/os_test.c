#include "../scratch.h"
#include "../test.h"
#include <signal.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>

#define NAME "a b\xC3\xA9 \xE6\x97\xA5\xF0\x9F\x98\x80.txt"

/**
 * Join a directory and a name.
 * @param out (char*) a ScratchPath
 * @param dir (const char*)
 * @param name (const char*)
 * @return (const char*) out
 */
static const char* join(char* out, const char* dir, const char* name) {
    snprintf(out, sizeof(ScratchPath), "%s/%s", dir, name);
    return out;
}

/**
 * Tell whether a file holds a text.
 * @param path (const char*)
 * @param want (Str)
 * @return (bool)
 */
static bool holds(const char* path, Str want) {
    Buf b   = {0};
    bool ok = file_read(path, &b) && str_eq(buf_str(&b), want);
    buf_free(&b);
    return ok;
}

/**
 * Check opening, reading and writing files.
 * @param dir (const char*)
 * @return (void)
 */
static void files(const char* dir) {
    ScratchPath a;
    join(a, dir, NAME);
    CHECK(os_open(a, OS_READ) < 0 && errno == ENOENT && !os_exists(a));
    int fd = os_open(a, OS_WRITE | OS_CREATE | OS_NEW);
    CHECK(fd >= 0 && os_write(fd, "one\n", 4) && os_sync(fd) && os_close(fd));
    CHECK(os_open(a, OS_WRITE | OS_CREATE | OS_NEW) < 0 && errno == EEXIST);
    CHECK(holds(a, S("one\n")) && scratch_private(a));
    fd = os_open(a, OS_WRITE | OS_APPEND);
    CHECK(fd >= 0 && os_write(fd, "\x1a\r\n", 3) && os_close(fd));
    CHECK(holds(a, S("one\n\x1a\r\n")));
    fd = os_open(a, OS_WRITE | OS_APPEND);
    CHECK(fd >= 0 && os_empty(fd) && os_write(fd, "one\n\x1a\r\n", 7) && os_close(fd));
    CHECK(holds(a, S("one\n\x1a\r\n")));
    OsStat st;
    CHECK(os_stat(a, &st) && st.file && !st.dir && st.size == 7);
    CHECK(fabs(st.mtime - wall_ms()) < 60000);
    CHECK(os_stat(dir, &st) && st.dir && !st.file && !os_stat("", &st));
    fd = os_open(a, OS_READ);
    CHECK(os_stat_fd(fd, &st) && st.size == 7 && os_readable(a));
    const char* m = os_map(fd, 7);
    CHECK(m && !memcmp(m, "one\n\x1a\r\n", 7));
    os_unmap(m, 7);
    char eight[8];
    CHECK(os_read(fd, eight, sizeof eight) == 7 && os_read(fd, eight, sizeof eight) == 0);
    os_close(fd);
}

/**
 * Check copies, replacing and removing files.
 * @param dir (const char*)
 * @return (void)
 */
static void copies(const char* dir) {
    ScratchPath a, c;
    char eight[8];
    join(c, dir, "copy");
    CHECK(file_write(join(a, dir, NAME), S("one\n\x1a\r\n")));
    int fd = os_open(a, OS_READ), own = os_copy_nameless(fd, c);
    CHECK(own >= 0 && os_read(own, eight, 8) == 7 && !memcmp(eight, "one", 3));
    os_close(own);
    os_close(fd);
    CHECK(!os_exists(c));
    fd = os_open(a, OS_WRITE | OS_EMPTY);
    CHECK(fd >= 0 && os_close(fd) && holds(a, S("")));
    CHECK(file_replace(a, S("three"), true) && holds(a, S("three")) && scratch_private(a));
    fd = os_open(a, OS_READ);
    CHECK(os_read_at(fd, eight, 8, 2) == 3 && !memcmp(eight, "ree", 3));
    CHECK(os_read_at(fd, eight, 8, 5) == 0 && os_read_at(fd, eight, 8, 1u << 20) == 0);
    os_from_network(fd, a, "Test");
    os_came_from(a, S("https://a.example/x"));
    os_close(fd);
    os_remove(join(c, dir, NAME ":Zone.Identifier"));
    CHECK(holds(a, S("three")) && os_remove(a) && !os_exists(a) && !os_remove(a));
}

/**
 * Check renaming, locks and directories.
 * @param dir (const char*)
 * @return (void)
 */
static void directories(const char* dir) {
    ScratchPath a, b, deep;
    join(a, dir, "a");
    join(b, dir, "b");
    CHECK(file_write(a, S("1")) && file_write(b, S("2")));
    int reader = os_open(b, OS_READ);
    CHECK(!os_rename_new(a, b) && holds(b, S("2")));
    const bool over = os_rename(a, b);
    char c          = 0;
    CHECK(os_read(reader, &c, 1) == 1 && c == '2');
    os_close(reader);
    if (!over) {
        printf("cannot replace a file that is open: Wine, or a disk that is not NTFS?\n");
        CHECK(!strcmp(os_brand.platform, "Win32") && holds(b, S("2")) && os_rename(a, b));
    }
    CHECK(holds(b, S("1")) && !os_exists(a));
    CHECK(os_rename_new(b, a) && holds(a, S("1")) && !os_exists(b));
    int l1 = os_open(a, OS_READ | OS_WRITE), l2 = os_open(a, OS_READ | OS_WRITE);
    CHECK(os_lock(l1) && !os_lock(l2));
    os_close(l1);
    CHECK(os_lock(l2));
    os_close(l2);
    CHECK(os_make_dir(join(b, dir, NAME "dir")) && os_make_dir(b));
    CHECK(os_make_dirs(join(deep, b, "x/y/z")) && file_write(join(deep, b, "x/y/z/f"), S("")));
    CHECK(!os_remove_dir(b) && os_exists(deep));
    int n    = 0;
    OsDir* d = os_dir_open(dir);
    for (const char* e; (e = os_dir_next(d)); n++)
        CHECK(!strcmp(e, "a") || !strcmp(e, NAME "dir"));
    os_dir_close(d);
    CHECK(n == 2 && !os_dir_open(join(deep, dir, "none")));
    os_dir_close(NULL);
    CHECK(!os_dir_next(NULL));
    Buf full = {0}, same = {0};
    CHECK(os_full_path(join(deep, b, "x/../../a"), &full) && os_full_path(a, &same));
    CHECK_STR(str_c(full.p), str_c(same.p));
    CHECK(os_is_path(str_c(full.p)) && !os_is_path(S("a/b")) && !os_is_path((Str){0}));
    buf_free(&full);
    buf_free(&same);
    for (OsFolder f = OS_HOME; f <= OS_DOWNLOADS; f++) {
        const char* p = os_folder(f);
        CHECK(os_is_path(str_c(p)) && p[strlen(p) - 1] != '/' && !strchr(p, '\\'));
    }
}

/**
 * Check files whose path is longer than the 260 letters that old functions of Windows take.
 * @param dir (const char*)
 * @return (void)
 */
static void long_paths(const char* dir) {
    char deep[4096], file[4200];
    size_t top = (size_t)snprintf(deep, sizeof deep, "%s/long", dir), at = top;
    for (int i = 0; i < 12; i++)
        at += (size_t)snprintf(deep + at, sizeof deep - at, "/%d %060d \xE6\x97\xA5\xC3\xA9", i, i);
    CHECK(at > 800 && os_make_dirs(deep) && os_make_dir(deep));
    snprintf(file, sizeof file, "%s/%s", deep, NAME);
    CHECK(file_write(file, S("far")) && file_replace(file, S("further"), true));
    CHECK(holds(file, S("further")) && os_readable(file) && !os_remove_dir(deep));
    OsStat st;
    CHECK(os_stat(file, &st) && st.file && st.size == 7);
    int n    = 0;
    OsDir* d = os_dir_open(deep);
    for (const char* e; (e = os_dir_next(d)); n++)
        CHECK_STR(str_c(e), S(NAME));
    os_dir_close(d);
    Buf full = {0};
    CHECK(n == 1 && os_full_path(file, &full) && full.n > 800 && os_is_path(str_c(full.p)));
    CHECK(holds(full.p, S("further")) && str_find(str_c(full.p), S("?")) < 0);
    buf_free(&full);
    CHECK(os_remove(file) && !os_exists(file));
    for (; at > top; deep[at] = 0) {
        CHECK(os_remove_dir(deep));
        while (deep[--at] != '/')
            ;
    }
    CHECK(os_remove_dir(deep) && !os_exists(deep));
}

/**
 * Check that a file with a name that the system calls safe is one, with that name.
 * @param dir (const char*)
 * @return (void)
 */
static void names(const char* dir) {
    static const char* const some[] = {"a.txt",       NAME,           "what? <b>*|\"c\".pdf",
                                       "nul",         "CON.txt",      "com1.tar.gz",
                                       "lpt\xC2\xB9", "aux .c",       "ends. . .",
                                       "desktop.ini", "a.LNK",        "x.library-ms",
                                       "command",     "com10.js",     "nullable.c",
                                       "a.",          "C:\\x\\..\\y", "x.{0-1}"};
    for (size_t i = 0; i < ARRAY_LEN(some); i++) {
        ScratchPath path;
        Buf name = {0}, twice = {0};
        buf_puts(&name, str_c(some[i]));
        os_safe_name(&name);
        buf_puts(&twice, buf_str(&name));
        os_safe_name(&twice);
        CHECK_STR(buf_str(&twice), buf_str(&name));
        snprintf(path, sizeof path, "%s/names", dir);
        CHECK(os_make_dir(path));
        snprintf(path, sizeof path, "%s/names/" STR_FMT, dir, STR_ARG(buf_str(&name)));
        CHECK(file_write(path, S("x")) && holds(path, S("x")));
        snprintf(path, sizeof path, "%s/names", dir);
        OsDir* d      = os_dir_open(path);
        const char* e = os_dir_next(d);
        CHECK_STR(str_c(e ? e : ""), buf_str(&name));
        os_dir_close(d);
        CHECK(scratch_free(path));
        buf_free(&name);
        buf_free(&twice);
    }
    Buf plain = {0};
    buf_puts(&plain, S(NAME));
    os_safe_name(&plain);
    CHECK_STR(buf_str(&plain), S(NAME));
    buf_free(&plain);
}

/**
 * Tell where on the stack of a new thread it is, and between which bounds.
 * @param arg (void*) three pointers
 * @return (void*)
 */
static void* on_stack(void* arg) {
    char** out = arg;
    os_thread_name("os_test");
    char here = 0;
    os_stack_bounds(&out[0], &out[1]);
    __atomic_store_n(&out[2], &here, __ATOMIC_RELEASE);
    return NULL;
}

/**
 * Check memory, threads and clocks.
 * @return (void)
 */
static void machine(void) {
    char* p = os_block_new(1000, 256);
    CHECK(p && !((uintptr_t)p & 255));
    memset(p, 1, 1000);
    os_block_free(p);
    const size_t big = 4 << 20;
    p                = os_mem_new(big, 1 << 20);
    CHECK(p && !((uintptr_t)p & ((1 << 20) - 1)) && !p[0] && !p[big - 1]);
    memset(p, 7, big);
    CHECK(os_mem_used() > big);
    CHECK(wall_ms() - os_started() > -1000 && wall_ms() - os_started() < 600000);
    CHECK(os_cpu_time() > 0 && os_cpu_time() < 600000);
    os_mem_idle(p, big);
    os_mem_use(p, big);
    memset(p, 8, big);
    CHECK(p[big - 1] == 8);
    os_mem_free(p, big);
    p = os_mem_reserve(1ull << 32);
    CHECK(p && os_mem_commit(p + (1 << 20), 1 << 16));
    p[1 << 20] = p[(1 << 20) + 65535] = 3;
    os_mem_free(p, 1ull << 32);
    os_mem_trim();
    char* volatile spot[3] = {0};
    CHECK(os_thread(on_stack, (void*)spot, 1 << 20));
    while (!__atomic_load_n(&spot[2], __ATOMIC_ACQUIRE))
        os_sleep(1);
    CHECK(spot[0] < spot[2] && spot[2] < spot[1] && spot[1] - spot[0] >= 1 << 18);
    char here, *low, *high;
    os_stack_bounds(&low, &high);
    CHECK(low < &here && &here < high && os_cpus() >= 1 && os_fast_cpus() >= 1 &&
          os_fast_cpus() <= os_cpus());
    f64 t = os_clock();
    os_sleep(30);
    CHECK(os_clock() - t >= 29 && os_clock() - t < 5000);
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t c  = PTHREAD_COND_INITIALIZER;
    pthread_mutex_lock(&m);
    t = os_clock();
    os_cond_wait(&c, &m, 30);
    CHECK(os_clock() - t < 5000);
    pthread_mutex_unlock(&m);
    u8 r[2][32] = {0};
    os_random(r[0], 32);
    os_random(r[1], 32);
    CHECK(memcmp(r[0], r[1], 32) != 0);
}

/**
 * Check time zones: the names and the rules of the system.
 * @return (void)
 */
static void zones(void) {
    char name[128];
    static const f64 years[] = {-9000, -15e8,         -1e6,          0,
                                1e6,   32535215999.0, 32535302400.0, 253402214400.0};
    for (size_t i = 0; i < ARRAY_LEN(years); i++) {
        struct tm at = {0};
        time_t t     = (time_t)years[i];
        CHECK(os_local_time(t, &at) && mktime(&at) == t);
        CHECK(fabs((at.tm_year - 70) * 31556952.0 + at.tm_yday * 86400.0 - years[i]) < 3 * 86400);
    }
    struct tm last = {.tm_year = 8099, .tm_mon = 11, .tm_mday = 31, .tm_hour = 23},
              old  = {.tm_mday = 1};
    CHECK(timegm(&last) == 253402297200 && timegm(&old) == -2208988800);
    struct tm tm;
    CHECK(os_zone_name(name, sizeof name) && *name && os_local_time(0, &tm) && tm.tm_year >= 69);
    static const char* some[] = {"Europe/Berlin", "America/New_York", "Asia/Kolkata", "UTC"};
    for (size_t i = 0; i < ARRAY_LEN(some); i++) {
        Buf b = {0};
        CHECK(os_zone_file(some[i], &b) && b.n > 44 && !memcmp(b.p, "TZif", 4));
        buf_free(&b);
    }
    Buf b = {0};
    CHECK(!os_zone_file("Nowhere/Land", &b) && !os_zone_file("../../etc/passwd", &b));
    CHECK(!os_zone_file("", &b) && !b.n);
    buf_free(&b);
}

/**
 * Answer one connection: send back what comes until the other side has nothing more.
 * @param arg (void*) the listening socket
 * @return (void*)
 */
static void* echo(void* arg) {
    int s = os_accept((int)(intptr_t)arg);
    char b[4096];
    for (ptrdiff_t n; (n = os_recv(s, b, sizeof b)) > 0;)
        for (ptrdiff_t at = 0, k; at < n; at += k)
            if ((k = os_send(s, b + at, (size_t)(n - at))) <= 0)
                return NULL;
    os_sock_finish(s);
    os_sock_close(s);
    return NULL;
}

/**
 * Send 1 MB through the echo and read it back, both sides pushing at once.
 * @param l (OsLoop*)
 * @param s (int)
 * @return (size_t) how much of it came back unchanged
 */
static size_t through(OsLoop* l, int s) {
    enum { ALL = 1 << 20 };

    size_t sent = 0, got = 0;
    bool open     = false;
    const f64 end = os_clock() + 20000;
    while (got < ALL && os_clock() < end) {
        OsEvent ev[4];
        int n = os_loop_wait(l, ev, 4, 1000);
        for (int i = 0; i < n; i++)
            if (!open && ev[i].ud)
                open = os_connect_result(&ev[i]) == 0;
        for (ptrdiff_t k = 1; open && sent < ALL && k > 0;) {
            char b[1000];
            const size_t m = MIN(sizeof b, ALL - sent);
            for (size_t i = 0; i < m; i++)
                b[i] = (char)((sent + i) * 31 >> 3);
            k = os_send(s, b, m);
            if (k > 0)
                sent += (size_t)k;
            if (k > 0 && sent == ALL)
                os_sock_finish(s);
        }
        char b[3000];
        for (ptrdiff_t k; open && (k = os_recv(s, b, sizeof b)) > 0;)
            for (ptrdiff_t i = 0; i < k; i++, got++)
                if (b[i] != (char)(got * 31 >> 3))
                    return 0;
    }
    return got;
}

/**
 * Wake a loop, or ring a bell, a little later.
 * @param arg (void*) an OsLoop*
 * @return (void*)
 */
static void* wake_later(void* arg) {
    os_sleep(30);
    os_loop_wake(arg);
    return NULL;
}

/**
 * Check a server of one thread: a loop that tells of who connects, and calls that never wait.
 * @return (void)
 */
static void guests(void) {
    OsAddr a;
    os_addr_parse("127.0.0.1", &a);
    a.port    = 0;
    int error = 0, mark, srv = os_listen(&a), s = -1;
    OsLoop* l = os_loop_new();
    OsEvent ev[4];
    char b[8];
    os_sock_no_wait(srv);
    os_loop_add(l, srv, &mark);
    CHECK(os_accept(srv) < 0);
    const int c = os_connect(&a, &error);
    for (int i = 0; i < 100 && s < 0; i++)
        if (os_loop_wait(l, ev, 4, 100) > 0)
            s = os_accept(srv);
    CHECK(s >= 0);
    os_sock_no_wait(s);
    CHECK(os_recv(s, b, sizeof b) == -1 && os_net_error() == EAGAIN);
    os_loop_add(l, s, &mark);
    CHECK(os_sock_wait(c, true, 5000) && os_send(c, "hey", 3) == 3);
    ptrdiff_t n = -1;
    for (int i = 0; i < 100 && n < 0; i++)
        if (os_loop_wait(l, ev, 4, 100) > 0)
            n = os_recv(s, b, sizeof b);
    CHECK(n == 3);
    os_loop_remove(l, s);
    os_loop_remove(l, srv);
    os_sock_close(c);
    os_sock_close(s);
    os_sock_close(srv);
    os_loop_free(l);
}

/**
 * Check addresses, sockets and the event loop.
 * @return (void)
 */
static void network(void) {
    OsAddr a, found[8];
    size_t n = 0;
    CHECK(os_addr_parse("127.0.0.1", &a) && !a.v6 && a.ip[0] == 127 && a.ip[3] == 1);
    CHECK(!os_addr_parse("127.0.0.1x", &a) && !os_addr_parse("localhost", &a));
    CHECK(os_addr_parse("::1", &a) && a.v6 && a.ip[15] == 1);
    CHECK(os_lookup("localhost", found, 8, &n) == OS_LOOKUP_OK && n > 0);
    CHECK(os_lookup("no-such-name.invalid", found, 8, &n) != OS_LOOKUP_OK);
    os_addr_parse("127.0.0.1", &a);
    a.port  = 0;
    int srv = os_listen(&a), error = 0;
    CHECK(srv >= 0 && a.port);
    CHECK(os_thread(echo, (void*)(intptr_t)srv, 0));
    OsLoop* l = os_loop_new();
    int s     = os_connect(&a, &error), mark;
    CHECK(l && s >= 0);
    os_loop_add(l, s, &mark);
    CHECK(through(l, s) == 1 << 20);
    os_loop_remove(l, s);
    os_sock_close(s);
    os_sock_close(srv);
    OsEvent ev[4];
    CHECK(os_loop_wait(l, ev, 4, 0) == 0);
    CHECK(os_thread(wake_later, l, 0));
    CHECK(os_loop_wait(l, ev, 4, 10000) == 1 && !ev[0].ud);
    s = os_connect(&a, &error);
    if (s >= 0) {
        os_loop_add(l, s, &mark);
        for (int i = 0; i < 100 && (error = EINPROGRESS) == EINPROGRESS; i++)
            if (os_loop_wait(l, ev, 4, 100) > 0 &&
                (error = os_connect_result(&ev[0])) != EINPROGRESS)
                break;
        os_loop_remove(l, s);
        os_sock_close(s);
    }
    CHECK(error == ECONNREFUSED);
    os_loop_free(l);
    guests();
    OsBell b;
    CHECK(os_bell_new(&b) && !os_bell_wait(b.fd, 0));
    os_bell_ring(&b);
    os_bell_ring(&b);
    CHECK(os_bell_wait(b.fd, 1000));
    os_bell_quiet(&b);
    CHECK(!os_bell_wait(b.fd, 0));
    os_bell_free(&b);
}

/**
 * Count a file with root certificates.
 * @param ud (void*) an int
 * @param path (const char*)
 * @return (void)
 */
static void root_file(void* ud, const char* path) { *(int*)ud += os_readable(path) ? 100 : 0; }

/**
 * Count a root certificate.
 * @param ud (void*) an int
 * @param cert (Str)
 * @return (bool)
 */
static bool root_der(void* ud, Str cert) {
    ++*(int*)ud;
    return cert.n > 100 && (u8)cert.p[0] == 0x30;
}

/**
 * Check fonts, roots, the proxy and what the system says about itself.
 * @return (void)
 */
static void settings(void) {
    int roots = 0;
    os_roots(root_file, root_der, &roots);
    CHECK(roots > 10);
    CHECK(!os_trusts(NULL, 0, "x.example") && !os_trusts(&S("0\x03junk"), 1, "x.example"));
    OsProxy p;
    memset(&p, 1, sizeof p);
    os_proxy(true, "example.com", &p);
    CHECK(p.kind == OS_PROXY_NONE || (p.host[0] && p.port > 0 && p.port < 65536));
    CHECK(os_font_dir(0) && os_is_path(str_c(os_font_dir(0))));
    Buf b = {0};
    os_describe(&b);
    CHECK(b.n > 3 && os_brand.agent && os_brand.platform && os_brand.hint && os_brand.show_file);
    CHECK(!os_app_folder("No Such Browser"));
    buf_free(&b);
}

/**
 * Check child processes: arguments, output, exit code, killing.
 * @param self (const char*) this program
 * @return (void)
 */
static void children(const char* self) {
    static const char odd[] = "a \"b\\\" \\\\ %PATH% " NAME;
    const char* say[]       = {self, "say", odd, "", NULL};
    OsChild c;
    CHECK(os_spawn(say, true, &c));
    Buf out = {0};
    char b[100];
    for (ptrdiff_t n; (n = os_read(c.out, b, sizeof b)) > 0;)
        buf_put(&out, b, (size_t)n);
    int code = -5;
    CHECK(os_child_done(&c, 10000, &code) && code == 7);
    CHECK_STR(buf_str(&out), S("a \"b\\\" \\\\ %PATH% " NAME "||"));
    buf_free(&out);
    const char* sleep[] = {self, "sleep", NULL};
    CHECK(os_spawn(sleep, false, &c) && c.out < 0 && !os_child_done(&c, 50, &code));
    os_child_kill(&c);
    const char* none[] = {"/no/such/program", NULL};
    CHECK(!os_spawn(none, false, &c) || (os_child_done(&c, 10000, &code) && code != 0));
    CHECK(os_pid() > 0);
}

/**
 * Check a lock against another process, as when the browser is started twice, and that it goes with
 * the process that has it, however that ends.
 * @param self (const char*) this program
 * @param dir (const char*)
 * @return (void)
 */
static void lock_between(const char* self, const char* dir) {
    ScratchPath path;
    join(path, dir, NAME ".lock");
    CHECK(file_write(path, S("x")));
    const char* hold[] = {self, "lock", path, "", NULL};
    OsChild c;
    char b[1];
    int code = 0;
    CHECK(os_spawn(hold, true, &c) && os_read(c.out, b, 1) == 1 && b[0] == 'y');
    int fd = os_open(path, OS_READ | OS_WRITE);
    CHECK(fd >= 0 && !os_lock(fd) && holds(path, S("x")));
    os_child_kill(&c);
    CHECK(os_child_done(&c, 10000, &code) && code != 0);
    CHECK(os_lock(fd));
    CHECK(os_spawn(hold, true, &c) && os_read(c.out, b, 1) == 1 && b[0] == 'n');
    CHECK(os_child_done(&c, 10000, &code) && code == 0);
    os_close(fd);
}

static const char* last_words;

/**
 * Write down how the program dies.
 * @param sig (int)
 * @param null (bool)
 * @param context (void*)
 * @return (void)
 */
static void dying(int sig, bool null, void* context) {
    int fd = os_open(last_words, OS_WRITE | OS_CREATE | OS_EMPTY);
    os_write(fd, sig == SIGABRT ? "A" : sig == SIGSEGV ? "S" : "?", 1);
    os_write(fd, null ? "0" : "1", 1);
    os_write(fd, context ? "c" : "-", 1);
    os_close(fd);
}

/**
 * Die, with a function that wants to know.
 * @param how (const char*)
 * @param path (const char*)
 * @return (int)
 */
__attribute__((no_sanitize("address", "undefined"))) static int die(const char* how,
                                                                    const char* path) {
    last_words = path;
    os_death_watch(dying);
    if (*how == '-')
        os_death_watch(NULL);
    if (*how == 'a')
        abort();
    *(volatile int*)8 = 1;
    return 0;
}

/**
 * Check that a program can write down that it dies, and still does.
 * @param self (const char*) this program
 * @param dir (const char*)
 * @return (void)
 */
static void deaths(const char* self, const char* dir) {
    static const char* const is[][2] = {{"null", "S0c"}, {"abort", "A1c"}, {"-", ""}};
    ScratchPath path;
    join(path, dir, NAME ".end");
    for (int i = 0; i < 3; i++) {
        OsChild c;
        int code           = 0;
        const char* argv[] = {self, "die", is[i][0], path, NULL};
        CHECK(os_spawn(argv, false, &c) && os_child_done(&c, 20000, &code) && code != 0);
        if (is[i][1][0])
            CHECK(holds(path, str_c(is[i][1])));
        else
            CHECK(!os_exists(path));
        os_remove(path);
    }
}

/**
 * Check the search for bytes against a plain one, with few letters, so that much nearly fits.
 * @return (void)
 */
static void searches(void) {
    char hay[600], needle[300];
    u32 seed = 5;
    int bad  = 0;
    for (int round = 0; round < 60000; round++) {
        const size_t n = (seed = seed * 1103515245 + 12345) >> 16 & 511;
        const size_t m = round & 1 ? (seed >> 8) % 6 + 1 : (seed >> 8) % 290 + 1;
        for (size_t i = 0; i < n; i++)
            hay[i] = (char)('a' + ((seed = seed * 1103515245 + 12345) >> 16) % (round % 3 + 1));
        for (size_t i = 0; i < m; i++)
            needle[i] = n > m && round % 5 ? hay[n - m + i] : 'a';
        ptrdiff_t at = -1;
        for (size_t i = 0; at < 0 && i + m <= n; i++)
            if (!memcmp(hay + i, needle, m))
                at = (ptrdiff_t)i;
        bad += str_find(str_n(hay, n), str_n(needle, m)) != at;
    }
    CHECK(!bad);
}

/**
 * Test the system layer; as a child, print the arguments or sleep.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    if (argc > 3 && !strcmp(argv[1], "say")) {
        os_write(1, argv[2], strlen(argv[2]));
        os_write(1, "|", 1);
        os_write(1, argv[3], strlen(argv[3]));
        os_write(1, "|", 1);
        return 7;
    }
    if (argc > 2 && !strcmp(argv[1], "lock")) {
        const bool mine = os_lock(os_open(argv[2], OS_READ | OS_WRITE));
        os_write(1, mine ? "y" : "n", 1);
        os_sleep(mine ? 20000 : 0);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "die"))
        return die(argv[2], argv[3]);
    if (argc > 1) {
        os_sleep(20000);
        return 0;
    }
    ScratchPath dir;
    if (!scratch_new(dir, "os test"))
        return 1;
    files(dir);
    copies(dir);
    directories(dir);
    long_paths(dir);
    names(dir);
    machine();
    searches();
    zones();
    network();
    settings();
    children(argv[0]);
    lock_between(argv[0], dir);
    deaths(argv[0], dir);
    CHECK(scratch_free(dir) && !os_exists(dir));
    TEST_DONE();
}
