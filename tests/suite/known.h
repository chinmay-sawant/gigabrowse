#ifndef SUITE_KNOWN_H
#define SUITE_KNOWN_H

typedef struct Known {
    const char *area, *name, *why;
} Known;

static const Known known[] = {
    {"", "", NULL},
};
#endif
