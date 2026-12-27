#include "glsl.h"
#include "../test.h"

#define VERTEX "attribute vec4 p;varying vec2 v;void main(){v=p.xy;gl_Position=p;}"
#define PRECISION "precision mediump float;"

typedef struct Case {
    const char* source;
    bool fragment, webgl2, good;
} Case;

static const Case cases[] = {
    {VERTEX, false, false, true},
    {PRECISION "void main(){gl_FragColor=vec4(1);}", true, false, true},
    {"void main(){float f=1.0;gl_FragColor=vec4(f);}", true, false, false},
    {PRECISION "void main(){int i=1.0;}", true, false, false},
    {PRECISION "void main(){while(true){}}", true, false, false},
    {PRECISION "void main(){for(int i=0;i<9;i++){}}", true, false, true},
    {PRECISION "uniform int n;void main(){for(int i=0;i<n;i++){}}", true, false, false},
    {PRECISION "void f(){f();}void main(){f();}", true, false, false},
    {PRECISION "void g();void main(){g();}", true, false, false},
    {PRECISION "float webgl_x;void main(){}", true, false, false},
    {PRECISION "float a[2];void main(){a[2]=1.0;}", true, false, false},
    {PRECISION "struct S{struct T{int a;}b;};void main(){}", true, false, false},
    {PRECISION "uniform sampler2D s;float g=texture2D(s,vec2(0)).x;void main(){}", true, false,
     false},
    {PRECISION "struct S{sampler2D s;};uniform S u[2];vec4 f(S a[2]){return texture2D(a[1].s,"
               "vec2(0));}void main(){gl_FragColor=f(u);}",
     true, false, true},
    {"#version 300 es\n" PRECISION "out vec4 c;void main(){c=vec4(1);}", true, true, true},
    {"#version 300 es\n" PRECISION "out vec4 c;void main(){c=vec4(1);}", true, false, false},
    {"#version 300 es\n" PRECISION
     "out vec4 c;uniform uint n;void main(){uint i=0u;while(i<n)i+=1u;"
     "switch(n){case 1u:c=vec4(1);break;default:c=vec4(0);}}",
     true, true, true},
    {"#version 300 es\nlayout(std140) uniform B{mat3 m;float f[3];}b;in vec3 p;void main(){"
     "gl_Position=vec4(b.m*p,b.f[gl_VertexID]);}",
     false, true, true},
    {"#extension GL_ANGLE_multi_draw:require\nvoid main(){gl_Position=vec4(gl_DrawID);}", false,
     false, true},
    {"#version 300 es\n#extension GL_ANGLE_multi_draw:require\nvoid main(){"
     "gl_Position=vec4(gl_DrawID);}",
     false, true, true},
    {"void main(){gl_Position=vec4(gl_DrawID);}", false, false, false},
    {"#version 300 es\nlayout(packed) uniform B{vec4 v;};void main(){gl_Position=v;}", false, true,
     false},
    {"#version 300 es\nuniform B{vec4 v;}b;void main(){b;}", false, true, false},
    {"#version 300 es\nuniform B{vec4 v;}b[2];void main(){b[0];}", false, true, false},
    {"#version 300 es\nuniform B{vec4 v;}b[2];void main(){gl_Position=b[1].v*float(b.length());}",
     false, true, true},
    {"#version 300 es\nstruct S{int a[2];};void main(){S a,b;S c=true?a:b;}", false, true, false},
    {"#version 300 es\nvoid main(){int a[2];int b[2]=(1,a);}", false, true, false},
    {"#version 300 es\nvoid main(){switch(1){case 0:{case 1:break;}}}", false, true, false},
    {"#version 300 es\nvoid main(){switch(1){case 0:switch(2){case 1:break;}case 1:break;}}", false,
     true, true},
    {"#version 300 es\n" PRECISION "invariant in vec4 v;void main(){}", true, true, false},
    {"#version 300 es\n#pragma STDGL invariant(all)\nvoid main(){}", true, true, false},
    {"#version 300 es\nprecision highp sampler2D;uniform isampler2D s;void main(){}", true, true,
     false},
    {"#extension GL_EXT_frag_depth:enable\nvoid main(){gl_FragDepthEXT=1.0;}\n"
     "#extension all:disable\n",
     true, false, false},
};

/**
 * Compile a source with every extension allowed.
 * @param source (Str)
 * @param fragment (bool)
 * @param webgl2 (bool)
 * @param log (Buf*)
 * @return (GlslShader*)
 */
static GlslShader* compile(Str source, bool fragment, bool webgl2, Buf* log) {
    const GlslCaps caps = {webgl2, true, true, true, true, true};
    return glsl_compile(source, fragment, &caps, log);
}

/**
 * Link a source with a partner that fits to nothing in particular; the result is only thrown away.
 * @param s (GlslShader*)
 * @param fragment (bool)
 * @param webgl2 (bool)
 * @return (size_t) bytes that were written for it
 */
static size_t link_with_partner(GlslShader* s, bool fragment, bool webgl2) {
    Buf log             = {0};
    const GlslLinkIn in = {0};
    const Str partner   = fragment ? S("void main(){gl_Position=vec4(0);}") : S("void main(){}");
    GlslShader* other   = compile(partner, !fragment, webgl2, &log);
    GlslProgram* p = fragment ? glsl_link(other, s, &in, &log) : glsl_link(s, other, &in, &log);
    const size_t n = p ? p->msl.n : 0;
    glsl_program_free(p);
    glsl_free(other);
    buf_free(&log);
    return n;
}

/**
 * Check each case of the table.
 * @return (void)
 */
static void test_table(void) {
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        Buf log       = {0};
        GlslShader* s = compile(str_c(cases[i].source), cases[i].fragment, cases[i].webgl2, &log);
        if (glsl_ok(s) != cases[i].good)
            printf("%s\n" STR_FMT "\n", cases[i].source, STR_ARG(buf_str(&log)));
        CHECK(glsl_ok(s) == cases[i].good);
        CHECK(glsl_ok(s) || log.n);
        glsl_free(s);
        buf_free(&log);
    }
}

/**
 * Link two sources of ES 3.00.
 * @param vs (const char*)
 * @param fs (const char*)
 * @param in (const GlslLinkIn*)
 * @return (bool)
 */
static bool links(const char* vs, const char* fs, const GlslLinkIn* in) {
    Buf log        = {0};
    GlslShader* a  = compile(str_c(vs), false, true, &log);
    GlslShader* b  = compile(str_c(fs), true, true, &log);
    GlslProgram* p = glsl_ok(a) && glsl_ok(b) ? glsl_link(a, b, in, &log) : NULL;
    CHECK(glsl_ok(a) && glsl_ok(b));
    const bool ok = p != NULL;
    glsl_program_free(p);
    glsl_free(a);
    glsl_free(b);
    buf_free(&log);
    return ok;
}

/**
 * What both shaders declare has the same precision, and places that script gives are apart.
 * @return (void)
 */
static void test_agreement(void) {
    static const char vs[]     = "uniform vec4 u;uniform float w;void main(){gl_Position=u;}";
    static const char inputs[] = "#version 300 es\nin vec4 a,b;void main(){gl_Position=a;}";
    static const char none[]   = "#version 300 es\nvoid main(){}";
    const GlslLinkIn plain     = {0};
    const GlslBind apart[] = {{S("a"), 0}, {S("b"), 1}}, met[] = {{S("a"), 2}, {S("b"), 2}};
    CHECK(links(vs, "uniform highp vec4 u;void main(){gl_FragColor=u;}", &plain));
    CHECK(!links(vs, PRECISION "uniform vec4 u;void main(){gl_FragColor=u;}", &plain));
    CHECK(links(vs, PRECISION "uniform float w;void main(){gl_FragColor=vec4(w);}", &plain));
    CHECK(links(inputs, none, &(GlslLinkIn){.attribs = apart, .nattribs = 2}));
    CHECK(!links(inputs, none, &(GlslLinkIn){.attribs = met, .nattribs = 2}));
}

/**
 * Every index that is not known is clamped, and every loop of unknown length ends.
 * @return (void)
 */
static void test_limits(void) {
    static const char source[] =
        "#version 300 es\n" PRECISION "uniform int n;uniform vec4 u[4];out vec4 c;void main(){"
        "float a[3];a[n]=1.0;vec4 d=u[n]*a[n+1];d[n]=2.0;c=d;while(n<5){c.x+=1.0;}}";
    Buf log             = {0};
    const GlslLinkIn in = {0};
    GlslShader* fs      = compile(str_c(source), true, true, &log);
    GlslShader* vs =
        compile(S("#version 300 es\nvoid main(){gl_Position=vec4(0);}"), false, true, &log);
    GlslProgram* p = glsl_link(vs, fs, &in, &log);
    CHECK(p != NULL && p->uniforms.n == 2);
    if (p) {
        const Str text = buf_str(&p->msl);
        CHECK(str_find(text, S("ix<3>(")) > 0 && str_find(text, S("ix<4>(")) > 0);
        CHECK(str_find(text, S("++g.turns<")) > 0);
    }
    glsl_program_free(p);
    glsl_free(vs);
    glsl_free(fs);
    buf_free(&log);
}

/**
 * The text of a shader may be gone when it is linked.
 * @return (void)
 */
static void test_source_gone(void) {
    Buf log = {0}, text = {0};
    const GlslLinkIn in = {0};
    buf_puts(&text, S(PRECISION "uniform vec4 kept;void main(){gl_FragColor=kept;}"));
    GlslShader* fs = compile(buf_str(&text), true, false, &log);
    GlslShader* vs = compile(S(VERTEX), false, false, &log);
    memset(text.p, '?', text.n);
    buf_free(&text);
    GlslProgram* p = glsl_link(vs, fs, &in, &log);
    CHECK(p && p->uniforms.n == 1 && str_eq(p->uniforms.p[0].name, S("kept")));
    glsl_program_free(p);
    glsl_free(vs);
    glsl_free(fs);
    buf_free(&log);
}

/**
 * Compile and link a source that is meant to cost much; it has to be refused or stay small, soon.
 * @param b (Buf*)
 * @return (void)
 */
static void hostile(Buf* b) {
    Buf log         = {0};
    const f64 begun = now_ms();
    GlslShader* s   = compile(buf_str(b), true, true, &log);
    if (glsl_ok(s))
        CHECK(link_with_partner(s, true, true) < 64 << 20);
    CHECK(now_ms() - begun < 10000);
    glsl_free(s);
    buf_free(&log);
    b->n = 0;
}

/**
 * Sources that nest or repeat themselves as far as they can.
 * @return (void)
 */
static void test_hostile(void) {
    Buf b = {0};
    buf_puts(&b, S(PRECISION "void main(){float a="));
    for (int i = 0; i < 100000; i++)
        buf_putc(&b, '(');
    hostile(&b);
    buf_puts(&b, S(PRECISION "void main()"));
    for (int i = 0; i < 100000; i++)
        buf_putc(&b, '{');
    hostile(&b);
    buf_puts(&b, S("#define a0 1.0\n"));
    for (int i = 1; i < 60; i++)
        buf_printf(&b, "#define a%d a%d+a%d\n", i, i - 1, i - 1);
    buf_puts(&b, S(PRECISION "void main(){float x=a59;}"));
    hostile(&b);
    buf_puts(&b, S(PRECISION "int f(inout float x){return 0;}void main(){float a[3];"));
    for (int i = 0; i < 60; i++)
        buf_puts(&b, S("f(a["));
    buf_puts(&b, S("0"));
    for (int i = 0; i < 60; i++)
        buf_puts(&b, S("])"));
    buf_puts(&b, S(";}"));
    hostile(&b);
    buf_puts(&b, S(PRECISION "void f0(){}"));
    for (int i = 1; i < 60; i++)
        buf_printf(&b, "void f%d(){f%d();f%d();}", i, i - 1, i - 1);
    buf_puts(&b, S("void main(){f59();}"));
    hostile(&b);
    buf_puts(&b, S(PRECISION "struct s0{float a[1000];};"));
    for (int i = 1; i < 20; i++)
        buf_printf(&b, "struct s%d{s%d a[1000];};", i, i - 1);
    buf_puts(&b, S("uniform s19 u;void main(){gl_FragColor=vec4(u.a[1].a[1].a[1].a[1]);}"));
    hostile(&b);
    buf_free(&b);
}

/**
 * Damage sources at random and compile what comes out.
 * @return (void)
 */
static void test_damaged(void) {
    enum { ROUNDS = 40000 };

    static const char* const pieces[] = {
        "[",      "]",          "(",      ")",         "{",        "}",      ";",
        "vec4",   "mat3",       "int ",   "=",         "+",        "1.0",    "0",
        "999999", "in ",        "out ",   "struct S{", "#define ", "\n#if ", "\n",
        "for(",   "sampler2D ", "const ", "uniform ",  ".xyzw",    ",",      "?",
        "",       "",           "",       ":",         "++"};
    const f64 until = now_ms() + 30000;
    srandom(7);
    int good = 0;
    for (int i = 0; i < ROUNDS && now_ms() < until; i++) {
        const Case* c   = &cases[(size_t)random() % ARRAY_LEN(cases)];
        const Str s     = str_c(c->source);
        const size_t at = (size_t)random() % s.n, cut = (size_t)random() % (i % 2 ? 12 : 3);
        const Str piece = str_c(pieces[(size_t)random() % ARRAY_LEN(pieces)]);
        Buf b = {0}, log = {0};
        buf_puts(&b, str_sub(s, 0, at));
        buf_puts(&b, piece);
        buf_puts(&b, str_sub(s, MIN(at + cut, s.n), s.n));
        if (random() % 4 == 0)
            b.p[(size_t)random() % b.n] = (char)random();
        GlslShader* shader = compile(buf_str(&b), c->fragment, true, &log);
        memset(b.p, '?', b.n);
        if (glsl_ok(shader)) {
            good++;
            link_with_partner(shader, c->fragment, true);
        }
        glsl_free(shader);
        buf_free(&b);
        buf_free(&log);
    }
    printf("%d damaged sources were still right\n", good);
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    test_table();
    test_limits();
    test_agreement();
    test_source_gone();
    test_hostile();
    test_damaged();
    TEST_DONE();
}
