#include "internal.h"
#include <stdio.h>

const Builtin glsl_builtins[] = {
    {"radians", "G:G", 3, 0, NULL},
    {"degrees", "G:G", 3, 0, NULL},
    {"sin", "G:G", 3, 0, NULL},
    {"cos", "G:G", 3, 0, NULL},
    {"tan", "G:G", 3, 0, NULL},
    {"asin", "G:G", 3, 0, NULL},
    {"acos", "G:G", 3, 0, NULL},
    {"atan", "G:GG", 3, 0, NULL},
    {"atan", "G:G", 3, 0, NULL},
    {"sinh", "G:G", 2, 0, NULL},
    {"cosh", "G:G", 2, 0, NULL},
    {"tanh", "G:G", 2, 0, NULL},
    {"asinh", "G:G", 2, 0, NULL},
    {"acosh", "G:G", 2, 0, NULL},
    {"atanh", "G:G", 2, 0, NULL},
    {"pow", "G:GG", 3, 0, NULL},
    {"exp", "G:G", 3, 0, NULL},
    {"log", "G:G", 3, 0, NULL},
    {"exp2", "G:G", 3, 0, NULL},
    {"log2", "G:G", 3, 0, NULL},
    {"sqrt", "G:G", 3, 0, NULL},
    {"inversesqrt", "G:G", 3, 0, NULL},
    {"abs", "G:G", 3, 0, NULL},
    {"abs", "I:I", 2, 0, NULL},
    {"sign", "G:G", 3, 0, NULL},
    {"sign", "I:I", 2, 0, NULL},
    {"floor", "G:G", 3, 0, NULL},
    {"trunc", "G:G", 2, 0, NULL},
    {"round", "G:G", 2, 0, NULL},
    {"roundEven", "G:G", 2, 0, NULL},
    {"ceil", "G:G", 3, 0, NULL},
    {"fract", "G:G", 3, 0, NULL},
    {"mod", "G:GG", 3, 0, NULL},
    {"mod", "G:Gf", 3, 0, NULL},
    {"modf", "G:Gg", 2, 0, NULL},
    {"min", "G:GG", 3, 0, NULL},
    {"min", "G:Gf", 3, 0, NULL},
    {"min", "I:II", 2, 0, NULL},
    {"min", "I:Ii", 2, 0, NULL},
    {"min", "U:UU", 2, 0, NULL},
    {"min", "U:Uu", 2, 0, NULL},
    {"max", "G:GG", 3, 0, NULL},
    {"max", "G:Gf", 3, 0, NULL},
    {"max", "I:II", 2, 0, NULL},
    {"max", "I:Ii", 2, 0, NULL},
    {"max", "U:UU", 2, 0, NULL},
    {"max", "U:Uu", 2, 0, NULL},
    {"clamp", "G:GGG", 3, 0, NULL},
    {"clamp", "G:Gff", 3, 0, NULL},
    {"clamp", "I:III", 2, 0, NULL},
    {"clamp", "I:Iii", 2, 0, NULL},
    {"clamp", "U:UUU", 2, 0, NULL},
    {"clamp", "U:Uuu", 2, 0, NULL},
    {"mix", "G:GGG", 3, 0, NULL},
    {"mix", "G:GGf", 3, 0, NULL},
    {"mix", "G:GGB", 2, 0, NULL},
    {"step", "G:GG", 3, 0, NULL},
    {"step", "G:fG", 3, 0, NULL},
    {"smoothstep", "G:GGG", 3, 0, NULL},
    {"smoothstep", "G:ffG", 3, 0, NULL},
    {"isnan", "B:G", 2, 0, NULL},
    {"isinf", "B:G", 2, 0, NULL},
    {"floatBitsToInt", "I:G", 2, 0, NULL},
    {"floatBitsToUint", "U:G", 2, 0, NULL},
    {"intBitsToFloat", "G:I", 2, 0, NULL},
    {"uintBitsToFloat", "G:U", 2, 0, NULL},
    {"packSnorm2x16", "u:2", 2, 0, NULL},
    {"unpackSnorm2x16", "2:u", 2, 0, NULL},
    {"packUnorm2x16", "u:2", 2, 0, NULL},
    {"unpackUnorm2x16", "2:u", 2, 0, NULL},
    {"packHalf2x16", "u:2", 2, 0, NULL},
    {"unpackHalf2x16", "2:u", 2, 0, NULL},
    {"length", "f:G", 3, 0, NULL},
    {"distance", "f:GG", 3, 0, NULL},
    {"dot", "f:GG", 3, 0, NULL},
    {"cross", "3:33", 3, 0, NULL},
    {"normalize", "G:G", 3, 0, NULL},
    {"faceforward", "G:GGG", 3, 0, NULL},
    {"reflect", "G:GG", 3, 0, NULL},
    {"refract", "G:GGf", 3, 0, NULL},
    {"matrixCompMult", "M:MM", 3, 0, NULL},
    {"outerProduct", "P:Vv", 2, 0, NULL},
    {"transpose", "T:M", 2, 0, NULL},
    {"determinant", "f:Q", 2, 0, NULL},
    {"inverse", "Q:Q", 2, 0, NULL},
    {"lessThan", "Y:VV", 3, 0, NULL},
    {"lessThan", "Y:WW", 3, 0, NULL},
    {"lessThan", "Y:XX", 2, 0, NULL},
    {"lessThanEqual", "Y:VV", 3, 0, NULL},
    {"lessThanEqual", "Y:WW", 3, 0, NULL},
    {"lessThanEqual", "Y:XX", 2, 0, NULL},
    {"greaterThan", "Y:VV", 3, 0, NULL},
    {"greaterThan", "Y:WW", 3, 0, NULL},
    {"greaterThan", "Y:XX", 2, 0, NULL},
    {"greaterThanEqual", "Y:VV", 3, 0, NULL},
    {"greaterThanEqual", "Y:WW", 3, 0, NULL},
    {"greaterThanEqual", "Y:XX", 2, 0, NULL},
    {"equal", "Y:VV", 3, 0, NULL},
    {"equal", "Y:WW", 3, 0, NULL},
    {"equal", "Y:XX", 2, 0, NULL},
    {"equal", "Y:YY", 3, 0, NULL},
    {"notEqual", "Y:VV", 3, 0, NULL},
    {"notEqual", "Y:WW", 3, 0, NULL},
    {"notEqual", "Y:XX", 2, 0, NULL},
    {"notEqual", "Y:YY", 3, 0, NULL},
    {"any", "b:Y", 3, 0, NULL},
    {"all", "b:Y", 3, 0, NULL},
    {"not", "Y:Y", 3, 0, NULL},
    {"dFdx", "G:G", 3, NEED_DERIVATIVES, NULL},
    {"dFdy", "G:G", 3, NEED_DERIVATIVES, NULL},
    {"fwidth", "G:G", 3, NEED_DERIVATIVES, NULL},

    {"texture2D", "R:s2", 1, 0, "texture"},
    {"texture2D", "R:s2f", 1, NEED_FRAGMENT, "texture"},
    {"texture2DProj", "R:s3", 1, 0, "textureProj"},
    {"texture2DProj", "R:s3f", 1, NEED_FRAGMENT, "textureProj"},
    {"texture2DProj", "R:s4", 1, 0, "textureProj"},
    {"texture2DProj", "R:s4f", 1, NEED_FRAGMENT, "textureProj"},
    {"texture2DLod", "R:s2f", 1, NEED_VERTEX, "textureLod"},
    {"texture2DProjLod", "R:s3f", 1, NEED_VERTEX, "textureProjLod"},
    {"texture2DProjLod", "R:s4f", 1, NEED_VERTEX, "textureProjLod"},
    {"textureCube", "R:c3", 1, 0, "texture"},
    {"textureCube", "R:c3f", 1, NEED_FRAGMENT, "texture"},
    {"textureCubeLod", "R:c3f", 1, NEED_VERTEX, "textureLod"},
    {"texture2DLodEXT", "R:s2f", 1, NEED_LOD, "textureLod"},
    {"texture2DProjLodEXT", "R:s3f", 1, NEED_LOD, "textureProjLod"},
    {"texture2DProjLodEXT", "R:s4f", 1, NEED_LOD, "textureProjLod"},
    {"textureCubeLodEXT", "R:c3f", 1, NEED_LOD, "textureLod"},
    {"texture2DGradEXT", "R:s222", 1, NEED_LOD, "textureGrad"},
    {"texture2DProjGradEXT", "R:s322", 1, NEED_LOD, "textureProjGrad"},
    {"texture2DProjGradEXT", "R:s422", 1, NEED_LOD, "textureProjGrad"},
    {"textureCubeGradEXT", "R:c333", 1, NEED_LOD, "textureGrad"},

    {"textureSize", "j:si", 2, 0, NULL},
    {"textureSize", "j:ci", 2, 0, NULL},
    {"textureSize", "k:di", 2, 0, NULL},
    {"textureSize", "k:ai", 2, 0, NULL},
    {"textureSize", "j:Si", 2, 0, NULL},
    {"textureSize", "j:Ci", 2, 0, NULL},
    {"textureSize", "k:Ai", 2, 0, NULL},
    {"texture", "R:s2", 2, 0, NULL},
    {"texture", "R:s2f", 2, NEED_FRAGMENT, NULL},
    {"texture", "R:c3", 2, 0, NULL},
    {"texture", "R:c3f", 2, NEED_FRAGMENT, NULL},
    {"texture", "R:d3", 2, 0, NULL},
    {"texture", "R:d3f", 2, NEED_FRAGMENT, NULL},
    {"texture", "R:a3", 2, 0, NULL},
    {"texture", "R:a3f", 2, NEED_FRAGMENT, NULL},
    {"texture", "f:S3", 2, 0, NULL},
    {"texture", "f:S3f", 2, NEED_FRAGMENT, NULL},
    {"texture", "f:C4", 2, 0, NULL},
    {"texture", "f:C4f", 2, NEED_FRAGMENT, NULL},
    {"texture", "f:A4", 2, 0, NULL},
    {"textureProj", "R:s3", 2, 0, NULL},
    {"textureProj", "R:s3f", 2, NEED_FRAGMENT, NULL},
    {"textureProj", "R:s4", 2, 0, NULL},
    {"textureProj", "R:s4f", 2, NEED_FRAGMENT, NULL},
    {"textureProj", "R:d4", 2, 0, NULL},
    {"textureProj", "R:d4f", 2, NEED_FRAGMENT, NULL},
    {"textureProj", "f:S4", 2, 0, NULL},
    {"textureProj", "f:S4f", 2, NEED_FRAGMENT, NULL},
    {"textureLod", "R:s2f", 2, 0, NULL},
    {"textureLod", "R:c3f", 2, 0, NULL},
    {"textureLod", "R:d3f", 2, 0, NULL},
    {"textureLod", "R:a3f", 2, 0, NULL},
    {"textureLod", "f:S3f", 2, 0, NULL},
    {"textureOffset", "R:s2j", 2, 0, NULL},
    {"textureOffset", "R:s2jf", 2, NEED_FRAGMENT, NULL},
    {"textureOffset", "R:d3k", 2, 0, NULL},
    {"textureOffset", "R:d3kf", 2, NEED_FRAGMENT, NULL},
    {"textureOffset", "R:a3j", 2, 0, NULL},
    {"textureOffset", "R:a3jf", 2, NEED_FRAGMENT, NULL},
    {"textureOffset", "f:S3j", 2, 0, NULL},
    {"textureOffset", "f:S3jf", 2, NEED_FRAGMENT, NULL},
    {"texelFetch", "R:sji", 2, 0, NULL},
    {"texelFetch", "R:dki", 2, 0, NULL},
    {"texelFetch", "R:aki", 2, 0, NULL},
    {"texelFetchOffset", "R:sjij", 2, 0, NULL},
    {"texelFetchOffset", "R:dkik", 2, 0, NULL},
    {"texelFetchOffset", "R:akij", 2, 0, NULL},
    {"textureProjOffset", "R:s3j", 2, 0, NULL},
    {"textureProjOffset", "R:s3jf", 2, NEED_FRAGMENT, NULL},
    {"textureProjOffset", "R:s4j", 2, 0, NULL},
    {"textureProjOffset", "R:s4jf", 2, NEED_FRAGMENT, NULL},
    {"textureProjOffset", "R:d4k", 2, 0, NULL},
    {"textureProjOffset", "R:d4kf", 2, NEED_FRAGMENT, NULL},
    {"textureProjOffset", "f:S4j", 2, 0, NULL},
    {"textureProjOffset", "f:S4jf", 2, NEED_FRAGMENT, NULL},
    {"textureLodOffset", "R:s2fj", 2, 0, NULL},
    {"textureLodOffset", "R:d3fk", 2, 0, NULL},
    {"textureLodOffset", "R:a3fj", 2, 0, NULL},
    {"textureLodOffset", "f:S3fj", 2, 0, NULL},
    {"textureProjLod", "R:s3f", 2, 0, NULL},
    {"textureProjLod", "R:s4f", 2, 0, NULL},
    {"textureProjLod", "R:d4f", 2, 0, NULL},
    {"textureProjLod", "f:S4f", 2, 0, NULL},
    {"textureProjLodOffset", "R:s3fj", 2, 0, NULL},
    {"textureProjLodOffset", "R:s4fj", 2, 0, NULL},
    {"textureProjLodOffset", "R:d4fk", 2, 0, NULL},
    {"textureProjLodOffset", "f:S4fj", 2, 0, NULL},
    {"textureGrad", "R:s222", 2, 0, NULL},
    {"textureGrad", "R:d333", 2, 0, NULL},
    {"textureGrad", "R:c333", 2, 0, NULL},
    {"textureGrad", "R:a322", 2, 0, NULL},
    {"textureGrad", "f:S322", 2, 0, NULL},
    {"textureGrad", "f:C433", 2, 0, NULL},
    {"textureGrad", "f:A422", 2, 0, NULL},
    {"textureGradOffset", "R:s222j", 2, 0, NULL},
    {"textureGradOffset", "R:d333k", 2, 0, NULL},
    {"textureGradOffset", "R:a322j", 2, 0, NULL},
    {"textureGradOffset", "f:S322j", 2, 0, NULL},
    {"textureGradOffset", "f:A422j", 2, 0, NULL},
    {"textureProjGrad", "R:s322", 2, 0, NULL},
    {"textureProjGrad", "R:s422", 2, 0, NULL},
    {"textureProjGrad", "R:d433", 2, 0, NULL},
    {"textureProjGrad", "f:S422", 2, 0, NULL},
    {"textureProjGradOffset", "R:s322j", 2, 0, NULL},
    {"textureProjGradOffset", "R:s422j", 2, 0, NULL},
    {"textureProjGradOffset", "R:d433k", 2, 0, NULL},
    {"textureProjGradOffset", "f:S422j", 2, 0, NULL},
};

const int glsl_nbuiltins = ARRAY_LEN(glsl_builtins);

typedef struct BuiltinVar {
    const char* name;
    u8 where;
    u8 versions;
    GType t;
    bool readonly;
    u32 extension;
    i32 value;
} BuiltinVar;

#define VAR_F(r) TYPE(GL_BASE_FLOAT, r, 1)
#define VAR_I TYPE(GL_BASE_INT, 1, 1)
#define LIMIT(name, versions, value) {name, 3, versions, VAR_I, true, 0, value}

static const BuiltinVar vars[] = {
    {"gl_Position", 1, 3, VAR_F(4), false, 0, 0},
    {"gl_PointSize", 1, 3, VAR_F(1), false, 0, 0},
    {"gl_VertexID", 1, 2, VAR_I, true, 0, 0},
    {"gl_InstanceID", 1, 2, VAR_I, true, 0, 0},
    {"gl_DrawID", 1, 3, VAR_I, true, EXT_MULTI_DRAW, 0},
    {"gl_FragCoord", 2, 3, VAR_F(4), true, 0, 0},
    {"gl_FrontFacing", 2, 3, TYPE(GL_BASE_BOOL, 1, 1), true, 0, 0},
    {"gl_PointCoord", 2, 3, VAR_F(2), true, 0, 0},
    {"gl_FragColor", 2, 1, VAR_F(4), false, 0, 0},
    {"gl_FragData", 2, 1, VAR_F(4), false, 0, 0},
    {"gl_FragDepth", 2, 2, VAR_F(1), false, 0, 0},
    {"gl_FragDepthEXT", 2, 1, VAR_F(1), false, EXT_FRAG_DEPTH, 0},
    LIMIT("gl_MaxVertexAttribs", 3, GLSL_ATTRIBS),
    LIMIT("gl_MaxVertexUniformVectors", 3, GLSL_VERTEX_VECTORS),
    LIMIT("gl_MaxFragmentUniformVectors", 3, GLSL_FRAGMENT_VECTORS),
    LIMIT("gl_MaxVaryingVectors", 1, GLSL_VARYING_VECTORS),
    LIMIT("gl_MaxVertexOutputVectors", 2, 16),
    LIMIT("gl_MaxFragmentInputVectors", 2, GLSL_VARYING_VECTORS),
    LIMIT("gl_MaxVertexTextureImageUnits", 3, GLSL_SAMPLERS),
    LIMIT("gl_MaxTextureImageUnits", 3, GLSL_SAMPLERS),
    LIMIT("gl_MaxCombinedTextureImageUnits", 3, GLSL_SAMPLERS * 2),
    LIMIT("gl_MaxDrawBuffers", 3, GLSL_OUTPUTS),
    LIMIT("gl_MinProgramTexelOffset", 2, -8),
    LIMIT("gl_MaxProgramTexelOffset", 2, 7),
};

/**
 * Make the struct behind gl_DepthRange.
 * @param c (Compiler*)
 * @return (GStruct*)
 */
static GStruct* depth_range(Compiler* c) {
    static const char* const names[] = {"near", "far", "diff"};
    GStruct* st                      = arena_new(c->mem, GStruct);
    st->name                         = S("gl_DepthRangeParameters");
    st->id                           = ++c->s->next_id;
    st->n                            = 3;
    st->f                            = arena_array(c->mem, GField, 3);
    for (int i = 0; i < 3; i++)
        st->f[i] = (GField){.name = str_c(names[i]), .t = VAR_F(1)};
    vec_push(&c->s->structs, st);
    return st;
}

/**
 * Set up the variables of the language for this shader.
 * @param c (Compiler*)
 * @return (void)
 */
void builtin_vars(Compiler* c) {
    const int here     = c->s->fragment ? 2 : 1;
    c->s->builtin_vars = arena_array(c->mem, GVar, ARRAY_LEN(vars) + 1);
    for (size_t i = 0; i < ARRAY_LEN(vars); i++) {
        const BuiltinVar* b = &vars[i];
        if (!(b->where & here) || !(b->versions & (c->s->es3 ? 2 : 1)))
            continue;
        GVar* v = &c->s->builtin_vars[c->s->nbuiltin_vars++];
        *v      = (GVar){.name       = str_c(b->name),
                         .t          = b->t,
                         .storage    = b->value ? IN_CONST : IN_BUILTIN,
                         .readonly   = b->readonly,
                         .in_context = true,
                         .location   = (i32)b->extension,
                         .msl        = b->name};
        if (b->value) {
            v->value    = arena_new(c->mem, Cell);
            v->value->i = b->value;
        }
        if (str_eq(v->name, S("gl_FragData")))
            v->t.len = c->s->caps.draw_buffers ? GLSL_OUTPUTS : 1;
        if (str_eq(v->name, S("gl_MaxDrawBuffers")) && !c->s->caps.webgl2 &&
            !c->s->caps.draw_buffers)
            v->value->i = 1;
    }
    GVar* v = &c->s->builtin_vars[c->s->nbuiltin_vars++];
    *v      = (GVar){.name       = S("gl_DepthRange"),
                     .t          = {.base = GL_BASE_STRUCT, .st = depth_range(c)},
                     .storage    = IN_BUILTIN,
                     .readonly   = true,
                     .in_context = true,
                     .msl        = "gl_DepthRange"};
}

static const char glsl_prelude[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "template<typename T,int N> struct Arr{T v[N];\n"
    "thread T& operator[](int i) thread{return v[clamp(i,0,N-1)];}\n"
    "const thread T& operator[](int i) const thread{return v[clamp(i,0,N-1)];}\n"
    "const constant T& operator[](int i) const constant{return v[clamp(i,0,N-1)];}};\n"
    "template<typename T> struct Smp{T t;sampler s;};\n"
    "template<int N> static int ix(int i){return clamp(i,0,N-1);}\n"
    "template<int N> static int ix(uint i){return int(min(i,uint(N-1)));}\n"
    "#define F1(n,e) template<typename T> static T w_##n(T x){return e;}\n"
    "F1(radians,x*0.017453292519943295f) F1(degrees,x*57.29577951308232f)\n"
    "F1(sin,sin(x)) F1(cos,cos(x)) F1(tan,tan(x)) F1(asin,asin(x)) F1(acos,acos(x))\n"
    "F1(atan,atan(x)) F1(sinh,sinh(x)) F1(cosh,cosh(x)) F1(tanh,tanh(x)) F1(asinh,asinh(x))\n"
    "F1(acosh,acosh(x)) F1(atanh,atanh(x)) F1(exp,exp(x)) F1(log,log(x)) F1(exp2,exp2(x))\n"
    "F1(log2,log2(x)) F1(sqrt,sqrt(x)) F1(inversesqrt,rsqrt(x)) F1(abs,abs(x))\n"
    "F1(floor,floor(x)) F1(trunc,trunc(x)) F1(round,round(x)) F1(roundEven,rint(x))\n"
    "F1(ceil,ceil(x)) F1(fract,x-floor(x)) F1(not,!x)\n"
    "F1(dFdx,dfdx(x)) F1(dFdy,dfdy(x)) F1(fwidth,fwidth(x))\n"
    "static float w_sign(float x){return sign(x);}\n"
    "template<int N> static vec<float,N> w_sign(vec<float,N> x){return sign(x);}\n"
    "static int w_sign(int x){return (x>0)-(x<0);}\n"
    "template<int N> static vec<int,N> w_sign(vec<int,N> x){return vec<int,N>(x>0)-vec<int,"
    "N>(x<0);}\n"
    "template<typename T> static T w_pow(T a,T b){return pow(a,b);}\n"
    "template<typename T> static T w_atan(T a,T b){return atan2(a,b);}\n"
    "template<typename T> static T w_mod(T a,T b){return a-b*floor(a/b);}\n"
    "template<int N> static vec<float,N> w_mod(vec<float,N> a,float b){return a-b*floor(a/b);}\n"
    "template<typename T> static T w_modf(T a,thread T& b){b=trunc(a);return a-b;}\n"
    "template<typename T> static T w_min(T a,T b){return min(a,b);}\n"
    "template<typename T,int N> static vec<T,N> w_min(vec<T,N> a,T b){return min(a,vec<T,"
    "N>(b));}\n"
    "template<typename T> static T w_max(T a,T b){return max(a,b);}\n"
    "template<typename T,int N> static vec<T,N> w_max(vec<T,N> a,T b){return max(a,vec<T,"
    "N>(b));}\n"
    "template<typename T> static T w_clamp(T a,T b,T c){return min(max(a,b),c);}\n"
    "template<typename T,int N> static vec<T,N> w_clamp(vec<T,N> a,T b,T c){\n"
    "return min(max(a,vec<T,N>(b)),vec<T,N>(c));}\n"
    "template<typename T> static T w_mix(T a,T b,T c){return a*(1.0f-c)+b*c;}\n"
    "template<int N> static vec<float,N> w_mix(vec<float,N> a,vec<float,N> b,float c){\n"
    "return a*(1.0f-c)+b*c;}\n"
    "static float w_mix(float a,float b,bool c){return c?b:a;}\n"
    "template<int N> static vec<float,N> w_mix(vec<float,N> a,vec<float,N> b,vec<bool,N> c){\n"
    "return select(a,b,c);}\n"
    "template<typename T> static T w_step(T a,T b){return step(a,b);}\n"
    "template<int N> static vec<float,N> w_step(float a,vec<float,N> b){\n"
    "return step(vec<float,N>(a),b);}\n"
    "template<typename T> static T w_smoothstep(T a,T b,T c){\n"
    "T t=saturate((c-a)/(b-a));return t*t*(3.0f-2.0f*t);}\n"
    "template<int N> static vec<float,N> w_smoothstep(float a,float b,vec<float,N> c){\n"
    "return w_smoothstep(vec<float,N>(a),vec<float,N>(b),c);}\n"
    "template<typename T> static auto w_isnan(T a)->decltype(isnan(a)){return isnan(a);}\n"
    "template<typename T> static auto w_isinf(T a)->decltype(isinf(a)){return isinf(a);}\n"
    "static int w_floatBitsToInt(float a){return as_type<int>(a);}\n"
    "static uint w_floatBitsToUint(float a){return as_type<uint>(a);}\n"
    "template<int N> static vec<int,N> w_floatBitsToInt(vec<float,N> a){\n"
    "return as_type<vec<int,N>>(a);}\n"
    "template<int N> static vec<uint,N> w_floatBitsToUint(vec<float,N> a){\n"
    "return as_type<vec<uint,N>>(a);}\n"
    "static float w_intBitsToFloat(int a){return as_type<float>(a);}\n"
    "static float w_uintBitsToFloat(uint a){return as_type<float>(a);}\n"
    "template<int N> static vec<float,N> w_intBitsToFloat(vec<int,N> a){\n"
    "return as_type<vec<float,N>>(a);}\n"
    "template<int N> static vec<float,N> w_uintBitsToFloat(vec<uint,N> a){\n"
    "return as_type<vec<float,N>>(a);}\n"
    "static uint w_packSnorm2x16(float2 a){return pack_float_to_snorm2x16(a);}\n"
    "static float2 w_unpackSnorm2x16(uint a){return unpack_snorm2x16_to_float(a);}\n"
    "static uint w_packUnorm2x16(float2 a){return pack_float_to_unorm2x16(a);}\n"
    "static float2 w_unpackUnorm2x16(uint a){return unpack_unorm2x16_to_float(a);}\n"
    "static uint w_packHalf2x16(float2 a){return as_type<uint>(half2(a));}\n"
    "static float2 w_unpackHalf2x16(uint a){return float2(as_type<half2>(a));}\n"
    "static float w_dot(float a,float b){return a*b;}\n"
    "template<int N> static float w_dot(vec<float,N> a,vec<float,N> b){return dot(a,b);}\n"
    "static float w_length(float a){return abs(a);}\n"
    "template<int N> static float w_length(vec<float,N> a){return length(a);}\n"
    "template<typename T> static float w_distance(T a,T b){return w_length(a-b);}\n"
    "static float3 w_cross(float3 a,float3 b){return cross(a,b);}\n"
    "static float w_normalize(float a){return a<0?-1.0f:1.0f;}\n"
    "template<int N> static vec<float,N> w_normalize(vec<float,N> a){return normalize(a);}\n"
    "template<typename T> static T w_faceforward(T n,T i,T r){return w_dot(r,i)<0?n:-n;}\n"
    "template<typename T> static T w_reflect(T i,T n){return i-2.0f*w_dot(n,i)*n;}\n"
    "template<typename T> static T w_refract(T i,T n,float e){float d=w_dot(n,i);\n"
    "float k=1.0f-e*e*(1.0f-d*d);return k<0?T(0.0f):e*i-(e*d+sqrt(k))*n;}\n"
    "#define MT template<int C,int R> static matrix<float,C,R>\n"
    "#define MM matrix<float,C,R>\n"
    "#define MO(n,o) MT mo_##n(MM a,MM b){for(int i=0;i<C;i++)a[i]=a[i] o b[i];return a;}\\\n"
    "MT mo_##n(MM a,float b){for(int i=0;i<C;i++)a[i]=a[i] o b;return a;}\\\n"
    "MT mo_##n(float b,MM a){for(int i=0;i<C;i++)a[i]=b o a[i];return a;}\n"
    "MO(add,+) MO(sub,-) MO(div,/)\n"
    "MT mo_neg(MM a){for(int i=0;i<C;i++)a[i]=-a[i];return a;}\n"
    "template<int C,int R> static bool mo_eq(MM a,MM b){\n"
    "for(int i=0;i<C;i++)if(!all(a[i]==b[i]))return false;return true;}\n"
    "MT w_matrixCompMult(MM a,MM b){for(int i=0;i<C;i++)a[i]*=b[i];return a;}\n"
    "template<int R,int C> static matrix<float,C,R> w_outerProduct(vec<float,R> a,vec<float,"
    "C> b){\n"
    "matrix<float,C,R> m;for(int i=0;i<C;i++)m[i]=a*b[i];return m;}\n"
    "template<int C,int R> static matrix<float,R,C> w_transpose(MM a){return transpose(a);}\n"
    "template<int N> static float w_determinant(matrix<float,N,N> a){return determinant(a);}\n"
    "#define CMP(n,o) template<typename T> static auto w_##n(T a,T b)->decltype(a o b){return "
    "a o b;}\n"
    "CMP(lessThan,<) CMP(lessThanEqual,<=) CMP(greaterThan,>) CMP(greaterThanEqual,>=)\n"
    "CMP(equal,==) CMP(notEqual,!=)\n"
    "template<int N> static bool w_any(vec<bool,N> a){return any(a);}\n"
    "template<int N> static bool w_all(vec<bool,N> a){return all(a);}\n"
    "static uint ly(float a){return uint(max(rint(a),0.0f));}\n"
    "#define TT template<typename T> static vec<T,4>\n"
    "typedef Smp<depth2d<float>> D2;typedef Smp<depthcube<float>> DC;\n"
    "typedef Smp<depth2d_array<float>> DA;\n"
    "#define T2 Smp<texture2d<T>>\n"
    "#define TC Smp<texturecube<T>>\n"
    "#define T3 Smp<texture3d<T>>\n"
    "#define TA Smp<texture2d_array<T>>\n";

static const struct {
    const char *need, *of, *text;
} on_demand[] = {
    {"texture textureProj", "texture2d<",
     "TT w_texture(T2 x,float2 p){return x.t.sample(x.s,p);}\n"},
    {"texture textureProj", "texture2d_array<",
     "TT w_texture(TA x,float3 p){return x.t.sample(x.s,p.xy,ly(p.z));}\n"},
    {"texture textureProj", "depth2d<",
     "static float w_texture(D2 x,float3 p){return x.t.sample_compare(x.s,p.xy,saturate(p.z));}\n"},
    {"texture textureProj", "texture2d<",
     "TT w_texture(T2 x,float2 p,float b){return x.t.sample(x.s,p,bias(b));}\n"},
    {"texture textureProj", "texture2d_array<",
     "TT w_texture(TA x,float3 p,float b){return x.t.sample(x.s,p.xy,ly(p.z),bias(b));}\n"},
    {"texture textureProj", "depth2d<",
     "static float w_texture(D2 x,float3 p,float b){return x.t.sample_compare(x.s,p.xy,"
     "saturate(p.z),bias(b));}\n"},
    {"texture textureProj", "texturecube<",
     "TT w_texture(TC x,float3 p){return x.t.sample(x.s,p);}\n"},
    {"texture textureProj", "texturecube<",
     "TT w_texture(TC x,float3 p,float b){return x.t.sample(x.s,p,bias(b));}\n"},
    {"texture textureProj", "texture3d<",
     "TT w_texture(T3 x,float3 p){return x.t.sample(x.s,p);}\n"},
    {"texture textureProj", "texture3d<",
     "TT w_texture(T3 x,float3 p,float b){return x.t.sample(x.s,p,bias(b));}\n"},
    {"texture textureProj", "depthcube<",
     "static float w_texture(DC x,float4 p){return x.t.sample_compare(x.s,p.xyz,"
     "saturate(p.w));}\n"},
    {"texture textureProj", "depthcube<",
     "static float w_texture(DC x,float4 p,float b){return x.t.sample_compare(x.s,p.xyz,"
     "saturate(p.w),bias(b));}\n"},
    {"texture textureProj", "depth2d_array<",
     "static float w_texture(DA x,float4 p){return x.t.sample_compare(x.s,p.xy,ly(p.z),"
     "saturate(p.w));}\n"},
    {"textureLod textureProjLod", "texture2d<",
     "TT w_textureLod(T2 x,float2 p,float b){return x.t.sample(x.s,p,level(b));}\n"},
    {"textureLod textureProjLod", "texture2d_array<",
     "TT w_textureLod(TA x,float3 p,float b){return x.t.sample(x.s,p.xy,ly(p.z),level(b));}\n"},
    {"textureLod textureProjLod", "depth2d<",
     "static float w_textureLod(D2 x,float3 p,float b){return x.t.sample_compare(x.s,p.xy,"
     "saturate(p.z),level(b));}\n"},
    {"textureLod textureProjLod", "texturecube<",
     "TT w_textureLod(TC x,float3 p,float b){return x.t.sample(x.s,p,level(b));}\n"},
    {"textureLod textureProjLod", "texture3d<",
     "TT w_textureLod(T3 x,float3 p,float b){return x.t.sample(x.s,p,level(b));}\n"},
    {"textureGrad textureProjGrad", "texture2d<",
     "TT w_textureGrad(T2 x,float2 p,float2 a,float2 b){return x.t.sample(x.s,p,gradient2d(a,"
     "b));}\n"},
    {"textureGrad textureProjGrad", "texture2d_array<",
     "TT w_textureGrad(TA x,float3 p,float2 a,float2 b){return x.t.sample(x.s,p.xy,ly(p.z),"
     "gradient2d(a,b));}\n"},
    {"textureGrad textureProjGrad", "depth2d<",
     "static float w_textureGrad(D2 x,float3 p,float2 a,float2 b){return "
     "x.t.sample_compare(x.s,p.xy,saturate(p.z),gradient2d(a,b));}\n"},
    {"textureGrad textureProjGrad", "texturecube<",
     "TT w_textureGrad(TC x,float3 p,float3 a,float3 b){return x.t.sample(x.s,p,"
     "gradientcube(a,b));}\n"},
    {"textureGrad textureProjGrad", "texture3d<",
     "TT w_textureGrad(T3 x,float3 p,float3 a,float3 b){return x.t.sample(x.s,p,gradient3d(a,"
     "b));}\n"},
    {"textureGrad textureProjGrad", "depthcube<",
     "static float w_textureGrad(DC x,float4 p,float3 a,float3 b){return "
     "x.t.sample_compare(x.s,p.xyz,saturate(p.w),gradientcube(a,b));}\n"},
    {"textureGrad textureProjGrad", "depth2d_array<",
     "static float w_textureGrad(DA x,float4 p,float2 a,float2 b){return "
     "x.t.sample_compare(x.s,p.xy,ly(p.z),saturate(p.w),gradient2d(a,b));}\n"},
    {"textureOffset textureProjOffset", "texture2d<",
     "TT w_textureOffset(T2 x,float2 p,int2 o){return x.t.sample(x.s,p,o);}\n"},
    {"textureOffset textureProjOffset", "texture2d_array<",
     "TT w_textureOffset(TA x,float3 p,int2 o){return x.t.sample(x.s,p.xy,ly(p.z),o);}\n"},
    {"textureOffset textureProjOffset", "depth2d<",
     "static float w_textureOffset(D2 x,float3 p,int2 o){return x.t.sample_compare(x.s,p.xy,"
     "saturate(p.z),o);}\n"},
    {"textureOffset textureProjOffset", "texture2d<",
     "TT w_textureOffset(T2 x,float2 p,int2 o,float b){return x.t.sample(x.s,p,bias(b),o);}\n"},
    {"textureOffset textureProjOffset", "texture2d_array<",
     "TT w_textureOffset(TA x,float3 p,int2 o,float b){return x.t.sample(x.s,p.xy,ly(p.z),"
     "bias(b),o);}\n"},
    {"textureOffset textureProjOffset", "depth2d<",
     "static float w_textureOffset(D2 x,float3 p,int2 o,float b){return "
     "x.t.sample_compare(x.s,p.xy,saturate(p.z),bias(b),o);}\n"},
    {"textureOffset textureProjOffset", "texture3d<",
     "TT w_textureOffset(T3 x,float3 p,int3 o){return x.t.sample(x.s,p,o);}\n"},
    {"textureOffset textureProjOffset", "texture3d<",
     "TT w_textureOffset(T3 x,float3 p,int3 o,float b){return x.t.sample(x.s,p,bias(b),o);}\n"},
    {"textureLodOffset textureProjLodOffset", "texture2d<",
     "TT w_textureLodOffset(T2 x,float2 p,float b,int2 o){return x.t.sample(x.s,p,level(b),o);}\n"},
    {"textureLodOffset textureProjLodOffset", "texture2d_array<",
     "TT w_textureLodOffset(TA x,float3 p,float b,int2 o){return x.t.sample(x.s,p.xy,ly(p.z),"
     "level(b),o);}\n"},
    {"textureLodOffset textureProjLodOffset", "depth2d<",
     "static float w_textureLodOffset(D2 x,float3 p,float b,int2 o){return "
     "x.t.sample_compare(x.s,p.xy,saturate(p.z),level(b),o);}\n"},
    {"textureLodOffset textureProjLodOffset", "texture3d<",
     "TT w_textureLodOffset(T3 x,float3 p,float b,int3 o){return x.t.sample(x.s,p,level(b),o);}\n"},
    {"textureGradOffset textureProjGradOffset", "texture2d<",
     "TT w_textureGradOffset(T2 x,float2 p,float2 a,float2 b,int2 o){return x.t.sample(x.s,p,"
     "gradient2d(a,b),o);}\n"},
    {"textureGradOffset textureProjGradOffset", "texture2d_array<",
     "TT w_textureGradOffset(TA x,float3 p,float2 a,float2 b,int2 o){return x.t.sample(x.s,"
     "p.xy,ly(p.z),gradient2d(a,b),o);}\n"},
    {"textureGradOffset textureProjGradOffset", "depth2d<",
     "static float w_textureGradOffset(D2 x,float3 p,float2 a,float2 b,int2 o){return "
     "x.t.sample_compare(x.s,p.xy,saturate(p.z),gradient2d(a,b),o);}\n"},
    {"textureGradOffset textureProjGradOffset", "texture3d<",
     "TT w_textureGradOffset(T3 x,float3 p,float3 a,float3 b,int3 o){return x.t.sample(x.s,p,"
     "gradient3d(a,b),o);}\n"},
    {"textureGradOffset textureProjGradOffset", "depth2d_array<",
     "static float w_textureGradOffset(DA x,float4 p,float2 a,float2 b,int2 o){return "
     "x.t.sample_compare(x.s,p.xy,ly(p.z),saturate(p.w),gradient2d(a,b),o);}\n"},
    {"textureProj", "texture2d<",
     "TT w_textureProj(T2 x,float3 p){return w_texture(x,p.xy/p.z);}\n"
     "TT w_textureProj(T2 x,float4 p){return w_texture(x,p.xy/p.w);}\n"},
    {"textureProj", "depth2d<",
     "static float w_textureProj(D2 x,float4 p){return w_texture(x,p.xyz/p.w);}\n"},
    {"textureProj", "texture3d<",
     "TT w_textureProj(T3 x,float4 p){return w_texture(x,p.xyz/p.w);}\n"},
    {"textureProj", "texture2d<",
     "TT w_textureProj(T2 x,float3 p,float b){return w_texture(x,p.xy/p.z,b);}\n"
     "TT w_textureProj(T2 x,float4 p,float b){return w_texture(x,p.xy/p.w,b);}\n"},
    {"textureProj", "depth2d<",
     "static float w_textureProj(D2 x,float4 p,float b){return w_texture(x,p.xyz/p.w,b);}\n"},
    {"textureProj", "texture3d<",
     "TT w_textureProj(T3 x,float4 p,float b){return w_texture(x,p.xyz/p.w,b);}\n"},
    {"textureProjLod", "texture2d<",
     "TT w_textureProjLod(T2 x,float3 p,float b){return w_textureLod(x,p.xy/p.z,b);}\n"
     "TT w_textureProjLod(T2 x,float4 p,float b){return w_textureLod(x,p.xy/p.w,b);}\n"},
    {"textureProjLod", "depth2d<",
     "static float w_textureProjLod(D2 x,float4 p,float b){return w_textureLod(x,p.xyz/p.w,b);}\n"},
    {"textureProjLod", "texture3d<",
     "TT w_textureProjLod(T3 x,float4 p,float b){return w_textureLod(x,p.xyz/p.w,b);}\n"},
    {"textureProjGrad", "texture2d<",
     "TT w_textureProjGrad(T2 x,float3 p,float2 a,float2 b){return w_textureGrad(x,p.xy/p.z,a,"
     "b);}\n"
     "TT w_textureProjGrad(T2 x,float4 p,float2 a,float2 b){return w_textureGrad(x,p.xy/p.w,a,"
     "b);}\n"},
    {"textureProjGrad", "depth2d<",
     "static float w_textureProjGrad(D2 x,float4 p,float2 a,float2 b){return w_textureGrad(x,"
     "p.xyz/p.w,a,b);}\n"},
    {"textureProjGrad", "texture3d<",
     "TT w_textureProjGrad(T3 x,float4 p,float3 a,float3 b){return w_textureGrad(x,p.xyz/p.w,"
     "a,b);}\n"},
    {"textureProjOffset", "texture2d<",
     "TT w_textureProjOffset(T2 x,float3 p,int2 o){return w_textureOffset(x,p.xy/p.z,o);}\n"
     "TT w_textureProjOffset(T2 x,float4 p,int2 o){return w_textureOffset(x,p.xy/p.w,o);}\n"},
    {"textureProjOffset", "depth2d<",
     "static float w_textureProjOffset(D2 x,float4 p,int2 o){return w_textureOffset(x,"
     "p.xyz/p.w,o);}\n"},
    {"textureProjOffset", "texture3d<",
     "TT w_textureProjOffset(T3 x,float4 p,int3 o){return w_textureOffset(x,p.xyz/p.w,o);}\n"},
    {"textureProjOffset", "texture2d<",
     "TT w_textureProjOffset(T2 x,float3 p,int2 o,float b){return w_textureOffset(x,p.xy/p.z,"
     "o,b);}\n"
     "TT w_textureProjOffset(T2 x,float4 p,int2 o,float b){return w_textureOffset(x,p.xy/p.w,"
     "o,b);}\n"},
    {"textureProjOffset", "depth2d<",
     "static float w_textureProjOffset(D2 x,float4 p,int2 o,float b){return w_textureOffset(x,"
     "p.xyz/p.w,o,b);}\n"},
    {"textureProjOffset", "texture3d<",
     "TT w_textureProjOffset(T3 x,float4 p,int3 o,float b){return w_textureOffset(x,p.xyz/p.w,"
     "o,b);}\n"},
    {"textureProjLodOffset", "texture2d<",
     "TT w_textureProjLodOffset(T2 x,float3 p,float b,int2 o){return w_textureLodOffset(x,"
     "p.xy/p.z,b,o);}\n"
     "TT w_textureProjLodOffset(T2 x,float4 p,float b,int2 o){return w_textureLodOffset(x,"
     "p.xy/p.w,b,o);}\n"},
    {"textureProjLodOffset", "depth2d<",
     "static float w_textureProjLodOffset(D2 x,float4 p,float b,int2 o){return "
     "w_textureLodOffset(x,p.xyz/p.w,b,o);}\n"},
    {"textureProjLodOffset", "texture3d<",
     "TT w_textureProjLodOffset(T3 x,float4 p,float b,int3 o){return w_textureLodOffset(x,"
     "p.xyz/p.w,b,o);}\n"},
    {"textureProjGradOffset", "texture2d<",
     "TT w_textureProjGradOffset(T2 x,float3 p,float2 a,float2 b,int2 o){return "
     "w_textureGradOffset(x,p.xy/p.z,a,b,o);}\n"
     "TT w_textureProjGradOffset(T2 x,float4 p,float2 a,float2 b,int2 o){return "
     "w_textureGradOffset(x,p.xy/p.w,a,b,o);}\n"},
    {"textureProjGradOffset", "depth2d<",
     "static float w_textureProjGradOffset(D2 x,float4 p,float2 a,float2 b,int2 o){return "
     "w_textureGradOffset(x,p.xyz/p.w,a,b,o);}\n"},
    {"textureProjGradOffset", "texture3d<",
     "TT w_textureProjGradOffset(T3 x,float4 p,float3 a,float3 b,int3 o){return "
     "w_textureGradOffset(x,p.xyz/p.w,a,b,o);}\n"},
    {"textureSize texelFetch texelFetchOffset", NULL,
     "template<typename T> static uint lv(T t,int l){\n"
     "return uint(clamp(l,0,int(t.get_num_mip_levels())-1));}\n"
     "#define SZ(X) {uint n=lv(x.t,l);return int2(x.t.get_width(n),x.t.get_height(n));}\n"
     "template<typename T> static int2 w_textureSize(T2 x,int l)SZ()\n"
     "template<typename T> static int2 w_textureSize(TC x,int l)SZ()\n"
     "static int2 w_textureSize(D2 x,int l)SZ()\n"
     "static int2 w_textureSize(DC x,int l)SZ()\n"
     "template<typename T> static int3 w_textureSize(T3 x,int l){uint n=lv(x.t,l);\n"
     "return int3(x.t.get_width(n),x.t.get_height(n),x.t.get_depth(n));}\n"
     "template<typename T> static int3 w_textureSize(TA x,int l){uint n=lv(x.t,l);\n"
     "return int3(x.t.get_width(n),x.t.get_height(n),x.t.get_array_size());}\n"
     "static int3 w_textureSize(DA x,int l){uint n=lv(x.t,l);\n"
     "return int3(x.t.get_width(n),x.t.get_height(n),x.t.get_array_size());}\n"},
    {"texelFetch texelFetchOffset", NULL,
     "TT w_texelFetch(T2 x,int2 p,int l){\n"
     "return l>=0&&l<int(x.t.get_num_mip_levels())&&all(p>=0)&&all(p<w_textureSize(x,l))\n"
     "?x.t.read(uint2(p),uint(l)):vec<T,4>(0);}\n"
     "TT w_texelFetch(T3 x,int3 p,int l){\n"
     "return l>=0&&l<int(x.t.get_num_mip_levels())&&all(p>=0)&&all(p<w_textureSize(x,l))\n"
     "?x.t.read(uint3(p),uint(l)):vec<T,4>(0);}\n"
     "TT w_texelFetch(TA x,int3 p,int l){\n"
     "return l>=0&&l<int(x.t.get_num_mip_levels())&&all(p>=0)&&all(p<w_textureSize(x,l))\n"
     "?x.t.read(uint2(p.xy),uint(p.z),uint(l)):vec<T,4>(0);}\n"
     "TT w_texelFetchOffset(T2 x,int2 p,int l,int2 o){return w_texelFetch(x,p+o,l);}\n"
     "TT w_texelFetchOffset(T3 x,int3 p,int l,int3 o){return w_texelFetch(x,p+o,l);}\n"
     "TT w_texelFetchOffset(TA x,int3 p,int l,int2 o){return w_texelFetch(x,p+int3(o,0),l);}\n"},
    {"inverse", NULL,
     "static float2x2 w_inverse(float2x2 m){\n"
     "return float2x2(m[1][1],-m[0][1],-m[1][0],m[0][0])*(1.0f/determinant(m));}\n"
     "static float3x3 w_inverse(float3x3 m){float3 a=cross(m[1],m[2]),b=cross(m[2],m[0]),\n"
     "c=cross(m[0],m[1]);return transpose(float3x3(a,b,c))*(1.0f/dot(m[0],a));}\n"
     "static float4x4 w_inverse(float4x4 m){\n"
     "float a=m[0][0]*m[1][1]-m[0][1]*m[1][0],b=m[0][0]*m[1][2]-m[0][2]*m[1][0],\n"
     "c=m[0][0]*m[1][3]-m[0][3]*m[1][0],d=m[0][1]*m[1][2]-m[0][2]*m[1][1],\n"
     "e=m[0][1]*m[1][3]-m[0][3]*m[1][1],f=m[0][2]*m[1][3]-m[0][3]*m[1][2],\n"
     "g=m[2][0]*m[3][1]-m[2][1]*m[3][0],h=m[2][0]*m[3][2]-m[2][2]*m[3][0],\n"
     "i=m[2][0]*m[3][3]-m[2][3]*m[3][0],j=m[2][1]*m[3][2]-m[2][2]*m[3][1],\n"
     "k=m[2][1]*m[3][3]-m[2][3]*m[3][1],l=m[2][2]*m[3][3]-m[2][3]*m[3][2];\n"
     "return float4x4(m[1][1]*l-m[1][2]*k+m[1][3]*j,m[0][2]*k-m[0][1]*l-m[0][3]*j,\n"
     "m[3][1]*f-m[3][2]*e+m[3][3]*d,m[2][2]*e-m[2][1]*f-m[2][3]*d,\n"
     "m[1][2]*i-m[1][0]*l-m[1][3]*h,m[0][0]*l-m[0][2]*i+m[0][3]*h,\n"
     "m[3][2]*c-m[3][0]*f-m[3][3]*b,m[2][0]*f-m[2][2]*c+m[2][3]*b,\n"
     "m[1][0]*k-m[1][1]*i+m[1][3]*g,m[0][1]*i-m[0][0]*k-m[0][3]*g,\n"
     "m[3][0]*e-m[3][1]*c+m[3][3]*a,m[2][1]*c-m[2][0]*e-m[2][3]*a,\n"
     "m[1][1]*h-m[1][0]*j-m[1][2]*g,m[0][0]*j-m[0][1]*h+m[0][2]*g,\n"
     "m[3][1]*b-m[3][0]*d-m[3][2]*a,m[2][0]*d-m[2][1]*b+m[2][2]*a)\n"
     "*(1.0f/(a*l-b*k+c*j+d*i-e*h+f*g));}\n"},
};

/**
 * Tell whether a text calls one of some functions.
 * @param text (Str)
 * @param names (Str)
 * @return (bool)
 */
static bool calls(Str text, Str names) {
    while (names.n) {
        const ptrdiff_t end = str_find_ch(names, ' ');
        const size_t n      = end < 0 ? names.n : (size_t)end;
        char call[40];
        snprintf(call, sizeof call, "w_" STR_FMT "(", STR_ARG(str_sub(names, 0, n)));
        if (str_find(text, str_c(call)) >= 0)
            return true;
        names = str_sub(names, MIN(n + 1, names.n), names.n);
    }
    return false;
}

/**
 * Write what the text of a program needs from this file.
 * @param out (Buf*)
 * @param text (Str)
 * @return (void)
 */
void glsl_write_prelude(Buf* out, Str text) {
    buf_puts(out, str_c(glsl_prelude));
    for (size_t i = 0; i < ARRAY_LEN(on_demand); i++)
        if ((!on_demand[i].of || str_find(text, str_c(on_demand[i].of)) >= 0) &&
            calls(text, str_c(on_demand[i].need)))
            buf_puts(out, str_c(on_demand[i].text));
}
