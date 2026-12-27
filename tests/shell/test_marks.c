#include "../../src/shell/import.h"
#include "../../src/shell/marks.h"
#include "../test.h"
#include "../scratch.h"
#include <stdio.h>
#include <unistd.h>

/**
 * Write the list as "a [b c] d", with folders by their name before the bracket.
 * @param p (const Profile*)
 * @param out (Buf*)
 * @return (void)
 */
static void write_list(const Profile* p, Buf* out) {
    int level = 0;
    for (size_t i = 0; i < p->marks.n; i++) {
        const Bookmark* m = &p->marks.p[i];
        for (; level > m->level; level--)
            buf_putc(out, ']');
        if (out->n && out->p[out->n - 1] != '[')
            buf_putc(out, ' ');
        buf_puts(out, str_c(m->title));
        if (mark_is_folder(m)) {
            buf_putc(out, '[');
            level++;
        }
    }
    while (level-- > 0)
        buf_putc(out, ']');
}

/**
 * Check what is in a profile.
 * @param p (const Profile*)
 * @param want (const char*) as write_list has it
 * @return (void)
 */
static void is(const Profile* p, const char* want) {
    Buf b = {0};
    write_list(p, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Add a bookmark as it is.
 * @param p (Profile*)
 * @param title (const char*)
 * @param level (int)
 * @param folder (bool)
 * @return (void)
 */
static void put(Profile* p, const char* title, int level, bool folder) {
    char url[80] = "";
    if (!folder)
        snprintf(url, sizeof url, "https://%s.example/", title);
    vec_push(&p->marks, (Bookmark){str_dupz(str_c(url)), str_dupz(str_c(title)), (u8)level, false});
}

/**
 * Fill a profile: a F[b G[c d] e] h.
 * @param p (Profile*)
 * @return (void)
 */
static void fill(Profile* p) {
    profile_open(p, NULL, NULL);
    put(p, "a", 0, false);
    put(p, "F", 0, true);
    put(p, "b", 1, false);
    put(p, "G", 1, true);
    put(p, "c", 2, false);
    put(p, "d", 2, false);
    put(p, "e", 1, false);
    put(p, "h", 0, false);
    is(p, "a F[b G[c d] e] h");
}

/**
 * Check moving, and what must not happen.
 * @return (void)
 */
static void moving(void) {
    Profile p;
    int now = -1, folders = 0;
    fill(&p);
    CHECK(marks_end(&p, 1) == 7 && marks_end(&p, 3) == 6 && marks_end(&p, 0) == 1);
    CHECK(marks_up(&p, 4) == 3 && marks_up(&p, 6) == 1 && marks_up(&p, 7) == -1);
    CHECK(marks_top(&p, 2) == 7 && marks_top(&p, 3) == -1);
    CHECK(marks_inside(&p, 1, &folders) == 4 && folders == 1);
    CHECK(marks_move(&p, 3, 0, 0, &now) && now == 0);
    is(&p, "G[c d] a F[b e] h");
    CHECK(marks_put(&p, 0, 4, &now));
    is(&p, "a F[b e G[c d]] h");
    CHECK(!marks_put(&p, 1, 4, &now));
    CHECK(!marks_put(&p, 1, 1, &now));
    is(&p, "a F[b e G[c d]] h");
    CHECK(marks_put(&p, 5, -1, &now));
    is(&p, "a F[b e G[d]] h c");
    CHECK(marks_step(&p, now, -1, &now));
    is(&p, "a F[b e G[d]] c h");
    CHECK(marks_step(&p, now, -1, &now));
    is(&p, "a c F[b e G[d]] h");
    CHECK(!marks_step(&p, 0, -1, &now));
    CHECK(marks_shift(&p, (int)p.marks.n - 1, 1, &now));
    is(&p, "a c F[b e G[d] h]");
    CHECK(marks_shift(&p, now, -1, &now));
    is(&p, "a c F[b e G[d]] h");
    MarkList gone = {0};
    marks_take(&p, 2, &gone);
    is(&p, "a c h");
    CHECK(gone.n == 5);
    marks_restore(&p, &gone, 2);
    is(&p, "a c F[b e G[d]] h");
    CHECK(!gone.n);
    CHECK(marks_folder_new(&p, S("N"), 0, 0) == 0);
    is(&p, "N[] a c F[b e G[d]] h");
    profile_close(&p);
}

/**
 * Check that no order of moves breaks the list, with a folder as deep as folders go.
 * @return (void)
 */
static void at_random(void) {
    Profile p;
    fill(&p);
    for (int i = 0; i < MARK_LEVELS + 5; i++)
        put(&p, "x", i, true);
    marks_repair(&p);
    const size_t n = p.marks.n;
    bool ok        = true;
    srand(3);
    for (int i = 0; i < 20000 && ok; i++) {
        const int k = (int)n, a = rand() % k, b = rand() % (k + 2) - 1, how = rand() % 4;
        int now = 0;
        if (how == 0)
            marks_move(&p, a, MAX(b, 0) % (k + 1), rand() % (MARK_LEVELS + 2), &now);
        else if (how == 1)
            marks_put(&p, a, b < k ? b : -1, &now);
        else if (how == 2)
            marks_step(&p, a, rand() % 2 ? 1 : -1, &now);
        else
            marks_shift(&p, a, rand() % 2 ? 1 : -1, &now);
        ok = p.marks.n == n;
        for (size_t j = 0; j < p.marks.n && ok; j++) {
            const Bookmark* m = &p.marks.p[j];
            const int most    = !j ? 0 : p.marks.p[j - 1].level + mark_is_folder(&p.marks.p[j - 1]);
            ok                = m->level <= most && m->level <= MARK_LEVELS;
        }
    }
    CHECK(ok);
    profile_close(&p);
}

/**
 * Check the file: as before for plain bookmarks, with levels for the others, and what is damaged.
 * @param dir (const char*)
 * @return (void)
 */
static void on_disk(const char* dir) {
    Profile p;
    bool busy;
    char path[200];
    Buf b = {0};
    snprintf(path, sizeof path, "%s/bookmarks", dir);
    CHECK(profile_open(&p, dir, &busy));
    put(&p, "a", 0, false);
    profile_save_marks(&p);
    CHECK(file_read(path, &b));
    CHECK_STR(buf_str(&b), S("https://a.example/\ta\n"));
    put(&p, "F", 0, true);
    put(&p, "b", 1, false);
    p.marks.p[1].shut = true;
    profile_save_marks(&p);
    profile_close(&p);
    CHECK(profile_open(&p, dir, &busy));
    is(&p, "a F[b]");
    CHECK(p.marks.n == 3 && p.marks.p[1].shut);
    profile_close(&p);
    static const char* const bad[][2] = {
        {"https://a.example/\ta\t9\t0\n\tF\t-3\t7\nhttps://b.example/\tb\t200\tx\n", "a F[b]"},
        {"\n\n\t\nhttps://a.example/\n\tF\t1\n", NULL},
        {"\xFF\xFE\t\t\t\t\t\t\n\t\t\t\t", NULL}};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        file_write(path, str_c(bad[i][0]));
        CHECK(profile_open(&p, dir, &busy));
        if (bad[i][1])
            is(&p, bad[i][1]);
        profile_close(&p);
    }
    buf_free(&b);
}

/**
 * Check that folders come back from the HTML file as they went, twice without doubles.
 * @return (void)
 */
static void there_and_back(void) {
    Profile p, q;
    Buf html = {0}, again = {0};
    fill(&p);
    free(p.marks.p[1].title);
    p.marks.p[1].title = str_dupz(S("F <&> \"x\""));
    marks_html(&p, &html);
    CHECK(str_find(buf_str(&html), S("<!DOCTYPE NETSCAPE-Bookmark-file-1>")) == 0);
    profile_open(&q, NULL, NULL);
    for (int round = 0; round < 2; round++) {
        Import im = {0};
        CHECK(import_html(&im, buf_str(&html)) && im.marks.n == 6 && im.dirs.n == 2);
        VEC(MarkNew) add = {0};
        for (size_t i = 0; i < im.marks.n; i++)
            if (!round)
                vec_push(&add,
                         (MarkNew){im.marks.p[i].url, im.marks.p[i].title, im.marks.p[i].folder});
        marks_merge(&q, im.dirs.p, im.dirs.n, add.p, add.n);
        vec_free(&add);
        import_free(&im);
    }
    is(&q, "a F <&> \"x\"[b G[c d] e] h");
    marks_html(&q, &again);
    CHECK_STR(buf_str(&again), buf_str(&html));
    char bar[] = "F <&> \"x\"", sub[] = "G", none[] = "None";
    const MarkDir dirs[] = {{bar, 0}, {sub, 1}, {none, 1}};
    marks_merge(&q, dirs, 3, &(MarkNew){"https://n.example/", "n", 2}, 1);
    is(&q, "a F <&> \"x\"[b G[c d n] e] h");
    buf_free(&html);
    buf_free(&again);
    profile_close(&p);
    profile_close(&q);
}

/**
 * Check that what was removed comes back whole when the folder it was in has gone meanwhile.
 * @return (void)
 */
static void back_without_folder(void) {
    Profile p;
    MarkList gone = {0}, rest = {0};
    fill(&p);
    put(&p, "i", 1, false);
    marks_repair(&p);
    CHECK(marks_folder_new(&p, S("H"), 4, 2) == 4);
    CHECK(marks_put(&p, 5, 4, NULL));
    is(&p, "a F[b G[H[c] d] e] h i");
    marks_take(&p, 3, &gone);
    marks_take(&p, 1, &rest);
    is(&p, "a h i");
    marks_restore(&p, &gone, 3);
    is(&p, "a h i G[H[c] d]");
    marks_restore(&p, &rest, 1);
    is(&p, "a F[b e] h i G[H[c] d]");
    CHECK(profile_mark_find(&p, S("")) == -1);
    CHECK(profile_mark_find(&p, S("https://b.example/")) == 2);
    profile_close(&p);
}

/**
 * Check that a hundred thousand folders of an import, and as many bookmarks in one, take no time
 * that grows with their square.
 * @return (void)
 */
static void many(void) {
    enum { MANY = 100000 };

    Profile p;
    profile_open(&p, NULL, NULL);
    MarkDir* dirs = xcalloc(MANY, sizeof *dirs);
    MarkNew* add  = xcalloc(MANY, sizeof *add);
    for (size_t i = 0; i < MANY; i++) {
        char name[24];
        snprintf(name, sizeof name, "f%zu", i % (MANY - 1));
        dirs[i] = (MarkDir){str_dupz(str_c(name)), 0};
        add[i]  = (MarkNew){"https://a.example/", "a", i + 1};
    }
    const f64 t0 = cpu_ms();
    marks_merge(&p, dirs, MANY, add, MANY);
    CHECK(p.marks.n == 2 * MANY - 1 && marks_inside(&p, 0, NULL) == 2);
    for (size_t i = 0; i < MANY; i++)
        add[i].dir = 0;
    marks_merge(&p, dirs, MANY, add, MANY);
    CHECK(marks_folder_new(&p, S("All"), 0, 0) == 0);
    for (size_t i = 1; i < p.marks.n; i++)
        p.marks.p[i].level++;
    int folders     = 0;
    MarkList gone   = {0};
    const size_t in = p.marks.n - 1;
    CHECK(marks_inside(&p, 0, &folders) == 2 * MANY && folders == MANY - 1);
    CHECK(marks_folder_new(&p, S("Z"), (int)p.marks.n, 0) == (int)in + 1);
    marks_take(&p, 0, &gone);
    CHECK(gone.n == in + 1);
    marks_restore(&p, &gone, 0);
    CHECK(p.marks.n == in + 2 && marks_end(&p, 0) == (int)in + 1);
    CHECK(cpu_ms() - t0 < 6000);
    for (size_t i = 0; i < MANY; i++)
        free(dirs[i].name);
    free(dirs);
    free(add);
    profile_close(&p);
}

/**
 * Check the rows of the menus.
 * @return (void)
 */
static void menus(void) {
    Profile p;
    MarkMenu m = {0};
    fill(&p);
    marks_menu(&p, 2, 7, &m);
    CHECK(m.items.n == 5 && m.levels.p[0] == 0 && m.levels.p[2] == 1 && m.levels.p[4] == 0);
    CHECK(m.items.p[0].id == 3);
    marks_menu_free(&m);
    profile_close(&p);
}

/**
 * Test the bookmarks in a folder of their own.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbmarksXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    app = (App){0};
    moving();
    at_random();
    on_disk(dir);
    there_and_back();
    back_without_folder();
    many();
    menus();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
