#include "jit_answer.h"

typedef struct Check {
    const char *name, *code;
    const char* want;
} Check;

static const Check checks[] = {
    {"map shrink",
     "()=>{var a=[1,2,3,4,5,6];return a.map((x,i)=>{if(i==1)a.length=2;return x}).join()}",
     "1,2,,,,"},
    {"sort shrink",
     "()=>{var a=[5,4,3,2,1];a.sort((x,y)=>{a.length=0;return x-y});return a.join()}", "1,2,3,4,5"},
    {"indexOf valueOf",
     "()=>{var a=[1.1,2.2,3.3,4.4];return a.indexOf(4.4,{valueOf(){a.length=1;return 0}})}", "-1"},
    {"includes valueOf",
     "()=>{var a=[1.1,2.2,3.3];return a.includes(undefined,{valueOf(){a.length=1;return 0}})}",
     "true"},
    {"fill valueOf",
     "()=>{var a=new Array(100).fill(1);a.fill({valueOf(){return 7}},{valueOf(){a.length=2;return "
     "0}},50);return a.length}",
     "50"},
    {"splice species",
     "()=>{var a=[1,2,3,4];a.constructor={[Symbol.species]:function(){return new Array(1)}};return "
     "a.splice(0,{valueOf(){a.length=1;return 4}}).length}",
     "4"},
    {"concat getter",
     "()=>{var a=[1,2,3];Object.defineProperty(a,1,{get(){a.length=1;return 9}});return "
     "a.concat([4]).join()}",
     "1,9,,4"},
    {"slice valueOf",
     "()=>{var a=[];for(var i=0;i<100;i++)a.push(i+.5);return "
     "a.slice(0,{valueOf(){a.length=3;return 90}}).length}",
     "90"},
    {"join toString", "()=>{var a=[1,{toString(){a.length=0;return 'x'}},3];return a.join()}",
     "1,x,"},
    {"reduceRight", "()=>{var a=[1,2,3,4];return a.reduceRight((s,x)=>{a.length=1;return s+x})}",
     "8"},
    {"copyWithin",
     "()=>{var a=[1,2,3,4,5,6];a.copyWithin(0,{valueOf(){a.length=2;return 3}});return a.length}",
     "2"},
    {"unshift proxy",
     "()=>{var p=new Proxy([1,2,3],{get(t,k){if(k=='1')t.length=1;return t[k]}});return "
     "Array.prototype.unshift.call(p,0)}",
     "4"},
    {"flat",
     "()=>{var a=[[1],[2],[3]];Object.defineProperty(a[0],0,{get(){a.length=1;return 1}});return "
     "a.flat().join()}",
     "1"},
    {"spread iterator",
     "()=>{var a=[1,2,3];var it=a[Symbol.iterator]();a.length=1;return [...it].join()}", "1"},
    {"elements kind",
     "i=>{function f(a,v){a[0]=v;return a[0]}var a=[1.5,2.5];f(a,3.5);var o={};return "
     "f(a,o)===o&&a[1]}",
     "2.5"},
    {"detach set",
     "()=>{var b=new ArrayBuffer(64),u=new "
     "Uint8Array(b);u.fill({valueOf(){b.transfer();return 1}});return u.length}",
     "!TypeError"},
    {"detach index",
     "()=>{var b=new ArrayBuffer(64),u=new Float64Array(b);u[{toString(){b.transfer();return "
     "'3'}}]={valueOf(){return 5}};return u[3]}",
     "undefined"},
    {"resize sort",
     "()=>{var b=new ArrayBuffer(64,{maxByteLength:128}),u=new Int32Array(b);for(var "
     "i=0;i<16;i++)u[i]=16-i;u.sort((x,y)=>{b.resize(8);return x-y});return u.length}",
     "2"},
    {"resize subarray",
     "()=>{var b=new ArrayBuffer(64,{maxByteLength:64}),u=new Uint8Array(b);var "
     "s=u.subarray(0,{valueOf(){b.resize(4);return 60}});return u.length}",
     "!RangeError"},
    {"resize copyWithin",
     "()=>{var b=new ArrayBuffer(64,{maxByteLength:64}),u=new "
     "Uint8Array(b);u.copyWithin(0,{valueOf(){b.resize(8);return 32}});return u.length}",
     "8"},
    {"resize set",
     "()=>{var b=new ArrayBuffer(64,{maxByteLength:64}),u=new Uint8Array(b);u.set({length:40,get "
     "0(){b.resize(2);return 1},39:5});return u.length}",
     "2"},
    {"DataView",
     "()=>{var b=new ArrayBuffer(16,{maxByteLength:16}),d=new "
     "DataView(b);d.setFloat64({valueOf(){b.resize(4);return 0}},1);return 1}",
     "!RangeError"},
    {"DataView big", "()=>new DataView(new ArrayBuffer(8)).getUint32(0xfffffffd)", "!RangeError"},
    {"slice resize",
     "()=>{var b=new ArrayBuffer(64,{maxByteLength:64}),u=new Uint8Array(b).fill(3);return "
     "u.slice(0,{valueOf(){b.resize(4);return 64}}).length}",
     "64"},
    {"with",
     "()=>{var b=new ArrayBuffer(8,{maxByteLength:8}),u=new Uint8Array(b);return "
     "u.with(7,{valueOf(){b.resize(2);return 1}}).length}",
     "!RangeError"},
    {"Atomics",
     "()=>{var b=new ArrayBuffer(16,{maxByteLength:16}),u=new "
     "Int32Array(b);Atomics.store(u,3,{valueOf(){b.resize(4);return 1}});return u.length}",
     "!RangeError"},
    {"map iterate delete",
     "()=>{var m=new "
     "Map([[1,1],[2,2],[3,3]]),s=0;m.forEach((v,k)=>{s+=v;m.clear();if(s<50)m.set(s+100,s)});"
     "return s>0}",
     "true"},
    {"json reviver",
     "()=>JSON.stringify(JSON.parse('[1,[2,3],{\"a\":4}]',function(k,v){if(k=='0'&&Array.isArray("
     "this)&&this.length==3)this[1]=7;return v}))",
     "[1,7,{\"a\":4}]"},
    {"json toJSON", "()=>{var a=[1,{toJSON(){a.length=1;return 2}},3];return JSON.stringify(a)}",
     "[1,2,null]"},
    {"replace grows",
     "()=>{var s='a'.repeat(300);return "
     "s.replace(/a/g,()=>{RegExp.prototype.test.call(/b/,'b');return 'bc'}).length}",
     "600"},
    {"lastIndex",
     "()=>{var r=/a/g;r.lastIndex={valueOf(){r.compile('(b)(c)(d)','g');return 0}};var "
     "m=r.exec('xbcd');return m&&m.length}",
     "4"},
    {"repeat huge", "()=>'ab'.repeat(2**30).length", "!RangeError"},
    {"pad huge", "()=>'a'.padEnd(2**31,'xyz').length", "!RangeError"},
    {"arguments",
     "()=>{function f(a){arguments.length=9e8;return "
     "Array.prototype.slice.call(arguments,0,3).length+a}return f(1)}",
     "4"},
    {"ctor proto",
     "()=>{class A{constructor(){this.x=1.1}}var P=new Proxy(A,{get(t,k){if(k=='prototype')return "
     "{y:2};return t[k]}});return Reflect.construct(A,[],P).y}",
     "!TypeError"},
    {"getter deopt",
     "i=>{var o={a:1.5,b:2};function f(o){var x=o.a;o.b;return "
     "x+o.a}if(i==399)Object.defineProperty(o,'b',{get(){o.a={valueOf(){return 40}};return "
     "1}});return f(o)}",
     "41.5"},
    {"tdz", "()=>{var r;try{(()=>{r=()=>x;r();let x=1})()}catch(e){return e.name}}",
     "ReferenceError"},
    {"len -1", "()=>{var a=[1,2,3];a.length=0;for(var i=0;i<3;i++)a.pop();return a.length}", "0"},
    {"int edge", "()=>{function f(x){return Math.max(0,x|0)-2147483648-1}return f(-1)}",
     "-2147483649"},
    {"minus zero", "()=>{function f(x){return Object.is(x*0,-0)}return f(-5)}", "true"},
    {"oob loop",
     "()=>{function f(a,i){return a[i]}var a=[1.1,2.2];for(var i=0;i<50;i++)f(a,i&1);return "
     "[f(a,-1),f(a,2),f(a,4294967295),f(a,1e9)].join()}",
     ",,,"},
    {"gen reenter",
     "()=>{var g=(function*(){try{g.next()}catch(e){yield e.name}})();return g.next().value}",
     "TypeError"},
    {"weakref",
     "()=>{var w=[];for(var i=0;i<200;i++)w.push(new WeakRef({i}));if(typeof "
     "gc=='function')gc();return w.length}",
     "200"},
    {"long array shrinks in a compiled loop",
     "i=>{const a=Array.from({length:900},(_,k)=>k);const f=(a,n)=>{let s=0;for(let "
     "k=0;k<a.length;k++){s+=a[k];if(k==n)a.length=10}return s};f([1,2,3],-1);return "
     "f(a,i?600:-1)}",
     "180300"},
    {"long array grows in a compiled loop",
     "()=>{const a=Array(400).fill(1);let s=0;for(let "
     "k=0;k<a.length&&k<3000;k++){s+=a[k];if(k<2600)a.push(k&1)}return s}",
     "1700"},
    {"arguments of a spread call grow",
     "()=>{const a=Array(700).fill(2);function f(...r){for(let k=0;k<4000;k++)a.push(k);return "
     "r.length+r[699]+arguments[698]}return f(...a)}",
     "704"},
    {"spread into a native that calls back",
     "()=>{const a=Array(700).fill(3);a[0]={valueOf(){for(let "
     "k=0;k<4000;k++)a.push(k);a.length=0;return 9}};return Math.max(...a)}",
     "9"},
    {"apply with a list that goes away",
     "()=>{const "
     "a=Array(700).fill(3);a[1]={valueOf(){a.length=0;a.push(...Array(3000).fill(1));return "
     "8}};return Math.max.apply(null,a)}",
     "8"},
    {"sort of a long array that grows",
     "()=>{const a=Array.from({length:600},(_,k)=>600-k);let n=0;a.sort((x,y)=>{if(!n++)for(let "
     "k=0;k<5000;k++)a.push(0);return x-y});return a[0]+a[599]}",
     "601"},
    {"join of a long array that grows",
     "()=>{const a=Array(500).fill(1);a[3]={toString(){for(let "
     "k=0;k<5000;k++)a.push(2);return'x'}};return a.join('').length}",
     "500"},
    {"flat of a long array that shrinks",
     "()=>{const "
     "a=Array(500).fill(0).map(()=>[1]);Object.defineProperty(a[2],0,{get(){a.length=5;return "
     "1}});return a.flat().length}",
     "5"},
    {"JSON of a long array that grows",
     "()=>{const a=Array(500).fill(1);a[1]={toJSON(){for(let k=0;k<5000;k++)a.push(2);return "
     "7}};return JSON.stringify(a).length}",
     "1001"},
    {"Array.from of a list that grows",
     "()=>{const a=Array(300).fill(1);return Array.from(a,(x,k)=>{if(k<900)a.push(k);return "
     "x}).length}",
     "1200"},
    {"splice whose species changes the list",
     "()=>{const "
     "a=Array(700).fill(4);a.constructor={[Symbol.species]:function(n){a.length=2;return[]}};"
     "return a.splice(1,600).length}",
     "600"},
    {"concat whose species changes the list",
     "()=>{const "
     "a=Array(700).fill(4),b=Array(700).fill(5);a.constructor={[Symbol.species]:function(){b."
     "length=1;return[]}};return a.concat(b).length}",
     "701"},
    {"unshift of what changes nothing",
     "()=>{const a=Array(700).fill(4);a.unshift(...a);return a.length}", "1400"},
    {"destructuring of a list that shrinks",
     "()=>{const a=Array(700).fill(4);const [x,{y=(a.length=0,1)},...z]=a;return z.length}", "0"},
    {"for of over a list that moves",
     "()=>{const a=Array(300).fill(1);let s=0;for(const x of "
     "a){s+=x;if(a.length<4000)a.push(1,1,1)}return s}",
     "4002"},
    {"index that detaches in a compiled store",
     "i=>{const b=new ArrayBuffer(4096),u=new "
     "Float64Array(b),f=(u,k,v)=>{u[k]=v};f(u,3,1.5);f(u,{toString(){if(i>300)b.transfer();return'"
     "300'}},2.5);return u.length>0?1:0}",
     "0"},
    {"resized buffer in a compiled loop",
     "i=>{const b=new ArrayBuffer(4096,{maxByteLength:8192}),u=new Uint8Array(b);const "
     "f=(u,n)=>{let s=0;for(let k=0;k<4096;k++){u[k]=1;s+=u[k]|0;if(k==n)b.resize(16)}return "
     "s};return f(u,i>200?100:-1)}",
     "101"},
    {"views that follow a buffer",
     "()=>{const b=new ArrayBuffer(4096,{maxByteLength:8192}),u=new Uint16Array(b,8);let "
     "s=0;for(let k=0;k<40;k++){b.resize(k%2?8192:9);for(let j=0;j<u.length;j++)s+=u[j]+1}return "
     "s}",
     "81840"},
    {"loops that end at the largest numbers",
     "()=>{const u=new Uint8Array(64);let s=0;for(let "
     "k=2147483600;k<=2147483647;k++)s+=u[k|0]===undefined?1:0;for(let "
     "k=-5;k<70;k++)s+=u[k]===undefined?1:0;return s}",
     "59"},
    {"index that wraps",
     "()=>{const u=new Int32Array(32).fill(1);let s=0;for(let k=0;k<200;k++){const "
     "j=Math.imul(k,0x8000001);s+=u[j]===undefined?0:1}return s}",
     "1"},
    {"getter that changes the kind of what is read",
     "i=>{const f=o=>o.a+o.b.c;const "
     "o={a:1,b:{c:2}};if(i==350)Object.defineProperty(o,'a',{get(){o.b={get c(){return'x'}};return "
     "1}});return f(o)}",
     "3"},
    {"prototype that changes in the middle",
     "i=>{class A{get v(){return 1}m(){return 2}}class B extends A{}const b=new B,f=(b,k)=>{let "
     "s=0;for(let j=0;j<20;j++){s+=b.m();if(j==k)A.prototype.m=()=>10}return s};return "
     "f(b,i==300?5:-1)}",
     "40"},
    {"map cleared while it is walked",
     "()=>{const m=new Map;for(let k=0;k<500;k++)m.set(k,k);let n=0;for(const [k] of "
     "m){n++;if(k==3)m.clear();if(k==3)for(let j=0;j<2000;j++)m.set('a'+j,j)}return n}",
     "2004"},
    {"set changed by the other one",
     "()=>{const a=new Set([1,2,3,4]);const other={size:3,has(x){a.clear();for(let "
     "k=9;k<400;k++)a.add(k);return true},keys(){return[][Symbol.iterator]()}};return "
     "a.intersection(other).size>0}",
     "false"},
    {"callback that ends the expression at hand",
     "()=>{const r=/(a)|(b)/g;let "
     "n=0;return'ab'.repeat(300).replace(r,(m,x)=>{r.lastIndex=0;if(++n<9)r.compile('(c)(d)(e)(f)',"
     "'g');return x?'':'zz'}).length}",
     "600"},
    {"generator that is resumed while it runs",
     "()=>{let g,s=0;g=(function*(){for(let k=0;k<50;k++){try{g.next()}catch{s++}yield "
     "k}})();for(const _ of g);return s}",
     "50"},
    {"bound function of many arguments",
     "()=>{let f=function(){return arguments.length};for(let "
     "k=0;k<30;k++)f=f.bind(null,1,2,3);return f(...Array(500))}",
     "590"},
    {"frozen while it is written",
     "i=>{const a=[1,2,3,4],f=(a,v)=>{for(let "
     "k=0;k<4;k++)a[k]=v};f(a,1);if(i>300)Object.freeze(a);f(a,2);return a[3]}",
     "1"},
};

/**
 * Run all checks one way.
 * @param threshold (int) of the compiler, 0 for none
 * @param stress (const char*) for JS_GC_STRESS
 * @param rounds (int)
 * @return (void)
 */
static void run_checks(int threshold, const char* stress, int rounds) {
    setenv("JS_GC_STRESS", stress, 1);
    for (size_t k = 0; k < ARRAY_LEN(checks); k++) {
        Arena a = {0};
        Buf b   = {0};
        buf_printf(&b,
                   "var h; { const f = %s; try { for (let i = 0; i < %d; i++) h = f(i) } catch (e) "
                   "{ h = '!' + e.name } } h = String(h)",
                   checks[k].code, rounds);
        Str got = answer(buf_str(&b), (Run){.threshold = threshold, .limit = 20000}, &a);
        bool ok = got.p && (!checks[k].want || rounds != 400 || str_eq(got, str_c(checks[k].want)));
        CHECK(ok);
        if (!ok)
            fprintf(stderr, "%s, threshold %d, stress %s: " STR_FMT "\n", checks[k].name, threshold,
                    stress, STR_ARG(got));
        buf_free(&b);
        arena_free(&a);
    }
    unsetenv("JS_GC_STRESS");
}

/**
 * Prototypes change 2^32 times, and a cache of the first round has the number of today again: it
 * must not give the accessor that is now where a value was.
 * @param threshold (int) of the compiler
 * @return (void)
 */
static void epoch_wraps(int threshold) {
    const int saved = jit_threshold;
    if (saved)
        jit_threshold = threshold;
    JSRuntime* rt = js_runtime_new();
    JSContext* cx = js_context_new(rt);
    static const char learn[] =
        "const P = {m: 1.5}, o = Object.create(P), Q = {}, R = Object.create(Q);"
        "const f = o => o.m; for (let i = 0; i < 2000; i++) f(o)";
    JSValue v = js_eval(cx, str_c(learn), S("a.js"), 1, 0);
    CHECK(v != JS_EXCEPTION);
    const u32 learned = rt->epoch;
    js_eval(cx, S("Object.defineProperty(P, 'm', {get() { return 7 }})"), S("d.js"), 1, 0);
    CHECK(rt->epoch > learned);
    rt->epoch = UINT32_MAX;
    js_eval(cx, S("Q.a = 1; delete Q.a"), S("b.js"), 1, 0);
    CHECK(rt->epoch && rt->epoch < learned);
    rt->epoch = learned;
    v         = js_eval(cx, S("f(o)"), S("c.js"), 1, 0);
    CHECK(js_is_number(v) && js_as_number(v) == 7);
    js_context_free(cx);
    js_runtime_free(rt);
    jit_threshold = saved;
}

typedef struct Kept {
    JSValue self;
    u64 field[40];
} Kept;

enum { KEPT = 64 };

static JSValue g_kept[KEPT];

/**
 * Free a struct with its object.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void kept_finalize(JSRuntime* rt, void* p) {
    js_forget_native(rt, p);
    free(p);
}

/**
 * Make objects that nothing refers to but the address of a field.
 * @param cx (JSContext*)
 * @param cls (u32)
 * @param field (u64* volatile*) of the first half of them
 * @return (void)
 */
__attribute__((noinline)) static void make_kept(JSContext* cx, u32 cls, u64* volatile* field) {
    for (size_t i = 0; i < KEPT; i++) {
        Kept* k = xcalloc(1, sizeof *k);
        k->self = g_kept[i] = js_object_class(cx, cls, k, JS_NULL);
        js_note_native(js_runtime(cx), k);
        if (i < KEPT / 2)
            field[i] = &k->field[i];
    }
}

/**
 * An object lives while the C stack has nothing left of its struct but the address of a field, and
 * goes when there is not even that.
 * @return (void)
 */
static void fields_keep(void) {
    static const JSClassDef def = {.name = "Kept", .finalize = kept_finalize};
    u64* volatile field[KEPT / 2];
    JSRuntime* rt = js_runtime_new();
    JSContext* cx = js_context_new(rt);
    size_t lives = 0, stay = 0;
    make_kept(cx, js_new_class(rt, &def), field);
    js_eval(cx, S("(function f(n) { return n && f(n - 1) + [n].length })(200)"), S("a.js"), 1, 0);
    js_gc(rt);
    for (size_t i = 0; i < KEPT; i++)
        *(i < KEPT / 2 ? &lives : &stay) += js_is_live(rt, g_kept[i]);
    CHECK(lives == KEPT / 2);
    CHECK(stay < KEPT / 4);
    for (size_t i = 0; lives == KEPT / 2 && i < KEPT / 2; i++)
        CHECK(!*field[i]);
    js_context_free(cx);
    js_runtime_free(rt);
}

/**
 * Run the checks in every way.
 * @return (int)
 */
int main(void) {
    epoch_wraps(1);
    epoch_wraps(0);
    fields_keep();
    run_checks(0, "0", 400);
    run_checks(1, "0", 400);
    run_checks(1, "61", 12);
    run_checks(0, "7", 3);
    TEST_DONE();
}
