#include "../../src/shell/ext_far.h"
#include "../test.h"

static u32 g_turn = 7;

/**
 * Return the next number of a row that is always the same.
 * @return (u32)
 */
static u32 roll(void) { return (g_turn = g_turn * 1103515245 + 12345) >> 8; }

/**
 * Write one message of each kind.
 * @param kind (int)
 * @param out (Buf*)
 * @return (void)
 */
static void put(int kind, Buf* out) {
    Pack p         = {.out = out};
    Str names[]    = {S("a.js"), S("b/c.js")};
    ExtScript s    = {.run_at = RUN_END, .main_world = true};
    s.js.p         = names;
    s.js.n         = 2;
    ExtTold told   = {.phase = 2, .page = 3, .doc = 4, .url = S("http://a/"), .counts = S("x")};
    ExtFileAsk ask = {.id = S("abc"), .path = S("p"), .css = true};
    ExtPlan plan   = {.id = S("abc"), .host = S("h"), .key = 9, .ctx = 5, .n = 1, .s = &s};
    ExtRun run     = {.id = S("abc"), .host = S("h"), .code = S("1 + 1"), .n = 1ull << 40};
    ExtPut sheet   = {.id = S("abc"), .css = S("p {}"), .what = 77, .on = true};
    ExtWire wire   = {.ctx = 2, .kind = WIRE_EVENT, .n = 8, .name = S("e"), .body = S("[1]")};
    ExtShared sh   = {.id = "abc", .m = {.version = 3, .text = S("{}")}};
    if (kind == 0)
        ext_pack_told(&p, &told);
    else if (kind == 1)
        ext_pack_file(&p, &ask);
    else if (kind == 2)
        ext_pack_plan(&p, &plan);
    else if (kind == 3)
        ext_pack_run(&p, &run);
    else if (kind == 4)
        ext_pack_put(&p, &sheet);
    else if (kind == 5)
        ext_pack_wire(&p, &wire);
    else {
        map_set(&sh.m.messages, S("greet"), "Hi");
        ext_pack_shared(&p, &sh);
        map_free(&sh.m.messages);
    }
}

/**
 * Read a message of a kind.
 * @param kind (int)
 * @param bytes (Str)
 * @param whole (bool) nothing was changed: check what comes out
 * @return (void)
 */
static void get(int kind, Str bytes, bool whole) {
    Arena a       = {0};
    Pack p        = {.in = bytes, .mem = &a};
    ExtTold told  = {0};
    ExtFileAsk f  = {0};
    ExtPlan plan  = {0};
    ExtRun run    = {0};
    ExtPut sheet  = {0};
    ExtWire wire  = {0};
    ExtShared* sh = xcalloc(1, sizeof *sh);
    atomic_init(&sh->refs, 1);
    if (kind == 0)
        ext_pack_told(&p, &told);
    else if (kind == 1)
        ext_pack_file(&p, &f);
    else if (kind == 2)
        ext_pack_plan(&p, &plan);
    else if (kind == 3)
        ext_pack_run(&p, &run);
    else if (kind == 4)
        ext_pack_put(&p, &sheet);
    else if (kind == 5)
        ext_pack_wire(&p, &wire);
    else {
        p.mem = &sh->m.a;
        ext_pack_shared(&p, sh);
    }
    if (whole) {
        CHECK(!p.bad);
        CHECK(!p.in.n);
        CHECK(kind != 0 || (told.page == 3 && str_eq(told.url, S("http://a/"))));
        CHECK(kind != 1 || (f.css && str_eq(f.path, S("p"))));
        CHECK(kind != 2 || (plan.n == 1 && plan.s[0].js.n == 2 && plan.s[0].main_world &&
                            str_eq(plan.s[0].js.p[1], S("b/c.js"))));
        CHECK(kind != 3 || (run.n == 1ull << 40 && str_eq(run.code, S("1 + 1"))));
        CHECK(kind != 4 || (sheet.what == 77 && sheet.on));
        CHECK(kind != 5 || (wire.kind == WIRE_EVENT && str_eq(wire.body, S("[1]"))));
        CHECK(kind != 6 || (sh->m.version == 3 && map_has(&sh->m.messages, S("greet"))));
    }
    CHECK(p.bad || plan.n < 3000);
    ext_plan_free(&plan);
    shared_unref(sh);
    arena_free(&a);
}

/**
 * Test the bytes.
 * @return (int)
 */
int main(void) {
    for (int kind = 0; kind < 7; kind++) {
        Buf b = {0};
        put(kind, &b);
        get(kind, buf_str(&b), true);
        for (int i = 0; i < 20000; i++) {
            Buf bad = {0};
            buf_puts(&bad, str_sub(buf_str(&b), 0, i % 3 ? b.n : roll() % (b.n + 1)));
            for (u32 k = roll() % 6; bad.n && k; k--)
                bad.p[roll() % bad.n] ^= (char)roll();
            get(kind, buf_str(&bad), false);
            buf_free(&bad);
        }
        buf_free(&b);
    }
    TEST_DONE();
}
