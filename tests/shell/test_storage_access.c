#include "../../src/shell/shell.h"
#include "../test.h"

static Tab front;
static char shown[512];
static int dialogs, reply;

/**
 * Return the tab in front, whatever the window.
 * @param w (Win*)
 * @return (Tab*)
 */
static Tab* front_tab(Win* w) {
    UNUSED(w);
    return &front;
}

/**
 * Keep the text of a dialog and give the reply of the test.
 * @param w (Win*)
 * @param kind (int)
 * @param heading (const char*)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @param suppress (bool*)
 * @return (int)
 */
static int ask(Win* w, int kind, const char* heading, Str msg, Str deflt, Buf* out,
               bool* suppress) {
    CHECK(w && kind == DIALOG_COOKIES && !deflt.n && !out && !suppress);
    snprintf(shown, sizeof shown, "%s|" STR_FMT, heading, STR_ARG(msg));
    dialogs++;
    return reply;
}

#define win_tab front_tab
#define plat_dialog ask
#include "../../src/shell/storage_access.c"

/**
 * Test the question about storage access.
 * @return (int)
 */
int main(void) {
    static Win w;
    Tab behind   = {.win = &w};
    Str embedded = S("https://www.comments.test/"), top = S("https://news.test:8443");
    CHECK(!tab_ask_storage_access(&front, embedded, top));
    front.win = &w;
    CHECK(!tab_ask_storage_access(&behind, embedded, top));
    front.muted_dialogs = true;
    CHECK(!tab_ask_storage_access(&front, embedded, top));
    CHECK(dialogs == 0);
    front.muted_dialogs = false;
    CHECK(!tab_ask_storage_access(&front, embedded, top));
    reply = 1;
    CHECK(tab_ask_storage_access(&front, embedded, top));
    CHECK(dialogs == 2);
    CHECK_STR(str_c(shown),
              S("Let comments.test use its cookies here?|comments.test is part of this page. With "
                "its cookies it can keep you signed in, and it learns that you visit news.test."));
    TEST_DONE();
}
