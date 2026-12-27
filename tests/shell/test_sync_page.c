#include "../../src/shell/pages_priv.h"
#include "../../src/shell/sync.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"

static ScratchPath shared;

/**
 * Stand in for plat_open_panel: the user takes the shared folder.
 * @param w (Win*)
 * @param multiple (bool)
 * @param dirs (bool)
 * @param accept (Str)
 * @param each (void (*)(void*, Str))
 * @param ud (void*)
 * @return (int)
 */
static int answer_panel(Win* w, bool multiple, bool dirs, Str accept, void (*each)(void*, Str),
                        void* ud) {
    CHECK(dirs && !multiple);
    each(ud, str_c(shared));
    return 1;
}

#define plat_open_panel answer_panel
#include "../../src/shell/pages_sync.c"
#undef plat_open_panel

static Page* page;

/**
 * Check the result of a script in the page.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Click a button of the page and let the browser run.
 * @param act (const char*) its data-do, with more of a selector behind it if needed
 * @return (void)
 */
static void press(const char* act) {
    char js[200];
    Buf b = {0};
    snprintf(js, sizeof js, "document.querySelector('[data-do=%s').click(),1", act);
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), S("1"));
    buf_free(&b);
    for (int i = 0; i < 60; i++) {
        app_pump(1);
        os_sleep(3);
    }
}

/**
 * Start a browser with a profile and show the page.
 * @param dir (const char*)
 * @return (void)
 */
static void start(const char* dir) {
    bool busy;
    CHECK(app_init(dir, false, &busy));
    secret_stand_in.owner = true;
    app_open_initial((const Str[]){S("about:blank")}, 1);
    win_command(app_front(), CMD_SYNC);
    page = win_tab(app_front())->page;
    page_run(page, 3000);
    eval("document.querySelector('h1').textContent", "Sync");
}

/**
 * Begin on the first device.
 * @param words (Buf*) gets what the page shows, with spaces between them
 * @return (void)
 */
static void first(Buf* words) {
    press("folder]");
    eval("document.querySelector('h2').textContent", "Your first device");
    press("drop]");
    CHECK(!sync_has_group(shared));
    press("folder]");
    press("start]");
    eval("[...document.querySelectorAll('h2')].map(e=>e.textContent).join()",
         "Devices,Add a device,Stop");
    eval("document.querySelectorAll('.words').length", "0");
    secret_stand_in.owner = false;
    press("words]");
    eval("document.querySelectorAll('.words').length", "0");
    eval("document.querySelector('.bad').textContent", "The words stay hidden.");
    secret_stand_in.owner = true;
    press("words]");
    eval("document.querySelectorAll('.words li').length", "12");
    eval("document.querySelector('.qr').src.startsWith('data:image/png')", "true");
    page_eval(page,
              S("[...document.querySelectorAll('.words li')].map(e=>e.lastChild.data).join("
                "' ')"),
              words);
    press("drop]");
    eval("document.querySelectorAll('.words').length", "0");
    press("name]");
    eval("document.querySelector('.called').value='The <b>desk',1", "1");
    press("named]");
    eval("document.querySelector('h2+.set .what').firstChild.data", "The <b>desk");
    press("history][data-on=\"1\"]");
    SyncStatus s;
    sync_status(&s);
    CHECK(s.history && !s.passwords && !strcmp(s.name, "The <b>desk"));
}

/**
 * Join on another one.
 * @param words (Str)
 * @return (void)
 */
static void second(Str words) {
    Buf js = {0};
    press("folder]");
    eval("document.querySelector('h2').textContent", "Join your other devices");
    press("join]");
    eval("document.querySelector('.bad').textContent", "These are not twelve words.");
    eval("document.querySelector('.typed').value='one zebra nowordatall',1", "1");
    press("join]");
    eval("document.querySelector('.bad').textContent",
         "Word 3 is not one of the words that are used.");
    eval("document.querySelector('.typed').value", "one zebra nowordatall");
    buf_printf(&js, "document.querySelector('.typed').value='" STR_FMT "',1", STR_ARG(words));
    buf_putc(&js, 0);
    eval(js.p, "1");
    press("join]");
    buf_free(&js);
    SyncStatus s;
    for (int i = 0; i < 100 && (sync_status(&s), s.n < 2); i++) {
        app_pump(1);
        os_sleep(10);
    }
    CHECK(s.state == SYNC_FINE && s.n == 2);
    app_pump(1);
    eval("document.querySelectorAll('[data-do=ask]').length", "1");
    press("ask]");
    eval("document.querySelectorAll('.grave').length", "1");
    press("drop]");
    eval("document.querySelectorAll('.grave').length", "0");
    press("leave]");
    press("end]");
    sync_status(&s);
    CHECK(s.state == SYNC_OFF);
    eval("document.querySelectorAll('[data-do=folder]').length", "1");
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    ScratchPath one, two;
    Buf words = {0};
    alarm(120);
    sync_every_ms = 50;
    sync_wait_ms = sync_history_ms = 0;
    CHECK(scratch_new(one, "cbspa") && scratch_new(two, "cbspb") && scratch_new(shared, "cbspf"));
    setenv("HOME", one, 1);
    start(one);
    first(&words);
    CHECK(app_ask_quit());
    app_free();
    secret_free(&secret_stand_in.sync);
    start(two);
    second(buf_str(&words));
    app_free();
    buf_free(&words);
    CHECK(scratch_free(one) && scratch_free(two));
    scratch_free(shared);
    TEST_DONE();
}
