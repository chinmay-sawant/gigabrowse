#include "../../src/shell/vault.h"
#include "../scratch.h"
#include "../test.h"
#include "os.h"

/**
 * Run all tests.
 * @return (int) the exit status
 */
int main(void) {
    Buf dir = {0}, path = {0}, b = {0}, big = {0};
    CHECK(os_temp_dir("keychain", &dir));
    buf_printf(&path, "%s/test", dir.p);
    buf_putc(&path, 0);
    CHECK(secret_store_file(path.p, "test"));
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

    Buf file = {0};
    path.n--;
    buf_puts(&path, S(".two"));
    buf_putc(&path, 0);
    CHECK(file_read(path.p, &file) && file.n > 6);
    CHECK(str_find(buf_str(&file), S("second")) < 0);
    for (size_t i = 0; i < file.n; i++)
        file.p[i] ^= 1;
    CHECK(file_write(path.p, buf_str(&file)));
    CHECK(secret_read("two", &b) == SECRET_FAILED && !b.n);
    CHECK(file_write(path.p, S("")));
    CHECK(secret_read("two", &b) == SECRET_FAILED && !b.n);
    CHECK(os_remove(path.p));
    CHECK(secret_read("two", &b) == SECRET_NONE);
    path.n -= 4;
    buf_puts(&path, S("one"));
    buf_putc(&path, 0);
    CHECK(os_remove(path.p) && os_remove_dir(dir.p));
    buf_free(&file);
    buf_free(&big);
    buf_free(&path);
    buf_free(&dir);
    TEST_DONE();
}
