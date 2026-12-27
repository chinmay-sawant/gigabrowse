#include "children.h"
#include "../test.h"
#include <unistd.h>

/**
 * Behave as the file beside the program says, before entering the sandbox.
 * @return (void)
 */
static void hesitate(void) {
    char self[1024], path[1100];
    Buf b = {0};
    if (!sb_sys_self(self, sizeof self))
        return;
    snprintf(path, sizeof path, "%s.how", self);
    if (file_read(path, &b) && b.n) {
        remove(path);
        if (b.p[0] == 'e')
            _exit(1);
        sleep(11);
    }
    buf_free(&b);
}

/**
 * Wait for the browser to go.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void idle(IpcChannel* c) {
    IpcIncoming in;
    while (ipc_recv(c, &in, -1) == IPC_GOT) {
    }
}

/**
 * Be a child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[]    = {{SB_DECODER, &decoder_protocol, idle, hesitate}};
    static const char* const how[] = {"end", "slow", ""};
    char path[1100];
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    CHECK(use_own_copy(argv[0]));
    snprintf(path, sizeof path, "%s.child.how", argv[0]);
    for (size_t i = 0; i < ARRAY_LEN(how); i++) {
        CHECK(file_write(path, str_c(how[i])));
        SbProcess* p = sandbox_start_ready(SB_DECODER);
        CHECK(p != NULL);
        sandbox_end(p);
    }
    remove(path);
    TEST_DONE();
}
