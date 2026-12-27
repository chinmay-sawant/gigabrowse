#include "image.h"
#include "site_run.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHROME "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

typedef struct Site {
    const char *name, *url;
} Site;

static const Site sites[] = {
    {"example", "https://example.com/"},
    {"hn", "https://news.ycombinator.com/"},
    {"wiki", "https://en.wikipedia.org/wiki/Web_browser"},
    {"wikihome", "https://www.wikipedia.org/"},
    {"cnnlite", "https://lite.cnn.com/"},
    {"cnn", "https://www.cnn.com/"},
    {"bbc", "https://www.bbc.com/"},
    {"guardian", "https://www.theguardian.com/international"},
    {"nytimes", "https://www.nytimes.com/"},
    {"npr", "https://www.npr.org/"},
    {"mdn", "https://developer.mozilla.org/en-US/docs/Web/HTML"},
    {"github", "https://github.com/torvalds/linux"},
    {"githubhome", "https://github.com/"},
    {"gitlab", "https://about.gitlab.com/"},
    {"reddit", "https://old.reddit.com/"},
    {"stackoverflow", "https://stackoverflow.com/questions/tagged/c"},
    {"react", "https://react.dev/"},
    {"vue", "https://vuejs.org/"},
    {"svelte", "https://svelte.dev/"},
    {"next", "https://nextjs.org/"},
    {"tailwind", "https://tailwindcss.com/"},
    {"angular", "https://angular.dev/"},
    {"stripe", "https://stripe.com/"},
    {"apple", "https://www.apple.com/"},
    {"microsoft", "https://www.microsoft.com/en-us/"},
    {"ddg", "https://html.duckduckgo.com/html/?q=web+browser"},
    {"ddghome", "https://duckduckgo.com/"},
    {"google", "https://www.google.com/"},
    {"craigslist", "https://sfbay.craigslist.org/"},
    {"archive", "https://archive.org/"},
    {"amazon", "https://www.amazon.com/"},
    {"ebay", "https://www.ebay.com/"},
    {"imdb", "https://www.imdb.com/"},
    {"python", "https://docs.python.org/3/tutorial/index.html"},
    {"rust", "https://doc.rust-lang.org/book/"},
    {"w3c", "https://www.w3.org/TR/css-flexbox-1/"},
    {"wordpress", "https://wordpress.org/"},
    {"medium", "https://medium.com/"},
    {"devto", "https://dev.to/"},
    {"lobsters", "https://lobste.rs/"},
    {"arxiv", "https://arxiv.org/list/cs.PL/recent"},
    {"npm", "https://www.npmjs.com/package/react"},
    {"cloudflare", "https://www.cloudflare.com/"},
    {"linear", "https://linear.app/"},
    {"notion", "https://www.notion.com/"},
    {"figma", "https://www.figma.com/"},
    {"spotify", "https://open.spotify.com/"},
    {"youtube", "https://www.youtube.com/"},
    {"nasa", "https://www.nasa.gov/"},
    {"gov", "https://www.gov.uk/"},
    {"bing", "https://www.bing.com/"},
    {"ytwatch", "https://www.youtube.com/watch?v=dQw4w9WgXcQ"},
    {"githubpr", "https://github.com/facebook/react/pull/27798"},
    {"githubcode", "https://github.com/torvalds/linux/blob/master/kernel/fork.c"},
    {"vercel", "https://vercel.com/"},
    {"amazonin", "https://www.amazon.in/"},
    {"flipkart", "https://www.flipkart.com/"},
    {"booking", "https://www.booking.com/"},
    {"airbnb", "https://www.airbnb.com/"},
    {"x", "https://x.com/"},
    {"instagram", "https://www.instagram.com/"},
    {"linkedin", "https://www.linkedin.com/"},
    {"discord", "https://discord.com/"},
    {"slack", "https://slack.com/"},
    {"whatsapp", "https://web.whatsapp.com/"},
    {"gdocs", "https://docs.google.com/document/u/0/"},
    {"chatgpt", "https://chatgpt.com/"},
    {"claude", "https://claude.ai/"},
};
static const char *dir = "build/sites", *browser = "build/release/browser";
static bool chrome;
static int limit = 60;

/**
 * Write two PNG files side by side as a third; does nothing when one cannot be read.
 * @param left (const char*)
 * @param right (const char*)
 * @param to (const char*)
 * @return (void)
 */
static void compare(const char* left, const char* right, const char* to) {
    Buf a = {0}, b = {0}, out = {0};
    Image *l = file_read(left, &a) ? image_decode(buf_str(&a)) : NULL,
          *r = file_read(right, &b) ? image_decode(buf_str(&b)) : NULL;
    if (l && r && l->nframes && r->nframes) {
        const Surface* part[2] = {l->frames[0].s, r->frames[0].s};
        Surface* s = surface_new(part[0]->w + 10 + part[1]->w, MAX(part[0]->h, part[1]->h));
        if (s) {
            for (int y = 0; y < s->h; y++)
                for (int x = 0; x < s->w; x++)
                    s->px[(size_t)y * (size_t)s->stride + (size_t)x] = 0xFFFF00FFu;
            for (int i = 0, x = 0; i < 2; x += part[i++]->w + 10)
                for (int y = 0; y < part[i]->h; y++)
                    memcpy(s->px + (size_t)y * (size_t)s->stride + x,
                           part[i]->px + (size_t)y * (size_t)part[i]->stride,
                           (size_t)part[i]->w * sizeof *s->px);
            if (png_encode(s, &out))
                file_write(to, buf_str(&out));
            surface_free(s);
        }
    }
    if (l)
        image_free(l);
    if (r)
        image_free(r);
    buf_free(&a);
    buf_free(&b);
    buf_free(&out);
}

/**
 * Load one site, save its picture and output, and write the summary line.
 * @param s (const Site*)
 * @param line (char*)
 * @param cap (size_t)
 * @return (void)
 */
static void capture(const Site* s, char* line, size_t cap) {
    Arena a = {0};
#define P(...) ((char*)arena_printf(&a, __VA_ARGS__).p)
    char *png = P("%s/%s.png", dir, s->name), *ref = P("%s/%s.chrome.png", dir, s->name),
         *err = P("%s/%s.err", dir, s->name), *url = (char*)s->url;
    if (chrome) {
        char cwd[1024], *profile = P("%s/chrome.XXXXXX", dir);
        if (mkdtemp(profile) && getcwd(cwd, sizeof cwd)) {
            const char* root = *dir == '/' ? "" : P("%s/", cwd);
            site_run((char*[]){CHROME, "--headless=new", "--hide-scrollbars",
                               "--blink-settings=preferredColorScheme=1", "--no-first-run",
                               "--disable-sync", P("--user-data-dir=%s%s", root, profile),
                               "--window-size=1280,800", "--timeout=15000",
                               P("--screenshot=%s%s", root, ref), url, NULL},
                     "/dev/null", "/dev/null", 45);
            site_run((char*[]){"/bin/rm", "-rf", profile, NULL}, "/dev/null", "/dev/null", 20);
        }
    }
    unlink(png);
    Run r = site_run((char*[]){(char*)browser, "--headless", "--get-only", "--timing", "--console",
                               "--timeout=20000", "--window-size=1280,800",
                               P("--screenshot=%s", png), url, NULL},
                     P("%s/%s.out", dir, s->name), err, limit);
    Buf log    = {0};
    bool idle  = true;
    int errors = 0;
    file_read(err, &log);
    for (Str rest = buf_str(&log); rest.n;) {
        ptrdiff_t nl = str_find_ch(rest, '\n');
        Str l        = str_sub(rest, 0, nl < 0 ? rest.n : (size_t)nl);
        rest         = str_sub(rest, l.n + 1, rest.n);
        if (str_starts(l, S("not idle")))
            idle = false;
        if (str_starts(l, S("console: ")) &&
            (str_find(l, S("Error")) >= 0 || str_find(l, S("Uncaught")) >= 0))
            errors++;
    }
    snprintf(line, cap, "%-14s rc=%-3d %5.1fs %5ldMB idle=%s errors=%d\n", s->name, r.code, r.secs,
             r.mb, idle ? "yes" : "no", errors);
    if (chrome)
        compare(png, ref, P("%s/%s.cmp.png", dir, s->name));
    buf_free(&log);
    arena_free(&a);
}

/**
 * Capture real sites with the browser, in parallel, and print one line per site.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    int jobs = 3, running = 0;
    for (int c; (c = getopt(argc, argv, "cj:o:b:t:")) != -1;)
        switch (c) {
        case 'c':
            chrome = true;
            break;
        case 'j':
            jobs = CLAMP(atoi(optarg), 1, 16);
            break;
        case 'o':
            dir = optarg;
            break;
        case 'b':
            browser = optarg;
            break;
        case 't':
            limit = MAX(atoi(optarg), 1);
            break;
        default:
            fprintf(stderr,
                    "usage: sites [-c] [-j N] [-o DIR] [-b BROWSER] [-t SECONDS] [NAME...]\n");
            return 2;
        }
    if (access(browser, X_OK)) {
        fprintf(stderr, "sites: no browser at %s\n", browser);
        return 2;
    }
    if (mkdir(dir, 0755) && errno != EEXIST) {
        fprintf(stderr, "sites: cannot create %s\n", dir);
        return 2;
    }
    char (*line)[160] = mmap(NULL, sizeof *line * ARRAY_LEN(sites), PROT_READ | PROT_WRITE,
                             MAP_ANON | MAP_SHARED, -1, 0);
    if (line == MAP_FAILED)
        return 2;
    for (int k = optind; k < argc; k++) {
        bool known = false;
        for (size_t i = 0; i < ARRAY_LEN(sites); i++)
            known |= !strcmp(argv[k], sites[i].name);
        if (!known) {
            fprintf(stderr, "sites: no site called %s\n", argv[k]);
            return 2;
        }
    }
    for (size_t i = 0; i < ARRAY_LEN(sites); i++) {
        bool want = optind == argc;
        for (int k = optind; k < argc; k++)
            want |= !strcmp(argv[k], sites[i].name);
        if (!want)
            continue;
        if (running == jobs) {
            wait(NULL);
            running--;
        }
        fflush(stdout);
        pid_t pid = fork();
        if (!pid) {
            capture(&sites[i], line[i], sizeof line[i]);
            _exit(0);
        }
        if (pid > 0)
            running++;
    }
    while (wait(NULL) > 0) {
    }
    for (size_t i = 0; i < ARRAY_LEN(sites); i++)
        fputs(line[i], stdout);
    return 0;
}
