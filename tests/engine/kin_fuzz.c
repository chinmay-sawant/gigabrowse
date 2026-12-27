#include "../test.h"
#include "../../src/engine/far.h"

static u64 seed = 88172645463325252ull;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return n ? (u32)(seed >> 16) % n : 0;
}

/**
 * Check a page of a list that was read: each frame is there once, after the one around it.
 * @param k (const FarKin*)
 * @return (bool)
 */
static bool in_order(const FarKin* k) {
    for (u32 i = 0; i < k->n; i++) {
        bool up = !k->p[i].up;
        for (u32 j = 0; j < i; j++) {
            up |= k->p[j].serial == k->p[i].up;
            if (k->p[j].serial == k->p[i].serial)
                return false;
        }
        if (!up || !k->p[i].serial || !utf8_valid(k->p[i].name))
            return false;
    }
    return true;
}

/**
 * Write one of each thing.
 * @param all (Buf*) five
 * @return (void)
 */
static void write_all(Buf* all) {
    FarNode nodes[] = {
        {.serial = 5, .name = S("one"), .origin = S("http://a.b"), .features = S("")},
        {.serial = 9, .up = 5, .is = 3, .named = true, .name = S("two")},
        {.serial = 2, .child = 1, .origin = S("null")}};
    FarKin kin[]   = {{.number = 1, .n = 3, .origin = S("http://a.b"), .p = nodes},
                      {.number = 2, .in = {1, 2}, .allow = S("camera"), .src = S("http://c.d/")}};
    FarKins kins   = {.tab = 1, .w = 100, .h = 50, .n = 2, .p = kin};
    FarBox box     = {.w = 10, .h = 20, .zoom = 1, .shown = true, .seen = {1, 2, 3, 4}};
    FarHole hole   = {7, {1, 0, 0, 1, 5, 6}, {1, 2, 3, 4}, .5f, true};
    FarHoles holes = {1, &hole};
    FarPosted said = {{1, 2}, S("http://a.b"), S(""), S("bytes\0x")};
    far_pack_kins(&(Pack){.out = &all[0]}, &kins);
    far_pack_kin(&(Pack){.out = &all[1]}, &kin[0]);
    far_pack_box(&(Pack){.out = &all[2]}, &box);
    far_pack_holes(&(Pack){.out = &all[3]}, &holes);
    far_pack_posted(&(Pack){.out = &all[4]}, &said);
}

/**
 * Read bytes as one of these things.
 * @param kind (size_t)
 * @param bytes (Str)
 * @return (bool) false: they were refused
 */
static bool take(size_t kind, Str bytes) {
    Arena a       = {0};
    Pack p        = {.in = bytes, .mem = &a};
    FarKins kins  = {0};
    FarKin kin    = {0};
    FarBox box    = {0};
    FarHoles h    = {0};
    FarPosted say = {0};
    switch (kind) {
    case 0:
        far_pack_kins(&p, &kins);
        for (u32 i = 0; !p.bad && i < kins.n; i++)
            CHECK(in_order(&kins.p[i]));
        break;
    case 1:
        far_pack_kin(&p, &kin);
        CHECK(p.bad || in_order(&kin));
        break;
    case 2:
        far_pack_box(&p, &box);
        CHECK(p.bad || (box.w < 32768 && box.h < 32768 && isfinite(box.zoom)));
        break;
    case 3:
        far_pack_holes(&p, &h);
        for (u32 i = 0; !p.bad && i < h.n; i++)
            CHECK(isfinite(h.p[i].at.a) && isfinite(h.p[i].clip.w));
        break;
    default:
        far_pack_posted(&p, &say);
        CHECK(p.bad || utf8_valid(say.origin));
        break;
    }
    arena_free(&a);
    return !p.bad;
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    const char *from = getenv("SEED"), *time = getenv("SECONDS");
    Buf all[5] = {0};
    int good = 0, bad = 0;
    seed = from ? strtoull(from, NULL, 10) : seed;
    write_all(all);
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        CHECK(take(i, buf_str(&all[i])));
    for (const f64 end = now_ms() + (time ? atoi(time) : 2) * 1000; now_ms() < end;) {
        const size_t kind = rnd(ARRAY_LEN(all));
        Buf b             = {0};
        buf_puts(&b, buf_str(&all[kind]));
        for (u32 k = 1 + rnd(3); k--;)
            b.p[rnd((u32)b.n)] = (char)(rnd(2) ? rnd(8) : rnd(256));
        if (!rnd(4))
            b.n = rnd((u32)b.n);
        take(kind, buf_str(&b)) ? good++ : bad++;
        buf_free(&b);
    }
    printf("  %d read, %d refused\n", good, bad);
    CHECK(good > 100 && bad > 100);
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        buf_free(&all[i]);
    TEST_DONE();
}
