#include "gpu.h"
#include "../sandbox/children.h"
#include <stdio.h>

static int fails;

/**
 * Count and print a check that did not hold.
 * @param ok (bool)
 * @param what (const char*)
 * @return (void)
 */
static void check(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        fails++;
    }
}

enum { SIDE = 64, TARGET = 1, PROGRAM, VERTICES };

/**
 * Make the program that the tests draw with.
 * @param g (Gpu*)
 * @return (void)
 */
static void make_program(Gpu* g) {
    const GlslCaps caps = {0};
    const GlslLinkIn in = {0};
    Buf log             = {0};
    GlslShader* vs      = glsl_compile(S("attribute vec2 p; varying vec2 v;"
                                              "void main() { v = p; gl_Position = vec4(p, 0, 1); }"),
                                       false, &caps, &log);
    GlslShader* fs      = glsl_compile(S("precision mediump float; varying vec2 v; uniform vec4 c;"
                                              "void main() { gl_FragColor = c; }"),
                                       true, &caps, &log);
    GlslProgram* p      = glsl_ok(vs) && glsl_ok(fs) ? glsl_link(vs, fs, &in, &log) : NULL;
    check(p != NULL, "the program links");
    if (p)
        gpu_put(g, GPU_PROGRAM_NEW, &(GpuProgram){.id = PROGRAM}, sizeof(GpuProgram), p->msl.p,
                p->msl.n);
    glsl_free(vs);
    glsl_free(fs);
    glsl_program_free(p);
    buf_free(&log);
}

/**
 * Draw a triangle over the lower left half of a cleared target.
 * @param g (Gpu*)
 * @return (void)
 */
static void draw(Gpu* g) {
    static const f32 corners[] = {-1, -1, 1, -1, -1, 1};
    static const f32 uniform[] = {0, 1, 1, 0, 0, 0.5f, 1, 1};
    gpu_put(g, GPU_TEXTURE_NEW,
            &(GpuTexture){.id         = TARGET,
                          .format     = 70,
                          .samples    = 1,
                          .levels     = 1,
                          .w          = SIDE,
                          .h_         = SIDE,
                          .d          = 1,
                          .renderable = true,
                          .zero       = true},
            sizeof(GpuTexture), NULL, 0);
    gpu_put(g, GPU_BUFFER_NEW, &(GpuBuffer){.id = VERTICES, .size = sizeof corners},
            sizeof(GpuBuffer), corners, sizeof corners);
    gpu_put(g, GPU_TARGET, &(GpuTarget){.color[0].id = TARGET, .w = SIDE, .h_ = SIDE, .samples = 1},
            sizeof(GpuTarget), NULL, 0);
    GpuRaster r = {.viewport = {0, 0, SIDE, SIDE}, .far_z = 1, .scissor = {0, 0, SIDE, SIDE}};
    r.write[0]  = 15;
    gpu_put(g, GPU_RASTER, &r, sizeof r, NULL, 0);
    GpuClear c       = {.base[0] = GL_BASE_FLOAT, .write[0] = 15, .scissor = {0, 0, SIDE, SIDE}};
    const f32 red[4] = {1, 0, 0, 1};
    memcpy(c.color[0], red, sizeof red);
    gpu_put(g, GPU_CLEAR, &c, sizeof c, NULL, 0);
    GpuArrays a = {.buffer[0] = VERTICES};
    a.format[0] = GLSL_FETCH_F32 | 2 << 8 | GLSL_FETCH_ALIGNED;
    a.a[0]      = (GlslFetchAttrib){.stride = 8, .limit = 2};
    gpu_put(g, GPU_ARRAYS, &a, sizeof a, NULL, 0);
    for (u32 i = 0; i < 2; i++)
        gpu_put(g, GPU_UNIFORMS, &(GpuUniforms){.stage = i}, sizeof(GpuUniforms), uniform,
                sizeof uniform);
    gpu_put(g, GPU_DRAW, &(GpuDraw){.program = PROGRAM, .primitive = 3, .count = 3, .instances = 1},
            sizeof(GpuDraw), NULL, 0);
}

/**
 * Read the target back and look at two pixels of it.
 * @param g (Gpu*)
 * @return (void)
 */
static void look(Gpu* g) {
    gpu_put(g, GPU_TEXTURE_READ,
            &(GpuRegion){.id          = TARGET,
                         .w           = SIDE,
                         .h_          = SIDE,
                         .d           = 1,
                         .row_bytes   = SIDE * 4,
                         .image_bytes = SIDE * SIDE * 4},
            sizeof(GpuRegion), NULL, 0);
    const u8* px = gpu_wait(g, SIDE * SIDE * 4);
    check(px != NULL, "an answer");
    if (!px)
        return;
    const u8* low  = px + (5 * SIDE + 5) * 4;
    const u8* high = px + (60 * SIDE + 60) * 4;
    check(low[0] == 0 && low[1] == 128 && low[2] == 255 && low[3] == 255, "the triangle");
    check(high[0] == 255 && high[1] == 0 && high[2] == 0 && high[3] == 255, "the ground");
}

/**
 * Send what the browser never sends: a program that is none is only noted, a command that is none
 * ends the work, and nobody waits for it.
 * @param g (Gpu*)
 * @return (void)
 */
static void damage(Gpu* g) {
    static const char text[] = "no program at all {";
    gpu_put(g, GPU_PROGRAM_NEW, &(GpuProgram){.id = PROGRAM}, sizeof(GpuProgram), text,
            sizeof text - 1);
    gpu_put(g, GPU_DRAW, &(GpuDraw){.program = PROGRAM, .primitive = 3, .count = 3, .instances = 1},
            sizeof(GpuDraw), NULL, 0);
    look(g);
    const f64 begun = now_ms();
    gpu_put(g, GPU_OPS + 7, &(GpuFree){0}, sizeof(GpuFree), NULL, 0);
    check(!gpu_wait(g, 4) && gpu_lost(g), "a damaged command is the end");
    check(now_ms() - begun < 5000, "and it comes soon");
}

/**
 * Run the test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    use_program(argv[0], "browser-child");
    const f64 begun = now_ms();
    Gpu* g          = gpu_open();
    check(g != NULL, "the process starts");
    if (!g)
        return 1;
    printf("started in %.1f ms\n", now_ms() - begun);
    make_program(g);
    draw(g);
    look(g);
    printf("first picture after %.1f ms, %.1f MB\n", now_ms() - begun, (f64)gpu_footprint(g) / 1e6);
    damage(g);
    gpu_close(g);
    printf("gpu: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
