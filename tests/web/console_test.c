#include "web_test.h"

static Buf printed;

/**
 * Collect console messages, one per line.
 * @param p (Page*)
 * @param level (int)
 * @param text (Str)
 * @return (void)
 */
static void collect(Page* p, int level, Str text) {
    buf_puts(&printed, text);
    buf_putc(&printed, '\n');
}

/**
 * Run a script and check what it printed, of more than 500 bytes only the end.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void prints(const char* js, const char* want) {
    printed.n  = 0;
    Page* p    = wt_page("<body><p id=a class=b>x</p>");
    p->console = collect;
    wt_eval(p, js);
    Str got = buf_str(&printed), end = str_c(want);
    CHECK_STR(got.n > 500 ? str_sub(got, got.n - MIN(end.n, got.n), got.n) : got, end);
    wt_free(p);
}

/**
 * Test the text of console messages.
 * @return (int)
 */
int main(void) {
    prints("console.log('a', 1, -0, 5n, null, undefined, true, Symbol('s')); console.log(['a', "
           "\"it's\", -0, 5n]);",
           "a 1 -0 5n null undefined true Symbol(s)\n['a', \"it's\", -0, 5n]\n");
    prints("console.log([1, , 'x', [2, [3, [4, [5]]]]], [], {}, {a: 1, 'b-c': 'd', $e: {}, get f() "
           "{ return 1; }, set g(x) {}, get h() { return 1; }, set h(x) {}}); const o = {}; o.o = "
           "o; console.log(o);",
           "[1, <empty>, 'x', [2, [3, [Array]]]] [] {} {a: 1, 'b-c': 'd', $e: {}, f: [Getter], g: "
           "[Setter], h: [Getter/Setter]}\n{o: [Circular]}\n");
    prints("console.log(new Map([[1, {a: 2}], ['k', 'v']]), new Set([1, 'a']), new Map, new Set); "
           "class Foo { x = 1; } console.log(new Foo, class {}, function f() {}, () => {}, "
           "Object.create(null), Object.assign(Object.create(null), {a: 1}));",
           "Map(2) {1 => {a: 2}, 'k' => 'v'} Set(2) {1, 'a'} Map(0) {} Set(0) {}\nFoo {x: 1} "
           "[Function] [Function: f] [Function] [Object: null prototype] {} [Object: null "
           "prototype] {a: 1}\n");
    prints("console.log(/a+/g, new Date(0), new Date(NaN), document.querySelector('p'), document, "
           "new Uint8Array(1)); const e = new Error('no'); e.stack = ''; console.log(e); e.stack = "
           "'st'; console.log(e, Object.assign([1], {k: 2}), Object.assign(new Map([[1, 2]]), {k: "
           "3}));",
           "/a+/g 1970-01-01T00:00:00.000Z Invalid Date <p id=\"a\" class=\"b\">...</p> #document "
           "Uint8Array {'0': 0}\nError: no\nst [1, k: 2] Map(1) {1 => 2, k: 3}\n");
    prints("console.log(Array(103)); console.log('%s is %d and %o "
           "%c.%%', 'a', 4.5, [1], 'color: red', 'rest', {});",
           "... 3 more items]\na is 4 and [1] .% rest {}\n");
    prints("const m = {}; for (let i = 0; i < 103; i++) m['k' + i] = 0; console.log(m);",
           " k99: 0, ...}\n");
    prints("console.table([{a: 1, b: 'long value'}, {a: 22, c: null}, 7]);",
           "| (index) | a  | b            | c    | Values |\n"
           "| 0       | 1  | 'long value' |      |        |\n"
           "| 1       | 22 |              | null |        |\n"
           "| 2       |    |              |      | 7      |\n");
    prints("console.table({x: [1, 2], y: [3]}); console.table([{a: 1, b: 2}], ['b', 'z']); "
           "console.table(5); console.table([]);",
           "| (index) | 0 | 1 |\n| x       | 1 | 2 |\n| y       | 3 |   |\n"
           "| (index) | b | z |\n| 0       | 2 |   |\n5\n| (index) |\n");
    prints("const loud = new Map; Object.defineProperty(loud, 'size', {get() { "
           "console.log(loud); return 1; }}); console.log(loud);",
           "...\nMap(1) {}\nMap(1) {}\nMap(1) {}\n");
    buf_free(&printed);
    TEST_DONE();
}
