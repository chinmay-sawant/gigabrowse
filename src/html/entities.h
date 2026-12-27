#ifndef HTML_ENTITIES_H
#define HTML_ENTITIES_H
#include "base.h"

typedef struct HtmlEntity {
    char name[33], utf8[7];
    u8 len, ulen;
} HtmlEntity;

extern const HtmlEntity html_entities[];
extern const int html_entity_count;
#endif
