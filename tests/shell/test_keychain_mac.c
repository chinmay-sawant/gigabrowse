#include "objc.h"
#include "../../src/shell/vault.h"
#include "../test.h"
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

static char board_name[64];

/**
 * Return when a file was changed last, in nanoseconds; 0 when it is not there.
 * @param path (const char*)
 * @return (i64)
 */
static i64 changed(const char* path) {
    struct stat st;
    return stat(path, &st) ? 0 : (i64)st.st_mtimespec.tv_sec * 1000000000 + st.st_mtimespec.tv_nsec;
}

/**
 * Return the pasteboard of this run.
 * @return (id)
 */
static id test_board(void) {
    return MSG(id, CLS("NSPasteboard"), "pasteboardWithName:",
               MSG(id, CLS("NSString"), "stringWithUTF8String:", board_name));
}

/**
 * Check the text on the pasteboard of the test.
 * @param want (const char*) NULL: there is none
 * @return (void)
 */
static void on_board(const char* want) {
    id s = MSG(id, test_board(), "stringForType:", CFSTR("public.utf8-plain-text"));
    CHECK(!s == !want);
    if (s && want)
        CHECK_STR(str_c(MSG(const char*, s, "UTF8String")), str_c(want));
}

/**
 * A copied secret goes away by itself, but not what was copied after it. The clipboard of the user
 * has no part in this.
 * @return (void)
 */
static void clipboard(void) {
    void* pool = objc_autoreleasePoolPush();
    snprintf(board_name, sizeof board_name, "gigabrowse test of secrets %d", (int)getpid());
    id board = test_board();
    secret_board(board_name, .2);
    CHECK(secret_copy(S("s\xC3\xA9"
                        "cret")));
    on_board("s\xC3\xA9"
             "cret");
    CHECK(MSG(id, board, "stringForType:", CFSTR("org.nspasteboard.ConcealedType")) != NULL);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, .6, false);
    on_board(NULL);
    CHECK(secret_copy(S("one")) && secret_copy(S("two")));
    MSG(long, board, "clearContents");
    MSG(BOOL, board, "setString:forType:", CFSTR("the user's"), CFSTR("public.utf8-plain-text"));
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, .6, false);
    secret_uncopy();
    on_board("the user's");
    CHECK(secret_copy(S("three")));
    secret_uncopy();
    on_board(NULL);
    MSG(void, board, "releaseGlobally");
    objc_autoreleasePoolPop(pool);
}

/**
 * Run all tests.
 * @return (int) the exit status
 */
int main(void) {
    char dir[] = "/tmp/cbkeychainXXXXXX", path[80], list[PATH_MAX];
    if (!mkdtemp(dir))
        return 1;
    snprintf(path, sizeof path, "%s/test.keychain-db", dir);
    snprintf(list, sizeof list, "%s/Library/Preferences/com.apple.security.plist",
             getenv("HOME") ? getenv("HOME") : "");
    const i64 before = changed(list);
    setenv("HOME", dir, 1);
    CHECK(secret_store_file(path, "test"));
    Buf b = {0}, big = {0};
    CHECK(secret_read("one", &b) == SECRET_NONE);
    CHECK(secret_write("one", S("first")) == SECRET_OK);
    CHECK(secret_write("two", S("second")) == SECRET_OK);
    CHECK(secret_read("one", &b) == SECRET_OK);
    CHECK_STR(buf_str(&b), S("first"));
    secret_free(&b);
    for (int i = 0; i < 300000; i++)
        buf_putc(&big, (char)('a' + i % 26));
    CHECK(secret_write("one", buf_str(&big)) == SECRET_OK);
    CHECK(secret_read("one", &b) == SECRET_OK);
    CHECK_STR(buf_str(&b), buf_str(&big));
    secret_free(&b);
    CHECK(secret_read("two", &b) == SECRET_OK);
    CHECK_STR(buf_str(&b), S("second"));
    secret_free(&b);
    CHECK(secret_read("cards one", &b) == SECRET_NONE);
    CHECK(secret_write("cards one", S("third")) == SECRET_OK);
    CHECK(secret_read("cards one", &b) == SECRET_OK);
    CHECK_STR(buf_str(&b), S("third"));
    secret_free(&b);
    buf_free(&big);
    CHECK(secret_shares() && secret_of_app("Test Safe Storage", "Test", &b) == SECRET_NONE);
    CHECK(secret_of_app("GigaBrowse Passwords", "two", &b) == SECRET_OK);
    CHECK_STR(buf_str(&b), S("second"));
    secret_free(&b);
    CHECK(secret_of_app("GigaBrowse Passwords", "three", &b) == SECRET_NONE);
    CHECK(changed(list) == before);
    clipboard();
    char rm[80];
    snprintf(rm, sizeof rm, "rm -rf %s", dir);
    CHECK(system(rm) == 0);
    TEST_DONE();
}
