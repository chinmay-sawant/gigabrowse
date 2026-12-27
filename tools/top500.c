#include "image.h"
#include "net.h"
#include "site_run.h"
#include "top500_report.h"
#include "top500_sites.h"
#include <dirent.h>
#include <math.h>
#include <poll.h>
#include <sys/stat.h>
#include <time.h>

enum {
    PAGE_MS       = 20000,
    STAY_MS       = 5500,
    VISIT_SECONDS = 45,
    ROBOTS_MS     = 15000,
    ROBOTS_MAX    = 512 << 10
};

static const char* g_browser = "build/release/browser";
static char g_run[512];

typedef struct Robots {
    Buf text;
    int status;
    bool done;
    char error[120];
} Robots;

/**
 * NetCallbacks.headers: keep the status.
 * @param ud (void*) Robots
 * @param r (const NetResponse*)
 * @return (void)
 */
static void robots_headers(void* ud, const NetResponse* r) { ((Robots*)ud)->status = r->status; }

/**
 * NetCallbacks.data: keep the text, up to what RFC 9309 asks for.
 * @param ud (void*) Robots
 * @param chunk (Str)
 * @return (void)
 */
static void robots_data(void* ud, Str chunk) {
    Robots* r = ud;
    buf_puts(&r->text, str_sub(chunk, 0, ROBOTS_MAX - MIN(r->text.n, (size_t)ROBOTS_MAX)));
}

/**
 * NetCallbacks.done: keep the error.
 * @param ud (void*) Robots
 * @param error (const char*)
 * @return (void)
 */
static void robots_done(void* ud, const char* error) {
    Robots* r = ud;
    r->done   = true;
    snprintf(r->error, sizeof r->error, "%s", error ? error : "");
}

/**
 * Ask a site whether it wants automated visits. Without a robots.txt it has nothing against them;
 * one that cannot be had because of an error of the server or the network means no.
 * @param r (SiteResult*) gets verdict and reason when the answer is no
 * @return (bool)
 */
static bool may_visit(SiteResult* r) {
    char url[128];
    Robots got = {0};
    snprintf(url, sizeof url, "https://%s/robots.txt", r->host);
    Net* net        = net_new(&(NetConfig){0});
    NetRequest* req = net_fetch(
        net, &(NetFetch){.method = S("GET"), .url = str_c(url), .cred = CRED_OMIT},
        &(NetCallbacks){
            .ud = &got, .headers = robots_headers, .data = robots_data, .done = robots_done});
    for (const f64 end = now_ms() + ROBOTS_MS; !got.done && now_ms() < end;) {
        struct pollfd f = {.fd = net_fd(net), .events = POLLIN};
        poll(&f, 1, 100);
        net_poll(net);
    }
    if (!got.done) {
        net_cancel(req);
        snprintf(got.error, sizeof got.error, "timeout: robots.txt");
    }
    net_free(net);
    if (*got.error) {
        r->verdict = SITE_UNREACHED;
        snprintf(r->reason, sizeof r->reason, "%.110s", got.error);
    } else if (got.status >= 500) {
        r->verdict = SITE_REFUSED;
        snprintf(r->reason, sizeof r->reason, "robots.txt: answer %d", got.status);
    } else if (got.status == 200 && !robots_allow(buf_str(&got.text))) {
        r->verdict = SITE_REFUSED;
        snprintf(r->reason, sizeof r->reason, "robots.txt");
    }
    buf_free(&got.text);
    return r->verdict == SITE_OK;
}

/**
 * Read a number after a word in the browser's report about its time.
 * @param log (Str)
 * @param word (Str)
 * @return (int) 0 when it is not there
 */
static int number_after(Str log, Str word) {
    char z[16];
    const ptrdiff_t line = str_find(log, S("milestones (ms):"));
    const Str rest       = str_sub(log, line < 0 ? log.n : (size_t)line, log.n);
    const ptrdiff_t at   = str_find(rest, word);
    if (at < 0)
        return 0;
    snprintf(z, sizeof z, "%.12s", rest.p + at + word.n);
    return atoi(z);
}

/**
 * Measure how much of the picture in a file has one colour.
 * @param path (const char*)
 * @return (f64) 1 when there is no picture
 */
static f64 picture_uniform(const char* path) {
    Buf file   = {0};
    Image* img = file_read(path, &file) ? image_decode(buf_str(&file)) : NULL;
    f64 share  = img && img->nframes ? site_uniform(img->frames[0].s) : 1;
    if (img)
        image_free(img);
    buf_free(&file);
    return share;
}

/**
 * Work out from what the browser left behind how the visit went.
 * @param run (const Run*)
 * @param out (Str) its stdout
 * @param err (Str) its stderr
 * @param png (const char*) the picture
 * @param r (SiteResult*)
 * @return (void)
 */
static void weigh(const Run* run, Str out, Str err, const char* png, SiteResult* r) {
    char message[sizeof r->error];
    const Str log     = err;
    const SiteFacts f = facts_read(out);
    r->secs10         = (int)lround(run->secs * 10);
    r->cpu_ms         = (int)run->cpu_ms;
    r->mb             = (int)run->mb;
    r->status         = f.status;
    r->text           = f.text;
    r->elements       = f.elements;
    r->images         = f.images;
    r->broken_images  = f.broken_images;
    r->load_ms        = number_after(err, S("  load "));
    while (site_next_error(&err, message, sizeof message))
        if (!r->errors++)
            snprintf(r->error, sizeof r->error, "%s", message);
    if (run->code >= 128) {
        r->verdict = SITE_CRASHED;
        snprintf(r->reason, sizeof r->reason, "signal %d", run->code - 128);
    } else if (run->code == 124) {
        r->verdict = SITE_HUNG;
        snprintf(r->reason, sizeof r->reason, "no end after %d s", VISIT_SECONDS);
    } else if (run->code || !f.there) {
        r->verdict = SITE_UNREACHED;
        if (str_find(log, S("only GET requests are allowed")) >= 0)
            snprintf(r->reason, sizeof r->reason, "wants a POST, and we send none");
        else
            snprintf(r->reason, sizeof r->reason, "exit code %d", run->code);
    } else
        site_judge(&f, picture_uniform(png), r);
    const int unsent = number_after(log, S("  unsent requests "));
    const size_t n   = strlen(r->reason);
    if (unsent && (r->verdict == SITE_BROKEN || r->verdict == SITE_BLANK))
        snprintf(r->reason + n, sizeof r->reason - n, "; %d requests that are no GET not sent",
                 unsent);
}

/**
 * Visit a site and add the line about it to results.tsv; run in a process of its own.
 * @param host (const char*)
 * @return (void)
 */
static void visit(const char* host) {
    SiteResult r = {0};
    char url[128], path[3][640], shot[660];
    static const char* const ends[] = {"out", "err", "png"};
    snprintf(r.host, sizeof r.host, "%s", host);
    snprintf(url, sizeof url, "https://%s/", host);
    for (int i = 0; i < 3; i++) {
        snprintf(path[i], sizeof path[i], "%s/%s.%s", g_run, host, ends[i]);
        unlink(path[i]);
    }
    snprintf(shot, sizeof shot, "--screenshot=%s", path[2]);
    if (may_visit(&r)) {
        char limit[32], stay[32], facts[sizeof site_facts + 8];
        Buf out = {0}, err = {0};
        snprintf(limit, sizeof limit, "--timeout=%d", PAGE_MS);
        snprintf(stay, sizeof stay, "--stay=%d", STAY_MS);
        snprintf(facts, sizeof facts, "--eval=%s", site_facts);
        const Run run = site_run((char*[]){(char*)g_browser, "--headless", "--get-only", "--block",
                                           "--timing", "--console", limit, stay,
                                           "--window-size=1280,800", shot, facts, url, NULL},
                                 path[0], path[1], VISIT_SECONDS);
        file_read(path[0], &out);
        file_read(path[1], &err);
        weigh(&run, buf_str(&out), buf_str(&err), path[2], &r);
        buf_free(&out);
        buf_free(&err);
    }
    Buf line = {0};
    result_write(&r, &line);
    snprintf(shot, sizeof shot, "%s/results.tsv", g_run);
    const int fd = open(shot, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0 || write(fd, line.p, line.n) != (ssize_t)line.n)
        fprintf(stderr, "top500: cannot write %s\n", shot);
    fprintf(stderr, "%-32s %-11s %s\n", host, site_verdicts[r.verdict], r.reason);
}

/**
 * Turn the name of a run, a day as 2026-12-26, into days since 1970.
 * @param name (const char*)
 * @return (long) -1 when it is no such name
 */
static long run_day(const char* name) {
    struct tm t = {0};
    char rest;
    if (sscanf(name, "%4d-%2d-%2d%c", &t.tm_year, &t.tm_mon, &t.tm_mday, &rest) != 3)
        return -1;
    t.tm_year -= 1900;
    t.tm_mon--;
    return (long)(timegm(&t) / 86400);
}

/**
 * Find the last run before a day.
 * @param dir (const char*)
 * @param before (long)
 * @param out (char*) its directory, or empty
 * @param cap (size_t)
 * @return (long) its day, or -1
 */
static long last_run(const char* dir, long before, char* out, size_t cap) {
    long best = -1;
    DIR* d    = opendir(dir);
    *out      = 0;
    for (struct dirent* e; d && (e = readdir(d));) {
        const long day = run_day(e->d_name);
        if (day <= best || day >= before)
            continue;
        best = day;
        snprintf(out, cap, "%s/%s", dir, e->d_name);
    }
    if (d)
        closedir(d);
    return best;
}

/**
 * Visit all sites that are named, or all that this run has not seen, some at the same time.
 * @param hosts (char* const*)
 * @param n (int) how many are named
 * @param most (size_t) this many of the table, when none is named
 * @param jobs (int)
 * @return (void)
 */
static void visit_all(char* const* hosts, int n, size_t most, int jobs) {
    SiteResults seen = {0};
    int running      = 0;
    results_load(g_run, &seen);
    for (size_t i = 0; i < (n ? (size_t)n : most); i++) {
        const char* host = n ? hosts[i] : top_sites[i];
        if (!n && results_find(&seen, host))
            continue;
        if (running == jobs) {
            wait(NULL);
            running--;
        }
        const pid_t pid = fork();
        if (!pid) {
            visit(host);
            _exit(0);
        }
        running += pid > 0;
    }
    while (wait(NULL) > 0) {
    }
    vec_free(&seen);
}

/**
 * Write the report of a run into its directory and to stdout.
 * @param run (const char*)
 * @param last (const char*) the run to compare with, or empty
 * @return (int) exit code
 */
static int report(const char* run, const char* last) {
    char path[600];
    Buf page = {0};
    if (!report_make(run, last, &page)) {
        fprintf(stderr, "top500: no results in %s\n", run);
        return 1;
    }
    snprintf(path, sizeof path, "%s/report.md", run);
    const bool ok = file_write(path, buf_str(&page));
    fwrite(page.p, 1, page.n, stdout);
    buf_free(&page);
    return ok ? 0 : 1;
}

/**
 * Tell whether the hosts that are named are such, and not options or paths.
 * @param hosts (char* const*)
 * @param n (int)
 * @return (bool)
 */
static bool hosts_fit(char* const* hosts, int n) {
    for (int i = 0; i < n; i++)
        if (strlen(hosts[i]) > 70 || !strchr(hosts[i], '.') ||
            strspn(hosts[i], "abcdefghijklmnopqrstuvwxyz0123456789.-") != strlen(hosts[i])) {
            fprintf(stderr, "top500: %s is no host\n", hosts[i]);
            return false;
        }
    return true;
}

/**
 * Visit the sites, or only write a report.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const char* dir = "build/top500";
    char last[512];
    int jobs    = 4;
    size_t most = ARRAY_LEN(top_sites);
    if (argc > 2 && !strcmp(argv[1], "report"))
        return report(argv[2], argc > 3 ? argv[3] : "");
    for (int c; (c = getopt(argc, argv, "j:n:d:b:")) != -1;) {
        if (c == '?')
            return 2;
        if (c == 'j')
            jobs = CLAMP(atoi(optarg), 1, 4);
        else if (c == 'n')
            most = (size_t)CLAMP(atoi(optarg), 1, (int)ARRAY_LEN(top_sites));
        else
            *(c == 'd' ? &dir : &g_browser) = optarg;
    }
    if (!hosts_fit(argv + optind, argc - optind))
        return 2;
    if (access(g_browser, X_OK) || (mkdir(dir, 0755) && errno != EEXIST)) {
        fprintf(stderr, "top500: no browser at %s, or no directory %s\n", g_browser, dir);
        return 2;
    }
    const time_t now = time(NULL);
    const long today = (long)(now / 86400);
    long day         = last_run(dir, today + 1, g_run, sizeof g_run);
    if (day < 0 || today - day >= 6) {
        char name[16];
        day = today;
        strftime(name, sizeof name, "%Y-%m-%d", gmtime(&now));
        snprintf(g_run, sizeof g_run, "%s/%s", dir, name);
        if (mkdir(g_run, 0755) && errno != EEXIST) {
            fprintf(stderr, "top500: cannot create %s\n", g_run);
            return 2;
        }
    }
    visit_all(argv + optind, argc - optind, most, jobs);
    last_run(dir, day, last, sizeof last);
    return report(g_run, last);
}
