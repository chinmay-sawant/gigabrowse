#ifndef OWN_BUS_H
#define OWN_BUS_H
#include "../../src/shell/linux_bus.h"
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct OwnBus {
    char dir[32], conf[80], path[80];
    pid_t daemon;
} OwnBus;

/**
 * Start the bus and make it the one of this program.
 * @param b (OwnBus*)
 * @return (bool) false: there is no dbus-daemon
 */
static inline bool own_bus_start(OwnBus* b) {
    char address[100], config[100];
    *b = (OwnBus){.dir = "/tmp/cbbusXXXXXX"};
    if (!mkdtemp(b->dir))
        return false;
    snprintf(b->conf, sizeof b->conf, "%s/conf", b->dir);
    snprintf(b->path, sizeof b->path, "%s/s", b->dir);
    snprintf(address, sizeof address, "unix:path=%s", b->path);
    FILE* f = fopen(b->conf, "w");
    fprintf(f,
            "<busconfig><type>session</type><listen>%s</listen><auth>EXTERNAL</auth>"
            "<policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/><allow "
            "eavesdrop=\"true\"/><allow own=\"*\"/>"
            "</policy></busconfig>",
            address);
    fclose(f);
    setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
    b->daemon = fork();
    if (!b->daemon) {
        snprintf(config, sizeof config, "--config-file=%s", b->conf);
        execlp("dbus-daemon", "dbus-daemon", config, "--nofork", "--nopidfile", (char*)NULL);
        _exit(1);
    }
    for (int i = 0; i < 500 && access(b->path, F_OK) != 0; i++)
        usleep(10000);
    return !access(b->path, F_OK);
}

/**
 * End the bus.
 * @param b (OwnBus*)
 * @return (void)
 */
static inline void own_bus_end(OwnBus* b) {
    kill(b->daemon, SIGKILL);
    waitpid(b->daemon, NULL, 0);
    unlink(b->conf);
    unlink(b->path);
    rmdir(b->dir);
}

/**
 * Wait until a service that a child plays is there.
 * @param up (const bool*) in memory that both share
 * @return (bool)
 */
static inline bool own_bus_waits(const bool* up) {
    for (int i = 0; i < 500 && !*(const volatile bool*)up; i++)
        usleep(10000);
    return *(const volatile bool*)up;
}

/**
 * In a child: connect to the bus under a name, or end.
 * @param name (const char*)
 * @return (DBusConnection*)
 */
static inline DBusConnection* own_bus_name(const char* name) {
    typedef int RequestName(DBusConnection*, const char*, unsigned, DBusError*);
    DBusError e;
    void* lib            = dlopen("libdbus-1.so.3", RTLD_NOW);
    RequestName* request = (RequestName*)dlsym(lib, "dbus_bus_request_name");
    g_dbus.error_init(&e);
    DBusConnection* c = g_dbus.bus_get_private(0, &e);
    if (!c || !request || request(c, name, 0, &e) != 1)
        _exit(1);
    g_dbus.connection_set_exit_on_disconnect(c, 0);
    return c;
}
#endif
