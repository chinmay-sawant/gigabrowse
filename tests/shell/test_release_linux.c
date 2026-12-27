#include "../../src/shell/release.h"
#include "../test.h"
#include "../scratch.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define OURS "x-scheme-handler/https=" APP_ID ".desktop"

static char root[] = "/tmp/cbdefaultXXXXXX";

/**
 * Write a file below the folder of the test, and the folders that lead to it.
 * @param name (const char*)
 * @param text (const char*)
 * @return (void)
 */
static void put(const char* name, const char* text) {
    char path[200];
    snprintf(path, sizeof path, "%s/%s", root, name);
    for (char* p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
    CHECK(file_write(path, str_c(text)));
}

/**
 * Run all tests.
 * @return (int) the exit status
 */
int main(void) {
    static const char* const vars[][2] = {{"XDG_CONFIG_HOME", "config"},
                                          {"XDG_DATA_HOME", "data"},
                                          {"XDG_CONFIG_DIRS", "etc"},
                                          {"XDG_DATA_DIRS", "usr"}};
    char path[200];
    if (!mkdtemp(root))
        return 1;
    for (size_t i = 0; i < ARRAY_LEN(vars); i++) {
        snprintf(path, sizeof path, "%s/%s", root, vars[i][1]);
        setenv(vars[i][0], path, 1);
    }
    unsetenv("XDG_CURRENT_DESKTOP");
    CHECK(release_is_default() == -1);
    put("usr/applications/" APP_ID ".desktop", "[Desktop Entry]\n");
    CHECK(release_is_default() == 0);
    put("etc/mimeapps.list", "[Default Applications]\n" OURS ";other.desktop;\n");
    CHECK(release_is_default() == 1);
    put("config/mimeapps.list", "[Added Associations]\n" OURS "\n");
    CHECK(release_is_default() == 1);
    put("config/mimeapps.list",
        "[Default Applications]\r\nx-scheme-handler/https=other.desktop\r\n");
    CHECK(release_is_default() == 0);
    put("config/kde-mimeapps.list", "# x\n[Default Applications]\n" OURS "\n");
    CHECK(release_is_default() == 0);
    setenv("XDG_CURRENT_DESKTOP", "Other:KDE", 1);
    CHECK(release_is_default() == 1);
    put("config/kde-mimeapps.list", "[Default Applications]\nx-scheme-handler/https=");
    CHECK(release_is_default() == 0);
    CHECK(scratch_free(root));
    TEST_DONE();
}
