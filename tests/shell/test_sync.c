#include "../../src/shell/sync.h"
#include "../test.h"
#include <openssl/sha.h>
#include <stdlib.h>

#define DEVICES 4

static u32 seed = 20261226;

/**
 * Return a number below n that looks random and is the same in every run.
 * @param n (int)
 * @return (int)
 */
static int any(int n) {
    seed = seed * 1664525u + 1013904223u;
    return (int)((seed >> 8) % (u32)n);
}

/**
 * Merge all that one device knows into another.
 * @param from (const SyncLog*)
 * @param to (SyncLog*)
 * @return (void)
 */
static void tell(const SyncLog* from, SyncLog* to) {
    Buf b = {0};
    sync_write(from, false, &b);
    CHECK(sync_read(to, buf_str(&b), false));
    buf_free(&b);
}

/**
 * Return the value of a record, or what it is instead.
 * @param l (const SyncLog*)
 * @param key (const char*)
 * @return (Str)
 */
static Str said(const SyncLog* l, const char* key) {
    const SyncRec* r = sync_find(l, key);
    return !r ? S("(none)") : r->dead ? S("(dead)") : buf_str(&r->val);
}

/**
 * Show all records, as a profile would.
 * @param l (SyncLog*)
 * @return (void)
 */
static void show(SyncLog* l) {
    for (size_t i = 0; i < l->recs.n; i++) {
        l->recs.p[i]->away = false;
        l->recs.p[i]->here = !l->recs.p[i]->dead;
    }
}

/**
 * Test changes made one after the other, and made apart.
 * @return (void)
 */
static void meets(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    sync_put(&a, "s:1", S("theme\t1"));
    sync_put(&a, "b:1", S("0\t0\t1\thttps://a.example/\tA"));
    tell(&a, &b);
    CHECK_STR(said(&b, "s:1"), S("theme\t1"));
    show(&b);
    sync_put(&b, "s:1", S("theme\t2"));
    tell(&a, &b);
    CHECK_STR(said(&b, "s:1"), S("theme\t2"));
    tell(&b, &a);
    CHECK_STR(said(&a, "s:1"), S("theme\t2"));
    show(&a);

    sync_kill(&a, sync_find(&a, "b:1"));
    sync_put(&b, "b:1", S("0\t0\t1\thttps://a.example/\tBetter name"));
    tell(&a, &b);
    tell(&b, &a);
    CHECK_STR(said(&a, "b:1"), S("0\t0\t1\thttps://a.example/\tBetter name"));
    CHECK_STR(said(&b, "b:1"), said(&a, "b:1"));
    show(&a);
    show(&b);

    sync_put(&a, "b:1", S("0\t0\t1\thttps://one.example/\tA"));
    sync_put(&b, "b:1", S("0\t0\t1\thttps://two.example/\tA"));
    tell(&a, &b);
    tell(&b, &a);
    CHECK(a.recs.n == 3 && b.recs.n == 3);
    bool one = false, two = false;
    for (size_t i = 0; i < a.recs.n; i++) {
        one |= str_find(buf_str(&a.recs.p[i]->val), S("one.example")) >= 0;
        two |= str_find(buf_str(&a.recs.p[i]->val), S("two.example")) >= 0;
        CHECK_STR(said(&b, a.recs.p[i]->key), buf_str(&a.recs.p[i]->val));
    }
    CHECK(one && two);
    sync_free(&a);
    sync_free(&b);
}

/**
 * Test that two passwords for one account both stay.
 * @return (void)
 */
static void logins(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    Buf hold = {0};
    Str f[8];
    sync_put(&a, "p:1", S("https://x.example\tme\tfirst\tmy note\t\t1\t1\t1"));
    tell(&a, &b);
    show(&b);
    sync_put(&a, "p:1", S("https://x.example\tme\tfrom a\tmy note\tfirst\t1\t5\t5"));
    sync_put(&b, "p:1", S("https://x.example\tme\tfrom b\tmy note\tfirst\t1\t9\t9"));
    tell(&a, &b);
    tell(&b, &a);
    CHECK_STR(said(&a, "p:1"), said(&b, "p:1"));
    CHECK(sync_fields(sync_find(&a, "p:1"), &hold, f, 8) == 8);
    CHECK_STR(f[2], S("from b"));
    CHECK_STR(f[4], S("first"));
    CHECK(str_find(f[3], S("my note")) >= 0 && str_find(f[3], S("from a")) >= 0);
    buf_free(&hold);
    show(&a);
    sync_kill(&a, sync_find(&a, "p:1"));
    CHECK(!sync_find(&a, "p:1")->val.n);
    sync_free(&a);
    sync_free(&b);
}

/**
 * Test that notes and highlights which were made apart all stay.
 * @return (void)
 */
static void kept_pages(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    Buf hold = {0};
    Str f[24];
    sync_put(&a, "n:1", S("https://x.example\t9\t0\t1\t"));
    tell(&a, &b);
    show(&b);
    sync_put(&a, "n:1", S("https://x.example\t9\t0\t1\ta note"));
    sync_put(&b, "n:1", S("https://x.example\t9\t7\t1\t\tfox\tred\truns\t\t5"));
    tell(&a, &b);
    tell(&b, &a);
    CHECK_STR(said(&a, "n:1"), said(&b, "n:1"));
    CHECK_STR(said(&a, "n:1"), S("https://x.example\t9\t7\t1\ta note\tfox\tred\truns\t\t5"));
    show(&a);
    show(&b);
    sync_put(&a, "n:1", S("https://x.example\t9\t7\t1\tone\tfox\tred\truns\tmine\t5"));
    sync_put(&b, "n:1",
             S("https://x.example\t9\t7\t1\ttwo\tfox\tred\truns\tyours\t5\tdog\ta\tsits\t\t6"));
    tell(&a, &b);
    tell(&b, &a);
    CHECK_STR(said(&a, "n:1"), said(&b, "n:1"));
    CHECK(sync_fields(sync_find(&a, "n:1"), &hold, f, ARRAY_LEN(f)) == 15);
    CHECK(str_find(f[4], S("one")) >= 0 && str_find(f[4], S("two")) >= 0);
    CHECK(str_find(f[8], S("mine")) >= 0 && str_find(f[8], S("yours")) >= 0);
    CHECK_STR(f[10], S("dog"));
    buf_free(&hold);
    sync_free(&a);
    sync_free(&b);
}

/**
 * Test that two versions that are too long together become one that others can read.
 * @return (void)
 */
static void long_pages(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    SyncLog* const both[] = {&a, &b};
    for (int d = 0; d < 2; d++) {
        Buf v = {0};
        buf_puts(&v, S("https://x.example\t9\t0\t1\t"));
        for (int i = 0; i < 90; i++) {
            buf_printf(&v, "\t%d-%d ", d, i);
            for (int k = 0; k < 8000; k++)
                buf_putc(&v, 'x');
            buf_puts(&v, S("\t\t\t\t5"));
        }
        CHECK(sync_put(both[d], "n:1", buf_str(&v)));
        buf_free(&v);
    }
    tell(&a, &b);
    tell(&b, &a);
    CHECK_STR(said(&a, "n:1"), said(&b, "n:1"));
    CHECK(said(&a, "n:1").n > SYNC_VALUE_MAX / 2);
    sync_free(&a);
    sync_free(&b);
}

/**
 * Test what is missing: never shown, lost before the start, or deleted.
 * @return (void)
 */
static void missing(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    sync_put(&a, "b:1", S("x"));
    sync_put(&a, "h:1", S("y"));
    tell(&a, &b);
    sync_find(&b, "b:1")->away = false;
    sync_kill(&b, sync_find(&b, "b:1"));
    CHECK_STR(said(&b, "b:1"), S("x"));
    show(&b);
    b.waking = true;
    sync_kill(&b, sync_find(&b, "b:1"));
    sync_kill(&b, sync_find(&b, "h:1"));
    CHECK_STR(said(&b, "b:1"), S("x"));
    CHECK(sync_find(&b, "b:1")->away);
    CHECK_STR(said(&b, "h:1"), S("(dead)"));
    b.waking = false;
    show(&b);
    sync_kill(&b, sync_find(&b, "b:1"));
    CHECK_STR(said(&b, "b:1"), S("(dead)"));
    sync_free(&a);
    sync_free(&b);
}

/**
 * Let devices change a few records and tell each other in any order: in the end all say the same.
 * @return (void)
 */
static void in_any_order(void) {
    static const char* const keys[] = {"s:1", "b:1", "b:2", "p:1", "h:1", "t:1", "n:1"};
    for (int round = 0; round < 300; round++) {
        SyncLog l[DEVICES] = {{.me = 11}, {.me = 12}, {.me = 13}, {.me = 14}};
        for (int i = 0; i < 40; i++) {
            SyncLog* x      = &l[any(DEVICES)];
            const char* key = keys[any(ARRAY_LEN(keys))];
            char v[120];
            snprintf(v, sizeof v, "0\t0\t%d\thttps://%d.example/\tpass%d\t\t\t%d", any(3), any(3),
                     any(5), any(9));
            if (any(3) == 0)
                tell(&l[any(DEVICES)], x);
            else if (any(4) == 0 && sync_find(x, key))
                sync_kill(x, sync_find(x, key));
            else
                sync_put(x, key, str_c(v));
            if (any(2))
                show(x);
        }
        for (int again = 0; again < 3; again++)
            for (int i = 0; i < DEVICES; i++)
                for (int k = 0; k < DEVICES; k++)
                    if (i != k)
                        tell(&l[i], &l[k]);
        bool same = true;
        for (int i = 1; i < DEVICES; i++) {
            same &= l[i].recs.n == l[0].recs.n;
            for (size_t k = 0; k < l[0].recs.n; k++)
                same &= str_eq(said(&l[i], l[0].recs.p[k]->key), said(&l[0], l[0].recs.p[k]->key));
        }
        CHECK(same);
        l[0].changed = false;
        tell(&l[1], &l[0]);
        CHECK(!l[0].changed);
        for (int i = 0; i < DEVICES; i++)
            sync_free(&l[i]);
    }
}

/**
 * Read damaged records.
 * @return (void)
 */
static void damaged_records(void) {
    SyncLog a = {.me = 1};
    Buf b     = {0};
    sync_put(&a, "b:1", S("0\t0\t1\thttps://a.example/\tA"));
    sync_put(&a, "s:22", S("theme\t1"));
    sync_put(&a, "p:3", S("https://x.example\tme\tfirst\tmy note\t\t1\t1\t1"));
    sync_write(&a, true, &b);
    for (size_t n = 0; n < b.n; n++) {
        SyncLog l = {.me = 2};
        CHECK(!sync_read(&l, str_n(b.p, n), false) && !l.recs.n);
        sync_free(&l);
    }
    const f64 end = now_ms() + 3000;
    for (int i = 0; i < 60000 && now_ms() < end; i++) {
        Buf bad    = {0};
        SyncLog l  = {.me = 2};
        SyncTree t = {0};
        buf_puts(&bad, buf_str(&b));
        for (int k = any(4); k >= 0; k--)
            bad.p[any((int)bad.n)] = (char)any(256);
        sync_put(&l, "b:1", S("0\t0\t1\thttps://b.example/\tB"));
        sync_read(&l, buf_str(&bad), any(2));
        sync_tree_list(&l, 'b', &t);
        sync_tree_free(&t);
        sync_free(&l);
        buf_free(&bad);
    }
    buf_free(&b);
    sync_free(&a);
}

/**
 * Note a list of pages and folders.
 * @param l (SyncLog*)
 * @param what (const char*) a letter for each: a capital one is a folder, a point ends it
 * @return (void)
 */
static void note(SyncLog* l, const char* what) {
    SyncNodes n = {0};
    int up      = -1;
    for (const char* p = what; *p; p++)
        if (*p == '.')
            up = n.p[up].up;
        else {
            const bool folder = *p < 'a';
            vec_push(&n, (SyncNode){.up = up, .folder = folder, .what = str_n(p, 1)});
            up = folder ? (int)n.n - 1 : up;
        }
    sync_tree_note(l, 'b', &n);
    vec_free(&n);
}

/**
 * Check the list that the records make, written as in note().
 * @param l (const SyncLog*)
 * @param want (const char*)
 * @return (void)
 */
static void lists(const SyncLog* l, const char* want) {
    SyncTree t = {0};
    Buf b      = {0};
    int in     = -1;
    sync_tree_list(l, 'b', &t);
    for (size_t i = 0; i <= t.all.n; i++) {
        const int up = i < t.all.n ? t.all.p[i].in : -1;
        for (; in != up && in >= 0; in = t.all.p[in].in)
            buf_putc(&b, '.');
        if (i == t.all.n)
            break;
        buf_puts(&b, t.all.p[i].what);
        in = t.all.p[i].folder ? (int)i : up;
    }
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    sync_tree_free(&t);
}

/**
 * Test lists that are changed on two devices.
 * @return (void)
 */
static void trees(void) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    note(&a, "abFcd.e");
    lists(&a, "abFcd.e");
    tell(&a, &b);
    show(&b);
    lists(&b, "abFcd.e");
    note(&a, "axbFcd.e");
    note(&b, "abFdc.e");
    tell(&a, &b);
    tell(&b, &a);
    show(&a);
    show(&b);
    lists(&a, "axbFdc.e");
    lists(&b, "axbFdc.e");
    note(&a, "axbe");
    note(&b, "axbFdcn.e");
    tell(&a, &b);
    tell(&b, &a);
    lists(&a, "axbFn.e");
    lists(&b, "axbFn.e");
    sync_free(&a);
    sync_free(&b);
}

/**
 * Test folders in folders, far deeper than any list goes: all are there, and it comes to an end.
 * @return (void)
 */
static void deep(void) {
    enum { MANY = 20000 };

    SyncLog l  = {.me = 1};
    SyncTree t = {0};
    for (int i = 1; i <= MANY; i++) {
        char key[32], up[24];
        Buf val = {0};
        snprintf(up, sizeof up, "%x", i - 1);
        sync_node_key(key, 'b', (u64)i);
        sync_value(&val, SYNC_NODE_FIELDS,
                   (Str[SYNC_NODE_FIELDS]){S("1"), str_c(up), S("1"), S("x")});
        sync_put(&l, key, buf_str(&val));
        buf_free(&val);
    }
    sync_tree_list(&l, 'b', &t);
    CHECK(t.all.n == MANY);
    sync_tree_free(&t);
    sync_free(&l);
}

/**
 * Test the files of the folder.
 * @return (void)
 */
static void files(void) {
    SyncKeys k = {.root = {1, 2, 3}}, other = {.root = {1, 2, 4}};
    SyncId me;
    SyncFile f = {0};
    Buf box = {0}, twin = {0};
    char name[SYNC_NAME + 1], wrong[SYNC_NAME + 1];
    CHECK(sync_keys_new(&k) && sync_id_of(&k, &me) && sync_keys_new(&other));
    CHECK(sync_file_seal(&k, 'm', 7, S("Desk"), S("the bookmarks"), &box));
    sync_file_name(&k, &me, 'm', name);
    sync_file_name(&k, &me, 'h', wrong);
    CHECK(strlen(name) == SYNC_NAME && strcmp(name, wrong));
    CHECK(sync_file_open(&k, name, buf_str(&box), &f));
    CHECK(f.part == 'm' && f.count == 7 && !memcmp(f.from.sign, me.sign, SYNC_KEY));
    CHECK_STR(f.name, S("Desk"));
    CHECK_STR(f.body, S("the bookmarks"));
    sync_file_free(&f);
    CHECK(!sync_file_open(&k, wrong, buf_str(&box), &f));
    sync_file_free(&f);
    CHECK(!sync_file_open(&other, name, buf_str(&box), &f));
    sync_file_free(&f);
    CHECK(sync_file_seal(&k, 'm', 7, S("D"), S("the bookmark"), &twin));
    CHECK(twin.n == box.n && memcmp(twin.p, box.p, box.n));
    CHECK(str_find(buf_str(&box), S("Desk")) < 0 && str_find(buf_str(&box), S("bookm")) < 0);
    for (size_t i = 0; i < box.n; i++) {
        box.p[i] ^= (char)(1 << any(8));
        CHECK(!sync_file_open(&k, name, buf_str(&box), &f));
        sync_file_free(&f);
        box.p[i] = 0;
        CHECK(!sync_file_open(&k, name, str_n(box.p, i), &f));
        sync_file_free(&f);
        buf_free(&box);
        CHECK(sync_file_seal(&k, 'm', 7, S("Desk"), S("the bookmarks"), &box));
        i += (size_t)any(9);
    }
    buf_free(&box);
    buf_free(&twin);
}

/**
 * Test the letters that remove a device.
 * @return (void)
 */
static void letters(void) {
    SyncKeys k[3] = {0};
    SyncId id[3];
    u8 root[SYNC_ROOT] = {9, 8, 7}, got[SYNC_ROOT];
    Buf b              = {0};
    for (int i = 0; i < 3; i++)
        CHECK(sync_keys_new(&k[i]) && sync_id_of(&k[i], &id[i]));
    sync_letter_write(root, &id[0], 1, &id[1], 1, &b);
    CHECK(sync_letter_read(&k[0], buf_str(&b), got) == LETTER_ROOT && !memcmp(root, got, 16));
    CHECK(sync_letter_read(&k[1], buf_str(&b), got) == LETTER_REMOVED);
    CHECK(sync_letter_read(&k[2], buf_str(&b), got) == LETTER_UNKNOWN);
    CHECK(sync_letter_removes(buf_str(&b), &id[1]) && !sync_letter_removes(buf_str(&b), &id[0]));
    for (int i = 0; i < 3000; i++) {
        const size_t at     = (size_t)any((int)b.n);
        const char was      = b.p[at];
        b.p[at]             = (char)any(256);
        const SyncLetter is = sync_letter_read(&k[0], str_n(b.p, b.n - (size_t)any(2)), got);
        CHECK(is != LETTER_ROOT || !memcmp(root, got, 16));
        b.p[at] = was;
    }
    buf_free(&b);
}

/**
 * Test the words: a published example of BIP 39, and what people make of them.
 * @return (void)
 */
static void words(void) {
    u8 root[SYNC_ROOT], got[SYNC_ROOT];
    Buf b = {0};
    memset(root, 0x7f, sizeof root);
    sync_words_of(root, &b);
    CHECK_STR(buf_str(&b), S("legal winner thank year wave sausage worth useful legal winner thank "
                             "yellow"));
    CHECK(sync_words_read(buf_str(&b), got) == 0 && !memcmp(root, got, sizeof got));
    CHECK(sync_words_read(S(" 1. LEGAL 2. winn\n3. than, year wave saus wort usef lega winn than "
                            "yell "),
                          got) == 0 &&
          !memcmp(root, got, sizeof got));
    CHECK(sync_words_read(S("legal winer thank"), got) == 2);
    CHECK(sync_words_read(S("legal winner thank"), got) == -1);
    CHECK(sync_words_read(S(""), got) == -1);
    CHECK(sync_words_read(S("winner legal thank year wave sausage worth useful legal winner thank "
                            "yellow"),
                          got) == -2);
    buf_free(&b);
}

/**
 * Test the picture code: its corners, and that it is the one a reader has been shown.
 * @return (void)
 */
static void picture(void) {
    static const u8 want[4] = {0x6e, 0xa1, 0xc1, 0x71};
    QrCode q;
    u8 sum[SHA256_DIGEST_LENGTH];
    char big[300];
    memset(big, 'a', sizeof big);
    CHECK(qr_make(S("legal winner thank year wave sausage worth useful legal winner thank yellow"),
                  &q));
    CHECK(q.n == 37);
    const int at[3][2] = {{0, 0}, {0, q.n - 7}, {q.n - 7, 0}};
    for (int i = 0; i < 3; i++)
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 7; x++) {
                const int r = MAX(abs(x - 3), abs(y - 3));
                CHECK(q.dark[at[i][0] + y][at[i][1] + x] == (r != 2));
            }
    Buf b = {0};
    for (int y = 0; y < q.n; y++)
        buf_put(&b, q.dark[y], (size_t)q.n);
    SHA256((const u8*)b.p, b.n, sum);
    CHECK(!memcmp(sum, want, sizeof want));
    buf_free(&b);
    CHECK(qr_make(str_n(big, 213), &q) && q.n == QR_MOST && !qr_make(str_n(big, 214), &q));
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    meets();
    logins();
    kept_pages();
    long_pages();
    missing();
    in_any_order();
    damaged_records();
    trees();
    deep();
    files();
    letters();
    words();
    picture();
    TEST_DONE();
}
