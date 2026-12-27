#include "children.h"
#include "../test.h"

/**
 * Run the probe.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    char path[1024], line[1100];
    built_program(argv[0], "sandbox-probe", path, sizeof path);
    snprintf(line, sizeof line, "\"%s\"", path);
    fflush(NULL);
    CHECK(system(line) == 0);
    TEST_DONE();
}
