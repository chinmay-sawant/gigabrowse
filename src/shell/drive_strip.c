#include "drive.h"
#include <math.h>
#include <stdio.h>

#define STRIP_MOST 64
#define STRIP_WIDE 2400
#define STRIP_GAP 6

static struct {
    Surface* sheet;
    char* file;
    Rect of;
    int n, i, cols;
    f64 every, begun;
} strip;

/**
 * Begin a sheet: "FILE N EVERY [X Y W H]", with N pictures so many ms apart of a part of the
 * window.
 * @param w (Win*)
 * @param arg (const char*)
 * @return (void)
 */
void strip_begin(Win* w, const char* arg) {
    char file[1024];
    f32 r[4] = {0, 0, w->w, w->h};
    if (sscanf(arg, "%1023s %d %lf %f %f %f %f", file, &strip.n, &strip.every, &r[0], &r[1], &r[2],
               &r[3]) < 3 ||
        strip.n < 1 || strip.n > STRIP_MOST || strip.sheet || !(r[2] > 0 && r[3] > 0)) {
        printf("strip: FILE N EVERY [X Y W H], one at a time\n");
        return;
    }
    strip.of    = (Rect){r[0], r[1], r[2], r[3]};
    strip.cols  = CLAMP((int)(STRIP_WIDE / (r[2] + STRIP_GAP)), 1, strip.n);
    const int h = (strip.n + strip.cols - 1) / strip.cols;
    strip.sheet =
        surface_new((int)(strip.cols * (r[2] + STRIP_GAP)), (int)(h * (r[3] + STRIP_GAP)));
    strip.file  = str_dupz(str_c(file));
    strip.i     = 0;
    strip.begun = now_ms();
    strip_step(w);
}

/**
 * Add the window as it is now to the sheet when the time for that has come, and write the sheet
 * after the last picture.
 * @param w (Win*) or NULL: it is closed, and the sheet ends
 * @return (void)
 */
void strip_step(Win* w) {
    if (!strip.sheet || (w && now_ms() < strip.begun + strip.i * strip.every))
        return;
    Surface* s = w ? surface_new((int)lroundf(w->w * w->dpr), (int)lroundf(w->h * w->dpr)) : NULL;
    if (s && plat_compose(w, s)) {
        const f32 x = (f32)(strip.i % strip.cols) * (strip.of.w + STRIP_GAP),
                  y = (f32)(strip.i / strip.cols) * (strip.of.h + STRIP_GAP), k = w->dpr;
        Canvas* c = canvas_new(strip.sheet);
        canvas_draw_image(c, s,
                          (Rect){strip.of.x * k, strip.of.y * k, strip.of.w * k, strip.of.h * k},
                          (Rect){x, y, strip.of.w, strip.of.h}, true);
        canvas_free(c);
    }
    surface_free(s);
    if (++strip.i < strip.n && w)
        return;
    Buf b = {0};
    if (!png_encode(strip.sheet, &b) || !file_write(strip.file, buf_str(&b)))
        printf("strip: could not write %s\n", strip.file);
    buf_free(&b);
    surface_free(strip.sheet);
    free(strip.file);
    strip.sheet = NULL;
}
