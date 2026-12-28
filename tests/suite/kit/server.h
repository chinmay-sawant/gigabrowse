#ifndef SUITE_SERVER_H
#define SUITE_SERVER_H
#include "../../../src/net/http.h"
#include "kit.h"
#include <openssl/ssl.h>

typedef enum {
    PORT_HTTP,
    PORT_HTTP6,
    PORT_HTTPS,
    PORT_EXPIRED,
    PORT_SELF,
    PORT_WRONG,
    PORT_OLD,
    PORT_NOISE,
    PORT_CLOSED,
    PORT__N
} PortKind;

typedef struct Line {
    int fd;
    SSL* ssl;
    PortKind port;
} Line;

ptrdiff_t line_read(Line* l, void* to, size_t n);
bool line_write(Line* l, Str s);
bool line_exact(Line* l, void* to, size_t n);
bool line_quiet(Line* l, int ms);

SSL_CTX* tls_for(PortKind port);
bool tls_make(const char* ca_file);

void exchange_answer(Exchange* x);
void exchange_free(Exchange* x);
void exchange_target(Exchange* x, Str target);

void serve_h2(Line* l);
void serve_web_socket(Line* l, const Exchange* x);
#endif
