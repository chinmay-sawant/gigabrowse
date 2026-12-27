#include "engine.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <sys/resource.h>
#include <unistd.h>

typedef struct Bench {
    int w, h, frames, rounds;
    f32 scale, step;
    const char* png;
} Bench;

/**
 * Return the CPU time of all threads of this process, in milliseconds.
 * @return (f64)
 */
static f64 cpu_ms(void) {
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return (f64)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e3 +
           (f64)(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e3;
}

/**
 * Mix all pixels of a surface into a hash.
 * @param s (const Surface*)
 * @param h (u64)
 * @return (u64)
 */
static u64 mix(const Surface* s, u64 h) {
    const size_t n = (size_t)s->stride * (size_t)s->h;
    for (size_t i = 0; i < n; i++)
        h = (h ^ s->px[i]) * 0x100000001B3ull;
    return h;
}

/**
 * Scroll through the page once per round, and print the times of the best round.
 * @param p (Page*)
 * @param o (const Bench*)
 * @return (void)
 */
static void bench(Page* p, const Bench* o) {
    Surface* s = surface_new((int)((f32)o->w * o->scale), (int)((f32)o->h * o->scale));
    f64 best = INFINITY, cpu = INFINITY, worst = 0, first = 0;
    u64 hash = 0xCBF29CE484222325ull;
    for (int r = 0; r < o->rounds; r++) {
        f64 wall = 0, used = 0, top = 0;
        for (int i = 0; i < o->frames; i++) {
            page_scroll_to(p, 0, (f32)i * o->step, false);
            page_update_rendering(p);
            const f64 c0 = cpu_ms(), t0 = now_ms();
            page_paint(p, s);
            const f64 t = now_ms() - t0;
            used += cpu_ms() - c0;
            wall += t;
            top   = MAX(top, t);
            first = r || i ? first : t;
            if (r == o->rounds - 1)
                hash = mix(s, hash);
        }
        if (wall < best) {
            best  = wall;
            worst = top;
        }
        cpu = MIN(cpu, used);
    }
    printf("wall %.3f  cpu %.3f  slowest %.2f  first %.2f ms  hash %016llx\n", best / o->frames,
           cpu / o->frames, worst, first, (unsigned long long)hash);
    Buf b = {0};
    if (o->png && png_encode(s, &b))
        file_write(o->png, buf_str(&b));
    buf_free(&b);
    surface_free(s);
}

/**
 * Load a page and time its painting.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Bench o = {.w = 1280, .h = 800, .frames = 60, .rounds = 5, .scale = 2, .step = 40};
    for (int c; (c = getopt(argc, argv, "w:h:x:n:d:r:p:")) != -1;) {
        const int v = c == 'p' ? 0 : atoi(optarg);
        switch (c) {
        case 'w':
            o.w = CLAMP(v, 1, 8192);
            break;
        case 'h':
            o.h = CLAMP(v, 1, 8192);
            break;
        case 'x':
            o.scale = (f32)CLAMP(v, 1, 4);
            break;
        case 'n':
            o.frames = CLAMP(v, 1, 100000);
            break;
        case 'd':
            o.step = (f32)atof(optarg);
            break;
        case 'r':
            o.rounds = CLAMP(v, 1, 1000);
            break;
        case 'p':
            o.png = optarg;
            break;
        default:
            return 2;
        }
    }
    if (optind + 1 != argc) {
        fprintf(stderr, "usage: paintbench [-w W] [-h H] [-x SCALE] [-n FRAMES] [-d STEP] "
                        "[-r ROUNDS] [-p PNG] URL|FILE\n");
        return 2;
    }
    Buf url = {0};
    char real[PATH_MAX];
    if (realpath(argv[optind], real)) {
        buf_puts(&url, S("file://"));
        url_percent_encode(str_c(real), "path", &url);
    } else
        buf_puts(&url, str_c(argv[optind]));
    Browser* b = browser_new(&(BrowserConfig){.get_only = true});
    if (!b)
        return 1;
    Page* p = page_new(b, &(PageHost){0}, o.w, o.h, o.scale);
    page_navigate(p, buf_str(&url));
    page_run(p, 20000);
    bench(p, &o);
    buf_free(&url);
    page_free(p);
    browser_free(b);
    return 0;
}
