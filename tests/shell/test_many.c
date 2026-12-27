#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "rows.h"
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

#define SPACES 9
#define FOLDERS 1000
#define PINNED 5000
#define PAGES 5
#define DEEP 8
#define TURNS 5

#if __has_feature(address_sanitizer)
#define FRAME_MS 1000
#define START_MS 10000
#define TAB_BYTES 8192
#else
#ifdef __APPLE__
#define FRAME_MS 8.3
#define START_MS 40
#else
#define FRAME_MS 33
#define START_MS 160
#endif
#define TAB_BYTES 2048
#endif

static bool g_tell;
static Surface* g_screen;

/**
 * Tell how much memory is in use.
 * @return (size_t) 0 where the system does not tell
 */
static size_t heap_used(void) {
#ifdef __APPLE__
    return mstats().bytes_used;
#else
    return 0;
#endif
}

/**
 * Paint a layer of the window as the platform does.
 * @param w (Win*)
 * @param l (LayerId)
 * @return (void)
 */
static void paint(Win* w, LayerId l) {
    Rect r = chrome_layer_rect(w, l);
    if (rect_empty(r))
        return;
    Surface part = *g_screen;
    part.w       = MIN(part.w, (int)(r.w * 2));
    part.h       = MIN(part.h, (int)(r.h * 2));
    for (int y = 0; y < part.h; y++)
        memset(part.px + (size_t)y * (size_t)part.stride, 0, (size_t)part.w * 4);
    Canvas* c = canvas_new(&part);
    canvas_set_transform(c, (Mat){2, 0, 0, 2, -r.x * 2, -r.y * 2});
    chrome_paint(w, l, c);
    canvas_free(c);
}

/**
 * Run one frame with everything in it that is ours.
 * @param w (Win*)
 * @return (void)
 */
static void frame(Win* w) {
    app_pump(1);
    win_frame(w, now_ms());
    paint(w, L_CHROME);
    if (w->omni.open)
        paint(w, L_POPUP);
}

/**
 * Run the frames of an animation.
 * @param w (Win*)
 * @return (f64) ms of the slowest
 */
static f64 play(Win* w) {
    f64 worst = 0;
    for (int i = 0; i < 100 && (!i || w->last_anim > 0); i++) {
        f64 at = cpu_ms();
        frame(w);
        worst = MAX(worst, cpu_ms() - at);
        os_sleep(8);
    }
    return worst;
}

typedef f64 (*Deed)(Win* w, int turn);

/**
 * Open or close the first folder.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 toggle(Win* w, int turn) {
    (void)turn;
    f64 at = cpu_ms();
    folder_toggle(w, 0);
    frame(w);
    f64 first = cpu_ms() - at;
    return MAX(first, play(w));
}

/**
 * Close or open every folder of the space.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 toggle_all(Win* w, int turn) {
    f64 at = cpu_ms();
    win_command(w, turn % 2 ? CMD_FOLDERS_SHUT : CMD_FOLDERS_OPEN);
    frame(w);
    f64 first = cpu_ms() - at;
    return MAX(first, play(w));
}

/**
 * Scroll the list a little.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 scroll(Win* w, int turn) {
    f64 at = cpu_ms();
    win_fingers(w, 100, 300, 0, 23, (Mods){0}, turn ? WHEEL_MOVE : WHEEL_BEGIN);
    frame(w);
    return cpu_ms() - at;
}

/**
 * Go to the next space by keyboard.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 next_space(Win* w, int turn) {
    (void)turn;
    f64 at = cpu_ms();
    win_command(w, CMD_SPACE_NEXT);
    frame(w);
    return cpu_ms() - at;
}

/**
 * Swipe to the next space, or back.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 swipe(Win* w, int turn) {
    int was   = w->space;
    f64 worst = 0;
    for (int i = 0; i < 8; i++) {
        f64 at = cpu_ms();
        win_fingers(w, 100, 300, turn % 2 ? -19 : 19, 0, (Mods){0}, i ? WHEEL_MOVE : WHEEL_BEGIN);
        frame(w);
        worst = MAX(worst, cpu_ms() - at);
        os_sleep(8);
    }
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
    f64 rest = play(w);
    CHECK(w->space != was && !w->swipe.state);
    return MAX(worst, rest);
}

/**
 * Swipe twice, the second time while the lists still glide.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 swipe_twice(Win* w, int turn) {
    int to    = w->space + (turn % 2 ? -2 : 2);
    f64 worst = 0;
    bool late = false;
    for (int i = 0; i < 12; i++) {
        f64 at = cpu_ms(), begun = now_ms();
        win_fingers(w, 100, 300, turn % 2 ? -12 : 12, 0, (Mods){0},
                    i % 6 ? WHEEL_MOVE : WHEEL_BEGIN);
        frame(w);
        worst = MAX(worst, cpu_ms() - at);
        os_sleep(4);
        late |= now_ms() - begun > 20;
        if (i % 6 == 5)
            win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
    }
    f64 rest = play(w);
    CHECK(late || w->space == to);
    if (w->space != to)
        space_select(w, to);
    return MAX(worst, rest);
}

/**
 * Move the pointer over the rows, or drag the row of a folder or of a tab along.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 point(Win* w, int turn) {
    f64 worst = 0;
    int kind  = turn % 3;
    f32 y     = w->g.list.y + 40;
    for (size_t i = 0; i < w->folders.list.n && kind == 1; i++)
        if (w->folders.list.p[i]->space == w->space && w->folders.list.p[i]->y > y) {
            y = head(w->folders.list.p[i]);
            break;
        }
    for (size_t i = 0; i < w->tabs.n && kind == 2; i++)
        if (w->tabs.p[i]->tw > 0 && w->tabs.p[i]->ty > y) {
            y = mid(w->tabs.p[i]);
            break;
        }
    mouse(w, 'm', 100, y, 0);
    if (kind)
        mouse(w, 'd', 100, y, 1);
    for (int i = 1; i < 20; i++) {
        f64 at = cpu_ms();
        mouse(w, 'm', 100, y + (f32)i * 13, 0);
        frame(w);
        worst = MAX(worst, cpu_ms() - at);
        os_sleep(2);
    }
    CHECK(kind != 1 || folder_dragged(w));
    CHECK(kind != 2 || (w->drag.on && w->drag.moved));
    if (kind)
        mouse(w, 'u', 100, y + 19 * 13, 1);
    return MAX(worst, play(w));
}

/**
 * Delete a folder with all that is in it, or bring it back.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 delete_folder(Win* w, int turn) {
    f64 at = cpu_ms();
    if (turn % 2)
        toast_undo(w);
    else
        folder_delete(w, 0);
    frame(w);
    f64 first = cpu_ms() - at;
    return MAX(first, play(w));
}

/**
 * Type a letter into the command bar.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 letter(Win* w, int turn) {
    static const char text[] = "page about 3";
    f64 at                   = cpu_ms();
    win_insert_text(w, str_n(text + turn % 12, 1));
    frame(w);
    return cpu_ms() - at;
}

/**
 * Save the session, as after every change.
 * @param w (Win*)
 * @param turn (int)
 * @return (f64)
 */
static f64 save(Win* w, int turn) {
    (void)w;
    (void)turn;
    f64 at = cpu_ms();
    app_save_session();
    return cpu_ms() - at;
}

/**
 * Do something a few times and check that it is quick enough at least once for each kind of turn.
 * @param w (Win*)
 * @param what (const char*)
 * @param deed (Deed)
 * @param kinds (int) turns that are different, as open and close; every one has to be quick
 * @return (void)
 */
static void quick(Win* w, const char* what, Deed deed, int kinds) {
    f64 slowest = 0, once = 0;
    f64 best[12];
    for (int i = 0; i < kinds; i++)
        best[i] = INFINITY;
    for (int i = 0; i < kinds * TURNS; i++) {
        f64 ms          = deed(w, i);
        best[i % kinds] = MIN(best[i % kinds], ms);
        once            = MAX(once, ms);
    }
    for (int i = 0; i < kinds; i++)
        slowest = MAX(slowest, best[i]);
    if (g_tell)
        printf("%-24s %6.2f ms, at worst %6.2f\n", what, slowest, once);
    if (slowest >= FRAME_MS)
        fprintf(stderr, "%s: %.2f ms\n", what, slowest);
    CHECK(slowest < FRAME_MS);
}

/**
 * Write a session with folders in folders, five tabs in each, and some open pages.
 * @param dir (const char*) the profile
 * @return (void)
 */
static void write_session(const char* dir) {
    char path[200];
    snprintf(path, sizeof path, "%s/session", dir);
    FILE* f = fopen(path, "w");
    CHECK(f);
    if (!f)
        return;
    fprintf(f, "w\t0\t0\t1200\t800\t%d\nspace\t0\n", PINNED);
    for (int i = 0; i < FOLDERS; i++) {
        int space = i * SPACES / FOLDERS;
        fprintf(f, "folder\t%d\t0\t%d\tFolder number %d\n", space, i % 5 != 0, i);
        if (i % DEEP && space == (i - 1) * SPACES / FOLDERS)
            fprintf(f, "up\t%d\n", i);
    }
    for (int i = 0; i < PINNED; i++) {
        int in = i * FOLDERS / PINNED;
        fprintf(f, "t\thttps://site%d.example/%d\tA page about subject %d\n", i % 97, i, i);
        fprintf(f, "+\t1\t%d\t-1\t1\thttps://site%d.example/%d\nin\t%d\n", in * SPACES / FOLDERS,
                i % 97, i, in + 1);
    }
    for (int i = 0; i < SPACES * PAGES; i++)
        fprintf(f, "t\thttps://open%d.example/\tAn open page %d\n+\t0\t%d\t-1\t%d\t\n", i, i,
                i / PAGES, 1000 + i);
    fclose(f);
}

/**
 * Start with that session and check how long it takes and what it needs.
 * @param dir (char*) the profile
 * @return (Win*)
 */
static Win* start(char* dir) {
    bool busy;
    CHECK(app_init(dir, false, &busy));
    while (space_count() < SPACES)
        vec_push(&app.prof.set.spaces,
                 (Space){.name = str_dupz(S("Space")), .color = (u8)(space_count() % 8)});
    profile_save_settings(&app.prof);
    app_free();
    write_session(dir);
    CHECK(app_init(dir, false, &busy));
    size_t had = heap_used();
    f64 at     = cpu_ms();
    app_open_initial(NULL, 0);
    f64 took    = cpu_ms() - at;
    size_t need = (heap_used() - had) / (PINNED + SPACES * PAGES);
    if (g_tell)
        printf("%-24s %6.2f ms, %zu bytes a tab\n", "start", took, need);
    CHECK(took < START_MS && need < TAB_BYTES);
    Win* w = app.wins.p[0];
    CHECK(w->tabs.n == PINNED + SPACES * PAGES && w->folders.list.n == FOLDERS);
    win_resize(w, 1200, 800, 2);
    return w;
}

/**
 * Check every step in turn.
 * @param w (Win*)
 * @return (void)
 */
static void steps(Win* w) {
    app.reduce_motion = false;
    play(w);
    quick(w, "open or close a folder", toggle, 2);
    quick(w, "open or close them all", toggle_all, 2);
    win_command(w, CMD_FOLDERS_OPEN);
    play(w);
    quick(w, "scroll", scroll, 12);
    win_fingers(w, 100, 300, 0, 1e6f, (Mods){0}, WHEEL_BEGIN);
    f32 at = w->tabs.p[0]->vy;
    win_fingers(w, 100, 300, 0, 500, (Mods){0}, WHEEL_MOVE);
    CHECK(w->tabs.p[0]->vy == at);
    quick(w, "swipe to a space", swipe, 2);
    space_select(w, 0);
    quick(w, "swipe twice", swipe_twice, 2);
    quick(w, "go to a space", next_space, SPACES);
    CHECK(sound(w));
    space_select(w, 0);
    play(w);
    quick(w, "point at rows, drag them", point, 3);
    quick(w, "delete a folder, undo", delete_folder, 2);
    CHECK(sound(w));
    win_command(w, CMD_FOLDER_MOVE);
    play(w);
    quick(w, "a letter to find folders", letter, 12);
    win_edit(w, "cancelOperation");
    win_edit(w, "cancelOperation");
    win_command(w, CMD_NEW_TAB);
    play(w);
    quick(w, "a letter in the bar", letter, 12);
    win_edit(w, "cancelOperation");
    win_edit(w, "cancelOperation");
    quick(w, "save the session", save, 1);
}

/**
 * Entry point.
 * @param argc (int)
 * @param argv (char**) -v prints the times
 * @return (int)
 */
int main(int argc, char** argv) {
    g_tell = argc > 1 && !strcmp(argv[1], "-v");
    ScratchPath dir;
    if (!scratch_new(dir, "test_many"))
        return 1;
    g_screen = surface_new(2400, 1600);
    steps(start(dir));
    app_free();
    surface_free(g_screen);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
