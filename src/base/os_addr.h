#ifndef BASE_OS_ADDR_H
#define BASE_OS_ADDR_H
#include "os.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

typedef union SockAddr {
    struct sockaddr any;
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
    struct sockaddr_storage room;
} SockAddr;

socklen_t os_addr_in(const OsAddr* a, SockAddr* out);
bool os_addr_out(const struct sockaddr* sa, OsAddr* out);
#endif
