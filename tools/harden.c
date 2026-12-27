#include "base.h"
#include <stdio.h>
#if defined(__APPLE__)
#include <errno.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

/**
 * Sign the program with the hardened runtime and nobody's identity, for this machine only.
 * @param program (char*)
 * @param jit (bool)
 * @return (bool)
 */
static bool sign(char* program, bool jit) {
    char rights[1200];
    char* args[] = {"codesign",        "--force", "--sign", "-",  "--options",
                    "runtime,library", program,   NULL,     NULL, NULL};
    if (jit) {
        snprintf(rights, sizeof rights, "%s.rights", program);
        if (!file_write(rights, S("<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
                                  "<key>com.apple.security.cs.allow-jit</key><true/>"
                                  "</dict></plist>")))
            return false;
        args[6] = "--entitlements";
        args[7] = rights;
        args[8] = program;
    }
    pid_t pid;
    int status;
    const bool ok = !posix_spawn(&pid, "/usr/bin/codesign", NULL, NULL, args, environ) &&
                    waitpid(pid, &status, 0) == pid && !status;
    if (jit)
        unlink(rights);
    return ok;
}
#else
/**
 * Leave the program as it is.
 * @param program (char*)
 * @param jit (bool)
 * @return (bool)
 */
static bool sign(char* program, bool jit) { return true; }
#endif

/**
 * Sign one program.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const bool jit = argc == 3 && !strcmp(argv[2], "--jit");
    if (argc != 2 && !jit) {
        fprintf(stderr, "usage: harden PROGRAM [--jit]\n");
        return 2;
    }
    if (!sign(argv[1], jit)) {
        fprintf(stderr, "harden: cannot sign %s\n", argv[1]);
        return 1;
    }
    return 0;
}
