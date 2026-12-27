#include "../test.h"
#include "js.h"
#include <stdlib.h>

static const char* const cases[][2] = {
    {"JSON.parse('')", "SyntaxError: Unexpected end of JSON input"},
    {"JSON.parse('{')",
     "SyntaxError: Expected property name or '}' in JSON at position 1 (line 1 column 2)"},
    {"JSON.parse('[1 2]')", "SyntaxError: Expected ',' or ']' after array element in JSON at "
                            "position 3 (line 1 column 4)"},
    {"JSON.parse('{\"a\":1,\\n}')",
     "SyntaxError: Expected double-quoted property name in JSON at position 8 (line 2 column 1)"},
    {"JSON.parse('{\"a\" 1}')",
     "SyntaxError: Expected ':' after property name in JSON at position 5 (line 1 column 6)"},
    {"JSON.parse('<!DOCTYPE html><html>')",
     "SyntaxError: Unexpected token '<', \"<!DOCTYPE \"... is not valid JSON"},
    {"JSON.parse('[1,]')", "SyntaxError: Unexpected token ']', \"[1,]\" is not valid JSON"},
    {"JSON.parse('[0, 1, 2, 3, x, 4, 5, 6, 7, 8]')",
     "SyntaxError: Unexpected token 'x', ...\" 1, 2, 3, x, 4, 5, 6\"... is not valid JSON"},
    {"JSON.parse(undefined)", "SyntaxError: \"undefined\" is not valid JSON"},
    {"JSON.parse({})", "SyntaxError: \"[object Object]\" is not valid JSON"},
    {"JSON.parse('01')", "SyntaxError: Unexpected number in JSON at position 1 (line 1 column 2)"},
    {"JSON.parse('1 1')",
     "SyntaxError: Unexpected non-whitespace character after JSON at position 2 (line 1 column 3)"},
    {"JSON.parse('\"a\\tb\"')", "SyntaxError: Bad control character in string literal in JSON at "
                                "position 2 (line 1 column 3)"},
    {"JSON.parse('\"a')",
     "SyntaxError: Unterminated string in JSON at position 2 (line 1 column 3)"},
    {"JSON.parse('\"\\\\q\"')",
     "SyntaxError: Bad escaped character in JSON at position 2 (line 1 column 3)"},
    {"JSON.parse('-')",
     "SyntaxError: No number after minus sign in JSON at position 1 (line 1 column 2)"},
    {"JSON.stringify(JSON.parse('[{\"a\":1,\"b\":2},{\"a\":3,\"b\":4},{\"a\":5},{\"b\":6,\"a\":7,"
     "\"c\":{\"a\":1}},{\"a\":8,\"b\":9,\"a\":10},{\"0\":1,\"a\":2}]'))",
     "[{\"a\":1,\"b\":2},{\"a\":3,\"b\":4},{\"a\":5},{\"b\":6,\"a\":7,\"c\":{\"a\":1}},{\"a\":10,"
     "\"b\":9},{\"0\":1,\"a\":2}]"},
    {"var o = JSON.parse('{\"__proto__\": 1, \"\\\\u0061\": 2, \"a\": 3}'); Object.keys(o) + o.a + "
     "(Object.getPrototypeOf(o) === Object.prototype)",
     "__proto__,a3true"},
    {"JSON.parse('[0.1, 1.5e3, -0, 123456789012345678, 1e400, 5e-324, 0.30000000000000004]').map(x "
     "=> Object.is(x, -0) ? '-0' : x).join()",
     "0.1,1500,-0,123456789012345680,Infinity,5e-324,0.30000000000000004"},
    {"JSON.parse('[1.0,{\"a\":2}]', (k, v, c) => k + c.source).toString()", "undefined"},
    {"JSON.stringify({a: [1, , undefined, () => 1], b: undefined, c: new Date(NaN), d: "
     "'\\u2028\\ud800\"\\n\\x01', e: Object(1n) instanceof BigInt})",
     "{\"a\":[1,null,null,null],\"c\":null,\"d\":\"\xE2\x80\xA8\\ud800\\\"\\n\\u0001\",\"e\":"
     "true}"},
    {"JSON.stringify({a: [], b: {}, c: [1, {d: 2}]}, null, 2)",
     "{\n  \"a\": [],\n  \"b\": {},\n  \"c\": [\n    1,\n    {\n      \"d\": 2\n    }\n  ]\n}"},
    {"JSON.stringify({b: 1, a: {b: 2, c: 3}}, ['a', 'b', 'b'])", "{\"a\":{\"b\":2},\"b\":1}"},
    {"JSON.stringify({x: JSON.rawJSON('1e1000'), y: 1}, (k, v) => k === 'y' ? undefined : v)",
     "{\"x\":1e1000}"},
    {"var o = {a: 1, get b() { delete this.c; return 2; }, c: 3}; JSON.stringify(o)",
     "{\"a\":1,\"b\":2}"},
    {"var o = {a: {toJSON() { o.z = 1; delete o.b; return 5; }}, b: 1, c: 2}; JSON.stringify(o)",
     "{\"a\":5,\"c\":2}"},
    {"var o = {}; o.x = {y: [o]}; JSON.stringify(o)",
     "TypeError: Converting circular structure to JSON\n    --> starting at object with "
     "constructor 'Object'\n    |     property 'x' -> object with constructor 'Object'\n    |     "
     "property 'y' -> object with constructor 'Array'\n    --- index 0 closes the circle"},
    {"var a = []; a[0] = a; JSON.stringify(a)",
     "TypeError: Converting circular structure to JSON\n    --> starting at object with "
     "constructor 'Array'\n    --- index 0 closes the circle"},
    {"JSON.stringify(1n)", "TypeError: Do not know how to serialize a BigInt"},
    {"RegExp('(')", "SyntaxError: Invalid regular expression: /(/: Unterminated group"},
    {"RegExp('a', 'gg')", "SyntaxError: Invalid flags supplied to RegExp constructor 'gg'"},
    {"'x'.matchAll(/x/)",
     "TypeError: String.prototype.matchAll called with a non-global RegExp argument"},
    {"'x'.replaceAll(/x/, '')", "TypeError: replaceAll must be called with a global RegExp"},
    {"RegExp.prototype.exec.call(1)",
     "TypeError: Method RegExp.prototype.exec called on incompatible receiver 1"},
    {"'2020-01-02'.replace(/(?<y>\\d+)-(?<m>\\d+)-(?<d>\\d+)/, \"$<d>/$<m>/$<y> $1 $& $` $' $$ $4 "
     "$<q>\")",
     "02/01/2020 2020 2020-01-02   $ $4 "},
    {"'aBc'.replace(/b/gi, (m, i, s) => m + i + s) + 'x'.replace(/(?<n>x)|y/, (...a) => a.length + "
     "a[4].n) + 'abc'.replace(/$/, '!')",
     "aB1aBcc5xabc!"},
    {"'a1b2c'.split(/(\\d)/).join() + '|' + 'abc'.split(/(?:)/).join() + '|' + "
     "''.split(/x/).length + ''.split(/(?:)/).length + '|' + 'a,b,c'.split(/,/, 2)",
     "a,1,b,2,c|a,b,c|10|a,b"},
    {"'\\u{1F600}a'.split(/(?:)/u).length + ',' + '\\u{1F600}a'.split(/(?:)/).length + ',' + "
     "'\\u{1F600}'.match(/(?:)/gu).length + ',' + '\\u{1F600}'.match(/(?:)/g).length",
     "2,3,2,3"},
    {"var r = /a/g; r.lastIndex = 5; [r.test('aaaaaa'), r.lastIndex, r.test('aaaaaa'), "
     "r.lastIndex].join()",
     "true,6,false,0"},
    {"var r = /a/y; [r.test('ba'), 'aab'.replace(r, 'x'), r.lastIndex, "
     "'aab'.split(r).length].join()",
     "false,xab,1,3"},
    {"/(\\d+)-(\\d+)/.exec('x 12-34 y'); [RegExp.$1, RegExp.$2, RegExp.lastMatch, RegExp['$`'], "
     "RegExp.rightContext, RegExp.lastParen, RegExp.input, RegExp.$3].join('|')",
     "12|34|12-34|x | y|34|x 12-34 y|"},
    {"'aXbXc'.replace(/X(.)/g, () => RegExp.$1)", "acc"},
    {"var m = /(?<a>x)(?<b>y)?/d.exec('_x'); JSON.stringify([m.index, m.groups, m.indices, "
     "m.indices.groups])",
     "[1,{\"a\":\"x\"},[[1,2],[1,2],null],{\"a\":[1,2]}]"},
    {"String(new RegExp('/[/]\\\\/\\n')) + new RegExp('') + /a/dgimsuy",
     "/\\/[/]\\/\\n//(?:)//a/dgimsuy"},
    {"RegExp.escape('1a.b-c \\u2028/')", "\\x31a\\.b\\x2dc\\x20\\u2028\\/"},
    {"var f = () => /a/g, r = f(), s = 'a'; r.compile('b'); [f().source, r.source, f().test(s), "
     "r.test('b')].join()",
     "a,b,true,true"},
    {"function f(x) { return /a/.test(x) + 'a' + 'g'; } f(1); f('a') + f('')", "trueagfalseag"},
    {"var r = /x/g, e = r.exec; RegExp.prototype.exec = function(s) { var m = e.call(this, s); if "
     "(m) m[0] = 'y'; return m; }; 'axb'.match(r) + 'axb'.replace(r, '[$&]')",
     "ya[y]b"},
    {"Object.defineProperty(RegExp.prototype, 'flags', {get() { return 'g'; }}); var n = 0, r = "
     "/x/; r.exec = () => n++ < 3 ? ['z'] : null; 'x'.match(r).join()",
     "z,z,z"},
    {"class R extends RegExp { exec(s) { this.n = (this.n || 0) + 1; return super.exec(s); } } var "
     "r = new R('b', 'g'); [...'abab'.matchAll(r)].length + ',' + 'abab'.replace(r, '') + r.n",
     "2,aa3"},
    {"var r = /(?:)/g, c = 0; for (var m of 'ab'.matchAll(r)) c++; c + ',' + r.lastIndex", "3,0"},
    {"var s = ''; for (var i = 0; i < 300; i++) s += new RegExp('^' + i % 150 + '$').test('' + i) "
     "? 1 : 0; s.lastIndexOf('1')",
     "149"},
    {"[(1e21).toLocaleString(), (1234.5678).toLocaleString(), (-0).toLocaleString(), "
     "(-1234567n).toLocaleString()].join(' ')",
     "1,000,000,000,000,000,000,000 1,234.568 -0 -1,234,567"},
    {"[(25).toString(36), (0.1).toFixed(20), (1.005).toFixed(2), (123.456).toPrecision(4), "
     "(0).toExponential(2), 1e21.toFixed(2)].join()",
     "p,0.10000000000000000555,1.00,123.5,0.00e+0,1e+21"},
    {"var bad = []; for (let i = -300; i <= 300; i++) { if (Math.cbrt(i ** 3) !== i) bad.push(i); "
     "if (i < 300 && Math.log2(2 ** i) !== i) bad.push('b' + i); if (i <= 22 && i > 0 && "
     "Math.log10(10 ** i) !== i) bad.push('d' + i) } [bad.length, Math.cbrt(-0), "
     "Math.cbrt(Infinity), Math.cbrt(5e-324) > 0, Math.cbrt(Number.MAX_VALUE) < 6e102].join()",
     "0,0,Infinity,true,true"},
    {"var z = 0, n = z / z; [n, -n, Math.sqrt(-1), new Uint32Array(new Float64Array([n, "
     "-n]).buffer)].join()",
     "NaN,NaN,NaN,0,2146959360,0,2146959360"},
    {"[1e300 | 0, -1e300 | 0, 4294967297.5 | 0, -2147483649 | 0, 1e21 >>> 0, "
     "new Uint8ClampedArray([1e10, -1, 254.5]), new Int8Array([1e10, 300, -129]), "
     "new Uint32Array([-1, 1e20, -1e20])].join()",
     "0,0,1,2147483647,3735027712,255,0,254,0,44,127,4294967295,1661992960,2632974336"},
    {"[Math.sumPrecise([1e308, 1e308, -1e308]), Math.sumPrecise([0.1, 0.2, 0.3]), "
     "Object.is(Math.sumPrecise([]), -0), Math.f16round(1.0005), Math.hypot(3, 4)].join()",
     "1e+308,0.6,true,1.0009765625,5"},
    {"var a = 3n ** 5000n, b = 7n ** 2100n; [a / b * b + a % b === a, BigInt(a.toString()) === a, "
     "BigInt('0x' + a.toString(16)) === a, (a * a) / a === a, -a / b === -(a / b)].join()",
     "true,true,true,true,true"},
    {"var a = (1n << 200000n) - 1n, b = (1n << 130000n) - 1n; [a * b === (1n << 330000n) - (1n << "
     "200000n) - (1n << 130000n) + 1n, (a * b) % a, BigInt(a.toString()) === a].join()",
     "true,0,true"},
    {"2n ** 100000000n", "RangeError: Maximum BigInt size exceeded"},
    {"BigInt('1x')", "SyntaxError: Cannot convert 1x to a BigInt"},
    {"BigInt(1.5)",
     "RangeError: The number 1.5 cannot be converted to a BigInt because it is not an integer"},
    {"['z', 'Z', 'a', '\\xe9', 'e', 'f', '10', '_', '\\xdf', 'st', 'ss'].sort((a, b) => "
     "a.localeCompare(b)).join('')",
     "_10ae\xC3\xA9"
     "fss\xC3\x9FstzZ"},
};

static const char* const deep[][2] = {
    {"var n = 200000, s = '['.repeat(n) + ']'.repeat(n), a = JSON.parse(s), d = 0; while (a) { a = "
     "a[0]; d++; } d",
     "200000"},
    {"var a = []; for (var i = 0; i < 1e5; i++) a = [a]; try { JSON.stringify(a) } catch (e) { "
     "e.name }",
     "RangeError"},
};

static JSRuntime* rt;
static JSContext* cx;

/**
 * Evaluate a script and return its value, or its exception, as text in the arena.
 * @param a (Arena*)
 * @param src (const char*)
 * @return (Str)
 */
static Str eval(Arena* a, const char* src) {
    JSValue v = js_eval(cx, str_c(src), S("t.js"), 1, 0);
    if (js_is_exception(v))
        v = js_take_exception(cx);
    return js_to_str(cx, v, a);
}

/**
 * Create the runtime and realm used by eval().
 * @return (void)
 */
static void open_realm(void) {
    rt = js_runtime_new();
    cx = js_context_new(rt);
}

/**
 * Free the runtime and realm.
 * @return (void)
 */
static void close_realm(void) {
    js_context_free(cx);
    js_runtime_free(rt);
}

static const char regexp_fuzz[] =
    "function rnd(n) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; }"
    "var atoms = ['a', 'b', '.', '(a)', '(b)?', '(?<n>a|)', '(?:ab)', '[^a]', '^', '$', '\\\\b', "
    "'', 'a*', 'b+?', '(?=a)', '(?<!b)', '\\\\1', '|', '\\u{1F600}', '\\\\udc00'];"
    "var units = ['a', 'b', 'c', ' ', '\\n', '\\ud83d', '\\ude00', '\\u{1F600}', '\\xe9'];"
    "function show(f) { try { return JSON.stringify(f(), (k, v) => Array.isArray(v) && 'index' in "
    "v ? {...v, i: v.index, g: v.groups} : v === undefined ? 'U' : v); } catch (e) { return "
    "String(e); } }"
    "var bad = '';"
    "for (var i = 0; i < 250 && !bad; i++) {"
    "  var p = '', s = '', f = ''; for (var k = rnd(5); k >= 0; k--) p += "
    "atoms[rnd(p.includes('<n>') ? 5 : atoms.length)]; for (k = rnd(9); k > 0; k--) s += "
    "units[rnd(units.length)];"
    "  for (var c of 'dgimsuy') if (rnd(3) == 0) f += c;"
    "  var t = ['$1', '-$&-', '$<n>', '$`$\\'', 'x'][rnd(5)], li = rnd(4), x, y;"
    "  try { x = new RegExp(p, f); } catch { continue; }"
    "  y = new RegExp(p, f); y.extra = 1;"
    "  var ops = [r => r.exec(s), r => r.test(s), r => s.match(r), r => s.replace(r, t), r => "
    "s.replace(r, (...a) => JSON.stringify(a)), r => s.split(r), r => s.split(r, 2), r => "
    "s.search(r),"
    "    r => r.global ? [...s.matchAll(r)] : 0];"
    "  for (var op of ops) { x.lastIndex = y.lastIndex = li; var old = op == ops[5] || op == "
    "ops[6] ? () => '' : () => RegExp.$1 + RegExp.lastMatch;"
    "    var a = show(() => op(x)) + x.lastIndex + old(), b = show(() => op(y)) + y.lastIndex + "
    "old();"
    "    if (a !== b) { bad = [x, JSON.stringify(s), op, li, a, b].join(' ; '); break; } }"
    "} bad";
static const char json_fuzz[] =
    "function rnd(n) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; }"
    "var bits = ['{', '}', '[', ']', ',', ':', '\"a\"', '\"b\"', '\"', '\\\\', '\\\\u00e9', '1', "
    "'-', '.5', 'e3', '0', 'true', 'null', ' ', '\\n', '\\u4e00', '\"0\"'];"
    "function gen(d) { switch (rnd(d > 3 ? 4 : 7)) { case 0: return String(rnd(1000) / 8); case 1: "
    "return '\"x\\\\n' + rnd(5) + '\"'; case 2: return ['true', 'false', 'null', "
    "'-1.5e-3'][rnd(4)]; case 3: return '\"\\u00e9\"';"
    "  case 4: var a = []; for (var i = rnd(4); i > 0; i--) a.push(gen(d + 1)); return '[' + "
    "a.join(rnd(2) ? ',' : ' , ') + ']';"
    "  default: var a = []; for (var i = rnd(5); i > 0; i--) a.push('\"' + 'abcde0'[rnd(6)] + "
    "'\":' + gen(d + 1)); return '{' + a + '}'; } }"
    "var bad = '';"
    "for (var i = 0; i < 1500 && !bad; i++) {"
    "  var s = gen(0); if (i & 1) for (var k = rnd(3); k >= 0; k--) { var at = rnd(s.length + 1); "
    "s = s.slice(0, at) + (rnd(3) ? bits[rnd(bits.length)] : '') + s.slice(at + rnd(3)); }"
    "  var v; try { v = JSON.parse(s); } catch (e) { if (!(e instanceof SyntaxError) || !(i & 1)) "
    "bad = s + ' ' + e; continue; }"
    "  var t = JSON.stringify(v), u; try { u = JSON.stringify((0, eval)('(' + s + ')')); } catch "
    "(e) { u = String(e); }"
    "  if (t !== u || JSON.stringify(JSON.parse(t)) !== t || "
    "JSON.stringify(JSON.parse(JSON.stringify(v, null, 1))) !== t || JSON.stringify(JSON.parse(s, "
    "(k, x) => x)) !== t) bad = s + ' ; ' + t + ' ; ' + u;"
    "} bad";

/**
 * Check each case in a new runtime.
 * @param t (const char* const (*)[2])
 * @param n (size_t)
 * @return (void)
 */
static void run(const char* const (*t)[2], size_t n) {
    for (size_t i = 0; i < n; i++) {
        Arena a = {0};
        open_realm();
        CHECK_STR(eval(&a, t[i][0]), str_c(t[i][1]));
        arena_free(&a);
        close_realm();
    }
}

/**
 * Test strings, regular expressions and JSON with cases and random input.
 * @return (int)
 */
int main(void) {
    run(deep, ARRAY_LEN(deep));
    for (int stress = 0; stress < 2; stress++) {
        setenv("JS_GC_STRESS", stress ? "31" : "0", 1);
        run(cases, ARRAY_LEN(cases));
        for (int seed = 1; seed <= (stress ? 4 : 24); seed++) {
            Arena a = {0};
            open_realm();
            CHECK_STR(eval(&a, arena_printf(&a, "var seed = %d; %s", seed * 7919, regexp_fuzz).p),
                      S(""));
            CHECK_STR(eval(&a, arena_printf(&a, "seed = %d; %s", seed * 104729, json_fuzz).p),
                      S(""));
            arena_free(&a);
            close_realm();
        }
    }
    TEST_DONE();
}
