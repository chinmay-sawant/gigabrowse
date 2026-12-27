#include "paint_util.h"

/**
 * Paint a local page to a PNG file, or time its painting; without arguments do nothing.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc < 3)
        return 0;
    f32 w = argc > 3 ? strtof(argv[3], NULL) : 800, h = argc > 4 ? strtof(argv[4], NULL) : 600,
        k = argc > 5 ? strtof(argv[5], NULL) : 1, sy = argc > 6 ? strtof(argv[6], NULL) : 0;
    f64 t0  = now_ms();
    Page* p = page_file(argv[1], w, h, false);
    if (!p) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    f64 t1 = now_ms();
    box_set_scroll(layout_root(p->l), 0, sy);
    Surface* s = pu_paint(p, k, 0, sy, NULL);
    f64 t2     = now_ms();
    if (!strcmp(argv[2], "-t")) {
        f64 best = 1e9;
        for (int i = 0; i < 20; i++) {
            f64 a = now_ms();
            surface_free(pu_paint(p, k, 0, sy, NULL));
            best = MIN(best, now_ms() - a);
        }
        printf("load+layout %.1f ms, first paint %.2f ms, repaint %.2f ms\n", t1 - t0, t2 - t1,
               best);
    } else {
        Buf b = {0};
        png_encode(s, &b);
        file_write(argv[2], buf_str(&b));
        buf_free(&b);
    }
    surface_free(s);
    pu_free(p);
    return 0;
}
