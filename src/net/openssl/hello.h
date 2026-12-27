#ifndef NET_OPENSSL_HELLO_H
#define NET_OPENSSL_HELLO_H
#include <openssl/ssl.h>
#include <stdbool.h>

enum { HELLO_MAX_EXTENSIONS = 64 };

typedef struct HelloState {
    unsigned char order[HELLO_MAX_EXTENSIONS];
    size_t n;
    bool settings;
} HelloState;

HelloState* hello_state(SSL* s);
#endif
