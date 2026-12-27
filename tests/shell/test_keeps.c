#include "../../src/shell/keep_index.h"
#include "../../src/shell/marks.h"
#include "../../src/shell/vault.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"
#include "os.h"
#include <stdio.h>

static ScratchPath g_dir;

/**
 * Return the path of a file in the profile; valid until the next call but one.
 * @param name (const char*)
 * @return (const char*)
 */
static const char* at(const char* name) {
    static char path[2][700];
    static int i;
    i ^= 1;
    snprintf(path[i], sizeof path[i], "%s/%s", g_dir, name);
    return path[i];
}

/**
 * Begin with an empty profile.
 * @return (void)
 */
static void fresh(void) {
    if (*g_dir)
        file_remove_all(g_dir);
    CHECK(scratch_new(g_dir, "keeps"));
}

/**
 * Write a file of the profile.
 * @param name (const char*)
 * @param text (Str)
 * @return (void)
 */
static void put(const char* name, Str text) { CHECK(file_write(at(name), text)); }

/**
 * Read a file of the profile.
 * @param name (const char*)
 * @param out (Buf*)
 * @return (Str)
 */
static Str get(const char* name, Buf* out) {
    out->n = 0;
    file_read(at(name), out);
    return buf_str(out);
}

#define OLD_FILE "https://a.example/\tA page\nhttps://b.example/x?y=1\tB\\tb\n"
#define NEW_FILE                                                                                   \
    "https://a.example/\tA page\n\tFolder\t0\t1\nhttps://c.example/\tC\t1\t0\t1f\n"                \
    "\tInner\t1\t0\nhttps://d.example/\t\xE6\x97\xA5\xE6\x9C\xAC\t2\t0\n"

/**
 * What older versions wrote is read, written again the same, and lies beside as it was.
 * @return (void)
 */
static void older_files(void) {
    static const char* const files[] = {OLD_FILE, NEW_FILE};
    for (size_t i = 0; i < ARRAY_LEN(files); i++) {
        Profile p;
        Buf b = {0};
        fresh();
        put("bookmarks", str_c(files[i]));
        CHECK(profile_open(&p, g_dir, NULL));
        CHECK((int)p.marks.n == (i ? 5 : 2));
        CHECK_STR(get("bookmarks", &b), str_c(files[i]));
        profile_save_marks(&p);
        CHECK_STR(get("bookmarks", &b), str_c(files[i]));
        profile_mark_add(&p, S("https://new.example/"), S("New"), -1);
        CHECK(str_starts(get("bookmarks", &b), str_c(files[i])));
        CHECK_STR(get("bookmarks.before-keeps", &b), str_c(files[i]));
        profile_mark_del(&p, 0);
        CHECK_STR(get("bookmarks.before-keeps", &b), str_c(files[i]));
        profile_close(&p);
        buf_free(&b);
    }
}

/**
 * Keep three pages with all that one can have.
 * @param k (Keeps*)
 * @return (void)
 */
static void keep_three(Keeps* k) {
    Keep* a = keeps_get(k, S("https://a.example/"));
    a->when = 1700000000000;
    a->kind = KEEP_ARTICLE;
    set_z(&a->note, S("a note\nof two\tlines \\ and \xE6\x97\xA5"));
    CHECK(keep_high_add(a, &(KeepHigh){"marked \n text", "before", "after", "why", 5}));
    CHECK(!keep_high_add(a, &(KeepHigh){"marked \n text", "before", "after", "", 6}));
    CHECK(keep_high_add(a, &(KeepHigh){"another", "", "", "", 7}));
    CHECK(keeps_put(k, a));
    Keep* b = keeps_get(k, S("https://b.example/x?y=1"));
    b->read = 1700000000001;
    CHECK(keeps_put(k, b));
    CHECK(
        keep_copy_write(k, a, &(KeepCopy){.title = S("A page"), .text = S("# Tea\n\nSome *tea*")}));
    keeps_view_put(k, 0, S("Unread"), S("is:unread tea"));
}

/**
 * Check that the page with everything is whole.
 * @param k (const Keeps*)
 * @return (bool)
 */
static bool whole(const Keeps* k) {
    const Keep* a = keeps_find(k, S("https://a.example/"));
    KeepCopy c;
    if (!a || !keep_copy_read(k, a, &c))
        return false;
    const bool ok = str_eq(c.text, S("# Tea\n\nSome *tea*")) && a->when == 1700000000000 &&
                    a->kind == KEEP_ARTICLE && a->highs.n == 2 &&
                    !strcmp(a->highs.p[0].text, "marked \n text") &&
                    !strcmp(a->highs.p[0].note, "why") &&
                    !strcmp(a->note, "a note\nof two\tlines \\ and \xE6\x97\xA5");
    keep_copy_free(&c);
    return ok;
}

/**
 * What was kept is there again after a new start.
 * @return (void)
 */
static void round_trip(void) {
    Keeps k;
    fresh();
    keeps_read(&k, g_dir);
    CHECK(!k.all.n && !os_exists(at("keeps")));
    keep_three(&k);
    CHECK(whole(&k));
    keeps_free(&k);
    keeps_read(&k, g_dir);
    CHECK(whole(&k) && k.all.n == 2 && !k.stale);
    CHECK(k.views.n == 1 && !strcmp(k.views.p[0].query, "is:unread tea"));
    CHECK(keeps_move(&k, S("https://a.example/"), S("https://a.example/new")));
    CHECK(!keeps_move(&k, S("https://a.example/new"), S("https://b.example/x?y=1")));
    CHECK(keeps_move(&k, S("https://a.example/new"), S("https://a.example/")));
    keeps_view_drop(&k, k.views.p[0].id);
    const u64 file = keeps_find(&k, S("https://a.example/"))->file;
    keeps_free(&k);
    keeps_read(&k, g_dir);
    CHECK(whole(&k) && !k.views.n);
    char* path = keep_copy_path(&k, file);
    CHECK(os_exists(path));
    keeps_drop(&k, S("https://a.example/"));
    CHECK(!os_exists(path) && k.all.n == 1);
    keeps_free(&k);
    keeps_read(&k, g_dir);
    CHECK(k.all.n == 1 && !keeps_find(&k, S("https://a.example/")));
    keeps_free(&k);
    free(path);
}

/**
 * A crash can stop a write after any byte. Whatever is there then, all that was written before is
 * read, and the next write makes the file good again.
 * @return (void)
 */
static void cut_anywhere(void) {
    Keeps k;
    Buf b = {0}, was = {0};
    fresh();
    keeps_read(&k, g_dir);
    keep_three(&k);
    keeps_free(&k);
    const size_t before = get("keeps/list", &was).n;
    keeps_read(&k, g_dir);
    Keep* c = keeps_get(&k, S("https://c.example/"));
    set_z(&c->note, S("the last"));
    keeps_put(&k, c);
    keeps_free(&k);
    get("keeps/list", &b);
    CHECK(b.n > before && !memcmp(b.p, was.p, before));
    for (size_t n = before; n <= b.n; n++) {
        put("keeps/list", str_sub(buf_str(&b), 0, n));
        keeps_read(&k, g_dir);
        const Keep* x = keeps_find(&k, S("https://c.example/"));
        CHECK(whole(&k) && k.views.n == 1 && (x != NULL) == (n == b.n));
        CHECK(!x || !strcmp(x->note, "the last"));
        keeps_get(&k, S("https://d.example/"))->when = 9;
        CHECK(keeps_put(&k, keeps_find(&k, S("https://d.example/"))));
        keeps_free(&k);
        keeps_read(&k, g_dir);
        CHECK(whole(&k) && !k.stale && keeps_find(&k, S("https://d.example/")));
        keeps_free(&k);
    }
    buf_free(&b);
    buf_free(&was);
}

/**
 * Bytes that a failing disk has changed cost the line that they are in, and nothing reads what is
 * not there. Lost lines about copies are made again out of the copies.
 * @return (void)
 */
static void damaged(void) {
    Keeps k;
    Buf b    = {0};
    u32 seed = 7;
    fresh();
    keeps_read(&k, g_dir);
    keep_three(&k);
    keeps_free(&k);
    get("keeps/list", &b);
    for (int round = 0; round < 300; round++) {
        Buf bad = {0};
        buf_puts(&bad, buf_str(&b));
        for (int n = 0; n <= round % 4; n++) {
            seed                       = seed * 1103515245 + 12345;
            bad.p[(seed >> 8) % bad.n] = (char)(seed >> 3);
        }
        put("keeps/list", buf_str(&bad));
        keeps_read(&k, g_dir);
        CHECK(k.all.n <= 3);
        keeps_free(&k);
        buf_free(&bad);
    }
    put("keeps/list", S("nonsense"));
    keeps_read(&k, g_dir);
    CHECK(!k.all.n && k.lost);
    keep_copies_found(&k);
    const Keep* a = keeps_find(&k, S("https://a.example/"));
    KeepCopy c;
    CHECK(k.all.n == 1 && a && keep_copy_read(&k, a, &c) && str_eq(c.title, S("A page")));
    keep_copy_free(&c);
    char* path = keep_copy_path(&k, a->file);
    Buf copy   = {0};
    CHECK(file_read(path, &copy));
    for (size_t i = 0; i < copy.n; i++) {
        copy.p[i] ^= 0x20;
        CHECK(file_write(path, buf_str(&copy)) && !keep_copy_read(&k, a, &c));
        copy.p[i] ^= 0x20;
        CHECK(file_write(path, str_sub(buf_str(&copy), 0, i)) && !keep_copy_read(&k, a, &c));
    }
    buf_free(&copy);
    free(path);
    keeps_free(&k);
    buf_free(&b);
}

/**
 * Lines of a version to come are kept as they are.
 * @return (void)
 */
static void later_version(void) {
    Keeps k;
    Buf b = {0}, line = {0};
    fresh();
    keeps_read(&k, g_dir);
    keep_three(&k);
    keeps_free(&k);
    get("keeps/list", &b);
    const Str rec = S("zebra\tnew \\t thing\t1");
    buf_printf(&line, "%08x\t" STR_FMT "\n", (unsigned)(u32)stable_hash(rec), STR_ARG(rec));
    buf_puts(&b, buf_str(&line));
    put("keeps/list", buf_str(&b));
    keeps_read(&k, g_dir);
    CHECK(whole(&k) && k.strange.n == 1 && !k.stale && keeps_write(&k));
    keeps_free(&k);
    CHECK(str_find(get("keeps/list", &b), buf_str(&line)) >= 0);
    buf_free(&b);
    buf_free(&line);
}

/**
 * The version before this one changes the bookmarks: it adds, removes and gives another address.
 * What is kept with a bookmark that is gone waits a while, and is there when it comes back.
 * @return (void)
 */
static void older_version_between(void) {
    Profile p;
    Keeps k;
    fresh();
    put("bookmarks", S(OLD_FILE));
    CHECK(profile_open(&p, g_dir, NULL));
    keeps_read(&k, g_dir);
    keep_three(&k);
    keeps_tidy(&k, &p);
    CHECK(whole(&k) && !keeps_find(&k, S("https://a.example/"))->gone);
    keeps_free(&k);
    profile_close(&p);

    put("bookmarks", S("https://b.example/x?y=1\tB\nhttps://z.example/\tZ\n"));
    CHECK(profile_open(&p, g_dir, NULL) && p.marks.n == 2);
    keeps_read(&k, g_dir);
    keeps_tidy(&k, &p);
    CHECK(whole(&k) && keeps_find(&k, S("https://a.example/"))->gone > 0);
    keeps_free(&k);
    profile_mark_add(&p, S("https://a.example/"), S("A page"), -1);
    keeps_read(&k, g_dir);
    keeps_tidy(&k, &p);
    CHECK(whole(&k) && !keeps_find(&k, S("https://a.example/"))->gone);
    profile_mark_del(&p, 2);
    keeps_tidy(&k, &p);
    time_shift(29 * 864e5, 0);
    keeps_tidy(&k, &p);
    CHECK(whole(&k));
    time_shift(31 * 864e5, 0);
    keeps_tidy(&k, &p);
    CHECK(!keeps_find(&k, S("https://a.example/")) && k.all.n == 1);
    CHECK(!os_exists(at("bookmarks.before-keeps")));
    time_shift(0, 0);
    keeps_free(&k);
    profile_close(&p);
}

/**
 * A second browser with the same profile does not get in, and changes nothing.
 * @return (void)
 */
static void two_starts(void) {
    Profile p, second;
    Buf b = {0};
    bool busy;
    fresh();
    put("bookmarks", S(NEW_FILE));
    CHECK(profile_open(&p, g_dir, NULL));
    CHECK(!profile_open(&second, g_dir, &busy) && busy);
    CHECK_STR(get("bookmarks", &b), S(NEW_FILE));
    CHECK(!os_exists(at("keeps")));
    profile_close(&p);
    CHECK(profile_open(&second, g_dir, &busy) && second.marks.n == 5);
    profile_close(&second);
    buf_free(&b);
}

/**
 * Text in scripts without spaces, accents, parts of words: all are found, and what is not there is
 * not.
 * @return (void)
 */
static void words(void) {
    static const struct {
        const char *title, *text;
    } pages[] = {
        {"Caf\xC3\xA9 culture", "Espresso and Milchkaffee, brewed slowly. foo_bar don't"},
        {"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",
         "\xE6\x9D\xB1\xE4\xBA\xAC\xE3\x82\xBF\xE3\x83\xAF\xE3\x83\xBC\xE3\x81\xAF"
         "\xE9\xAB\x98\xE3\x81\x84"},
        {"Thai", "\xE0\xB8\xAA\xE0\xB8\xA7\xE0\xB8\xB1\xE0\xB8\xAA\xE0\xB8\x94\xE0\xB8\xB5"
                 "\xE0\xB8\x84\xE0\xB8\xA3\xE0\xB8\xB1\xE0\xB8\x9A"},
        {"\xD0\x9C\xD0\xBE\xD1\x81\xD0\xBA\xD0\xB2\xD0\xB0", "Espresso twice: espresso"},
    };

    static const struct {
        const char *typed, *found;
    } tests[] = {
        {"espresso", "03"},
        {"cafe", "0"},
        {"CAF\xC3\x89", "0"},
        {"milch esp", "0"},
        {"kaffee", ""},
        {"slowly twice", ""},
        {"don't foo_bar", "0"},
        {"\xE6\x9D\xB1\xE4\xBA\xAC", "1"},
        {"\xE4\xBA\xAC\xE3\x82\xBF\xE3\x83\xAF", "1"},
        {"\xE9\xAB\x98", "1"},
        {"\xE4\xBA\xAC\xE6\x9D\xB1", ""},
        {"\xE0\xB8\xAA\xE0\xB8\xA7\xE0\xB8\xB1\xE0\xB8\xAA", "2"},
        {"\xD0\xBC\xD0\xBE\xD1\x81\xD0\xBA", "3"},
        {"", ""},
        {"...", ""},
    };

    Keeps k;
    fresh();
    keeps_read(&k, g_dir);
    for (size_t i = 0; i < ARRAY_LEN(pages); i++) {
        char url[60];
        snprintf(url, sizeof url, "https://%zu.example/", i);
        CHECK(keep_copy_write(
            &k, keeps_get(&k, str_c(url)),
            &(KeepCopy){.title = str_c(pages[i].title), .text = str_c(pages[i].text)}));
    }
    for (int round = 0; round < 3; round++) {
        for (size_t i = 0; i < ARRAY_LEN(tests); i++) {
            IndexHits hits = {0};
            char got[8]    = "";
            index_find(&k, str_c(tests[i].typed), &hits);
            for (char d = '0'; d < '4'; d++)
                for (size_t n = 0; n < hits.n; n++)
                    if (hits.p[n].keep->url[8] == d)
                        snprintf(got + strlen(got), sizeof got - strlen(got), "%c", d);
            CHECK_STR(str_c(got), str_c(tests[i].found));
            vec_free(&hits);
        }
        if (round == 1) {
            os_remove(at("keeps/tail"));
            keeps_free(&k);
            keeps_read(&k, g_dir);
            index_find(&k, S("espresso"), &(IndexHits){0});
            while (index_pump(&k, true))
                ;
            CHECK(os_exists(at("keeps/index")));
        } else {
            keeps_free(&k);
            keeps_read(&k, g_dir);
        }
    }
    keeps_free(&k);
}

/**
 * Many pages come, change and go: the index always says what a look into every copy would say,
 * also when its files are damaged.
 * @return (void)
 */
static void joining(void) {
    static const char* const some[] = {"apple", "apply", "banana", "cherry", "date", "elder",
                                       "fig",   "grape", "haw",    "ilama",  "jack", "kiwi"};

    enum { PAGES = 300 };

    static u32 has[PAGES];
    Keeps k;
    u32 seed = 3;
    fresh();
    keeps_read(&k, g_dir);
    for (int step = 0; step < 900; step++) {
        char url[60];
        seed        = seed * 1103515245 + 12345;
        const int i = (int)(seed >> 9) % PAGES;
        snprintf(url, sizeof url, "https://%d.example/", i);
        if (step > 400 && step % 5 == 0) {
            keeps_drop(&k, str_c(url));
            has[i] = 0;
        } else {
            Buf text = {0};
            has[i]   = 0;
            for (int w = 0; w < 5; w++) {
                seed           = seed * 1103515245 + 12345;
                const int pick = (int)(seed >> 11) % (int)ARRAY_LEN(some);
                has[i] |= 1u << pick;
                buf_printf(&text, "%s w%dx ", some[pick], i);
            }
            Keep* x = keeps_get(&k, str_c(url));
            CHECK(keep_copy_write(&k, x, &(KeepCopy){.title = S("t"), .text = buf_str(&text)}));
            buf_free(&text);
        }
        index_pump(&k, step % 7 == 0);
        if (step == 500 || step == 700) {
            Buf b = {0};
            while (index_pump(&k, true))
                ;
            keeps_free(&k);
            get("keeps/index", &b);
            CHECK(b.n > 100);
            if (step == 500)
                put("keeps/index", str_sub(buf_str(&b), 0, b.n / 2));
            else {
                b.p[60] ^= 1;
                put("keeps/index", buf_str(&b));
            }
            buf_free(&b);
            keeps_read(&k, g_dir);
            index_find(&k, S("x"), &(IndexHits){0});
            while (index_pump(&k, true))
                ;
        }
        if (step % 50)
            continue;
        for (size_t w = 0; w < ARRAY_LEN(some); w++) {
            IndexHits hits = {0};
            size_t want    = 0;
            index_find(&k, str_c(some[w]), &hits);
            for (int n = 0; n < PAGES; n++)
                want += has[n] >> w & 1;
            CHECK((int)hits.n == ((int)want));
            vec_free(&hits);
        }
    }
    char url[60] = "";
    for (int i = 0; i < PAGES && !*url; i++)
        if (has[i])
            snprintf(url, sizeof url, "https://%d.example/", i);
    while (index_pump(&k, true))
        ;
    Buf b = {0}, word = {0};
    buf_printf(&word, "w%dx", atoi(url + 8));
    keeps_drop(&k, str_c(url));
    keeps_free(&k);
    CHECK(str_find(get("keeps/index", &b), buf_str(&word)) < 0);
    CHECK(str_find(get("keeps/tail", &b), buf_str(&word)) < 0);
    buf_free(&b);
    buf_free(&word);
}

/**
 * Damaged indexes are read by a search that ends and stays inside them.
 * @return (void)
 */
static void hostile_index(void) {
    Keeps k;
    Buf b    = {0};
    u32 seed = 11;
    fresh();
    keeps_read(&k, g_dir);
    for (int i = 0; i < 70; i++) {
        char url[60], text[200];
        snprintf(url, sizeof url, "https://%d.example/", i);
        snprintf(text, sizeof text, "alpha%d beta%d gamma common words of page %d", i, i * 7, i);
        keep_copy_write(&k, keeps_get(&k, str_c(url)), &(KeepCopy){.text = str_c(text)});
    }
    while (index_pump(&k, true))
        ;
    keeps_free(&k);
    get("keeps/index", &b);
    for (int round = 0; round < 400; round++) {
        seed           = seed * 1103515245 + 12345;
        const size_t i = 60 + (seed >> 6) % (b.n - 60);
        const char was = b.p[i];
        b.p[i]         = (char)(seed >> 3);
        put("keeps/index", buf_str(&b));
        b.p[i] = was;
        keeps_read(&k, g_dir);
        IndexHits hits = {0};
        index_find(&k, S("a"), &hits);
        index_find(&k, S("common w"), &hits);
        CHECK(hits.n <= 140);
        vec_free(&hits);
        keeps_free(&k);
    }
    buf_free(&b);
}

/**
 * Fill a profile with many pages and say what they cost.
 * @param dir (const char*)
 * @param n (int)
 * @return (void)
 */
static void large(const char* dir, int n) {
    static const char* const some[] = {"the",    "water", "harbor", "of",      "stone", "green",
                                       "letter", "and",   "window", "evening", "to",    "bridge",
                                       "a",      "quiet", "paper",  "number",  "in",    "garden"};
    Profile p;
    Keeps k;
    u32 seed = 1;
    CHECK(profile_open(&p, dir, NULL));
    keeps_read(&k, dir);
    f64 at = now_ms();
    for (int i = 0; i < n; i++) {
        Buf text = {0};
        char url[80], title[80];
        snprintf(url, sizeof url, "https://site%d.example/article/%d", i % 700, i);
        snprintf(title, sizeof title, "Article %d about stone %d", i, i % 97);
        for (int w = 0; w < 900; w++) {
            seed        = seed * 1103515245 + 12345;
            const u32 r = seed >> 8;
            if (r % 3)
                buf_printf(&text, "%s ", some[r / 3 % ARRAY_LEN(some)]);
            else
                buf_printf(&text, "w%xq ", r / 3 % (r % 7 ? 3000 : 60000));
        }
        Bookmark m = {str_dupz(str_c(url)), str_dupz(str_c(title)), 0, false, 0};
        vec_push(&p.marks, m);
        Keep* x = keeps_get(&k, str_c(url));
        x->when = 1.7e12 + i;
        CHECK(keep_copy_write(&k, x, &(KeepCopy){.title = str_c(title), .text = buf_str(&text)}));
        buf_free(&text);
        index_pump(&k, false);
    }
    while (index_pump(&k, true))
        ;
    profile_save_marks(&p);
    size_t copies;
    const u64 room = keep_copies_size(&k, &copies);
    printf("%d pages written in %.1f s, copies %.1f MB\n", n, (now_ms() - at) / 1000, room / 1e6);
    keeps_free(&k);
    at = now_ms();
    keeps_read(&k, dir);
    printf("list read in %.1f ms\n", now_ms() - at);
    static const char* const typed[] = {"harbor", "w2ffq", "quiet garden bridge", "w", "stone 42"};
    for (int round = 0; round < 2; round++)
        for (size_t i = 0; i < ARRAY_LEN(typed); i++) {
            IndexHits hits = {0};
            at             = now_ms();
            index_find(&k, str_c(typed[i]), &hits);
            printf("%s \"%s\": %.2f ms, %zu pages\n", round ? "again" : "first", typed[i],
                   now_ms() - at, hits.n);
            vec_free(&hits);
        }
    keeps_free(&k);
    profile_close(&p);
}

/**
 * Run all, or fill a folder with so many pages.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc == 3) {
        large(argv[1], atoi(argv[2]));
        TEST_DONE();
    }
    alarm(240);
    log_level = LOG_ERROR;
    older_files();
    round_trip();
    cut_anywhere();
    damaged();
    later_version();
    older_version_between();
    two_starts();
    words();
    joining();
    hostile_index();
    file_remove_all(g_dir);
    TEST_DONE();
}
