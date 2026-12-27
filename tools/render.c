#include "../tests/paint/paint_util.h"

/**
 * Render one local page without scripts to a PNG; with DUMP set also print its layout.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: render page.html out.png [width height scale scroll-y]\n");
        return 2;
    }
    f32 v[4] = {800, 600, 1, 0};
    for (int i = 0; i < 4 && i + 3 < argc; i++)
        v[i] = strtof(argv[i + 3], NULL);
    Page* p = page_file(argv[1], v[0], v[1], false);
    if (!p) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    if (getenv("DUMP")) {
        Buf d = {0};
        layout_dump(p->l, &d);
        fwrite(d.p, 1, d.n, stdout);
        buf_free(&d);
    }
    box_set_scroll(layout_root(p->l), 0, v[3]);
    Surface* s = pu_paint(p, v[2], 0, v[3], NULL);
    Buf b      = {0};
    bool ok    = s && png_encode(s, &b) && file_write(argv[2], buf_str(&b));
    if (!ok)
        fprintf(stderr, "cannot write %s\n", argv[2]);
    buf_free(&b);
    surface_free(s);
    pu_free(p);
    return !ok;
}
